#pragma once

#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cstdint>

// The GPU held powered and out of inter-frame power collapse while a slow
// motion session runs (msm's sysprof 1 on the render node, as long as the
// file stays open; it needs CAP_SYS_ADMIN, which the desktop's root
// session has). On the OnePlus 13 one 240 fps session in about fifteen hung
// the GPU: its management unit (GMU) timed out waking it ("GMU OOB set
// GPU_SET"), under the camera's bandwidth. Elsewhere (no msm, no rights)
// it does nothing.
class GpuAwake {
public:
    ~GpuAwake() { hold(false); }
    void hold(bool on)
    {
        if (on == (fd_ >= 0))
            return;
        if (!on) {
            ::close(fd_);
            fd_ = -1;
            return;
        }
        fd_ = ::open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
        if (fd_ < 0)
            return;
        // struct drm_msm_param: pipe, param, value, len, pad
        struct {
            uint32_t pipe, param;
            uint64_t value;
            uint32_t len, pad;
        } sysprof = { 0x10 /* MSM_PIPE_3D0 */, 0x0b /* MSM_PARAM_SYSPROF */, 1, 0, 0 };
        // DRM_IOW(DRM_COMMAND_BASE + DRM_MSM_SET_PARAM, struct drm_msm_param)
        if (ioctl(fd_, 0x40186441, &sysprof) != 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

private:
    int fd_ = -1;
};
