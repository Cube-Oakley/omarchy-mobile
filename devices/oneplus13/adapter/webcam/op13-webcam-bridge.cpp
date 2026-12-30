// OnePlus 13 webcam bridge: the phone's stock camera stack as a plain V4L2
// webcam for apps that only know webcams, such as the browser (getUserMedia:
// video calls, Snapchat) and Waydroid's external camera HAL. The Pixel's
// bridge (overlay/mobile/camera-bridge) does the same from libcamera; here
// the frames come from cam-bridge, the stock HAL's service that Omarchy
// Camera uses (protocol: overlay/mobile/camera/src/stockbridge.h).
//
//   op13-webcam-bridge DEVICE front|back [SOCKET]
//
// DEVICE is a v4l2loopback node. The bridge sets its format (YUYV, 720x1280
// portrait, 30 fps) and writes one black frame, so apps see a webcam that is
// ready. The camera stays off until an app starts capturing: v4l2loopback
// tells the writer when the number of capturing readers changes (its
// client-usage event). Then the bridge connects to cam-bridge (one client at
// a time: while Omarchy Camera has it, the webcam stays black and the bridge
// retries), opens the camera's 1280x720 viewfinder, and turns each NV21 frame
// upright into YUYV. When the last reader stops, it closes the camera.
//
// Frames are never stored: they go from the camera's buffers to the
// loopback device and nowhere else.

#include "stockbridge.h"

#include <linux/dma-buf.h>
#include <linux/videodev2.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

// v4l2loopback.c: the number of capturing readers changed (0 or 1).
constexpr unsigned kClientUsageEvent = V4L2_EVENT_PRIVATE_START + 0x08E00000 + 1;
struct ClientUsage { __u32 count; };

constexpr unsigned kWidth = 720, kHeight = 1280;	// upright, as the phone is held
constexpr int kSensorWidth = 1280, kSensorHeight = 720;
constexpr unsigned kFps = 30;
constexpr uint32_t kNV21 = 0x3132564e;
constexpr int kRetryMs = 2000;

