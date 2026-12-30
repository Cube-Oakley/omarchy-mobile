// SPDX-License-Identifier: MIT
/*
 * cam-hal.h: a client of stock's camera provider in the OnePlus 13 camera
 * lab (scripts/camera-stock/cam-hal-lab.sh), shared by cam-client and
 * cam-bridge: the provider, buffer pools served to the HAL (with requests or,
 * under HAL buffer management, when it asks), streams, requests and request
 * settings. Built for Android (NDK clang) against stock's own AIDL proxies
 * (*-ndk.so) and the platform libc++.
 */
#pragma once

#include <aidl/android/hardware/camera/device/BnCameraDeviceCallback.h>
#include <aidl/android/hardware/camera/device/ICameraDevice.h>
#include <aidl/android/hardware/camera/device/ICameraDeviceSession.h>
#include <aidl/android/hardware/common/fmq/MQDescriptor.h>
#include <aidl/android/hardware/camera/provider/BnCameraProviderCallback.h>
#include <aidl/android/hardware/camera/provider/ICameraProvider.h>
#include <aidl/android/hardware/graphics/allocator/IAllocator.h>
#include <aidl/android/hardware/graphics/common/BufferUsage.h>
#include <aidl/android/hardware/graphics/common/Dataspace.h>
#include <aidl/android/hardware/graphics/common/PixelFormat.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <system/camera_metadata.h>
#include <system/camera_vendor_tags.h>

#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

using aidl::android::hardware::camera::common::CameraDeviceStatus;
using aidl::android::hardware::camera::common::TorchModeStatus;
using aidl::android::hardware::camera::device::CameraMetadata;
using aidl::android::hardware::camera::device::ICameraDevice;
using aidl::android::hardware::camera::provider::BnCameraProviderCallback;
using aidl::android::hardware::camera::provider::ICameraProvider;
using aidl::android::hardware::camera::device::BnCameraDeviceCallback;
using aidl::android::hardware::camera::device::BufferRequest;
using aidl::android::hardware::camera::device::BufferRequestStatus;
using aidl::android::hardware::camera::device::BufferStatus;
using aidl::android::hardware::camera::device::CaptureRequest;
using aidl::android::hardware::camera::device::CaptureResult;
using aidl::android::hardware::camera::device::HalStream;
using aidl::android::hardware::camera::device::ICameraDeviceSession;
using aidl::android::hardware::camera::device::NotifyMsg;
using aidl::android::hardware::camera::device::RequestTemplate;
using aidl::android::hardware::camera::device::Stream;
using aidl::android::hardware::camera::device::StreamBuffer;
using aidl::android::hardware::camera::device::StreamBufferRequestError;
using aidl::android::hardware::camera::device::StreamBufferRet;
using aidl::android::hardware::camera::device::StreamBuffersVal;
using aidl::android::hardware::camera::device::StreamConfiguration;
using aidl::android::hardware::camera::device::StreamConfigurationMode;
using aidl::android::hardware::camera::device::StreamRotation;
using aidl::android::hardware::camera::device::StreamType;
using aidl::android::hardware::common::NativeHandle;
using aidl::android::hardware::graphics::allocator::AllocationResult;
using aidl::android::hardware::graphics::allocator::BufferDescriptorInfo;
using aidl::android::hardware::graphics::allocator::IAllocator;
using aidl::android::hardware::graphics::common::BufferUsage;
using aidl::android::hardware::graphics::common::Dataspace;
using aidl::android::hardware::graphics::common::PixelFormat;

static constexpr int32_t kYuv = static_cast<int32_t>(PixelFormat::YCBCR_420_888);
static constexpr int32_t kJpeg = static_cast<int32_t>(PixelFormat::BLOB);

static const char kProvider[] = "android.hardware.camera.provider.ICameraProvider/vendor_qti/0";
static const char kAllocator[] = "android.hardware.graphics.allocator.IAllocator/default";

