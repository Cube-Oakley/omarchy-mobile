#include "videorecorder.h"

#ifndef HAVE_GSTREAMER

// Built without GStreamer: no recording.
VideoRecorder::~VideoRecorder() = default;
bool VideoRecorder::available() { return false; }
bool VideoRecorder::hevcAvailable() { return false; }
bool VideoRecorder::start(const QString &, QSize, quint32, int, QString *error, quint32, int, bool,
                          int)
{
    *error = QStringLiteral("This build cannot record video");
    return false;
}
void VideoRecorder::push(const uchar *, quint32, qint64) {}
bool VideoRecorder::pushDmabuf(int, size_t, quint32, qint64, std::function<void()>) { return false; }
bool VideoRecorder::pushDmabufFrames(int, size_t, int, qint64, qint64, std::function<void()>)
{
    return false;
}
QString VideoRecorder::stop(QString *) { return {}; }
bool VideoRecorder::encodeClip(const std::vector<ClipFrame> &, QSize, int, QByteArray *, QString *error)
{
    *error = QStringLiteral("This build cannot record video");
    return false;
}

#else

#include <algorithm>
#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QThreadPool>

#include <gst/allocators/gstdmabuf.h>
#include <gst/app/gstappsrc.h>
#include <gst/gst.h>
#include <gst/tag/tag.h>
#include <gst/video/video.h>

#include <libcamera/formats.h>

#include <cstring>
#include <ctime>
#include <memory>

#include <fcntl.h>
#include <sys/resource.h>
#include <unistd.h>

namespace {

bool has(const char *element)
{
    GstElementFactory *factory = gst_element_factory_find(element);
    if (!factory)
        return false;
    gst_object_unref(factory);
    return true;
}

bool init()
{
    static const bool ok = gst_init_check(nullptr, nullptr, nullptr);
    return ok;
}

// Whether element's output can be caps: V4L2 encoders are registered with
// what their device reports, profiles included.
bool offers(const char *element, const char *caps)
{
    GstElementFactory *factory = gst_element_factory_find(element);
    if (!factory)
        return false;
    GstCaps *wanted = gst_caps_from_string(caps);
    bool found = false;
    for (const GList *pad = gst_element_factory_get_static_pad_templates(factory); pad && !found;
         pad = pad->next) {
        auto *pads = static_cast<GstStaticPadTemplate *>(pad->data);
        if (pads->direction != GST_PAD_SRC)
            continue;
        GstCaps *output = gst_static_pad_template_get_caps(pads);
        found = gst_caps_can_intersect(output, wanted);
        gst_caps_unref(output);
    }
    gst_caps_unref(wanted);
    gst_object_unref(factory);
    return found;
}

// GStreamer names memory order; DRM names the 32-bit word from the top.
const char *rawFormat(quint32 fourcc)
{
    using namespace libcamera;
    if (fourcc == formats::ABGR8888.fourcc())
        return "RGBA";
    if (fourcc == formats::XBGR8888.fourcc())
        return "RGBx";
    if (fourcc == formats::ARGB8888.fourcc())
        return "BGRA";
    if (fourcc == formats::XRGB8888.fourcc())
        return "BGRx";
    if (fourcc == formats::NV12.fourcc())
        return "NV12";
    if (fourcc == formats::NV21.fourcc())
        return "NV21";
    return nullptr;
}

// Every streaming thread of the recorder, and so the encoder threads they
// start, runs below the camera's: a frame the image processor misses is
// lost, while the encoder can catch up.
GstBusSyncReply lowerPriority(GstBus *, GstMessage *message, gpointer)
{
    GstStreamStatusType type;
    GstElement *owner;
    if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_STREAM_STATUS) {
        gst_message_parse_stream_status(message, &type, &owner);
        if (type == GST_STREAM_STATUS_TYPE_ENTER)
            setpriority(PRIO_PROCESS, gettid(), 5);
    }
    return GST_BUS_PASS;
}

const char *orientation(int rotation)
{
    switch (((rotation % 360) + 360) % 360) {
    case 90: return "rotate-90";
    case 180: return "rotate-180";
    case 270: return "rotate-270";
    default: return "rotate-0";
    }
}

} // namespace

