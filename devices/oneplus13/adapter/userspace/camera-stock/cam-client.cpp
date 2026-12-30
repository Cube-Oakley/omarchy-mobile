// SPDX-License-Identifier: MIT
/*
 * cam-client: a client of stock's camera provider in the OnePlus 13 camera
 * lab (scripts/camera-stock/cam-hal-lab.sh). Built for Android (NDK clang)
 * against stock's own AIDL proxies (*-ndk.so) and the platform libc++,
 * with headers from adapter/userspace/camera-stock/aidl-gen.sh.
 *
 *   cam-client list                       the provider's cameras and what they offer
 *   cam-client vendor FILTER [ID]         vendor tags matching FILTER (and camera ID's values)
 *   cam-client photo ID W H FRAMES OUT    a full-size JPEG after FRAMES of a
 *                                         W x H viewfinder (3A settling);
 *                                         CAM_SCENE, CAM_AE, CAM_TAGS (vendor
 *                                         tags, "section.name=value,...")
 *   cam-client capture ID W H FRAMES OUT [preview|yuvpreview|video|still] [FPS]
 *                                         YUV frames through stock's pipeline;
 *                                         the last one goes to OUT (raw buffer).
 *                                         preview: a viewfinder stream (GPU
 *                                         texture usage, the realtime path)
 *                                         instead of a YUV still stream;
 *                                         FPS: a fixed frame rate (AE range)
 *   cam-client hires ID FRAMES OUT        stock's Hi-Res streams (lab probe)
 *   cam-client lenses ID W H FRAMES OUT PHYSICAL...
 *                                         a YUV stream from each physical
 *                                         camera of logical camera ID, all in
 *                                         every request; each one's last frame
 *                                         goes to OUT-PHYSICAL.yuv
 */
#include "cam-hal.h"

static void describe(const std::string &id, const std::shared_ptr<ICameraDevice> &device)
{
	CameraMetadata characteristics;
	ndk::ScopedAStatus status = device->getCameraCharacteristics(&characteristics);
	if (!status.isOk() || characteristics.metadata.empty()) {
		std::printf("%s: no characteristics (%s)\n", id.c_str(), status.getDescription().c_str());
		return;
	}
	const camera_metadata_t *m = metadata(characteristics);
	camera_metadata_ro_entry_t e;
	std::printf("%s: %zu entries", id.c_str(), get_camera_metadata_entry_count(m));
	if (!find_camera_metadata_ro_entry(m, ANDROID_LENS_FACING, &e) && e.count)
		std::printf(", facing %s", e.data.u8[0] == ANDROID_LENS_FACING_FRONT ? "front" :
					   e.data.u8[0] == ANDROID_LENS_FACING_BACK ? "back" : "external");
	if (!find_camera_metadata_ro_entry(m, ANDROID_SENSOR_INFO_PIXEL_ARRAY_SIZE, &e) && e.count == 2)
		std::printf(", pixel array %dx%d", e.data.i32[0], e.data.i32[1]);
	if (!find_camera_metadata_ro_entry(m, ANDROID_LENS_INFO_AVAILABLE_FOCAL_LENGTHS, &e) && e.count)
		std::printf(", focal length %.2f mm", e.data.f[0]);
	if (!find_camera_metadata_ro_entry(m, ANDROID_LOGICAL_MULTI_CAMERA_PHYSICAL_IDS, &e) && e.count) {
		std::printf(", logical of");
		for (size_t i = 0, start = 0; i < e.count; i++)
			if (!e.data.u8[i]) {
				std::printf(" %s", reinterpret_cast<const char *>(e.data.u8 + start));
				start = i + 1;
			}
	}
	std::printf("\n");
	if (!find_camera_metadata_ro_entry(m, ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, &e)) {
		std::printf("  outputs:");
		for (size_t i = 0; i + 3 < e.count; i += 4)
			if (e.data.i32[i + 3] == ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT &&
			    (e.data.i32[i] == kYuv || e.data.i32[i] == kJpeg || e.data.i32[i] == 0x20 ||
			     e.data.i32[i] == 0x25))
				std::printf(" %s %dx%d", e.data.i32[i] == kJpeg ? "jpeg" : e.data.i32[i] == kYuv ? "yuv"
					    : e.data.i32[i] == 0x20 ? "raw16" : "raw10",
					    e.data.i32[i + 1], e.data.i32[i + 2]);
		std::printf("\n");
	}
	/* The sensor's full resolution (an ultra high resolution sensor,
	 * capability 16: streams with SENSOR_PIXEL_MODE MAXIMUM_RESOLUTION). */
	if (!find_camera_metadata_ro_entry(m, ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_MAXIMUM_RESOLUTION,
					   &e) && e.count) {
		std::printf("  full-resolution outputs:");
		for (size_t i = 0; i + 3 < e.count; i += 4)
			if (e.data.i32[i + 3] == ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT)
				std::printf(" 0x%x %dx%d", e.data.i32[i], e.data.i32[i + 1], e.data.i32[i + 2]);
		std::printf("\n");
	}
	/* What photo modes could build on: flash, AE, scene and control modes,
	 * extended scene modes (bokeh), capabilities. */
	if (!find_camera_metadata_ro_entry(m, ANDROID_FLASH_INFO_AVAILABLE, &e) && e.count)
		std::printf("  flash: %s\n", e.data.u8[0] ? "yes" : "no");
	/* What manual (pro) controls can use */
	if (!find_camera_metadata_ro_entry(m, ANDROID_SENSOR_INFO_SENSITIVITY_RANGE, &e) && e.count == 2)
		std::printf("  ISO %d-%d", e.data.i32[0], e.data.i32[1]);
	if (!find_camera_metadata_ro_entry(m, ANDROID_SENSOR_INFO_EXPOSURE_TIME_RANGE, &e) && e.count == 2)
		std::printf(", exposure %lld-%lld ns", static_cast<long long>(e.data.i64[0]),
			    static_cast<long long>(e.data.i64[1]));
	if (!find_camera_metadata_ro_entry(m, ANDROID_SENSOR_INFO_MAX_FRAME_DURATION, &e) && e.count)
		std::printf(", frame up to %lld ns", static_cast<long long>(e.data.i64[0]));
	if (!find_camera_metadata_ro_entry(m, ANDROID_LENS_INFO_MINIMUM_FOCUS_DISTANCE, &e) && e.count)
		std::printf(", focus to %g dpt", e.data.f[0]);
	if (!find_camera_metadata_ro_entry(m, ANDROID_CONTROL_AE_COMPENSATION_RANGE, &e) && e.count == 2)
		std::printf(", EV %d..%d", e.data.i32[0], e.data.i32[1]);
	if (!find_camera_metadata_ro_entry(m, ANDROID_CONTROL_AE_COMPENSATION_STEP, &e) && e.count)
		std::printf(" step %d/%d", e.data.r[0].numerator, e.data.r[0].denominator);
	std::printf("\n");
	/* Colour calibration (DNG's), for white balance by temperature */
	const struct {
		const char *name;
		uint32_t tag;
	} colour[] = {
		{ "illuminant1", ANDROID_SENSOR_REFERENCE_ILLUMINANT1 },
		{ "illuminant2", ANDROID_SENSOR_REFERENCE_ILLUMINANT2 },
		{ "colour1", ANDROID_SENSOR_COLOR_TRANSFORM1 },
		{ "colour2", ANDROID_SENSOR_COLOR_TRANSFORM2 },
		{ "forward1", ANDROID_SENSOR_FORWARD_MATRIX1 },
		{ "forward2", ANDROID_SENSOR_FORWARD_MATRIX2 },
		{ "calibration1", ANDROID_SENSOR_CALIBRATION_TRANSFORM1 },
		{ "calibration2", ANDROID_SENSOR_CALIBRATION_TRANSFORM2 },
	};
	for (const auto &item : colour) {
		if (find_camera_metadata_ro_entry(m, item.tag, &e) || !e.count)
			continue;
		std::printf("  %s:", item.name);
		for (size_t i = 0; i < e.count; i++)
			if (e.type == TYPE_RATIONAL)
				std::printf(" %.4f", e.data.r[i].denominator
							  ? double(e.data.r[i].numerator) / e.data.r[i].denominator : 0.0);
			else
				std::printf(" %d", e.data.u8[i]);
		std::printf("\n");
	}
	const struct {
		const char *name;
		uint32_t tag;
	} lists[] = {
		{ "AE modes", ANDROID_CONTROL_AE_AVAILABLE_MODES },
		{ "scene modes", ANDROID_CONTROL_AVAILABLE_SCENE_MODES },
		{ "control modes", ANDROID_CONTROL_AVAILABLE_MODES },
		{ "capabilities", ANDROID_REQUEST_AVAILABLE_CAPABILITIES },
		{ "video stabilization", ANDROID_CONTROL_AVAILABLE_VIDEO_STABILIZATION_MODES },
	};
	for (const auto &list : lists)
		if (!find_camera_metadata_ro_entry(m, list.tag, &e) && e.count) {
			std::printf("  %s:", list.name);
			for (size_t i = 0; i < e.count; i++)
				std::printf(" %d", e.data.u8[i]);
			std::printf("\n");
		}
	if (!find_camera_metadata_ro_entry(m, ANDROID_CONTROL_AVAILABLE_EXTENDED_SCENE_MODE_MAX_SIZES, &e) &&
	    e.count) {
		std::printf("  extended scene modes:");
		for (size_t i = 0; i + 2 < e.count; i += 3)
			std::printf(" %d (%dx%d)", e.data.i32[i], e.data.i32[i + 1], e.data.i32[i + 2]);
		std::printf("\n");
	}
	/* Frame rates: AE's target ranges, and slow motion's sizes (constrained
	 * high speed: width, height, fps range, the most requests in a batch). */
	if (!find_camera_metadata_ro_entry(m, ANDROID_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES, &e) &&
	    e.count) {
		std::printf("  fps ranges:");
		for (size_t i = 0; i + 1 < e.count; i += 2)
			std::printf(" [%d,%d]", e.data.i32[i], e.data.i32[i + 1]);
		std::printf("\n");
	}
	if (!find_camera_metadata_ro_entry(m, ANDROID_CONTROL_AVAILABLE_HIGH_SPEED_VIDEO_CONFIGURATIONS,
					   &e) && e.count) {
		std::printf("  high speed:");
		for (size_t i = 0; i + 4 < e.count; i += 5)
			std::printf(" %dx%d@[%d,%d]x%d", e.data.i32[i], e.data.i32[i + 1], e.data.i32[i + 2],
				    e.data.i32[i + 3], e.data.i32[i + 4]);
		std::printf("\n");
	}
}