class ProviderCallback : public BnCameraProviderCallback {
public:
	ndk::ScopedAStatus cameraDeviceStatusChange(const std::string &name,
						    CameraDeviceStatus status) override
	{
		std::printf("status: %s -> %d\n", name.c_str(), static_cast<int>(status));
		return ndk::ScopedAStatus::ok();
	}
	ndk::ScopedAStatus torchModeStatusChange(const std::string &name,
						 TorchModeStatus status) override
	{
		std::printf("torch: %s -> %d\n", name.c_str(), static_cast<int>(status));
		return ndk::ScopedAStatus::ok();
	}
	ndk::ScopedAStatus physicalCameraDeviceStatusChange(const std::string &name,
							    const std::string &physical,
							    CameraDeviceStatus status) override
	{
		std::printf("status: %s/%s -> %d\n", name.c_str(), physical.c_str(),
			    static_cast<int>(status));
		return ndk::ScopedAStatus::ok();
	}
};

inline const camera_metadata_t *metadata(const CameraMetadata &m)
{
	return reinterpret_cast<const camera_metadata_t *>(m.metadata.data());
}

/* Sets an entry of request settings (u8, i32 or float), adding it if missing. */
template <typename T>
inline void setEntry(CameraMetadata &settings, uint32_t tag, const std::vector<T> &values)
{
	const camera_metadata_t *in = metadata(settings);
	/* room for the values (aligned), however long */
	camera_metadata_t *m = allocate_camera_metadata(get_camera_metadata_entry_count(in) + 1,
						     get_camera_metadata_data_count(in) + values.size() * sizeof(T) + 64);
	append_camera_metadata(m, in);
	camera_metadata_entry_t e;
	if (!find_camera_metadata_entry(m, tag, &e))
		update_camera_metadata_entry(m, e.index, values.data(), values.size(), nullptr);
	else
		add_camera_metadata_entry(m, tag, values.data(), values.size());
	const uint8_t *bytes = reinterpret_cast<const uint8_t *>(m);
	settings.metadata.assign(bytes, bytes + get_camera_metadata_size(m));
	free_camera_metadata(m);
}

inline void setI32(CameraMetadata &settings, uint32_t tag, const std::vector<int32_t> &values)
{
	setEntry(settings, tag, values);
}

inline NativeHandle duplicate(const NativeHandle &handle)
{
	NativeHandle copy;
	for (const ndk::ScopedFileDescriptor &fd : handle.fds)
		copy.fds.emplace_back(dup(fd.get()));
	copy.ints = handle.ints;
	return copy;
}

/*
 * One output stream's buffers. They go out with each request or, under HAL
 * buffer management (stock's on-demand streams), when the HAL asks for them
 * (requestStreamBuffers); either way they come back in results or through
 * returnStreamBuffers.
 */
struct Pool {
	AllocationResult allocation;
	std::vector<int64_t> free;	/* bufferIds: index into allocation + 1 */
	int completed = 0;		/* buffers back, filled or not */
	int lastFilled = -1;		/* frame number */
	int64_t lastFilledBuffer = 0;
};

/* The HAL's result metadata queue (ICameraDeviceSession's result FMQ, a
 * synchronized read/write queue in libfmq's layout: read counter, write
 * counter, ring). The HAL writes a result's metadata there and sends only
 * its size (CaptureResult::fmqResultSize), as for Android's cameraserver;
 * it falls back to inline metadata when the queue lacks room. Results of
 * 200 KB inline through binder held slow motion to a quarter of its rate. */
class ResultQueue {
public:
	~ResultQueue() { close(); }

