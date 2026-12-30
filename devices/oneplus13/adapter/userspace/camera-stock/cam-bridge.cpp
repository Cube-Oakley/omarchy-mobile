// SPDX-License-Identifier: MIT
/*
 * cam-bridge: stock's camera HAL for the desktop's camera engine. Runs in the
 * camera lab (scripts/camera-stock/cam-hal-lab.sh) beside the provider, and
 * serves the bridge protocol (overlay/mobile/camera/src/stockbridge.h) at
 * /omarchy/camera.sock in the lab's root (/run/cam-hal/omarchy/camera.sock
 * outside it), one client at a time.
 *
 * An open camera runs a viewfinder stream (YCbCr 4:2:0 for the GPU, which
 * stock delivers as linear NV21 on its realtime path) and a full-size JPEG
 * stream for photos; in video mode, a stream for the encoder too (1080p or
 * 4K, 30 or 60 fps, stabilised if asked, or 8K at 30; NV12, stock's video
 * template and video operation mode; slow motion's in Qualcomm's compressed
 * batches, several frames a buffer), in every request and sent to the client while
 * recording, and the JPEG one for photos while recording where the HAL
 * takes all three. The frame rate also goes to the
 * session's parameters, so the HAL picks a sensor mode for it.
 * Viewfinder and video buffers go to the client as dma-bufs (each once, then
 * by number) and come back when it is done with them; photos are stock's own
 * JPEGs (still template, the viewfinder running on so a multi-frame still
 * gets its frames), copied into a memfd. The flash follows the client's mode
 * (AE's auto or always flash, or the torch); a flash photo meters with the
 * pre-flash first, as Android's apps do.
 *
 *   cam-bridge [SOCKET]
 */
#include "cam-hal.h"
#include "stockbridge.h"

#include <linux/dma-buf.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstring>
#include <map>
#include <set>
#include <thread>

static_assert(sizeof(ocam_msg) == 160, "the bridge protocol's message size");

namespace {

constexpr uint32_t kNV21 = 0x3132564e;	/* DRM fourcc 'N', 'V', '2', '1' */
constexpr uint32_t kNV12 = 0x3231564e;	/* DRM fourcc 'N', 'V', '1', '2' */
constexpr int kVideoWidth = 1920, kVideoHeight = 1080;
/* Viewfinder buffers the client may hold (shown, and two behind) */
constexpr int kClientBuffers = 6;
/* Video buffers the client may hold: its encoder imports them, and keeps a
 * few queued */
constexpr int kVideoClientBuffers = 8;
/* Video buffers in all: the HAL's count (45 at 8K, where it held 3 at a time)
 * up to 1 GiB; only 8K's 50 MB frames reach it. */
constexpr int64_t kVideoPoolBytes = int64_t(1) << 30;
/* Gralloc's private usage bit for UBWC (GRALLOC_USAGE_PRIVATE_ALLOC_UBWC): an
 * encoder stream that takes it gets slow motion in Qualcomm's batch formats */
constexpr int64_t kUsageUbwc = int64_t(1) << 28;
/* Pro mode's longest viewfinder exposure: a fifteenth of a second, the rest
 * made up with ISO; a longer exposure is the photo's alone. */
constexpr int64_t kPreviewExposureNs = 66666666;
/* The CPU floor for 8K (see CpuFloor): 30 fps held at 1.56 GHz and up,
 * 22 at 1.15; a step above for margin. */
constexpr int kEightKFloorKHz = 1785600;

int align(int value, int to)
{
	return (value + to - 1) / to * to;
}

/* Frames in one buffer of Qualcomm's compressed (UBWC) NV12 formats, as the
 * HAL picks them for an encoder stream that takes UBWC; 0 for any other. In
 * slow motion the HAL fills one request's buffer with a batch of frames, one
 * after another (CamX's combined HAL output: one request a batch). */
int compressedFrames(PixelFormat format)
{
	switch (static_cast<uint32_t>(format)) {
	case 0x7fa30c06:	/* YCbCr_420_SP_VENUS_UBWC */
	case 0x126:		/* NV12_UBWC_FLEX */
		return 1;
	case 0x128:		/* NV12_UBWC_FLEX_2_BATCH */
		return 2;
	case 0x129:		/* NV12_UBWC_FLEX_4_BATCH */
		return 4;
	case 0x130:		/* NV12_UBWC_FLEX_8_BATCH */
		return 8;
	default:
		return 0;
	}
}

/* A floor under the CPU clocks while a session needs one. At 8K, CamX's
 * chain of threads, each light, left schedutil's clocks low and lost one
 * frame in four; a floor of 1.56 GHz held 30 fps. Stock's camera app has the
 * framework boost the CPUs; here the lab lets the camera's user write
 * scaling_min_freq (and puts the minimums back whenever it starts). One
 * floor for the bridge; dropped on close and by the bridge's signal
 * handlers too. */
class CpuFloor {
public:
	static void raise(int khz)
	{
		drop();
		for (int policy = 0; policy < kPolicies; policy++) {
			Saved &saved = saved_[count_];
			std::snprintf(saved.path, sizeof(saved.path),
				      "/sys/devices/system/cpu/cpufreq/policy%d/scaling_min_freq", policy);
			FILE *f = std::fopen(saved.path, "r");
			int was = 0;
			const bool known = f && std::fscanf(f, "%d", &was) == 1;
			if (f)
				std::fclose(f);
			if (!known)
				continue;
			saved.length = std::snprintf(saved.text, sizeof(saved.text), "%d\n", was);
			char text[16];
			if (!write(saved.path, text, std::snprintf(text, sizeof(text), "%d\n", std::max(was, khz)))) {
				std::fprintf(stderr, "cam-bridge: cannot raise %s: %s\n", saved.path, strerror(errno));
				continue;
			}
			count_++;
		}
	}

	/* Back to the minimums from before (async-signal-safe) */
	static void drop()
	{
		for (int i = count_.exchange(0) - 1; i >= 0; i--)
			write(saved_[i].path, saved_[i].text, saved_[i].length);
	}

private:
	static constexpr int kPolicies = 16;
	struct Saved {
		char path[80];
		char text[16];
		int length;
	};

	static bool write(const char *path, const char *text, int length)
	{
		const int fd = ::open(path, O_WRONLY | O_CLOEXEC);
		if (fd < 0)
			return false;
		const bool ok = ::write(fd, text, length) == length;
		::close(fd);
		return ok;
	}

	static inline Saved saved_[kPolicies];
	static inline std::atomic<int> count_{0};
};

/* The camera offers an output stream of FORMAT at WIDTH x HEIGHT */
bool offersOutput(const camera_metadata_t *c, int32_t format, int width, int height)
{
	camera_metadata_ro_entry_t e;
	if (find_camera_metadata_ro_entry(c, ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, &e))
		return false;
	for (size_t i = 0; i + 3 < e.count; i += 4)
		if (e.data.i32[i] == format && e.data.i32[i + 1] == width &&
		    e.data.i32[i + 2] == height &&
		    e.data.i32[i + 3] == ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT)
			return true;
	return false;
}

/* The camera's AE offers a fixed FPS (a [FPS, FPS] target range) */
bool offersFps(const camera_metadata_t *c, int fps)
{
	camera_metadata_ro_entry_t e;
	if (find_camera_metadata_ro_entry(c, ANDROID_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES, &e))
		return false;
	for (size_t i = 0; i + 1 < e.count; i += 2)
		if (e.data.i32[i] == fps && e.data.i32[i + 1] == fps)
			return true;
	return false;
}

/* Slow motion: the HAL's constrained high-speed mode at 1080p and a fixed FPS */
/* Slow motion's size at FPS, as stock's (camera_unit_config slowvideo_mode:
 * 1080p at 120 and 240, 720p at 480). */
void highSpeedSize(int fps, int *width, int *height)
{
	*width = fps == 480 ? 1280 : 1920;
	*height = fps == 480 ? 720 : 1080;
}

bool offersHighSpeed(const camera_metadata_t *c, int fps)
{
	camera_metadata_ro_entry_t e;
	if (find_camera_metadata_ro_entry(c, ANDROID_CONTROL_AVAILABLE_HIGH_SPEED_VIDEO_CONFIGURATIONS,
					  &e))
		return false;
	int width, height;
	highSpeedSize(fps, &width, &height);
	for (size_t i = 0; i + 4 < e.count; i += 5)
		if (e.data.i32[i] == width && e.data.i32[i + 1] == height && e.data.i32[i + 3] == fps)
			return true;
	return false;
}

/* The HAL's vendor tags, registered with the metadata library so settings
 * can carry them (adding an entry looks its type up), and by name. */
namespace vendor {
struct Tag {
	std::string section, name;
	int type;
};
std::map<uint32_t, Tag> tags;
std::map<std::string, uint32_t> ids;

int count(const vendor_tag_ops_t *) { return static_cast<int>(tags.size()); }
void all(const vendor_tag_ops_t *, uint32_t *out)
{
	for (const auto &tag : tags)
		*out++ = tag.first;
}
const char *section(const vendor_tag_ops_t *, uint32_t id)
{
	auto tag = tags.find(id);
	return tag == tags.end() ? nullptr : tag->second.section.c_str();
}
const char *name(const vendor_tag_ops_t *, uint32_t id)
{
	auto tag = tags.find(id);
	return tag == tags.end() ? nullptr : tag->second.name.c_str();
}
int type(const vendor_tag_ops_t *, uint32_t id)
{
	auto tag = tags.find(id);
	return tag == tags.end() ? -1 : tag->second.type;
}
vendor_tag_ops_t ops = { count, all, section, name, type, {} };
}
extern "C" int set_camera_metadata_vendor_ops(const vendor_tag_ops_t *);

/* A vendor tag holding text (stock's String keys: the bytes and a NUL, as
 * Android writes them), if the HAL has the tag. */
void setText(CameraMetadata &settings, const char *tag, const char *text)
{
	auto id = vendor::ids.find(tag);
	if (id == vendor::ids.end() || vendor::type(nullptr, id->second) != TYPE_BYTE)
		return;
	const size_t length = std::strlen(text) + 1;
	setEntry(settings, id->second, std::vector<uint8_t>(text, text + length));
}

/* A DNG/EXIF light source's colour temperature (0: not one of these) */
float illuminantKelvin(int illuminant)
{
	switch (illuminant) {
	case ANDROID_SENSOR_REFERENCE_ILLUMINANT1_STANDARD_A:
	case ANDROID_SENSOR_REFERENCE_ILLUMINANT1_TUNGSTEN:
		return 2856;
	case ANDROID_SENSOR_REFERENCE_ILLUMINANT1_D50:
		return 5003;
	case ANDROID_SENSOR_REFERENCE_ILLUMINANT1_D55:
	case ANDROID_SENSOR_REFERENCE_ILLUMINANT1_DAYLIGHT:
		return 5503;
	case ANDROID_SENSOR_REFERENCE_ILLUMINANT1_D65:
		return 6504;
	case ANDROID_SENSOR_REFERENCE_ILLUMINANT1_D75:
		return 7504;
	case ANDROID_SENSOR_REFERENCE_ILLUMINANT1_COOL_WHITE_FLUORESCENT:
		return 4150;
	default:
		return 0;
	}
}

/* A vendor tag's id if the HAL has it, of that type; 0 if not */
uint32_t vendorTag(const char *name, int type)
{
	auto id = vendor::ids.find(name);
	return id == vendor::ids.end() || vendor::type(nullptr, id->second) != type ? 0 : id->second;
}

/* Drops TAG from SETTINGS (absent already is fine) */
void eraseEntry(CameraMetadata &settings, uint32_t tag)
{
	camera_metadata_t *copy = clone_camera_metadata(metadata(settings));
	if (!copy)
		return;
	camera_metadata_entry_t entry;
	if (!find_camera_metadata_entry(copy, tag, &entry) &&
	    !delete_camera_metadata_entry(copy, entry.index)) {
		const uint8_t *data = reinterpret_cast<const uint8_t *>(copy);
		settings.metadata.assign(data, data + get_camera_metadata_size(copy));
	}
	free_camera_metadata(copy);
}

/* Settings with no entries yet (setEntry needs a metadata buffer) */
CameraMetadata emptySettings()
{
	camera_metadata_t *m = allocate_camera_metadata(4, 64);
	CameraMetadata settings;
	const uint8_t *bytes = reinterpret_cast<const uint8_t *>(m);
	settings.metadata.assign(bytes, bytes + get_camera_metadata_size(m));
	free_camera_metadata(m);
	return settings;
}

struct Camera {
	std::string id;
	CameraMetadata characteristics;
	int facing = 0;
	int orientation = 0;
	int flags = 0;
	float zoomMin = 1, zoomMax = 1;
	float stockZoomMin = 0, stockZoomMax = 0;
	int activeWidth = 0, activeHeight = 0;
	float focal = 0;
	int slowMotion = -1;	/* the camera slow motion opens (see enumerate()) */
	/* Pro mode's ranges (OCAM_MANUAL_CAPS) and the OCAM_MANUAL_* it takes */
	int manual = 0;
	int isoMin = 0, isoMax = 0, kelvinMin = 0, kelvinMax = 0, evMin = 0, evMax = 0;
	int64_t exposureMin = 0, exposureMax = 0;
	float focusMax = 0, evStep = 0;
	/* Colour calibration (DNG's): XYZ to camera under the two reference
	 * illuminants (their colour temperatures), camera to XYZ D50 */
	float colour1[9] = {}, colour2[9] = {}, forward[9] = {};
	float kelvin1 = 0, kelvin2 = 0;
	/* The largest RAW16 (OCAM_HAS_RAW) */
	int rawWidth = 0, rawHeight = 0;
	std::string name;
};

/*
 * White balance for a colour temperature from the camera's calibration, as a
 * DNG reader does: the XYZ-to-camera matrix interpolated in 1/T between the
 * two reference illuminants, the camera's response to that light's white
 * (Kim et al.'s approximation of the Planckian and daylight loci) giving the
 * channel gains, the forward matrix (camera to XYZ D50) and XYZ D50 to
 * linear sRGB the colour transform after them.
 */
bool kelvinBalance(const Camera &camera, int kelvin, float gains[4], float transform[9])
{
	if (!camera.kelvin1 || !camera.kelvin2 || camera.kelvin1 == camera.kelvin2)
		return false;
	const double t = std::clamp(double(kelvin), 1667.0, 25000.0);
	const double w = std::clamp((1 / t - 1 / camera.kelvin1) / (1 / camera.kelvin2 - 1 / camera.kelvin1),
				    0.0, 1.0);
	double xyz[3];
	{
		const double x = t <= 4000 ? -0.2661239e9 / (t * t * t) - 0.2343589e6 / (t * t) + 0.8776956e3 / t + 0.179910
					   : -3.0258469e9 / (t * t * t) + 2.1070379e6 / (t * t) + 0.2226347e3 / t + 0.240390;
		const double y = t <= 2222 ? -1.1063814 * x * x * x - 1.34811020 * x * x + 2.18555832 * x - 0.20219683
			       : t <= 4000 ? -0.9549476 * x * x * x - 1.37418593 * x * x + 2.09137015 * x - 0.16748867
					   : 3.0817580 * x * x * x - 5.87338670 * x * x + 3.75112997 * x - 0.37001483;
		xyz[0] = x / y;
		xyz[1] = 1;
		xyz[2] = (1 - x - y) / y;
	}
	double neutral[3];
	for (int r = 0; r < 3; r++) {
		neutral[r] = 0;
		for (int c = 0; c < 3; c++)
			neutral[r] += ((1 - w) * camera.colour1[r * 3 + c] + w * camera.colour2[r * 3 + c]) * xyz[c];
	}
	if (neutral[0] <= 0 || neutral[1] <= 0 || neutral[2] <= 0)
		return false;
	gains[0] = float(neutral[1] / neutral[0]);
	gains[1] = gains[2] = 1;
	gains[3] = float(neutral[1] / neutral[2]);
	static const double toSrgb[9] = { 3.1338561, -1.6168667, -0.4906146, -0.9787684, 1.9161415,
					  0.0334540, 0.0719453, -0.2289914, 1.4052427 };
	for (int r = 0; r < 3; r++)
		for (int c = 0; c < 3; c++) {
			double v = 0;
			for (int k = 0; k < 3; k++)
				v += toSrgb[r * 3 + k] * camera.forward[k * 3 + c];
			transform[r * 3 + c] = float(v);
		}
	return true;
}

class Bridge;

class Callback : public DeviceCallback {
public:
	Bridge *bridge = nullptr;
	std::atomic<float> lastZoom{-1};
	bool keep(int32_t stream, int64_t buffer, int32_t frame, bool ok) override;
	void result(const CaptureResult &result, const CameraMetadata &metadata) override;
	ndk::ScopedAStatus notify(const std::vector<NotifyMsg> &msgs) override;
};

class Bridge {
public:
	explicit Bridge(std::shared_ptr<ICameraProvider> provider) : provider_(std::move(provider)) {}
	bool load();
	void serve(const char *path);
	/* Debugging without a client: open, run five seconds, close. */
	void selftest(const ocam_msg &open)
	{
		handle(open);
		sleep(5);
		ocam_msg closing = {};
		closing.type = OCAM_CLOSE;
		handle(closing);
	}