/* The provider's vendor tags, registered with libcamera_metadata so requests
 * can carry them (as Android's camera service registers them). */
static std::map<uint32_t, std::pair<std::string, std::string>> gVendorNames;
static std::map<uint32_t, int> gVendorTypes;

static int vendorCount(const vendor_tag_ops_t *)
{
	return static_cast<int>(gVendorTypes.size());
}

static void vendorAll(const vendor_tag_ops_t *, uint32_t *tags)
{
	for (const auto &entry : gVendorTypes)
		*tags++ = entry.first;
}

static const char *vendorSection(const vendor_tag_ops_t *, uint32_t tag)
{
	auto it = gVendorNames.find(tag);
	return it == gVendorNames.end() ? nullptr : it->second.first.c_str();
}

static const char *vendorName(const vendor_tag_ops_t *, uint32_t tag)
{
	auto it = gVendorNames.find(tag);
	return it == gVendorNames.end() ? nullptr : it->second.second.c_str();
}

static int vendorType(const vendor_tag_ops_t *, uint32_t tag)
{
	auto it = gVendorTypes.find(tag);
	return it == gVendorTypes.end() ? -1 : it->second;
}

/* libcamera_metadata's, declared in Android's private camera_metadata_hidden.h */
extern "C" int set_camera_metadata_vendor_ops(const vendor_tag_ops_t *query_ops);

static vendor_tag_ops_t gVendorOps = { vendorCount, vendorAll, vendorSection, vendorName, vendorType, {} };

static bool registerVendorTags(const std::shared_ptr<ICameraProvider> &provider)
{
	std::vector<aidl::android::hardware::camera::common::VendorTagSection> sections;
	if (!provider->getVendorTags(&sections).isOk())
		return false;
	for (const auto &section : sections)
		for (const auto &tag : section.tags) {
			const uint32_t id = static_cast<uint32_t>(tag.tagId);
			gVendorNames[id] = { section.sectionName, tag.tagName };
			gVendorTypes[id] = static_cast<int>(tag.tagType);
		}
	return set_camera_metadata_vendor_ops(&gVendorOps) == 0;
}