	bool open(const std::shared_ptr<ICameraDeviceSession> &session)
	{
		using aidl::android::hardware::common::fmq::MQDescriptor;
		using aidl::android::hardware::common::fmq::SynchronizedReadWrite;
		std::lock_guard<std::mutex> hold(lock_);
		close();
		MQDescriptor<int8_t, SynchronizedReadWrite> queue;
		if (!session->getCaptureResultMetadataQueue(&queue).isOk() || queue.grantors.size() < 3 ||
		    queue.quantum != 1)
			return false;
		const long page = sysconf(_SC_PAGESIZE);
		uint8_t *at[3] = {};
		for (int i = 0; i < 3; ++i) {
			const auto &g = queue.grantors[i];
			if (g.fdIndex < 0 || size_t(g.fdIndex) >= queue.handle.fds.size() || g.offset < 0 || g.extent <= 0 ||
			    (i < 2 && g.extent < int64_t(sizeof(uint64_t)))) {
				close();
				return false;
			}
			const off_t start = g.offset / page * page;
			const size_t length = size_t(g.offset - start + g.extent);
			void *map = mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_SHARED,
					 queue.handle.fds[g.fdIndex].get(), start);
			if (map == MAP_FAILED) {
				close();
				return false;
			}
			maps_.push_back({ map, length });
			at[i] = static_cast<uint8_t *>(map) + (g.offset - start);
		}
		read_ = reinterpret_cast<std::atomic<uint64_t> *>(at[0]);
		write_ = reinterpret_cast<std::atomic<uint64_t> *>(at[1]);
		ring_ = at[2];
		size_ = uint64_t(queue.grantors[2].extent);
		return true;
	}

	/* R's metadata: inline, or read from the queue into SCRATCH; nullptr
	 * if the queue does not hold it. Each physical camera's metadata
	 * follows it there and is read too (into PHYSICAL if given, by camera
	 * ID). Results come in the HAL's order. */
	const CameraMetadata *metadataOf(const CaptureResult &r, CameraMetadata *scratch,
					 std::vector<std::pair<std::string, CameraMetadata>> *physical = nullptr)
	{
		std::lock_guard<std::mutex> hold(lock_);
		const CameraMetadata *result = &r.result;
		if (r.fmqResultSize > 0) {
			if (!take(r.fmqResultSize, scratch))
				return nullptr;
			result = scratch;
		}
		for (const auto &p : r.physicalCameraMetadata) {
			CameraMetadata metadata;
			if (p.fmqMetadataSize > 0) {
				if (!take(p.fmqMetadataSize, &metadata))
					return nullptr;
			} else if (physical) {
				metadata = p.metadata;
			}
			if (physical)
				physical->emplace_back(p.physicalCameraId, std::move(metadata));
		}
		return result;
	}

private:
	bool take(int64_t size, CameraMetadata *out)
	{
		const uint64_t n = uint64_t(size);
		if (!ring_ || n > size_)
			return false;
		const uint64_t write = write_->load(std::memory_order_acquire);
		const uint64_t read = read_->load(std::memory_order_relaxed);
		if (write - read < n)
			return false;
		out->metadata.resize(n);
		const uint64_t at = read % size_, first = std::min(n, size_ - at);
		std::memcpy(out->metadata.data(), ring_ + at, first);
		std::memcpy(out->metadata.data() + first, ring_, n - first);
		read_->store(read + n, std::memory_order_release);
		return true;
	}

	void close()
	{
		for (const auto &[map, length] : maps_)
			munmap(map, length);
		maps_.clear();
		read_ = write_ = nullptr;
		ring_ = nullptr;
		size_ = 0;
	}

	std::mutex lock_;
	std::vector<std::pair<void *, size_t>> maps_;
	std::atomic<uint64_t> *read_ = nullptr, *write_ = nullptr;
	uint8_t *ring_ = nullptr;
	uint64_t size_ = 0;
};

class DeviceCallback : public BnCameraDeviceCallback {
public:
	ResultQueue resultQueue;	/* opened by the client after the session */
	std::mutex lock;
	std::condition_variable changed;
	std::map<int32_t, Pool> pools;	/* by stream ID */
	int errors = 0;
	int halRequests = 0;
	int64_t firstShutter = 0, lastShutter = 0;	/* ns, from frame 10 on */
	int shutters = 0;

