#include "videoplayer.h"

#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <cmath>

#ifdef HAVE_GSTREAMER
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cstring>
#include <vector>

#include <gst/allocators/gstdmabuf.h>
#include <gst/app/gstappsink.h>
#include <gst/gst.h>
#include <gst/video/video.h>

namespace {

constexpr quint32 kNV12 = 0x3231564e; // DRM_FORMAT_NV12

bool gstReady()
{
    static const bool ok = gst_init_check(nullptr, nullptr, nullptr);
    return ok;
}

// A dma-buf of length bytes from the system heap, which the GPU imports
// like a camera's or a decoder's; -1 without one.
int heapBuffer(size_t length)
{
    const int heap = ::open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
    if (heap < 0)
        return -1;
    dma_heap_allocation_data data = {};
    data.len = length;
    data.fd_flags = O_RDWR | O_CLOEXEC;
    const int result = ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &data);
    ::close(heap);
    return result < 0 ? -1 : int(data.fd);
}

GstFlowReturn onSample(GstAppSink *sink, gpointer player)
{
    if (GstSample *sample = gst_app_sink_pull_sample(sink))
        static_cast<VideoPlayer *>(player)->publish(sample);
    return GST_FLOW_OK;
}

// Paused (at the start, after a seek): the picture there.
GstFlowReturn onPreroll(GstAppSink *sink, gpointer player)
{
    if (GstSample *sample = gst_app_sink_pull_preroll(sink))
        static_cast<VideoPlayer *>(player)->publish(sample);
    return GST_FLOW_OK;
}

// Hardware decoders hand out their own buffers as dma-bufs, for the
// viewfinder to show without a copy.
void elementAdded(GstBin *, GstBin *, GstElement *element, gpointer)
{
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(element), "capture-io-mode"))
        gst_util_set_object_arg(G_OBJECT(element), "capture-io-mode", "dmabuf");
}

} // namespace
#endif

VideoPlayer::VideoPlayer(QObject *parent)
    : QObject(parent), frames_([this](const CameraFrame &frame) { release(frame); })
{
    timer_.setInterval(100);
    connect(&timer_, &QTimer::timeout, this, &VideoPlayer::poll);
}

VideoPlayer::~VideoPlayer()
{
    close();
}

void VideoPlayer::setSource(const QString &path)
{
    if (path == source_)
        return;
    close();
    source_ = path;
    playing_ = false;
    ended_ = false;
    position_ = duration_ = 0;
    rotation_ = 0;
    error_.clear();
    Q_EMIT sourceChanged();
    Q_EMIT playingChanged();
    Q_EMIT positionChanged();
    Q_EMIT durationChanged();
    Q_EMIT rotationChanged();
    Q_EMIT errorChanged();
    if (!path.isEmpty())
        open();
}

void VideoPlayer::setError(const QString &error)
{
    if (error == error_)
        return;
    error_ = error;
    Q_EMIT errorChanged();
}

#ifdef HAVE_GSTREAMER

void VideoPlayer::open()
{
    if (!gstReady()) {
        setError(QStringLiteral("GStreamer is not working"));
        return;
    }
    if (!QFileInfo::exists(source_)) {
        setError(QStringLiteral("The video is gone"));
        return;
    }
    pipeline_ = gst_element_factory_make("playbin", nullptr);
    GstElement *sink = gst_element_factory_make("appsink", nullptr);
    if (!pipeline_ || !sink) {
        if (sink)
            gst_object_unref(sink);
        if (pipeline_)
            gst_object_unref(pipeline_);
        pipeline_ = nullptr;
        setError(QStringLiteral("GStreamer's player is not installed"));
        return;
    }
    ++generation_;
    GstCaps *caps = gst_caps_from_string("video/x-raw,format=NV12");
    g_object_set(sink, "caps", caps, "max-buffers", 2u, "sync", TRUE, nullptr);
    gst_caps_unref(caps);
    GstAppSinkCallbacks callbacks = {};
    callbacks.new_sample = onSample;
    callbacks.new_preroll = onPreroll;
    gst_app_sink_set_callbacks(GST_APP_SINK(sink), &callbacks, this, nullptr);

    gchar *uri = gst_filename_to_uri(QFile::encodeName(source_).constData(), nullptr);
    // Video, sound and its volume; no subtitles.
    g_object_set(pipeline_, "uri", uri, "video-sink", sink, "flags", 0x1 | 0x2 | 0x10, nullptr);
    g_free(uri);
    g_signal_connect(pipeline_, "deep-element-added", G_CALLBACK(elementAdded), nullptr);
    gst_element_set_state(pipeline_, GST_STATE_PAUSED);
    timer_.start();
}