/* CAM_TAGS="section.name=value,...": vendor tags for every request (bytes
 * and 32-bit integers; "a:b:c" for an array). */
static void applyVendorTags(CameraMetadata &settings, const char *variable = "CAM_TAGS")
{
	const char *list = getenv(variable);
	if (!list)
		return;
	std::string all = list;
	for (size_t start = 0; start < all.size();) {
		size_t end = all.find(',', start);
		const std::string item = all.substr(start, end == std::string::npos ? std::string::npos : end - start);
		start = end == std::string::npos ? all.size() : end + 1;
		const size_t eq = item.find('=');
		if (eq == std::string::npos)
			continue;
		const std::string name = item.substr(0, eq);
		std::vector<long> values;
		for (const char *p = item.c_str() + eq + 1; *p;) {
			char *end;
			values.push_back(std::strtol(p, &end, 0));
			p = *end == ':' ? end + 1 : end;
			if (*end && *end != ':')
				break;
		}
		bool found = false;
		for (const auto &entry : gVendorNames)
			if (entry.second.first + "." + entry.second.second == name) {
				found = true;
				if (gVendorTypes[entry.first] == TYPE_BYTE)
					setEntry<uint8_t>(settings, entry.first,
							  std::vector<uint8_t>(values.begin(), values.end()));
				else if (gVendorTypes[entry.first] == TYPE_INT32)
					setEntry<int32_t>(settings, entry.first,
							  std::vector<int32_t>(values.begin(), values.end()));
				else
					std::fprintf(stderr, "%s: type %d not supported\n", name.c_str(),
						     gVendorTypes[entry.first]);
			}
		if (!found)
			std::fprintf(stderr, "%s: no such vendor tag\n", name.c_str());
	}
}

/*
 * The provider's vendor tags whose "section.name" contains FILTER, and with
 * a camera, its static value for each (the HAL's own modes: HDR and the like).
 */
static int vendor(const std::shared_ptr<ICameraProvider> &provider, const std::string &filter,
		  const std::string *id)
{
	std::vector<aidl::android::hardware::camera::common::VendorTagSection> sections;
	ndk::ScopedAStatus status = provider->getVendorTags(&sections);
	if (!status.isOk()) {
		std::fprintf(stderr, "getVendorTags: %s\n", status.getDescription().c_str());
		return 1;
	}
	CameraMetadata characteristics;
	const camera_metadata_t *c = nullptr;
	if (id) {
		std::shared_ptr<ICameraDevice> device;
		if (provider->getCameraDeviceInterface(*id, &device).isOk() && device &&
		    device->getCameraCharacteristics(&characteristics).isOk() &&
		    !characteristics.metadata.empty())
			c = metadata(characteristics);
	}
	for (const auto &section : sections)
		for (const auto &tag : section.tags) {
			const std::string name = section.sectionName + "." + tag.tagName;
			if (name.find(filter) == std::string::npos)
				continue;
			std::printf("0x%08x %s (type %d)", static_cast<uint32_t>(tag.tagId), name.c_str(),
				    static_cast<int>(tag.tagType));
			camera_metadata_ro_entry_t e;
			if (c && !find_camera_metadata_ro_entry(c, static_cast<uint32_t>(tag.tagId), &e))
				for (size_t i = 0; i < e.count && i < 4096; i++)
					switch (e.type) {
					case TYPE_BYTE: std::printf(" %u", e.data.u8[i]); break;
					case TYPE_INT32: std::printf(" %d", e.data.i32[i]); break;
					case TYPE_FLOAT: std::printf(" %g", e.data.f[i]); break;
					case TYPE_INT64: std::printf(" %lld", static_cast<long long>(e.data.i64[i])); break;
					default: break;
					}
			std::printf("\n");
		}
	return 0;
}