	ndk::ScopedAStatus notify(const std::vector<NotifyMsg> &msgs) override
	{
		for (const NotifyMsg &msg : msgs) {
			if (msg.getTag() == NotifyMsg::shutter) {
				const auto &shutter = msg.get<NotifyMsg::shutter>();
				if (shutter.frameNumber < 3 || shutter.frameNumber % 30 == 0)
					std::printf("shutter %d at %lld\n", shutter.frameNumber,
						    static_cast<long long>(shutter.timestamp));
				std::lock_guard<std::mutex> hold(lock);
				if (shutter.frameNumber >= 10) {
					if (!shutters++)
						firstShutter = shutter.timestamp;
					lastShutter = shutter.timestamp;
				}
			} else {
				const auto &error = msg.get<NotifyMsg::error>();
				std::printf("error: frame %d stream %d code %d\n", error.frameNumber,
					    error.errorStreamId, static_cast<int>(error.errorCode));
				std::lock_guard<std::mutex> hold(lock);
				errors++;
			}
		}
		return ndk::ScopedAStatus::ok();
	}

	/* Hooks for a client that does more with results: the result itself
	 * with its metadata (inline or from resultQueue) and each filled or
	 * failed buffer, which the client may keep (true) and give back later
	 * with giveBack(). */
	virtual void result(const CaptureResult &, const CameraMetadata &) {}
	virtual bool keep(int32_t, int64_t, int32_t, bool) { return false; }

	void giveBack(int32_t streamId, int64_t bufferId)
	{
		std::lock_guard<std::mutex> hold(lock);
		auto it = pools.find(streamId);
		if (it != pools.end() && bufferId)
			it->second.free.push_back(bufferId);
		changed.notify_all();
	}

	ndk::ScopedAStatus processCaptureResult(const std::vector<CaptureResult> &results) override
	{
		for (const CaptureResult &result : results) {
			CameraMetadata scratch;
			const CameraMetadata *metadata = resultQueue.metadataOf(result, &scratch);
			if (!metadata) {
				std::fprintf(stderr, "frame %d: result metadata not in the queue (%lld bytes)\n",
					     result.frameNumber, static_cast<long long>(result.fmqResultSize));
				std::lock_guard<std::mutex> hold(lock);
				errors++;
			} else {
				this->result(result, *metadata);
			}
			for (const StreamBuffer &buffer : result.outputBuffers) {
				/* The buffer is ready once its release fence signals. */
				if (!buffer.releaseFence.fds.empty()) {
					struct pollfd fence = { buffer.releaseFence.fds[0].get(), POLLIN, 0 };
					poll(&fence, 1, 1000);
				}
				bool ok = buffer.status == BufferStatus::OK;
				bool kept = keep(buffer.streamId, buffer.bufferId, result.frameNumber, ok);
				std::lock_guard<std::mutex> hold(lock);
				auto it = pools.find(buffer.streamId);
				if (it == pools.end())
					continue;
				Pool &pool = it->second;
				if (buffer.bufferId && !kept)
					pool.free.push_back(buffer.bufferId);
				pool.completed++;
				if (ok && result.frameNumber > pool.lastFilled) {
					pool.lastFilled = result.frameNumber;
					pool.lastFilledBuffer = buffer.bufferId;
				}
				changed.notify_all();
			}
		}
		return ndk::ScopedAStatus::ok();
	}