void VideoPlayer::close()
{
    timer_.stop();
    if (pipeline_) {
        gst_element_set_state(pipeline_, GST_STATE_NULL);
        gst_object_unref(pipeline_);
        pipeline_ = nullptr;
    }
    frames_.clear();
    // The viewfinder may still be reading the last ones: their buffers go a
    // moment later.
    std::vector<GstSample *> samples;
    std::vector<int> fds;
    {
        QMutexLocker hold(&lock_);
        for (const auto &[token, sample] : held_)
            samples.push_back(sample);
        held_.clear();
        for (Copy &copy : copies_) {
            if (copy.fd >= 0)
                fds.push_back(copy.fd);
            copy = Copy();
        }
        lastSize_ = QSize();
    }
    if (!samples.empty() || !fds.empty())
        QTimer::singleShot(1000, [samples, fds] {
            for (GstSample *sample : samples)
                gst_sample_unref(sample);
            for (int fd : fds)
                ::close(fd);
        });
}

void VideoPlayer::publish(GstSample *sample)
{
    GstBuffer *buffer = gst_sample_get_buffer(sample);
    GstCaps *caps = gst_sample_get_caps(sample);
    GstVideoInfo info;
    if (!buffer || !caps || !gst_video_info_from_caps(&info, caps) ||
        GST_VIDEO_INFO_FORMAT(&info) != GST_VIDEO_FORMAT_NV12) {
        gst_sample_unref(sample);
        return;
    }
    const QSize size(GST_VIDEO_INFO_WIDTH(&info), GST_VIDEO_INFO_HEIGHT(&info));
    gsize offset[2] = { GST_VIDEO_INFO_PLANE_OFFSET(&info, 0), GST_VIDEO_INFO_PLANE_OFFSET(&info, 1) };
    gint stride[2] = { GST_VIDEO_INFO_PLANE_STRIDE(&info, 0), GST_VIDEO_INFO_PLANE_STRIDE(&info, 1) };
    if (const GstVideoMeta *meta = gst_buffer_get_video_meta(buffer)) {
        offset[0] = meta->offset[0];
        offset[1] = meta->offset[1];
        stride[0] = meta->stride[0];
        stride[1] = meta->stride[1];
    }

    CameraFrame frame;
    frame.size = size;
    frame.fourcc = kNV12;
    {
        QMutexLocker hold(&lock_);
        if (size != lastSize_) {
            if (lastSize_.isValid())
                ++generation_;
            lastSize_ = size;
        }
    }
    frame.generation = generation_;

    GstMemory *memory = gst_buffer_n_memory(buffer) == 1 ? gst_buffer_peek_memory(buffer, 0) : nullptr;
    if (memory && gst_is_dmabuf_memory(memory) && stride[0] == stride[1] && offset[1] > offset[0]) {
        // The decoder's own buffer, kept until the viewfinder is done with it.
        frame.fd = gst_dmabuf_memory_get_fd(memory);
        frame.offset = quint32(memory->offset + offset[0]);
        frame.stride = quint32(stride[0]);
        frame.uvOffset = quint32(offset[1] - offset[0]);
        frame.length = quint32(frame.uvOffset + size_t(stride[0]) * ((size.height() + 1) / 2));
        QMutexLocker hold(&lock_);
        frame.buffer = nextToken_;
        nextToken_ = (nextToken_ + 1) & 0x3fffffff;
        held_[frame.buffer] = sample;
    } else {
        // Copied once into dma-buf memory (rows of 256 bytes, which the GPU
        // imports), and the sample given back at once.
        const quint32 pitch = (quint32(size.width()) + 255) & ~255u;
        const size_t luma = size_t(pitch) * size.height();
        const size_t length = luma + size_t(pitch) * ((size.height() + 1) / 2);
        int slot = -1;
        int fd = -1;
        {
            QMutexLocker hold(&lock_);
            for (size_t i = 0; i < copies_.size() && slot < 0; ++i)
                if (!copies_[i].busy && copies_[i].fd >= 0 && copies_[i].length == length)
                    slot = int(i);
            for (size_t i = 0; i < copies_.size() && slot < 0; ++i)
                if (!copies_[i].busy) {
                    if (copies_[i].fd >= 0)
                        ::close(copies_[i].fd);
                    copies_[i].fd = heapBuffer(length);
                    copies_[i].length = length;
                    if (copies_[i].fd >= 0)
                        slot = int(i);
                }
            if (slot >= 0) {
                copies_[slot].busy = true;
                fd = copies_[slot].fd;
            }
        }
        GstVideoFrame video;
        bool copied = false;
        if (fd >= 0 && gst_video_frame_map(&video, &info, buffer, GST_MAP_READ)) {
            void *map = mmap(nullptr, length, PROT_WRITE, MAP_SHARED, fd, 0);
            if (map != MAP_FAILED) {
                dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE };
                ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
                auto *out = static_cast<uchar *>(map);
                const int rows[2] = { size.height(), (size.height() + 1) / 2 };
                for (int plane = 0; plane < 2; ++plane) {
                    const auto *in = static_cast<const uchar *>(GST_VIDEO_FRAME_PLANE_DATA(&video, plane));
                    const int inStride = GST_VIDEO_FRAME_PLANE_STRIDE(&video, plane);
                    uchar *to = out + (plane ? luma : 0);
                    for (int y = 0; y < rows[plane]; ++y)
                        std::memcpy(to + size_t(y) * pitch, in + size_t(y) * inStride, size_t(size.width()));
                }
                sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE;
                ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
                munmap(map, length);
                copied = true;
            }
            gst_video_frame_unmap(&video);
        }
        gst_sample_unref(sample);
        if (!copied) {
            if (slot >= 0) {
                QMutexLocker hold(&lock_);
                copies_[slot].busy = false;
            }
            return;
        }
        frame.fd = fd;
        frame.offset = 0;
        frame.stride = pitch;
        frame.uvOffset = quint32(luma);
        frame.length = quint32(length);
        frame.buffer = -(slot + 2);
    }
    frames_.publish(frame);
    QMetaObject::invokeMethod(this, &VideoPlayer::frameReady, Qt::QueuedConnection);
}

