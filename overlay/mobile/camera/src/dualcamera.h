#pragma once

#include "framequeue.h"

#include <QByteArray>
#include <QObject>
#include <QSize>
#include <QString>

#include <map>

class QSocketNotifier;
struct ocam_msg;

// Dual view's second camera (the front beside the back): the camera
// bridge's second socket (OCAM_DUAL_SOCKET_NAME), which runs a camera at
// once with the first where the HAL pairs them. Its viewfinder's frames go
// to a queue of their own (a second Viewfinder shows them), its photos come
// as JPEGs. Lives on the camera thread, as StockCamera does.
class DualCamera : public QObject
{
    Q_OBJECT

public:
    explicit DualCamera(FrameQueue *frames, QObject *parent = nullptr);
    ~DualCamera() override;

    static QString socketPath();
    static bool available();

    // Opens the bridge's camera bridgeIndex with a viewfinder of size.
    bool start(int bridgeIndex, QSize size);
    void stop();
    bool running() const { return socket_ >= 0; }
    void requeue(const CameraFrame &frame);
    // A photo, turned by orientation (degrees clockwise) as the bridge does.
    bool capture(int orientation);

    // The newest frame's pixels, mapped (two-plane YUV, its chroma at
    // uvOffset, the same stride), for a reader on this thread that brackets
    // the read with the dma-buf's sync (fd); false while there is none.
    struct Picture {
        const uchar *data = nullptr;
        int fd = -1;
        QSize size;
        quint32 stride = 0, uvOffset = 0, fourcc = 0;
    };
    bool latest(Picture *picture);

Q_SIGNALS:
    void opened(QSize size);
    void frameReady();
    void photoReady(const QByteArray &jpeg);
    void failed(const QString &message);

private:
    bool send(int type, std::initializer_list<int> ints = {});
    void readMessages();
    void handle(const ocam_msg &msg, int fd);
    void forget();

    FrameQueue *frames_;
    int socket_ = -1;
    QSocketNotifier *notifier_ = nullptr;
    bool streaming_ = false;
    quint64 generation_ = 0;
    QSize size_;
    quint32 stride_ = 0, uvOffset_ = 0, fourcc_ = 0;
    std::map<int, int> fds_;	// the bridge's buffer number -> our dma-buf
    std::map<int, std::pair<void *, size_t>> maps_;	// by buffer number
};