VideoRecorder::~VideoRecorder()
{
    if (running()) {
        QString ignored;
        stop(&ignored);
    }
}

bool VideoRecorder::available()
{
    return init() && ((has("x264enc") && has("mp4mux")) ||
                      (has("v4l2h264enc") && has("h264parse") && has("mp4mux")) ||
                      (has("theoraenc") && has("oggmux")));
}

bool VideoRecorder::hevcAvailable()
{
    return init() && has("v4l2h265enc") && has("h265parse") && has("mp4mux");
}

bool VideoRecorder::start(const QString &folder, QSize size, quint32 fourcc, int rotation,
                          QString *error, quint32 uvOffset, int fps, bool dmabuf,
                          int playFps)
{
    compressed_ = fourcc == kQ08C;
    const char *format = compressed_ ? "DMA_DRM" : rawFormat(fourcc);
    yuv_ = format && format[0] == 'N';
    uvOffset_ = uvOffset;
    if (!init() || !format || !size.isValid() || (compressed_ && !dmabuf)) {
        *error = QStringLiteral("This camera format cannot be recorded");
        return false;
    }

    // Encoder and container, best first. Each stage runs in its own thread
    // behind a queue. x264 at ultrafast encodes 1080p at about 50 frames a
    // second on the Pixel 7 Pro, not counting the camera; its frame threads
    // add latency, which a recording does not mind.
    QString video, muxer, extension;
    // 8K is HEVC's alone (H.264 encoders stop at 4096 wide).
    if ((hevc_ || size.width() > 4096) && hevcAvailable()) {
        // HEVC (Main) on the hardware encoder: about 60% of H.264's bitrate
        // for the same picture, always set (12 Mbit/s at 1080p30, 60 at 4K60).
        // The level follows luma samples a second: 4 to 1080p30, 4.1 to
        // 1080p60, 5 to 4K30, 5.1 to 4K60, 5.2 and 6 above (6 at 8K).
        const int rate = fps > 0 ? fps : 30;
        const qint64 samples = qint64(size.width()) * size.height() * rate;
        // A picture past level 5.2's 8.9 million samples (8K) needs 6.
        const char *level = qint64(size.width()) * size.height() > 8912896 ? "6"
                          : samples <= 66846720 ? "4" : samples <= 133693440 ? "4.1"
                          : samples <= 267386880 ? "5" : samples <= 534773760 ? "5.1"
                          : samples <= 1069547520 ? "5.2" : "6";
        const qint64 bitrate = std::min<qint64>(samples * 12000000 / (1920 * 1080 * 30), 60000000);
        zeroCopy_ = dmabuf && (fourcc == 0x3231564e || compressed_);	/* 'NV12' */
        video = QStringLiteral("%3queue ! v4l2h265enc%4 extra-controls=\"controls,video_bitrate=%1\" ! "
                               "video/x-h265,profile=(string)main,level=(string)%2 ! h265parse")
                    .arg(bitrate)
                    .arg(QLatin1String(level),
                         zeroCopy_ ? QString()
                                   : QStringLiteral("videoconvert ! video/x-raw,format=NV12 ! "),
                         zeroCopy_ ? QStringLiteral(" output-io-mode=dmabuf-import") : QString());
        muxer = QStringLiteral("mp4mux name=mux faststart=true");
        extension = QStringLiteral("mp4");
    } else if (has("v4l2h264enc") && has("h264parse") && has("mp4mux")) {
        // The level follows macroblocks a second: 4.2 covers 1080p up to 64
        // fps (4.1 only about 30), 5.1 4K at 30, 5.2 4K at 60 and 1080p at
        // 240, 6.0 1080p at 480 (slow motion, encoded at its capture rate). The
        // encoder's own bitrate (about 19 Mbit/s at 1080p30) is raised with
        // the pixels a second. High profile where the encoder has it (the
        // OnePlus 13's Iris; it would choose Baseline itself): better
        // pictures for the same size.
        const bool high = offers("v4l2h264enc", "video/x-h264,profile=(string)high");
        const int rate = fps > 0 ? fps : 30;
        const qint64 blocks = qint64((size.width() + 15) / 16) * ((size.height() + 15) / 16) * rate;
        const char *level = blocks <= 522240 ? "4.2" : blocks <= 983040 ? "5.1"
                          : blocks <= 2073600 ? "5.2" : "6";
        const qint64 pixels = qint64(size.width()) * size.height() * rate;
        const QString bitrate = pixels <= 1920 * 1080 * 30
            ? QString()
            : QStringLiteral(" extra-controls=\"controls,video_bitrate=%1\"")
                  .arg(std::min<qint64>(pixels * 20000000 / (1920 * 1080 * 30), 100000000));
        // NV12 dma-bufs go to the encoder as they are (no copy: 4K at 60
        // fps is 750 MB/s of copying otherwise); anything else is converted.
        zeroCopy_ = dmabuf && (fourcc == 0x3231564e || compressed_);	/* 'NV12' */
        video = QStringLiteral("%4queue ! v4l2h264enc%1%5 ! "
                               "video/x-h264,level=(string)%2%3 ! h264parse")
                    .arg(bitrate, QLatin1String(level),
                         high ? QStringLiteral(",profile=(string)high") : QString(),
                         zeroCopy_ ? QString()
                                   : QStringLiteral("videoconvert ! video/x-raw,format=NV12 ! "),
                         zeroCopy_ ? QStringLiteral(" output-io-mode=dmabuf-import") : QString());
        muxer = QStringLiteral("mp4mux name=mux faststart=true");
        extension = QStringLiteral("mp4");
    } else if (has("x264enc") && has("mp4mux")) {
        video = QStringLiteral("videoconvert ! video/x-raw,format=I420 ! queue ! "
                               "x264enc speed-preset=ultrafast bitrate=12000 key-int-max=60 ! "
                               "video/x-h264,profile=high");
        muxer = QStringLiteral("mp4mux name=mux faststart=true");
        extension = QStringLiteral("mp4");
    } else if (has("theoraenc") && has("oggmux")) {
        // Ogg counts frames, so dropped frames are filled in at a fixed rate.
        video = QStringLiteral("videorate ! video/x-raw,framerate=30/1 ! videoconvert ! queue ! "
                               "theoraenc bitrate=8000");
        muxer = QStringLiteral("oggmux name=mux");
        extension = QStringLiteral("ogv");
    } else {
        *error = QStringLiteral("No video encoder is installed");
        return false;
    }
    if (compressed_ && !zeroCopy_) {
        *error = QStringLiteral("This camera format cannot be recorded");
        return false;
    }
    // Sound through PipeWire where it can, else whatever ALSA's default is.
    QString sound;
    for (const char *source : { "pipewiresrc", "pulsesrc", "alsasrc" }) {
        if (has(source)) {
            sound = QLatin1String(source);
            break;
        }
    }
    // Slow motion and time-lapse are silent: stretched or squeezed sound is
    // no use.
    stretch_ = playFps > 0 && fps > playFps ? fps / playFps : 1;
    firstNs_ = -1;
    nextNs_ = -1;
    kept_ = 0;
    if (!has("opusenc") || stretch_ > 1 || lapse_)
        sound.clear();

    QDir().mkpath(folder);
    path_ = folder + QStringLiteral("/VID_") +
            QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")) +
            QLatin1Char('.') + extension;
    // Live source, stamped with capture times (see push()), so sound and
    // picture line up. At most three frames wait, then two
    // more in the queue; beyond that frames are dropped rather than stalling
    // the camera. Encoded streams may wait three seconds for each other at
    // the muxer.
    const QString waits = QStringLiteral("queue max-size-buffers=0 max-size-bytes=0 "
                                         "max-size-time=3000000000");
    // Compressed frames come a batch at a time (eight at 480 fps): room
    // for two batches before any is dropped. Counted in buffers only
    // (appsrc's default 200 kB held one frame, dropping the rest of a batch).
    const QString description =
        QStringLiteral("appsrc name=camera is-live=true format=time "
                       "max-buffers=%7 max-bytes=0 leaky-type=downstream "
                       "caps=video/x-raw%1,width=%2,height=%3,framerate=%6/1 ! "
                       "queue max-size-buffers=%8 max-size-bytes=0 max-size-time=0 ! "
                       "%4 ! %5 ! mux. ")
            .arg(compressed_ ? QStringLiteral("(memory:DMABuf),format=DMA_DRM,"
                                              "drm-format=NV12:0x0500000000000001")
                             : QStringLiteral(",format=") + QLatin1String(format))
            .arg(size.width()).arg(size.height()).arg(video, waits)
            // A fixed rate tells the encoder's rate control the bits a frame
            // (Iris assumes 30 fps and doubled the bitrate at 60); with an
            // unknown rate (0/1) Iris took imported 1080p frames and encoded
            // none, wedging until a reboot.
            .arg(fps > 0 ? fps : 0)
            .arg(compressed_ ? 16 : 3)
            .arg(compressed_ ? 16 : 2) +
        (sound.isEmpty() ? QString()
                         : QStringLiteral("%1 ! %2 ! audioconvert ! audioresample ! "
                                          "opusenc bitrate=96000 ! %2 ! mux. ")
                               .arg(sound, waits)) +
        muxer + QStringLiteral(" ! filesink location=\"%1\"").arg(path_);
    qInfo().noquote() << "Recording:" << description;

    GError *gerror = nullptr;
    pipeline_ = gst_parse_launch(description.toUtf8().constData(), &gerror);
    if (!pipeline_ || gerror) {
        *error = QStringLiteral("The recorder could not be set up: ") +
                 QString::fromUtf8(gerror ? gerror->message : "unknown error");
        if (gerror)
            g_error_free(gerror);
        if (pipeline_)
            gst_object_unref(pipeline_);
        pipeline_ = nullptr;
        return false;
    }
    source_ = gst_bin_get_by_name(GST_BIN(pipeline_), "camera");
    if (extension == QLatin1String("mp4")) {
        if (GstElement *mux = gst_bin_get_by_name(GST_BIN(pipeline_), "mux")) {
            gst_tag_setter_add_tags(GST_TAG_SETTER(mux), GST_TAG_MERGE_REPLACE,
                                    GST_TAG_IMAGE_ORIENTATION, orientation(rotation), nullptr);
            gst_object_unref(mux);
        }
    }
    GstBus *bus = gst_element_get_bus(pipeline_);
    gst_bus_set_sync_handler(bus, lowerPriority, nullptr, nullptr);
    gst_object_unref(bus);
    // The monotonic system clock, which libcamera stamps frames with, rather
    // than the microphone's: the sound follows it instead.
    GstClock *clock = gst_system_clock_obtain();
    gst_pipeline_use_clock(GST_PIPELINE(pipeline_), clock);
    gst_object_unref(clock);
    size_ = size;
    lastPts_ = GST_CLOCK_TIME_NONE;
    if (gst_element_set_state(pipeline_, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        *error = QStringLiteral("The recorder did not start");
        QString ignored;
        stop(&ignored);
        return false;
    }
    return true;
}

// Stamped with when the sensor took the frame, not when it arrived: the
// camera hands frames over unevenly. The pipeline runs on the same
// monotonic clock (see start()), so that is the capture time less the
// pipeline's start. A time from another clock counts as now. Under lock_.
quint64 VideoRecorder::stamp(qint64 capturedNs)
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    const qint64 now = qint64(ts.tv_sec) * 1000000000 + ts.tv_nsec;
    const qint64 captured = capturedNs <= now && capturedNs > now - 500000000 ? capturedNs : now;
    const GstClockTime base = gst_element_get_base_time(pipeline_);
    GstClockTime pts = GstClockTime(captured) > base ? GstClockTime(captured) - base : 0;
    // Slow motion: time since the first frame, stretched (the pipeline's
    // sinks do not wait for it, nor is there sound to keep up with). A frame
    // of the first one's batch can come after it, taken before it: 0, not
    // a wrapped-around time (below, it follows the last frame).
    if (stretch_ > 1) {
        if (firstNs_ < 0)
            firstNs_ = captured;
        pts = captured > firstNs_ ? GstClockTime(captured - firstNs_) * stretch_ : 0;
    }
    // Time-lapse: the kept frames one after another at 30 fps.
    if (lapse_)
        pts = GstClockTime(kept_++) * GST_SECOND / 30;
    if (lastPts_ != GST_CLOCK_TIME_NONE && pts <= lastPts_)
        pts = lastPts_ + 1;
    lastPts_ = pts;
    return pts;
}