	ndk::ScopedAStatus requestStreamBuffers(const std::vector<BufferRequest> &requests,
						std::vector<StreamBufferRet> *buffers,
						BufferRequestStatus *status) override
	{
		size_t served = 0;
		std::unique_lock<std::mutex> hold(lock);
		halRequests++;
		buffers->clear();
		for (const BufferRequest &request : requests) {
			StreamBufferRet ret;
			ret.streamId = request.streamId;
			auto it = pools.find(request.streamId);
			if (it == pools.end()) {
				ret.val = StreamBuffersVal::make<StreamBuffersVal::error>(
					StreamBufferRequestError::STREAM_DISCONNECTED);
				buffers->push_back(std::move(ret));
				continue;
			}
			Pool &pool = it->second;
			/* As a Surface would: wait a little for a buffer to come back. */
			const size_t freeAtAsk = pool.free.size();
			const auto asked = std::chrono::steady_clock::now();
			changed.wait_for(hold, std::chrono::milliseconds(500),
					 [&] { return !pool.free.empty(); });
			/* Lab: APS_FENCE_TIMING=1 also logs these waits, every 60. */
			static const bool timing = getenv("APS_FENCE_TIMING") && !strcmp(getenv("APS_FENCE_TIMING"), "1");
			if (timing) {
				static double total = 0, longest = 0;
				static int count = 0, empty = 0;
				const double ms = std::chrono::duration<double, std::milli>(
					std::chrono::steady_clock::now() - asked).count();
				total += ms; longest = std::max(longest, ms); empty += freeAtAsk == 0;
				if (++count == 60) {
					fprintf(stderr, "buffer request stream %d: %.1f ms average wait, %.1f longest, "
						"%d of 60 found none free (%zu free now)\n", request.streamId,
						total / count, longest, empty, pool.free.size());
					total = longest = 0; count = empty = 0;
				}
			}
			std::vector<StreamBuffer> out;
			for (int i = 0; i < request.numBuffersRequested && !pool.free.empty(); i++) {
				StreamBuffer buffer;
				buffer.streamId = request.streamId;
				buffer.bufferId = pool.free.back();
				buffer.buffer = duplicate(pool.allocation.buffers[buffer.bufferId - 1]);
				buffer.status = BufferStatus::OK;
				pool.free.pop_back();
				out.push_back(std::move(buffer));
			}
			if (out.empty()) {
				ret.val = StreamBuffersVal::make<StreamBuffersVal::error>(
					StreamBufferRequestError::NO_BUFFER_AVAILABLE);
			} else {
				served++;
				ret.val = StreamBuffersVal::make<StreamBuffersVal::buffers>(std::move(out));
			}
			buffers->push_back(std::move(ret));
		}
		*status = served == requests.size() ? BufferRequestStatus::OK :
			  served ? BufferRequestStatus::FAILED_PARTIAL : BufferRequestStatus::FAILED_UNKNOWN;
		return ndk::ScopedAStatus::ok();
	}

	ndk::ScopedAStatus returnStreamBuffers(const std::vector<StreamBuffer> &buffers) override
	{
		std::lock_guard<std::mutex> hold(lock);
		for (const StreamBuffer &buffer : buffers) {
			auto it = pools.find(buffer.streamId);
			if (it != pools.end() && buffer.bufferId)
				it->second.free.push_back(buffer.bufferId);
		}
		changed.notify_all();
		return ndk::ScopedAStatus::ok();
	}
};

/*
 * The lab's camera opens and closes, one at a time across all its clients
 * (the bridges, the collectors): OPLUS's layer does not survive a session
 * opening while another one closes (its open watchdog aborts the provider,
 * or the close finds the timer's mutex destroyed). Held from a device's
 * open() through its first configureStreams(), and over flush() and close().
 * A holder that hangs is waited for six seconds at most, then gone on
 * without. The lock file is in the lab's /tmp, shared by every user there
 * (sticky, so opened without O_CREAT when it exists).
 */