static int capture(const std::shared_ptr<ICameraProvider> &provider, const std::string &id,
		   int width, int height, int frames, const char *out, const std::string &mode, int fps)
{
	std::shared_ptr<ICameraDevice> device;
	ndk::ScopedAStatus status = provider->getCameraDeviceInterface(id, &device);
	if (!status.isOk() || !device) {
		std::fprintf(stderr, "%s: %s\n", id.c_str(), status.getDescription().c_str());
		return 1;
	}
	CameraMetadata characteristics;
	device->getCameraCharacteristics(&characteristics);
	const bool managed = !characteristics.metadata.empty() &&
			     halBufferManagement(metadata(characteristics));
	std::printf("HAL buffer management: %s\n", managed ? "yes" : "no");
	auto callback = ndk::SharedRefBase::make<DeviceCallback>();
	std::shared_ptr<ICameraDeviceSession> session;
	status = device->open(callback, &session);
	if (!status.isOk() || !session) {
		std::fprintf(stderr, "open: %s\n", status.getDescription().c_str());
		return 1;
	}
	callback->resultQueue.open(session);
	CameraMetadata settings;
	status = session->constructDefaultRequestSettings(
		mode == "video" ? RequestTemplate::VIDEO_RECORD : RequestTemplate::PREVIEW, &settings);
	if (!status.isOk()) {
		std::fprintf(stderr, "default settings: %s\n", status.getDescription().c_str());
		return 1;
	}
	if (fps)
		setI32(settings, ANDROID_CONTROL_AE_TARGET_FPS_RANGE, { fps, fps });

	StreamConfiguration config;
	/* MODE: preview (implementation-defined for the GPU), yuvpreview
	 * (YCbCr 4:2:0 for the GPU) or a YUV still stream (for the CPU). */
	config.streams = { mode == "preview" ? outputStream(0, width, height, PixelFormat::IMPLEMENTATION_DEFINED,
							     BufferUsage::GPU_TEXTURE, Dataspace::UNKNOWN)
			   : mode == "yuvpreview" ? outputStream(0, width, height, PixelFormat::YCBCR_420_888,
								 BufferUsage::GPU_TEXTURE, Dataspace::JFIF)
			   : mode == "video" ? outputStream(0, width, height, PixelFormat::YCBCR_420_888,
							    BufferUsage::VIDEO_ENCODER, Dataspace::BT709)
			   : outputStream(0, width, height, PixelFormat::YCBCR_420_888,
					  BufferUsage::CPU_READ_OFTEN, Dataspace::JFIF) };
	config.operationMode = StreamConfigurationMode::NORMAL_MODE;
	std::vector<HalStream> halStreams;
	status = session->configureStreams(config, &halStreams);
	if (!status.isOk() || halStreams.empty()) {
		std::fprintf(stderr, "configureStreams: %s\n", status.getDescription().c_str());
		session->close();
		return 1;
	}
	if (!allocate(halStreams[0], width, height, managed, &callback->pools[0])) {
		session->close();
		return 1;
	}
	const int count = callback->pools[0].allocation.buffers.size();

	/* As many requests in flight as there are buffers (twice that when the
	 * HAL asks for buffers as it fills them). */
	const int inFlight = managed ? 2 * count : count;
	auto start = std::chrono::steady_clock::now();
	for (int frame = 0; frame < frames; frame++) {
		{
			std::unique_lock<std::mutex> hold(callback->lock);
			if (!callback->changed.wait_for(hold, std::chrono::seconds(5), [&] {
				    return frame - callback->pools[0].completed < inFlight;
			    })) {
				std::fprintf(stderr, "frame %d: no buffer came back\n", frame);
				break;
			}
		}
		if (!submit(session, callback, managed, frame, frame ? nullptr : &settings, { 0 }))
			break;
	}
	Pool &pool = callback->pools[0];
	{
		std::unique_lock<std::mutex> hold(callback->lock);
		callback->changed.wait_for(hold, std::chrono::seconds(5),
					   [&] { return pool.lastFilled >= frames - 1; });
	}
	double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	std::printf("last filled frame %d of %d in %.2f s, %d errors, %d buffer requests\n",
		    pool.lastFilled, frames, seconds, callback->errors, callback->halRequests);
	if (callback->shutters > 1)
		std::printf("sensor rate from frame 10: %.1f fps\n",
			    (callback->shutters - 1) * 1e9 /
				    (callback->lastShutter - callback->firstShutter));

	int rc = 1;
	if (pool.lastFilled >= 0 &&
	    save(pool.allocation.buffers[pool.lastFilledBuffer - 1], out, 0)) {
		rc = 0;
		std::printf("wrote %s: %dx%d stride %d format 0x%x\n", out, width, height,
			    pool.allocation.stride, static_cast<int>(halStreams[0].overrideFormat));
	}
	session->close();
	return rc;
}

/*
 * Several lenses at once: a logical camera's physical cameras each fill a
 * YUV stream of their own (Stream.physicalCameraId) in the same requests.
 */
static int lenses(const std::shared_ptr<ICameraProvider> &provider, const std::string &id,
		  int width, int height, int frames, const char *out,
		  const std::vector<std::string> &physical)
{
	std::shared_ptr<ICameraDevice> device;
	ndk::ScopedAStatus status = provider->getCameraDeviceInterface(id, &device);
	if (!status.isOk() || !device) {
		std::fprintf(stderr, "%s: %s\n", id.c_str(), status.getDescription().c_str());
		return 1;
	}
	CameraMetadata characteristics;
	device->getCameraCharacteristics(&characteristics);
	const bool managed = !characteristics.metadata.empty() &&
			     halBufferManagement(metadata(characteristics));
	auto callback = ndk::SharedRefBase::make<DeviceCallback>();
	std::shared_ptr<ICameraDeviceSession> session;
	status = device->open(callback, &session);
	if (!status.isOk() || !session) {
		std::fprintf(stderr, "open: %s\n", status.getDescription().c_str());
		return 1;
	}
	callback->resultQueue.open(session);
	CameraMetadata settings;
	if (!session->constructDefaultRequestSettings(RequestTemplate::PREVIEW, &settings).isOk())
		return 1;
	StreamConfiguration config;
	std::vector<int32_t> ids;
	for (size_t i = 0; i < physical.size(); i++) {
		Stream stream = outputStream(static_cast<int32_t>(i), width, height,
					     PixelFormat::YCBCR_420_888, BufferUsage::CPU_READ_OFTEN,
					     Dataspace::JFIF);
		stream.physicalCameraId = physical[i];
		config.streams.push_back(stream);
		ids.push_back(static_cast<int32_t>(i));
	}
	config.operationMode = StreamConfigurationMode::NORMAL_MODE;
	std::vector<HalStream> halStreams;
	status = session->configureStreams(config, &halStreams);
	if (!status.isOk() || halStreams.size() != physical.size()) {
		std::fprintf(stderr, "configureStreams: %s (%zu streams back)\n",
			     status.getDescription().c_str(), halStreams.size());
		session->close();
		return 1;
	}
	for (const HalStream &hal : halStreams)
		if (!allocate(hal, width, height, managed, &callback->pools[hal.id])) {
			session->close();
			return 1;
		}
	const int count = callback->pools[0].allocation.buffers.size();
	const int inFlight = managed ? 2 * count : count;
	auto start = std::chrono::steady_clock::now();
	for (int frame = 0; frame < frames; frame++) {
		{
			std::unique_lock<std::mutex> hold(callback->lock);
			if (!callback->changed.wait_for(hold, std::chrono::seconds(5), [&] {
				    return frame - callback->pools[0].completed < inFlight;
			    })) {
				std::fprintf(stderr, "frame %d: no buffer came back\n", frame);
				break;
			}
		}
		if (!submit(session, callback, managed, frame, frame ? nullptr : &settings, ids))
			break;
	}
	{
		std::unique_lock<std::mutex> hold(callback->lock);
		callback->changed.wait_for(hold, std::chrono::seconds(5), [&] {
			for (int32_t i : ids)
				if (callback->pools[i].lastFilled < frames - 1)
					return false;
			return true;
		});
	}
	const double seconds =
		std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	std::printf("%d requests in %.2f s, %d errors\n", frames, seconds, callback->errors);
	int rc = 0;
	for (size_t i = 0; i < physical.size(); i++) {
		Pool &pool = callback->pools[static_cast<int32_t>(i)];
		const std::string file = std::string(out) + "-" + physical[i] + ".yuv";
		if (pool.lastFilled >= 0 &&
		    save(pool.allocation.buffers[pool.lastFilledBuffer - 1], file.c_str(), 0)) {
			std::printf("camera %s: last filled frame %d, wrote %s: %dx%d stride %d format 0x%x\n",
				    physical[i].c_str(), pool.lastFilled, file.c_str(), width, height,
				    pool.allocation.stride, static_cast<int>(halStreams[i].overrideFormat));
		} else {
			std::printf("camera %s: no frame\n", physical[i].c_str());
			rc = 1;
		}
	}
	session->close();
	return rc;
}