// Time-lapse: whether to keep this frame, the first and then one every
// speed / 30 seconds of capture (the next due again from now if the camera
// fell behind). Under lock_.
bool VideoRecorder::keep(qint64 capturedNs)
{
    if (!lapse_ || selected_)
        return true;
    const qint64 interval = qint64(lapse_) * 1000000000 / 30;
    if (nextNs_ >= 0 && capturedNs < nextNs_)
        return false;
    nextNs_ = nextNs_ < 0 || capturedNs >= nextNs_ + interval ? capturedNs + interval
                                                              : nextNs_ + interval;
    return true;
}

bool VideoRecorder::pushDmabuf(int fd, size_t length, quint32 stride, qint64 capturedNs,
                               std::function<void()> done)
{
    static GstAllocator *allocator = gst_dmabuf_allocator_new();
    QMutexLocker locked(&lock_);
    if (!source_ || !zeroCopy_ || !keep(capturedNs))
        return false;
    // The dma-buf's whole size: the encoder checks it against its plane
    // size, which pads the chroma rows too (12533760 bytes for 4K on Iris
    // against 12503040 of picture), and refuses a shorter buffer.
    const off_t size = lseek(fd, 0, SEEK_END);
    const int copy = dup(fd);
    if (copy < 0)
        return false;
    GstBuffer *buffer = gst_buffer_new();
    gst_buffer_append_memory(buffer, gst_dmabuf_allocator_alloc(
                                         allocator, copy, size > off_t(length) ? size_t(size) : length));
    gsize offsets[GST_VIDEO_MAX_PLANES] = { 0, uvOffset_ };
    gint strides[GST_VIDEO_MAX_PLANES] = { gint(stride), gint(stride) };
    gst_buffer_add_video_meta_full(buffer, GST_VIDEO_FRAME_FLAG_NONE, GST_VIDEO_FORMAT_NV12,
                                   guint(size_.width()), guint(size_.height()), 2, offsets, strides);
    // The camera's buffer goes back once GStreamer lets go of it.
    static GQuark doneQuark = g_quark_from_static_string("omarchy-camera-done");
    gst_mini_object_set_qdata(GST_MINI_OBJECT(buffer), doneQuark,
                              new std::function<void()>(std::move(done)), [](gpointer data) {
                                  auto *callback = static_cast<std::function<void()> *>(data);
                                  (*callback)();
                                  delete callback;
                              });
    GST_BUFFER_PTS(buffer) = stamp(capturedNs);
    gst_app_src_push_buffer(GST_APP_SRC(source_), buffer);	// takes the buffer
    return true;
}