void VideoPlayer::release(const CameraFrame &frame)
{
    GstSample *sample = nullptr;
    {
        // Tokens are never reused; close() forgets the ones it frees.
        QMutexLocker hold(&lock_);
        if (frame.buffer >= 0) {
            const auto found = held_.find(frame.buffer);
            if (found != held_.end()) {
                sample = found->second;
                held_.erase(found);
            }
        } else if (frame.buffer <= -2 && size_t(-frame.buffer - 2) < copies_.size()) {
            copies_[size_t(-frame.buffer - 2)].busy = false;
        }
    }
    if (sample)
        gst_sample_unref(sample);
}

void VideoPlayer::poll()
{
    if (!pipeline_)
        return;
    GstBus *bus = gst_element_get_bus(pipeline_);
    while (GstMessage *message = gst_bus_pop(bus)) {
        switch (GST_MESSAGE_TYPE(message)) {
        case GST_MESSAGE_EOS:
            gst_element_set_state(pipeline_, GST_STATE_PAUSED);
            ended_ = true;
            playing_ = false;
            position_ = duration_;
            Q_EMIT playingChanged();
            Q_EMIT positionChanged();
            Q_EMIT ended();
            break;
        case GST_MESSAGE_ERROR: {
            GError *error = nullptr;
            gst_message_parse_error(message, &error, nullptr);
            setError(error ? QString::fromUtf8(error->message) : QStringLiteral("The video could not be played"));
            g_clear_error(&error);
            if (playing_) {
                playing_ = false;
                Q_EMIT playingChanged();
            }
            break;
        }
        case GST_MESSAGE_ASYNC_DONE: {
            // Prerolled: the file's tags are known (its orientation).
            GstTagList *tags = nullptr;
            g_signal_emit_by_name(pipeline_, "get-video-tags", 0, &tags);
            gchar *orientation = nullptr;
            if (tags && gst_tag_list_get_string(tags, GST_TAG_IMAGE_ORIENTATION, &orientation)) {
                const QString text = QString::fromUtf8(orientation);
                const int rotation = text.startsWith(QLatin1String("rotate-")) ? text.mid(7).toInt() : 0;
                if (rotation != rotation_) {
                    rotation_ = rotation;
                    Q_EMIT rotationChanged();
                }
                g_free(orientation);
            }
            if (tags)
                gst_tag_list_unref(tags);
            break;
        }
        default:
            break;
        }
        gst_message_unref(message);
    }
    gst_object_unref(bus);

    gint64 value = 0;
    if (duration_ <= 0 && gst_element_query_duration(pipeline_, GST_FORMAT_TIME, &value) && value > 0) {
        duration_ = value / 1e9;
        Q_EMIT durationChanged();
    }
    if (!ended_ && gst_element_query_position(pipeline_, GST_FORMAT_TIME, &value) && value >= 0) {
        const qreal position = value / 1e9;
        if (std::abs(position - position_) > 0.001) {
            position_ = position;
            Q_EMIT positionChanged();
        }
    }
}

