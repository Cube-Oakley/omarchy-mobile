// SPDX-License-Identifier: MIT
// Bounded experimental capture: I420, packed RAW10 or little-endian RAW16 plus full capture results.
// No APS processing and no provider callback replacement. Capture buffers stay
// retained until close or a checked between-shot release; live preview recycles
// only completed buffers.
#include "cam-hal.h"
#include "aps-native-handle.h"
#include <atomic>
#include <deque>
#include <functional>
#include <cerrno>
#include <cmath>
#include <dlfcn.h>
#include <set>
#include <sys/stat.h>
#include <thread>
#include "cam-aps-plan.h"
#include "aps-preview-socket.h"

// Same clock domain as REALTIME sensor timestamps on this device. Separate
// sensor exposure time from callback delivery, setup and post-capture export.
static int64_t bootNs()
{
    struct timespec now;
    if (clock_gettime(CLOCK_BOOTTIME, &now)) return 0;
    return static_cast<int64_t>(now.tv_sec) * 1000000000 + now.tv_nsec;
}

static void timing(const char *stage)
{
    std::fprintf(stderr, "APS_HAL_TIMING\t%s\t%lld\n", stage, static_cast<long long>(bootNs()));
}

static bool writeNew(const std::string &path, const void *bytes, size_t size)
{
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) { std::fprintf(stderr, "%s: %s\n", path.c_str(), strerror(errno)); return false; }
    const char *p = static_cast<const char *>(bytes);
    bool ok = true;
    while (size) {
        ssize_t n = write(fd, p, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { ok = false; break; }
        p += n;
        size -= n;
    }
    if (close(fd)) ok = false;
    if (!ok) unlink(path.c_str());
    return ok;
}

#include "aps-capture-server.h"

static bool valid(const CameraMetadata &value)
{
    size_t size = value.metadata.size();
    return size >= 48 && size <= 4 * 1024 * 1024 &&
        !validate_camera_metadata_structure(metadata(value), &size) &&
        get_camera_metadata_size(metadata(value)) == size;
}

// Match Camera3OutputUtils::sendCaptureResult: final metadata, earlier partials,
// then sort using stock libcamera_metadata. Preserve vendor status transitions
// on the SDK path; reject conflicting standard capture values in this probe.
// A standard tag may still differ between partials (3A states on feature
// 73's full-resolution frame, a color-correction entry on an idle preview
// frame, October 17): the framework would keep both entries, here the final
// partial's value wins.
static bool merge(const std::map<int, CameraMetadata> &parts, CameraMetadata *result, bool stockSdk = false)
{
    if (parts.empty()) return false;
    size_t entries = 0, data = 0;
    std::map<uint32_t, camera_metadata_ro_entry_t> tags;
    std::set<uint32_t> superseded;
    const auto final = std::prev(parts.end());
    for (const auto &[number, value] : parts) {
        if (!valid(value)) return false;
        entries += get_camera_metadata_entry_count(metadata(value));
        data += get_camera_metadata_data_count(metadata(value));
        for (size_t i = 0; i < get_camera_metadata_entry_count(metadata(value)); ++i) {
            camera_metadata_ro_entry_t e;
            if (get_camera_metadata_ro_entry(metadata(value), i, &e)) return false;
            auto [prior, inserted] = tags.emplace(e.tag, e);
            if (!inserted) {
                const auto &p = prior->second;
                if (p.type != e.type || p.count != e.count ||
                    memcmp(p.data.u8, e.data.u8, e.count * camera_metadata_type_size[e.type])) {
                    camera_metadata_ro_entry_t last;
                    if (stockSdk && p.type == e.type && e.tag < 0x80000000u &&
                        !find_camera_metadata_ro_entry(metadata(final->second), e.tag, &last)) {
                        superseded.insert(e.tag);
                        std::fprintf(stderr, "standard tag changed between partials tag=0x%x part=%d count=%zu/%zu; final kept\n",
                                     e.tag, number, p.count, e.count);
                        continue;
                    }
                    if (!stockSdk || e.tag < 0x80000000u || p.type != e.type) {
                        std::fprintf(stderr, "conflicting partial tag 0x%x in part %d type=%d count=%zu\n", e.tag, number, e.type, e.count);
                        return false;
                    }
                    std::fprintf(stderr, "preserving vendor partial transition tag=0x%x part=%d\n", e.tag, number);
                }
            }
        }
    }
    camera_metadata_t *merged = allocate_camera_metadata(entries, data);
    if (!merged) return false;
    bool ok = append_camera_metadata(merged, metadata(final->second)) == 0;
    for (auto it = parts.begin(); it != final; ++it) {
        camera_metadata_t *part = superseded.empty() ? nullptr : clone_camera_metadata(metadata(it->second));
        if (!superseded.empty() && !part) { ok = false; continue; }
        for (const uint32_t tag : superseded) {
            camera_metadata_entry_t entry;
            if (!find_camera_metadata_entry(part, tag, &entry) && delete_camera_metadata_entry(part, entry.index)) ok = false;
        }
        if (append_camera_metadata(merged, part ? part : metadata(it->second))) ok = false;
        if (part) free_camera_metadata(part);
    }
    if (sort_camera_metadata(merged)) ok = false;
    const uint8_t *bytes = reinterpret_cast<const uint8_t *>(merged);
    if (ok) result->metadata.assign(bytes, bytes + get_camera_metadata_size(merged));
    free_camera_metadata(merged);
    return ok && valid(*result);
}

struct Frame {
    std::map<int, CameraMetadata> parts;
    std::map<std::string, CameraMetadata> physical;
    int64_t buffer = 0, dolBuffer = 0, rejectedBuffer = 0, shutter = 0;
    int64_t shutterDelivered = 0, metadataDelivered = 0, bufferReady = 0, dolReady = 0;
    bool final = false, stockSdk = false, preparationBufferRejected = false;
    bool previewDropped = false;	// an ERROR preview buffer right after a full-resolution capture
    bool counted = false;	// in completeCount (lab timing)
};

class BurstCallback final : public DeviceCallback {
public:
    int partialCount = 1, firstFrame = 0, total = 0, previewFrames = 0, dolStream = -1, captureEnd = INT_MAX;
    bool inspectSdkPreparation = false;
    // Feature 73: the capture frames read out at full resolution, which go to
    // the full-size stream alone (no RAW or DOL buffer of their own).
    int fullStream = -1, lastFullFrame = INT_MIN / 2;
    std::set<int> fullFrames;
    // The sensor's switch back from the full-resolution mode drops preview
    // buffers for a while (into the next shot's warmup): not failures.
    bool afterFullFrame(int number) const { return number > lastFullFrame && number <= lastFullFrame + 30; }
    std::map<int, Frame> frames;
    std::map<int32_t, std::set<int64_t>> retainedBuffers;
    int liveFirst = -1, liveSubmitted = -1;
    int shutterCount = 0, completeCount = 0;	// lab timing (APS_FENCE_TIMING)

    bool expectedFrame(int number) const
    {
        return number >= firstFrame && (number < total ||
            (liveFirst >= total && number >= liveFirst && number <= liveSubmitted));
    }

    ndk::ScopedAStatus notify(const std::vector<NotifyMsg> &messages) override
    {
        std::lock_guard<std::mutex> hold(lock);
        for (const auto &message : messages) {
            if (message.getTag() == NotifyMsg::shutter) {
                const auto &s = message.get<NotifyMsg::shutter>();
                if (!expectedFrame(s.frameNumber) || frames[s.frameNumber].shutter)
                    ++errors;
                else {
                    frames[s.frameNumber].shutter = s.timestamp;
                    frames[s.frameNumber].shutterDelivered = bootNs();
                    ++shutterCount;
                }
            } else {
                const auto &e = message.get<NotifyMsg::error>();
                std::fprintf(stderr, "HAL error: frame=%d stream=%d code=%d\n",
                             e.frameNumber, e.errorStreamId, static_cast<int>(e.errorCode));
                // The preview buffer dropped after a full-resolution capture,
                // or by an inspected preparation (see processCaptureResult),
                // is not a failure.
                if (!(static_cast<int>(e.errorCode) == 4 /* ERROR_BUFFER */ && e.errorStreamId == 1 &&
                      (afterFullFrame(e.frameNumber) || (inspectSdkPreparation && e.frameNumber == previewFrames - 1))))
                    ++errors;
            }
        }
        changed.notify_all();
        return ndk::ScopedAStatus::ok();
    }

    ndk::ScopedAStatus processCaptureResult(const std::vector<CaptureResult> &results) override
    {
        for (const auto &r : results) {
            // From the result queue in the HAL's order, before any fence wait.
            CameraMetadata scratch;
            std::vector<std::pair<std::string, CameraMetadata>> physical;
            const CameraMetadata *meta = resultQueue.metadataOf(r, &scratch, &physical);
            if (previewFrames) std::fprintf(stderr,
                "SDK result frame=%d partial=%d metadata=%zu buffers=%zu physical=%zu\n",
                r.frameNumber, r.partialResult, meta ? meta->metadata.size() : 0, r.outputBuffers.size(), r.physicalCameraMetadata.size());
            bool fences = true;
            // Lab: APS_FENCE_TIMING=1 logs how long this callback (the HAL's
            // result thread) waits on release fences, every 60 buffers.
            static const bool fenceTiming = getenv("APS_FENCE_TIMING") && !strcmp(getenv("APS_FENCE_TIMING"), "1");
            for (const auto &b : r.outputBuffers) {
                if (b.releaseFence.fds.size() > 1 || !b.releaseFence.ints.empty()) fences = false;
                const auto waited = std::chrono::steady_clock::now();
                for (const auto &fd : b.releaseFence.fds) {
                    struct pollfd p = { fd.get(), POLLIN, 0 };
                    int rc;
                    do { rc = poll(&p, 1, 3000); } while (rc < 0 && errno == EINTR);
                    if (rc != 1 || !(p.revents & POLLIN) || (p.revents & (POLLERR | POLLNVAL)))
                        fences = false;
                }
                if (fenceTiming) {
                    static double total = 0, longest = 0;
                    static int count = 0, withFence = 0;
                    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - waited).count();
                    total += ms; longest = std::max(longest, ms); withFence += !b.releaseFence.fds.empty();
                    if (++count == 60) {
                        std::fprintf(stderr, "fence wait: %.1f ms average, %.1f ms longest (60 buffers, %d with a fence)\n",
                                     total / count, longest, withFence);
                        total = longest = 0; count = withFence = 0;
                    }
                }
            }
            std::lock_guard<std::mutex> hold(lock);
            if (!expectedFrame(r.frameNumber)) { ++errors; changed.notify_all(); continue; }
            Frame &f = frames[r.frameNumber];
            f.stockSdk = previewFrames != 0;
            if (!fences || !meta) {
                std::fprintf(stderr, "frame %d: failed fence or metadata not in the queue (%lld bytes)\n",
                             r.frameNumber, static_cast<long long>(r.fmqResultSize));
                ++errors;
            }
            if (meta && !meta->metadata.empty()) {
                if (r.partialResult < 1 || r.partialResult > partialCount || !valid(*meta) ||
                    !f.parts.emplace(r.partialResult, *meta).second) ++errors;
                if (r.partialResult == partialCount) {
                    f.final = true;
                    f.metadataDelivered = bootNs();
                }
            }
            for (const auto &[id, metadata] : physical) {
                if (id.empty() || id.find_first_not_of("0123456789") != std::string::npos ||
                    !valid(metadata) || !f.physical.emplace(id, metadata).second)
                    { std::fprintf(stderr, "invalid/duplicate physical result frame=%d id=%s\n", r.frameNumber, id.c_str()); ++errors; }
            }
            for (const auto &b : r.outputBuffers) {
                const int expectedStream = r.frameNumber < previewFrames || r.frameNumber >= captureEnd ? 1 :
                    fullFrames.count(r.frameNumber) ? fullStream : 0;
                const bool isDol = dolStream >= 0 && r.frameNumber >= previewFrames && r.frameNumber < captureEnd && b.streamId == dolStream;
                auto pool = pools.find(isDol ? dolStream : expectedStream);
                int64_t &savedBuffer = isDol ? f.dolBuffer : f.buffer;
                // Feature 63 and main/tele-SAT feature 48 returned complete
                // preparation metadata but an ERROR preview buffer. Retain that
                // failure separately to inspect the ensuing RAW transaction;
                // never treat those preview pixels as a successful image.
                // Feature 73's preparation can be its full-resolution readout
                // (no preview from it; under HAL buffer management not even a
                // buffer: id 0).
                if (inspectSdkPreparation && r.frameNumber == previewFrames - 1 &&
                    b.streamId == 1 && b.status == BufferStatus::ERROR && fences &&
                    pool != pools.end() && !savedBuffer && !f.preparationBufferRejected &&
                    b.bufferId >= 0 && static_cast<size_t>(b.bufferId) <= pool->second.allocation.buffers.size()) {
                    f.preparationBufferRejected = true;
                    // An ERROR buffer has no valid pixels, but its returned
                    // ownership still needs tracking and eventual recycling.
                    if (b.bufferId && !retainedBuffers[1].insert(b.bufferId).second) ++errors;
                    else f.rejectedBuffer = b.bufferId;
                    ++pool->second.completed;
                    std::fprintf(stderr, "Stock preparation preview rejected: frame=%d buffer=%lld; pixels excluded\n",
                        r.frameNumber, static_cast<long long>(b.bufferId));
                    continue;
                }
                // After a full-resolution (QBC) capture the HAL drops the first
                // preview frames while the sensor switches back: an ERROR
                // preview buffer there is a dropped frame, not a failure.
                if (b.streamId == 1 && b.status == BufferStatus::ERROR && fences &&
                    afterFullFrame(r.frameNumber) && pool != pools.end() &&
                    !savedBuffer && !f.previewDropped && b.bufferId >= 0 &&
                    static_cast<size_t>(b.bufferId) <= pool->second.allocation.buffers.size()) {
                    // Id 0: under HAL buffer management it never took one.
                    if (b.bufferId && !retainedBuffers[1].insert(b.bufferId).second) ++errors;
                    else { f.previewDropped = true; f.rejectedBuffer = b.bufferId; }
                    ++pool->second.completed;
                    std::fprintf(stderr, "Preview frame %d dropped after the full-resolution capture\n", r.frameNumber);
                    continue;
                }
                if ((!isDol && b.streamId != expectedStream) || pool == pools.end() || b.status != BufferStatus::OK || savedBuffer ||
                    f.preparationBufferRejected ||
                    b.bufferId < 1 || static_cast<size_t>(b.bufferId) > pool->second.allocation.buffers.size())
                    { std::fprintf(stderr, "invalid buffer frame=%d stream=%d expected=%d id=%lld status=%d prior=%lld\n",
                        r.frameNumber, b.streamId, expectedStream, static_cast<long long>(b.bufferId),
                        static_cast<int>(b.status), static_cast<long long>(savedBuffer)); ++errors; }
                else if (fences) {
                    // Capture results remain retained until close. The live
                    // preview path explicitly releases only completed preview
                    // results. Reuse before that release would corrupt pixels.
                    if (!retainedBuffers[b.streamId].insert(b.bufferId).second) {
                        std::fprintf(stderr, "retained buffer reused: stream=%d buffer=%lld frame=%d\n",
                            b.streamId, static_cast<long long>(b.bufferId), r.frameNumber);
                        ++errors;
                    } else {
                        savedBuffer = b.bufferId;
                        (isDol ? f.dolReady : f.bufferReady) = bootNs();
                    }
                }
                if (pool != pools.end()) ++pool->second.completed;
            }
            if (!f.counted && f.final && (f.buffer || f.previewDropped || f.preparationBufferRejected)) {
                f.counted = true;
                ++completeCount;
            }
            changed.notify_all();
        }
        return ndk::ScopedAStatus::ok();
    }

    ndk::ScopedAStatus returnStreamBuffers(const std::vector<StreamBuffer> &buffers) override
    {
        for (const auto &buffer : buffers) {
            bool ready = buffer.releaseFence.fds.size() <= 1 && buffer.releaseFence.ints.empty();
            for (const auto &fd : buffer.releaseFence.fds) {
                struct pollfd fence = {fd.get(), POLLIN, 0};
                int rc;
                do { rc = poll(&fence, 1, 3000); } while (rc < 0 && errno == EINTR);
                ready = ready && rc == 1 && (fence.revents & POLLIN) &&
                    !(fence.revents & (POLLERR | POLLNVAL));
            }
            std::lock_guard<std::mutex> hold(lock);
            auto pool = pools.find(buffer.streamId);
            if (!ready || pool == pools.end() || buffer.bufferId < 1 ||
                static_cast<size_t>(buffer.bufferId) > pool->second.allocation.buffers.size() ||
                retainedBuffers[buffer.streamId].count(buffer.bufferId) ||
                std::find(pool->second.free.begin(), pool->second.free.end(), buffer.bufferId) != pool->second.free.end()) {
                std::fprintf(stderr, "invalid returned buffer: stream=%d buffer=%lld\n",
                    buffer.streamId, static_cast<long long>(buffer.bufferId));
                ++errors;
            } else pool->second.free.push_back(buffer.bufferId);
            changed.notify_all();
        }
        return ndk::ScopedAStatus::ok();
    }

    bool complete(int expected = -1) const
    {
        if (expected < 0) expected = total;
        for (int number = firstFrame; number < expected; ++number) {
            auto it = frames.find(number);
            if (it == frames.end() || !it->second.shutter || !it->second.final) return false;
            if (!it->second.buffer && !it->second.previewDropped && !(inspectSdkPreparation && number == previewFrames - 1 &&
                    it->second.preparationBufferRejected)) return false;
            if (dolStream >= 0 && number >= previewFrames && number < captureEnd && !fullFrames.count(number) &&
                !it->second.dolBuffer) return false;
        }
        return true;
    }
};

static bool savePixels(const NativeHandle &handle, const AHardwareBuffer_Desc &desc,
                    const std::string &path, int *chromaOffset = nullptr)
{
    void *lib = dlopen("libnativewindow.so", RTLD_NOW);
    if (!lib) { std::fprintf(stderr, "libnativewindow: %s\n", dlerror()); return false; }
    auto import = reinterpret_cast<ApsImportBuffer>(dlsym(lib, "AHardwareBuffer_createFromHandle"));
    auto lock = reinterpret_cast<decltype(&AHardwareBuffer_lockPlanes)>(dlsym(lib, "AHardwareBuffer_lockPlanes"));
    auto unlock = reinterpret_cast<decltype(&AHardwareBuffer_unlock)>(dlsym(lib, "AHardwareBuffer_unlock"));
    auto release = reinterpret_cast<decltype(&AHardwareBuffer_release)>(dlsym(lib, "AHardwareBuffer_release"));
    if (!import || !lock || !unlock || !release) return false;
    if (handle.fds.empty() || handle.fds.size() > 1024 || handle.ints.size() > 1024) return false;
    const size_t count = handle.fds.size() + handle.ints.size();
    auto *native = static_cast<native_handle_t *>(calloc(1, sizeof(native_handle_t) + count * sizeof(int)));
    if (!native) return false;
    native->version = sizeof(native_handle_t);
    native->numFds = handle.fds.size();
    native->numInts = handle.ints.size();
    for (size_t i = 0; i < handle.fds.size(); ++i) native->data[i] = handle.fds[i].get();
    std::copy(handle.ints.begin(), handle.ints.end(), native->data + handle.fds.size());
    AHardwareBuffer *buffer = nullptr;
    int rc = import(&desc, native, kCloneNativeHandle, &buffer);
    free(native); // CLONE does not take ownership of the allocator's descriptors.
    if (rc || !buffer) { std::fprintf(stderr, "AHardwareBuffer import: %d\n", rc); return false; }
    AHardwareBuffer_Planes planes{};
    rc = lock(buffer, AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, nullptr, &planes);
    if (rc) { std::fprintf(stderr, "lockPlanes: %d\n", rc); release(buffer); return false; }
    const bool raw10 = desc.format == static_cast<uint32_t>(PixelFormat::RAW10);
    const bool raw16 = desc.format == static_cast<uint32_t>(PixelFormat::RAW16);
    const bool raw = raw10 || raw16;
    bool ok = planes.planeCount == (raw ? 1u : 3u);
    std::vector<uint8_t> pixels;
    pixels.reserve(static_cast<size_t>(desc.width) * desc.height * (raw16 ? 8 : raw10 ? 5 : 6) / 4);
    if (raw && ok) {
        const auto &plane = planes.planes[0];
        const size_t rowBytes = raw16 ? desc.width * 2 : desc.width / 4 * 5;
        std::printf("RAW%u mapper: planes=%u rowStride=%u pixelStride=%u\n",
                    raw16 ? 16 : 10, planes.planeCount, plane.rowStride, plane.pixelStride);
        // Packed RAW10 has no integer pixel stride. Never guess a row stride
        // from allocator width or a private native_handle field.
        ok = plane.data && plane.pixelStride == (raw16 ? 2u : 0u) && plane.rowStride >= rowBytes;
        if (ok) {
            const auto *bytes = static_cast<const uint8_t *>(plane.data);
            for (unsigned y = 0; y < desc.height; ++y)
                pixels.insert(pixels.end(), bytes + y * plane.rowStride,
                              bytes + y * plane.rowStride + rowBytes);
        }
    }
    // The interleaved chroma plane's offset, as the mapper lays it out (the
    // viewfinder's dma-buf is checked against it before it is shown).
    if (chromaOffset && !raw && ok) {
        const auto *y = static_cast<const uint8_t *>(planes.planes[0].data);
        const auto *u = static_cast<const uint8_t *>(planes.planes[1].data);
        const auto *v = static_cast<const uint8_t *>(planes.planes[2].data);
        ok = y && u == v + 1 && v > y && planes.planes[1].pixelStride == 2 && planes.planes[2].pixelStride == 2 &&
            v - y <= 64 * 1024 * 1024;
        *chromaOffset = ok ? int(v - y) : 0;
    }
    for (unsigned p = 0; !raw && ok && p < 3; ++p) {
        const unsigned w = desc.width / (p ? 2 : 1), h = desc.height / (p ? 2 : 1);
        const auto &plane = planes.planes[p];
        if (!plane.data || !plane.pixelStride || plane.rowStride < (w - 1) * plane.pixelStride + 1) {
            ok = false; break;
        }
        const auto *bytes = static_cast<const uint8_t *>(plane.data);
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x)
                pixels.push_back(bytes[y * plane.rowStride + x * plane.pixelStride]);
    }
    int fence = -1;
    if (unlock(buffer, &fence)) ok = false;
    if (fence >= 0) {
        struct pollfd p = { fence, POLLIN, 0 };
        int ready;
        do { ready = poll(&p, 1, 3000); } while (ready < 0 && errno == EINTR);
        if (ready != 1 || !(p.revents & POLLIN) || (p.revents & (POLLERR | POLLNVAL))) ok = false;
        close(fence);
    }
    release(buffer);
    return ok && writeNew(path, pixels.data(), pixels.size());
}