/* A String vendor tag (a NUL-terminated BYTE array, as the HAL has them). */
static bool setStringTag(CameraMetadata &settings, const std::string &name, const std::string &value)
{
	std::vector<uint8_t> bytes(value.begin(), value.end());
	bytes.push_back(0);
	for (const auto &entry : gVendorNames)
		if (entry.second.first + "." + entry.second.second == name) {
			setEntry<uint8_t>(settings, entry.first, bytes);
			return true;
		}
	std::fprintf(stderr, "%s: no such vendor tag\n", name.c_str());
	return false;
}

/*
 * Stock's Hi-Res session, as a lab probe: camera_unit_config's
 * ai_high_pixel_case on rear_main (camera 0), operation mode 0x8001: a
 * viewfinder, binned RAW16 and RAW10, a full-size RAW16 (capture_raw_mfnr)
 * and, with CAM_HIRES_YUV=1, a full-size YUV (capture). FRAMES viewfinder
 * frames (CAM_TAGS in the session parameters and every request), then one
 * request with the full-size RAW16 too, saved to OUT. CAM_MODE: the camera
 * mode tag (e.g. high_pixel_mode); CAM_PHYSICAL: the streams' physical camera;
 * CAM_PREVIEW_TAGS (all requests), CAM_CAPTURE_TAGS and CAM_CAPTURE=N (the
 * full-size requests): vendor tags as CAM_TAGS ("a:b" arrays). Stock's own
 * session (traced October 18) is camera 2 itself with CAM_STOCK_LAYOUT=1
 * (scripts/camera-stock/test/hrstock.sh); that one fills the full RAW16.
 */