	/* From the HAL's threads */
	bool frame(int32_t stream, int64_t buffer, int32_t frame);
	void photo(int64_t buffer);
	void raw(int64_t buffer, int32_t frame);
	void rawResult(int32_t frame, int32_t partial, const camera_metadata_t *result);
	void focusState(int state);
	void aeState(int state);
	void shutter(int32_t frame, int64_t timestamp);
	void exposure(const camera_metadata_t *result);

private:
	void handle(const ocam_msg &msg);
	bool open(int index, int width, int height, bool video, int videoWidth, int videoHeight,
		  int fps, int options);
	bool close();
	void loop();
	void send(ocam_msg msg, int fd = -1);
	void focus(bool on, float x, float y);
	void applyFlash(CameraMetadata &settings);
	void applyManual(CameraMetadata &settings, bool still);
	void sendRaw(int32_t frame);

	std::shared_ptr<ICameraProvider> provider_;
	std::vector<Camera> cameras_;
	int client_ = -1;
	std::mutex sendLock_;

	/* The open camera */
	std::shared_ptr<Callback> callback_;
	std::shared_ptr<ICameraDeviceSession> session_;
	const Camera *camera_ = nullptr;
	bool managed_ = false;
	int jpegBytes_ = 0;
	std::thread loop_;
	std::atomic<bool> running_{false};
	bool video_ = false;			/* video mode: stream 2, no photos */
	int highSpeed_ = 0;			/* slow motion's frame rate */
	int videoBatch_ = 0;			/* frames a compressed video buffer holds */
	int videoFps_ = 30;			/* video mode's frame rate */
	std::atomic<bool> recording_{false};	/* stream 2 in the requests */
	std::mutex sentLock_;
	std::set<int64_t> sent_;	/* buffers the client has had: stream << 32 | buffer */
	std::mutex timesLock_;
	std::map<int32_t, int64_t> times_;	/* shutter timestamps by frame */