int64_t nowMs()
{
	timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return int64_t(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

class Bridge {
public:
	Bridge(int out, bool front, std::string socketPath)
		: out_(out), front_(front), socketPath_(std::move(socketPath)), frame_(kWidth * kHeight * 2) {}

	bool setUp()
	{
		v4l2_format format = {};
		format.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
		format.fmt.pix.width = kWidth;
		format.fmt.pix.height = kHeight;
		format.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
		format.fmt.pix.field = V4L2_FIELD_NONE;
		format.fmt.pix.bytesperline = kWidth * 2;
		format.fmt.pix.sizeimage = kWidth * kHeight * 2;
		format.fmt.pix.colorspace = V4L2_COLORSPACE_SMPTE170M;
		if (ioctl(out_, VIDIOC_S_FMT, &format) < 0) {
			perror("VIDIOC_S_FMT");
			return false;
		}
		v4l2_streamparm parm = {};
		parm.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
		parm.parm.output.timeperframe = { 1, kFps };
		ioctl(out_, VIDIOC_S_PARM, &parm);
		black();
		v4l2_event_subscription sub = {};
		sub.type = kClientUsageEvent;
		sub.flags = V4L2_EVENT_SUB_FL_SEND_INITIAL;
		if (ioctl(out_, VIDIOC_SUBSCRIBE_EVENT, &sub) < 0) {
			perror("VIDIOC_SUBSCRIBE_EVENT (v4l2loopback 0.13 or later)");
			return false;
		}
		return true;
	}

	// Readers started or stopped capturing.
	void readers(unsigned count)
	{
		wanted_ = count > 0;
		if (wanted_ && socket_ < 0)
			start();
		else if (!wanted_ && socket_ >= 0)
			stop();
	}

	int socket() const { return socket_; }

	// Poll timeout: a retry is due while an app waits for a busy camera.
	int timeout() const
	{
		if (!wanted_ || socket_ >= 0)
			return -1;
		return int(std::max<int64_t>(0, retryAt_ - nowMs()));
	}

	void tick()
	{
		if (wanted_ && socket_ < 0 && nowMs() >= retryAt_)
			start();
	}

	// cam-bridge's messages: the camera list, the stream's layout, frames.
	void receive()
	{
		for (;;) {
			ocam_msg msg;
			int fd = -1;
			const int got = read(&msg, &fd);
			if (got == 0)
				return;
			if (got < 0) {
				lost("the camera service went away");
				return;
			}
			handle(msg, fd);
			if (socket_ < 0)
				return;
		}
	}

	void stop()
	{
		if (socket_ < 0)
			return;
		send(OCAM_CLOSE);
		disconnect();
		black();
		fprintf(stderr, "camera off\n");
	}

private:
	void black()
	{
		for (size_t i = 0; i < frame_.size(); i += 2) {
			frame_[i] = 16;
			frame_[i + 1] = 128;
		}
		if (write(out_, frame_.data(), frame_.size()) < 0 && errno != EAGAIN)
			perror("write");
	}

	void start()
	{
		retryAt_ = nowMs() + kRetryMs;
		sockaddr_un address = {};
		address.sun_family = AF_UNIX;
		if (socketPath_.size() >= sizeof(address.sun_path))
			return;
		std::strcpy(address.sun_path, socketPath_.c_str());
		socket_ = ::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
		if (socket_ < 0 || connect(socket_, reinterpret_cast<sockaddr *>(&address), sizeof(address)) ||
		    !send(OCAM_LIST)) {
			// No camera service (yet), or it has no room: try again.
			disconnect();
			return;
		}
		index_ = -1;
		logicalBack_ = false;
		fprintf(stderr, "connected; asking for the %s camera\n", front_ ? "front" : "back");
	}

	void disconnect()
	{
		for (const auto &[id, map] : maps_)
			munmap(map.first, map.second);
		maps_.clear();
		for (const auto &[id, fd] : fds_)
			close(fd);
		fds_.clear();
		if (socket_ >= 0)
			close(socket_);
		socket_ = -1;
		opened_ = false;
	}

	void lost(const char *why)
	{
		fprintf(stderr, "%s\n", why);
		disconnect();
		black();
		retryAt_ = nowMs() + kRetryMs;
	}

	bool send(uint32_t type, std::initializer_list<int32_t> values = {})
	{
		ocam_msg msg = {};
		msg.type = type;
		msg.version = OCAM_VERSION;
		size_t i = 0;
		for (int32_t value : values)
			if (i < 8)
				msg.i[i++] = value;
		return ::send(socket_, &msg, sizeof(msg), MSG_NOSIGNAL) == sizeof(msg);
	}

	// 1: a message, 0: none waiting, -1: the connection is gone.
	int read(ocam_msg *msg, int *fd)
	{
		iovec iov = { msg, sizeof(*msg) };
		char control[CMSG_SPACE(sizeof(int))] = {};
		msghdr header = {};
		header.msg_iov = &iov;
		header.msg_iovlen = 1;
		header.msg_control = control;
		header.msg_controllen = sizeof(control);
		const ssize_t got = recvmsg(socket_, &header, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
		if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			return 0;
		for (cmsghdr *c = CMSG_FIRSTHDR(&header); c; c = CMSG_NXTHDR(&header, c))
			if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS)
				std::memcpy(fd, CMSG_DATA(c), sizeof(int));
		if (got != sizeof(*msg) || msg->version != OCAM_VERSION || (header.msg_flags & (MSG_TRUNC | MSG_CTRUNC))) {
			if (*fd >= 0)
				close(*fd);
			return -1;
		}
		return 1;
	}

	void handle(const ocam_msg &msg, int fd)
	{
		switch (msg.type) {
		case OCAM_CAMERA: {
			// The back camera: the logical one (all the back lenses) if
			// there is one, else the first; the front: the first.
			const bool front = msg.i[1] == 1, logical = msg.i[3] & OCAM_LOGICAL;
			if (front == front_ && (index_ < 0 || (!front && logical && !logicalBack_))) {
				index_ = msg.i[0];
				orientation_ = msg.i[2];
				logicalBack_ = !front && logical;
			}
			break;
		}
		case OCAM_LIST_END:
			if (index_ < 0) {
				lost(front_ ? "no front camera" : "no back camera");
				retryAt_ = nowMs() + 60 * 1000;
				break;
			}
			if (!send(OCAM_OPEN, { index_, kSensorWidth, kSensorHeight, 0 }))
				lost("the camera service went away");
			break;
		case OCAM_OPENED:
			for (const auto &[id, map] : maps_)
				munmap(map.first, map.second);
			maps_.clear();
			for (const auto &[id, buffer] : fds_)
				close(buffer);
			fds_.clear();
			width_ = msg.i[0];
			height_ = msg.i[1];
			stride_ = msg.i[2];
			uvOffset_ = msg.i[3];
			if (uint32_t(msg.i[4]) != kNV21 || width_ < 2 || height_ < 2 || stride_ < width_ ||
			    uvOffset_ < stride_ * height_) {
				lost("unexpected frame layout");
				break;
			}
			opened_ = true;
			fprintf(stderr, "camera on: %dx%d, turned %d degrees\n", width_, height_, orientation_);
			break;
		case OCAM_FRAME:
			if (fd >= 0) {
				auto it = fds_.find(msg.i[0]);
				if (it != fds_.end()) {
					auto map = maps_.find(msg.i[0]);
					if (map != maps_.end()) {
						munmap(map->second.first, map->second.second);
						maps_.erase(map);
					}
					close(it->second);
				}
				fds_[msg.i[0]] = fd;
				fd = -1;
			}
			if (msg.i[3] == OCAM_STREAM_VIEWFINDER && opened_)
				frame(msg.i[0]);
			send(OCAM_RELEASE, { msg.i[0], msg.i[3] });
			break;
		case OCAM_ERROR:
			fprintf(stderr, "camera: %.*s\n", int(sizeof(msg.text)), msg.text);
			break;
		default:
			break;
		}
		if (fd >= 0)
			close(fd);
	}

	void frame(int buffer)
	{
		auto fd = fds_.find(buffer);
		if (fd == fds_.end())
			return;
		auto it = maps_.find(buffer);
		if (it == maps_.end()) {
			const size_t length = size_t(uvOffset_) + size_t(stride_) * (height_ / 2);
			void *map = mmap(nullptr, length, PROT_READ, MAP_SHARED, fd->second, 0);
			if (map == MAP_FAILED)
				return;
			it = maps_.emplace(buffer, std::make_pair(map, length)).first;
		}
		dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
		ioctl(fd->second, DMA_BUF_IOCTL_SYNC, &sync);
		convert(static_cast<const uint8_t *>(it->second.first));
		sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
		ioctl(fd->second, DMA_BUF_IOCTL_SYNC, &sync);
		if (write(out_, frame_.data(), frame_.size()) < 0 && errno != EAGAIN)
			perror("write");
	}

	// NV21 from the camera to upright YUYV. The output is portrait; the
	// sensor's frame is landscape and turned clockwise by its orientation:
	// 90 or 270 degrees (others are turned by 90).
	void convert(const uint8_t *src)
	{
		const unsigned srcW = unsigned(width_), srcH = unsigned(height_);
		const uint8_t *chroma = src + uvOffset_;
		const bool cw270 = orientation_ == 270;
		for (unsigned y = 0; y < kHeight; y++) {
			uint8_t *dst = frame_.data() + size_t(y) * kWidth * 2;
			// Clockwise 90: out(x, y) = src(y, H-1-x); 270: src(W-1-y, x).
			const unsigned sx = std::min(cw270 ? srcW - 1 - std::min(y, srcW - 1) : y, srcW - 1);
			for (unsigned x = 0; x < kWidth; x += 2) {
				const unsigned sy0 = std::min(cw270 ? x : srcH - 1 - std::min(x, srcH - 1), srcH - 1);
				const unsigned sy1 = std::min(cw270 ? x + 1 : srcH - 1 - std::min(x + 1, srcH - 1), srcH - 1);
				const uint8_t *vu = chroma + size_t(sy0 / 2) * stride_ + (sx / 2) * 2;
				dst[0] = src[size_t(sy0) * stride_ + sx];
				dst[1] = vu[1];	// U (NV21 keeps V first)
				dst[2] = src[size_t(sy1) * stride_ + sx];
				dst[3] = vu[0];	// V
				dst += 4;
			}
		}
	}

	const int out_;
	const bool front_;
	const std::string socketPath_;
	std::vector<uint8_t> frame_;
	int socket_ = -1;
	bool wanted_ = false, opened_ = false, logicalBack_ = false;
	int64_t retryAt_ = 0;
	int index_ = -1, orientation_ = 90;
	int width_ = 0, height_ = 0, stride_ = 0, uvOffset_ = 0;
	std::map<int, int> fds_;					// buffer -> dma-buf
	std::map<int, std::pair<void *, size_t>> maps_;		// buffer -> mapping
};

} // namespace

int main(int argc, char **argv)
{
	if ((argc != 3 && argc != 4) || (strcmp(argv[2], "front") && strcmp(argv[2], "back"))) {
		fprintf(stderr, "usage: %s DEVICE front|back [SOCKET]\n", argv[0]);
		return 2;
	}
	const int out = open(argv[1], O_RDWR | O_CLOEXEC);
	if (out < 0) {
		perror(argv[1]);
		return 1;
	}
	sigset_t mask;
	sigemptyset(&mask);
	sigaddset(&mask, SIGTERM);
	sigaddset(&mask, SIGINT);
	sigprocmask(SIG_BLOCK, &mask, nullptr);
	const int signals = signalfd(-1, &mask, SFD_CLOEXEC);
	Bridge bridge(out, !strcmp(argv[2], "front"),
		      argc == 4 ? argv[3] : "/run/cam-hal/" OCAM_SOCKET_NAME);
	if (signals < 0 || !bridge.setUp())
		return 1;
	for (;;) {
		pollfd fds[] = { { out, POLLPRI, 0 }, { signals, POLLIN, 0 }, { bridge.socket(), POLLIN, 0 } };
		if (poll(fds, bridge.socket() >= 0 ? 3 : 2, bridge.timeout()) < 0) {
			if (errno == EINTR)
				continue;
			perror("poll");
			break;
		}
		if (fds[1].revents)
			break;
		if (fds[0].revents & POLLPRI) {
			// DQEVENT blocks once the queue is empty: stop at the last pending.
			v4l2_event event = {};
			do {
				if (ioctl(out, VIDIOC_DQEVENT, &event) < 0)
					break;
				if (event.type == kClientUsageEvent)
					bridge.readers(reinterpret_cast<const ClientUsage *>(&event.u)->count);
			} while (event.pending > 0);
		}
		if (bridge.socket() >= 0 && (fds[2].revents & (POLLIN | POLLHUP | POLLERR)))
			bridge.receive();
		bridge.tick();
	}
	bridge.stop();
	close(out);
	return 0;
}