static int hires(const std::shared_ptr<ICameraProvider> &provider, const std::string &id,
		 int frames, const char *out)
{
	std::shared_ptr<ICameraDevice> device;
	ndk::ScopedAStatus status = provider->getCameraDeviceInterface(id, &device);
	if (!status.isOk() || !device) {
		std::fprintf(stderr, "%s: %s\n", id.c_str(), status.getDescription().c_str());
		return 1;
	}
	std::printf("camera %s\n", id.c_str());
	CameraMetadata characteristics;
	device->getCameraCharacteristics(&characteristics);
	const bool managed = !characteristics.metadata.empty() &&
			     halBufferManagement(metadata(characteristics));
	auto callback = ndk::SharedRefBase::make<DeviceCallback>();
	std::shared_ptr<ICameraDeviceSession> session;
	status = device->open(callback, &session);
	if (!status.isOk() || !session) {
		std::fprintf(stderr, "open: %s\n", status.getDescription().c_str());
		return 1;
	}
	callback->resultQueue.open(session);
	CameraMetadata settings;
	if (!session->constructDefaultRequestSettings(RequestTemplate::PREVIEW, &settings).isOk())
		return 1;
	applyVendorTags(settings);
	applyVendorTags(settings, "CAM_PREVIEW_TAGS");
	/* CAM_MODE: the OEM layer's camera mode (stock's getModeName(), e.g.
	 * high_pixel_mode), with the collector's package identity */
	if (const char *mode = getenv("CAM_MODE"))
		if (!setStringTag(settings, "com.oplus.packageName", "org.omarchy.camera") ||
		    !setStringTag(settings, "com.oplus.camera.mode", mode))
			return 1;
	struct Size { int width, height; };
	std::vector<Size> sizes = { { 1440, 1080 }, { 4096, 3072 }, { 4096, 3072 }, { 8192, 6144 } };
	StreamConfiguration config;
	config.streams = {
		outputStream(0, 1440, 1080, PixelFormat::YCBCR_420_888, BufferUsage::GPU_TEXTURE, Dataspace::JFIF),
		outputStream(1, 4096, 3072, PixelFormat::RAW16, BufferUsage::CPU_READ_OFTEN, Dataspace::SENSOR),
		outputStream(2, 4096, 3072, PixelFormat::RAW10, BufferUsage::CPU_READ_OFTEN, Dataspace::SENSOR),
		outputStream(3, 8192, 6144, PixelFormat::RAW16, BufferUsage::CPU_READ_OFTEN, Dataspace::SENSOR),
	};
	/* CAM_STOCK_LAYOUT=1: stock's own session (October 18 trace, camera 2):
	 * the full-size YUV third and the full-size RAW16 last, the viewfinder
	 * read by the CPU as well */
	const bool stockLayout = getenv("CAM_STOCK_LAYOUT") != nullptr;
	if (stockLayout) {
		config.streams[0] = outputStream(0, 1440, 1080, PixelFormat::YCBCR_420_888,
						 BufferUsage(int64_t(BufferUsage::GPU_TEXTURE) |
							     int64_t(BufferUsage::CPU_READ_OFTEN)),
						 Dataspace::JFIF);
		config.streams[3] = outputStream(3, 8192, 6144, PixelFormat::YCBCR_420_888,
						 BufferUsage::CPU_READ_OFTEN, Dataspace::JFIF);
		config.streams.push_back(outputStream(4, 8192, 6144, PixelFormat::RAW16,
						      BufferUsage::CPU_READ_OFTEN, Dataspace::SENSOR));
		sizes.push_back({ 8192, 6144 });
	} else if (getenv("CAM_HIRES_YUV")) {
		config.streams.push_back(outputStream(4, 8192, 6144, PixelFormat::YCBCR_420_888,
						      BufferUsage::CPU_READ_OFTEN, Dataspace::JFIF));
		sizes.push_back({ 8192, 6144 });
	}
	const int fullRaw = stockLayout ? 4 : 3;
	/* CAM_STOCK_LAYOUT=raw10-first: the same streams, the binned RAW10 listed
	 * first (the order the collector's sessions use) */
	if (stockLayout && !strcmp(getenv("CAM_STOCK_LAYOUT"), "raw10-first"))
		std::rotate(config.streams.begin(), config.streams.begin() + 2, config.streams.begin() + 3);
	/* CAM_PHYSICAL: every stream a physical camera's (the mode's camera,
	 * camera_unit_config's var_camera) inside the logical session */
	if (const char *physical = getenv("CAM_PHYSICAL"))
		for (Stream &stream : config.streams)
			stream.physicalCameraId = physical;
	config.operationMode = static_cast<StreamConfigurationMode>(0x8001);
	config.sessionParams = settings;
	std::vector<HalStream> halStreams;
	status = session->configureStreams(config, &halStreams);
	if (!status.isOk() || halStreams.size() != config.streams.size()) {
		std::fprintf(stderr, "configureStreams: %s (%zu streams back)\n",
			     status.getDescription().c_str(), halStreams.size());
		session->close();
		return 1;
	}
	std::printf("configured %zu streams\n", halStreams.size());
	for (const HalStream &hal : halStreams)
		if (!allocate(hal, sizes.at(hal.id).width, sizes.at(hal.id).height, managed,
			      &callback->pools[hal.id], 0, hal.id == 3 || hal.id == 4 ? 4 : 0)) {
			session->close();
			return 1;
		}
	/* CAM_PREVIEW_STREAMS: the streams each viewfinder request fills
	 * ("0,2": the binned RAW10 too, as stock's zero-shutter-lag frames) */
	std::vector<int32_t> previewStreams = { 0 };
	if (const char *list = getenv("CAM_PREVIEW_STREAMS")) {
		previewStreams.clear();
		for (const char *p = list; *p;) {
			previewStreams.push_back(std::atoi(p));
			while (*p && *p != ',') p++;
			if (*p) p++;
		}
	}
	int count = callback->pools[0].allocation.buffers.size();
	for (int32_t id : previewStreams)
		count = std::min<int>(count, callback->pools[id].allocation.buffers.size());
	const int inFlight = managed ? 2 * count : count;
	int frame = 0;
	/* The viewfinder's rate: frames back after the tenth, over their time. */
	std::chrono::steady_clock::time_point tenth;
	int backAtTenth = -1;
	for (; frame < frames; frame++) {
		if (frame == 10) {
			std::lock_guard<std::mutex> hold(callback->lock);
			tenth = std::chrono::steady_clock::now();
			backAtTenth = callback->pools[0].completed;
		}
		{
			std::unique_lock<std::mutex> hold(callback->lock);
			if (!callback->changed.wait_for(hold, std::chrono::seconds(5), [&] {
				    return frame - callback->pools[0].completed < inFlight;
			    })) {
				std::fprintf(stderr, "frame %d: no buffer came back\n", frame);
				break;
			}
		}
		if (!submit(session, callback, managed, frame, frame ? nullptr : &settings, previewStreams))
			break;
	}
	if (backAtTenth >= 0) {
		std::lock_guard<std::mutex> hold(callback->lock);
		const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - tenth).count();
		std::printf("viewfinder rate: %.1f fps (%d frames in %.2f s)\n",
			    (callback->pools[0].completed - backAtTenth) / s, callback->pools[0].completed - backAtTenth, s);
	}
	std::printf("viewfinder: %d frames asked, %d back (%d filled last), %d errors\n", frame,
		    callback->pools[0].completed, callback->pools[0].lastFilled, callback->errors);
	const bool withYuv = config.streams.size() > 4;
	std::vector<int32_t> captureStreams = { 0, 3 };
	if (stockLayout)
		captureStreams = { 0, fullRaw };	/* stock's shot: viewfinder and RAW16 */
	else if (withYuv)
		captureStreams.push_back(4);
	/* CAM_CAPTURE=N: N full-size requests (stock's plan: CAM_CAPTURE_TAGS,
	 * and each one's com.oplus.capture.request.idx) */
	const int shots = getenv("CAM_CAPTURE") ? std::max(1, std::atoi(getenv("CAM_CAPTURE"))) : 1;
	std::vector<CameraMetadata> captureSettings(shots, settings);
	for (int k = 0; k < shots; k++) {
		if (stockLayout) {
			/* stock's shot requests: still intent, high-quality processing,
			 * shading map on, white balance held */
			setEntry<uint8_t>(captureSettings[k], ANDROID_CONTROL_CAPTURE_INTENT,
					  { ANDROID_CONTROL_CAPTURE_INTENT_STILL_CAPTURE });
			setEntry<uint8_t>(captureSettings[k], ANDROID_COLOR_CORRECTION_ABERRATION_MODE,
					  { ANDROID_COLOR_CORRECTION_ABERRATION_MODE_HIGH_QUALITY });
			setEntry<uint8_t>(captureSettings[k], ANDROID_EDGE_MODE, { ANDROID_EDGE_MODE_HIGH_QUALITY });
			setEntry<uint8_t>(captureSettings[k], ANDROID_HOT_PIXEL_MODE,
					  { ANDROID_HOT_PIXEL_MODE_HIGH_QUALITY });
			setEntry<uint8_t>(captureSettings[k], ANDROID_NOISE_REDUCTION_MODE,
					  { ANDROID_NOISE_REDUCTION_MODE_HIGH_QUALITY });
			setEntry<uint8_t>(captureSettings[k], ANDROID_SHADING_MODE, { ANDROID_SHADING_MODE_HIGH_QUALITY });
			setEntry<uint8_t>(captureSettings[k], ANDROID_STATISTICS_LENS_SHADING_MAP_MODE,
					  { ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_ON });
			setEntry<uint8_t>(captureSettings[k], ANDROID_CONTROL_AWB_LOCK, { ANDROID_CONTROL_AWB_LOCK_ON });
		}
		applyVendorTags(captureSettings[k], "CAM_CAPTURE_TAGS");
		if (getenv("CAM_CAPTURE_TAGS")) {
			const std::string index = "com.oplus.capture.request.idx=" + std::to_string(k + 1);
			setenv("CAM_INDEX_TAG", index.c_str(), 1);
			applyVendorTags(captureSettings[k], "CAM_INDEX_TAG");
		}
	}
	const int shot = frame;
	for (int k = 0; k < shots && frame == frames; k++)
		if (submit(session, callback, managed, shot + k, &captureSettings[k], captureStreams))
			std::printf("frame %d: full-size request sent\n", shot + k);
	{
		std::unique_lock<std::mutex> hold(callback->lock);
		callback->changed.wait_for(hold, std::chrono::seconds(10),
					   [&] { return callback->pools[fullRaw].lastFilled >= shot + shots - 1; });
	}
	std::printf("viewfinder last %d, full RAW16 last %d, %d errors\n",
		    callback->pools[0].lastFilled, callback->pools[fullRaw].lastFilled, callback->errors);
	int rc = 1;
	Pool &full = callback->pools[fullRaw];
	if (full.lastFilled >= 0 && save(full.allocation.buffers[full.lastFilledBuffer - 1], out, 0)) {
		std::printf("wrote %s: 8192x6144 stride %d format 0x%x\n", out, full.allocation.stride,
			    static_cast<int>(halStreams[fullRaw].overrideFormat));
		rc = 0;
	}
	session->close();
	return rc;
}

