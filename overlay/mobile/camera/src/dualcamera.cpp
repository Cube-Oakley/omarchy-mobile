#include "dualcamera.h"
#include "stockbridge.h"

#include <QDeadlineTimer>
#include <QFileInfo>
#include <QSocketNotifier>

#include <cerrno>
#include <cstring>

#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace {

bool receive(int socket, ocam_msg *msg, int *fd, int flags)
{
    char control[CMSG_SPACE(sizeof(int))];
    iovec iov = { msg, sizeof(*msg) };
    msghdr header = {};
    header.msg_iov = &iov;
    header.msg_iovlen = 1;
    header.msg_control = control;
    header.msg_controllen = sizeof(control);
    *fd = -1;
    if (recvmsg(socket, &header, flags | MSG_CMSG_CLOEXEC) != ssize_t(sizeof(*msg)))
        return false;
    for (cmsghdr *cmsg = CMSG_FIRSTHDR(&header); cmsg; cmsg = CMSG_NXTHDR(&header, cmsg))
        if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS)
            std::memcpy(fd, CMSG_DATA(cmsg), sizeof(int));
    return true;
}

} // namespace

DualCamera::DualCamera(FrameQueue *frames, QObject *parent)
    : QObject(parent), frames_(frames)
{
}

DualCamera::~DualCamera()
{
    stop();
}

// Beside the first camera's socket (OMARCHY_CAMERA_DUAL_BRIDGE says
// otherwise)
QString DualCamera::socketPath()
{
    const QByteArray path = qgetenv("OMARCHY_CAMERA_DUAL_BRIDGE");
    return path.isEmpty() ? QStringLiteral("/run/cam-hal/" OCAM_DUAL_SOCKET_NAME)
                          : QString::fromLocal8Bit(path);
}

bool DualCamera::available()
{
    const QFileInfo info(socketPath());
    return info.exists() && !info.isFile() && !info.isDir();
}

bool DualCamera::send(int type, std::initializer_list<int> ints)
{
    if (socket_ < 0)
        return false;
    ocam_msg msg = {};
    msg.type = uint32_t(type);
    msg.version = OCAM_VERSION;
    int n = 0;
    for (int value : ints)
        msg.i[n++] = value;
    return ::send(socket_, &msg, sizeof(msg), MSG_NOSIGNAL) == ssize_t(sizeof(msg));
}

bool DualCamera::start(int bridgeIndex, QSize size)
{
    stop();
    const QByteArray path = socketPath().toLocal8Bit();
    sockaddr_un address = {};
    address.sun_family = AF_UNIX;
    std::snprintf(address.sun_path, sizeof(address.sun_path), "%s", path.constData());
    socket_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (socket_ < 0 || ::connect(socket_, reinterpret_cast<sockaddr *>(&address), sizeof(address))) {
        stop();
        return false;
    }
    notifier_ = new QSocketNotifier(socket_, QSocketNotifier::Read, this);
    connect(notifier_, &QSocketNotifier::activated, this, &DualCamera::readMessages);
    if (!send(OCAM_FLASH, { OCAM_FLASH_OFF }) ||
        !send(OCAM_OPEN, { bridgeIndex, size.width(), size.height(), 0, 0, 0, 0, 0 })) {
        stop();
        return false;
    }
    return true;
}

void DualCamera::stop()
{
    // The camera released before anything opens another (an open while the
    // HAL still closes this one timed out in OPLUS's layer and aborted the
    // provider): CLOSE with a cookie, and its CLOSED waited for a while.
    if (socket_ >= 0 && streaming_ && send(OCAM_CLOSE, { 1 })) {
        QDeadlineTimer deadline(3000);
        while (!deadline.hasExpired()) {
            pollfd ready = { socket_, POLLIN, 0 };
            if (poll(&ready, 1, int(std::max<qint64>(1, deadline.remainingTime()))) <= 0)
                break;
            ocam_msg msg;
            int fd;
            if (!receive(socket_, &msg, &fd, 0))
                break;
            if (fd >= 0)
                ::close(fd);
            if ((msg.type == OCAM_CLOSED || msg.type == OCAM_ERROR) && msg.i[0] == 1)
                break;
        }
    } else if (socket_ >= 0) {
        send(OCAM_CLOSE);
    }
    delete notifier_;
    notifier_ = nullptr;
    if (socket_ >= 0)
        ::close(socket_);
    socket_ = -1;
    if (streaming_) {
        streaming_ = false;
        frames_->clear();
    }
    forget();
}