class HalTransition {
public:
	explicit HalTransition(const char *what)
	{
		const char *path = "/tmp/omarchy-camera-transition.lock";
		fd_ = ::open(path, O_RDONLY | O_CLOEXEC);
		if (fd_ < 0 && errno == ENOENT) {
			/* readable by every lab user, whatever the umask */
			fd_ = ::open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
			if (fd_ >= 0)
				fchmod(fd_, 0644);
		}
		if (fd_ < 0)
			fd_ = ::open(path, O_RDONLY | O_CLOEXEC);
		if (fd_ < 0) {
			std::fprintf(stderr, "cam-hal: no camera transition lock (%s)\n", std::strerror(errno));
			return;
		}
		const auto start = std::chrono::steady_clock::now();
		while (flock(fd_, LOCK_EX | LOCK_NB)) {
			if (errno != EWOULDBLOCK && errno != EINTR) {
				std::fprintf(stderr, "cam-hal: camera transition lock: %s\n", std::strerror(errno));
				release();
				return;
			}
			if (std::chrono::steady_clock::now() - start > std::chrono::seconds(6)) {
				std::fprintf(stderr, "cam-hal: another camera's open or close still holds the lock "
					     "after 6 s; %s without it\n", what);
				release();
				return;
			}
			usleep(5000);
		}
		const double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		if (waited > 0.05)
			std::fprintf(stderr, "cam-hal: %s waited %.2f s for another camera's open or close\n", what, waited);
	}
	~HalTransition() { release(); }
	HalTransition(const HalTransition &) = delete;
	HalTransition &operator=(const HalTransition &) = delete;
	void release()
	{
		if (fd_ >= 0) {
			flock(fd_, LOCK_UN);
			::close(fd_);
			fd_ = -1;
		}
	}

private:
	int fd_ = -1;
};

/*
 * One stock session at a time (the collectors', OPLUS's photo modes), held
 * from before its camera opens until it has closed: the provider's OEM layer
 * did not survive two at once (one configured while the other one's requests
 * ran crashed it in SensorModeSelector::SelectSensorModeForSystemCam; one
 * closed while the other one streamed, and the other one's buffers stopped).
 * A next session (a camera or mode switch) can start beside the last one's
 * close: it opens its camera the moment that one has closed. The bridge's
 * basic sessions do not take it; they run beside a stock one (dual view).
 */
class StockSession {
public:
	StockSession() = default;
	~StockSession() { release(); }
	StockSession(const StockSession &) = delete;
	StockSession &operator=(const StockSession &) = delete;
	/* Waits (seconds at most) for the last stock session to have closed;
	 * false if it has not (or the lock is missing) */
	bool acquire(int seconds)
	{
		const char *path = "/tmp/omarchy-camera-stock-session.lock";
		fd_ = ::open(path, O_RDONLY | O_CLOEXEC);
		if (fd_ < 0 && errno == ENOENT) {
			fd_ = ::open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
			if (fd_ >= 0)
				fchmod(fd_, 0644);
		}
		if (fd_ < 0)
			fd_ = ::open(path, O_RDONLY | O_CLOEXEC);
		if (fd_ < 0) {
			std::fprintf(stderr, "cam-hal: no stock session lock (%s)\n", std::strerror(errno));
			return false;
		}
		const auto start = std::chrono::steady_clock::now();
		while (flock(fd_, LOCK_EX | LOCK_NB)) {
			if ((errno != EWOULDBLOCK && errno != EINTR) ||
			    std::chrono::steady_clock::now() - start > std::chrono::seconds(seconds)) {
				std::fprintf(stderr, "cam-hal: the last stock session has not closed after %d s\n", seconds);
				release();
				return false;
			}
			usleep(2000);
		}
		const double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		if (waited > 0.05)
			std::fprintf(stderr, "cam-hal: waited %.2f s for the last stock session to close\n", waited);
		return true;
	}
	void release()
	{
		if (fd_ >= 0) {
			flock(fd_, LOCK_UN);
			::close(fd_);
			fd_ = -1;
		}
	}

private:
	int fd_ = -1;
};

/* Whether the HAL manages the stream's buffers (asks for them as it needs them). */
inline bool halBufferManagement(const camera_metadata_t *characteristics)
{
	camera_metadata_ro_entry_t e;
	return !find_camera_metadata_ro_entry(characteristics,
					      ANDROID_INFO_SUPPORTED_BUFFER_MANAGEMENT_VERSION, &e) &&
	       e.count && e.data.u8[0] == ANDROID_INFO_SUPPORTED_BUFFER_MANAGEMENT_VERSION_HIDL_DEVICE_3_5;
}

