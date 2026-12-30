#pragma once

#include "framequeue.h"

#include <QMutex>
#include <QObject>
#include <QSize>
#include <QString>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include <array>
#include <atomic>
#include <unordered_map>

typedef struct _GstElement GstElement;
typedef struct _GstSample GstSample;

// Plays a video file (the camera's own, to look back at it) through
// GStreamer: the phone's hardware decoder where it has one, the sound to the
// default output. A Viewfinder with this as its player shows the pictures:
// a hardware decoder's dma-bufs as they are, other frames copied once into
// dma-buf memory the GPU reads. Paused at the start once the source is set,
// so the first picture shows.
class VideoPlayer : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)
    // Seconds; the duration is 0 until known.
    Q_PROPERTY(qreal position READ position NOTIFY positionChanged)
    Q_PROPERTY(qreal duration READ duration NOTIFY durationChanged)
    // Degrees clockwise to turn the picture upright (the file's orientation).
    Q_PROPERTY(int rotation READ rotation NOTIFY rotationChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)

public:
    explicit VideoPlayer(QObject *parent = nullptr);
    ~VideoPlayer() override;

    QString source() const { return source_; }
    void setSource(const QString &path);
    bool playing() const { return playing_; }
    qreal position() const { return position_; }
    qreal duration() const { return duration_; }
    int rotation() const { return rotation_; }
    QString error() const { return error_; }

    Q_INVOKABLE void play();
    Q_INVOKABLE void pause();
    // While dragging, to the nearest key frame (quick); else exactly.
    Q_INVOKABLE void seek(qreal seconds, bool exact = true);

    FrameQueue *frames() { return &frames_; }
    // GStreamer's streaming thread: the sample's picture to the queue (the
    // sample is taken over).
    void publish(GstSample *sample);

Q_SIGNALS:
    void frameReady();
    void sourceChanged();
    void playingChanged();
    void positionChanged();
    void durationChanged();
    void rotationChanged();
    void errorChanged();
    void ended();

private:
    void open();
    void close();
    void poll();
    void setError(const QString &error);
    void release(const CameraFrame &frame);

    // Dma-buf memory for frames that are not dma-bufs already.
    struct Copy {
        int fd = -1;
        size_t length = 0;
        bool busy = false;
    };

    QString source_;
    bool playing_ = false;
    bool ended_ = false;
    qreal position_ = 0, duration_ = 0;
    int rotation_ = 0;
    QString error_;
    GstElement *pipeline_ = nullptr;
    QTimer timer_;
    FrameQueue frames_;
    // Each file (and each change of picture size) is a generation of its
    // own, so the viewfinder forgets the buffers of the one before.
    std::atomic<quint64> generation_ = 0;
    QMutex lock_;
    // Frames out to the viewfinder: decoder samples by token, copies by slot.
    std::unordered_map<int, GstSample *> held_;
    int nextToken_ = 0;
    std::array<Copy, 5> copies_;
    QSize lastSize_;
};