bool VideoRecorder::pushDmabufFrames(int fd, size_t slotBytes, int count, qint64 intervalNs,
                                     qint64 capturedNs, std::function<void()> done)
{
    static GstAllocator *allocator = gst_dmabuf_allocator_new();
    QMutexLocker locked(&lock_);
    const off_t size = lseek(fd, 0, SEEK_END);
    if (!source_ || !zeroCopy_ || count < 1 || size < off_t(slotBytes) * count)
        return false;
    const int copy = dup(fd);
    if (copy < 0)
        return false;
    GstMemory *whole = gst_dmabuf_allocator_alloc(allocator, copy, size_t(size));
    // The camera's buffer goes back once GStreamer lets go of its last frame.
    struct Release {
        explicit Release(std::function<void()> callback) : done(std::move(callback)) {}
        ~Release() { done(); }
        std::function<void()> done;
    };
    auto release = std::make_shared<Release>(std::move(done));
    static GQuark doneQuark = g_quark_from_static_string("omarchy-camera-frames-done");
    for (int k = 0; k < count; k++) {
        const qint64 takenNs = capturedNs + k * intervalNs;
        if (!keep(takenNs))
            continue;
        // A view of the frame's slot: the encoder imports the dma-buf at
        // that offset (V4L2's data_offset).
        GstBuffer *buffer = gst_buffer_new();
        gst_buffer_append_memory(buffer, gst_memory_share(whole, gssize(slotBytes) * k, gssize(slotBytes)));
        gst_mini_object_set_qdata(GST_MINI_OBJECT(buffer), doneQuark,
                                  new std::shared_ptr<Release>(release), [](gpointer data) {
                                      delete static_cast<std::shared_ptr<Release> *>(data);
                                  });
        GST_BUFFER_PTS(buffer) = stamp(takenNs);
        gst_app_src_push_buffer(GST_APP_SRC(source_), buffer);	// takes the buffer
    }
    gst_memory_unref(whole);
    return true;
}