inline Stream outputStream(int id, int width, int height, PixelFormat format, BufferUsage usage,
			   Dataspace dataSpace)
{
	Stream stream;
	stream.id = id;
	stream.streamType = StreamType::OUTPUT;
	stream.width = width;
	stream.height = height;
	stream.format = format;
	stream.usage = usage;
	stream.dataSpace = dataSpace;
	stream.rotation = StreamRotation::ROTATION_0;
	stream.groupId = -1;
	stream.sensorPixelModesUsed = { aidl::android::hardware::camera::metadata::SensorPixelMode::
					ANDROID_SENSOR_PIXEL_MODE_DEFAULT };
	stream.dynamicRangeProfile = aidl::android::hardware::camera::metadata::
		RequestAvailableDynamicRangeProfilesMap::
			ANDROID_REQUEST_AVAILABLE_DYNAMIC_RANGE_PROFILES_MAP_STANDARD;
	return stream;
}

/* Buffers for one configured stream (a JPEG stream's are WIDTH bytes, one row);
 * at most MOST of them when given. */
inline bool allocate(const HalStream &hal, int width, int height, bool managed, Pool *pool,
		     int extra = 0, int most = 0)
{
	static std::shared_ptr<IAllocator> allocator =
		IAllocator::fromBinder(ndk::SpAIBinder(AServiceManager_waitForService(kAllocator)));
	BufferDescriptorInfo descriptor;
	std::snprintf(reinterpret_cast<char *>(descriptor.name.data()), descriptor.name.size(),
		      "cam-client");
	descriptor.width = width;
	descriptor.height = height;
	descriptor.layerCount = 1;
	descriptor.format = hal.overrideFormat;
	descriptor.usage = static_cast<BufferUsage>(static_cast<int64_t>(hal.producerUsage) |
						    static_cast<int64_t>(BufferUsage::CPU_READ_OFTEN));
	/* The HAL may hold maxBuffers; a few more cover the trip back to it. */
	int count = std::max(hal.maxBuffers, 1) + (managed ? 4 : 0) + extra;
	if (most > 0)
		count = std::min(count, most);
	ndk::ScopedAStatus status = allocator ? allocator->allocate2(descriptor, count, &pool->allocation)
					      : ndk::ScopedAStatus::fromExceptionCode(EX_NULL_POINTER);
	if (!status.isOk()) {
		std::fprintf(stderr, "allocate: %s\n", status.getDescription().c_str());
		return false;
	}
	for (int id = pool->allocation.buffers.size(); id > 0; id--)
		pool->free.push_back(id);
	std::printf("stream %d: format 0x%x, producer usage 0x%llx, %zu buffers, stride %d\n",
		    hal.id, static_cast<int>(hal.overrideFormat),
		    static_cast<unsigned long long>(hal.producerUsage),
		    pool->allocation.buffers.size(), pool->allocation.stride);
	return true;
}

/* One request of a submit(): its frame, settings (none: as before) and streams */
struct Ask {
	int frame;
	const CameraMetadata *settings;
	std::vector<int32_t> streams;
};

/* Requests in one call (a high-speed session's burst: the HAL batches what
 * comes together); their buffers come from the HAL's asking when it manages
 * them, else from the pools. */