// Whether F's result names its own exposure (saveFrame's check, the final
// partial winning as in merge()): at a lens switch the HAL can return a
// preview frame whose sensor timestamp is not its shutter's.
static bool sensorConsistent(const Frame &f)
{
    int64_t stamp = 0, exposure = 0;
    int32_t sensitivity = 0;
    for (const auto &[part, value] : f.parts) {
        camera_metadata_ro_entry_t e;
        if (!find_camera_metadata_ro_entry(metadata(value), ANDROID_SENSOR_TIMESTAMP, &e) && e.type == TYPE_INT64 && e.count == 1)
            stamp = e.data.i64[0];
        if (!find_camera_metadata_ro_entry(metadata(value), ANDROID_SENSOR_EXPOSURE_TIME, &e) && e.type == TYPE_INT64 && e.count == 1)
            exposure = e.data.i64[0];
        if (!find_camera_metadata_ro_entry(metadata(value), ANDROID_SENSOR_SENSITIVITY, &e) && e.type == TYPE_INT32 && e.count == 1)
            sensitivity = e.data.i32[0];
    }
    return stamp == f.shutter && exposure > 0 && sensitivity > 0;
}

// The zoom ratio F was taken at, from its result (0 if none): the viewfinder
// scales the shown frame toward the zoom asked for since.
static float frameZoom(const Frame &f)
{
    float zoom = 0;
    for (const auto &[part, value] : f.parts) {
        camera_metadata_ro_entry_t e;
        if (!find_camera_metadata_ro_entry(metadata(value), ANDROID_CONTROL_ZOOM_RATIO, &e) && e.type == TYPE_FLOAT &&
            e.count == 1 && std::isfinite(e.data.f[0]))
            zoom = e.data.f[0];
    }
    return zoom;
}

// A frame's integer vendor value by name (-1: none).
static int frameInt(const Frame &f, const char *name)
{
    const auto tag = aps_plan::ids.find(name);
    if (tag == aps_plan::ids.end()) return -1;
    for (const auto &[part, value] : f.parts) {
        camera_metadata_ro_entry_t e;
        if (!find_camera_metadata_ro_entry(metadata(value), tag->second, &e) && e.count >= 1)
            return e.type == TYPE_INT32 ? e.data.i32[0] : e.type == TYPE_BYTE ? e.data.u8[0] : -1;
    }
    return -1;
}

// Lab: APS_PREVIEW_DUMP=N keeps the N viewfinder frames from just before the
// first live zoom step (the first after APS_PREVIEW_DUMP_SKIP steps) as
// live-zoom-NNN.i420, with the zoom asked for and each frame's own in
// live-zoom.tsv: what the HAL's frames hold while zooming.
static std::atomic<int64_t> firstZoomStepNs{0};
static std::atomic<float> askedZoom{0};

static bool saveFrame(const Frame &f, const Pool &pool, const AHardwareBuffer_Desc &desc,
                      const std::string &prefix, std::string *manifest, bool exportPixels = true)
{
    CameraMetadata merged;
    if (!merge(f.parts, &merged, f.stockSdk)) {
        std::fprintf(stderr, "partial metadata merge failed: %s parts=%zu final=%d\n", prefix.c_str(), f.parts.size(), f.final);
        return false;
    }
    camera_metadata_ro_entry_t stamp, exposure, sensitivity;
    if (find_camera_metadata_ro_entry(metadata(merged), ANDROID_SENSOR_TIMESTAMP, &stamp) ||
        stamp.type != TYPE_INT64 || stamp.count != 1 || stamp.data.i64[0] != f.shutter ||
        find_camera_metadata_ro_entry(metadata(merged), ANDROID_SENSOR_EXPOSURE_TIME, &exposure) ||
        exposure.type != TYPE_INT64 || exposure.count != 1 || exposure.data.i64[0] <= 0 ||
        find_camera_metadata_ro_entry(metadata(merged), ANDROID_SENSOR_SENSITIVITY, &sensitivity) ||
        sensitivity.type != TYPE_INT32 || sensitivity.count != 1 || sensitivity.data.i32[0] <= 0) {
        std::fprintf(stderr, "missing or mismatched sensor metadata\n"); return false;
    }
    *manifest += "timestamp=" + std::to_string(f.shutter) + "\nexposure_ns=" +
        std::to_string(exposure.data.i64[0]) + "\nsensitivity=" + std::to_string(sensitivity.data.i32[0]) + "\n";
    if (!writeNew(prefix + ".metadata", merged.metadata.data(), merged.metadata.size())) return false;
    if (f.stockSdk) for (const auto &[part, value] : f.parts)
        if (!writeNew(prefix + ".part-" + std::to_string(part) + ".metadata", value.metadata.data(), value.metadata.size())) return false;
    for (const auto &[id, value] : f.physical) {
        if (!writeNew(prefix + ".physical-" + id + ".metadata", value.metadata.data(), value.metadata.size())) return false;
        *manifest += "physical=" + id + "\n";
    }
    return !exportPixels || savePixels(pool.allocation.buffers[f.buffer - 1], desc, prefix +
                      (desc.format == static_cast<uint32_t>(PixelFormat::RAW10) ? ".raw10" :
                       desc.format == static_cast<uint32_t>(PixelFormat::RAW16) ? ".raw16" : ".i420"));
}

// Deliver completed preparation frames while the capture thread waits for AF,
// stock decisions and RAW results. Display releases do not release capture's
// ownership: these pixels are still needed by metadata/preview exports. The
// publisher joins before keepPreview takes over the same socket and leases.
class PreparationPreview {
    std::shared_ptr<BurstCallback> callback_;
    ApsPreviewSocket &display_;
    HalStream stream_;
    std::string dir_, path_;
    int width_, height_, next_;
    std::atomic<bool> stop_{false};
    std::thread worker_;
    bool ok_ = true, finished_ = false;
    std::string leases_ = "event\tbuffer\tframe\tboottime_ns\n";
    std::string delivery_ = "frame\tbuffer\tsensor_ns\tbuffer_ready_ns\n";

    bool run() {
        const auto &pool = callback_->pools.at(1);
        while (!stop_) {
            std::vector<int64_t> released;
            if (!display_.released(&released)) return false;
            for (const int64_t id : released) {
                leases_ += "release\t" + std::to_string(id) + "\t" + std::to_string(next_) + "\t" + std::to_string(bootNs()) + "\n";
                std::lock_guard<std::mutex> hold(callback_->lock);
                if (!callback_->retainedBuffers[1].count(id)) return false;
            }
            Frame frame;
            bool preview = false;
            {
                std::unique_lock<std::mutex> hold(callback_->lock);
                auto ready = [&] {
                    const auto it = callback_->frames.find(next_);
                    return it != callback_->frames.end() && it->second.shutter && it->second.final &&
                        it->second.parts.size() == size_t(callback_->partialCount) &&
                        (it->second.buffer || it->second.preparationBufferRejected || it->second.previewDropped);
                };
                callback_->changed.wait_for(hold, std::chrono::milliseconds(20), [&] {
                    return stop_ || callback_->errors || ready();
                });
                if (callback_->errors) return false;
                if (stop_) break;
                if (!ready()) continue;
                frame = callback_->frames.at(next_);
                preview = next_ < callback_->previewFrames || next_ >= callback_->captureEnd;
            }
            const int number = next_++;
            if (!preview || frame.preparationBufferRejected || frame.previewDropped) continue;
            if (!frame.bufferReady || frame.dolBuffer) return false;
            if (!display_.connected()) {
                AHardwareBuffer_Desc desc{};
                desc.width = width_; desc.height = height_; desc.layers = 1;
                desc.stride = pool.allocation.stride;
                desc.format = static_cast<uint32_t>(stream_.overrideFormat);
                desc.usage = static_cast<uint64_t>(stream_.producerUsage) | AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN;
                const auto sample = dir_ + "/preparation-preview-first.i420";
                int chroma = 0;
                const int fd = pool.allocation.buffers[frame.buffer - 1].fds[0].get();
                if (!savePixels(pool.allocation.buffers[frame.buffer - 1], desc, sample, &chroma) ||
                    !verifyPreviewLayout(fd, width_, height_, desc.stride, chroma, sample) ||
                    !display_.connectTo(path_.c_str(), width_, height_, desc.stride, chroma, pool.allocation.buffers.size())) return false;
                timing("native-preview-connected");
            }
            bool held = false;
            if (!display_.publish(frame.buffer, number, frame.shutter,
                    pool.allocation.buffers[frame.buffer - 1].fds[0].get(), &held, frameZoom(frame))) return false;
            if (held) {
                leases_ += "lease\t" + std::to_string(frame.buffer) + "\t" + std::to_string(number) + "\t" + std::to_string(bootNs()) + "\n";
                delivery_ += std::to_string(number) + "\t" + std::to_string(frame.buffer) + "\t" +
                    std::to_string(frame.shutter) + "\t" + std::to_string(frame.bufferReady) + "\n";
            }
        }
        return true;
    }
public:
    PreparationPreview(const std::shared_ptr<BurstCallback> &callback, ApsPreviewSocket &display,
                       const HalStream &stream, const std::string &dir, int width, int height, int first, bool enabled)
        : callback_(callback), display_(display), stream_(stream), dir_(dir), width_(width), height_(height), next_(first) {
        const char *path = getenv("APS_PREVIEW_SOCKET");
        if (enabled && path && *path) {
            path_ = path;
            worker_ = std::thread([this] { ok_ = run(); });
        }
    }
    bool finish() {
        if (finished_) return ok_;
        finished_ = true;
        if (!worker_.joinable()) return ok_;
        stop_ = true;
        callback_->changed.notify_all();
        worker_.join();
        const bool saved = writeNew(dir_ + "/preparation-native-leases.tsv", leases_.data(), leases_.size()) &&
            writeNew(dir_ + "/preparation-preview-timing.tsv", delivery_.data(), delivery_.size());
        return ok_ = ok_ && saved;
    }
    ~PreparationPreview() { finish(); }
};

// While a zoom has two cameras streaming (SAT's transition zones), the HAL's
// preview can blend the main camera's frame into the telephoto's flat areas
// without its white balance: walls and tables turn bright green for a few
// frames (both chroma planes far below neutral). Stock's decision tags, the
// zoom rate and the 3A sync type leave it; stock's zoom keys with the asked
// ratio as the target make it rare (see zoomActive in main; the ultrawide's
// case was also the main lens's controls, left out of SAT requests there),
// and the basic preview's session (NORMAL_MODE) never shows it. Such a frame is told apart by a jump in strongly green
// chroma over the single-camera frames before it. A heavily green one (3% of
// the frame more) is not shown, up to twelve in a row (the viewfinder keeps
// the frame before, scaled to the zoom asked for meanwhile: 0.4 s at most);
// the others' green areas take the rest of the frame's average tint (specks
// then vanish; large areas turn flat). Frames from one camera are never
// changed; what green the scene has, the single-camera frames say (below).
class GreenGuard {
public:
    GreenGuard(int width, int height, int stride) : width_(width), height_(height), stride_(stride) {}
    ~GreenGuard()
    {
        for (const auto &[fd, map] : maps_) munmap(map.first, map.second);
    }
    // False: not to be shown.
    bool check(int fd, int chroma, const Frame &frame, int number)
    {
        if (failed_ || chroma < stride_ * height_) return true;
        const int cameras = activeCameras(frame);
        // Lab: APS_FENCE_TIMING=1 also logs how many cameras the frames came
        // from (SAT blends only with two), every 60.
        static const bool cameraLog = getenv("APS_FENCE_TIMING") && !strcmp(getenv("APS_FENCE_TIMING"), "1");
        if (cameraLog) {
            static int counts[4] = {}, total = 0;
            ++counts[std::clamp(cameras, 0, 3)];
            if (++total == 60) {
                // And the last frame's focus: AF state, lens distance
                // (diopters), zoom.
                int afState = -1;
                float diopters = -1, zoom = -1;
                for (const auto &[part, value] : frame.parts) {
                    camera_metadata_ro_entry_t e;
                    if (!find_camera_metadata_ro_entry(metadata(value), ANDROID_CONTROL_AF_STATE, &e) && e.count == 1) afState = e.data.u8[0];
                    if (!find_camera_metadata_ro_entry(metadata(value), ANDROID_LENS_FOCUS_DISTANCE, &e) && e.count == 1) diopters = e.data.f[0];
                    if (!find_camera_metadata_ro_entry(metadata(value), ANDROID_CONTROL_ZOOM_RATIO, &e) && e.count == 1) zoom = e.data.f[0];
                }
                std::fprintf(stderr, "frame cameras: %d one, %d two, %d three (60 frames; mask %#x; af %d at %.2f dpt; zoom %.2f)\n",
                             counts[1], counts[2], counts[3], activeMask(frame), afState, diopters, zoom);
                // And SAT's own account of the frame: which lens leads,
                // which feed the viewfinder, fusion (any integer type).
                std::string sat;
                for (const char *name : {"com.qti.chi.multicamerainfo.MasterCamera", "com.oplus.aps.sat.preview.sensors.mask",
                                         "com.oplus.fusion.info", "com.oplus.fallback.recommendMaster", "com.oplus.dualscene.master"}) {
                    const auto tag = aps_plan::ids.find(name);
                    if (tag == aps_plan::ids.end()) continue;
                    for (const auto &[part, value] : frame.parts) {
                        camera_metadata_ro_entry_t e;
                        if (find_camera_metadata_ro_entry(metadata(value), tag->second, &e) || !e.count) continue;
                        sat += std::string(" ") + (std::strrchr(name, '.') + 1) + "=";
                        for (size_t v = 0; v < e.count && v < 12; ++v)
                            sat += (v ? "," : "") + std::to_string(e.type == TYPE_BYTE ? int(e.data.u8[v]) :
                                                               e.type == TYPE_INT32 ? int(e.data.i32[v]) : -999);
                        break;
                    }
                }
                std::fprintf(stderr, "sat state:%s\n", sat.c_str());
                counts[0] = counts[1] = counts[2] = counts[3] = total = 0;
            }
        }
        if (cameras > 1 && baseline_ < 0) return true;	// nothing to compare with yet
        auto it = maps_.find(fd);
        if (it == maps_.end()) {
            const size_t length = size_t(chroma) + size_t(stride_) * (height_ / 2);
            void *data = mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (data == MAP_FAILED) {
                std::fprintf(stderr, "green guard off: mmap: %s\n", strerror(errno));
                failed_ = true;
                return true;
            }
            it = maps_.emplace(fd, std::make_pair(data, length)).first;
        }
        uint8_t *vu = static_cast<uint8_t *>(it->second.first) + chroma;	// NV21
        dma_buf_sync sync{DMA_BUF_SYNC_START | DMA_BUF_SYNC_RW};
        if (ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync)) { failed_ = true; return true; }
        // Every eighth chroma sample each way.
        long samples = 0, green = 0, u = 0, v = 0, rest = 0;
        for (int y = 0; y < height_ / 2; y += 8)
            for (int x = 0; x < width_ / 2; x += 8) {
                const uint8_t sv = vu[size_t(y) * stride_ + 2 * x], su = vu[size_t(y) * stride_ + 2 * x + 1];
                ++samples;
                if (su < 100 && sv < 100) ++green;
                else if (su >= 120 || sv >= 120) { u += su; v += sv; ++rest; }
            }
        const double fraction = samples ? double(green) / samples : 0;
        bool bad = cameras > 1 && fraction > baseline_ + 0.01 && rest;
        // What green the scene has is the single-camera frames' to say
        // (they always set the baseline). Green from two-camera frames
        // alone stays the HAL's blend however long it lasts: on October 19
        // a close monitor held SAT in its two-camera state and the blend
        // stayed green, and the rule before (fifteen frames in a row made it
        // the scene's) let it through. A monitor's own green text viewed in
        // that state is toned down too, steadily (no frame left out).
        // Frames within the baseline keep it current, from either camera.
        if (cameras <= 1 || !bad) baseline_ = baseline_ < 0 ? fraction : 0.9 * baseline_ + 0.1 * fraction;
        bool hold = false;
        if (!bad) held_ = 0;
        else if (fraction > baseline_ + 0.03 && held_ < 12) hold = ++held_;
        else {
            // Full replacement at max(U, V) <= 90, fading out by 120.
            const int mu = int(u / rest), mv = int(v / rest);
            for (int y = 0; y < height_ / 2; ++y) {
                uint8_t *row = vu + size_t(y) * stride_;
                for (int x = 0; x < width_ / 2; ++x) {
                    const int pv = row[2 * x], pu = row[2 * x + 1], high = std::max(pu, pv);
                    if (high >= 120) continue;
                    const int weight = high <= 90 ? 30 : 120 - high;
                    row[2 * x] = uint8_t(pv + (mv - pv) * weight / 30);
                    row[2 * x + 1] = uint8_t(pu + (mu - pu) * weight / 30);
                }
            }
        }
        if (bad && (++bad_ == 1 || bad_ % 100 == 0))
            std::fprintf(stderr, "green guard: frame %d (%d cameras) %.1f%% green against %.1f%%; %d %s, %d so far\n",
                         number, cameras, fraction * 100, baseline_ * 100, held_, hold ? "held" : "repaired", bad_);
        sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_RW;
        if (ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync)) failed_ = true;
        return !hold;
    }
private:
    static int activeMask(const Frame &frame)
    {
        const auto tag = aps_plan::ids.find("com.qti.chi.multicamerainfo.ActiveCameraMask");
        if (tag == aps_plan::ids.end()) return -1;
        for (const auto &[part, value] : frame.parts) {
            camera_metadata_ro_entry_t e;
            if (!find_camera_metadata_ro_entry(metadata(value), tag->second, &e) && e.type == TYPE_INT32 && e.count == 1)
                return e.data.i32[0];
        }
        return -1;
    }
    static int activeCameras(const Frame &frame)
    {
        const auto tag = aps_plan::ids.find("com.qti.chi.multicamerainfo.ActiveCameraMask");
        if (tag == aps_plan::ids.end()) return 1;
        for (const auto &[part, value] : frame.parts) {
            camera_metadata_ro_entry_t e;
            if (!find_camera_metadata_ro_entry(metadata(value), tag->second, &e) && e.type == TYPE_INT32 && e.count == 1)
                return __builtin_popcount(unsigned(e.data.i32[0]));
        }
        return 1;
    }
    const int width_, height_, stride_;
    std::map<int, std::pair<void *, size_t>> maps_;
    double baseline_ = -1;
    int held_ = 0, bad_ = 0;
    bool failed_ = false;
};

// Stock's zoom-in-progress keys (see zoomActive in main).
static bool setZoomActive(CameraMetadata &request, bool active, float target)
{
    const auto activeTag = aps_plan::ids.find("com.oplus.zoom.active");
    const auto targetTag = aps_plan::ids.find("com.oplus.zoom.target");
    if (activeTag == aps_plan::ids.end() || targetTag == aps_plan::ids.end()) return true;	// not this HAL
    // Lab: APS_ZOOM_ACTIVE=0 leaves them out (A/B).
    static const bool off = getenv("APS_ZOOM_ACTIVE") && !strcmp(getenv("APS_ZOOM_ACTIVE"), "0");
    if (off) return true;
    // Lab: APS_ZOOM_TARGET=-1 sends stock's "no target" (its ZoomPresenter
    // sets one only while it animates to a tapped zoom) instead of the ratio.
    static const bool noTarget = getenv("APS_ZOOM_TARGET") && !strcmp(getenv("APS_ZOOM_TARGET"), "-1");
    if (noTarget) target = -1;
    return aps_plan::setTyped(request, activeTag->second, std::vector<int32_t>{active ? 1 : 0}, TYPE_INT32) &&
           aps_plan::setTyped(request, targetTag->second, std::vector<float>{target}, TYPE_FLOAT);
}