	/* Settings, under settingsLock_: the viewfinder's, sent again when they
	 * change; a photo wanted, with its orientation */
	std::mutex settingsLock_;
	CameraMetadata viewfinder_, still_;
	bool dirty_ = false;
	bool triggered_ = false;	/* an AF trigger went out: send IDLE next */
	bool photoWanted_ = false;
	bool snapshot_ = false;	/* video session with the JPEG stream */
	int orientation_ = 0;
	int flash_ = OCAM_FLASH_OFF;
	/* A flash photo meters first (Android's precapture sequence): the
	 * trigger's time, and whether AE has been through PRECAPTURE since. */
	bool precapturing_ = false;
	std::chrono::steady_clock::time_point precaptureAt_;
	std::atomic<bool> precaptureSeen_{false};
	std::atomic<int> aeState_{-1};
	std::atomic<int> focusState_{-1};
	/* Pro mode's controls (OCAM_MANUAL), under settingsLock_ */
	int manualMask_ = 0, manualIso_ = 0, manualKelvin_ = 0, manualEv_ = 0;
	int64_t manualExposure_ = 0;
	float manualFocus_ = 0;
	std::chrono::steady_clock::time_point exposureSent_;
	/* RAW beside photos (OCAM_OPEN_RAW): each photo's, by frame number,
	 * until its pixels and its result are both in (under rawLock_) */
	bool raw_ = false;
	int partialCount_ = 1;
	struct RawShot {
		int fd = -1;
		bool pixels = false, result = false;
		ocam_raw header = {};
		std::vector<float> shading;
		float gains[4] = {};
	};
	std::mutex rawLock_;
	std::map<int32_t, RawShot> rawShots_;
	/* OCAM_STATS=1: frames sent and given back per stream, every 2 s */
	std::atomic<int> sentCount_[3] = {}, backCount_[3] = {};
};

bool Callback::keep(int32_t stream, int64_t buffer, int32_t frame, bool ok)
{
	if (!ok)
		return false;
	if (stream == OCAM_STREAM_VIEWFINDER || stream == OCAM_STREAM_VIDEO)
		return bridge->frame(stream, buffer, frame);
	if (stream == OCAM_STREAM_PHOTO)
		bridge->photo(buffer);
	if (stream == OCAM_STREAM_RAW)
		bridge->raw(buffer, frame);
	return false;
}

void Callback::result(const CaptureResult &capture, const CameraMetadata &meta)
{
	if (meta.metadata.empty())
		return;	/* in the HAL's result queue, which this client leaves unread */
	bridge->rawResult(capture.frameNumber, capture.partialResult, metadata(meta));
	camera_metadata_ro_entry_t e;
	if (getenv("OCAM_STATS") &&
	    !find_camera_metadata_ro_entry(metadata(meta), ANDROID_CONTROL_ZOOM_RATIO, &e) &&
	    e.type == TYPE_FLOAT && e.count == 1 && std::isfinite(e.data.f[0]) &&
	    lastZoom.exchange(e.data.f[0]) != e.data.f[0])
		std::fprintf(stderr, "cam-bridge: measured preview zoom=%g\n", e.data.f[0]);
	if (!find_camera_metadata_ro_entry(metadata(meta), ANDROID_CONTROL_AE_STATE, &e) &&
	    e.count)
		bridge->aeState(e.data.u8[0]);
	bridge->exposure(metadata(meta));
	if (find_camera_metadata_ro_entry(metadata(meta), ANDROID_CONTROL_AF_STATE, &e) ||
	    !e.count)
		return;
	switch (e.data.u8[0]) {
	case ANDROID_CONTROL_AF_STATE_PASSIVE_SCAN:
	case ANDROID_CONTROL_AF_STATE_ACTIVE_SCAN:
		bridge->focusState(1);
		break;
	case ANDROID_CONTROL_AF_STATE_PASSIVE_FOCUSED:
	case ANDROID_CONTROL_AF_STATE_FOCUSED_LOCKED:
		bridge->focusState(2);
		break;
	case ANDROID_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED:
	case ANDROID_CONTROL_AF_STATE_PASSIVE_UNFOCUSED:
		bridge->focusState(3);
		break;
	default:
		bridge->focusState(0);
		break;
	}
}

ndk::ScopedAStatus Callback::notify(const std::vector<NotifyMsg> &msgs)
{
	for (const NotifyMsg &msg : msgs)
		if (msg.getTag() == NotifyMsg::shutter) {
			const auto &shutter = msg.get<NotifyMsg::shutter>();
			bridge->shutter(shutter.frameNumber, shutter.timestamp);
		} else {
			const auto &error = msg.get<NotifyMsg::error>();
			std::fprintf(stderr, "cam-bridge: frame %d stream %d error %d\n",
				     error.frameNumber, error.errorStreamId,
				     static_cast<int>(error.errorCode));
		}
	return ndk::ScopedAStatus::ok();
}

bool Bridge::load()
{
	uint32_t stockZoomTag = 0;
	std::vector<aidl::android::hardware::camera::common::VendorTagSection> sections;
	/* The vendor tags once a process (dual view's bridge shares them) */
	if (!vendor::tags.empty()) {
		if (auto zoom = vendor::ids.find("com.oplus.custom.zoom.range");
		    zoom != vendor::ids.end() && vendor::type(nullptr, zoom->second) == TYPE_FLOAT)
			stockZoomTag = zoom->second;
	} else if (provider_->getVendorTags(&sections).isOk()) {
		for (const auto &section : sections)
			for (const auto &tag : section.tags) {
				const uint32_t id = static_cast<uint32_t>(tag.tagId);
				vendor::tags[id] = { section.sectionName, tag.tagName,
						     static_cast<int>(tag.tagType) };
				vendor::ids[section.sectionName + "." + tag.tagName] = id;
				if (section.sectionName + "." + tag.tagName == "com.oplus.custom.zoom.range" &&
				    static_cast<int>(tag.tagType) == TYPE_FLOAT)
					stockZoomTag = id;
			}
		set_camera_metadata_vendor_ops(&vendor::ops);
	}
	std::vector<std::string> ids;
	if (!provider_->getCameraIdList(&ids).isOk())
		return false;
	for (const std::string &id : ids) {
		std::shared_ptr<ICameraDevice> device;
		Camera camera;
		camera.flags |= OCAM_CLOSE_ACK;
		camera.id = id;
		if (!provider_->getCameraDeviceInterface(id, &device).isOk() || !device ||
		    !device->getCameraCharacteristics(&camera.characteristics).isOk() ||
		    camera.characteristics.metadata.empty())
			continue;
		const camera_metadata_t *c = metadata(camera.characteristics);
		camera_metadata_ro_entry_t e;
		if (!find_camera_metadata_ro_entry(c, ANDROID_LENS_FACING, &e) && e.count)
			camera.facing = e.data.u8[0] == ANDROID_LENS_FACING_FRONT ? 1 : 0;
		if (!find_camera_metadata_ro_entry(c, ANDROID_SENSOR_ORIENTATION, &e) && e.count)
			camera.orientation = e.data.i32[0];
		if (!find_camera_metadata_ro_entry(c, ANDROID_LENS_INFO_MINIMUM_FOCUS_DISTANCE, &e) &&
		    e.count && e.data.f[0] > 0)
			camera.flags |= OCAM_CAN_FOCUS;
		if (!find_camera_metadata_ro_entry(c, ANDROID_LOGICAL_MULTI_CAMERA_PHYSICAL_IDS, &e) &&
		    e.count)
			camera.flags |= OCAM_LOGICAL;
		if (!find_camera_metadata_ro_entry(c, ANDROID_FLASH_INFO_AVAILABLE, &e) && e.count &&
		    e.data.u8[0])
			camera.flags |= OCAM_HAS_FLASH;
		if (offersOutput(c, int32_t(PixelFormat::YCBCR_420_888), 3840, 2160))
			camera.flags |= OCAM_VIDEO_4K;
		if (offersFps(c, 60))
			camera.flags |= OCAM_VIDEO_60;
		if (offersHighSpeed(c, 120))
			camera.flags |= OCAM_VIDEO_120;
		if (offersHighSpeed(c, 240))
			camera.flags |= OCAM_VIDEO_240;
		if (offersHighSpeed(c, 480))
			camera.flags |= OCAM_VIDEO_480;
		/* RAW beside photos: RAW16 in a Bayer pattern, for a DNG */
		if (largest(c, int32_t(PixelFormat::RAW16), &camera.rawWidth, &camera.rawHeight) &&
		    !find_camera_metadata_ro_entry(c, ANDROID_SENSOR_INFO_COLOR_FILTER_ARRANGEMENT, &e) &&
		    e.count && e.data.u8[0] <= ANDROID_SENSOR_INFO_COLOR_FILTER_ARRANGEMENT_BGGR)
			camera.flags |= OCAM_HAS_RAW;
		else
			camera.rawWidth = camera.rawHeight = 0;
		if (!find_camera_metadata_ro_entry(c, ANDROID_CONTROL_AVAILABLE_VIDEO_STABILIZATION_MODES,
						   &e))
			for (size_t i = 0; i < e.count; ++i)
				if (e.data.u8[i] == ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_ON)
					camera.flags |= OCAM_VIDEO_STABILIZE | OCAM_VIDEO_NIGHT |
							OCAM_VIDEO_LAPSE;
		if (!find_camera_metadata_ro_entry(c, ANDROID_CONTROL_ZOOM_RATIO_RANGE, &e) &&
		    e.count == 2) {
			camera.zoomMin = e.data.f[0];
			camera.zoomMax = e.data.f[1];
		}
		// Stock SDK ZoomHelper uses the first pair, with at least four
		// entries in this device characteristic. Opt-in photo clients only;
		// video and existing clients retain the standard advertised range.
		if (stockZoomTag && camera.facing == 0 && (camera.flags & OCAM_LOGICAL) &&
		    !find_camera_metadata_ro_entry(c, stockZoomTag, &e) &&
		    e.type == TYPE_FLOAT && e.count >= 4 && std::isfinite(e.data.f[0]) &&
		    std::isfinite(e.data.f[1]) && e.data.f[0] > 0 && e.data.f[0] <= e.data.f[1] &&
		    e.data.f[1] <= 120) {
			camera.stockZoomMin = e.data.f[0];
			camera.stockZoomMax = e.data.f[1];
		}
		if (!find_camera_metadata_ro_entry(c, ANDROID_SENSOR_INFO_ACTIVE_ARRAY_SIZE, &e) &&
		    e.count == 4) {
			camera.activeWidth = e.data.i32[2];
			camera.activeHeight = e.data.i32[3];
		}
		if (!find_camera_metadata_ro_entry(c, ANDROID_LENS_INFO_AVAILABLE_FOCAL_LENGTHS, &e) &&
		    e.count)
			camera.focal = e.data.f[0];
		/* Pro mode: ISO and exposure time (manual sensor), white balance in
		 * kelvin (Qualcomm's manual white balance), focus, compensation */
		bool manualSensor = false;
		if (!find_camera_metadata_ro_entry(c, ANDROID_REQUEST_AVAILABLE_CAPABILITIES, &e))
			for (size_t i = 0; i < e.count; ++i)
				manualSensor |= e.data.u8[i] == ANDROID_REQUEST_AVAILABLE_CAPABILITIES_MANUAL_SENSOR;
		if (manualSensor &&
		    !find_camera_metadata_ro_entry(c, ANDROID_SENSOR_INFO_SENSITIVITY_RANGE, &e) &&
		    e.count == 2) {
			camera.isoMin = e.data.i32[0];
			camera.isoMax = e.data.i32[1];
			if (!find_camera_metadata_ro_entry(c, ANDROID_SENSOR_INFO_EXPOSURE_TIME_RANGE, &e) &&
			    e.count == 2) {
				camera.exposureMin = e.data.i64[0];
				camera.exposureMax = e.data.i64[1];
				camera.manual |= OCAM_MANUAL_ISO | OCAM_MANUAL_EXPOSURE;
			}
		}
		if (!find_camera_metadata_ro_entry(c, ANDROID_LENS_INFO_MINIMUM_FOCUS_DISTANCE, &e) &&
		    e.count && e.data.f[0] > 0) {
			camera.focusMax = e.data.f[0];
			camera.manual |= OCAM_MANUAL_FOCUS;
		}
		if (!find_camera_metadata_ro_entry(c, ANDROID_CONTROL_AE_COMPENSATION_RANGE, &e) &&
		    e.count == 2 && e.data.i32[0] < e.data.i32[1]) {
			camera.evMin = e.data.i32[0];
			camera.evMax = e.data.i32[1];
			if (!find_camera_metadata_ro_entry(c, ANDROID_CONTROL_AE_COMPENSATION_STEP, &e) &&
			    e.count && e.data.r[0].denominator) {
				camera.evStep = float(e.data.r[0].numerator) / float(e.data.r[0].denominator);
				camera.manual |= OCAM_MANUAL_EV;
			}
		}
		/* White balance by colour temperature (see kelvinBalance()), where
		 * the camera has its calibration and takes manual colour gains */
		auto matrix = [&](uint32_t tag, float out[9]) {
			if (find_camera_metadata_ro_entry(c, tag, &e) || e.count != 9)
				return false;
			for (int i = 0; i < 9; i++)
				out[i] = e.data.r[i].denominator ? float(e.data.r[i].numerator) / e.data.r[i].denominator : 0;
			return true;
		};
		if (!find_camera_metadata_ro_entry(c, ANDROID_SENSOR_REFERENCE_ILLUMINANT1, &e) && e.count)
			camera.kelvin1 = illuminantKelvin(e.data.u8[0]);
		if (!find_camera_metadata_ro_entry(c, ANDROID_SENSOR_REFERENCE_ILLUMINANT2, &e) && e.count)
			camera.kelvin2 = illuminantKelvin(e.data.u8[0]);
		bool postProcessing = false;
		if (!find_camera_metadata_ro_entry(c, ANDROID_REQUEST_AVAILABLE_CAPABILITIES, &e))
			for (size_t i = 0; i < e.count; ++i)
				postProcessing |= e.data.u8[i] ==
					ANDROID_REQUEST_AVAILABLE_CAPABILITIES_MANUAL_POST_PROCESSING;
		if (postProcessing && camera.kelvin1 && camera.kelvin2 && matrix(ANDROID_SENSOR_COLOR_TRANSFORM1, camera.colour1) &&
		    matrix(ANDROID_SENSOR_COLOR_TRANSFORM2, camera.colour2) &&
		    matrix(ANDROID_SENSOR_FORWARD_MATRIX1, camera.forward)) {
			camera.kelvinMin = 2000;
			camera.kelvinMax = 8000;
			camera.manual |= OCAM_MANUAL_WB;
		}
		char name[64];
		std::snprintf(name, sizeof(name), "%s%s %.1f mm", camera.facing ? "front" : "back",
			      (camera.flags & OCAM_LOGICAL) ? " (all lenses)" : "", camera.focal);
		camera.name = name;
		cameras_.push_back(std::move(camera));
	}
	/* Slow motion is one sensor's: a logical camera's high-speed session
	 * (OPLUS's 0x800D, with all lenses' alignment) stalls on its
	 * multi-camera buffers, so a logical camera slows its main lens down,
	 * the physical camera of the same focal length. */
	constexpr int highSpeed = OCAM_VIDEO_120 | OCAM_VIDEO_240 | OCAM_VIDEO_480;
	for (Camera &camera : cameras_) {
		if (!(camera.flags & OCAM_LOGICAL)) {
			camera.slowMotion = (camera.flags & highSpeed) ? &camera - cameras_.data() : -1;
			continue;
		}
		camera.flags &= ~highSpeed;
		camera_metadata_ro_entry_t e;
		if (find_camera_metadata_ro_entry(metadata(camera.characteristics),
						  ANDROID_LOGICAL_MULTI_CAMERA_PHYSICAL_IDS, &e))
			continue;
		const char *ids = reinterpret_cast<const char *>(e.data.u8);
		for (size_t at = 0; at < e.count; at += strlen(ids + at) + 1)
			for (size_t index = 0; index < cameras_.size(); index++) {
				const Camera &member = cameras_[index];
				/* device names end in the camera's ID: .../vendor_qti/2 */
				const size_t slash = member.id.rfind('/');
				if (member.id.compare(slash + 1, std::string::npos, ids + at) == 0 &&
				    member.focal == camera.focal &&
				    (member.flags & highSpeed) && camera.slowMotion < 0) {
					camera.slowMotion = static_cast<int>(index);
					camera.flags |= member.flags & highSpeed;
				}
			}
		/* 8K is the main lens's too (CameraHWConfiguration: "8K SINGLE
		 * 30FPS EIS2 VIDEO", operation mode 0x80A9 on dodgemain, which no
		 * stream configuration lists). */
		if (camera.slowMotion >= 0 && !camera.facing)
			camera.flags |= OCAM_VIDEO_8K;
	}
	return !cameras_.empty();
}

void Bridge::send(ocam_msg msg, int fd)
{
	std::lock_guard<std::mutex> hold(sendLock_);
	if (client_ < 0)
		return;
	msg.version = OCAM_VERSION;
	iovec iov = { &msg, sizeof(msg) };
	char control[CMSG_SPACE(sizeof(int))] = {};
	msghdr header = {};
	header.msg_iov = &iov;
	header.msg_iovlen = 1;
	if (fd >= 0) {
		header.msg_control = control;
		header.msg_controllen = sizeof(control);
		cmsghdr *cmsg = CMSG_FIRSTHDR(&header);
		cmsg->cmsg_level = SOL_SOCKET;
		cmsg->cmsg_type = SCM_RIGHTS;
		cmsg->cmsg_len = CMSG_LEN(sizeof(int));
		std::memcpy(CMSG_DATA(cmsg), &fd, sizeof(int));
	}
	if (sendmsg(client_, &header, MSG_NOSIGNAL) < 0) {
		std::fprintf(stderr, "cam-bridge: send: %s\n", strerror(errno));
		shutdown(client_, SHUT_RDWR);	/* serve() sees the end and closes */
	}
}

void Bridge::shutter(int32_t frame, int64_t timestamp)
{
	std::lock_guard<std::mutex> hold(timesLock_);
	times_[frame] = timestamp;
	while (times_.size() > 64)
		times_.erase(times_.begin());
}

bool Bridge::frame(int32_t stream, int64_t buffer, int32_t frame)
{
	if (!running_ || client_ < 0 || (stream == OCAM_STREAM_VIDEO && !recording_))
		return false;
	ocam_msg msg = {};
	msg.type = OCAM_FRAME;
	msg.i[0] = static_cast<int32_t>(buffer);
	msg.i[2] = frame;
	msg.i[3] = stream;
	{
		std::lock_guard<std::mutex> hold(timesLock_);
		auto it = times_.find(frame);
		msg.t = it == times_.end() ? 0 : it->second;
	}
	int fd = -1;
	sentCount_[stream]++;
	{
		std::lock_guard<std::mutex> hold(sentLock_);
		std::lock_guard<std::mutex> pools(callback_->lock);
		const auto &buffers = callback_->pools[stream].allocation.buffers;
		/* (a buffer the HAL gives back that it never had: not one of ours) */
		if (buffer < 1 || buffer > int64_t(buffers.size()) || buffers[buffer - 1].fds.empty()) {
			std::fprintf(stderr, "cam-bridge: stream %d gave back buffer %lld, which it does not have\n",
				     stream, static_cast<long long>(buffer));
			return false;
		}
		if (sent_.insert(int64_t(stream) << 32 | buffer).second) {
			fd = buffers[buffer - 1].fds[0].get();
			msg.i[1] = 1;
		}
	}
	send(msg, fd);
	return true;
}

void Bridge::photo(int64_t buffer)
{
	int fd;
	{
		std::lock_guard<std::mutex> hold(callback_->lock);
		fd = callback_->pools[1].allocation.buffers[buffer - 1].fds[0].get();
	}
	/* The JPEG ends where the trailer (CameraBlob: JPEG's ID 0xff and the
	 * size) at the end of the stream's buffer size says; dma-bufs have no
	 * read(), so it is mapped. */
	void *map = mmap(nullptr, jpegBytes_, PROT_READ, MAP_SHARED, fd, 0);
	if (map == MAP_FAILED)
		return;
	int32_t blob[2];
	std::memcpy(blob, static_cast<char *>(map) + jpegBytes_ - sizeof(blob), sizeof(blob));
	ocam_msg msg = {};
	if ((blob[0] & 0xffff) != 0xff || blob[1] <= 0 || blob[1] > jpegBytes_) {
		munmap(map, jpegBytes_);
		msg.type = OCAM_ERROR;
		std::snprintf(msg.text, sizeof(msg.text), "the photo has no JPEG trailer");
		send(msg);
		return;
	}
	int out = memfd_create("photo.jpg", MFD_CLOEXEC);
	bool ok = out >= 0 && write(out, map, blob[1]) == blob[1];
	munmap(map, jpegBytes_);
	if (ok) {
		msg.type = OCAM_PHOTO;
		msg.i[0] = blob[1];
		send(msg, out);
	}
	if (out >= 0)
		::close(out);
}

/* What a DNG needs that the camera's characteristics say: the pattern, the
 * calibration, black and white levels when a result has none. */
static void rawStatic(const Camera &camera, ocam_raw *header)
{
	const camera_metadata_t *c = metadata(camera.characteristics);
	camera_metadata_ro_entry_t e;
	if (!find_camera_metadata_ro_entry(c, ANDROID_SENSOR_INFO_COLOR_FILTER_ARRANGEMENT, &e) && e.count)
		header->cfa = e.data.u8[0];
	if (!find_camera_metadata_ro_entry(c, ANDROID_SENSOR_BLACK_LEVEL_PATTERN, &e) && e.count == 4)
		for (int i = 0; i < 4; ++i)
			header->black[i] = float(e.data.i32[i]);
	if (!find_camera_metadata_ro_entry(c, ANDROID_SENSOR_INFO_WHITE_LEVEL, &e) && e.count)
		header->white = float(e.data.i32[0]);
	if (!find_camera_metadata_ro_entry(c, ANDROID_SENSOR_REFERENCE_ILLUMINANT1, &e) && e.count)
		header->illuminant1 = e.data.u8[0];
	if (!find_camera_metadata_ro_entry(c, ANDROID_SENSOR_REFERENCE_ILLUMINANT2, &e) && e.count)
		header->illuminant2 = e.data.u8[0];
	const struct {
		uint32_t tag;
		float *to;
	} matrices[] = {
		{ ANDROID_SENSOR_COLOR_TRANSFORM1, header->colour1 },
		{ ANDROID_SENSOR_COLOR_TRANSFORM2, header->colour2 },
		{ ANDROID_SENSOR_FORWARD_MATRIX1, header->forward1 },
		{ ANDROID_SENSOR_FORWARD_MATRIX2, header->forward2 },
		{ ANDROID_SENSOR_CALIBRATION_TRANSFORM1, header->calibration1 },
		{ ANDROID_SENSOR_CALIBRATION_TRANSFORM2, header->calibration2 },
	};
	for (const auto &matrix : matrices)
		if (!find_camera_metadata_ro_entry(c, matrix.tag, &e) && e.count == 9 && e.type == TYPE_RATIONAL)
			for (int i = 0; i < 9; ++i)
				matrix.to[i] = e.data.r[i].denominator
					? float(e.data.r[i].numerator) / float(e.data.r[i].denominator) : 0.0f;
	if (!find_camera_metadata_ro_entry(c, ANDROID_LENS_INFO_SHADING_MAP_SIZE, &e) && e.count == 2) {
		header->shadingWidth = uint32_t(e.data.i32[0]);
		header->shadingHeight = uint32_t(e.data.i32[1]);
	}
	std::snprintf(header->model, sizeof(header->model), "%s", camera.name.c_str());
}

/* A photo's RAW: the pixels copied out of the HAL's buffer at once (it goes
 * back), into a memfd that goes to the client with the result's metadata
 * once both are in. */
void Bridge::raw(int64_t buffer, int32_t frame)
{
	if (!camera_)
		return;
	int fd, stride;
	{
		std::lock_guard<std::mutex> hold(callback_->lock);
		const Pool &pool = callback_->pools[OCAM_STREAM_RAW];
		fd = pool.allocation.buffers[buffer - 1].fds[0].get();
		stride = pool.allocation.stride;
	}
	const int width = camera_->rawWidth, height = camera_->rawHeight;
	const size_t inRow = size_t(stride) * 2, outRow = size_t(width) * 2;
	const uint32_t pixelOffset = (sizeof(ocam_raw) + 4095) & ~4095u;
	const size_t bytes = pixelOffset + outRow * height;
	void *in = mmap(nullptr, inRow * height, PROT_READ, MAP_SHARED, fd, 0);
	if (in == MAP_FAILED)
		return;
	const int out = memfd_create("photo.raw", MFD_CLOEXEC);
	void *to = out >= 0 && ftruncate(out, off_t(bytes)) == 0
		? mmap(nullptr, bytes, PROT_WRITE, MAP_SHARED, out, 0) : MAP_FAILED;
	if (to != MAP_FAILED) {
		dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
		ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
		for (int y = 0; y < height; ++y)
			std::memcpy(static_cast<char *>(to) + pixelOffset + outRow * y,
				    static_cast<const char *>(in) + inRow * y, outRow);
		sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
		ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
		munmap(to, bytes);
	}
	munmap(in, inRow * height);
	if (to == MAP_FAILED) {
		if (out >= 0)
			::close(out);
		return;
	}
	std::lock_guard<std::mutex> hold(rawLock_);
	auto shot = rawShots_.find(frame);
	if (shot == rawShots_.end()) {
		::close(out);
		return;
	}
	shot->second.fd = out;
	shot->second.pixels = true;
	shot->second.header.width = uint32_t(width);
	shot->second.header.height = uint32_t(height);
	shot->second.header.stride = uint32_t(outRow);
	shot->second.header.pixelOffset = pixelOffset;
	if (shot->second.result)
		sendRaw(frame);
}

/* A result for a photo with a RAW: what it says of the picture, and once
 * the last part is in, the RAW goes if its pixels are there. */
void Bridge::rawResult(int32_t frame, int32_t partial, const camera_metadata_t *result)
{
	std::lock_guard<std::mutex> hold(rawLock_);
	auto found = rawShots_.find(frame);
	if (found == rawShots_.end())
		return;
	RawShot &shot = found->second;
	ocam_raw &h = shot.header;
	camera_metadata_ro_entry_t e;
	if (!find_camera_metadata_ro_entry(result, ANDROID_SENSOR_NEUTRAL_COLOR_POINT, &e) && e.count == 3 &&
	    e.type == TYPE_RATIONAL)
		for (int i = 0; i < 3; ++i)
			h.neutral[i] = e.data.r[i].denominator
				? float(e.data.r[i].numerator) / float(e.data.r[i].denominator) : 0.0f;
	if (!find_camera_metadata_ro_entry(result, ANDROID_SENSOR_DYNAMIC_BLACK_LEVEL, &e) && e.count == 4 &&
	    e.type == TYPE_FLOAT)
		std::copy(e.data.f, e.data.f + 4, h.black);
	if (!find_camera_metadata_ro_entry(result, ANDROID_SENSOR_DYNAMIC_WHITE_LEVEL, &e) && e.count &&
	    e.type == TYPE_INT32)
		h.white = float(e.data.i32[0]);
	if (!find_camera_metadata_ro_entry(result, ANDROID_SENSOR_SENSITIVITY, &e) && e.count)
		h.iso = e.data.i32[0];
	if (!find_camera_metadata_ro_entry(result, ANDROID_SENSOR_EXPOSURE_TIME, &e) && e.count)
		h.exposureNs = e.data.i64[0];
	if (!find_camera_metadata_ro_entry(result, ANDROID_LENS_FOCAL_LENGTH, &e) && e.count)
		h.focalLength = e.data.f[0];
	if (!find_camera_metadata_ro_entry(result, ANDROID_LENS_APERTURE, &e) && e.count)
		h.aperture = e.data.f[0];
	if (!find_camera_metadata_ro_entry(result, ANDROID_COLOR_CORRECTION_GAINS, &e) && e.count == 4)
		std::copy(e.data.f, e.data.f + 4, shot.gains);
	if (!find_camera_metadata_ro_entry(result, ANDROID_STATISTICS_LENS_SHADING_MAP, &e) && e.count &&
	    e.type == TYPE_FLOAT)
		shot.shading.assign(e.data.f, e.data.f + e.count);
	if (partial < partialCount_)
		return;
	shot.result = true;
	if (shot.pixels)
		sendRaw(frame);
}

/* Under rawLock_: the RAW's header and shading map into its memfd, and off. */
void Bridge::sendRaw(int32_t frame)
{
	RawShot &shot = rawShots_[frame];
	ocam_raw &h = shot.header;
	h.size = sizeof(ocam_raw);
	/* Without a neutral point: white balance's gains say the same */
	if (!h.neutral[0] && shot.gains[0] > 0 && shot.gains[3] > 0) {
		const float green = (shot.gains[1] + shot.gains[2]) / 2;
		h.neutral[0] = green / shot.gains[0];
		h.neutral[1] = 1;
		h.neutral[2] = green / shot.gains[3];
	}
	size_t total = h.pixelOffset + size_t(h.stride) * h.height;
	const size_t points = size_t(h.shadingWidth) * h.shadingHeight;
	if (points && shot.shading.size() == 4 * points) {
		h.shadingOffset = uint32_t((total + 15) & ~size_t(15));
		const size_t bytes = shot.shading.size() * sizeof(float);
		if (pwrite(shot.fd, shot.shading.data(), bytes, off_t(h.shadingOffset)) == ssize_t(bytes))
			total = h.shadingOffset + bytes;
		else
			h.shadingWidth = h.shadingHeight = 0;
	} else {
		h.shadingWidth = h.shadingHeight = 0;
	}
	if (pwrite(shot.fd, &h, sizeof(h), 0) == ssize_t(sizeof(h))) {
		ocam_msg msg = {};
		msg.type = OCAM_RAW;
		msg.i[0] = int32_t(total);
		send(msg, shot.fd);
	}
	::close(shot.fd);
	rawShots_.erase(frame);
}

void Bridge::aeState(int state)
{
	aeState_ = state;
	if (state == ANDROID_CONTROL_AE_STATE_PRECAPTURE)
		precaptureSeen_ = true;
}

/* The flash mode in a request's settings, on cameras with a flash. */
void Bridge::applyFlash(CameraMetadata &settings)
{
	if (!camera_ || !(camera_->flags & OCAM_HAS_FLASH))
		return;
	setEntry<uint8_t>(settings, ANDROID_CONTROL_AE_MODE,
			  { uint8_t(flash_ == OCAM_FLASH_AUTO ? ANDROID_CONTROL_AE_MODE_ON_AUTO_FLASH
				    : flash_ == OCAM_FLASH_ON ? ANDROID_CONTROL_AE_MODE_ON_ALWAYS_FLASH
				    : ANDROID_CONTROL_AE_MODE_ON) });
	setEntry<uint8_t>(settings, ANDROID_FLASH_MODE,
			  { uint8_t(flash_ == OCAM_FLASH_TORCH ? ANDROID_FLASH_MODE_TORCH
								: ANDROID_FLASH_MODE_OFF) });
}

/*
 * Pro mode's controls in a request's settings, after applyFlash(). ISO and
 * exposure time both by hand turn AE off; exposure alone is shutter priority
 * and ISO alone ISO priority: Qualcomm's iso_exp_priority, which CamX's AEC
 * applies with AE off, picking the other (with AE on it ignores them).
 * The viewfinder exposes at most kPreviewExposureNs, brightened with ISO; a
 * photo (STILL) takes the time asked for. White balance by hand is Qualcomm's
 * manual white balance in kelvin, focus by hand AF off at a distance.
 */
void Bridge::applyManual(CameraMetadata &settings, bool still)
{
	if (!camera_)
		return;
	const int mask = manualMask_ & camera_->manual;
	static const uint32_t priority =
		vendorTag("org.codeaurora.qcamera3.iso_exp_priority.select_priority", TYPE_INT32);
	static const uint32_t isoExp =
		vendorTag("org.codeaurora.qcamera3.iso_exp_priority.use_iso_exp_priority", TYPE_INT64);
	static const uint32_t isoValue =
		vendorTag("org.codeaurora.qcamera3.iso_exp_priority.use_iso_value", TYPE_INT32);
	auto clearPriority = [&] {
		for (uint32_t tag : { priority, isoExp, isoValue })
			if (tag)
				eraseEntry(settings, tag);
	};
	int64_t exposure = std::clamp(manualExposure_, camera_->exposureMin, camera_->exposureMax);
	int iso = std::clamp(manualIso_, camera_->isoMin, camera_->isoMax);
	/* Video (stock's Movie mode) exposes within its frames: no longer than
	 * a frame, made up with ISO likewise */
	const int64_t frame = 1000000000 / std::max(videoFps_, 1);
	const int64_t longest = video_ ? frame : still ? camera_->exposureMax : kPreviewExposureNs;
	if (exposure > longest) {
		iso = static_cast<int>(std::min<int64_t>(camera_->isoMax, int64_t(iso) * exposure / longest));
		exposure = longest;
	}
	if ((mask & OCAM_MANUAL_ISO) && (mask & OCAM_MANUAL_EXPOSURE)) {
		clearPriority();
		setEntry<uint8_t>(settings, ANDROID_CONTROL_AE_MODE, { ANDROID_CONTROL_AE_MODE_OFF });
		setEntry<int32_t>(settings, ANDROID_SENSOR_SENSITIVITY, { iso });
		setEntry<int64_t>(settings, ANDROID_SENSOR_EXPOSURE_TIME, { exposure });
		setEntry<int64_t>(settings, ANDROID_SENSOR_FRAME_DURATION,
				  { video_ ? frame : std::max<int64_t>(exposure, 33333333) });
	} else {
		eraseEntry(settings, ANDROID_SENSOR_SENSITIVITY);
		eraseEntry(settings, ANDROID_SENSOR_EXPOSURE_TIME);
		eraseEntry(settings, ANDROID_SENSOR_FRAME_DURATION);
		if ((mask & OCAM_MANUAL_EXPOSURE) && priority && isoExp) {
			setEntry<uint8_t>(settings, ANDROID_CONTROL_AE_MODE, { ANDROID_CONTROL_AE_MODE_OFF });
			setEntry<int32_t>(settings, priority, { 1 });		/* exposure time */
			setEntry<int64_t>(settings, isoExp, { exposure });
		} else if ((mask & OCAM_MANUAL_ISO) && priority && isoExp && isoValue) {
			setEntry<uint8_t>(settings, ANDROID_CONTROL_AE_MODE, { ANDROID_CONTROL_AE_MODE_OFF });
			setEntry<int32_t>(settings, priority, { 0 });		/* ISO */
			setEntry<int64_t>(settings, isoExp, { 8 });		/* ISO by value */
			setEntry<int32_t>(settings, isoValue, { iso });
		} else {
			clearPriority();
		}
	}
	setEntry<int32_t>(settings, ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION,
			  { (mask & OCAM_MANUAL_EV) ? std::clamp(manualEv_, camera_->evMin, camera_->evMax) : 0 });
	/* White balance by hand: the colour gains and transform for the
	 * temperature (Qualcomm's manual white balance in kelvin, which this HAL
	 * lists, changed nothing) */
	float gains[4], transform[9];
	if ((mask & OCAM_MANUAL_WB) &&
	    kelvinBalance(*camera_, std::clamp(manualKelvin_, camera_->kelvinMin, camera_->kelvinMax), gains,
			  transform)) {
		std::vector<camera_metadata_rational_t> rational(9);
		for (int i = 0; i < 9; i++)
			rational[i] = { int32_t(std::lround(transform[i] * 10000)), 10000 };
		setEntry<uint8_t>(settings, ANDROID_CONTROL_AWB_MODE, { ANDROID_CONTROL_AWB_MODE_OFF });
		setEntry<uint8_t>(settings, ANDROID_COLOR_CORRECTION_MODE,
				  { ANDROID_COLOR_CORRECTION_MODE_TRANSFORM_MATRIX });
		setEntry<float>(settings, ANDROID_COLOR_CORRECTION_GAINS,
				std::vector<float>(gains, gains + 4));
		setEntry<camera_metadata_rational_t>(settings, ANDROID_COLOR_CORRECTION_TRANSFORM, rational);
	} else {
		setEntry<uint8_t>(settings, ANDROID_CONTROL_AWB_MODE, { ANDROID_CONTROL_AWB_MODE_AUTO });
		setEntry<uint8_t>(settings, ANDROID_COLOR_CORRECTION_MODE,
				  { uint8_t(still ? ANDROID_COLOR_CORRECTION_MODE_HIGH_QUALITY
						  : ANDROID_COLOR_CORRECTION_MODE_FAST) });
		eraseEntry(settings, ANDROID_COLOR_CORRECTION_GAINS);
		eraseEntry(settings, ANDROID_COLOR_CORRECTION_TRANSFORM);
	}
	if (mask & OCAM_MANUAL_FOCUS) {
		setEntry<uint8_t>(settings, ANDROID_CONTROL_AF_MODE, { ANDROID_CONTROL_AF_MODE_OFF });
		setEntry<float>(settings, ANDROID_LENS_FOCUS_DISTANCE,
				{ std::clamp(manualFocus_, 0.0f, camera_->focusMax) });
	} else {
		eraseEntry(settings, ANDROID_LENS_FOCUS_DISTANCE);
	}
}

/* What the camera exposes with now, to the client a few times a second */
void Bridge::exposure(const camera_metadata_t *result)
{
	const auto now = std::chrono::steady_clock::now();
	if (now - exposureSent_ < std::chrono::milliseconds(250) || client_ < 0)
		return;
	static const uint32_t cct = vendorTag("org.quic.camera2.statsconfigs.AWBFrameControlCCT", TYPE_INT32);
	camera_metadata_ro_entry_t e;
	ocam_msg msg = {};
	msg.type = OCAM_EXPOSURE;
	if (!find_camera_metadata_ro_entry(result, ANDROID_SENSOR_SENSITIVITY, &e) && e.count)
		msg.i[0] = e.data.i32[0];
	if (cct && !find_camera_metadata_ro_entry(result, cct, &e) && e.count)
		msg.i[1] = e.data.i32[0];
	if (!find_camera_metadata_ro_entry(result, ANDROID_SENSOR_EXPOSURE_TIME, &e) && e.count)
		msg.t = e.data.i64[0];
	if (!find_camera_metadata_ro_entry(result, ANDROID_LENS_FOCUS_DISTANCE, &e) && e.count)
		msg.f[0] = e.data.f[0];
	if (!msg.i[0] && !msg.t)
		return;
	exposureSent_ = now;
	send(msg);
}

void Bridge::focusState(int state)
{
	if (focusState_.exchange(state) == state)
		return;
	ocam_msg msg = {};
	msg.type = OCAM_FOCUS_STATE;
	msg.i[0] = state;
	send(msg);
}

bool Bridge::open(int index, int width, int height, bool video, int videoWidth, int videoHeight,
		  int fps, int options)
{
	/* options: the stabilisation level, | OCAM_OPEN_NIGHT for night video,
	 * | OCAM_OPEN_LAPSE for time-lapse */
	const int stabilization = options & 3;
	bool stabilize = stabilization > 0;
	close();
	if (index < 0 || index >= static_cast<int>(cameras_.size()))
		return false;
	const int asked = index;
	/* 8K: stock's 8K mode on the main lens's physical camera, at 30 fps. */
	const bool eightK = video && videoWidth == 7680 && videoHeight == 4320 && fps == 30 &&
		(cameras_[index].flags & OCAM_VIDEO_8K) && cameras_[index].slowMotion >= 0;
	if (((video && fps >= 120) || eightK) && cameras_[index].slowMotion >= 0)
		index = cameras_[index].slowMotion;
	const Camera &camera = cameras_[index];
	/* What the camera offers of the video asked for; 1080p30 otherwise. */
	if (!video || (!eightK && !(videoWidth == 3840 && videoHeight == 2160 && (camera.flags & OCAM_VIDEO_4K)))) {
		videoWidth = kVideoWidth;
		videoHeight = kVideoHeight;
	}
	/* Slow motion: the HAL's constrained high-speed mode, both streams the
	 * same size (see highSpeedSize()), without stabilisation. */
	const int highSpeedFlag = fps == 120 ? OCAM_VIDEO_120 : fps == 240 ? OCAM_VIDEO_240
				: fps == 480 ? OCAM_VIDEO_480 : 0;
	highSpeed_ = video && highSpeedFlag && (camera.flags & highSpeedFlag) ? fps : 0;
	if (highSpeed_) {
		highSpeedSize(fps, &videoWidth, &videoHeight);
		width = videoWidth;
		height = videoHeight;
		stabilize = false;
	} else if (fps != 60 || !(camera.flags & OCAM_VIDEO_60)) {
		fps = 30;
	}
	/* Time-lapse: stock's fastvideo mode (camera_unit_config: operation mode
	 * 0x800C, | 0x0300 for its FOV correction, which stock turns on outside
	 * hyperlapse), 30 fps without stabilisation; the client keeps one frame
	 * in so many. Stabilised, the video mode's session and EIS instead
	 * (stock's hyperlapse picks its frames in APS, see the docs). */
	const bool lapse = video && (options & OCAM_OPEN_LAPSE) && !highSpeed_ && !eightK &&
		(camera.flags & OCAM_VIDEO_LAPSE);
	if (lapse)
		fps = 30;
	stabilize = stabilize && (camera.flags & OCAM_VIDEO_STABILIZE);
	const bool fovc = lapse && !stabilize;
	/* Stock's ultra steady: super stabilisation, 1080p30 only (its EIS crops
	 * more: 1.43 against 1.25). */
	/* Night video (stock's nightvideo feature, operation mode 0x80a2): 30 fps,
	 * brighter and cleaner in low light, without the stabilisation crop. */
	const bool night = video && (options & OCAM_OPEN_NIGHT) && !highSpeed_ && !eightK && fps == 30 &&
		(camera.flags & OCAM_VIDEO_NIGHT) && !lapse;
	const bool superSteady = stabilize && stabilization == 2 && !highSpeed_ && fps == 30 &&
		videoWidth == kVideoWidth && !night && !lapse;
	std::shared_ptr<ICameraDevice> device;
	if (!provider_->getCameraDeviceInterface(camera.id, &device).isOk() || !device)
		return false;
	const camera_metadata_t *c = metadata(camera.characteristics);
	managed_ = halBufferManagement(c);
	int jpegWidth = 0, jpegHeight = 0;
	camera_metadata_ro_entry_t e;
	if (!largest(c, kJpeg, &jpegWidth, &jpegHeight) ||
	    find_camera_metadata_ro_entry(c, ANDROID_JPEG_MAX_SIZE, &e) || !e.count)
		return false;
	jpegBytes_ = e.data.i32[0];

	callback_ = ndk::SharedRefBase::make<Callback>();
	callback_->bridge = this;
	/* No other camera opens or closes in the lab until this one is
	 * configured (see HalTransition) */
	auto transition = std::make_unique<HalTransition>("bridge open");
	auto opening = std::chrono::steady_clock::now();
	if (!device->open(callback_, &session_).isOk() || !session_)
		return false;
	if (!callback_->resultQueue.open(session_))
		std::fprintf(stderr, "cam-bridge: no result metadata queue; results come inline\n");
	std::fprintf(stderr, "cam-bridge: camera %d opened in %.1f s\n", index,
		     std::chrono::duration<double>(std::chrono::steady_clock::now() - opening).count());
	{
		std::lock_guard<std::mutex> hold(settingsLock_);
		if (!session_->constructDefaultRequestSettings(
			video ? RequestTemplate::VIDEO_RECORD : RequestTemplate::PREVIEW, &viewfinder_).isOk() ||
		    !session_->constructDefaultRequestSettings(RequestTemplate::STILL_CAPTURE, &still_).isOk())
			return false;
		if (video) {
			setI32(viewfinder_, ANDROID_CONTROL_AE_TARGET_FPS_RANGE, { fps, fps });
			setEntry<uint8_t>(viewfinder_, ANDROID_CONTROL_VIDEO_STABILIZATION_MODE,
					  { uint8_t(stabilize ? ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_ON
							      : ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF) });
		}
		/* Slow motion asks for the light processing Android's high-speed
		 * apps ask for (no noise reduction, edges or face detection, fast
		 * tonemap and shading): CamX served 26-28 of the 60 batch triggers
		 * a second at 120 fps without it, 37 with it, 34 at 240 (13-26). */
		if (highSpeed_) {
			setEntry<uint8_t>(viewfinder_, ANDROID_NOISE_REDUCTION_MODE, { ANDROID_NOISE_REDUCTION_MODE_OFF });
			setEntry<uint8_t>(viewfinder_, ANDROID_EDGE_MODE, { ANDROID_EDGE_MODE_OFF });
			setEntry<uint8_t>(viewfinder_, ANDROID_STATISTICS_FACE_DETECT_MODE,
					  { ANDROID_STATISTICS_FACE_DETECT_MODE_OFF });
			setEntry<uint8_t>(viewfinder_, ANDROID_HOT_PIXEL_MODE, { ANDROID_HOT_PIXEL_MODE_FAST });
			setEntry<uint8_t>(viewfinder_, ANDROID_COLOR_CORRECTION_ABERRATION_MODE,
					  { ANDROID_COLOR_CORRECTION_ABERRATION_MODE_OFF });
			setEntry<uint8_t>(viewfinder_, ANDROID_TONEMAP_MODE, { ANDROID_TONEMAP_MODE_FAST });
			setEntry<uint8_t>(viewfinder_, ANDROID_SHADING_MODE, { ANDROID_SHADING_MODE_FAST });
		}
		dirty_ = true;
		triggered_ = photoWanted_ = precapturing_ = false;
	}
	StreamConfiguration config;
	config.streams = { outputStream(OCAM_STREAM_VIEWFINDER, width, height, PixelFormat::YCBCR_420_888,
					BufferUsage::GPU_TEXTURE, Dataspace::JFIF),
			   video ? outputStream(OCAM_STREAM_VIDEO, videoWidth, videoHeight,
						highSpeed_ ? PixelFormat::IMPLEMENTATION_DEFINED
							   : PixelFormat::YCBCR_420_888,
						static_cast<BufferUsage>(static_cast<int64_t>(BufferUsage::VIDEO_ENCODER) |
									 (highSpeed_ ? kUsageUbwc : 0)),
						Dataspace::BT709)
				 : outputStream(OCAM_STREAM_PHOTO, jpegWidth, jpegHeight, PixelFormat::BLOB,
						BufferUsage::CPU_READ_OFTEN, Dataspace::JFIF) };
	config.operationMode = highSpeed_ ? StreamConfigurationMode::CONSTRAINED_HIGH_SPEED_MODE
				    : StreamConfigurationMode::NORMAL_MODE;
	/* Stock's video sessions (camera_unit_config: video_mode 0x800b, 0x8021 at
	 * 60 fps): OPLUS's video pipeline, its stabilisation (EIS) included. With
	 * the standard mode the HAL builds no stabilisation at all. 60 fps takes
	 * 0x800b too: in 0x8021 the OFE's geometry pass takes the sensor for
	 * stock's DCG 60 fps mode (4096x2304, isEnableDCG60FPSMap) while the HAL
	 * runs the 4:3 one (res 2, 4096x3072), and the bottom quarter of every
	 * frame came out smeared ("Sensor size mismatches OFE input size");
	 * 0x800b at 60 fps keeps the 4:3 mode consistent: 60 fps, clean. */
	if (video && !highSpeed_)
		config.operationMode = static_cast<StreamConfigurationMode>(0x800b);
	/* Ultra steady (feature_operation_mode stabilization: super_stabilization
	 * 0x8028, super_stabilization_front 0x802B). */
	if (video && superSteady)
		config.operationMode = static_cast<StreamConfigurationMode>(camera.facing ? 0x802B : 0x8028);
	if (night)
		config.operationMode = static_cast<StreamConfigurationMode>(0x80a2);
	if (fovc)
		config.operationMode = static_cast<StreamConfigurationMode>(0x830C);
	if (eightK)
		config.operationMode = static_cast<StreamConfigurationMode>(0x80A9);
	if (video) {
		/* the sensor mode follows the session's frame rate and stabilisation */
		config.sessionParams = emptySettings();
		setI32(config.sessionParams, ANDROID_CONTROL_AE_TARGET_FPS_RANGE, { fps, fps });
		setEntry<uint8_t>(config.sessionParams, ANDROID_CONTROL_VIDEO_STABILIZATION_MODE,
				  { uint8_t(stabilize ? ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_ON
						      : ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF) });
		if (fovc) {
			setText(config.sessionParams, "com.oplus.configure.fastvideo.hyperLapse", "off");
			setText(config.sessionParams, "com.oplus.configure.video.fovc", "on");
		}
		/* CamX takes a 7680x4320 stream only from the system camera
		 * ([PackageName Group] SystemCamera); as that, the lab's
		 * CameraHWConfiguration must not let OPLUS's health monitor kill
		 * the provider nor start its OIS data monitor (see the docs). */
		if (eightK)
			setText(config.sessionParams, "com.oplus.packageName", "com.oplus.camera");
	}
	/* Photos while recording (stock's video_recorder_snapshot_case): the
	 * JPEG stream beside the video one, where the HAL takes it. */
	const bool wantSnapshot = video && !highSpeed_ && !eightK;
	if (wantSnapshot)
		config.streams.push_back(outputStream(OCAM_STREAM_PHOTO, jpegWidth, jpegHeight,
						      PixelFormat::BLOB, BufferUsage::CPU_READ_OFTEN,
						      Dataspace::JFIF));
	/* Each photo's RAW beside it, where asked */
	const bool wantRaw = !video && (options & OCAM_OPEN_RAW) && (camera.flags & OCAM_HAS_RAW);
	if (wantRaw)
		config.streams.push_back(outputStream(OCAM_STREAM_RAW, camera.rawWidth, camera.rawHeight,
						      PixelFormat::RAW16, BufferUsage::CPU_READ_OFTEN,
						      Dataspace::ARBITRARY));
	std::vector<HalStream> halStreams;
	bool configured = session_->configureStreams(config, &halStreams).isOk() &&
		halStreams.size() == config.streams.size();
	if (!configured && wantRaw) {
		std::fprintf(stderr, "cam-bridge: no RAW in this session\n");
		config.streams.pop_back();
		halStreams.clear();
		configured = session_->configureStreams(config, &halStreams).isOk() &&
			halStreams.size() == config.streams.size();
	}
	raw_ = wantRaw && configured && config.streams.size() == 3;
	partialCount_ = 1;
	if (!find_camera_metadata_ro_entry(c, ANDROID_REQUEST_PARTIAL_RESULT_COUNT, &e) && e.count)
		partialCount_ = std::max(1, e.data.i32[0]);
	if (!configured && wantSnapshot) {
		std::fprintf(stderr, "cam-bridge: no photos while recording in this session\n");
		config.streams.pop_back();
		halStreams.clear();
		configured = session_->configureStreams(config, &halStreams).isOk() &&
			halStreams.size() == config.streams.size();
	}
	snapshot_ = wantSnapshot && config.streams.size() == 3;
	if (!configured) {
		/* a video format the HAL takes back: the default one instead */
		if (video && (videoWidth != kVideoWidth || fps != 30 || stabilize || night || lapse)) {
			std::fprintf(stderr, "cam-bridge: %dx%d at %d fps%s%s refused, 1080p30 instead\n",
				     videoWidth, videoHeight, fps, stabilize ? " stabilised" : "",
				     night ? " night" : lapse ? " time-lapse" : "");
			transition.reset();
			return open(asked, width, height, video, 0, 0, 0, false);
		}
		return false;
	}
	transition.reset();
	for (const HalStream &hal : halStreams) {
		Pool *pool = &callback_->pools[hal.id];
		const bool ok = hal.id == OCAM_STREAM_VIEWFINDER
			? allocate(hal, width, height, managed_, pool, kClientBuffers)
			: hal.id == OCAM_STREAM_VIDEO
			? allocate(hal, videoWidth, videoHeight, managed_, pool, kVideoClientBuffers,
				   static_cast<int>(std::max<int64_t>(
					   2 * kVideoClientBuffers,
					   kVideoPoolBytes / (int64_t(videoWidth) * videoHeight * 3 / 2))))
			: hal.id == OCAM_STREAM_RAW
			? allocate(hal, camera.rawWidth, camera.rawHeight, managed_, pool, 0, 4)
			: allocate(hal, jpegBytes_, 1, managed_, pool);
		if (!ok)
			return false;
	}
	camera_ = &camera;
	videoFps_ = video ? fps : 30;
	videoBatch_ = 0;
	for (const HalStream &hal : halStreams)
		if (hal.id == OCAM_STREAM_VIDEO)
			videoBatch_ = compressedFrames(hal.overrideFormat);
	if (eightK)
		CpuFloor::raise(kEightKFloorKHz);
	video_ = video;
	{
		std::lock_guard<std::mutex> hold(settingsLock_);
		applyFlash(viewfinder_);
		applyManual(viewfinder_, false);
	}
	recording_ = false;
	focusState_ = -1;

	const int stride = callback_->pools[0].allocation.stride;
	ocam_msg msg = {};
	msg.type = OCAM_OPENED;
	msg.i[0] = width;
	msg.i[1] = height;
	msg.i[2] = stride;
	msg.i[3] = stride * align(height, 64);	/* stock's chroma plane: rows to 64 */
	msg.i[4] = static_cast<int32_t>(kNV21);
	msg.i[5] = video && !snapshot_ ? 0 : jpegWidth;
	msg.i[6] = video && !snapshot_ ? 0 : jpegHeight;
	msg.i[7] = raw_;
	send(msg);
	if (video) {
		const int videoStride = callback_->pools[OCAM_STREAM_VIDEO].allocation.stride;
		ocam_msg layout = {};
		layout.type = OCAM_VIDEO_OPENED;
		layout.i[0] = videoWidth;
		layout.i[1] = videoHeight;
		layout.i[2] = videoStride;
		/* Venus NV12, as the encoder lays it out too: luma rows to 32
		 * (64 above only matched at 1080p and 4K; 8K's buffer is 4320
		 * rows of luma, 720p's 736). */
		layout.i[3] = videoStride * align(videoHeight, 32);
		layout.i[4] = static_cast<int32_t>(kNV12);	/* the encoder's order */
		layout.i[5] = fps;
		layout.i[6] = (superSteady ? 2 : stabilize) | (night ? OCAM_OPEN_NIGHT : 0) |
			      (lapse ? OCAM_OPEN_LAPSE : 0);
		if (videoBatch_) {
			/* Compressed, the frames one after another, each in its
			 * share of the buffer */
			const int fd = callback_->pools[OCAM_STREAM_VIDEO].allocation.buffers[0].fds[0].get();
			layout.i[3] = static_cast<int32_t>(lseek(fd, 0, SEEK_END) / videoBatch_);
			layout.i[4] = static_cast<int32_t>(OCAM_FOURCC_Q08C);
			layout.i[7] = videoBatch_;
		}
		std::fprintf(stderr, "cam-bridge: video %dx%d at %d fps%s, %sstabilised%s%s%s\n", videoWidth,
			     videoHeight, fps, highSpeed_ ? " (slow motion)" : "", stabilize ? "" : "not ",
			     superSteady ? " (ultra steady)" : "", night ? ", night video" : "",
			     lapse ? ", time-lapse" : "");
		if (highSpeed_)
			std::fprintf(stderr, "cam-bridge: slow motion: %d frames a buffer of %d bytes each\n",
				     videoBatch_, layout.i[3]);
		send(layout);
	}

	running_ = true;
	loop_ = std::thread([this] { loop(); });
	return true;
}

bool Bridge::close()
{
	bool released = true;
	running_ = false;
	if (loop_.joinable())
		loop_.join();
	if (session_) {
		HalTransition transition("bridge close");
		const bool flushed = session_->flush().isOk();
		released = session_->close().isOk() && flushed;
	}
	session_.reset();
	callback_.reset();
	camera_ = nullptr;
	CpuFloor::drop();
	{
		std::lock_guard<std::mutex> hold(rawLock_);
		for (auto &[frame, shot] : rawShots_)
			if (shot.fd >= 0)
				::close(shot.fd);
		rawShots_.clear();
		raw_ = false;
	}
	std::lock_guard<std::mutex> hold(sentLock_);
	sent_.clear();
	return released;
}

/* Requests, one after another while the camera is open: the viewfinder's,
 * a photo's when one is wanted, settings only when they change. */
void Bridge::loop()
{
	/* Slow motion goes in bursts of a thirtieth of a second, as Android's
	 * high-speed request lists: each request one of the HAL's batches (a
	 * compressed buffer of fps / 60 frames; one frame where the buffers are
	 * not compressed, the HAL then filling a frame in so many). The video
	 * stream is in every request and paces them, the viewfinder in a
	 * burst's first; as many in flight as the HAL holds video buffers. */
	const int paced = highSpeed_ ? OCAM_STREAM_VIDEO : OCAM_STREAM_VIEWFINDER;
	const int burst = highSpeed_ ? std::max(1, highSpeed_ / 30 / std::max(videoBatch_, 1)) : 1;
	const int pool = static_cast<int>(callback_->pools[paced].allocation.buffers.size());
	const int inFlight = highSpeed_ ? std::max(pool - kVideoClientBuffers, 2 * burst) : 2 * pool;
	const bool stats = getenv("OCAM_STATS");
	auto statsAt = std::chrono::steady_clock::now();
	for (int frame = 0; running_; frame += burst) {
		if (stats && std::chrono::steady_clock::now() - statsAt > std::chrono::seconds(2)) {
			statsAt = std::chrono::steady_clock::now();
			std::lock_guard<std::mutex> hold(callback_->lock);
			std::fprintf(stderr, "cam-bridge: frame %d; viewfinder sent %d back %d free %zu; video sent %d back %d free %zu\n",
				     frame, sentCount_[0].load(), backCount_[0].load(), callback_->pools[0].free.size(),
				     sentCount_[2].load(), backCount_[2].load(),
				     callback_->pools.count(2) ? callback_->pools[2].free.size() : 0);
		}
		{
			std::unique_lock<std::mutex> hold(callback_->lock);
			while (running_ && frame + burst - 1 - callback_->pools[paced].completed >= inFlight)
				callback_->changed.wait_for(hold, std::chrono::milliseconds(200));
		}
		if (!running_)
			break;
		CameraMetadata settings;
		bool send = false, photo = false;
		{
			std::lock_guard<std::mutex> hold(settingsLock_);
			const bool flashPhoto = photoWanted_ && !video_ && camera_ &&
				(camera_->flags & OCAM_HAS_FLASH) &&
				(flash_ == OCAM_FLASH_AUTO || flash_ == OCAM_FLASH_ON);
			const auto now = std::chrono::steady_clock::now();
			if (flashPhoto && !precapturing_) {
				/* A flash photo meters with the pre-flash first: the
				 * trigger once, then the still when AE has been through
				 * PRECAPTURE (or after 2 s). */
				settings = viewfinder_;
				setEntry<uint8_t>(settings, ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER,
						  { ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER_START });
				precapturing_ = true;
				precaptureSeen_ = false;
				precaptureAt_ = now;
				dirty_ = true;	/* the viewfinder's settings (trigger IDLE) next */
				send = true;
			} else if (photoWanted_ && !video_ &&
				   (!flashPhoto ||
				    (precaptureSeen_ && aeState_ != ANDROID_CONTROL_AE_STATE_PRECAPTURE) ||
				    now - precaptureAt_ > std::chrono::seconds(2))) {
				precapturing_ = false;
				settings = still_;
				applyFlash(settings);
				applyManual(settings, true);
				camera_metadata_ro_entry_t e;
				const camera_metadata_t *v = metadata(viewfinder_);
				/* The viewfinder's zoom and focus, the photo's orientation */
				if (!find_camera_metadata_ro_entry(v, ANDROID_CONTROL_ZOOM_RATIO, &e) && e.count)
					setEntry<float>(settings, ANDROID_CONTROL_ZOOM_RATIO, { e.data.f[0] });
				if (!find_camera_metadata_ro_entry(v, ANDROID_CONTROL_AF_MODE, &e) && e.count &&
				    e.data.u8[0] == ANDROID_CONTROL_AF_MODE_AUTO) {
					setEntry<uint8_t>(settings, ANDROID_CONTROL_AF_MODE,
							  { ANDROID_CONTROL_AF_MODE_AUTO });
					if (!find_camera_metadata_ro_entry(v, ANDROID_CONTROL_AF_REGIONS, &e))
						setEntry<int32_t>(settings, ANDROID_CONTROL_AF_REGIONS,
								  std::vector<int32_t>(e.data.i32, e.data.i32 + e.count));
				}
				setEntry<int32_t>(settings, ANDROID_JPEG_ORIENTATION, { orientation_ });
				setEntry<uint8_t>(settings, ANDROID_JPEG_QUALITY, { 95 });
				/* the lens's shading, for the RAW's DNG */
				if (raw_)
					setEntry<uint8_t>(settings, ANDROID_STATISTICS_LENS_SHADING_MAP_MODE,
							  { ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_ON });
				photoWanted_ = false;
				dirty_ = true;	/* the viewfinder's settings again after it */
				send = photo = true;
			} else if (photoWanted_ && video_ && snapshot_) {
				/* A photo while recording: the video's own settings
				 * (zoom, focus, frame rate), as a video snapshot */
				settings = viewfinder_;
				setEntry<uint8_t>(settings, ANDROID_CONTROL_CAPTURE_INTENT,
						  { ANDROID_CONTROL_CAPTURE_INTENT_VIDEO_SNAPSHOT });
				setEntry<int32_t>(settings, ANDROID_JPEG_ORIENTATION, { orientation_ });
				setEntry<uint8_t>(settings, ANDROID_JPEG_QUALITY, { 95 });
				photoWanted_ = false;
				dirty_ = true;
				send = photo = true;
			} else if (dirty_) {
				settings = viewfinder_;
				dirty_ = false;
				send = true;
				if (triggered_) {
					/* A trigger goes out once: the next request says IDLE */
					setEntry<uint8_t>(viewfinder_, ANDROID_CONTROL_AF_TRIGGER,
							  { ANDROID_CONTROL_AF_TRIGGER_IDLE });
					triggered_ = false;
					dirty_ = true;
				}
			}
		}
		std::vector<Ask> asks(burst);
		for (int i = 0; i < burst; i++) {
			asks[i].frame = frame + i;
			/* settings once a burst: the HAL holds them for the rest */
			asks[i].settings = send && !i ? &settings : nullptr;
			if (!i)
				asks[i].streams.push_back(OCAM_STREAM_VIEWFINDER);
			if (photo && !i)
				asks[i].streams.push_back(OCAM_STREAM_PHOTO);
			if (photo && !i && raw_ && !video_) {
				asks[i].streams.push_back(OCAM_STREAM_RAW);
				std::lock_guard<std::mutex> hold(rawLock_);
				RawShot &shot = rawShots_[asks[i].frame];
				rawStatic(*camera_, &shot.header);
				shot.header.orientation = orientation_;
			}
			/* The video stream in every request, recording or not (frames
			 * go back at once while not): OPLUS's video pipeline stalls
			 * without it, and its flush then times out on close and leaves
			 * the camera open in the HAL until the provider restarts. */
			if (video_)
				asks[i].streams.push_back(OCAM_STREAM_VIDEO);
		}
		if (!submit(session_, callback_, managed_, asks)) {
			ocam_msg msg = {};
			msg.type = OCAM_ERROR;
			std::snprintf(msg.text, sizeof(msg.text), "the camera stopped taking requests");
			this->send(msg);
			break;
		}
	}
}

void Bridge::focus(bool on, float x, float y)
{
	std::lock_guard<std::mutex> hold(settingsLock_);
	if (!camera_)
		return;
	if (manualMask_ & OCAM_MANUAL_FOCUS)
		return;	/* focus by hand: a tap does not refocus */
	if (on) {
		/* A box an eighth of the frame wide around the point, in the sensor's
		 * active array (the zoomed view's, with the zoom ratio). */
		const int w = camera_->activeWidth, h = camera_->activeHeight;
		const int half = std::max(w, h) / 16;
		const int cx = static_cast<int>(std::clamp(x, 0.0f, 1.0f) * w);
		const int cy = static_cast<int>(std::clamp(y, 0.0f, 1.0f) * h);
		std::vector<int32_t> region = { std::max(0, cx - half), std::max(0, cy - half),
						std::min(w - 1, cx + half), std::min(h - 1, cy + half), 1000 };
		setEntry<uint8_t>(viewfinder_, ANDROID_CONTROL_AF_MODE, { ANDROID_CONTROL_AF_MODE_AUTO });
		setEntry<int32_t>(viewfinder_, ANDROID_CONTROL_AF_REGIONS, region);
		setEntry<int32_t>(viewfinder_, ANDROID_CONTROL_AE_REGIONS, region);
		setEntry<uint8_t>(viewfinder_, ANDROID_CONTROL_AF_TRIGGER,
				  { ANDROID_CONTROL_AF_TRIGGER_START });
	} else {
		std::vector<int32_t> none = { 0, 0, 0, 0, 0 };
		setEntry<uint8_t>(viewfinder_, ANDROID_CONTROL_AF_MODE,
				  { ANDROID_CONTROL_AF_MODE_CONTINUOUS_PICTURE });
		setEntry<int32_t>(viewfinder_, ANDROID_CONTROL_AF_REGIONS, none);
		setEntry<int32_t>(viewfinder_, ANDROID_CONTROL_AE_REGIONS, none);
		setEntry<uint8_t>(viewfinder_, ANDROID_CONTROL_AF_TRIGGER,
				  { ANDROID_CONTROL_AF_TRIGGER_CANCEL });
	}
	triggered_ = true;
	dirty_ = true;
}

void Bridge::handle(const ocam_msg &msg)
{
	switch (msg.type) {
	case OCAM_LIST:
		for (size_t index = 0; index < cameras_.size(); index++) {
			const Camera &camera = cameras_[index];
			ocam_msg out = {};
			out.type = OCAM_CAMERA;
			out.i[0] = static_cast<int32_t>(index);
			out.i[1] = camera.facing;
			out.i[2] = camera.orientation;
			out.i[3] = camera.flags;
			out.f[0] = camera.zoomMin;
			out.f[1] = camera.zoomMax;
			out.f[2] = camera.stockZoomMin;
			out.f[3] = camera.stockZoomMax;
			std::snprintf(out.text, sizeof(out.text), "%s", camera.name.c_str());
			send(out);
			ocam_msg caps = {};
			caps.type = OCAM_MANUAL_CAPS;
			caps.i[0] = static_cast<int32_t>(index);
			caps.i[1] = camera.isoMin;
			caps.i[2] = camera.isoMax;
			caps.i[3] = camera.kelvinMin;
			caps.i[4] = camera.kelvinMax;
			caps.i[5] = camera.evMin;
			caps.i[6] = camera.evMax;
			caps.i[7] = camera.manual;
			caps.t = camera.exposureMax;
			caps.f[0] = float(camera.exposureMin);
			caps.f[1] = camera.focusMax;
			caps.f[2] = camera.evStep;
			send(caps);
		}
		{
			ocam_msg end = {};
			end.type = OCAM_LIST_END;
			end.i[0] = static_cast<int32_t>(cameras_.size());
			send(end);
		}
		break;
	case OCAM_OPEN:
		if (!open(msg.i[0], msg.i[1], msg.i[2], msg.i[3] != 0, msg.i[4], msg.i[5], msg.i[6],
			  msg.i[7])) {
			close();
			ocam_msg out = {};
			out.type = OCAM_ERROR;
			std::snprintf(out.text, sizeof(out.text), "camera %d did not open", msg.i[0]);
			send(out);
		}
		break;
	case OCAM_RELEASE: {
		std::lock_guard<std::mutex> hold(sentLock_);
		if (callback_ && sent_.count(int64_t(msg.i[1]) << 32 | msg.i[0])) {
			callback_->giveBack(msg.i[1], msg.i[0]);
			if (msg.i[1] >= 0 && msg.i[1] < 3)
				backCount_[msg.i[1]]++;
		}
		break;
	}
	case OCAM_RECORD: {
		recording_ = video_ && msg.i[0] != 0;
		/* A panorama's sweep: exposure and white balance held for it */
		std::lock_guard<std::mutex> hold(settingsLock_);
		if (camera_) {
			const uint8_t lock = recording_ && msg.i[1] ? 1 : 0;
			setEntry<uint8_t>(viewfinder_, ANDROID_CONTROL_AE_LOCK, { lock });
			setEntry<uint8_t>(viewfinder_, ANDROID_CONTROL_AWB_LOCK, { lock });
			dirty_ = true;
		}
		break;
	}
	case OCAM_FOCUS:
		focus(msg.i[0] != 0, msg.f[0], msg.f[1]);
		break;
	case OCAM_ZOOM: {
		std::lock_guard<std::mutex> hold(settingsLock_);
		if (camera_ && std::isfinite(msg.f[0])) {
			const bool stockPhoto = msg.i[0] == 1 && !video_ && camera_->stockZoomMax > 0;
			float ratio = std::clamp(msg.f[0], stockPhoto ? camera_->stockZoomMin : camera_->zoomMin,
			                        stockPhoto ? camera_->stockZoomMax : camera_->zoomMax);
			setEntry<float>(viewfinder_, ANDROID_CONTROL_ZOOM_RATIO, { ratio });
			dirty_ = true;
		}
		break;
	}
	case OCAM_CAPTURE: {
		std::lock_guard<std::mutex> hold(settingsLock_);
		if (camera_ && video_ && !snapshot_) {
			ocam_msg error = {};
			error.type = OCAM_ERROR;
			std::snprintf(error.text, sizeof(error.text), "no photos while recording here");
			send(error);
		} else if (camera_) {
			orientation_ = ((msg.i[0] % 360) + 360) % 360;
			photoWanted_ = true;
		}
		break;
	}
	case OCAM_FLASH: {
		std::lock_guard<std::mutex> hold(settingsLock_);
		flash_ = std::clamp(msg.i[0], int(OCAM_FLASH_OFF), int(OCAM_FLASH_TORCH));
		if (camera_) {
			applyFlash(viewfinder_);
			applyManual(viewfinder_, false);
			dirty_ = true;
		}
		break;
	}
	case OCAM_MANUAL: {
		std::lock_guard<std::mutex> hold(settingsLock_);
		const bool focusWas = manualMask_ & OCAM_MANUAL_FOCUS;
		manualMask_ = msg.i[0];
		manualIso_ = msg.i[1];
		manualKelvin_ = msg.i[2];
		manualEv_ = msg.i[3];
		manualExposure_ = msg.t;
		manualFocus_ = std::isfinite(msg.f[0]) ? msg.f[0] : 0;
		if (camera_) {
			applyFlash(viewfinder_);
			applyManual(viewfinder_, false);
			/* Focus back to automatic: continuous again */
			if (focusWas && !(manualMask_ & OCAM_MANUAL_FOCUS))
				setEntry<uint8_t>(viewfinder_, ANDROID_CONTROL_AF_MODE,
						  { uint8_t(video_ ? ANDROID_CONTROL_AF_MODE_CONTINUOUS_VIDEO
								   : ANDROID_CONTROL_AF_MODE_CONTINUOUS_PICTURE) });
			dirty_ = true;
		}
		break;
	}
	case OCAM_CLOSE: {
		const bool released = close();
		if (msg.i[0] > 0) {
			ocam_msg out = {};
			out.type = released ? OCAM_CLOSED : OCAM_ERROR;
			out.i[0] = msg.i[0];
			if (!released)
				std::snprintf(out.text, sizeof(out.text), "The camera session did not close cleanly");
			send(out);
		}
		break;
	}
	default:
		break;
	}
}

void Bridge::serve(const char *path)
{
	int server = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	sockaddr_un address = {};
	address.sun_family = AF_UNIX;
	std::snprintf(address.sun_path, sizeof(address.sun_path), "%s", path);
	unlink(path);
	if (server < 0 || bind(server, reinterpret_cast<sockaddr *>(&address), sizeof(address)) ||
	    chmod(path, 0666) || listen(server, 1)) {
		std::fprintf(stderr, "cam-bridge: %s: %s\n", path, strerror(errno));
		return;
	}
	std::fprintf(stderr, "cam-bridge: %zu cameras at %s\n", cameras_.size(), path);
	for (;;) {
		int client = accept4(server, nullptr, nullptr, SOCK_CLOEXEC);
		if (client < 0)
			continue;
		{
			std::lock_guard<std::mutex> hold(sendLock_);
			client_ = client;
		}
		for (;;) {
			ocam_msg msg = {};
			ssize_t got = recv(client, &msg, sizeof(msg), 0);
			if (got <= 0)
				break;
			if (got == sizeof(msg))
				handle(msg);
		}
		close();
		{
			std::lock_guard<std::mutex> hold(sendLock_);
			client_ = -1;
		}
		::close(client);
	}
}

} // namespace