void DualCamera::forget()
{
    for (const auto &[buffer, map] : maps_)
        munmap(map.first, map.second);
    maps_.clear();
    for (const auto &[buffer, fd] : fds_)
        ::close(fd);
    fds_.clear();
}

void DualCamera::requeue(const CameraFrame &frame)
{
    if (frame.generation == generation_ && streaming_ && frame.buffer >= 0)
        send(OCAM_RELEASE, { frame.buffer, OCAM_STREAM_VIEWFINDER });
}

bool DualCamera::capture(int orientation)
{
    return streaming_ && send(OCAM_CAPTURE, { orientation });
}

bool DualCamera::latest(Picture *picture)
{
    const std::optional<CameraFrame> frame = frames_->peek();
    if (!streaming_ || !frame || frame->generation != generation_)
        return false;
    auto map = maps_.find(frame->buffer);
    if (map == maps_.end()) {
        void *data = mmap(nullptr, frame->length, PROT_READ, MAP_SHARED, frame->fd, 0);
        if (data == MAP_FAILED)
            return false;
        map = maps_.emplace(frame->buffer, std::make_pair(data, size_t(frame->length))).first;
    }
    picture->data = static_cast<const uchar *>(map->second.first);
    picture->fd = frame->fd;
    picture->size = frame->size;
    picture->stride = frame->stride;
    picture->uvOffset = frame->uvOffset;
    picture->fourcc = frame->fourcc;
    return true;
}

void DualCamera::readMessages()
{
    while (socket_ >= 0) {
        ocam_msg msg;
        int fd;
        if (!receive(socket_, &msg, &fd, MSG_DONTWAIT)) {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return;
            stop();
            Q_EMIT failed(QStringLiteral("The second camera went away"));
            return;
        }
        handle(msg, fd);
    }
}

void DualCamera::handle(const ocam_msg &msg, int fd)
{
    switch (msg.type) {
    case OCAM_OPENED:
        frames_->clear();
        forget();
        ++generation_;
        size_ = QSize(msg.i[0], msg.i[1]);
        stride_ = quint32(msg.i[2]);
        uvOffset_ = quint32(msg.i[3]);
        fourcc_ = quint32(msg.i[4]);
        streaming_ = true;
        Q_EMIT opened(size_);
        break;
    case OCAM_FRAME: {
        if (msg.i[3] != OCAM_STREAM_VIEWFINDER)
            break;
        if (fd >= 0) {
            auto it = fds_.find(msg.i[0]);
            if (it != fds_.end())
                ::close(it->second);
            if (auto map = maps_.find(msg.i[0]); map != maps_.end()) {
                munmap(map->second.first, map->second.second);
                maps_.erase(map);
            }
            fds_[msg.i[0]] = fd;
            fd = -1;
        }
        auto it = fds_.find(msg.i[0]);
        if (!streaming_ || it == fds_.end()) {
            send(OCAM_RELEASE, { msg.i[0], OCAM_STREAM_VIEWFINDER });
            break;
        }
        CameraFrame frame;
        frame.generation = generation_;
        frame.fd = it->second;
        frame.length = uvOffset_ + stride_ * quint32(size_.height()) / 2;
        frame.size = size_;
        frame.stride = stride_;
        frame.fourcc = fourcc_;
        frame.uvOffset = uvOffset_;
        frame.buffer = msg.i[0];
        frame.sequence = quint64(msg.i[2]);
        frames_->publish(frame);
        Q_EMIT frameReady();
        break;
    }
    case OCAM_PHOTO: {
        QByteArray jpeg(msg.i[0], Qt::Uninitialized);
        if (fd >= 0 && msg.i[0] > 0 && pread(fd, jpeg.data(), size_t(jpeg.size()), 0) == jpeg.size())
            Q_EMIT photoReady(jpeg);
        else
            Q_EMIT failed(QStringLiteral("The second camera's photo could not be read"));
        break;
    }
    case OCAM_ERROR:
        Q_EMIT failed(QString::fromUtf8(msg.text, int(strnlen(msg.text, sizeof(msg.text)))));
        break;
    default:
        break;
    }
    if (fd >= 0)
        ::close(fd);
}