void VideoPlayer::play()
{
    if (!pipeline_ || playing_)
        return;
    if (ended_) {
        ended_ = false;
        gst_element_seek_simple(pipeline_, GST_FORMAT_TIME,
                                GstSeekFlags(GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE), 0);
        position_ = 0;
        Q_EMIT positionChanged();
    }
    gst_element_set_state(pipeline_, GST_STATE_PLAYING);
    playing_ = true;
    Q_EMIT playingChanged();
}

void VideoPlayer::pause()
{
    if (!pipeline_ || !playing_)
        return;
    gst_element_set_state(pipeline_, GST_STATE_PAUSED);
    playing_ = false;
    Q_EMIT playingChanged();
}

void VideoPlayer::seek(qreal seconds, bool exact)
{
    if (!pipeline_)
        return;
    seconds = std::clamp<qreal>(seconds, 0, duration_ > 0 ? duration_ : seconds);
    ended_ = false;
    const auto flags = GstSeekFlags(GST_SEEK_FLAG_FLUSH |
        (exact ? GST_SEEK_FLAG_ACCURATE : GST_SEEK_FLAG_KEY_UNIT | GST_SEEK_FLAG_SNAP_NEAREST));
    gst_element_seek_simple(pipeline_, GST_FORMAT_TIME, flags, gint64(seconds * 1e9));
    position_ = seconds;
    Q_EMIT positionChanged();
}

#else

void VideoPlayer::open()
{
    setError(QStringLiteral("Playing videos needs GStreamer"));
}
void VideoPlayer::close() {}
void VideoPlayer::publish(GstSample *) {}
void VideoPlayer::release(const CameraFrame &) {}
void VideoPlayer::poll() {}
void VideoPlayer::play() {}
void VideoPlayer::pause() {}
void VideoPlayer::seek(qreal, bool) {}

#endif