/*
 * A photo as stock's camera app takes one: a viewfinder stream at W x H runs
 * FRAMES frames for the 3A to settle, then one still-capture request (stock's
 * still template) fills a full-size JPEG stream as well.
 */
static int photo(const std::shared_ptr<ICameraProvider> &provider, const std::string &id,
		 int width, int height, int frames, const char *out)
{
	std::shared_ptr<ICameraDevice> device;
	ndk::ScopedAStatus status = provider->getCameraDeviceInterface(id, &device);
	if (!status.isOk() || !device) {
		std::fprintf(stderr, "%s: %s\n", id.c_str(), status.getDescription().c_str());
		return 1;
	}
	CameraMetadata characteristics;
	status = device->getCameraCharacteristics(&characteristics);
	if (!status.isOk() || characteristics.metadata.empty())
		return 1;
	const camera_metadata_t *c = metadata(characteristics);
	const bool managed = halBufferManagement(c);
	int jpegWidth, jpegHeight;
	camera_metadata_ro_entry_t e;
	if (!largest(c, kJpeg, &jpegWidth, &jpegHeight) ||
	    find_camera_metadata_ro_entry(c, ANDROID_JPEG_MAX_SIZE, &e) || !e.count) {
		std::fprintf(stderr, "no JPEG output\n");
		return 1;
	}
	const int jpegBytes = e.data.i32[0];
	std::printf("JPEG %dx%d, up to %d bytes\n", jpegWidth, jpegHeight, jpegBytes);

	auto callback = ndk::SharedRefBase::make<DeviceCallback>();
	std::shared_ptr<ICameraDeviceSession> session;
	status = device->open(callback, &session);
	if (!status.isOk() || !session) {
		std::fprintf(stderr, "open: %s\n", status.getDescription().c_str());
		return 1;
	}
	callback->resultQueue.open(session);
	CameraMetadata previewSettings, stillSettings;
	if (!session->constructDefaultRequestSettings(RequestTemplate::PREVIEW, &previewSettings).isOk() ||
	    !session->constructDefaultRequestSettings(RequestTemplate::STILL_CAPTURE, &stillSettings).isOk()) {
		session->close();
		return 1;
	}
	/* CAM_SCENE=N: the HAL's scene mode N (5 night, 18 HDR) for the whole run;
	 * CAM_AE=N: AE mode N (2 auto flash, 3 always flash), with a precapture
	 * metering sequence ten frames before the still. */
	const char *scene = getenv("CAM_SCENE"), *ae = getenv("CAM_AE");
	for (CameraMetadata *settings : { &previewSettings, &stillSettings }) {
		applyVendorTags(*settings);
		if (scene) {
			setEntry<uint8_t>(*settings, ANDROID_CONTROL_MODE, { ANDROID_CONTROL_MODE_USE_SCENE_MODE });
			setEntry<uint8_t>(*settings, ANDROID_CONTROL_SCENE_MODE, { uint8_t(atoi(scene)) });
		}
		if (ae)
			setEntry<uint8_t>(*settings, ANDROID_CONTROL_AE_MODE, { uint8_t(atoi(ae)) });
	}
	CameraMetadata precapture = previewSettings;
	setEntry<uint8_t>(precapture, ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER,
			  { ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER_START });
	CameraMetadata idle = previewSettings;
	setEntry<uint8_t>(idle, ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER,
			  { ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER_IDLE });
	StreamConfiguration config;
	/* CAM_YUV_VIEWFINDER=1: YCbCr 4:2:0 for the GPU, as cam-bridge's */
	const bool yuv = getenv("CAM_YUV_VIEWFINDER") != nullptr;
	config.streams = { yuv ? outputStream(0, width, height, PixelFormat::YCBCR_420_888,
					      BufferUsage::GPU_TEXTURE, Dataspace::JFIF)
			       : outputStream(0, width, height, PixelFormat::IMPLEMENTATION_DEFINED,
					      BufferUsage::GPU_TEXTURE, Dataspace::UNKNOWN),
			   outputStream(1, jpegWidth, jpegHeight, PixelFormat::BLOB,
					BufferUsage::CPU_READ_OFTEN, Dataspace::JFIF) };
	config.operationMode = StreamConfigurationMode::NORMAL_MODE;
	std::vector<HalStream> halStreams;
	status = session->configureStreams(config, &halStreams);
	if (!status.isOk() || halStreams.size() != 2) {
		std::fprintf(stderr, "configureStreams: %s\n", status.getDescription().c_str());
		session->close();
		return 1;
	}
	for (const HalStream &hal : halStreams)
		if (!(hal.id == 0 ? allocate(hal, width, height, managed, &callback->pools[0])
				  : allocate(hal, jpegBytes, 1, managed, &callback->pools[1]))) {
			session->close();
			return 1;
		}

	const int inFlight = callback->pools[0].allocation.buffers.size();
	for (int frame = 0; frame < frames; frame++) {
		{
			std::unique_lock<std::mutex> hold(callback->lock);
			if (!callback->changed.wait_for(hold, std::chrono::seconds(5), [&] {
				    return frame - callback->pools[0].completed < inFlight;
			    }))
				break;
		}
		const CameraMetadata *settings = frame == 0 ? &previewSettings
			: ae && frame == frames - 10 ? &precapture
			: ae && frame == frames - 9 ? &idle : nullptr;
		if (!submit(session, callback, managed, frame, settings, { 0 }))
			break;
	}
	auto start = std::chrono::steady_clock::now();
	bool sent = submit(session, callback, managed, frames, &stillSettings, { 0, 1 });
	Pool &jpeg = callback->pools[1];
	/* The viewfinder keeps running, as in an app: a multi-frame still takes
	 * the frames after the request. */
	for (int frame = frames + 1; sent; frame++) {
		std::unique_lock<std::mutex> hold(callback->lock);
		if (jpeg.completed ||
		    std::chrono::steady_clock::now() - start > std::chrono::seconds(20))
			break;
		if (!callback->changed.wait_for(hold, std::chrono::seconds(5), [&] {
			    return frame - callback->pools[0].completed < inFlight || jpeg.completed;
		    }))
			break;
		if (jpeg.completed)
			break;
		hold.unlock();
		if (!submit(session, callback, managed, frame, nullptr, { 0 }))
			break;
	}
	double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	std::printf("still: %d JPEG buffers back, last filled frame %d\n", jpeg.completed, jpeg.lastFilled);
	int rc = 1;
	if (sent && jpeg.lastFilled == frames) {
		/* The JPEG ends where the trailer (CameraBlob: JPEG's ID, 0xff, and
		 * the size) at the end of the stream's buffer size says. */
		const NativeHandle &handle = jpeg.allocation.buffers[jpeg.lastFilledBuffer - 1];
		int32_t blob[2] = { 0, 0 };	/* dma-bufs have no read(): map it */
		void *map = mmap(nullptr, jpegBytes, PROT_READ, MAP_SHARED, handle.fds[0].get(), 0);
		if (map != MAP_FAILED) {
			std::memcpy(blob, static_cast<char *>(map) + jpegBytes - sizeof(blob), sizeof(blob));
			munmap(map, jpegBytes);
		}
		if ((blob[0] & 0xffff) == 0xff && blob[1] > 0 && blob[1] <= jpegBytes &&
		    save(handle, out, blob[1])) {
			rc = 0;
			std::printf("wrote %s: JPEG %dx%d, %d bytes, %.2f s after the request\n", out,
				    jpegWidth, jpegHeight, blob[1], seconds);
		}
	}
	if (rc && jpeg.lastFilled == frames) {
		const NativeHandle &handle = jpeg.allocation.buffers[jpeg.lastFilledBuffer - 1];
		std::string raw = std::string(out) + ".raw";
		save(handle, raw.c_str(), 0);
		std::fprintf(stderr, "no JPEG trailer; the whole buffer is in %s\n", raw.c_str());
	} else if (rc) {
		std::fprintf(stderr, "no JPEG (%d errors)\n", callback->errors);
	}
	session->close();
	return rc;
}

