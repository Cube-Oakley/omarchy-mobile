// SPDX-License-Identifier: MIT
#pragma once
#include "aps-capture-transfer.h"
#include <sys/socket.h>
#include <sys/un.h>

// Lives only while the collector owns every captured buffer. The caller's
// existing checked APS input-release barrier precedes pool reuse and destruction.
class ApsCaptureServer {
    struct Entry { ApsCaptureRequest request; AHardwareBuffer *buffer; uint64_t id; bool sent = false; };
    std::vector<Entry> entries_;
    int socket_ = -1;
    std::string path_, report_ = "frame\texposure\ttimestamp\tbuffer_id\n";
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<size_t> sent_{0};
    bool ok_ = true, bound_ = false;
    decltype(&AHardwareBuffer_release) release_ = nullptr;
    decltype(&AHardwareBuffer_sendHandleToUnixSocket) send_ = nullptr;
    decltype(&AHardwareBuffer_describe) describe_ = nullptr;
    void serve() {
        while (!stop_) {
            pollfd event{socket_, POLLIN, 0};
            int ready = poll(&event, 1, 50);
            if (ready < 0 && errno == EINTR) continue;
            if (ready < 0 || (event.revents & (POLLERR | POLLNVAL))) { ok_ = false; return; }
            if (!ready) continue;
            int fd = accept4(socket_, nullptr, nullptr, SOCK_CLOEXEC);
            if (fd < 0) { ok_ = false; return; }
            timeval timeout{2, 0};
            if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
                setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout))) {
                close(fd); ok_ = false; return;
            }
            ucred peer{}; socklen_t size = sizeof(peer);
            ApsCaptureRequest request{};
            bool valid = !getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) &&
                size == sizeof(peer) && peer.uid == getuid() &&
                recv(fd, &request, sizeof(request), MSG_WAITALL) == sizeof(request) &&
                request.version == 1 && !request.reserved;
            auto entry = std::find_if(entries_.begin(), entries_.end(), [&](const Entry &e) {
                return e.request.frame == request.frame && e.request.exposure == request.exposure &&
                    e.request.timestamp == request.timestamp;
            });
            valid = valid && entry != entries_.end() && !entry->sent;
            if (valid) {
                AHardwareBuffer_Desc desc{}; describe_(entry->buffer, &desc);
                ApsCaptureReply reply{entry->id, desc.width, desc.height, desc.format, 0};
                valid = send(fd, &reply, sizeof(reply), MSG_NOSIGNAL) == sizeof(reply) && !send_(entry->buffer, fd);
                if (valid) {
                    entry->sent = true;
                    ++sent_;
                    report_ += std::to_string(request.frame) + "\t" + std::to_string(request.exposure) + "\t" +
                        std::to_string(request.timestamp) + "\t" + std::to_string(entry->id) + "\n";
                }
            }
            close(fd);
            if (!valid) { ok_ = false; return; }
        }
    }
public:
    bool add(const NativeHandle &handle, const AHardwareBuffer_Desc &desc, int frame, int exposure, int64_t timestamp) {
        if (thread_.joinable() || entries_.size() >= 16 || handle.fds.empty() || handle.fds.size() > 64 || handle.ints.size() > 1024) return false;
        void *lib = dlopen("libnativewindow.so", RTLD_NOW);
        if (!lib) return false;
        auto import = reinterpret_cast<ApsImportBuffer>(dlsym(lib, "AHardwareBuffer_createFromHandle"));
        auto id = reinterpret_cast<decltype(&AHardwareBuffer_getId)>(dlsym(lib, "AHardwareBuffer_getId"));
        release_ = reinterpret_cast<decltype(release_)>(dlsym(lib, "AHardwareBuffer_release"));
        send_ = reinterpret_cast<decltype(send_)>(dlsym(lib, "AHardwareBuffer_sendHandleToUnixSocket"));
        describe_ = reinterpret_cast<decltype(describe_)>(dlsym(lib, "AHardwareBuffer_describe"));
        if (!import || !id || !release_ || !send_ || !describe_) return false;
        auto *native = static_cast<native_handle_t *>(calloc(1, sizeof(native_handle_t) + (handle.fds.size() + handle.ints.size()) * sizeof(int)));
        if (!native) return false;
        native->version = sizeof(native_handle_t); native->numFds = handle.fds.size(); native->numInts = handle.ints.size();
        for (size_t i = 0; i < handle.fds.size(); ++i) native->data[i] = handle.fds[i].get();
        std::copy(handle.ints.begin(), handle.ints.end(), native->data + handle.fds.size());
        AHardwareBuffer *buffer = nullptr;
        int rc = import(&desc, native, kCloneNativeHandle, &buffer); free(native);
        if (rc || !buffer) return false;
        uint64_t identity = 0;
        if (id(buffer, &identity)) { release_(buffer); return false; }
        entries_.push_back({{1, static_cast<uint32_t>(frame), static_cast<uint32_t>(exposure), 0, timestamp}, buffer, identity});
        return true;
    }
    bool start(const std::string &dir) {
        if (entries_.empty() || socket_ >= 0) return false;
        sockaddr_un address{}; address.sun_family = AF_UNIX;
        path_ = dir + "/capture.sock";
        if (path_.size() >= sizeof(address.sun_path)) return false;
        memcpy(address.sun_path, path_.c_str(), path_.size() + 1);
        socket_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (socket_ < 0 || bind(socket_, reinterpret_cast<sockaddr *>(&address), sizeof(address))) return false;
        bound_ = true;
        if (chmod(path_.c_str(), 0600) || listen(socket_, 1)) return false;
        thread_ = std::thread([this] { serve(); });
        return true;
    }
    bool finish(const std::string &dir) {
        // With background processing the worker fetches a shot's inputs when
        // its RAW handoff appears, which can trail the next shutter a little.
        for (int i = 0; i < 300 && ok_ && thread_.joinable() && sent_ < entries_.size(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        stop_ = true;
        if (thread_.joinable()) thread_.join();
        return ok_ && std::all_of(entries_.begin(), entries_.end(), [](const Entry &e) { return e.sent; }) &&
            writeNew(dir + "/shared-buffer-transfer.tsv", report_.data(), report_.size());
    }
    ~ApsCaptureServer() {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
        if (socket_ >= 0) close(socket_);
        if (bound_) unlink(path_.c_str());
        for (auto &entry : entries_) release_(entry.buffer);
    }
};