void VideoRecorder::push(const uchar *data, quint32 stride, qint64 capturedNs)
{
    QMutexLocker locked(&lock_);
    if (!source_ || !keep(capturedNs))
        return;
    const GstClockTime pts = stamp(capturedNs);
    // Packed rows: 4 bytes a pixel, or two-plane YUV's luma rows then its
    // interleaved chroma rows (half as many).
    const gsize row = yuv_ ? size_.width() : size_.width() * 4;
    const int rows = yuv_ ? size_.height() * 3 / 2 : size_.height();
    GstBuffer *buffer = gst_buffer_new_allocate(nullptr, row * rows, nullptr);
    GstMapInfo map;
    if (!buffer || !gst_buffer_map(buffer, &map, GST_MAP_WRITE)) {
        if (buffer)
            gst_buffer_unref(buffer);
        return;
    }
    for (int y = 0; y < rows; ++y) {
        const uchar *from = yuv_ && y >= size_.height()
            ? data + uvOffset_ + gsize(y - size_.height()) * stride
            : data + gsize(y) * stride;
        memcpy(map.data + gsize(y) * row, from, row);
    }
    gst_buffer_unmap(buffer, &map);
    GST_BUFFER_PTS(buffer) = pts;
    gst_app_src_push_buffer(GST_APP_SRC(source_), buffer);	// takes the buffer
}