// Transitional session-lifetime probe: export the retained capture, then keep
// the same configured HAL graph producing preview while APS consumes the RAW
// files. At most eight live requests/metadata records are outstanding. Only
// completed, fence-ready preview buffers are recycled; RAW stays retained.
using IdleTick = std::function<int(const std::deque<std::pair<int, Frame>> &)>;
static bool keepPreview(const std::shared_ptr<ICameraDeviceSession> &session,
                        const std::shared_ptr<BurstCallback> &callback, bool managed,
                        const CameraMetadata &settings, const HalStream &stream,
                        const std::string &dir, ApsPreviewSocket &display, int width, int height,
                        const CameraMetadata *resume = nullptr, const std::string &resumeMarker = {},
                        const std::function<bool(const std::deque<std::pair<int, Frame>> &)> *exportRing = nullptr,
                        const std::deque<std::pair<int, Frame>> *prefill = nullptr,
                        const IdleTick *idleTick = nullptr)
{
    // Fast shutter: hold the newest idle frames (buffers not recycled) and,
    // when the next shutter's stop arrives, hand them over at once as its
    // decision frames: stock decides while this queue drains.
    constexpr size_t ringSize = 8;
    std::deque<std::pair<int, Frame>> ring;
    std::set<int64_t> ringHeld;
    bool ringExported = false;
    int ringMinFrame = 0;	// frames before it ran with older settings
    // The capture's trailing preview (completed, buffers still retained)
    // starts the ring, so a quick next shutter still finds eight frames.
    if (exportRing && prefill)
        for (const auto &entry : *prefill) {
            ring.push_back(entry);
            ringHeld.insert(entry.second.buffer);
        }
    // APS_IDLE_DEPTH: requests in flight while idle (4..8; the HAL accepts
    // five or six at once and blocks in processCaptureRequest beyond, 47 ms
    // a request at 8, October 18; 12 once stalled a session). Every one of them
    // completes before the next shot's first request does.
    static const int depth = [] {
        const char *v = getenv("APS_IDLE_DEPTH");
        const int n = v ? atoi(v) : 8;
        return n >= 4 && n <= 8 ? n : 8;
    }();
    int next = callback->total, finished = 0;
    bool shown = false;	// the first frame with pixels (display connected)
    int chromaOffset = 0;	// the viewfinder's interleaved chroma plane, once shown
    GreenGuard greenGuard(width, height, callback->pools.at(1).allocation.stride);
    const int first = next;
    const int64_t started = bootNs();
    int64_t previousStamp = 0;
    bool stopping = false;
    int displayed = 0;
    std::set<int64_t> used;
    std::string delivery = "frame\tbuffer\tsensor_ns\tbuffer_ready_ns\n";
    std::string leases = "event\tbuffer\tframe\tboottime_ns\n";
    const auto &pool = callback->pools.at(1);
    AHardwareBuffer_Desc desc{};
    desc.width = width; desc.height = height; desc.layers = 1;
    desc.stride = pool.allocation.stride;
    desc.format = static_cast<uint32_t>(stream.overrideFormat);
    desc.usage = static_cast<uint64_t>(stream.producerUsage) | AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN;
    {
        std::lock_guard<std::mutex> hold(callback->lock);
        callback->liveFirst = first;
    }
    // Fast shutter: the capture's AF lock is cancelled here, once APS has
    // returned the checked result, so continuous AF tracks between shots and
    // the next shutter only has to lock it.
    bool resumePending = resume != nullptr;
    int resumeFrame = -1;
    // Lab: APS_FENCE_TIMING=1 also logs how many requests are in flight at
    // each submission and how many of those are exposed (stock: 6-7 and 2-3
    // at 30 fps), every 60.
    static const bool flightTiming = getenv("APS_FENCE_TIMING") && !strcmp(getenv("APS_FENCE_TIMING"), "1");
    int flightBase = -1, shutterBase = 0, completeBase = 0, flightCalls = 0;
    double flightSum = 0, exposedSum = 0;
    auto enqueue = [&]() {
        {
            std::lock_guard<std::mutex> hold(callback->lock);
            if (callback->errors) return false;
            callback->liveSubmitted = next;
            if (flightTiming) {
                if (flightBase < 0) {
                    flightBase = next; shutterBase = callback->shutterCount; completeBase = callback->completeCount;
                }
                const int done = callback->completeCount - completeBase;
                flightSum += next - flightBase - done;
                exposedSum += callback->shutterCount - shutterBase - done;
                if (++flightCalls == 60) {
                    std::fprintf(stderr, "in flight at submission: %.1f, of them exposed %.1f (60 submissions)\n",
                                 flightSum / 60, exposedSum / 60);
                    flightCalls = 0; flightSum = exposedSum = 0;
                }
            }
        }
        const CameraMetadata *request = &settings;
        if (resumePending && access(resumeMarker.c_str(), F_OK) == 0) {
            request = resume; resumePending = false; resumeFrame = next;
            timing("live-preview-focus-resumed");
        }
        return submit(session, callback, managed, next++, request, {1});
    };
    timing("live-preview-start");
    for (int i = 0; i < depth; ++i) if (!enqueue()) return false;
    for (int current = first; current < next; ++current) {
        std::vector<int64_t> released;
        if (!display.released(&released)) return false;
        for (const int64_t id : released) {
            leases += "release\t" + std::to_string(id) + "\t" + std::to_string(current) + "\t" + std::to_string(bootNs()) + "\n";
            if (ringHeld.count(id)) continue;
            std::lock_guard<std::mutex> hold(callback->lock);
            auto &free = callback->pools.at(1).free;
            if (callback->retainedBuffers[1].erase(id) != 1 ||
                std::find(free.begin(), free.end(), id) != free.end()) return false;
            free.push_back(id);
            callback->changed.notify_all();
        }
        const bool controlled = getenv("APS_SESSION_CONTROL") != nullptr;
        // The app's session (APS_PIPELINE) idles as long as the camera is open.
        static const bool resident = getenv("APS_PIPELINE") != nullptr;
        if (!resident && (bootNs() - started > (controlled ? 90000000000LL : 20000000000LL) || finished >= (controlled ? 6000 : 1200))) {
            std::fprintf(stderr, "live preview stop request timed out\n"); return false;
        }
        Frame frame;
        {
            std::unique_lock<std::mutex> hold(callback->lock);
            auto ready = [&]() {
                auto it = callback->frames.find(current);
                return it != callback->frames.end() && it->second.shutter && it->second.final &&
                    it->second.parts.size() == static_cast<size_t>(callback->partialCount) &&
                    (it->second.buffer || it->second.previewDropped);
            };
            // Look for the next shot's stop while waiting: its decision frames
            // can go to APS now, before this frame and the queue complete.
            const int64_t until = bootNs() + 3000000000LL;
            while (!callback->changed.wait_for(hold, std::chrono::milliseconds(15), [&] {
                    return callback->errors || ready();
                })) {
                if (bootNs() > until) {
                    std::fprintf(stderr, "live preview frame %d did not complete\n", current);
                    return false;
                }
                if (exportRing && !ringExported && ring.size() == ringSize &&
                    access((dir + "/stop-preview").c_str(), F_OK) == 0) {
                    hold.unlock();
                    ringExported = true;
                    if (!(*exportRing)(ring)) return false;
                    timing("ring-decision-exported");
                    hold.lock();
                }
            }
            if (callback->errors || !ready()) {
                std::fprintf(stderr, "live preview frame %d: %d HAL errors\n", current, callback->errors);
                return false;
            }
            frame = callback->frames.at(current);
        }
        // A preview buffer dropped after a full-resolution capture: its
        // metadata still counts (stop, last frame), its buffer is recycled.
        const bool dropped = frame.previewDropped;
        if ((!dropped && !frame.bufferReady) || frame.dolBuffer) {
            std::fprintf(stderr, "live preview frame %d: buffer ready %d, DOL %d\n",
                current, int(frame.bufferReady), int(frame.dolBuffer));
            return false;
        }
        // A zoom across lenses: the new sensor's first frame can start
        // before the old one's last. It is neither shown (the viewfinder
        // wants rising times) nor a decision frame; its buffer goes back.
        const bool behind = frame.shutter <= previousStamp;
        if (behind)
            std::fprintf(stderr, "live preview frame %d started %lld ns before the previous one; skipped\n",
                current, static_cast<long long>(previousStamp - frame.shutter));
        else
            previousStamp = frame.shutter;
        const bool ownResult = !dropped && sensorConsistent(frame);
        if (!dropped && !ownResult)
            std::fprintf(stderr, "live preview frame %d: its result is not its exposure; not a decision frame\n", current);
        if (!dropped) used.insert(frame.buffer);
        delivery += std::to_string(current) + "\t" + std::to_string(frame.buffer) + "\t" +
            std::to_string(frame.shutter) + "\t" + std::to_string(frame.bufferReady) + "\n";
        std::string ignored;
        int chroma = 0;
        if (!shown && !dropped && (!saveFrame(frame, pool, desc, dir + "/live-preview-first", &ignored, false) ||
            !savePixels(pool.allocation.buffers[frame.buffer - 1], desc, dir + "/live-preview-first.i420", &chroma))) return false;
        if (!shown && !dropped) {
            shown = true;
            chromaOffset = chroma;
            const char *path = getenv("APS_PREVIEW_SOCKET");
            if (path && *path && !display.connected()) {
                const int stride = pool.allocation.stride;
                if (!verifyPreviewLayout(pool.allocation.buffers[frame.buffer - 1].fds[0].get(),
                        width, height, stride, chroma, dir + "/live-preview-first.i420") ||
                    !display.connectTo(path, width, height, stride, chroma, pool.allocation.buffers.size())) return false;
                timing("native-preview-connected");
            }
        }
        // Save the last frame before returning its buffer, once stop is seen.
        const std::string stopPath = dir + "/stop-preview";
        int stop = open(stopPath.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (stop >= 0) {
            struct stat st;
            char value[11] = {};
            const bool validStop = !fstat(stop, &st) && S_ISREG(st.st_mode) && st.st_size == 10 &&
                read(stop, value, sizeof(value)) == 10 && !memcmp(value, "version=1\n", 10);
            close(stop);
            if (!validStop) return false;
            stopping = true;
            if (exportRing && !ringExported && ring.size() == ringSize) {
                ringExported = true;
                if (!(*exportRing)(ring)) return false;
                timing("ring-decision-exported");
            }
        } else if (errno != ENOENT) return false;
        if (stopping && current == next - 1 &&
            !saveFrame(frame, pool, desc, dir + "/live-preview-last", &ignored, false)) return false;
        bool held = false;
        const bool show = stopping || dropped || behind || !display.connected() ||
            greenGuard.check(pool.allocation.buffers[frame.buffer - 1].fds[0].get(), chromaOffset, frame, current);
        static const int dumpFrames = getenv("APS_PREVIEW_DUMP") ? atoi(getenv("APS_PREVIEW_DUMP")) : 0;
        static int dumped = 0;
        if (dumped < dumpFrames && !dropped && firstZoomStepNs && frame.shutter >= firstZoomStepNs - 300000000) {
            char name[48];
            std::snprintf(name, sizeof(name), "/live-zoom-%03d.i420", dumped);
            savePixels(pool.allocation.buffers[frame.buffer - 1], desc, dir + name);
            if (FILE *log = fopen((dir + "/live-zoom.tsv").c_str(), "a")) {
                std::fprintf(log, "%03d\t%d\t%.3f\t%.3f\t%.3f\t%d\t%d\t%d\n", dumped, current,
                             (frame.shutter - firstZoomStepNs) / 1e9, askedZoom.load(), frameZoom(frame),
                             frameInt(frame, "com.qti.chi.multicamerainfo.ActiveCameraMask"),
                             frameInt(frame, "com.qti.chi.multicamerainfo.MasterCamera"), int(show && !behind));
                fclose(log);
            }
            ++dumped;
        }
        if (!stopping && !dropped && !behind && show && !display.publish(frame.buffer, current, frame.shutter,
                pool.allocation.buffers[frame.buffer - 1].fds[0].get(), &held, frameZoom(frame))) return false;
        if (held) {
            ++displayed;
            leases += "lease\t" + std::to_string(frame.buffer) + "\t" + std::to_string(current) + "\t" + std::to_string(bootNs()) + "\n";
        }
        {
            std::lock_guard<std::mutex> hold(callback->lock);
            auto &free = callback->pools.at(1).free;
            auto recycle = [&](int64_t id) {
                if (callback->retainedBuffers[1].erase(id) != 1 ||
                    std::find(free.begin(), free.end(), id) != free.end()) return false;
                free.push_back(id);
                return true;
            };
            if (dropped) {
                if (frame.rejectedBuffer && !recycle(frame.rejectedBuffer)) return false;
            } else if (exportRing && !stopping && !behind && current != resumeFrame && current >= ringMinFrame &&
                       ownResult) {
                // Decision frames are consecutive: the resume request (its
                // own AF trigger) and a frame whose result is not its own
                // exposure (a lens switch; saving it as a decision frame
                // would fail and end the session) are left out, so the ring
                // restarts after them.
                if (!ring.empty() && ring.back().first != current - 1) {
                    for (const auto &[number, entry] : ring) {
                        ringHeld.erase(entry.buffer);
                        if (!display.leased(entry.buffer) && !recycle(entry.buffer)) return false;
                    }
                    ring.clear();
                }
                ring.emplace_back(current, frame);
                ringHeld.insert(frame.buffer);
                if (ring.size() > ringSize) {
                    const int64_t old = ring.front().second.buffer;
                    ring.pop_front();
                    ringHeld.erase(old);
                    if (!display.leased(old) && !recycle(old)) return false;
                }
            } else if (!held && !ringHeld.count(frame.buffer) && !recycle(frame.buffer)) return false;
            callback->frames.erase(current);
            callback->liveFirst = current + 1;
            callback->changed.notify_all();
        }
        // Idle decisions: SETTINGS may change (a new stock state); the ring
        // then restarts with the first request that carries it.
        if (idleTick && !stopping) {
            const int changed = (*idleTick)(ring);
            if (changed < 0) return false;
            if (changed) {
                std::lock_guard<std::mutex> hold(callback->lock);
                for (const auto &[number, entry] : ring) {
                    ringHeld.erase(entry.buffer);
                    if (!display.leased(entry.buffer)) {
                        auto &free = callback->pools.at(1).free;
                        if (callback->retainedBuffers[1].erase(entry.buffer) != 1 ||
                            std::find(free.begin(), free.end(), entry.buffer) != free.end()) return false;
                        free.push_back(entry.buffer);
                    }
                }
                ring.clear();
                ringMinFrame = next;
            }
        }
        ++finished;
        if (finished == depth) {
            const char marker[] = "version=1\n";
            if (!writeNew(dir + "/live-preview-ready.tmp", marker, sizeof(marker) - 1) ||
                rename((dir + "/live-preview-ready.tmp").c_str(), (dir + "/live-preview-ready").c_str())) return false;
            timing("live-preview-ready");
        }
        if (!stopping && !enqueue()) return false;
    }
    if (!stopping || finished < depth) return false;
    const std::string result = "version=1\nframes=" + std::to_string(finished) +
        "\nnative_frames=" + std::to_string(displayed) +
        "\nunique_buffers=" + std::to_string(used.size()) + "\nmax_outstanding=8\nstarted_ns=" +
        std::to_string(started) + "\nfinished_ns=" + std::to_string(bootNs()) + "\n";
    if (!writeNew(dir + "/native-leases.tsv", leases.data(), leases.size()) ||
        !writeNew(dir + "/live-preview-timing.tsv", delivery.data(), delivery.size()) ||
        !writeNew(dir + "/live-preview-complete", result.data(), result.size())) return false;
    timing("live-preview-drained");
    std::printf("Live preview drained: frames=%d unique_buffers=%zu; capture buffers retained\n", finished, used.size());
    return true;
}

int main(int argc, char **argv)
{
    // The front camera (HAL id 1, IMX615): stock's front_main, a single
    // camera (no SAT, no DOL, fixed focus), its own session.
    const bool frontSession = argc == 8 && !strcmp(argv[6], "--stock-sdk-front-session");
    // Stock's Hi-Res (HighPixelMode, traced October 18): the main lens as HAL
    // camera 2, a single camera. Its dim-light shots (48) take binned RAW16
    // (stream 0), its bright-light ones (59) read the sensor out at 8192x6144
    // into the full-size RAW16 stream.
    const bool hiresSession = argc == 8 && !strcmp(argv[6], "--stock-sdk-hires-session");
    const bool sessionFirst = argc == 8 && (!strcmp(argv[6], "--stock-sdk-session") ||
        !strcmp(argv[6], "--stock-sdk-tele-session") || !strcmp(argv[6], "--stock-sdk-night-session") || frontSession ||
        hiresSession);
    const bool nightPreview = argc == 8 && !strcmp(argv[6], "--stock-night-preview");
    const bool nightCapture = argc == 8 && (!strcmp(argv[6], "--stock-sdk-night-plan") || !strcmp(argv[6], "--stock-sdk-night-session"));
    const bool night = nightPreview || nightCapture;
    const bool stockPreviewZoom = nightPreview || (argc == 8 && !strcmp(argv[6], "--stock-preview-zoom"));
    const bool previewZoom = stockPreviewZoom || (argc == 8 && !strcmp(argv[6], "--preview-zoom"));
    float requestedZoom = 1.0f;
    if (previewZoom || sessionFirst) {
        char *end;
        errno = 0;
        requestedZoom = strtof(argv[7], &end);
        if (errno || end == argv[7] || *end || !std::isfinite(requestedZoom) || requestedZoom <= 0) return 2;
    }
    const bool configureOnly = argc == 8 && !strcmp(argv[6], "--stock-sdk-config");
    const bool telephoto = argc == 8 && (!strcmp(argv[6], "--stock-sdk-tele-plan") || !strcmp(argv[6], "--stock-sdk-tele-session"));
    const bool stockSdk = sessionFirst || nightCapture || telephoto || configureOnly || (argc == 8 && !strcmp(argv[6], "--stock-sdk-plan"));
    const bool planned = stockSdk || (argc == 8 && !strcmp(argv[6], "--stock-plan"));
    bool refreshDecision = false;
    if (const char *value = getenv("APS_REFRESH_DECISION"); value && *value) {
        if (strcmp(value, "1") || !stockSdk || configureOnly) return 2;
        refreshDecision = true;
    }
    bool livePreview = false;
    if (const char *value = getenv("APS_KEEP_PREVIEW"); value && *value) {
        if (strcmp(value, "1") || !stockSdk || configureOnly) return 2;
        livePreview = true;
    }
    if (sessionFirst && (!refreshDecision || !livePreview)) return 2;
    bool focusRequested = false;
    float focusX = 0, focusY = 0;
    if (const char *point = getenv("APS_FOCUS_POINT"); point && *point) {
        char *end;
        errno = 0;
        focusX = strtof(point, &end);
        if (errno || end == point || *end != ',') return 2;
        const char *second = end + 1;
        errno = 0;
        focusY = strtof(second, &end);
        if (errno || end == second || *end || !std::isfinite(focusX) || !std::isfinite(focusY) ||
            focusX < 0 || focusX > 1 || focusY < 0 || focusY > 1 || (!stockSdk && !stockPreviewZoom)) return 2;
        focusRequested = true;
    }
    // One rear session across lenses (stock's sat_photo_case: RAW on the
    // logical camera, the master lens following zoom): each shot takes its
    // lens from its decision, and live zoom may span 0.6-120x (the app and
    // supervisor keep it to 0.6-3x while the telephoto's feature 64 is out).
    bool anyLens = false;
    if (const char *value = getenv("APS_ANY_LENS"); value && *value) {
        if (strcmp(value, "1") || !sessionFirst || frontSession || hiresSession || nightCapture || telephoto) return 2;
        anyLens = true;
    }
    bool automaticFocusLock = false;
    if (const char *value = getenv("APS_LOCK_CAPTURE_AF"); value && *value) {
        if (strcmp(value, "1") || !sessionFirst || focusRequested || telephoto) return 2;
        automaticFocusLock = true;
    }
    bool controlledSession = false;
    if (const char *value = getenv("APS_SESSION_CONTROL"); value && *value) {
        if (strcmp(value, "1") || !sessionFirst || focusRequested) return 2;
        controlledSession = true;
    }
    bool halPair = false;
    if (const char *value = getenv("APS_HAL_PAIR"); value && *value) {
        if (strcmp(value, "1") || !sessionFirst || focusRequested || getenv("APS_PREVIEW_SOCKET")) return 2;
        if (controlledSession) return 2;
        halPair = true;
    }
    const bool reuseSession = halPair || controlledSession;
    bool overlapInit = false;
    if (const char *value = getenv("APS_OVERLAP_INIT"); value && *value) {
        if (strcmp(value, "1") || !sessionFirst) return 2;
        overlapInit = true;
    }
    bool prewarm = false;
    if (const char *value = getenv("APS_PREWARM"); value && *value) {
        if (strcmp(value, "1") || !overlapInit || !controlledSession) return 2;
        prewarm = true;
    }
    // Fast shutter (prewarmed sessions): lock the already-tracking CAF on the
    // first request after the shutter, take the decision from the next eight
    // frames, and skip the settling frames when that decision leaves the
    // preview's sensor/AIS state unchanged. 9 preparation requests, not 39.
    bool fastShutter = false;
    if (const char *value = getenv("APS_FAST_SHUTTER"); value && *value) {
        if (strcmp(value, "1") || !prewarm) return 2;
        fastShutter = true;
    }
    bool sharedRaw = false;
    if (const char *value = getenv("APS_SHARED_RAW"); value && *value) {
        if (strcmp(value, "1") || !prewarm) return 2;
        sharedRaw = true;
    }
    // Background processing: the next shot may be captured while APS still
    // owns the previous shot's RAW. Two retained RAW sets; each is recycled
    // only once its own shot's checked result (capture-ready) exists.
    bool pipeline = false;
    if (const char *value = getenv("APS_PIPELINE"); value && *value) {
        if (strcmp(value, "1") || !prewarm || !sharedRaw) return 2;
        pipeline = true;
    }
    const int rawSets = pipeline ? 2 : 1;
    // The viewfinder stream's size (APS_PREVIEW_SIZE=WxH, an advertised YUV
    // output; the app passes its own viewfinder's). Stock decides from frame
    // metadata alone, so decision frames go to APS without their pixels.
    int previewWidth = 640, previewHeight = 480;
    if (const char *value = getenv("APS_PREVIEW_SIZE"); value && *value) {
        char *end;
        errno = 0;
        const long w = strtol(value, &end, 10);
        if (errno || end == value || *end != 'x') return 2;
        const char *second = end + 1;
        errno = 0;
        const long h = strtol(second, &end, 10);
        if (errno || end == second || *end || !stockSdk || w < 320 || h < 240 || w > 1920 || h > 1440 ||
            w % 2 || h % 2) return 2;
        previewWidth = w; previewHeight = h;
    }
    // Lab: APS_PREVIEW_WIDE=1 configures the viewfinder at stock's own size,
    // 1920x1440 (the app asks 1440x1080): whether SAT's two-camera
    // viewfinder blend lines up better at it (October 19, ghosting at 3.1x).
    if (const char *wide = getenv("APS_PREVIEW_WIDE"); wide && !strcmp(wide, "1") && stockSdk) {
        previewWidth = 1920; previewHeight = 1440;
    }
    // Telephoto keeps 640x480: from a large viewfinder's results stock zooms
    // in the sensor instead (feature 64, sensor mode 5), a capture graph not
    // ported yet; at 640x480 it keeps the binned AI-HD plan (feature 63).
    if (telephoto) { previewWidth = 640; previewHeight = 480; }
    bool verifySharedRaw = false;
    if (const char *value = getenv("APS_VERIFY_SHARED_RAW"); value && *value) {
        if (strcmp(value, "1") || !sharedRaw) return 2;
        verifySharedRaw = true;
    }
    bool idleClosed = false;
    const bool checkCaptureFocus = focusRequested || automaticFocusLock;
    int captureRotation = 0;
    if (const char *rotation = getenv("APS_CAPTURE_ROTATION")) {
        if (!stockSdk || (strcmp(rotation, "0") && strcmp(rotation, "90") &&
                         strcmp(rotation, "180") && strcmp(rotation, "270"))) return 2;
        captureRotation = atoi(rotation);
    }
    // This firmware enables capture.surface.decision.support. BaseMode's
    // SDK surface-selection branch preserves the decision's RAW10/RAW16 format.
    // Keep the older non-SDK RAW16 experiment available for comparison.
    const bool raw16 = nightCapture || hiresSession || (planned && !stockSdk) || (argc == 7 && !strcmp(argv[6], "--raw16"));
    const bool raw = planned || raw16 || (argc == 7 && !strcmp(argv[6], "--raw10"));
    if (argc != 6 && !raw && !previewZoom) {
        std::fprintf(stderr, "usage: cam-aps-burst CAMERA_INDEX WIDTH HEIGHT COUNT NEW_DIRECTORY [--raw10|--raw16|--stock-plan DECISION_TSV|--stock-sdk-plan DECISION_TSV|--stock-sdk-tele-plan DECISION_TSV|--stock-sdk-night-plan DECISION_TSV|--stock-sdk-config DECISION_TSV|--preview-zoom RATIO|--stock-preview-zoom RATIO|--stock-night-preview RATIO]\n");
        return 2;
    }
    int values[4];
    for (int i = 0; i < 4; ++i) {
        char *end;
        errno = 0;
        long n = strtol(argv[i + 1], &end, 10);
        if (errno || end == argv[i + 1] || *end || n < 0 || n > 4096) return 2;
        values[i] = n;
    }
    const int index = values[0], width = values[1], height = values[2];
    int count = values[3];
    if (nightPreview && index != 0) return 2;
    aps_plan::Plan plan;
    if (planned && !sessionFirst && (!plan.read(argv[7], telephoto, nightCapture) || index != 0 || count != plan.frames)) {
        std::fprintf(stderr, "unsupported or invalid stock decision\n"); return 2;
    }
    if (sessionFirst && !frontSession && !hiresSession && (index != 0 || count != 8 || width != 4096 || height != 3072 ||
        requestedZoom < (telephoto ? 3.0f : 0.6f) || requestedZoom > 120 || (night && requestedZoom != 1))) return 2;
    // stock's front_night_case captures at the sensor's binned 3280x2464.
    if (frontSession && (index != 1 || count != 8 || width != 3280 || height != 2464 || requestedZoom != 1 ||
        focusRequested || automaticFocusLock)) return 2;
    if (hiresSession && (index != 2 || count != 8 || width != 4096 || height != 3072 || requestedZoom != 1 ||
        focusRequested)) return 2;
    const bool sat = (sessionFirst && !frontSession && !hiresSession) || telephoto || plan.mainSat;
    // The lens a session captures with: the telephoto, the ultrawide (stock
    // at 0.6-1x, its own session) or the main camera; its public camera and
    // stock's master pipeline for it.
    const bool ultrawideSession = !telephoto && requestedZoom < 1.0f;
    std::string publicPhysical = telephoto ? "4" : ultrawideSession ? "3" : "2";
    int sessionMaster = telephoto ? 2 : ultrawideSession ? 0 : 1;
    // With anyLens, each shot's decision picks the lens (set when it is applied).
    const auto useLens = [&](const aps_plan::Plan &shot) {
        publicPhysical = shot.telephoto ? "4" : shot.ultrawide ? "3" : "2";
        sessionMaster = shot.telephoto ? 2 : shot.ultrawide ? 0 : 1;
    };
    if (sat && !sessionFirst) requestedZoom = plan.zoom;
    // A requested focus point at 1x; the automatic lock in the main sensor's
    // band (1-3x, which live zoom keeps).
    if ((focusRequested && (index != 0 || requestedZoom != 1.0f)) ||
        (automaticFocusLock && !anyLens && (index != (hiresSession ? 2 : 0) || telephoto || requestedZoom < 1.0f ||
            requestedZoom >= 3.0f))) return 2;
    bool dol = stockSdk && (plan.feature == 50 || plan.feature == 73 || plan.feature == 74);
    constexpr int64_t shortExposureUseCase = 576460752303489024LL;
    if (width < 2 || height < 2 || width % 2 || height % 2 || count < 1 || count > 8 ||
        static_cast<int64_t>(width) * height > 4096 * 3072 || (raw && width % 4)) return 2;
    if (mkdir(argv[5], 0700)) { std::perror("new output directory"); return 1; }
    std::string dir = argv[5];
    const std::string initialDir = dir;
    if (reuseSession && (dir.size() < 4 || dir.compare(dir.size() - 4, 4, ".raw"))) return 2;
    if (refreshDecision && !sessionFirst && !writeNew(dir + "/seed-capture-plan.tsv", plan.source.data(), plan.source.size())) return 1;
    if (sessionFirst) {
        const char marker[] = "version=1\n";
        if (!writeNew(dir + "/session-first", marker, sizeof(marker) - 1)) return 1;
    }
    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();
    auto provider = ICameraProvider::fromBinder(ndk::SpAIBinder(AServiceManager_checkService(kProvider)));
    std::vector<std::string> ids;
    std::shared_ptr<ICameraDevice> device;
    CameraMetadata characteristics;
    if (!provider || !provider->getCameraIdList(&ids).isOk() || static_cast<size_t>(index) >= ids.size() ||
        !provider->getCameraDeviceInterface(ids[index], &device).isOk() || !device ||
        !device->getCameraCharacteristics(&characteristics).isOk() || !valid(characteristics)) return 1;
    if ((planned || stockPreviewZoom) && !aps_plan::registerTags(provider)) return 1;
    if (previewZoom || sat) {
        camera_metadata_ro_entry_t range;
        uint32_t rangeTag = ANDROID_CONTROL_ZOOM_RATIO_RANGE;
        if (stockPreviewZoom || sat) {
            // Stock SDK ZoomHelper uses the first two entries of this vendor
            // characteristic, requiring at least four entries for the maximum.
            const auto tag = aps_plan::ids.find("com.oplus.custom.zoom.range");
            if (tag == aps_plan::ids.end()) return 1;
            rangeTag = tag->second;
        }
        if ((!sat && (width != 640 || height != 480)) ||
            find_camera_metadata_ro_entry(metadata(characteristics), rangeTag, &range) ||
            range.type != TYPE_FLOAT || (stockPreviewZoom || sat ? range.count < 4 : range.count != 2) ||
            !std::isfinite(range.data.f[0]) || !std::isfinite(range.data.f[1]) ||
            requestedZoom < range.data.f[0] || requestedZoom > range.data.f[1]) {
            std::fprintf(stderr, "preview zoom requires 640x480 and a ratio in the advertised range\n"); return 1;
        }
        std::printf("Preview zoom: requested=%g advertised=%g..%g range=%s; standard request, not a stock capture plan\n",
            requestedZoom, range.data.f[0], range.data.f[1],
            stockPreviewZoom || sat ? "com.oplus.custom.zoom.range" : "android.control.zoomRatioRange");
    }
    // Inspect actual AF results instead of assuming a fixed frame count means
    // focus has settled. Keep the stock capture preparation after that result.
    int warmup = focusRequested ? 31 : stockSdk ? 31 : planned ? 13 : previewZoom ? 30 : 12;
    const int initialWarmup = warmup;
    // Preparation requests for each prewarmed shot (after frameBase).
    const int shotWarmup = fastShutter ? 9 : initialWarmup;
    // The decision the preview runs with, carried into the next shot.
    aps_plan::Plan carried;
    bool carriedValid = false;
    // Idle decisions: the last request sent (<job>.idle/request-N), whether
    // its response is awaited, frames since the last one, and whether a shot
    // has decided since (its response is then stale).
    int idleRequest = 0, idleFrames = 0;
    bool idleOutstanding = false, idleStale = false;
    // Live zoom: the last applied <job>/zoom sequence, whether the idle
    // preview owes a decision at a new zoom, and the session's zoom band
    // (ultrawide 0.6-1x, main 1-3x, telephoto 3-60x, AI-HD 60-120x: each
    // a lens or capture graph of its own).
    long long zoomSequence = 0;
    // Stock's ZoomPresenter tells the HAL a zoom is going on
    // (com.oplus.zoom.active, on while the gesture lasts) and where it is
    // heading (com.oplus.zoom.target). Without them, a zoom through SAT's
    // two-camera zones gave most frames garbled flat areas (the second
    // camera's frame blended in: posterised, doubled, green) until SAT
    // dropped that camera a second or so after the zoom stopped (October 19,
    // the owner's "ghost while zooming"). Measured on the HAL's own frames
    // (APS_PREVIEW_DUMP) over a 0.6-1.3x pinch: 16-22 bad of 36 without the
    // keys, 25-35 of 42 with stock's "no target" (-1) while zooming, 3-5
    // with the zoom asked for as the target. Off again, with no target,
    // kZoomSettleNs after the last step: settling with the target left SAT
    // waking a third camera at 5.75x and garbling 8 frames (0 and 4 so).
    bool zoomActive = false;
    int64_t lastZoomStepNs = 0;
    constexpr int64_t kZoomSettleNs = 400000000;
    bool zoomChanged = false;
    // The app's exposure compensation (steps; <job>/ev), the last sequence
    long long evSequence = 0;
    int userEv = 0;
    // The app's live focus point (<job>/focus), the last sequence
    long long focusSequence = 0;
    const auto zoomBand = [](float zoom) { return zoom < 1 ? 3 : zoom < 3 ? 0 : zoom < 60 ? 1 : 2; };
    const int sessionBand = zoomBand(requestedZoom);
    int frameBase = 0;
    // AF may extend a shot's preparation (8 frames at a time) up to this; a
    // prewarmed shot's continuous AF only has to lock, so it gets 40 frames
    // more, which also bounds the retained viewfinder pool.
    int maxWarmup = checkCaptureFocus ? (fastShutter ? shotWarmup + 40 : refreshDecision ? 113 : 121) : warmup;
    const int initialMaxWarmup = maxWarmup;
    const int previewCapacity = maxWarmup + (refreshDecision ? 8 : 0);
    const PixelFormat format = raw16 ? PixelFormat::RAW16 : raw ? PixelFormat::RAW10 : PixelFormat::YCBCR_420_888;
    camera_metadata_ro_entry_t configurations;
    bool advertised = false;
    if (!find_camera_metadata_ro_entry(metadata(characteristics), ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, &configurations) &&
        configurations.type == TYPE_INT32 && configurations.count % 4 == 0) {
        for (size_t i = 0; i < configurations.count; i += 4)
            if (configurations.data.i32[i] == static_cast<int32_t>(format) &&
                configurations.data.i32[i + 1] == width && configurations.data.i32[i + 2] == height &&
                configurations.data.i32[i + 3] == ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT)
                advertised = true;
    }
    if (!advertised) { std::fprintf(stderr, "requested output format/size is not advertised\n"); return 1; }
    ApsPreviewSocket display;
    auto callback = ndk::SharedRefBase::make<BurstCallback>();
    int captureEnd = warmup + count;
    const int trailingPreview = stockSdk ? 12 : 0;
    callback->total = captureEnd + trailingPreview;
    callback->captureEnd = captureEnd;
    callback->previewFrames = stockSdk ? warmup : 0;
    callback->inspectSdkPreparation = nightCapture || frontSession || hiresSession ||
        (telephoto && (plan.feature == 63 || plan.feature == 64)) ||
        (sat && (plan.feature == 48 || plan.feature == 73));
    camera_metadata_ro_entry_t entry;
    if (!find_camera_metadata_ro_entry(metadata(characteristics), ANDROID_REQUEST_PARTIAL_RESULT_COUNT, &entry)) {
        if (entry.type != TYPE_INT32 || entry.count != 1 || entry.data.i32[0] < 1 || entry.data.i32[0] > 16) return 1;
        callback->partialCount = entry.data.i32[0];
    }
    const bool managed = halBufferManagement(metadata(characteristics));
    std::shared_ptr<ICameraDeviceSession> session;
    // The last stock session closed first (a switch starts this one beside
    // its close), and no other camera opening or closing in the lab until
    // this one is configured (see StockSession and HalTransition).
    StockSession stockSession;
    timing("stock-session-wait");
    if (!stockSession.acquire(15)) return 1;
    auto opening = std::make_unique<HalTransition>("collector open");
    timing("open-start");
    auto status = device->open(callback, &session);
    timing("open-end");
    if (!status.isOk() || !session) { std::fprintf(stderr, "open: %s\n", status.getDescription().c_str()); return 1; }
    if (!callback->resultQueue.open(session)) std::fprintf(stderr, "no result metadata queue; results come inline\n");
    bool sessionClosed = false;
    auto closeSession = [&]() -> bool {
        if (sessionClosed) return true;
        opening.reset();
        HalTransition closing("collector close");
        timing("close-start");
        sessionClosed = session->close().isOk();
        timing("close-end");
        closing.release();
        stockSession.release();
        return sessionClosed;
    };
    std::vector<HalStream> configuredStreams;
    StreamConfiguration configuredGraph;
    int shotNumber = 1;
    bool hiresShot = false;	// this shot's full readout kept for the app (hires-full)
    auto capture = [&]() -> bool {
        std::map<std::string, std::vector<float>> satFocalLengths;	// by public physical camera
        CameraMetadata previewSettings, settings;
        if (!session->constructDefaultRequestSettings(RequestTemplate::PREVIEW, &previewSettings).isOk() || !valid(previewSettings) ||
            !session->constructDefaultRequestSettings(RequestTemplate::STILL_CAPTURE, &settings).isOk() || !valid(settings)) return false;
        if (previewZoom) {
            if (!aps_plan::setTyped(previewSettings, ANDROID_CONTROL_ZOOM_RATIO,
                    std::vector<float>{requestedZoom}, TYPE_FLOAT)) return false;
            settings = previewSettings;
        }
        // Lab: APS_PREVIEW_FPS=N holds the viewfinder's AE range at [N, N]
        // (the template's, as stock's requests, is [15, 30]: about 20 fps
        // indoors at night, October 18).
        if (const char *fps = getenv("APS_PREVIEW_FPS"); fps && atoi(fps) >= 15 && atoi(fps) <= 60)
            if (!aps_plan::setTyped(previewSettings, ANDROID_CONTROL_AE_TARGET_FPS_RANGE,
                    std::vector<int32_t>{atoi(fps), atoi(fps)}, TYPE_INT32)) return false;
        if (sat) {
            // The HAL's templates name the main lens (android.lens.focalLength
            // 6.06 mm, its aperture and filter density). On this logical
            // camera that holds the main sensor in SAT's fusion when the zoom
            // is on another lens, and its frames turn flat areas green during
            // the transition (0.6-1x after opening at 1x: 51 green preview
            // frames in a zoom ramp with them, 1 without). The zoom ratio
            // alone picks the lens.
            for (auto *request : {&previewSettings, &settings}) {
                for (const uint32_t tag : {ANDROID_LENS_FOCAL_LENGTH, ANDROID_LENS_APERTURE, ANDROID_LENS_FILTER_DENSITY})
                    if (!aps_plan::erase(*request, tag)) return false;
                if (!aps_plan::setTyped(*request, ANDROID_CONTROL_ZOOM_RATIO,
                        std::vector<float>{requestedZoom}, TYPE_FLOAT)) return false;
            }
            // Lab: APS_SAT_LUX=N sends stock's com.oplus.light.sensor.lux
            // (the light sensor's reading; stock's 3x request had 632.8):
            // whether SAT's choice of lens and its blend at the telephoto's
            // zooms follow it.
            if (const char *lux = getenv("APS_SAT_LUX"); lux && atoi(lux) > 0) {
                const auto tag = aps_plan::ids.find("com.oplus.light.sensor.lux");
                if (tag != aps_plan::ids.end())
                    for (auto *request : {&previewSettings, &settings})
                        if (!aps_plan::setTyped(*request, tag->second, std::vector<float>{float(atoi(lux))}, TYPE_FLOAT))
                            return false;
            }
            // Lab: APS_TRANSITION_MODE=N sets Qualcomm's SAT transition mode
            // (com.qti.chi.transitionMode.TransitionMode, a byte; stock leaves
            // it unset): whether a hard switch avoids the two-camera blend.
            if (const char *mode = getenv("APS_TRANSITION_MODE"); mode && *mode) {
                const auto tag = aps_plan::ids.find("com.qti.chi.transitionMode.TransitionMode");
                if (tag != aps_plan::ids.end())
                    for (auto *request : {&previewSettings, &settings})
                        if (!aps_plan::setTyped(*request, tag->second, std::vector<uint8_t>{uint8_t(atoi(mode))}, TYPE_BYTE))
                            return false;
            }
            // Lab: APS_SESSION_IZOOM=N and APS_SESSION_IZOOM_SNAPSHOT=N set
            // the HAL's in-sensor zoom session parameters (Qualcomm's
            // EnableInsensorZoom, EnableSnapshotOnlyInsensorZoom; int32).
            for (const auto &[variable, name] : {std::pair{"APS_SESSION_IZOOM", "org.codeaurora.qcamera3.sessionParameters.EnableInsensorZoom"},
                                                 std::pair{"APS_SESSION_IZOOM_SNAPSHOT", "org.codeaurora.qcamera3.sessionParameters.EnableSnapshotOnlyInsensorZoom"}}) {
                const char *value = getenv(variable);
                const auto tag = aps_plan::ids.find(name);
                if (value && *value && tag != aps_plan::ids.end())
                    for (auto *request : {&previewSettings, &settings})
                        if (!aps_plan::setTyped(*request, tag->second, std::vector<int32_t>{atoi(value)}, TYPE_INT32)) return false;
            }
            // Lab: APS_SAT_PREVIEW_MASK=N asks SAT for the sensors that feed
            // the viewfinder (com.oplus.aps.sat.preview.sensors.mask, four
            // integers in the result's order; bit i of N for the i-th; at the
            // desk SAT reports 0,1,1,0 at 3.1-10x and 0,0,1,0 from 15x):
            // whether one sensor there ends the double image when moving.
            if (const char *mask = getenv("APS_SAT_PREVIEW_MASK"); mask && atoi(mask) > 0) {
                const int bits = atoi(mask);
                const auto tag = aps_plan::ids.find("com.oplus.aps.sat.preview.sensors.mask");
                if (tag != aps_plan::ids.end())
                    for (auto *request : {&previewSettings, &settings})
                        if (!aps_plan::setTyped(*request, tag->second,
                                std::vector<int32_t>{bits & 1, (bits >> 1) & 1, (bits >> 2) & 1, (bits >> 3) & 1}, TYPE_INT32))
                            return false;
            }
            if (!sessionFirst && !writeNew(dir + (refreshDecision ? "/seed-decision-request.tsv" : "/capture-decision-request.tsv"),
                    plan.zoomSource.data(), plan.zoomSource.size())) return false;
        }
        // The stock rotate/mirror node requires the HAL's JPEG orientation in
        // result metadata, even when the output stream is YUV. This diagnostic
        // requests the chosen rotation; it does not invent a missing result.
        setI32(settings, ANDROID_JPEG_ORIENTATION, {captureRotation});
        if (stockSdk || nightPreview) {
            // BaseMode's non-system OCS client path marks use of the stock
            // camera case explicitly. Preserve our own package identity.
            const std::string package = "org.omarchy.camera";
            std::vector<uint8_t> packageBytes(package.begin(), package.end());
            packageBytes.push_back(0);
            // BaseMode's session stage supplies getModeName(); PhotoMode
            // identifies itself as photo_mode. The HAL exposes String tags
            // as NUL-terminated BYTE arrays.
            const std::string mode = night ? "night_mode" : hiresSession ? "high_pixel_mode" : "photo_mode";
            std::vector<uint8_t> modeBytes(mode.begin(), mode.end());
            modeBytes.push_back(0);
            for (auto *request : {&previewSettings, &settings}) {
                if (!aps_plan::vendorBytes(*request, "com.oplus.is.sdk.camera.package", {1}) ||
                    !aps_plan::vendorBytes(*request, "com.oplus.packageName", packageBytes) ||
                    !aps_plan::vendorBytes(*request, "com.oplus.camera.mode", modeBytes)) return false;
                // Stock's preview parameters always carry Live photo's switch
                // (u1.updateHALParameters: 0 unless Live is on). OPLUS's OFE
                // colour override (OplusOverrideOFECFACGData) reads it and
                // fails without it. Lab: APS_LIVEPHOTO_TAG=0 leaves it out.
                static const bool livePhotoTag = !(getenv("APS_LIVEPHOTO_TAG") && !strcmp(getenv("APS_LIVEPHOTO_TAG"), "0"));
                if (livePhotoTag && aps_plan::ids.count("com.oplus.camera.livephoto.enable") &&
                    !aps_plan::vendorBytes(*request, "com.oplus.camera.livephoto.enable", {0})) return false;
                // Lab: APS_ENABLE_IZOOM=N sends com.oplus.enableIzoom N.
                if (const char *izoom = getenv("APS_ENABLE_IZOOM"); izoom && *izoom) {
                    const auto tag = aps_plan::ids.find("com.oplus.enableIzoom");
                    if (tag != aps_plan::ids.end() &&
                        !aps_plan::setTyped(*request, tag->second, std::vector<int32_t>{atoi(izoom)}, TYPE_INT32)) return false;
                }
                if (stockSdk && !sessionFirst && !plan.applyDecision(*request)) return false;
            }
        }
        // The app's exposure compensation at the start (APS_EV, steps); later
        // ones come live through <job>/ev (pollEv).
        if (const char *ev = getenv("APS_EV")) {
            userEv = std::clamp(atoi(ev), -24, 24);
            for (auto *request : {&previewSettings, &settings})
                if (!aps_plan::set(*request, ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION, {int32_t(userEv)})) return false;
        }
        if (frontSession) {
            // Stock's preview runs face detection; the front decision reads
            // the face count (QUADCFA or Turbo HDR, face beauty).
            camera_metadata_ro_entry_t faceModes;
            uint8_t faceMode = ANDROID_STATISTICS_FACE_DETECT_MODE_OFF;
            if (!find_camera_metadata_ro_entry(metadata(characteristics),
                    ANDROID_STATISTICS_INFO_AVAILABLE_FACE_DETECT_MODES, &faceModes) && faceModes.type == TYPE_BYTE)
                for (size_t i = 0; i < faceModes.count; ++i) faceMode = std::max(faceMode, faceModes.data.u8[i]);
            for (auto *request : {&previewSettings, &settings})
                if (!aps_plan::setTyped(*request, ANDROID_STATISTICS_FACE_DETECT_MODE,
                        std::vector<uint8_t>{faceMode}, TYPE_BYTE)) return false;
        }
        if (focusRequested) {
            camera_metadata_ro_entry_t active, regions, modes;
            if (find_camera_metadata_ro_entry(metadata(characteristics), ANDROID_SENSOR_INFO_ACTIVE_ARRAY_SIZE, &active) ||
                active.type != TYPE_INT32 || active.count != 4 ||
                find_camera_metadata_ro_entry(metadata(characteristics), ANDROID_CONTROL_MAX_REGIONS, &regions) ||
                regions.type != TYPE_INT32 || regions.count != 3 || regions.data.i32[0] < 1 || regions.data.i32[2] < 1 ||
                find_camera_metadata_ro_entry(metadata(characteristics), ANDROID_CONTROL_AF_AVAILABLE_MODES, &modes) ||
                modes.type != TYPE_BYTE || std::find(modes.data.u8, modes.data.u8 + modes.count,
                    ANDROID_CONTROL_AF_MODE_AUTO) == modes.data.u8 + modes.count) return false;
            const int left = active.data.i32[0], top = active.data.i32[1];
            const int right = active.data.i32[2], bottom = active.data.i32[3];
            if (left < 0 || top < 0 || right <= left || bottom <= top) return false;
            const int half = std::max(right - left, bottom - top) / 16;
            const int cx = left + static_cast<int>(focusX * (right - left));
            const int cy = top + static_cast<int>(focusY * (bottom - top));
            const std::vector<int32_t> region = {std::max(left, cx - half), std::max(top, cy - half),
                std::min(right - 1, cx + half), std::min(bottom - 1, cy + half), 1000};
            for (auto *request : {&previewSettings, &settings})
                if (!aps_plan::setTyped(*request, ANDROID_CONTROL_AF_MODE,
                        std::vector<uint8_t>{ANDROID_CONTROL_AF_MODE_AUTO}, TYPE_BYTE) ||
                    !aps_plan::setTyped(*request, ANDROID_CONTROL_AF_TRIGGER,
                        std::vector<uint8_t>{ANDROID_CONTROL_AF_TRIGGER_IDLE}, TYPE_BYTE) ||
                    !aps_plan::set(*request, ANDROID_CONTROL_AF_REGIONS, region) ||
                    !aps_plan::set(*request, ANDROID_CONTROL_AE_REGIONS, region)) return false;
            std::ostringstream description;
            description.precision(9);
            description << "x\t" << focusX << "\ny\t" << focusY << "\nregion\t";
            for (size_t i = 0; i < region.size(); ++i) description << (i ? "," : "") << region[i];
            description << "\n";
            const auto text = description.str();
            if (!writeNew(dir + "/focus-request.tsv", text.data(), text.size())) return false;
        }
        if (automaticFocusLock) {
            // Hold the default continuous-picture AF choice for capture; do
            // not substitute a tap region or change automatic AE metering.
            for (auto *request : {&previewSettings, &settings}) {
                camera_metadata_ro_entry_t mode;
                if (find_camera_metadata_ro_entry(metadata(*request), ANDROID_CONTROL_AF_MODE, &mode) ||
                    mode.type != TYPE_BYTE || mode.count != 1 || mode.data.u8[0] != ANDROID_CONTROL_AF_MODE_CONTINUOUS_PICTURE ||
                    !aps_plan::setTyped(*request, ANDROID_CONTROL_AF_TRIGGER,
                        std::vector<uint8_t>{ANDROID_CONTROL_AF_TRIGGER_IDLE}, TYPE_BYTE)) return false;
            }
            const std::string description = "version=1\naf_mode=4\n";
            if (!writeNew(dir + "/automatic-focus-lock", description.data(), description.size())) return false;
        }
        // The session parameters stay those of the first shot (the reused
        // graph must match). Requests keep the state the previous decision
        // set, as stock's repeating request does, so this shot's decision
        // frames come from the same sensor/AIS configuration.
        const CameraMetadata sessionSettings = previewSettings;
        if (fastShutter && carriedValid && !carried.applyDecision(previewSettings)) return false;
        // Resume CAF only after the preceding APS result/input-release barrier.
        // The provider crashed during an early Night resume before processing
        // completed; defer that transition until the checked result barrier.
        CameraMetadata focusCancel = previewSettings;
        if (frameBase && automaticFocusLock &&
            (!aps_plan::setTyped(focusCancel, ANDROID_CONTROL_AF_TRIGGER,
                std::vector<uint8_t>{ANDROID_CONTROL_AF_TRIGGER_CANCEL}, TYPE_BYTE) ||
             !writeNew(dir + "/resume-focus-request.metadata", focusCancel.metadata.data(), focusCancel.metadata.size()))) return false;
        CameraMetadata focusTrigger = previewSettings;
        if (checkCaptureFocus && !aps_plan::setTyped(focusTrigger, ANDROID_CONTROL_AF_TRIGGER,
                std::vector<uint8_t>{ANDROID_CONTROL_AF_TRIGGER_START}, TYPE_BYTE)) return false;
        CameraMetadata prepareSettings = previewSettings;
        if (planned && !sessionFirst && !plan.apply(prepareSettings, -1, userEv)) return false;
        if (stockSdk && !sessionFirst) {
            const std::string fields = "version\t1\nais_state\t" + std::to_string(plan.aisState) + "\n";
            if (!writeNew(dir + (refreshDecision ? "/seed-decision-fields.tsv" : "/request-decision-fields.tsv"),
                    fields.data(), fields.size())) return false;
        }
        std::vector<CameraMetadata> requests;
        for (int i = 0; i < count; ++i) {
            requests.push_back(settings);
            if (planned && !sessionFirst && !plan.apply(requests.back(), i, userEv)) return false;
        }
        StreamConfiguration config;
        int configuredDolStream = -1;
        int configuredFullStream = -1;	// capture_raw10_fullsize (APS_FULLSIZE_RAW)
        config.streams = { outputStream(0, width, height, format,
                                       previewZoom ? BufferUsage::GPU_TEXTURE : BufferUsage::CPU_READ_OFTEN,
                                       raw ? Dataspace::SENSOR : Dataspace::JFIF) };
        if (frontSession) {
            // Stock's front_night_case (PhotoMode.getSurfaceUseCase from the
            // main menu, offline night on): preview, raw16_output (RAW16),
            // raw_output (RAW10) and capture (YUV), all logical at the
            // sensor's 3280x2464. Its decisions capture RAW10 (stream 0);
            // the RAW16 and YUV surfaces complete stock's graph.
            const auto advertisedOutput = [&](PixelFormat f, int w, int h) {
                for (size_t i = 0; i < configurations.count; i += 4)
                    if (configurations.data.i32[i] == static_cast<int32_t>(f) && configurations.data.i32[i + 1] == w &&
                        configurations.data.i32[i + 2] == h &&
                        configurations.data.i32[i + 3] == ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT)
                        return true;
                return false;
            };
            if (!advertisedOutput(PixelFormat::YCBCR_420_888, previewWidth, previewHeight) ||
                !advertisedOutput(PixelFormat::RAW16, width, height) ||
                !advertisedOutput(PixelFormat::YCBCR_420_888, width, height)) {
                std::fprintf(stderr, "front_night_case surfaces are not advertised\n"); return false;
            }
            config.streams.push_back(outputStream(1, previewWidth, previewHeight, PixelFormat::YCBCR_420_888,
                BufferUsage::GPU_TEXTURE, Dataspace::JFIF));
            config.streams.push_back(outputStream(2, width, height, PixelFormat::RAW16,
                BufferUsage::CPU_READ_OFTEN, Dataspace::SENSOR));
            config.streams.push_back(outputStream(3, width, height, PixelFormat::YCBCR_420_888,
                BufferUsage::CPU_READ_OFTEN, Dataspace::JFIF));
            const std::string description = "logical_raw10=0\nlogical_preview=1 " + std::to_string(previewWidth) + "x" +
                std::to_string(previewHeight) + "\nlogical_raw16=2\nlogical_yuv=3\n";
            if (!writeNew(dir + "/configured-streams.txt", description.data(), description.size())) return false;
        } else if (hiresSession) {
            // Stock's ai_high_pixel_case on camera 2 (its five streams; their
            // order does not matter to the HAL): the binned RAW16 (stream 0),
            // the viewfinder, the binned RAW10, and the full-size YUV and RAW16
            // (camera 2 lists 8192x6144 among its RAW sizes only, none of its
            // stream configurations; stock configures them all the same).
            const auto advertisedOutput = [&](PixelFormat f, int w, int h) {
                for (size_t i = 0; i < configurations.count; i += 4)
                    if (configurations.data.i32[i] == static_cast<int32_t>(f) && configurations.data.i32[i + 1] == w &&
                        configurations.data.i32[i + 2] == h &&
                        configurations.data.i32[i + 3] == ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT)
                        return true;
                return false;
            };
            if (!advertisedOutput(PixelFormat::YCBCR_420_888, previewWidth, previewHeight) ||
                !advertisedOutput(PixelFormat::RAW10, 4096, 3072)) {
                std::fprintf(stderr, "ai_high_pixel_case surfaces are not advertised\n"); return false;
            }
            config.streams.push_back(outputStream(1, previewWidth, previewHeight, PixelFormat::YCBCR_420_888,
                BufferUsage::GPU_TEXTURE, Dataspace::JFIF));
            config.streams.push_back(outputStream(2, 4096, 3072, PixelFormat::RAW10, BufferUsage::CPU_READ_OFTEN, Dataspace::SENSOR));
            config.streams.push_back(outputStream(3, 8192, 6144, PixelFormat::YCBCR_420_888,
                BufferUsage::CPU_READ_OFTEN, Dataspace::JFIF));
            config.streams.push_back(outputStream(4, 8192, 6144, PixelFormat::RAW16, BufferUsage::CPU_READ_OFTEN, Dataspace::SENSOR));
            configuredFullStream = 4;
            const std::string description = "logical_raw16=0\nlogical_preview=1 " +
                std::to_string(previewWidth) + "x" + std::to_string(previewHeight) +
                "\nlogical_raw10=2\nlogical_yuv_fullsize=3\nlogical_raw16_fullsize=4 8192x6144\n";
            if (!writeNew(dir + "/configured-streams.txt", description.data(), description.size())) return false;
        } else if (stockSdk || nightPreview) {
            const int captureWidth = nightPreview ? 4096 : width;
            const int captureHeight = nightPreview ? 3072 : height;
            // sat_photo_case includes physical capture_yuv surfaces. The OEM
            // QueryStaticMetadata walks their IDs to populate per-sensor RAW
            // size lists; a logical-only SDK session leaves those lists empty.
            camera_metadata_ro_entry_t physicalIds;
            if (find_camera_metadata_ro_entry(metadata(characteristics),
                    ANDROID_LOGICAL_MULTI_CAMERA_PHYSICAL_IDS, &physicalIds) ||
                    physicalIds.type != TYPE_BYTE || !physicalIds.count) return false;
            std::set<std::string> seen;
            bool previewAdvertised = false;
            for (size_t i = 0; i < configurations.count; i += 4)
                if (configurations.data.i32[i] == static_cast<int32_t>(PixelFormat::YCBCR_420_888) &&
                    configurations.data.i32[i + 1] == previewWidth && configurations.data.i32[i + 2] == previewHeight &&
                    configurations.data.i32[i + 3] == ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT)
                    previewAdvertised = true;
            if (!previewAdvertised) return false;
            // OEM IsPreviewStream recognizes the GPU texture consumer usage.
            // Warmup targets this preview rather than the RAW capture output.
            std::string description;
            if (nightPreview) {
                // camera_unit_config's sat_night_case and BaseMode's surface
                // formats: logical RAW16 + RAW10, physical YUV and RAW16 DOL.
                // Keep those capture surfaces configured even though this
                // diagnostic requests only preview pixels. A preview-only
                // 0x8019 graph caused the stock provider to exit at configure.
                for (const auto rawFormat : {PixelFormat::RAW16, PixelFormat::RAW10}) {
                    bool supported = false;
                    for (size_t i = 0; i < configurations.count; i += 4)
                        if (configurations.data.i32[i] == static_cast<int32_t>(rawFormat) &&
                            configurations.data.i32[i + 1] == captureWidth &&
                            configurations.data.i32[i + 2] == captureHeight &&
                            configurations.data.i32[i + 3] == ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT)
                            supported = true;
                    if (!supported) return false;
                    config.streams.push_back(outputStream(config.streams.size(), captureWidth, captureHeight,
                        rawFormat, BufferUsage::CPU_READ_OFTEN, Dataspace::SENSOR));
                }
                description = "logical_preview=0 640x480\nlogical_raw16=1\nlogical_raw10=2\n";
            } else {
                config.streams.push_back(outputStream(1, previewWidth, previewHeight, PixelFormat::YCBCR_420_888,
                    BufferUsage::GPU_TEXTURE, Dataspace::JFIF));
                description = "logical_raw=0\nlogical_preview=1 " + std::to_string(previewWidth) + "x" +
                    std::to_string(previewHeight) + "\n";
                if (nightCapture) {
                    bool supported = false;
                    for (size_t i = 0; i < configurations.count; i += 4)
                        if (configurations.data.i32[i] == static_cast<int32_t>(PixelFormat::RAW10) &&
                            configurations.data.i32[i + 1] == captureWidth &&
                            configurations.data.i32[i + 2] == captureHeight &&
                            configurations.data.i32[i + 3] == ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT)
                            supported = true;
                    if (!supported) return false;
                    config.streams.push_back(outputStream(2, captureWidth, captureHeight, PixelFormat::RAW10,
                        BufferUsage::CPU_READ_OFTEN, Dataspace::SENSOR));
                    description += "logical_raw10=2\n";
                }
            }
            for (size_t begin = 0; begin < physicalIds.count;) {
                size_t end = begin;
                while (end < physicalIds.count && physicalIds.data.u8[end]) ++end;
                if (end == physicalIds.count || end == begin) return false;
                std::string id(reinterpret_cast<const char *>(physicalIds.data.u8 + begin), end - begin);
                if (id.find_first_not_of("0123456789") != std::string::npos || !seen.insert(id).second || seen.size() > 4)
                    return false;
                CameraMetadata physical;
                std::shared_ptr<ICameraDevice> publicDevice;
                for (const auto &name : ids) {
                    const std::string suffix = "/" + id;
                    if (name.size() >= suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
                        if (!provider->getCameraDeviceInterface(name, &publicDevice).isOk()) return false;
                        break;
                    }
                }
                auto result = publicDevice ? publicDevice->getCameraCharacteristics(&physical) :
                    device->getPhysicalCameraCharacteristics(id, &physical);
                if (!result.isOk() || !valid(physical)) return false;
                if (sat && (anyLens || id == publicPhysical)) {
                    // APS/HAL internal sensor 3 is framework public camera 4.
                    // Keep the genuine advertised lens lengths for result checks.
                    camera_metadata_ro_entry_t focal;
                    if (find_camera_metadata_ro_entry(metadata(physical), ANDROID_LENS_INFO_AVAILABLE_FOCAL_LENGTHS, &focal) ||
                        focal.type != TYPE_FLOAT || !focal.count || focal.count > 16) return false;
                    for (size_t i = 0; i < focal.count; ++i) {
                        if (!std::isfinite(focal.data.f[i]) || focal.data.f[i] <= 0) return false;
                        satFocalLengths[id].push_back(focal.data.f[i]);
                    }
                }
                camera_metadata_ro_entry_t sizes;
                bool yuv = false, raw10 = false;
                if (find_camera_metadata_ro_entry(metadata(physical), ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, &sizes) ||
                        sizes.type != TYPE_INT32 || sizes.count % 4) return false;
                for (size_t i = 0; i < sizes.count; i += 4) {
                    if (sizes.data.i32[i + 3] != ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT) continue;
                    if (sizes.data.i32[i] == static_cast<int32_t>(PixelFormat::RAW10)) raw10 = true;
                    if (sizes.data.i32[i] == static_cast<int32_t>(PixelFormat::YCBCR_420_888) &&
                            sizes.data.i32[i + 1] == captureWidth && sizes.data.i32[i + 2] == captureHeight) yuv = true;
                }
                std::printf("physical %s: requested YUV size advertised=%d RAW10 sizes present=%d\n", id.c_str(), yuv, raw10);
                if (!yuv || !raw10) return false;
                auto stream = outputStream(config.streams.size(), captureWidth, captureHeight, PixelFormat::YCBCR_420_888,
                    BufferUsage::CPU_READ_OFTEN, Dataspace::JFIF);
                stream.physicalCameraId = id;
                config.streams.push_back(stream);
                description += "physical_yuv=" + id + "\n";
                if (!writeNew(dir + "/static-physical-" + id + ".metadata", physical.metadata.data(), physical.metadata.size())) return false;
                begin = end + 1;
            }
            if (sat && !satFocalLengths.count(publicPhysical)) return false;
            if (dol || night || refreshDecision) {
                camera_metadata_ro_entry_t useCases;
                if (find_camera_metadata_ro_entry(metadata(characteristics), ANDROID_SCALER_AVAILABLE_STREAM_USE_CASES, &useCases) ||
                    useCases.type != TYPE_INT64 || std::find(useCases.data.i64, useCases.data.i64 + useCases.count,
                        shortExposureUseCase) == useCases.data.i64 + useCases.count) {
                    std::fprintf(stderr, "stock DOL short-exposure stream use case is not advertised\n"); return false;
                }
                const int streamId = config.streams.size();
                configuredDolStream = streamId;
                if (dol) callback->dolStream = streamId;
                auto stream = outputStream(streamId, captureWidth, captureHeight,
                    night ? PixelFormat::RAW16 : PixelFormat::RAW10,
                    BufferUsage::CPU_READ_OFTEN, Dataspace::SENSOR);
                stream.useCase = static_cast<decltype(stream.useCase)>(shortExposureUseCase);
                config.streams.push_back(stream);
                description += "logical_dol=" + std::to_string(streamId) +
                    (night ? " RAW16 use_case=" : " RAW10 use_case=") + std::to_string(shortExposureUseCase) + "\n";
            }
            // Stock's sat_photo_case also configures capture_raw10_fullsize:
            // the main sensor's full quad-Bayer readout, which its QBC plans
            // (feature 73) route their full-resolution frames to. Lab only
            // (APS_FULLSIZE_RAW=1) until those frames reach APS.
            if (getenv("APS_FULLSIZE_RAW") && sessionFirst && !telephoto && !night) {
                const int streamId = config.streams.size();
                configuredFullStream = streamId;
                config.streams.push_back(outputStream(streamId, 8192, 6144, PixelFormat::RAW10,
                    BufferUsage::CPU_READ_OFTEN, Dataspace::SENSOR));
                description += "logical_raw10_fullsize=" + std::to_string(streamId) + " 8192x6144\n";
            }
            if (!writeNew(dir + "/configured-streams.txt", description.data(), description.size())) return false;
        }
        config.operationMode = StreamConfigurationMode::NORMAL_MODE;
        if (planned || nightPreview) {
            // camera_unit_config photo_mode=0x8001. The SDK's online-BPC
            // configuration key is not exposed under that name by this HAL;
            // its framework translation remains to be recovered.
            // NightMode and camera_unit_config select 0x8019. Night preview
            // retains capture surfaces but submits only preview requests.
            config.operationMode = static_cast<StreamConfigurationMode>(night ? 0x8019 : 0x8001);
            // A reused session keeps the parameters it was configured with
            // (later shots' requests can differ: live zoom).
            config.sessionParams = frameBase ? configuredGraph.sessionParams : sessionSettings;
            if (access((dir + "/session.metadata").c_str(), F_OK) &&
                !writeNew(dir + "/session.metadata", config.sessionParams.metadata.data(), config.sessionParams.metadata.size())) return false;
            if (nightPreview) {
                const std::string description = "mode=night_mode\noperation_mode=0x8019\nstreams=sat_night_capture_surfaces\nrequests=preview_only\n";
                if (!writeNew(dir + "/session-mode", description.data(), description.size())) return false;
            }
        }
        std::vector<HalStream> streams;
        if (!frameBase) {
            timing("configure-start");
            auto s = session->configureStreams(config, &streams);
            timing("configure-end");
            opening.reset();
            if (!s.isOk() || streams.size() != config.streams.size()) {
                std::fprintf(stderr, "configure: %s\n", s.getDescription().c_str()); return false;
            }
            configuredStreams = streams;
            configuredGraph = config;
        } else {
            // Same fixed mode/lens/zoom and graph; do not flush or reconfigure.
            if (!reuseSession || config != configuredGraph ||
                configuredStreams.size() != config.streams.size()) return false;
            streams = configuredStreams;
            timing("configured-session-reused");
        }
        std::sort(streams.begin(), streams.end(), [](const HalStream &a, const HalStream &b) { return a.id < b.id; });
        for (size_t i = 0; i < streams.size(); ++i)
            if (streams[i].id != static_cast<int>(i) || streams[i].physicalCameraId != config.streams[i].physicalCameraId)
                return false;
        if (configureOnly) {
            for (const auto &stream : streams)
                std::printf("configured stream %d: format=%d physical=%s maxBuffers=%d\n", stream.id,
                    static_cast<int>(stream.overrideFormat), stream.physicalCameraId.c_str(), stream.maxBuffers);
            if (!closeSession()) return false;
            const std::string result = "Stock SDK physical stream configuration PASS; no frames submitted\n";
            std::printf("%s", result.c_str());
            return writeNew(dir + "/configured", result.data(), result.size());
        }
        if (streams[0].overrideFormat != format) {
            std::fprintf(stderr, "HAL changed the requested pixel format\n"); return false;
        }
        Pool &pool = callback->pools[0];
        if (!frameBase) {
        timing("allocate-start");
        // SDK warmup and trailing requests target preview stream 1, not this
        // full-resolution stream. Buffer IDs come from each pool's free list
        // (including HAL-managed requests), independently of frame numbers.
        // Retain one buffer per actual RAW request plus allocate()'s existing
        // HAL maxBuffers/headroom; keep all returned pixels until close.
        const int primaryRetained = stockSdk ? (refreshDecision ? 8 * rawSets : count) : callback->total + previewCapacity - warmup;
        if (!allocate(streams[0], width, height, managed, &pool, primaryRetained)) return false;
        if (stockSdk && (streams[1].overrideFormat != PixelFormat::YCBCR_420_888 ||
            !allocate(streams[1], previewWidth, previewHeight, managed, &callback->pools[1], previewCapacity + trailingPreview))) return false;
        if ((dol || (refreshDecision && !frontSession && !hiresSession)) && (configuredDolStream < 0 ||
            streams[configuredDolStream].overrideFormat != (night ? PixelFormat::RAW16 : PixelFormat::RAW10) ||
            !allocate(streams[configuredDolStream], width, height, managed, &callback->pools[configuredDolStream],
                refreshDecision ? 8 * rawSets : count))) return false;
        if (configuredFullStream >= 0) {
            // Hi-Res's full-size RAW16 (96 MiB each): stock's three frames per
            // shot for each retained set, and two to spare
            if (streams[configuredFullStream].overrideFormat != (hiresSession ? PixelFormat::RAW16 : PixelFormat::RAW10) ||
                !allocate(streams[configuredFullStream], 8192, 6144, managed, &callback->pools[configuredFullStream],
                    hiresSession ? 3 * rawSets : rawSets, hiresSession ? 3 * rawSets + 2 : 0))
                return false;
            callback->fullStream = configuredFullStream;
        }
        timing("allocate-end");
        } else timing("buffer-pools-reused");
        // Fast shutter exports the RAW once its own frames complete, from a
        // copy, while the trailing preview requests are still in flight.
        std::map<int, Frame> rawFrames;
        const std::map<int, Frame> *exportFrames = &callback->frames;
        auto saveSdkPreview = [&]() -> bool {
            const int firstPreview = std::max(frameBase, warmup - 13);
            const std::string previewDir = dir + "/preview";
            if (mkdir(previewDir.c_str(), 0700)) return false;
            const auto &previewPool = callback->pools.at(1);
            AHardwareBuffer_Desc previewDesc{};
            previewDesc.width = previewWidth; previewDesc.height = previewHeight; previewDesc.layers = 1;
            previewDesc.stride = previewPool.allocation.stride;
            previewDesc.format = static_cast<uint32_t>(streams[1].overrideFormat);
            previewDesc.usage = static_cast<uint64_t>(streams[1].producerUsage) | AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN;
            std::string previewManifest = std::string(reuseSession ? "version=7\ncamera=" : "version=1\ncamera=") + ids[index] +
                "\nwidth=" + std::to_string(previewWidth) + "\nheight=" + std::to_string(previewHeight) +
                "\npixels=none\nformat=I420\ndataspace=JFIF\ncount=" + std::to_string(warmup - 1 - firstPreview) +
                "\nwarmup=" + std::to_string(firstPreview - frameBase) + "\n";
            if (reuseSession) previewManifest += "frame_base=" + std::to_string(frameBase) + "\n";
            for (int frame = firstPreview; frame < warmup - 1; ++frame) {
                previewManifest += "frame=" + std::to_string(frame) + "\n";
                if (!saveFrame(exportFrames->at(frame), previewPool, previewDesc,
                    previewDir + "/frame-" + std::to_string(frame), &previewManifest, false)) return false;
            }
            if (!writeNew(previewDir + "/request.metadata", previewSettings.metadata.data(), previewSettings.metadata.size()) ||
                !writeNew(previewDir + "/static.metadata", characteristics.metadata.data(), characteristics.metadata.size()) ||
                !writeNew(previewDir + "/complete", previewManifest.data(), previewManifest.size())) return false;
            return true;
        };
        // Fast shutter: the idle preview's newest frames, exported the moment
        // the next shot is commanded (before its queue drains), as that shot's
        // decision frames. TARGET is the next shot's RAW directory.
        auto writeDecisionFrames = [&](const std::string &previewDir, const std::string &ready,
                                const std::deque<std::pair<int, Frame>> &ring) -> bool {
            const char marker[] = "version=1\n";
            if (mkdir(previewDir.c_str(), 0700)) return false;
            const auto &previewPool = callback->pools.at(1);
            AHardwareBuffer_Desc previewDesc{};
            previewDesc.width = previewWidth; previewDesc.height = previewHeight; previewDesc.layers = 1;
            previewDesc.stride = previewPool.allocation.stride;
            previewDesc.format = static_cast<uint32_t>(streams[1].overrideFormat);
            previewDesc.usage = static_cast<uint64_t>(streams[1].producerUsage) | AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN;
            std::string manifest = "version=7\ncamera=" + ids[index] + "\nwidth=" + std::to_string(previewWidth) +
                "\nheight=" + std::to_string(previewHeight) + "\npixels=none\nformat=I420\ndataspace=JFIF\ncount=" +
                std::to_string(ring.size()) + "\nwarmup=0\nframe_base=" + std::to_string(ring.front().first) + "\n";
            for (const auto &[number, frame] : ring) {
                manifest += "frame=" + std::to_string(number) + "\n";
                if (!saveFrame(frame, previewPool, previewDesc, previewDir + "/frame-" + std::to_string(number), &manifest, false)) return false;
            }
            if (carriedValid && !writeNew(previewDir + "/carried-decision.tsv", carried.source.data(), carried.source.size())) return false;
            return writeNew(previewDir + "/request.metadata", previewSettings.metadata.data(), previewSettings.metadata.size()) &&
                writeNew(previewDir + "/session.metadata", config.sessionParams.metadata.data(), config.sessionParams.metadata.size()) &&
                writeNew(previewDir + "/static.metadata", characteristics.metadata.data(), characteristics.metadata.size()) &&
                writeNew(previewDir + "/complete", manifest.data(), manifest.size()) &&
                writeNew(ready + ".tmp", marker, sizeof(marker) - 1) &&
                !rename((ready + ".tmp").c_str(), ready.c_str());
        };
        // Live zoom (the app's session): the supervisor's <job>/zoom,
        // "version=1\nsequence=N\nratio=R\n", within the session's band. It
        // goes into the preview and still requests; frames from before a
        // change never decide a shot. 1: applied, 0: nothing new, -1: error.
        // Exposure compensation (the app's EV, in steps): the supervisor's
        // <job>/ev, "version=1\nsequence=N\nsteps=E\n". Into the preview, and
        // through Plan::apply into the captures; the idle preview decides
        // again soon. 1: applied, 0: nothing new, -1: error.
        auto pollEv = [&]() -> int {
            if (!controlledSession) return 0;
            const std::string path = initialDir.substr(0, initialDir.size() - 4) + "/ev";
            const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
            if (fd < 0) return errno == ENOENT ? 0 : -1;
            struct stat st; char bytes[128];
            const bool regular = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size < (off_t)sizeof(bytes);
            const ssize_t n = regular ? read(fd, bytes, sizeof(bytes) - 1) : -1;
            close(fd);
            if (!regular || n != st.st_size) return -1;
            bytes[n] = 0;
            long long sequence = 0; int steps = 0; int consumed = 0;
            if (sscanf(bytes, "version=1\nsequence=%lld\nsteps=%d\n%n", &sequence, &steps, &consumed) != 2 ||
                consumed != n || sequence <= 0 || steps < -24 || steps > 24) return -1;
            if (sequence <= evSequence) return 0;
            evSequence = sequence;
            if (steps == userEv) return 0;
            for (auto *request : {&previewSettings, &settings})
                if (!aps_plan::set(*request, ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION, {int32_t(steps)})) return -1;
            userEv = steps;
            idleStale = idleOutstanding; idleFrames = 0; zoomChanged = true;
            timing("ev-applied");
            return 1;
        };
        // Live focus (the app's tap): the supervisor's <job>/focus,
        // "version=1\nsequence=N\nx=X\ny=Y\n" (both -1: the whole frame).
        // Continuous AF and AE meter on a box an eighth of the frame wide
        // around the point (in the zoomed view: the regions' coordinates
        // follow the zoom ratio), as the bridge's tap does; the idle preview
        // decides again. 1: applied, 0: nothing new, -1: error.
        auto pollFocus = [&]() -> int {
            if (!controlledSession) return 0;
            const std::string path = initialDir.substr(0, initialDir.size() - 4) + "/focus";
            const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
            if (fd < 0) return errno == ENOENT ? 0 : -1;
            struct stat st; char bytes[160];
            const bool regular = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size < (off_t)sizeof(bytes);
            const ssize_t n = regular ? read(fd, bytes, sizeof(bytes) - 1) : -1;
            close(fd);
            if (!regular || n != st.st_size) return -1;
            bytes[n] = 0;
            long long sequence = 0; float x = 0, y = 0; int consumed = 0;
            if (sscanf(bytes, "version=1\nsequence=%lld\nx=%f\ny=%f\n%n", &sequence, &x, &y, &consumed) != 3 ||
                consumed != n || sequence <= 0) return -1;
            if (sequence <= focusSequence) return 0;
            const bool automatic = x == -1 && y == -1;
            if (!automatic && (!std::isfinite(x) || !std::isfinite(y) || x < 0 || x > 1 || y < 0 || y > 1)) return -1;
            focusSequence = sequence;
            std::vector<int32_t> region = {0, 0, 0, 0, 0};
            if (!automatic) {
                camera_metadata_ro_entry_t active;
                if (find_camera_metadata_ro_entry(metadata(characteristics), ANDROID_SENSOR_INFO_ACTIVE_ARRAY_SIZE, &active) ||
                    active.type != TYPE_INT32 || active.count != 4) return -1;
                const int left = active.data.i32[0], top = active.data.i32[1];
                const int right = active.data.i32[2], bottom = active.data.i32[3];
                if (left < 0 || top < 0 || right <= left || bottom <= top) return -1;
                const int half = std::max(right - left, bottom - top) / 16;
                const int cx = left + static_cast<int>(x * (right - left));
                const int cy = top + static_cast<int>(y * (bottom - top));
                region = {std::max(left, cx - half), std::max(top, cy - half),
                          std::min(right - 1, cx + half), std::min(bottom - 1, cy + half), 1000};
            }
            for (auto *request : {&previewSettings, &settings})
                if (!aps_plan::set(*request, ANDROID_CONTROL_AF_REGIONS, region) ||
                    !aps_plan::set(*request, ANDROID_CONTROL_AE_REGIONS, region)) return -1;
            idleStale = idleOutstanding; idleFrames = 0; zoomChanged = true;
            timing(automatic ? "focus-automatic" : "focus-applied");
            return 1;
        };
        auto pollZoomOnly = [&]() -> int {
            if (!controlledSession || !sat) return 0;
            const std::string path = initialDir.substr(0, initialDir.size() - 4) + "/zoom";
            const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
            if (fd < 0) return errno == ENOENT ? 0 : -1;
            struct stat st; char bytes[128];
            const bool regular = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size < (off_t)sizeof(bytes);
            const ssize_t n = regular ? read(fd, bytes, sizeof(bytes) - 1) : -1;
            close(fd);
            if (!regular || n != st.st_size) return -1;
            bytes[n] = 0;
            long long sequence = 0; float ratio = 0; int consumed = 0;
            if (sscanf(bytes, "version=1\nsequence=%lld\nratio=%f\n%n", &sequence, &ratio, &consumed) != 2 ||
                consumed != n || sequence <= 0) return -1;
            if (sequence <= zoomSequence) return 0;
            if (!std::isfinite(ratio) || ratio < (telephoto ? 3.0f : 0.6f) || ratio > 120.0f ||
                (!anyLens && zoomBand(ratio) != sessionBand) || (nightCapture && ratio != 1.0f)) {
                std::fprintf(stderr, "live zoom %g is outside this session's capture graph\n", ratio);
                return -1;
            }
            zoomSequence = sequence;
            if (ratio == requestedZoom) return 0;
            for (auto *request : {&previewSettings, &settings})
                if (!aps_plan::setTyped(*request, ANDROID_CONTROL_ZOOM_RATIO, std::vector<float>{ratio}, TYPE_FLOAT) ||
                    !setZoomActive(*request, true, ratio)) return -1;
            zoomActive = true;
            lastZoomStepNs = bootNs();
            // (APS_PREVIEW_DUMP_SKIP: zoom steps before the one it starts at.)
            static int zoomSteps = 0;
            static const int dumpSkip = getenv("APS_PREVIEW_DUMP_SKIP") ? atoi(getenv("APS_PREVIEW_DUMP_SKIP")) : 0;
            int64_t unset = 0;
            if (zoomSteps++ >= dumpSkip) firstZoomStepNs.compare_exchange_strong(unset, lastZoomStepNs);
            askedZoom = ratio;
            requestedZoom = ratio;
            // An idle decision in flight is for the old zoom; ask again soon.
            idleStale = idleOutstanding; idleFrames = 0; zoomChanged = true;
            timing("zoom-applied");
            return 1;
        };
        auto pollZoom = [&]() -> int {
            // The zoom has settled: the HAL's ordinary preview again.
            if (zoomActive && bootNs() - lastZoomStepNs > kZoomSettleNs) {
                zoomActive = false;
                for (auto *request : {&previewSettings, &settings})
                    if (!setZoomActive(*request, false, -1)) return -1;
            }
            const int ev = pollEv();
            const int focus = ev < 0 ? -1 : pollFocus();
            const int zoom = focus < 0 ? -1 : pollZoomOnly();
            return zoom < 0 ? -1 : std::max({ev, focus, zoom});
        };
        auto ringExport = [&](const std::string &target, const std::deque<std::pair<int, Frame>> &ring) -> bool {
            // A newer zoom makes these frames stale: the shot decides from its own.
            const int zoomed = pollZoom();
            if (zoomed) {
                if (zoomed > 0) timing("ring-decision-skipped-for-zoom");
                return zoomed > 0;
            }
            const char marker[] = "version=1\n";
            if ((mkdir(target.c_str(), 0700) && errno != EEXIST) ||
                (access((target + "/session-first").c_str(), F_OK) &&
                 !writeNew(target + "/session-first", marker, sizeof(marker) - 1)) ||
                (access((target + "/session.metadata").c_str(), F_OK) &&
                 !writeNew(target + "/session.metadata", config.sessionParams.metadata.data(), config.sessionParams.metadata.size())))
                return false;
            return writeDecisionFrames(target + "/decision-preview", target + "/decision-preview-ready", ring);
        };
        // Idle decisions: the preview carries stock's current decision before
        // any shutter, the first shot's included, as stock's repeating request
        // does (stock decides on preview frames continuously). Eight frames
        // after the preview starts, then every 45; checked like a refresh.
        const std::string idleDir = initialDir.substr(0, initialDir.size() - 4) + ".idle";
        const IdleTick idleTick = [&](const std::deque<std::pair<int, Frame>> &ring) -> int {
            // A zoom change restarts the ring (as a changed decision does).
            if (const int zoomed = pollZoom()) return zoomed;
            if (idleOutstanding) {
                const std::string response = idleDir + "/response-" + std::to_string(idleRequest);
                const int fd = open(response.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
                if (fd < 0) return errno == ENOENT ? 0 : -1;
                struct stat st; char bytes[1024];
                const bool regular = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 1 && st.st_size < (off_t)sizeof(bytes);
                const ssize_t n = regular ? read(fd, bytes, sizeof(bytes)) : -1;
                close(fd);
                if (!regular || n != st.st_size || bytes[n - 1] != '\n') return -1;
                idleOutstanding = false; idleFrames = 0;
                if (idleStale) { idleStale = false; return 0; }	// a shot decided since
                aps_plan::Plan next;
                const std::string path(bytes, n - 1);
                const std::string prefix = idleDir + "/output-" + std::to_string(idleRequest) + "/decision-";
                if (path.compare(0, prefix.size(), prefix) ||
                    !next.read(path.c_str(), telephoto, nightCapture, frontSession, anyLens, hiresSession) ||
                    next.frames < 1 || next.frames > 8 ||
                    (frontSession ? !next.front : hiresSession ? !next.hires : anyLens ? !next.mainSat && !next.telephoto :
                        (!next.mainSat && !telephoto) || next.masterPipeline != sessionMaster) ||
                    next.zoom != requestedZoom) {
                    timing("idle-decision-unusable");
                    return 0;
                }
                const bool same = carriedValid && next.sameState(carried);
                if (!same && !next.applyDecision(previewSettings)) return -1;
                carried = std::move(next); carriedValid = true;
                timing(same ? "idle-decision-unchanged" : "idle-decision-applied");
                return same ? 0 : 1;
            }
            if (++idleFrames < (idleRequest && !zoomChanged ? 45 : 8) || ring.size() < 8) return 0;
            if (mkdir(idleDir.c_str(), 0700) && errno != EEXIST) return -1;
            const std::string request = idleDir + "/request-" + std::to_string(idleRequest + 1);
            if (!writeDecisionFrames(request, request + ".ready", ring)) return -1;
            ++idleRequest; idleOutstanding = true; idleStale = false; zoomChanged = false;
            timing("idle-decision-requested");
            return 0;
        };
        if (overlapInit && !frameBase) {
            // APS algorithm initialization consumes configuration metadata,
            // not preview pixels. Publish it before the first preview request;
            // the actual shutter decision still waits for focused frames.
            const std::string initDir = dir + "/initialization";
            if (mkdir(initDir.c_str(), 0700) ||
                !writeNew(initDir + "/session.metadata", config.sessionParams.metadata.data(), config.sessionParams.metadata.size()) ||
                !writeNew(initDir + "/static.metadata", characteristics.metadata.data(), characteristics.metadata.size())) return false;
            const char marker[] = "version=1\n";
            if (!writeNew(dir + "/initialization-ready.tmp", marker, sizeof(marker) - 1) ||
                rename((dir + "/initialization-ready.tmp").c_str(), (dir + "/initialization-ready").c_str())) return false;
            timing("initialization-ready");
        }
        if (prewarm && !frameBase) {
            const std::string startup = dir + "/startup";
            if (mkdir(startup.c_str(), 0700)) return false;
            {
                std::lock_guard<std::mutex> hold(callback->lock);
                callback->total = 0;
                callback->previewFrames = callback->captureEnd = INT_MAX;
                callback->dolStream = -1;
            }
            timing("prewarm-preview-start");
            const std::function<bool(const std::deque<std::pair<int, Frame>> &)> startupRing =
                [&](const std::deque<std::pair<int, Frame>> &ring) {
                    return access((dir + "/start-capture").c_str(), F_OK) || ringExport(dir, ring);
                };
            if (!keepPreview(session, callback, managed, previewSettings, streams[1], startup, display,
                             previewWidth, previewHeight, nullptr, {}, fastShutter ? &startupRing : nullptr, nullptr,
                             fastShutter ? &idleTick : nullptr)) return false;
            auto marker = [&](const char *name) {
                const int fd = open((dir + name).c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
                struct stat st; char bytes[11] = {};
                const bool good = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size == 10 &&
                    read(fd, bytes, sizeof(bytes)) == 10 && !memcmp(bytes, "version=1\n", 10);
                if (fd >= 0) close(fd);
                return good;
            };
            if (marker("/finish-startup")) {
                if (access((dir + "/start-capture").c_str(), F_OK) == 0) return false;
                idleClosed = true;
                timing("prewarm-closed-without-capture");
                return closeSession();
            }
            if (!marker("/start-capture") || access((dir + "/finish-startup").c_str(), F_OK) == 0) return false;
            {
                std::lock_guard<std::mutex> hold(callback->lock);
                if (callback->errors || callback->liveFirst != callback->liveSubmitted + 1) return false;
                frameBase = callback->liveSubmitted + 1;
                callback->frames.clear(); callback->fullFrames.clear(); callback->firstFrame = frameBase;
                callback->liveFirst = callback->liveSubmitted = -1;
                warmup = frameBase + shotWarmup; maxWarmup = frameBase + initialMaxWarmup;
                captureEnd = warmup + count;
                callback->total = captureEnd + trailingPreview;
                callback->captureEnd = captureEnd; callback->previewFrames = warmup;
                callback->changed.notify_all();
            }
            const std::string ready = "version=1\nframe_base=" + std::to_string(frameBase) + "\n";
            if (!writeNew(dir + "/prewarm-transition", ready.data(), ready.size())) return false;
            // The startup preview may have zoomed (onto another lens) and
            // taken idle decisions: the shot's AF requests start from those
            // settings, not the ones this capture began with (the stale
            // trigger took the HAL back to 1x for the decision frames).
            focusCancel = previewSettings;
            focusTrigger = previewSettings;
            if (checkCaptureFocus && !aps_plan::setTyped(focusTrigger, ANDROID_CONTROL_AF_TRIGGER,
                    std::vector<uint8_t>{ANDROID_CONTROL_AF_TRIGGER_START}, TYPE_BYTE)) return false;
            if (automaticFocusLock &&
                (!aps_plan::setTyped(focusCancel, ANDROID_CONTROL_AF_TRIGGER,
                    std::vector<uint8_t>{ANDROID_CONTROL_AF_TRIGGER_CANCEL}, TYPE_BYTE) ||
                 !writeNew(dir + "/resume-focus-request.metadata", focusCancel.metadata.data(), focusCancel.metadata.size()))) return false;
            timing("prewarm-capture-requested");
        }
        // Decision frames already exported from the idle preview: lock AF,
        // check it on the trigger frame, then prepare and capture.
        const bool ringDecision = fastShutter && frameBase && access((dir + "/decision-preview-ready").c_str(), F_OK) == 0;
        // Without idle decision frames the shot decides from its own, at the
        // newest zoom.
        if (!ringDecision && frameBase && pollZoom() < 0) return false;
        if (ringDecision) {
            std::lock_guard<std::mutex> hold(callback->lock);
            warmup = frameBase + 2; captureEnd = warmup + count;
            callback->total = captureEnd + trailingPreview;
            callback->captureEnd = captureEnd; callback->previewFrames = warmup;
            timing("ring-decision-used");
        }
        int64_t submitTime = 0;
        CameraMetadata lastFocus;  // the newest checked AF result
        bool refreshed = false;
        int refreshedAt = -1;
        // Fast shutter: the lock trigger again while AF stays passive (one
        // sent during a lens switch, a zoom onto the telephoto, was lost).
        int retriggerAt = -1;
        PreparationPreview preparationPreview(callback, display, stockSdk ? streams[1] : streams[0],
                                               dir, stockSdk ? previewWidth : width, stockSdk ? previewHeight : height, frameBase, stockSdk && livePreview);
        timing("preview-submit-start");
        for (int frame = frameBase; frame < callback->total; ++frame) {
            // Fast shutter: the trailing preview is submitted from its own
            // thread (each submit waits for HAL queue room) so the RAW
            // handoff does not wait behind it.
            if (fastShutter && frame >= captureEnd) break;
            if (checkCaptureFocus && frame == warmup - 1) {
                std::unique_lock<std::mutex> hold(callback->lock);
                if (!callback->changed.wait_for(hold, std::chrono::seconds(15), [&] {
                    return callback->errors || callback->complete(warmup - 1);
                }) || callback->errors) return false;
                CameraMetadata focused;
                camera_metadata_ro_entry_t state, distance;
                if (!merge(callback->frames.at(warmup - 2).parts, &focused, stockSdk) ||
                    find_camera_metadata_ro_entry(metadata(focused), ANDROID_CONTROL_AF_STATE, &state) ||
                    state.type != TYPE_BYTE || state.count != 1 ||
                    find_camera_metadata_ro_entry(metadata(focused), ANDROID_LENS_FOCUS_DISTANCE, &distance) ||
                    distance.type != TYPE_FLOAT || distance.count != 1 || !std::isfinite(distance.data.f[0])) return false;
                // Stock precollects RAW from the frames just before the
                // capture, so the lens must have held this distance over them;
                // a sensor mode switch or a zoom change can still move it.
                bool lensSettled = true;
                for (int f = std::max(frameBase, warmup - 8); lensSettled && f < warmup - 2; ++f) {
                    const auto it = callback->frames.find(f);
                    if (it == callback->frames.end()) continue;
                    CameraMetadata earlier;
                    camera_metadata_ro_entry_t moved;
                    lensSettled = merge(it->second.parts, &earlier, stockSdk) &&
                        !find_camera_metadata_ro_entry(metadata(earlier), ANDROID_LENS_FOCUS_DISTANCE, &moved) &&
                        moved.type == TYPE_FLOAT && moved.count == 1 && moved.data.f[0] == distance.data.f[0];
                }
                std::fprintf(stderr, "APS_AF_CHECK frame=%d state=%u diopters=%g settled=%d\n",
                    warmup - 2, unsigned(state.data.u8[0]), distance.data.f[0], lensSettled);
                if ((state.data.u8[0] == ANDROID_CONTROL_AF_STATE_ACTIVE_SCAN || !lensSettled ||
                    (automaticFocusLock && (state.data.u8[0] == ANDROID_CONTROL_AF_STATE_PASSIVE_SCAN ||
                        state.data.u8[0] == ANDROID_CONTROL_AF_STATE_PASSIVE_FOCUSED))) && warmup < maxWarmup) {
                    if (!writeNew(dir + "/focus-scanning-" + std::to_string(warmup - 2) + ".metadata",
                            focused.metadata.data(), focused.metadata.size())) return false;
                    // Everything submitted so far has completed and targeted
                    // preview. Move the still-unsubmitted prepare/RAW boundaries
                    // together, under the callback lock, then submit more preview.
                    const int extra = std::min(8, maxWarmup - warmup);
                    if (fastShutter && automaticFocusLock &&
                        (state.data.u8[0] == ANDROID_CONTROL_AF_STATE_PASSIVE_SCAN ||
                         state.data.u8[0] == ANDROID_CONTROL_AF_STATE_PASSIVE_FOCUSED))
                        retriggerAt = frame;
                    warmup += extra;
                    captureEnd += extra;
                    callback->total += extra;
                    callback->captureEnd = captureEnd;
                    callback->previewFrames = stockSdk ? warmup : 0;
                } else {
                    lastFocus = focused;
                    const std::string focusName = refreshDecision && !refreshed ? "/seed-focus-result.metadata" : "/focus-result.metadata";
                    if (!writeNew(dir + focusName, focused.metadata.data(), focused.metadata.size())) return false;
                    if (state.data.u8[0] != ANDROID_CONTROL_AF_STATE_FOCUSED_LOCKED &&
                        !(fastShutter && state.data.u8[0] == ANDROID_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED)) {
                        std::fprintf(stderr, "requested autofocus did not lock before capture: state=%u warmup=%d\n",
                            unsigned(state.data.u8[0]), warmup);
                        return false;
                    }
                    if (automaticFocusLock)
                        std::printf("Automatic continuous autofocus locked: diopters=%g warmup=%d\n", distance.data.f[0], warmup - frameBase);
                    else std::printf("Requested autofocus locked: point=%g,%g diopters=%g warmup=%d\n",
                        focusX, focusY, distance.data.f[0], warmup - frameBase);
                }
            }
            if (refreshDecision && !refreshed && frame == warmup - 1) {
                // Export this open capture session's own recent preview. The
                // bootstrap plan only selected the graph; the shutter must use
                // the worker's new decision, not that earlier session's result.
                {
                    std::unique_lock<std::mutex> hold(callback->lock);
                    if (!callback->changed.wait_for(hold, std::chrono::seconds(3), [&] {
                        return callback->errors || callback->complete(warmup - 1);
                    }) || callback->errors) return false;
                }
                if (!ringDecision) {
                const std::string previewDir = dir + "/decision-preview";
                if (mkdir(previewDir.c_str(), 0700)) return false;
                const auto &previewPool = callback->pools.at(1);
                AHardwareBuffer_Desc previewDesc{};
                previewDesc.width = previewWidth; previewDesc.height = previewHeight; previewDesc.layers = 1;
                previewDesc.stride = previewPool.allocation.stride;
                previewDesc.format = static_cast<uint32_t>(streams[1].overrideFormat);
                previewDesc.usage = static_cast<uint64_t>(streams[1].producerUsage) | AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN;
                const int first = warmup - 9;
                std::string manifest = std::string(reuseSession ? "version=7\ncamera=" : "version=1\ncamera=") + ids[index] +
                    "\nwidth=" + std::to_string(previewWidth) + "\nheight=" + std::to_string(previewHeight) +
                    "\npixels=none\nformat=I420\ndataspace=JFIF\ncount=8\nwarmup=" + std::to_string(first - frameBase) + "\n";
                if (reuseSession) manifest += "frame_base=" + std::to_string(frameBase) + "\n";
                for (int number = first; number < warmup - 1; ++number) {
                    manifest += "frame=" + std::to_string(number) + "\n";
                    if (!saveFrame(callback->frames.at(number), previewPool, previewDesc,
                            previewDir + "/frame-" + std::to_string(number), &manifest, false)) return false;
                }
                // These frames ran with the previous shot's decision applied.
                if (fastShutter && carriedValid &&
                    !writeNew(previewDir + "/carried-decision.tsv", carried.source.data(), carried.source.size())) return false;
                if (!writeNew(previewDir + "/request.metadata", previewSettings.metadata.data(), previewSettings.metadata.size()) ||
                    !writeNew(previewDir + "/session.metadata", config.sessionParams.metadata.data(), config.sessionParams.metadata.size()) ||
                    !writeNew(previewDir + "/static.metadata", characteristics.metadata.data(), characteristics.metadata.size()) ||
                    !writeNew(previewDir + "/complete", manifest.data(), manifest.size())) return false;
                const char ready[] = "version=1\n";
                if (!writeNew(dir + "/decision-preview-ready.tmp", ready, sizeof(ready) - 1) ||
                    rename((dir + "/decision-preview-ready.tmp").c_str(), (dir + "/decision-preview-ready").c_str())) return false;
                timing("refresh-preview-ready");
                }
                std::string decisionPath;
                const int64_t deadline = bootNs() + (sessionFirst ? 20000000000LL : 5000000000LL);
                while (decisionPath.empty()) {
                    const int fd = open((dir + "/refreshed-decision").c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
                    if (fd >= 0) {
                        struct stat st; char bytes[1024];
                        const bool regular = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 1 && st.st_size < sizeof(bytes);
                        const ssize_t n = regular ? read(fd, bytes, sizeof(bytes)) : -1;
                        close(fd);
                        if (!regular || n != st.st_size || bytes[n - 1] != '\n') return false;
                        decisionPath.assign(bytes, n - 1);
                    } else if (errno != ENOENT || bootNs() >= deadline) return false;
                    else std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
                const std::string prefix = dir.substr(0, dir.size() - 4) + ".processed/live-decision/decision-";
                aps_plan::Plan next;
                if (dir.size() < 4 || dir.compare(dir.size() - 4, 4, ".raw") ||
                    decisionPath.compare(0, prefix.size(), prefix) ||
                    !next.read(decisionPath.c_str(), telephoto, nightCapture, frontSession, anyLens, hiresSession) ||
                    next.frames < 1 || next.frames > 8 ||
                    (frontSession ? !next.front : hiresSession ? !next.hires : anyLens ? !next.mainSat && !next.telephoto :
                     sessionFirst ? (!next.mainSat && !telephoto) || next.masterPipeline != sessionMaster :
                        next.mainSat != plan.mainSat || next.masterPipeline != plan.masterPipeline) || next.zoom != requestedZoom) {
                    std::fprintf(stderr, "fresh decision requires a different capture graph; no RAW submitted\n");
                    // Tell the app (it takes a basic photo instead), once the
                    // previous pipelined photo has been delivered: ending the
                    // session would otherwise lose it too.
                    if (pipeline && shotNumber > 1) {
                        const std::string delivered = initialDir.substr(0, initialDir.size() - 4) +
                            "/ready-" + std::to_string(shotNumber - 1) + ".json";
                        const int64_t until = bootNs() + 30000000000LL;
                        while (access(delivered.c_str(), F_OK) != 0 && bootNs() < until)
                            std::this_thread::sleep_for(std::chrono::milliseconds(20));
                    }
                    const std::string unsupported = "feature=" + std::to_string(next.feature) + "\n";
                    writeNew(dir + "/unsupported-plan", unsupported.data(), unsupported.size());
                    return false;
                }
                // A 50 MP shot (the app's Hi-Res: <job>/hires-N), as stock's
                // Hi-Res: in bright light (Plan::brightForHires, stock's own
                // threshold for reading the sensor out at full resolution)
                // stock's feature 73 plan on a 2-DOL day decision
                // (Plan::toHires), the shot marked for the worker, which
                // rewrites its own decision alike (hires-shot), and its full
                // readout kept for the app (hires-full); otherwise the plan
                // stays and APS makes the photo at twice the size itself
                // (hires-upscale: its upscale node).
                hiresShot = false;
                if (next.mainCameraPhoto() &&
                    !access((initialDir.substr(0, initialDir.size() - 4) + "/hires-" + std::to_string(shotNumber)).c_str(), F_OK)) {
                    const char marker[] = "version=1\n";
                    hiresShot = callback->fullStream >= 0 && next.brightForHires() && next.toHires();
                    if (!writeNew(dir + (hiresShot ? "/hires-shot" : "/hires-upscale"), marker, sizeof(marker) - 1)) return false;
                    std::fprintf(stderr, hiresShot ? "50 MP shot: feature 73, the full readout kept\n"
                                                   : "50 MP shot: APS upscales it\n");
                }
                const int previousCount = count;
                const bool settled = fastShutter && carriedValid && next.sameState(carried);
                // A new sensor/AIS state reconfigures the HAL's real-time
                // graph (other physical sensors start or stop). Night's
                // provider crashes (October 17) came at such switches while
                // the previous shot was still in the HAL's offline stages; as
                // a precaution that shot finishes first (the preview pauses).
                if (pipeline && !settled && shotNumber > 1) {
                    const std::string previous = initialDir.substr(0, initialDir.size() - 4) +
                        (shotNumber == 2 ? "" : ".shot-" + std::to_string(shotNumber - 1)) + ".processed/capture-ready";
                    const int64_t until = bootNs() + 30000000000LL;
                    timing("mode-switch-waits-for-previous-shot");
                    while (access(previous.c_str(), F_OK) != 0) {
                        if (bootNs() > until) {
                            std::fprintf(stderr, "the previous shot did not finish before a sensor mode switch\n");
                            return false;
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    }
                    timing("mode-switch-previous-shot-done");
                }
                plan = std::move(next);
                if (anyLens) useLens(plan);
                count = plan.frames; dol = plan.feature == 50 || plan.feature == 73 || plan.feature == 74;
                for (auto *request : {&previewSettings, &settings}) if (!plan.applyDecision(*request)) return false;
                prepareSettings = previewSettings;
                if (!plan.apply(prepareSettings, -1, userEv)) return false;
                requests.resize(count);
                for (int i = 0; i < count; ++i) {
                    requests[i] = settings;
                    if (!plan.apply(requests[i], i, userEv)) return false;
                }
                const std::string fields = "version\t1\nais_state\t" + std::to_string(plan.aisState) + "\n";
                if (!writeNew(dir + "/capture-decision-request.tsv", plan.zoomSource.data(), plan.zoomSource.size()) ||
                    !writeNew(dir + "/request-decision-fields.tsv", fields.data(), fields.size())) return false;
                // Carry the new sensor/AIS/feature settings through eight real
                // preview requests before stock EV preparation and RAW capture,
                // unless the preview already ran with them.
                {
                    std::lock_guard<std::mutex> hold(callback->lock);
                    const int settle = settled ? 0 : 8;
                    warmup += settle; captureEnd += settle + count - previousCount; callback->total += settle + count - previousCount;
                    callback->previewFrames = warmup; callback->captureEnd = captureEnd;
                    callback->dolStream = dol ? configuredDolStream : -1;
                    callback->inspectSdkPreparation = nightCapture || frontSession || hiresSession ||
                        ((telephoto || plan.telephoto) && (plan.feature == 63 || plan.feature == 64)) ||
                        (sat && (plan.feature == 48 || plan.feature == 73));
                }
                refreshed = true; refreshedAt = frame;
                // Without settling frames the checked AF result above is also
                // the last one before preparation (the frame before prepare).
                if (settled && checkCaptureFocus &&
                    !writeNew(dir + "/focus-result.metadata", lastFocus.metadata.data(), lastFocus.metadata.size())) return false;
                if (fastShutter) { carried = plan; carriedValid = true; idleStale = idleOutstanding; }
                timing(settled ? "refresh-decision-applied-unchanged" : "refresh-decision-applied");
            }
            if (planned && frame == warmup - 1) {
                timing("prepare-submit-start");
                // Stock's picture_date_time is wall-clock milliseconds at
                // capture, distinct from the sensor's boot-time identity.
                struct timespec wall;
                if (clock_gettime(CLOCK_REALTIME, &wall)) return false;
                const auto date = std::to_string(static_cast<int64_t>(wall.tv_sec) * 1000 + wall.tv_nsec / 1000000) + "\n";
                if (!writeNew(dir + "/capture-time-ms", date.data(), date.size())) return false;
            }
            if (planned && frame == warmup) {
                std::unique_lock<std::mutex> hold(callback->lock);
                if (!callback->changed.wait_for(hold, std::chrono::seconds(15), [&] {
                    return callback->errors || callback->complete(warmup);
                }) || callback->errors) {
                    std::fprintf(stderr, "incomplete warmup: frames=%zu errors=%d expectedPartial=%d\n",
                        callback->frames.size(), callback->errors, callback->partialCount);
                    for (const auto &[number, frame] : callback->frames)
                        std::fprintf(stderr, "frame %d: buffer=%lld shutter=%lld final=%d parts=%zu physical=%zu\n", number,
                            static_cast<long long>(frame.buffer), static_cast<long long>(frame.shutter), frame.final,
                            frame.parts.size(), frame.physical.size());
                    hold.unlock();
                    if (stockSdk && closeSession() && callback->complete(warmup - 1)) {
                        // Preserve only completed preview frames. A failed
                        // preparation still fails the capture; no RAW manifest.
                        if (!saveSdkPreview()) return false;
                        for (const auto &[part, value] : callback->frames.at(warmup - 1).parts)
                            if (!writeNew(dir + "/failed-prepare-part-" + std::to_string(part) + ".metadata",
                                    value.metadata.data(), value.metadata.size())) return false;
                    }
                    return false;
                }
                struct timespec now;
                if (clock_gettime(CLOCK_BOOTTIME, &now)) return false;
                submitTime = static_cast<int64_t>(now.tv_sec) * 1000000000 + now.tv_nsec;
                timing("capture-submit-start");
                if (stockSdk) {
                    CameraMetadata preparedResult;
                    for (const auto &[part, value] : callback->frames.at(warmup - 1).parts)
                        if (!writeNew(dir + "/prepare-part-" + std::to_string(part) + ".metadata",
                            value.metadata.data(), value.metadata.size())) return false;
                    if (!merge(callback->frames.at(warmup - 1).parts, &preparedResult, true) ||
                        !writeNew(dir + "/prepare-result.metadata", preparedResult.metadata.data(), preparedResult.metadata.size())) return false;
                }
            }
            const CameraMetadata *request = frame == frameBase ? &previewSettings : frame == warmup ? &settings : nullptr;
            if (fastShutter && frameBase) {
                // CAF has been tracking since the last result; lock it now.
                if (checkCaptureFocus && frame == frameBase) request = &focusTrigger;
                if (frame == frameBase + 1) request = &previewSettings;
            } else {
                if (frameBase && automaticFocusLock && frame == frameBase) request = &focusCancel;
                if (frameBase && automaticFocusLock && frame == frameBase + 1) request = &previewSettings;
                if (checkCaptureFocus && frame == frameBase + 15) request = &focusTrigger;
                if (checkCaptureFocus && frame == frameBase + 16) request = &previewSettings;
            }
            if (frame == refreshedAt) request = &previewSettings;
            if (frame == retriggerAt) request = &focusTrigger;
            if (frame == retriggerAt + 1) request = &previewSettings;
            if (planned && frame == warmup - 1) request = &prepareSettings;
            if (planned && frame >= warmup && frame < captureEnd) request = &requests[frame - warmup];
            // Stock Camera2Impl resumes repeating preview after EV preparation.
            // Keep a bounded tail alive while the RAW burst completes.
            if (frame == captureEnd) request = &previewSettings;
            std::vector<int32_t> targets = {stockSdk && (frame < warmup || frame >= captureEnd) ? 1 : 0};
            // Feature 73's full-resolution frame, and every frame of Hi-Res's
            // 59: the full-size stream only.
            const bool fullFrame = planned && frame >= warmup && frame < captureEnd &&
                ((plan.feature == 73 && frame - warmup < int(plan.requestModes.size()) &&
                  plan.requestModes[frame - warmup] == 6) || (plan.hires && plan.feature == 59));
            if (fullFrame) {
                if (callback->fullStream < 0) return false;
                std::lock_guard<std::mutex> hold(callback->lock);
                callback->fullFrames.insert(frame);
                callback->lastFullFrame = frame;
                targets = {callback->fullStream};
            } else if (dol && frame >= warmup && frame < captureEnd) targets.push_back(callback->dolStream);
            if (!submit(session, callback, managed, frame, request, targets)) return false;
        }
        struct Joiner { std::thread thread; ~Joiner() { if (thread.joinable()) thread.join(); } } tail;
        std::atomic<bool> tailFailed{false};
        if (fastShutter) {
            const int from = captureEnd, to = callback->total;
            tail.thread = std::thread([&, from, to] {
                for (int frame = from; frame < to; ++frame)
                    if (!submit(session, callback, managed, frame, frame == from ? &previewSettings : nullptr, {1})) {
                        tailFailed = true; return;
                    }
            });
        }
        timing(fastShutter ? "raw-requests-submitted" : "all-requests-submitted");
        {
            const int needed = fastShutter ? captureEnd : callback->total;
            std::unique_lock<std::mutex> hold(callback->lock);
            if (!callback->changed.wait_for(hold, std::chrono::seconds(15), [&] {
                return callback->errors || callback->complete(needed);
            }) || callback->errors || !callback->complete(needed)) {
                std::fprintf(stderr, "incomplete capture: %zu frames, %d buffers, %d errors\n",
                             callback->frames.size(), pool.completed, callback->errors);
                return false;
            }
            if (fastShutter) {
                for (const auto &[number, frame] : callback->frames)
                    if (number >= frameBase && number < captureEnd) rawFrames.emplace(number, frame);
                exportFrames = &rawFrames;
            }
        }
        timing(fastShutter ? "raw-results-ready" : "all-results-ready");
        if (!fastShutter && !preparationPreview.finish()) return false;
        if (frameBase && automaticFocusLock && !fastShutter) {
            CameraMetadata resumed;
            camera_metadata_ro_entry_t state;
            if (!merge((*exportFrames).at(frameBase + 8).parts, &resumed, true) ||
                !writeNew(dir + "/resume-focus-result.metadata", resumed.metadata.data(), resumed.metadata.size()) ||
                find_camera_metadata_ro_entry(metadata(resumed), ANDROID_CONTROL_AF_STATE, &state) ||
                state.type != TYPE_BYTE || state.count != 1 ||
                state.data.u8[0] == ANDROID_CONTROL_AF_STATE_FOCUSED_LOCKED ||
                state.data.u8[0] == ANDROID_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED) return false;
        }
        // All pixels are owned by the collector with signaled release fences.
        // The live path retains them while exporting, then reuses only future
        // preview buffers; the default path continues to close before export.
        if (!livePreview && !closeSession()) return false;
        std::string retained = "frame\tstream\tbuffer\n";
        std::string delivery = "frame\tsensor_ns\tshutter_delivered_ns\tmetadata_delivered_ns\tbuffer_ready_ns\tdol_ready_ns\n";
        for (const auto &[number, frame] : (*exportFrames)) {
            const int primary = stockSdk && (number < warmup || number >= captureEnd) ? 1 : 0;
            if (frame.buffer) retained += std::to_string(number) + "\t" + std::to_string(primary) + "\t" + std::to_string(frame.buffer) + "\n";
            if (frame.rejectedBuffer) retained += std::to_string(number) + "\t1\t" + std::to_string(frame.rejectedBuffer) + "\n";
            if (frame.dolBuffer) retained += std::to_string(number) + "\t" + std::to_string(callback->dolStream) + "\t" + std::to_string(frame.dolBuffer) + "\n";
            delivery += std::to_string(number) + "\t" + std::to_string(frame.shutter) + "\t" +
                std::to_string(frame.shutterDelivered) + "\t" + std::to_string(frame.metadataDelivered) + "\t" +
                std::to_string(frame.bufferReady) + "\t" + std::to_string(frame.dolReady) + "\n";
        }
        if (!writeNew(dir + "/retained-buffers.tsv", retained.data(), retained.size())) return false;
        if (!writeNew(dir + "/frame-timing.tsv", delivery.data(), delivery.size())) return false;
        if (stockSdk && !saveSdkPreview()) return false;
        ApsCaptureServer sharedCapture;
        AHardwareBuffer_Desc desc{};
        desc.width = width; desc.height = height; desc.layers = 1;
        desc.stride = pool.allocation.stride;
        desc.format = static_cast<uint32_t>(streams[0].overrideFormat);
        desc.usage = static_cast<uint64_t>(streams[0].producerUsage) | AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN;
        std::string manifest = std::string(reuseSession ? "version=6\ncamera=" : stockSdk ? "version=5\ncamera=" : planned ? "version=3\ncamera=" : "version=1\ncamera=") + ids[index] + "\nwidth=" + std::to_string(width) +
            "\nheight=" + std::to_string(height) + (raw16 ? "\nformat=RAW16\ndataspace=SENSOR\ncount=" : raw ? "\nformat=RAW10\ndataspace=SENSOR\ncount=" : "\nformat=I420\ndataspace=JFIF\ncount=") + std::to_string(count) +
            "\nwarmup=" + std::to_string(warmup - frameBase) + "\n";
        if (reuseSession) manifest += "frame_base=" + std::to_string(frameBase) + "\n";
        if (planned) {
            if (sharedRaw) manifest += verifySharedRaw ? "pixel_transport=shared-verified\n" : "pixel_transport=shared\n";
            manifest += night ? "operation_mode=32793\n" : "operation_mode=32769\n";
            // Preserve the preparation outcome; a rejected preview is never
            // exported as image pixels or hidden behind a successful marker.
            if (stockSdk) manifest += std::string("prepare_preview_buffer_rejected=") +
                ((*exportFrames).at(warmup - 1).preparationBufferRejected ? "1\n" : "0\n");
            int source = -1, observed = -1;
            camera_metadata_ro_entry_t timeSource;
            if (!find_camera_metadata_ro_entry(metadata(characteristics), ANDROID_SENSOR_INFO_TIMESTAMP_SOURCE, &timeSource) &&
                timeSource.type == TYPE_BYTE && timeSource.count == 1) source = timeSource.data.u8[0];
            if (source == ANDROID_SENSOR_INFO_TIMESTAMP_SOURCE_REALTIME) {
                observed = 0;
                for (int frame = warmup; frame < captureEnd; ++frame)
                    if ((*exportFrames).at(frame).shutter < submitTime) ++observed;
            }
            manifest += "submit_ns=" + std::to_string(submitTime) + "\ntimestamp_source=" + std::to_string(source) +
                "\nprecollect_requested=" + std::to_string(plan.precollect) + "\nprecollect_observed=" + std::to_string(observed) + "\n";
            std::printf("Stock request subset: precollected requested=%d observed=%d timestamp_source=%d; capture-plan parity unverified\n",
                plan.precollect, observed, source);
            if (!writeNew(dir + "/capture-plan.tsv", plan.source.data(), plan.source.size()) ||
                !writeNew(dir + "/prepare-request.metadata", prepareSettings.metadata.data(), prepareSettings.metadata.size())) return false;
        }
        // Feature 73's full-resolution frame: its own pool and size, no DOL.
        std::set<int> fullFrames;
        {
            std::lock_guard<std::mutex> hold(callback->lock);
            fullFrames = callback->fullFrames;
        }
        if (stockSdk) manifest += "capture_stream_count=" + std::to_string(dol ? 2 : 1) +
            "\nexposure_type=0\nstream_use_case=0\n";
        // Both manifests (the DOL one has no such frame) say so.
        if (!fullFrames.empty()) manifest += "full_frames=" + std::to_string(fullFrames.size()) + "\n";
        AHardwareBuffer_Desc fullDesc = desc;
        if (!fullFrames.empty()) {
            const int fullStream = callback->fullStream;
            fullDesc.width = 8192; fullDesc.height = 6144;
            fullDesc.stride = callback->pools.at(fullStream).allocation.stride;
            fullDesc.usage = static_cast<uint64_t>(streams[fullStream].producerUsage) | AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN;
        }
        if (dol) {
            const std::string dolDir = dir + "/dol";
            if (mkdir(dolDir.c_str(), 0700)) return false;
            std::string dolManifest = manifest;
            if (!fullFrames.empty()) {
                const std::string counted = "\ncount=" + std::to_string(count) + "\n";
                const auto at = dolManifest.find(counted);
                if (at == std::string::npos) return false;
                dolManifest.replace(at, counted.size(), "\ncount=" + std::to_string(count - int(fullFrames.size())) + "\n");
                // Its precollection evidence covers its own frames.
                const auto evidence = dolManifest.find("\nprecollect_observed=");
                if (evidence != std::string::npos) {
                    const auto end = dolManifest.find('\n', evidence + 1);
                    if (end == std::string::npos) return false;
                    const auto value = dolManifest.substr(evidence + 21, end - evidence - 21);
                    if (value != "-1") {
                        int observedDol = 0;
                        for (int frame = warmup; frame < captureEnd; ++frame)
                            if (!fullFrames.count(frame) && (*exportFrames).at(frame).shutter < submitTime) ++observedDol;
                        dolManifest.replace(evidence, end - evidence, "\nprecollect_observed=" + std::to_string(observedDol));
                    }
                }
            }
            const auto role = dolManifest.find("exposure_type=0\nstream_use_case=0\n");
            if (role == std::string::npos) return false;
            dolManifest.replace(role, std::string("exposure_type=0\nstream_use_case=0\n").size(),
                "exposure_type=2\nstream_use_case=" + std::to_string(shortExposureUseCase) + "\n");
            const auto &dolPool = callback->pools.at(callback->dolStream);
            AHardwareBuffer_Desc dolDesc = desc;
            dolDesc.stride = dolPool.allocation.stride;
            dolDesc.usage = static_cast<uint64_t>(streams[callback->dolStream].producerUsage) | AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN;
            for (int frame = warmup; frame < captureEnd; ++frame) {
                if (fullFrames.count(frame)) continue;
                Frame paired = (*exportFrames).at(frame);
                paired.buffer = paired.dolBuffer;
                if (sharedRaw && !sharedCapture.add(dolPool.allocation.buffers.at(paired.buffer - 1),
                        dolDesc, frame, 2, paired.shutter)) return false;
                dolManifest += "frame=" + std::to_string(frame) + "\n";
                if (!saveFrame(paired, dolPool, dolDesc, dolDir + "/frame-" + std::to_string(frame), &dolManifest, !sharedRaw || verifySharedRaw) ||
                    !writeNew(dolDir + "/frame-" + std::to_string(frame) + ".request.metadata",
                        requests[frame - warmup].metadata.data(), requests[frame - warmup].metadata.size())) return false;
            }
            if (!writeNew(dolDir + "/session.metadata", config.sessionParams.metadata.data(), config.sessionParams.metadata.size()) ||
                !writeNew(dolDir + "/static.metadata", characteristics.metadata.data(), characteristics.metadata.size()) ||
                !writeNew(dolDir + "/capture-plan.tsv", plan.source.data(), plan.source.size()) ||
                !writeNew(dolDir + "/complete", dolManifest.data(), dolManifest.size())) return false;
        }
        for (int frame = warmup; frame < captureEnd; ++frame) {
            if (previewZoom || sat) {
                CameraMetadata measured;
                camera_metadata_ro_entry_t zoom;
                if (!merge((*exportFrames).at(frame).parts, &measured, stockSdk) ||
                    find_camera_metadata_ro_entry(metadata(measured), ANDROID_CONTROL_ZOOM_RATIO, &zoom) ||
                    zoom.type != TYPE_FLOAT || zoom.count != 1 || !std::isfinite(zoom.data.f[0]) ||
                    std::fabs(zoom.data.f[0] - requestedZoom) > 0.001f * requestedZoom) {
                    std::fprintf(stderr, "frame %d did not report the requested zoom\n", frame); return false;
                }
                std::printf("%s zoom: frame=%d measured=%g\n", sat ? "RAW" : "Preview", frame, zoom.data.f[0]);
                if (sat) {
                    camera_metadata_ro_entry_t active, focal;
                    if (find_camera_metadata_ro_entry(metadata(measured), ANDROID_LOGICAL_MULTI_CAMERA_ACTIVE_PHYSICAL_ID, &active) ||
                        active.type != TYPE_BYTE || active.count < 1 || active.count > 2 || active.data.u8[0] != publicPhysical[0] ||
                        (active.count == 2 && active.data.u8[1] != 0)) {
                        std::fprintf(stderr, "frame %d did not confirm public physical camera %s\n", frame, publicPhysical.c_str()); return false;
                    }
                    if (find_camera_metadata_ro_entry(metadata(measured), ANDROID_LENS_FOCAL_LENGTH, &focal) ||
                        focal.type != TYPE_FLOAT || focal.count != 1 || !std::isfinite(focal.data.f[0]) ||
                        std::none_of(satFocalLengths[publicPhysical].begin(), satFocalLengths[publicPhysical].end(), [&](float value) {
                            return std::fabs(focal.data.f[0] - value) <= 0.001f * value;
                        })) {
                        std::fprintf(stderr, "frame %d lens does not match the selected physical characteristics\n", frame); return false;
                    }
                    std::printf("RAW SAT: frame=%d public physical camera=%s APS sensor=%s focal_mm=%g\n", frame, publicPhysical.c_str(), plan.telephoto ? "3" : plan.ultrawide ? "2" : "0", focal.data.f[0]);
                }
            }
            const bool full = fullFrames.count(frame) != 0;
            const Pool &framePool = full ? callback->pools.at(callback->fullStream) : pool;
            const AHardwareBuffer_Desc &frameDesc = full ? fullDesc : desc;
            if (sharedRaw && !sharedCapture.add(framePool.allocation.buffers.at((*exportFrames).at(frame).buffer - 1),
                    frameDesc, frame, 0, (*exportFrames).at(frame).shutter)) return false;
            manifest += "frame=" + std::to_string(frame) + "\n";
            if (full) manifest += "size=8192x6144\n";
            if (!saveFrame((*exportFrames).at(frame), framePool, frameDesc, dir + "/frame-" + std::to_string(frame), &manifest, !sharedRaw || verifySharedRaw)) return false;
            // A hi-res shot's full readout, for the app (not one of APS's inputs)
            if (full && hiresShot) {
                std::string hiresManifest;
                if (!saveFrame((*exportFrames).at(frame), framePool, frameDesc, dir + "/hires-full", &hiresManifest, true) ||
                    !writeNew(dir + "/hires-full.manifest", hiresManifest.data(), hiresManifest.size())) return false;
            }
            if (planned && !writeNew(dir + "/frame-" + std::to_string(frame) + ".request.metadata",
                requests[frame - warmup].metadata.data(), requests[frame - warmup].metadata.size())) return false;
        }
        if (sharedRaw && !sharedCapture.start(dir)) return false;
        if (!writeNew(dir + "/preview-request.metadata", previewSettings.metadata.data(), previewSettings.metadata.size()) ||
            !writeNew(dir + "/request.metadata", settings.metadata.data(), settings.metadata.size()) ||
            !writeNew(dir + "/static.metadata", characteristics.metadata.data(), characteristics.metadata.size()) ||
            !writeNew(dir + "/complete", manifest.data(), manifest.size())) return false;
        std::printf("Captured %d matched %s frames after %d warmup requests; no APS processing: %s\n",
                    count, raw16 ? "RAW16" : raw ? "RAW10" : "YUV", warmup, dir.c_str());
        timing("export-complete");
        if (sharedRaw) {
            // All metadata/manifests are closed and the retained-buffer server
            // is listening. APS can consume RAW while live preview resumes;
            // preview readiness is still required before the next capture.
            const char marker[] = "version=1\n";
            if (!writeNew(dir + "/inputs-ready.tmp", marker, sizeof(marker) - 1) ||
                rename((dir + "/inputs-ready.tmp").c_str(), (dir + "/inputs-ready").c_str())) return false;
            timing("inputs-ready");
        }
        if (fastShutter) {
            tail.thread.join();
            if (tailFailed) return false;
            timing("all-requests-submitted");
        }
        if (fastShutter) {
            // The trailing preview completes behind the handoff; the
            // preparation publisher keeps showing it until then.
            std::unique_lock<std::mutex> hold(callback->lock);
            if (!callback->changed.wait_for(hold, std::chrono::seconds(15), [&] {
                return callback->errors || callback->complete();
            }) || callback->errors || !callback->complete()) {
                std::fprintf(stderr, "incomplete trailing preview: %d errors\n", callback->errors);
                return false;
            }
            exportFrames = &callback->frames;
        }
        if (fastShutter) {
            timing("all-results-ready");
            if (!preparationPreview.finish()) return false;
        }
        // The idle preview's AF cancel carries this shot's refreshed decision,
        // like every other idle request (focusCancel predates the refresh).
        // Pipelined, the next shutter can come before this shot's result:
        // resume CAF once the RAW is handed over (as stock's preview does).
        const std::string resultMarker = pipeline ? dir + "/inputs-ready" :
            dir.substr(0, dir.size() - 4) + ".processed/capture-ready";
        CameraMetadata resumeFocus = previewSettings;
        const bool resumeIdle = fastShutter && automaticFocusLock;
        if (resumeIdle && !aps_plan::setTyped(resumeFocus, ANDROID_CONTROL_AF_TRIGGER,
                std::vector<uint8_t>{ANDROID_CONTROL_AF_TRIGGER_CANCEL}, TYPE_BYTE)) return false;
        const std::string nextDir = initialDir.substr(0, initialDir.size() - 4) + ".shot-" + std::to_string(shotNumber + 1) + ".raw";
        const std::function<bool(const std::deque<std::pair<int, Frame>> &)> nextRing =
            [&](const std::deque<std::pair<int, Frame>> &ring) {
                return access((dir + "/continue-session").c_str(), F_OK) || ringExport(nextDir, ring);
            };
        // Night's trailing preview is no decision input: right after a Night
        // capture stock asked for other physical sensors from those frames,
        // and switching to them crashed the provider (October 17). Its next
        // shot decides from the idle preview.
        std::deque<std::pair<int, Frame>> trailing;
        if (fastShutter && controlledSession && !nightCapture) {
            std::lock_guard<std::mutex> hold(callback->lock);
            for (int number = std::max(captureEnd, callback->total - 8); number < callback->total; ++number) {
                const auto it = callback->frames.find(number);
                if (it == callback->frames.end() || !it->second.buffer || it->second.preparationBufferRejected ||
                    !callback->retainedBuffers[1].count(it->second.buffer)) { trailing.clear(); continue; }
                trailing.emplace_back(number, it->second);
            }
        }
        if (fastShutter && controlledSession && livePreview && trailing.size() == 8 &&
            access((dir + "/stop-preview").c_str(), F_OK) == 0 && access((dir + "/continue-session").c_str(), F_OK) == 0) {
            // The next shutter came during this capture's trailing preview:
            // that preview is its decision input; no idle requests to drain.
            // CAF stays locked from this shot (resumed at the next idle).
            if (!nextRing(trailing)) return false;
            {
                std::lock_guard<std::mutex> hold(callback->lock);
                callback->liveFirst = callback->total;
                callback->liveSubmitted = callback->total - 1;
            }
            timing("idle-preview-skipped");
            if (sharedRaw && !sharedCapture.finish(dir)) return false;
            return true;
        }
        if (livePreview && (!keepPreview(session, callback, managed, previewSettings, streams[1], dir, display,
                                         previewWidth, previewHeight, resumeIdle ? &resumeFocus : nullptr, resultMarker,
                                         fastShutter && controlledSession ? &nextRing : nullptr, &trailing,
                                         fastShutter && controlledSession ? &idleTick : nullptr) ||
                            (!controlledSession && (!halPair || frameBase) && !closeSession()))) return false;
        if (sharedRaw && !sharedCapture.finish(dir)) return false;
        return true;
    };
    // Pipelined RAW sets still owned by APS: their shot's result marker and ids.
    std::vector<std::pair<std::string, std::map<int32_t, std::set<int64_t>>>> awaitingRelease;
    bool ok = capture();
    int shot = 1;
    while (ok && !idleClosed && reuseSession && (controlledSession || shot == 1)) {
        if (controlledSession && access((dir + "/finish-session").c_str(), F_OK) == 0) {
            const int fd = open((dir + "/finish-session").c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
            struct stat st; char bytes[11] = {};
            ok = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size == 10 &&
                read(fd, bytes, sizeof(bytes)) == 10 && !memcmp(bytes, "version=1\n", 10) &&
                access((dir + "/continue-session").c_str(), F_OK) != 0;
            if (fd >= 0) close(fd);
            break;
        }
        const int fd = open((dir + "/continue-session").c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        struct stat st; char bytes[11] = {};
        ok = fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size == 10 &&
            read(fd, bytes, sizeof(bytes)) == 10 && !memcmp(bytes, "version=1\n", 10);
        if (fd >= 0) close(fd);
        // The helper requests this transition only after APS's checked final
        // result and input-release barrier. All HAL requests have drained;
        // preserve actual frame numbers and recycle owned buffers explicitly.
        std::string released = "stream\tbuffer\n", leased = "stream\tbuffer\n";
        {
            std::lock_guard<std::mutex> hold(callback->lock);
            if (callback->errors || callback->liveFirst != callback->liveSubmitted + 1 ||
                callback->liveSubmitted + 1 < callback->total || callback->liveSubmitted > 1000000) ok = false;
            std::set<std::pair<int32_t, int64_t>> owned;	// RAW still with APS
            if (ok && pipeline) {
                std::map<int32_t, std::set<int64_t>> current;
                for (const auto &[stream, held] : callback->retainedBuffers) {
                    if (stream == 1) continue;
                    for (const int64_t id : held) {
                        bool known = false;
                        for (const auto &[marker, ids] : awaitingRelease)
                            known = known || (ids.count(stream) && ids.at(stream).count(id));
                        if (!known) current[stream].insert(id);
                    }
                }
                awaitingRelease.emplace_back(dir.substr(0, dir.size() - 4) + ".processed/capture-ready", current);
                for (auto entry = awaitingRelease.begin(); entry != awaitingRelease.end();) {
                    if (access(entry->first.c_str(), F_OK) == 0) { entry = awaitingRelease.erase(entry); continue; }
                    for (const auto &[stream, ids] : entry->second)
                        for (const int64_t id : ids) owned.emplace(stream, id);
                    ++entry;
                }
                if (awaitingRelease.size() >= static_cast<size_t>(rawSets)) {
                    std::fprintf(stderr, "pipelined capture requested with every RAW set still processing\n");
                    ok = false;
                }
            }
            if (ok) for (auto &[stream, held] : callback->retainedBuffers) {
                auto &free = callback->pools.at(stream).free;
                std::set<int64_t> preserved;
                for (const int64_t id : held) {
                    if (owned.count({stream, id})) {
                        preserved.insert(id);
                        leased += std::to_string(stream) + "\t" + std::to_string(id) + "\n";
                        continue;
                    }
                    if (stream == 1 && display.leased(id)) {
                        preserved.insert(id);
                        leased += "1\t" + std::to_string(id) + "\n";
                        continue;
                    }
                    if (std::find(free.begin(), free.end(), id) != free.end()) { ok = false; break; }
                    free.push_back(id);
                    released += std::to_string(stream) + "\t" + std::to_string(id) + "\n";
                }
                held = std::move(preserved);
                if (!ok) break;
            }
            if (ok) {
                frameBase = callback->liveSubmitted + 1;
                callback->frames.clear(); callback->fullFrames.clear();
                callback->firstFrame = frameBase;
                callback->liveFirst = callback->liveSubmitted = -1;
                count = 8; plan = aps_plan::Plan{}; dol = false;
                warmup = frameBase + shotWarmup; maxWarmup = frameBase + initialMaxWarmup;
                captureEnd = warmup + count;
                callback->total = captureEnd + trailingPreview;
                callback->captureEnd = captureEnd; callback->previewFrames = warmup;
                callback->dolStream = -1; callback->inspectSdkPreparation = nightCapture;
                callback->changed.notify_all();
            }
        }
        if (ok) ok = writeNew(dir + "/released-buffers.tsv", released.data(), released.size()) &&
            writeNew(dir + "/preserved-native-leases.tsv", leased.data(), leased.size());
        if (ok) {
            ++shot;
            dir = initialDir.substr(0, initialDir.size() - 4) +
                (controlledSession ? ".shot-" + std::to_string(shot) : ".next") + ".raw";
            const std::string marker = "version=1\n";
            const std::string shared = "version=1\nfirst_raw=" + initialDir + "\nframe_base=" + std::to_string(frameBase) + "\n";
            shotNumber = shot;
            const bool early = access((dir + "/decision-preview-ready").c_str(), F_OK) == 0;
            ok = (!mkdir(dir.c_str(), 0700) || (early && errno == EEXIST)) &&
                (early || writeNew(dir + "/session-first", marker.data(), marker.size())) &&
                writeNew(dir + "/shared-hal-session", shared.data(), shared.size());
            std::fprintf(stderr, "APS_HAL_SHOT\t%d\t%d\n", shot, frameBase);
            if (ok) ok = capture();
        }
    }
    if (controlledSession && ok) ok = closeSession();
    if (!ok) closeSession();
    return ok ? 0 : 1;
}