inline bool submit(const std::shared_ptr<ICameraDeviceSession> &session,
		   const std::shared_ptr<DeviceCallback> &callback, bool managed,
		   const std::vector<Ask> &asks)
{
	/* Lab: APS_REPEAT_SETTINGS=1 sends settings unchanged since the last
	 * request empty, which the HAL takes as the last ones (as Android's
	 * framework sends a repeating request); APS_SUBMIT_TIMING=1 logs how long
	 * the HAL takes to accept requests, every 60. */
	static const bool repeatSettings = getenv("APS_REPEAT_SETTINGS") && !strcmp(getenv("APS_REPEAT_SETTINGS"), "1");
	static const bool submitTiming = getenv("APS_SUBMIT_TIMING") && !strcmp(getenv("APS_SUBMIT_TIMING"), "1");
	static const ICameraDeviceSession *lastSession = nullptr;
	static std::vector<uint8_t> lastSettings;
	std::vector<CaptureRequest> requests;
	for (const Ask &ask : asks) {
		CaptureRequest request;
		request.frameNumber = ask.frame;
		if (ask.settings) {
			if (repeatSettings && session.get() == lastSession && ask.settings->metadata == lastSettings) {
				/* empty: the HAL's last settings */
			} else {
				request.settings = *ask.settings;
				lastSession = session.get();
				lastSettings = ask.settings->metadata;
			}
		}
		request.inputBuffer.streamId = -1;
		for (int32_t id : ask.streams) {
			StreamBuffer buffer;
			buffer.streamId = id;
			buffer.status = BufferStatus::OK;
			if (!managed) {
				std::unique_lock<std::mutex> hold(callback->lock);
				Pool &pool = callback->pools[id];
				if (!callback->changed.wait_for(hold, std::chrono::seconds(5),
								[&] { return !pool.free.empty(); }))
					return false;
				buffer.bufferId = pool.free.back();
				pool.free.pop_back();
				buffer.buffer = duplicate(pool.allocation.buffers[buffer.bufferId - 1]);
			}
			request.outputBuffers.push_back(std::move(buffer));
		}
		requests.push_back(std::move(request));
	}
	int32_t accepted = 0;
	const auto submitted = std::chrono::steady_clock::now();
	ndk::ScopedAStatus status = session->processCaptureRequest(requests, {}, &accepted);
	if (submitTiming) {
		static int calls = 0;
		static double total = 0, longest = 0;
		const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - submitted).count();
		total += ms;
		longest = std::max(longest, ms);
		if (++calls == 60) {
			std::fprintf(stderr, "submit: %.1f ms average, %.1f ms longest (60 calls)\n", total / calls, longest);
			calls = 0;
			total = longest = 0;
		}
	}
	if (!status.isOk() || accepted != static_cast<int32_t>(requests.size())) {
		std::fprintf(stderr, "frame %d: %s\n", asks.front().frame,
			     status.getDescription().c_str());
		return false;
	}
	return true;
}

/* A request for the given streams */
inline bool submit(const std::shared_ptr<ICameraDeviceSession> &session,
		   const std::shared_ptr<DeviceCallback> &callback, bool managed, int frame,
		   const CameraMetadata *settings, const std::vector<int32_t> &streams)
{
	return submit(session, callback, managed, { Ask{ frame, settings, streams } });
}

/* Copies LENGTH bytes of a buffer (all of it if 0) to a file. */
inline bool save(const NativeHandle &handle, const char *out, off_t length)
{
	int fd = handle.fds[0].get();
	off_t size = lseek(fd, 0, SEEK_END);
	void *map = mmap(nullptr, size, PROT_READ, MAP_SHARED, fd, 0);
	if (map == MAP_FAILED)
		return false;
	if (!length || length > size)
		length = size;
	bool ok = false;
	int file = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (file >= 0) {
		ok = write(file, map, length) == length;
		close(file);
	}
	munmap(map, size);
	return ok;
}

/* The largest output size the camera offers in FORMAT. */
inline bool largest(const camera_metadata_t *characteristics, int32_t format, int *width,
		    int *height)
{
	camera_metadata_ro_entry_t e;
	if (find_camera_metadata_ro_entry(characteristics,
					  ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, &e))
		return false;
	*width = *height = 0;
	for (size_t i = 0; i + 3 < e.count; i += 4)
		if (e.data.i32[i] == format &&
		    e.data.i32[i + 3] == ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT &&
		    int64_t(e.data.i32[i + 1]) * e.data.i32[i + 2] > int64_t(*width) * *height) {
			*width = e.data.i32[i + 1];
			*height = e.data.i32[i + 2];
		}
	return *width > 0;
}