QString VideoRecorder::stop(QString *error)
{
    if (!pipeline_)
        return {};
    QString path = path_;
    GstElement *source;
    {
        QMutexLocker locked(&lock_);
        source = source_;
        source_ = nullptr;
    }
    // Every source ends, the microphone too: the muxer writes the file only
    // once all its streams have.
    gst_element_send_event(pipeline_, gst_event_new_eos());
    GstBus *bus = gst_element_get_bus(pipeline_);
    GstMessage *message = gst_bus_timed_pop_filtered(
        bus, 5 * GST_SECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
    if (!message) {
        *error = QStringLiteral("The video did not finish writing");
        path.clear();
    } else {
        if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
            GError *gerror = nullptr;
            gst_message_parse_error(message, &gerror, nullptr);
            *error = QStringLiteral("The video failed: ") +
                     QString::fromUtf8(gerror ? gerror->message : "unknown error");
            if (gerror)
                g_error_free(gerror);
            path.clear();
        }
        gst_message_unref(message);
    }
    gst_object_unref(bus);
    gst_element_set_state(pipeline_, GST_STATE_NULL);
    if (path.isEmpty()) {
        qWarning().noquote() << "Recording failed:" << *error;
        QFile::remove(path_);
    } else {
        // On the disk now, off this thread (seconds for 8K): a crash soon
        // after a recording (a watchdog's reset) otherwise left it empty.
        QThreadPool::globalInstance()->start([path] {
            const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC);
            if (fd >= 0) {
                ::fsync(fd);
                ::close(fd);
            }
        });
    }
    if (source)
        gst_object_unref(source);
    gst_object_unref(pipeline_);
    pipeline_ = nullptr;
    return path;
}