int main(int argc, char **argv)
{
	const std::string command = argc > 1 ? argv[1] : "list";
	setvbuf(stdout, nullptr, _IOLBF, 0);

	ABinderProcess_setThreadPoolMaxThreadCount(4);
	ABinderProcess_startThreadPool();
	ndk::SpAIBinder binder(AServiceManager_waitForService(kProvider));
	std::shared_ptr<ICameraProvider> provider = ICameraProvider::fromBinder(binder);
	if (!provider) {
		std::fprintf(stderr, "no %s\n", kProvider);
		return 1;
	}
	/* Which cameras may stream at once (Android's concurrent camera
	 * combinations), without taking the provider's callback */
	if (command == "concurrent") {
		std::vector<aidl::android::hardware::camera::provider::ConcurrentCameraIdCombination> combinations;
		ndk::ScopedAStatus status = provider->getConcurrentCameraIds(&combinations);
		if (!status.isOk()) {
			std::fprintf(stderr, "getConcurrentCameraIds: %s\n", status.getDescription().c_str());
			return 1;
		}
		std::printf("%zu combinations\n", combinations.size());
		for (const auto &combination : combinations) {
			for (const std::string &id : combination.combination)
				std::printf("%s ", id.c_str());
			std::printf("\n");
		}
		return 0;
	}
	auto callback = ndk::SharedRefBase::make<ProviderCallback>();
	ndk::ScopedAStatus status = provider->setCallback(callback);
	if (!status.isOk())
		std::fprintf(stderr, "setCallback: %s\n", status.getDescription().c_str());

	std::vector<std::string> ids;
	status = provider->getCameraIdList(&ids);
	if (!status.isOk()) {
		std::fprintf(stderr, "getCameraIdList: %s\n", status.getDescription().c_str());
		return 1;
	}
	std::printf("%zu cameras\n", ids.size());
	if (getenv("CAM_TAGS") && !registerVendorTags(provider))
		std::fprintf(stderr, "vendor tags could not be registered\n");
	if (command == "photo" && argc > 6)
		return photo(provider, ids.at(std::atoi(argv[2])), std::atoi(argv[3]),
			     std::atoi(argv[4]), std::atoi(argv[5]), argv[6]);
	if (command == "capture" && argc > 6)
		return capture(provider, ids.at(std::atoi(argv[2])), std::atoi(argv[3]),
			       std::atoi(argv[4]), std::atoi(argv[5]), argv[6],
			       argc > 7 ? argv[7] : "still",
			       argc > 8 ? std::atoi(argv[8]) : 0);
	if (command == "hires" && argc > 4)
		return hires(provider, ids.at(std::atoi(argv[2])), std::atoi(argv[3]), argv[4]);
	if (command == "lenses" && argc > 7)
		return lenses(provider, ids.at(std::atoi(argv[2])), std::atoi(argv[3]),
			      std::atoi(argv[4]), std::atoi(argv[5]), argv[6],
			      std::vector<std::string>(argv + 7, argv + argc));
	if (command == "vendor" && argc > 2) {
		const std::string camera = argc > 3 ? ids.at(std::atoi(argv[3])) : std::string();
		return vendor(provider, argv[2], argc > 3 ? &camera : nullptr);
	}
	if (command != "list")
		return 0;
	for (const std::string &id : ids) {
		std::shared_ptr<ICameraDevice> device;
		status = provider->getCameraDeviceInterface(id, &device);
		if (!status.isOk() || !device) {
			std::printf("%s: %s\n", id.c_str(), status.getDescription().c_str());
			continue;
		}
		describe(id, device);
	}
	return 0;
}
