// SPDX-License-Identifier: MIT
// Private lab preview transport. The native viewfinder leases at most four
// fence-ready HAL buffers; a RELEASE is required before reusing their pixels.
#pragma once
#include "stockbridge.h"
#include <linux/dma-buf.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>

class ApsPreviewSocket {
    int fd_ = -1;
    std::set<int64_t> leased_, sent_;
public:
    ~ApsPreviewSocket() { if (fd_ >= 0) close(fd_); }
    bool connected() const { return fd_ >= 0; }
    bool leased(int64_t buffer) const { return leased_.count(buffer) != 0; }
    bool connectTo(const char *path, int width, int height, int stride, int uvOffset, size_t buffers) {
        if (!path || !*path) return true;
        if (!buffers || buffers > 1024) return false;
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        if (strlen(path) >= sizeof(address.sun_path)) return false;
        strcpy(address.sun_path, path);
        fd_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        if (fd_ < 0 || connect(fd_, reinterpret_cast<sockaddr *>(&address), sizeof(address))) return false;
        if (fcntl(fd_, F_SETFL, O_NONBLOCK)) return false;
        ocam_msg msg{};
        msg.type = OCAM_OPENED; msg.version = OCAM_VERSION;
        msg.i[0] = width; msg.i[1] = height; msg.i[2] = stride;
        msg.i[3] = uvOffset; msg.i[4] = 0x3132564e; // NV21, independently checked below.
        msg.i[5] = buffers; // Session's fixed pool, including HAL-managed headroom.
        return send(fd_, &msg, sizeof(msg), MSG_NOSIGNAL) == sizeof(msg);
    }
    bool released(std::vector<int64_t> *out) {
        if (fd_ < 0) return true;
        for (int i = 0; i < 16; ++i) {
            ocam_msg msg{};
            const ssize_t n = recv(fd_, &msg, sizeof(msg), MSG_DONTWAIT | MSG_TRUNC);
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return true;
            if (n != sizeof(msg) || msg.version != OCAM_VERSION || msg.type != OCAM_RELEASE ||
                msg.i[1] != OCAM_STREAM_VIEWFINDER || leased_.erase(msg.i[0]) != 1) return false;
            out->push_back(msg.i[0]);
        }
        return true;
    }
    // ZOOM: the zoom ratio the frame was taken at (0: unknown).
    bool publish(int64_t buffer, int sequence, int64_t stamp, int imageFd, bool *held, float zoom = 0) {
        *held = false;
        if (fd_ < 0 || leased_.size() >= 4) return true; // Drop new frames while the consumer is busy.
        if (leased_.count(buffer)) return false;
        ocam_msg msg{};
        msg.type = OCAM_FRAME; msg.version = OCAM_VERSION;
        msg.i[0] = buffer; msg.i[1] = !sent_.count(buffer);
        msg.i[2] = sequence; msg.i[3] = OCAM_STREAM_VIEWFINDER; msg.t = stamp; msg.f[0] = zoom;
        iovec iov{&msg, sizeof(msg)};
        char control[CMSG_SPACE(sizeof(int))]{};
        msghdr header{}; header.msg_iov = &iov; header.msg_iovlen = 1;
        if (msg.i[1]) {
            header.msg_control = control; header.msg_controllen = sizeof(control);
            auto *cmsg = CMSG_FIRSTHDR(&header);
            cmsg->cmsg_level = SOL_SOCKET; cmsg->cmsg_type = SCM_RIGHTS;
            cmsg->cmsg_len = CMSG_LEN(sizeof(int));
            memcpy(CMSG_DATA(cmsg), &imageFd, sizeof(int));
        }
        const ssize_t n = sendmsg(fd_, &header, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return true;
        if (n != sizeof(msg)) return false;
        leased_.insert(buffer); sent_.insert(buffer); *held = true;
        return true;
    }
};

// Prove that the exported dma-buf layout matches mapper-produced I420 pixels
// before exposing it to the native renderer. Do not infer private handle fields:
// the chroma offset is the mapper's, checked here against the dma-buf itself.
static bool verifyPreviewLayout(int fd, int width, int height, int stride, int uvOffset, const std::string &i420Path)
{
    std::ifstream input(i420Path, std::ios::binary);
    std::vector<uint8_t> pixels((std::istreambuf_iterator<char>(input)), {});
    if (width < 2 || height < 2 || width % 2 || height % 2 || width > 4096 || height > 4096 ||
        pixels.size() != size_t(width) * height * 3 / 2 || stride < width || stride > 8192 ||
        uvOffset < stride * height || uvOffset > stride * (height + 256)) return false;
    const int cw = width / 2, ch = height / 2;
    const size_t luma = size_t(width) * height, quarter = size_t(cw) * ch;
    const size_t length = uvOffset + size_t(stride) * ch;
    if (lseek(fd, 0, SEEK_END) < static_cast<off_t>(length)) return false;
    auto *map = static_cast<const uint8_t *>(mmap(nullptr, length, PROT_READ, MAP_SHARED, fd, 0));
    if (map == MAP_FAILED) return false;
    dma_buf_sync sync{DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ};
    bool ok = ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync) == 0;
    for (int y = 0; ok && y < height; ++y)
        ok = !memcmp(map + size_t(y) * stride, pixels.data() + size_t(y) * width, width);
    for (int y = 0; ok && y < ch; ++y) for (int x = 0; ok && x < cw; ++x)
        ok = map[uvOffset + size_t(y) * stride + 2 * x] == pixels[luma + quarter + size_t(y) * cw + x] &&
             map[uvOffset + size_t(y) * stride + 2 * x + 1] == pixels[luma + size_t(y) * cw + x];
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    if (ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync)) ok = false;
    munmap(const_cast<uint8_t *>(map), length);
    return ok;
}