bool VideoRecorder::encodeClip(const std::vector<ClipFrame> &frames, QSize size, int rotation, QByteArray *mp4,
                               QString *error)
{
    if (!init() || frames.empty() || !size.isValid()) {
        *error = QStringLiteral("No clip to make");
        return false;
    }
    // The hardware encoder where there is one (at a fixed 30 fps: Iris needs
    // a rate), else x264; not live: every frame is encoded.
    QString video;
    if (has("v4l2h264enc") && has("h264parse") && has("mp4mux"))
        video = QStringLiteral("v4l2h264enc ! video/x-h264,level=(string)4.2 ! h264parse");
    else if (has("x264enc") && has("mp4mux"))
        video = QStringLiteral("videoconvert ! video/x-raw,format=I420 ! "
                               "x264enc speed-preset=veryfast bitrate=8000 ! video/x-h264,profile=high");
    else {
        *error = QStringLiteral("No video encoder is installed");
        return false;
    }
    const QString path = QDir::tempPath() + QStringLiteral("/omarchy-live-%1-%2.mp4")
                             .arg(QCoreApplication::applicationPid()).arg(quintptr(&frames));
    const QString description =
        QStringLiteral("appsrc name=frames format=time block=true "
                       "caps=video/x-raw,format=NV12,width=%1,height=%2,framerate=30/1 ! "
                       "%3 ! mp4mux name=mux faststart=true ! filesink location=\"%4\"")
            .arg(size.width()).arg(size.height()).arg(video, path);
    GError *gerror = nullptr;
    GstElement *pipeline = gst_parse_launch(description.toUtf8().constData(), &gerror);
    if (!pipeline || gerror) {
        *error = QStringLiteral("The clip could not be made: ") +
                 QString::fromUtf8(gerror ? gerror->message : "unknown error");
        if (gerror)
            g_error_free(gerror);
        if (pipeline)
            gst_object_unref(pipeline);
        return false;
    }
    if (GstElement *mux = gst_bin_get_by_name(GST_BIN(pipeline), "mux")) {
        gst_tag_setter_add_tags(GST_TAG_SETTER(mux), GST_TAG_MERGE_REPLACE, GST_TAG_IMAGE_ORIENTATION,
                                orientation(rotation), nullptr);
        gst_object_unref(mux);
    }
    GstElement *source = gst_bin_get_by_name(GST_BIN(pipeline), "frames");
    gst_element_set_state(pipeline, GST_STATE_PLAYING);
    const qint64 first = frames.front().ns;
    const size_t bytes = size_t(size.width()) * size.height() * 3 / 2;
    for (const ClipFrame &frame : frames) {
        if (size_t(frame.nv12.size()) < bytes)
            continue;
        GstBuffer *buffer = gst_buffer_new_allocate(nullptr, bytes, nullptr);
        gst_buffer_fill(buffer, 0, frame.nv12.constData(), bytes);
        GST_BUFFER_PTS(buffer) = GstClockTime(std::max<qint64>(0, frame.ns - first));
        GST_BUFFER_DURATION(buffer) = GST_SECOND / 30;
        if (gst_app_src_push_buffer(GST_APP_SRC(source), buffer) != GST_FLOW_OK)
            break;
    }
    gst_app_src_end_of_stream(GST_APP_SRC(source));
    gst_object_unref(source);
    GstBus *bus = gst_element_get_bus(pipeline);
    GstMessage *message = gst_bus_timed_pop_filtered(bus, 20 * GST_SECOND,
                                                     GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
    const bool ok = message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS;
    if (message && !ok) {
        GError *failure = nullptr;
        gst_message_parse_error(message, &failure, nullptr);
        *error = QStringLiteral("The clip could not be made: ") +
                 QString::fromUtf8(failure ? failure->message : "unknown error");
        if (failure)
            g_error_free(failure);
    } else if (!message) {
        *error = QStringLiteral("The clip took too long to make");
    }
    if (message)
        gst_message_unref(message);
    gst_object_unref(bus);
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(pipeline);
    QFile file(path);
    if (ok && file.open(QIODevice::ReadOnly))
        *mp4 = file.readAll();
    file.remove();
    return ok && !mp4->isEmpty();
}

#endif // HAVE_GSTREAMER
