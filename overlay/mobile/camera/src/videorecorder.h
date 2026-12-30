#pragma once

#include <QByteArray>
#include <QMutex>
#include <functional>
#include <QSize>
#include <QString>

#include <vector>

typedef struct _GstElement GstElement;

// Records the camera's processed frames (32-bit RGB, as the viewfinder gets
// them, or two-plane YUV from a camera's own video stream) and the
// microphone into a video file, through GStreamer. The best
// encoder installed wins: hardware H.264 (v4l2h264enc) or x264, both into
// MP4, else Theora into Ogg. Sound is Opus, from PipeWire where it can.
class VideoRecorder
{
public:
    ~VideoRecorder();

    // Whether any video encoder is installed; whether HEVC is (hardware).
    static bool available();
    static bool hevcAvailable();
    // A short silent clip (a live photo's) from frames in memory: NV12 of
    // size, each taken at ns (any clock), turned rotation degrees clockwise
    // to show upright; H.264 in MP4 into *mp4. Runs off the GUI thread.
    struct ClipFrame {
        QByteArray nv12;
        qint64 ns = 0;
    };
    static bool encodeClip(const std::vector<ClipFrame> &frames, QSize size, int rotation, QByteArray *mp4,
                           QString *error);
    // HEVC instead of H.264 for the next start(), where it is installed.
    void setHevc(bool on) { hevc_ = on; }
    // Time-lapse for the next start(): speed times faster than life (stock's
    // 15 to 1920), keeping a frame every speed / 30 seconds to play at 30
    // fps, silent; 0 records as it comes.
    void setTimeLapse(int speed) { lapse_ = speed > 1 ? speed : 0; }
    // Time-lapse frames already chosen by the caller (one a stretch, as a
    // hyperlapse picks them): all kept, at 30 fps.
    void setSelected(bool on) { selected_ = on; }

    // Opens folder/VID_<time>.<ext> for frames of size and DRM fourcc;
    // rotation (degrees clockwise to turn upright) is stored in an MP4.
    // Two-plane YUV (NV12, NV21) has its chroma at uvOffset, same stride;
    // fps (0: not fixed, about 30) sets the H.264 level and bitrate.
    // kQ08C (Qualcomm's compressed NV12) goes to a hardware encoder only,
    // as dma-bufs (pushDmabufFrames()).
    // Slow motion: playFps below fps stretches time to play back at
    // playFps (240 frames captured in a second play for 8 at 30), silent.
    bool start(const QString &folder, QSize size, quint32 fourcc, int rotation,
               QString *error, quint32 uvOffset = 0, int fps = 0, bool dmabuf = false,
               int playFps = 0);
    // Camera thread: one frame, taken at capturedNs (CLOCK_MONOTONIC).
    // Dropped, never waited for, if the encoder is behind.
    void push(const uchar *data, quint32 stride, qint64 capturedNs);
    // Started with dmabuf and a hardware encoder that imports dma-bufs:
    // frames go to it as they are, NV12 at the start()'s uvOffset, no copy.
    bool zeroCopy() const { return zeroCopy_; }
    // Camera thread: one frame as a dma-buf (fd is duplicated); done() runs
    // on a GStreamer thread once the frame is encoded or dropped, and is
    // not called if this returns false.
    bool pushDmabuf(int fd, size_t length, quint32 stride, qint64 capturedNs,
                    std::function<void()> done);
    // As pushDmabuf(), for count frames one after another in the dma-buf,
    // each in a slot of slotBytes from offset 0 (a compressed slow-motion
    // batch), the first taken at capturedNs and each intervalNs after the
    // one before; done() once the encoder is through with all of them.
    bool pushDmabufFrames(int fd, size_t slotBytes, int count, qint64 intervalNs,
                          qint64 capturedNs, std::function<void()> done);
    // V4L2's 'Q08C': Qualcomm's compressed (UBWC) NV12, DRM's NV12 with the
    // QCOM_COMPRESSED modifier.
    static constexpr quint32 kQ08C = 0x43383051;
    // Ends the file and waits for it to be written; returns its path, or an
    // empty string on failure.
    QString stop(QString *error);
    bool running() const { return pipeline_ != nullptr; }

private:
    QMutex lock_;	// push() on the camera thread against stop()
    GstElement *pipeline_ = nullptr;
    GstElement *source_ = nullptr;
    QSize size_;
    bool yuv_ = false;
    bool compressed_ = false;	// kQ08C
    quint32 uvOffset_ = 0;
    QString path_;
    quint64 lastPts_ = 0;
    bool zeroCopy_ = false;
    bool hevc_ = false;
    int stretch_ = 1;		// slow motion: capture time to playing time
    qint64 firstNs_ = -1;	// slow motion: the first frame's capture time
    int lapse_ = 0;		// time-lapse: the speed
    qint64 nextNs_ = -1;	// time-lapse: when the next frame to keep is due
    quint64 kept_ = 0;		// time-lapse: frames kept
    bool keep(qint64 capturedNs);
    bool selected_ = false;
    quint64 stamp(qint64 capturedNs);
};