int main(int argc, char **argv)
{
	const bool sessionOnly = argc == 3 && !strcmp(argv[2], "--session-only");
	if (argc > 3 || (argc == 3 && !sessionOnly)) return 2;
	/* Killed, the bridge still lowers the CPU floor of a session it had open */
	for (int sig : { SIGTERM, SIGINT, SIGHUP })
		signal(sig, [](int sig) {
			CpuFloor::drop();
			signal(sig, SIG_DFL);
			kill(getpid(), sig);
		});
	ABinderProcess_setThreadPoolMaxThreadCount(4);
	ABinderProcess_startThreadPool();
	std::shared_ptr<ICameraProvider> provider = ICameraProvider::fromBinder(
		ndk::SpAIBinder(AServiceManager_waitForService(kProvider)));
	if (!provider) {
		std::fprintf(stderr, "cam-bridge: no %s\n", kProvider);
		return 1;
	}
	auto providerCallback = ndk::SharedRefBase::make<ProviderCallback>();
	// Private alternate-socket integration tests can exercise session ownership
	// without replacing the production bridge's provider-status callback.
	if (!sessionOnly) provider->setCallback(providerCallback);
	Bridge bridge(provider);
	if (!bridge.load()) {
		std::fprintf(stderr, "cam-bridge: no cameras\n");
		return 1;
	}
	/* Dual view: a second camera at once (the provider's concurrent pair,
	 * the front with the back), from a bridge of its own on its own socket */
	if (!sessionOnly && !getenv("OCAM_SELFTEST"))
		std::thread([provider] {
			Bridge dual(provider);
			if (dual.load())
				dual.serve("/" OCAM_DUAL_SOCKET_NAME);
		}).detach();
	if (const char *test = getenv("OCAM_SELFTEST")) {	/* debugging: open, run, close */
		ocam_msg open = {};
		open.type = OCAM_OPEN;
		open.i[0] = atoi(test);
		open.i[1] = 1440;
		open.i[2] = 1080;
		bridge.selftest(open);
		return 0;
	}
	bridge.serve(argc > 1 ? argv[1] : "/" OCAM_SOCKET_NAME);
	return 1;
}
