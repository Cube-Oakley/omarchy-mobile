#include "stockcamera.h"
#include "dualcompose.h"
#include "stockbridge.h"
#include "stockapsjob.h"
#include "stillwriter.h"
#include "hires.h"

#include <QBuffer>
#include <QByteArray>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QImageWriter>
#include <QtConcurrent/QtConcurrentRun>
#include <QSocketNotifier>
#include <QThreadPool>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <ctime>

#include <linux/dma-buf.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static_assert(sizeof(ocam_msg) == 160, "the bridge protocol's message size");

namespace {

// Where the OnePlus 13's camera lab (devices/oneplus13/scripts/camera-stock)
// serves it; OMARCHY_CAMERA_BRIDGE says otherwise.
QString socketPath()
{
    const QByteArray path = qgetenv("OMARCHY_CAMERA_BRIDGE");
    return path.isEmpty() ? QStringLiteral("/run/cam-hal/" OCAM_SOCKET_NAME)
                          : QString::fromLocal8Bit(path);
}

QString focusName(int state)
{
    switch (state) {
    case 1:
        return QStringLiteral("scanning");
    case 2:
        return QStringLiteral("focused");
    case 3:
        return QStringLiteral("failed");
    default:
        return QStringLiteral("idle");
    }
}

// One message, and the file descriptor that came with it (or -1).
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
    const ssize_t got = recvmsg(socket, &header, flags | MSG_CMSG_CLOEXEC);
    if (got != ssize_t(sizeof(*msg)))
        return false;
    for (cmsghdr *cmsg = CMSG_FIRSTHDR(&header); cmsg; cmsg = CMSG_NXTHDR(&header, cmsg))
        if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS)
            std::memcpy(fd, CMSG_DATA(cmsg), sizeof(int));
    return true;
}

} // namespace

StockCamera::StockCamera(FrameQueue *frames, FrameQueue *dualFrames)
    : frames_(frames)
{
    if (dualFrames) {
        dual_ = new DualCamera(dualFrames, this);
        connect(dual_, &DualCamera::opened, this, [this] { Q_EMIT dualChanged(true, dualRotation_); });
        connect(dual_, &DualCamera::frameReady, this, &CameraBackend::dualFrameReady);
        connect(dual_, &DualCamera::photoReady, this, [this](const QByteArray &jpeg) { dualPhotoPart(jpeg, true); });
        connect(dual_, &DualCamera::failed, this, [this](const QString &message) {
            if (dualPhoto_) {
                dualPhoto_ = false;
                pendingPhotos_ = std::max(0, pendingPhotos_ - 1);
                Q_EMIT stillFailed(message);
            }
            if (!dual_->running())
                Q_EMIT dualChanged(false, 0);
        });
    }
    // The resident session starts once the camera's settings have rested:
    // a pinch zoom or a mode change does not start (and end) one per step.
    prewarmTimer_ = new QTimer(this);
    prewarmTimer_->setSingleShot(true);
    connect(prewarmTimer_, &QTimer::timeout, this, [this] {
        const StockApsJob::Config config = StockApsJob::config();
        if (config.prewarm && config.session && config.livePreview && streaming_ && index_ >= 0 &&
            !apsPrewarmFailed_ && !pendingPhotos_ && !apsWaiting_ && !aps_->running())
            captureAps(true);
        updateProcessing();
    });
    // A shutter queued for a stock session that never takes it (October 19:
    // a Scan shot sat on "Taking the photo" for minutes while its session
    // ran, ready and waiting for a shutter that never came). With the
    // session ready, the shot goes now; otherwise it fails with a message
    // and the session restarts, so the camera is never stuck.
    queueWatchdog_ = new QTimer(this);
    queueWatchdog_->setSingleShot(true);
    connect(queueWatchdog_, &QTimer::timeout, this, [this] {
        if (!apsQueued_)
            return;
        if (aps_->readyForCapture() && apsSettingsMatch()) {
            qInfo("a queued shot waited %d s with its stock session ready: taken now", queueWatchdog_->interval() / 1000);
            streaming_ = true;
            Q_EMIT streamingChanged(QStringLiteral("preview"));
            fireQueued();
            updateProcessing();
            return;
        }
        qInfo("a queued shot waited %d s: stock processing never took it; the session restarts",
              queueWatchdog_->interval() / 1000);
        for (; apsQueued_ > 0; --apsQueued_)
            Q_EMIT stillFailed(QStringLiteral("The photo could not be taken; please try again"));
        if (aps_->running())
            aps_->finishSession();	// finishAps() then restores the preview
        else
            schedulePrewarm();
        updateProcessing();
    });
    aps_ = newApsJob();
}

// A stock session's job, its events to this camera while it is the current
// one (aps_); one closing beside the next one's start (apsOld_) is wired apart.
StockApsJob *StockCamera::newApsJob()
{
    auto *job = new StockApsJob(this);
    connect(job, &StockApsJob::finished, this, [this, job](const QByteArray &jpeg, const QString &error) {
        if (job == aps_) finishAps(jpeg, error);
    });
    connect(job, &StockApsJob::sessionReady, this, [this, job] {
        if (job != aps_) return;
        if (!apsRestore_) return;
        if (!apsSettingsMatch()) { endApsForSettings(); updateProcessing(); return; }
        streaming_ = true;
        Q_EMIT streamingChanged(QStringLiteral("preview"));
        fireQueued();
        updateProcessing();
    });
    // Pipelined: the shutter is free again once the shot's RAW is with APS;
    // its photo (and the one before it) arrive later.
    connect(job, &StockApsJob::captured, this, [this, job] {
        if (job != aps_) return;
        if (!apsRestore_ || !aps_->running()) return;
        if (!apsSettingsMatch()) { endApsForSettings(); updateProcessing(); return; }
        streaming_ = true;
        Q_EMIT streamingChanged(QStringLiteral("preview"));
        fireQueued();
        updateProcessing();
    });
    connect(job, &StockApsJob::photoReady, this, [this, job](const QByteArray &jpeg) {
        if (job != aps_) return;
        if (aps_->pipelined()) {
            if (pendingPhotos_ <= 0) return;
            --pendingPhotos_;
            deliverPhoto(jpeg, aps_->deliveredShot());
            if (aps_->readyForCapture() && !apsSettingsMatch()) endApsForSettings();
            fireQueued();
            updateProcessing();
            return;
        }
        if (apsPhotoDelivered_ || pendingPhotos_ <= 0) return;
        apsPhotoDelivered_ = true;
        --pendingPhotos_;
        Q_EMIT photoReady(jpeg);
        if (aps_->readyForCapture()) {
            if (apsSettingsMatch()) {
                streaming_ = true;
                Q_EMIT streamingChanged(QStringLiteral("preview"));
            } else endApsForSettings();
        }
    });
    connect(job, &StockApsJob::previewFrameReady, this, [this, job](const CameraFrame &input) {
        if (job != aps_ || !apsRestore_ || !aps_->running()) {
            job->releasePreview(input.buffer);
            return;
        }
        if (!apsPreviewActive_) {
            frames_->clear();
            ++generation_;
            apsPreviewActive_ = true;
        }
        CameraFrame frame = input;
        frame.generation = generation_;
        frames_->publish(frame);
        Q_EMIT frameReady();
        liveFrame(frame);
        // Preview frames alone do not advertise shutter readiness; the
        // checked result event enables the next controlled-session capture.
    });
    // The stock session has let the camera go and still tears down (its DSP
    // models take seconds): the preview comes back now, not when it is done.
    connect(job, &StockApsJob::cameraReleased, this, [this, job] {
        if (job != aps_) return;
        if (!apsRestore_ || index_ < 0 || socket_ >= 0)
            return;
        // A switch to settings stock processing covers: the next session
        // starts as soon as this one is gone, without a basic preview in
        // between (opening and handing back the bridge took two seconds).
        if (directNext()) {
            apsDirectNext_ = true;
            updateProcessing();
            return;
        }
        if (!connectBridge())
            return;	// finishAps() then reopens as before
        apsBridgeBack_ = true;
        streaming_ = false;
        startPreview(apsPreviewSize_);
        setZoom(zoom_);
        if (focusPinned_)
            setFocusWindow(focusPoint_, true);
        updateProcessing();
    });
    connect(job, &StockApsJob::previewStopped, this, [this, job] {
        if (job != aps_) return;
        if (apsPreviewActive_) {
            frames_->clear();
            ++generation_;
            apsPreviewActive_ = false;
        }
    });
    return job;
}

StockCamera::~StockCamera()
{
    close();
}

bool StockCamera::available()
{
    const QFileInfo info(socketPath());
    return info.exists() && !info.isFile() && !info.isDir();
}

bool StockCamera::connectBridge()
{
    if (socket_ >= 0)
        return true;
    const QByteArray path = socketPath().toLocal8Bit();
    sockaddr_un address = {};
    address.sun_family = AF_UNIX;
    std::snprintf(address.sun_path, sizeof(address.sun_path), "%s", path.constData());
    socket_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (socket_ < 0 || ::connect(socket_, reinterpret_cast<sockaddr *>(&address), sizeof(address))) {
        disconnectBridge({});
        return false;
    }

    // The cameras, at once: the app needs the list before anything else.
    // A logical camera (all the back lenses, switched by its zoom) stands in
    // for the back lenses it covers.
    send(OCAM_LIST);
    std::vector<Camera> all;
    for (;;) {
        pollfd ready = { socket_, POLLIN, 0 };
        ocam_msg msg;
        int fd;
        if (poll(&ready, 1, 5000) <= 0 || !receive(socket_, &msg, &fd, 0)) {
            disconnectBridge({});
            return false;
        }
        if (fd >= 0)
            ::close(fd);
        if (msg.type == OCAM_LIST_END)
            break;
        if (msg.type == OCAM_MANUAL_CAPS) {
            for (Camera &camera : all)
                if (camera.bridgeIndex == msg.i[0]) {
                    camera.isoMin = msg.i[1];
                    camera.isoMax = msg.i[2];
                    camera.kelvinMin = msg.i[3];
                    camera.kelvinMax = msg.i[4];
                    camera.evMin = msg.i[5];
                    camera.evMax = msg.i[6];
                    camera.manual = msg.i[7];
                    camera.exposureMax = msg.t;
                    camera.exposureMin = qint64(msg.f[0]);
                    camera.focusMax = msg.f[1];
                    camera.evStep = msg.f[2];
                }
            continue;
        }
        if (msg.type != OCAM_CAMERA)
            continue;
        Camera camera;
        camera.bridgeIndex = msg.i[0];
        camera.front = msg.i[1] == 1;
        camera.orientation = msg.i[2];
        camera.canFocus = msg.i[3] & OCAM_CAN_FOCUS;
        camera.closeAck = msg.i[3] & OCAM_CLOSE_ACK;
        camera.logical = msg.i[3] & OCAM_LOGICAL;
        camera.flash = msg.i[3] & OCAM_HAS_FLASH;
        camera.video4k = msg.i[3] & OCAM_VIDEO_4K;
        camera.video8k = msg.i[3] & OCAM_VIDEO_8K;
        camera.raw = msg.i[3] & OCAM_HAS_RAW;
        camera.video60 = msg.i[3] & OCAM_VIDEO_60;
        camera.stabilize = msg.i[3] & OCAM_VIDEO_STABILIZE;
        camera.night = msg.i[3] & OCAM_VIDEO_NIGHT;
        camera.lapse = msg.i[3] & OCAM_VIDEO_LAPSE;
        camera.slowMotion = msg.i[3] & (OCAM_VIDEO_120 | OCAM_VIDEO_240 | OCAM_VIDEO_480);
        camera.zoomMin = msg.f[0];
        camera.zoomMax = msg.f[1];
        if (camera.closeAck && std::isfinite(msg.f[2]) && std::isfinite(msg.f[3]) &&
            msg.f[2] > 0 && msg.f[2] <= msg.f[3] && msg.f[3] <= 120) {
            camera.stockZoomMin = msg.f[2];
            camera.stockZoomMax = msg.f[3];
        }
        camera.name = QString::fromUtf8(msg.text, int(strnlen(msg.text, sizeof(msg.text))));
        all.push_back(camera);
    }
    bool logicalBack = false;
    for (const Camera &camera : all)
        logicalBack |= camera.logical && !camera.front;
    cameras_.clear();
    for (int front = 0; front < 2; ++front)
        for (const Camera &camera : all)
            if (camera.front == bool(front) && (front || !logicalBack || camera.logical))
                cameras_.push_back(camera);

    QVariantList list;
    for (const Camera &camera : cameras_) {
        QStringList photoModes{ QStringLiteral("common") };
        if (camera.closeAck && camera.logical && !camera.front && camera.bridgeIndex == 0 && StockApsJob::available())
            photoModes << QStringLiteral("night");
        QStringList formats = { QStringLiteral("1080p30") };
        if (camera.video60)
            formats << QStringLiteral("1080p60");
        if (camera.video4k)
            formats << QStringLiteral("4k30");
        // 4K at 60 fps only without copying each frame (see zeroCopy()).
        if (camera.video4k && camera.video60 && zeroCopy())
            formats << QStringLiteral("4k60");
        // 8K at 30 fps: stock's 8K mode on the main lens, HEVC (see
        // VideoRecorder::start()); 50 MB frames, so only without copying.
        if (camera.video8k && zeroCopy())
            formats << QStringLiteral("8k30");
        // Slow motion: 1080p at 120 or 240 fps, 720p at 480, played back at 30.
        // The frames come compressed, a batch to a buffer, and go to the
        // encoder as they are (VideoRecorder::pushDmabufFrames()).
        const int slow = zeroCopy() ? camera.slowMotion : 0;
        if (slow & OCAM_VIDEO_120)
            formats << QStringLiteral("slow120");
        if (slow & OCAM_VIDEO_240)
            formats << QStringLiteral("slow240");
        if (slow & OCAM_VIDEO_480)
            formats << QStringLiteral("slow480");
        list.append(QVariantMap{ { QStringLiteral("model"), camera.name },
                                 { QStringLiteral("location"),
                                   camera.front ? QStringLiteral("front")
                                                : QStringLiteral("back") },
                                 { QStringLiteral("flash"), camera.flash },
                                 { QStringLiteral("photoModes"), photoModes },
                                 { QStringLiteral("videoFormats"), formats },
                                 { QStringLiteral("stabilization"), camera.stabilize },
                                 // stock's super stabilisation, 1080p30
                                 { QStringLiteral("ultraSteady"), camera.stabilize },
                                 // stock's night video, 30 fps
                                 { QStringLiteral("nightVideo"), camera.night },
                                 // stock's time-lapse session, 30 fps
                                 { QStringLiteral("timeLapse"), camera.lapse },
                                 // photos while recording (stock's video snapshots)
                                 { QStringLiteral("videoSnapshot"), true },
                                 // dual view: the front camera at once (see setDualView())
                                 { QStringLiteral("dual"), dual_ && !camera.front && camera.logical &&
                                                               DualCamera::available() && frontIndex() >= 0 },
                                 // pro mode's controls and ranges (see setManual())
                                 { QStringLiteral("manual"),
                                   !camera.manual ? QVariant()
                                                  : QVariant(QVariantMap{
                                                        { QStringLiteral("iso"), bool(camera.manual & OCAM_MANUAL_ISO) },
                                                        { QStringLiteral("exposure"), bool(camera.manual & OCAM_MANUAL_EXPOSURE) },
                                                        { QStringLiteral("whiteBalance"), bool(camera.manual & OCAM_MANUAL_WB) },
                                                        { QStringLiteral("focus"), bool(camera.manual & OCAM_MANUAL_FOCUS) },
                                                        { QStringLiteral("ev"), bool(camera.manual & OCAM_MANUAL_EV) },
                                                        // a DNG beside each photo
                                                        { QStringLiteral("raw"), camera.raw },
                                                        { QStringLiteral("isoMin"), camera.isoMin },
                                                        { QStringLiteral("isoMax"), camera.isoMax },
                                                        { QStringLiteral("exposureMinNs"), camera.exposureMin },
                                                        { QStringLiteral("exposureMaxNs"), camera.exposureMax },
                                                        { QStringLiteral("kelvinMin"), camera.kelvinMin },
                                                        { QStringLiteral("kelvinMax"), camera.kelvinMax },
                                                        { QStringLiteral("evMin"), camera.evMin },
                                                        { QStringLiteral("evMax"), camera.evMax },
                                                        { QStringLiteral("evStep"), camera.evStep },
                                                        { QStringLiteral("focusMax"), camera.focusMax } }) } });
    }
    Q_EMIT camerasFound(list);

    notifier_ = new QSocketNotifier(socket_, QSocketNotifier::Read, this);
    connect(notifier_, &QSocketNotifier::activated, this, &StockCamera::readMessages);
    return true;
}

void StockCamera::disconnectBridge(const QString &why)
{
    delete notifier_;
    notifier_ = nullptr;
    if (socket_ >= 0)
        ::close(socket_);
    socket_ = -1;
    if (streaming_) {
        streaming_ = false;
        frames_->clear();
        Q_EMIT streamingChanged(QStringLiteral("off"));
    }
    forgetBuffers();
    updateDual();
    if (!why.isEmpty())
        Q_EMIT failed(why);
}

bool StockCamera::send(int type, std::initializer_list<int> ints, std::initializer_list<float> floats)
{
    if (socket_ < 0)
        return false;
    ocam_msg msg = {};
    msg.type = uint32_t(type);
    msg.version = OCAM_VERSION;
    int n = 0;
    for (int value : ints)
        msg.i[n++] = value;
    n = 0;
    for (float value : floats)
        msg.f[n++] = value;
    return ::send(socket_, &msg, sizeof(msg), MSG_NOSIGNAL) == ssize_t(sizeof(msg));
}

void StockCamera::open(int index)
{
    apsPrewarmFailed_ = false;
    apsFailStreak_ = 0;
    // The stock session holds the camera: it ends as a settings change does,
    // and its release reopens the preview on the new camera (killing it
    // left the HAL busy for seconds).
    if (apsRestore_ && !apsBridgeBack_ && (apsWaiting_ || aps_->running()) && !cameras_.empty()) {
        index = std::clamp(index, 0, int(cameras_.size()) - 1);
        if (index == index_)
            return;
        index_ = index;
        focusPinned_ = false;
        const Camera &camera = cameras_[size_t(index)];
        Q_EMIT opened(index, camera.name, camera.orientation, camera.canFocus);
        reportZoomRange();
        endApsForSettings();
        updateProcessing();
        return;
    }
    if (apsWaiting_ || aps_->running())
        stopPreview();
    if (!connectBridge()) {
        Q_EMIT failed(QStringLiteral("The camera service is not running"));
        return;
    }
    if (cameras_.empty()) {
        Q_EMIT failed(QStringLiteral("No camera found"));
        return;
    }
    index = std::clamp(index, 0, int(cameras_.size()) - 1);
    if (index == index_)
        return;
    if (streaming_)
        stopPreview();
    index_ = index;
    focusPinned_ = false;
    const Camera &camera = cameras_[size_t(index)];
    Q_EMIT opened(index, camera.name, camera.orientation, camera.canFocus);
    reportZoomRange();
    updateProcessing();
}

void StockCamera::close()
{
    stopPreview();
    disconnectBridge({});
    index_ = -1;
}

void StockCamera::startPreview(QSize size)
{
    if (index_ < 0 || streaming_ || socket_ < 0)
        return;
    // The GPU kept awake through a slow motion session (GpuAwake)
    gpuAwake_.hold(video_ && wantedFps_ >= 120);
    // Settings stock processing covers: straight into its session, which
    // serves the preview too (as after a switch), without a basic preview
    // opened and handed back first. A session that fails falls back to it.
    // The bridge's own session (video, say) closes first, its CLOSED waited
    // for (captureAps()): a stock session opening while the HAL still closed
    // the bridge's crashed OPLUS's layer (a destroyed mutex in its open timer).
    if (!video_ && !aps_->running() && !apsWaiting_ && directNext()) {
        size_ = size;
        captureAps(true);
        return;
    }
    // In video mode the viewfinder shows what is recorded: 16:9, a 1080p
    // viewfinder beside the camera's 1080p or 4K video stream.
    if (video_)
        size = QSize(1920, 1080);
    // The bridge answers OPENED (and then frames) once the camera runs; the
    // flash mode and pro mode's controls go first, for its first requests.
    if (!send(OCAM_FLASH, { flash_ }) || !sendManual() ||
        !send(OCAM_OPEN, { cameras_[size_t(index_)].bridgeIndex, size.width(), size.height(),
                           video_ ? 1 : 0, wantedVideoSize_.width(), wantedVideoSize_.height(),
                           wantedFps_, wantedStabilize_ | (wantedNight_ ? OCAM_OPEN_NIGHT : 0) |
                                           (wantedLapse_ ? OCAM_OPEN_LAPSE : 0) |
                                           (wantedRaw_ && !video_ ? OCAM_OPEN_RAW : 0) })) {
        disconnectBridge(QStringLiteral("The camera service went away"));
        return;
    }
    opening_ = true;
    reopen_ = false;
}

void StockCamera::setVideoFormat(QSize size, int fps, int stabilization, bool night, int lapse)
{
    recorder_.setTimeLapse(lapse);
    lapseSpeed_ = lapse > 1 ? lapse : 0;
    if (size == wantedVideoSize_ && fps == wantedFps_ && stabilization == wantedStabilize_ &&
        night == wantedNight_ && (lapse > 0) == wantedLapse_)
        return;
    wantedVideoSize_ = size;
    wantedFps_ = fps;
    wantedStabilize_ = stabilization;
    wantedNight_ = night;
    wantedLapse_ = lapse > 0;
    // The video stream is set up at open: open again for the new format,
    // once a pending open is done.
    if (video_ && opening_)
        reopen_ = true;
    else if (video_ && streaming_ && !recording_) {
        stopPreview();
        startPreview(size_);
    }
}

void StockCamera::setFlash(int mode)
{
    if (photoMode_ == QLatin1String("night"))
        mode = OCAM_FLASH_OFF;
    flash_ = std::clamp(mode, int(OCAM_FLASH_OFF), int(OCAM_FLASH_TORCH));
    endApsForSettings();
    if (streaming_)
        send(OCAM_FLASH, { flash_ });
    schedulePrewarm();
    updateProcessing();
}

// Pro mode: the controls in the map set by hand, the rest automatic. Photos
// are then the camera's own (stock processing takes no manual settings): a
// resident stock session ends and the bridge's preview comes back.
void StockCamera::setManual(const QVariantMap &manual)
{
    int mask = 0;
    if (manual.contains(QStringLiteral("iso"))) {
        mask |= OCAM_MANUAL_ISO;
        manualIso_ = manual.value(QStringLiteral("iso")).toInt();
    }
    if (manual.contains(QStringLiteral("exposureNs"))) {
        mask |= OCAM_MANUAL_EXPOSURE;
        manualExposure_ = manual.value(QStringLiteral("exposureNs")).toLongLong();
    }
    if (manual.contains(QStringLiteral("kelvin"))) {
        mask |= OCAM_MANUAL_WB;
        manualKelvin_ = manual.value(QStringLiteral("kelvin")).toInt();
    }
    if (manual.contains(QStringLiteral("ev"))) {
        mask |= OCAM_MANUAL_EV;
        manualEv_ = manual.value(QStringLiteral("ev")).toInt();
    }
    if (manual.contains(QStringLiteral("focus"))) {
        mask |= OCAM_MANUAL_FOCUS;
        manualFocus_ = manual.value(QStringLiteral("focus")).toFloat();
    }
    // Pro mode with everything automatic: still the bridge's session (its
    // exposure reports for the readout), not stock processing's
    if (manual.value(QStringLiteral("pro")).toBool())
        mask |= OCAM_MANUAL_PRO;
    manualMask_ = mask;
    if (mask)
        endApsForSettings();
    // RAW beside photos: a stream set up at open, so the bridge's preview
    // opens again for it (a stock session ending opens it with it anyway).
    wantedRaw_ = (mask & OCAM_MANUAL_PRO) && manual.value(QStringLiteral("raw")).toBool();
    if (!video_ && opening_)
        reopen_ = reopen_ || wantedRaw_ != rawOpen_;
    else if (!video_ && streaming_ && socket_ >= 0 && wantedRaw_ != rawOpen_) {
        stopPreview();
        startPreview(size_);
    }
    if (streaming_)
        sendManual();
    schedulePrewarm();
    updateProcessing();
}

void StockCamera::setExposureCompensation(int steps)
{
    if (index_ >= 0)
        steps = std::clamp(steps, cameras_[size_t(index_)].evMin, cameras_[size_t(index_)].evMax);
    if (steps == photoEv_)
        return;
    photoEv_ = steps;
    // A stock session that takes live commands follows at once; one that
    // does not starts again with it (apsSettingsMatch()).
    aps_->setEv(photoEv_);
    endApsForSettings();
    if (streaming_)
        sendManual();
    schedulePrewarm();
}

bool StockCamera::sendManual()
{
    ocam_msg msg = {};
    msg.type = OCAM_MANUAL;
    msg.version = OCAM_VERSION;
    // Outside pro mode's EV, the compensation set with the viewfinder's
    // slider (automatic exposure all the same)
    const bool photoEv = !(manualMask_ & OCAM_MANUAL_EV) && photoEv_;
    msg.i[0] = manualMask_ | (photoEv ? OCAM_MANUAL_EV : 0);
    msg.i[1] = manualIso_;
    msg.i[2] = manualKelvin_;
    msg.i[3] = photoEv ? photoEv_ : manualEv_;
    msg.t = manualExposure_;
    msg.f[0] = manualFocus_;
    return socket_ >= 0 && ::send(socket_, &msg, sizeof(msg), MSG_NOSIGNAL) == ssize_t(sizeof(msg));
}

void StockCamera::stopPreview()
{
    prewarmTimer_->stop();
    gpuAwake_.hold(false);
    for (; apsQueued_ > 0; --apsQueued_)
        Q_EMIT stillFailed(QStringLiteral("The camera closed before stock processing was ready"));
    apsRestore_ = false;
    if (apsWaiting_) {
        apsWaiting_ = false;
        finishAps({}, QStringLiteral("The photo was cancelled"));
    }
    // A session that has let the camera go only tears down: let it finish.
    if (!apsBridgeBack_)
        aps_->cancel();
    if (socket_ >= 0)
        send(OCAM_CLOSE);
    opening_ = reopen_ = false;
    if (streaming_) {
        streaming_ = false;
        frames_->clear();
    }
    forgetBuffers();
    updateDual();
    Q_EMIT streamingChanged(QStringLiteral("off"));
}

void StockCamera::forgetBuffers()
{
    for (const auto &[buffer, fd] : fds_)
        ::close(fd);
    fds_.clear();
    for (const auto &[buffer, map] : videoMaps_)
        munmap(map.first, map.second);
    videoMaps_.clear();
    videoReadOnly_.clear();
    for (const auto &[buffer, fd] : videoFds_)
        ::close(fd);
    videoFds_.clear();
}

void StockCamera::setFocusWindow(QPointF framePoint, bool enabled)
{
    if (enabled && (!std::isfinite(framePoint.x()) || !std::isfinite(framePoint.y())))
        return;
    framePoint = QPointF(std::clamp(framePoint.x(), 0.0, 1.0), std::clamp(framePoint.y(), 0.0, 1.0));
    focusPinned_ = enabled;
    focusPoint_ = framePoint;
    // A stock session that takes live commands focuses and meters there at
    // once; another one starts again for it.
    if (aps_->reusable() && aps_->setFocus(enabled, framePoint)) {
        apsFocusPinned_ = focusPinned_;
        apsFocusPoint_ = focusPoint_;
    }
    endApsForSettings();
    send(OCAM_FOCUS, { enabled ? 1 : 0 }, { float(framePoint.x()), float(framePoint.y()) });
    schedulePrewarm();
    updateProcessing();
}

void StockCamera::setZoom(double zoom)
{
    if (!std::isfinite(zoom))
        return;
    const bool stock = stockPhotoZoom();
    if (index_ >= 0) {
        const Camera &camera = cameras_[size_t(index_)];
        zoom = std::clamp(zoom, stock ? camera.stockZoomMin : camera.zoomMin,
                               stock ? camera.stockZoomMax : camera.zoomMax);
    }
    if (!video_ && photoMode_ == QLatin1String("night"))
        zoom = 1;
    zoom_ = zoom;
    if (aps_->running() && zoom_ != apsLiveZoom_ && apsSettingsMatch() && aps_->setZoom(zoom_))
        apsLiveZoom_ = zoom_;
    endApsForSettings();
    send(OCAM_ZOOM, { stock ? 1 : 0 }, { float(zoom_) });
    schedulePrewarm();
    updateProcessing();
}

// After a stock session that handed the camera straight on: the next one,
// or the basic preview if stock processing no longer covers the settings.
void StockCamera::startNextSession()
{
    if (index_ < 0 || socket_ >= 0 || aps_->running() || apsWaiting_)
        return;
    if (directNext()) {
        captureAps(true);
        return;
    }
    if (!connectBridge()) {
        Q_EMIT failed(QStringLiteral("The camera preview could not restart"));
        return;
    }
    startPreview(apsPreviewSize_);
    setZoom(zoom_);
    if (focusPinned_)
        setFocusWindow(focusPoint_, true);
}

bool StockCamera::directNext() const
{
    const StockApsJob::Config config = StockApsJob::config();
    return config.prewarm && config.session && config.livePreview && index_ >= 0 && !video_ &&
        apsAvailable() && apsSupported();
}

bool StockCamera::apsAvailable() const
{
    return !apsPrewarmFailed_ && !StockApsJob::supervisor().isEmpty();
}

// How long a zoom and mode stay basic after stock picked a plan not ported.
static constexpr int kUnsupportedHoldMs = 20000;
static constexpr qint64 kTeleSplitMs = 10 * 60 * 1000;
// How long 50 MP takes 12 MP stock sessions after a Hi-Res plan not ported.
static constexpr qint64 kHiresRefusedMs = 60 * 1000;

bool StockCamera::teleMerged() const
{
    return StockApsJob::anyLensTele() &&
        !(apsTeleSplit_.isValid() && apsTeleSplit_.elapsed() < kTeleSplitMs);
}

// Zooms stock processing covers: the ultrawide (0.6-1x) and up. Between 1x
// and 2x stock reads the main sensor out at full resolution
// (TURBO_RAW_2DOL_QBC), which needs the session's full-size stream; without
// it those zooms take basic photos.

static bool stockZoom(double zoom)
{
    return zoom >= 0.6 && (!(zoom > 1 && zoom < 2) || StockApsJob::fullSizeRaw());
}

// Settings stock processing covers here (the rest are basic photos): no
// flash; the back logical camera at stock zooms (above), Night at 1x only, a
// pinned focus point only at 1x; the front camera in Photo at 1x.
bool StockCamera::stockSettings(const Camera &camera) const
{
    if (!camera.closeAck || video_ || flash_ != OCAM_FLASH_OFF || manualMask_)
        return false;
    // A pinned focus point goes live into a session (any zoom, the front
    // camera too); a shot's own session takes one at 1x on the back only.
    const bool liveFocus = StockApsJob::config().session;
    if (camera.front)
        return zoom_ == 1 && photoMode_ == QLatin1String("common") && (!focusPinned_ || liveFocus);
    return camera.logical && camera.bridgeIndex == 0 && stockZoom(zoom_) &&
        !(focusPinned_ && zoom_ != 1 && !liveFocus) &&
        !(photoMode_ == QLatin1String("night") && zoom_ != 1);
}

bool StockCamera::apsSupported() const
{
    if (index_ < 0)
        return false;
    if (apsUnsupported_.isValid() && apsUnsupported_.elapsed() < kUnsupportedHoldMs &&
        zoom_ == apsUnsupportedZoom_ && photoMode_ == apsUnsupportedMode_)
        return false;
    return stockSettings(cameras_[size_t(index_)]);
}

void StockCamera::updateProcessing()
{
    // Queued shots are watched while there are any (queueWatchdog_); Night's
    // sessions take longer to start.
    if (queueWatchdog_ && !apsQueued_)
        queueWatchdog_->stop();
    else if (queueWatchdog_ && !queueWatchdog_->isActive())
        queueWatchdog_->start(photoMode_ == QLatin1String("night") ? 60000 : 30000);
    QString processing;
    if (index_ >= 0 && !video_) {
        if (!apsAvailable() || !apsSupported())
            processing = QStringLiteral("basic");
        else if (aps_->readyForCapture() && apsSettingsMatch() && !apsQueued_)
            processing = QStringLiteral("stock");
        else
            processing = QStringLiteral("starting");
    }
    if (processing == processing_)
        return;
    processing_ = processing;
    Q_EMIT processingChanged(processing_);
}

void StockCamera::schedulePrewarm()
{
    if (!aps_->running() && !apsWaiting_ && streaming_)
        prewarmTimer_->start(apsQueued_ ? 0 : 600);
}

void StockCamera::fireQueued()
{
    if (!apsQueued_ || !aps_->readyForCapture() || !apsSettingsMatch())
        return;
    --apsQueued_;	// the next one goes when this one is captured
    captureAps();
}

bool StockCamera::stockPhotoZoom() const
{
    return index_ >= 0 && !video_ && !StockApsJob::supervisor().isEmpty() &&
           cameras_[size_t(index_)].stockZoomMax > 0;
}

void StockCamera::reportZoomRange()
{
    if (index_ < 0)
        return;
    const Camera &camera = cameras_[size_t(index_)];
    if (!video_ && photoMode_ == QLatin1String("night")) {
        Q_EMIT zoomRange(1, 1);
        return;
    }
    if (camera.logical) {
        const bool stock = stockPhotoZoom();
        Q_EMIT zoomRange(stock ? camera.stockZoomMin : camera.zoomMin,
                         stock ? camera.stockZoomMax : camera.zoomMax);
    } else {
        Q_EMIT zoomRange(0, 0);
    }
}

bool StockCamera::apsSettingsMatch() const
{
    // A pipelined stock session follows zoom live within its capture graph;
    // with APS_ANY_LENS the back camera's covers the ultrawide and the main
    // camera together (0.6-3x).
    const bool anyLens = StockApsJob::anyLens() && !apsFront_ && photoMode_ == QLatin1String("common");
    const bool merged = teleMerged();
    const bool zoomMatches = zoom_ == apsZoom_ || (aps_->pipelined() && stockZoom(zoom_) &&
        StockApsJob::zoomBand(zoom_, anyLens, merged) == StockApsJob::zoomBand(apsZoom_, anyLens, merged));
    return index_ >= 0 && index_ == apsIndex_ && !video_ && flash_ == OCAM_FLASH_OFF && !manualMask_ && zoomMatches &&
        aps_->evApplied() &&
        photoMode_ == apsMode_ && hiresSession() == apsHiRes_ && focusPinned_ == apsFocusPinned_ &&
        (!focusPinned_ || focusPoint_ == apsFocusPoint_) &&
        heldRotation(cameras_[size_t(index_)].orientation, cameras_[size_t(index_)].front) == apsRotation_;
}

void StockCamera::endApsForSettings()
{
    if (!aps_->readyForCapture() || apsSettingsMatch()) return;
    streaming_ = false;
    Q_EMIT streamingChanged(QStringLiteral("still"));
    if (startNextBeside())
        return;
    aps_->finishSession(); // Reopen ordinary preview with the new settings after teardown.
}

// A switch to other settings stock processing covers (a camera, a mode, a
// zoom band) from a session with nothing left to deliver: the next session
// starts beside the last one's close, not once that has been reported back.
// Its job and worker start meanwhile, and its collector opens the camera the
// moment the last one has closed (cam-hal.h's StockSession: two stock
// sessions at once, either way round, broke OPLUS's layer).
bool StockCamera::startNextBeside()
{
    if (apsOld_ || pendingPhotos_ || apsQueued_ || apsWaiting_ || apsBridgeBack_ || !directNext() ||
        !StockApsJob::available())
        return false;
    StockApsJob *old = aps_;
    if (!old->finishSession())
        return false;
    apsOld_ = old;
    disconnect(old, nullptr, this, nullptr);
    connect(old, &StockApsJob::previewFrameReady, this,
            [old](const CameraFrame &frame) { old->releasePreview(frame.buffer); });
    connect(old, &StockApsJob::finished, this, [this, old] {
        old->deleteLater();
        if (apsOld_ == old)
            apsOld_ = nullptr;
    });
    aps_ = newApsJob();
    captureAps(true);
    return true;
}

// 50 MP: Photo at 1x on the back camera, a session of its own as stock's
// Hi-Res: the main lens as camera 2, APS in its aiHighPixel mode (in bright
// light three frames read out at full resolution and merged, darker binned
// frames upscaled). With OMARCHY_CAMERA_HIRES_SESSION=0 single shots in a
// pipelined Photo session instead; the collector picks the shot's way (the
// full readout in bright light, else APS's own upscale).
static bool hiresSessions()
{
    return qEnvironmentVariable("OMARCHY_CAMERA_HIRES_SESSION") != QLatin1String("0");
}

bool StockCamera::hiresSession() const
{
    return hiRes_ && hiresSessions() && index_ >= 0 && !cameras_[size_t(index_)].front && !video_ &&
        photoMode_ == QLatin1String("common") && std::abs(zoom_ - 1.0) < 0.01 &&
        !(apsHiresRefused_.isValid() && apsHiresRefused_.elapsed() < kHiresRefusedMs);
}

bool StockCamera::hiresShotWanted() const
{
    return hiRes_ && !hiresSessions() && aps_->pipelined() && index_ >= 0 && !cameras_[size_t(index_)].front &&
        !video_ && photoMode_ == QLatin1String("common") && std::abs(zoom_ - 1.0) < 0.01;
}

void StockCamera::setHiRes(bool on)
{
    if (on == hiRes_)
        return;
    hiRes_ = on;
    // A Hi-Res session is a camera of its own
    if (hiresSessions()) {
        endApsForSettings();
        updateProcessing();
    }
}

// A stock shot's photo. A 50 MP shot's in bright light is made from APS's
// 12 MP photo and the full readout kept beside the shot (HiRes::compose),
// off this thread; otherwise APS made it at 50 MP itself.
void StockCamera::deliverPhoto(const QByteArray &jpeg, int shot)
{
    if (!apsHiresShots_.erase(shot)) {
        Q_EMIT photoReady(jpeg);
        return;
    }
    const QString dir = aps_->shotRawDirectory(shot);
    QFile raw(dir + QStringLiteral("/hires-full.raw10")), result(dir + QStringLiteral("/hires-full.metadata"));
    if (!raw.open(QIODevice::ReadOnly) || !result.open(QIODevice::ReadOnly)) {
        // APS's own 50 MP photo (its upscale)
        Q_EMIT photoReady(jpeg);
        return;
    }
    const QByteArray readout = raw.readAll(), metadata = result.readAll();
    QtConcurrent::run([jpeg, readout, metadata]() -> QByteArray {
        QString error;
        const QByteArray out = HiRes::compose(jpeg, readout, metadata, &error);
        if (out.isEmpty())
            qWarning().noquote() << "50 MP:" << error << "- the 12 MP photo";
        return out.isEmpty() ? jpeg : out;
    }).then(this, [this](const QByteArray &photo) { Q_EMIT photoReady(photo); });
}

void StockCamera::captureAps(bool prewarm)
{
    if (aps_->reusable()) {
        if (prewarm) return;
        if (!apsSettingsMatch()) {
            endApsForSettings();
            Q_EMIT stillFailed(QStringLiteral("Camera settings changed; wait for the preview to restart"));
            return;
        }
        const bool hires = hiresShotWanted();
        if (!aps_->requestCapture(hires)) {
            Q_EMIT stillFailed(QStringLiteral("The stock session is not ready for another capture"));
            return;
        }
        if (hires)
            apsHiresShots_.insert(aps_->shot());
        apsPhotoDelivered_ = false;
        ++pendingPhotos_; streaming_ = false;
        Q_EMIT streamingChanged(QStringLiteral("still"));
        return;
    }
    const Camera &camera = cameras_[size_t(index_)];
    // The separate-session prototype re-acquires requested focus at 1x.
    // Flash metering and other focused zooms still require verified capture paths.
    // StockApsJob::config() has checked the supervisor (or left it to the
    // launcher's root side).
    if (!stockSettings(camera) || StockApsJob::supervisor().isEmpty()) {
        if (prewarm) return;
        Q_EMIT stillFailed(QStringLiteral("Stock processing is not available for these camera settings"));
        return;
    }
    apsPreviewSize_ = size_;
    apsRotation_ = heldRotation(camera.orientation, camera.front);
    apsIndex_ = index_;
    apsFront_ = camera.front;
    apsHiRes_ = hiresSession();
    apsZoom_ = apsLiveZoom_ = zoom_;
    aps_->setEv(photoEv_);
    apsMode_ = photoMode_;
    apsFocusPinned_ = focusPinned_;
    apsFocusPoint_ = focusPoint_;
    apsPhotoDelivered_ = false;
    apsPrewarming_ = prewarm;
    apsRestore_ = apsWaiting_ = true;
    apsCookie_ = apsCookie_ == INT_MAX ? 1 : apsCookie_ + 1;
    const int cookie = apsCookie_;
    if (!prewarm) ++pendingPhotos_;
    streaming_ = false;
    frames_->clear();
    forgetBuffers();
    Q_EMIT streamingChanged(prewarm ? QStringLiteral("starting") : QStringLiteral("still"));
    // Straight from another stock session: the camera is free already.
    if (socket_ < 0) {
        apsWaiting_ = false;
        aps_->start(apsZoom_, apsRotation_, apsMode_, apsFocusPinned_, apsFocusPoint_, apsPrewarming_,
                    apsPreviewSize_, apsFront_, apsHiRes_);
        return;
    }
    if (!send(OCAM_CLOSE, { cookie })) {
        apsWaiting_ = apsRestore_ = false;
        disconnectBridge({});
        finishAps({}, QStringLiteral("The camera service went away"));
        Q_EMIT failed(QStringLiteral("The camera service went away"));
        return;
    }
    QTimer::singleShot(10000, this, [this, cookie] {
        if (!apsWaiting_ || apsCookie_ != cookie)
            return;
        apsWaiting_ = apsRestore_ = false;
        disconnectBridge({});
        finishAps({}, QStringLiteral("The camera did not close cleanly"));
        Q_EMIT failed(QStringLiteral("The camera did not close cleanly"));
    });
}

void StockCamera::finishAps(const QByteArray &jpeg, const QString &error)
{
    // A pipelined session can end with photos still processing: each fails.
    while (aps_->pipelined() && pendingPhotos_ > 1) {
        --pendingPhotos_;
        Q_EMIT stillFailed(error.isEmpty() ? QStringLiteral("Stock photo processing failed") : error);
    }
    // A pipelined session's photos are all through when none is pending, if
    // it was asked for any (a prewarmed one that never was: none delivered).
    if (aps_->pipelined()) apsPhotoDelivered_ = pendingPhotos_ == 0 && aps_->shot() > 0;
    const bool hadPhotoRequest = pendingPhotos_ > 0 || apsPhotoDelivered_;
    if (!apsPhotoDelivered_ && pendingPhotos_ > 0)
        --pendingPhotos_;
    const bool restore = apsRestore_;
    apsRestore_ = false;
    const bool bridgeBack = apsBridgeBack_;	// reopened at cameraReleased
    apsBridgeBack_ = false;
    const bool directNext = apsDirectNext_;	// the next session at once
    apsDirectNext_ = false;
    if (restore && !hadPhotoRequest && !error.isEmpty()) apsPrewarmFailed_ = true;
    // A plan not ported is no failure: the shot goes again (below).
    if (error.isEmpty() || apsPhotoDelivered_ || error.startsWith(QStringLiteral("unsupported stock plan")))
        apsFailStreak_ = 0;
    else if (++apsFailStreak_ >= kMaxFailStreak && !apsPrewarmFailed_) {
        apsPrewarmFailed_ = true;
        qInfo("stock processing off until the camera reopens: %d sessions failed in a row", apsFailStreak_);
    }
    qInfo("stock session ended: %s; photo %s, %d pending, %d queued, restore %d bridge-back %d direct-next %d",
          error.isEmpty() ? "ok" : qPrintable(error), jpeg.isEmpty() ? "none" : "saved", pendingPhotos_,
          apsQueued_, restore, bridgeBack, directNext);
    if (apsQueued_ && (apsPrewarmFailed_ || !restore)) {
        for (; apsQueued_ > 0; --apsQueued_)
            Q_EMIT stillFailed(QStringLiteral("Stock processing could not start: ") + error);
    }
    // A 50 MP session met a plan its Hi-Res port does not take (October 18:
    // a six-frame Turbo HDR indoors; no RAW was captured). The shot goes
    // again as stock's 12 MP photo in a Photo session started at once, and
    // 50 MP takes Photo sessions for a while. (The basic fallback below
    // waited for a bridge preview that did not come back here.)
    const bool hiresRefused = restore && index_ >= 0 && apsHiRes_ && hadPhotoRequest && !apsPhotoDelivered_ &&
        error.startsWith(QStringLiteral("unsupported stock plan"));
    if (hiresRefused) {
        apsHiresRefused_.start();
        ++apsQueued_;
        qInfo("50 MP: %s; the shot goes again at 12 MP", qPrintable(error));
    }
    updateProcessing();
    if (restore && index_ >= 0 && bridgeBack) {
        schedulePrewarm();	// the next stock session, now this one is gone
    } else if (restore && index_ >= 0 && directNext && error.isEmpty()) {
        // Once this session's ending is through (starting the next one here
        // would reset its photo bookkeeping midway).
        QMetaObject::invokeMethod(this, &StockCamera::startNextSession, Qt::QueuedConnection);
    } else if (hiresRefused) {
        QMetaObject::invokeMethod(this, &StockCamera::startNextSession, Qt::QueuedConnection);
    } else if (restore && index_ >= 0) {
        streaming_ = false;
        if (connectBridge()) {
            startPreview(apsPreviewSize_);
            setZoom(zoom_);
            if (focusPinned_)
                setFocusWindow(focusPoint_, true);
        } else {
            Q_EMIT failed(QStringLiteral("The camera preview could not restart"));
        }
    }
    if (apsPhotoDelivered_) {
        apsPhotoDelivered_ = false;
        // A saved photo stays valid if teardown fails or the user closes the
        // camera. Report a live-service failure separately from photo failure.
        if (restore && !error.isEmpty()) Q_EMIT failed(error);
        return;
    }
    if (!hadPhotoRequest) {
        if (restore && !error.isEmpty()) Q_EMIT failed(error);
        return;
    }
    if (error.isEmpty() && !jpeg.isEmpty()) {
        Q_EMIT photoReady(jpeg);
    } else if (hiresRefused) {
        Q_EMIT streamingChanged(QStringLiteral("still"));
        updateProcessing();
    } else if (restore && index_ >= 0 && error == QLatin1String("unsupported stock plan 64") &&
               StockApsJob::anyLens() && teleMerged() && zoom_ >= 3) {
        // The session across all zooms met feature 64: the telephoto gets its
        // own sessions for a while, and this shot goes again in one opened at
        // its zoom (the reopened preview starts it at once: queued).
        apsTeleSplit_.start();
        ++apsQueued_;
        Q_EMIT streamingChanged(QStringLiteral("still"));
        updateProcessing();
    } else if (restore && index_ >= 0 && error.startsWith(QStringLiteral("unsupported stock plan"))) {
        // No RAW was captured: take the shot as a basic photo as soon as the
        // preview is back, and keep this zoom basic for a while.
        apsBasicFallback_ = true;
        apsUnsupported_.start();
        apsUnsupportedZoom_ = zoom_;
        apsUnsupportedMode_ = photoMode_;
        QTimer::singleShot(kUnsupportedHoldMs + 100, this, [this] { updateProcessing(); schedulePrewarm(); });
        updateProcessing();
    } else {
        Q_EMIT stillFailed(error.isEmpty() ? QStringLiteral("Stock photo processing failed") : error);
    }
}

void StockCamera::capture()
{
    // While recording: a photo from the video session (its own settings),
    // the recording going on.
    // Dual view: a photo from each camera, made one (any time).
    if (video_) {
        const bool dual = dualLayout_ && dual_ && dual_->running();
        if ((!recording_ && !dual) || !snapshot_ || index_ < 0) {
            Q_EMIT stillFailed(QStringLiteral("This camera takes no photos while recording"));
            return;
        }
        if (dual && dualPhoto_) {
            Q_EMIT stillFailed(QStringLiteral("The last dual view photo is still being taken"));
            return;
        }
        ++pendingPhotos_;
        const Camera &camera = cameras_[size_t(index_)];
        if (dual) {
            const int front = frontIndex();
            dualPhoto_ = true;
            dualBackJpeg_.clear();
            dualFrontJpeg_.clear();
            if (!dual_->capture(heldRotation(cameras_[size_t(front)].orientation, true))) {
                dualPhoto_ = false;
                --pendingPhotos_;
                Q_EMIT stillFailed(QStringLiteral("The second camera is not running"));
                return;
            }
        }
        if (!send(OCAM_CAPTURE, { heldRotation(camera.orientation, camera.front) })) {
            --pendingPhotos_;
            dualPhoto_ = false;
            Q_EMIT stillFailed(QStringLiteral("The camera service went away"));
        }
        return;
    }
    liveShutter();
    // While stock processing starts (a queued shutter, its session warming
    // up) the preview is paused, but more shutters join the queue.
    const bool starting = index_ >= 0 && (apsQueued_ > 0 || apsWaiting_ || aps_->running()) &&
        apsAvailable() && apsSupported();
    if ((!streaming_ && !starting) || index_ < 0) {
        Q_EMIT stillFailed(QStringLiteral("The camera is not running"));
        return;
    }
    if (apsAvailable() && apsSupported()) {
        if (aps_->readyForCapture() && apsSettingsMatch() && !apsQueued_) {
            captureAps();
        } else if (focusPinned_ && !StockApsJob::config().session && !aps_->running() && !apsWaiting_ &&
                   !apsQueued_) {
            // A pinned focus point without live sessions: a stock session of
            // its own for this shot (the supervisor prewarms only those).
            captureAps();
        } else if (apsQueued_ >= kMaxQueued) {
            Q_EMIT stillFailed(QStringLiteral("Several photos are already waiting for stock processing"));
        } else {
            ++apsQueued_;
            Q_EMIT streamingChanged(QStringLiteral("still"));
            if (!aps_->running() && !apsWaiting_) {
                prewarmTimer_->stop();
                captureAps(true);
            }
        }
        updateProcessing();
        return;
    }
    captureBasic();
}

// A basic photo: the camera driver's own (shown as such beforehand).
void StockCamera::captureBasic()
{
    ++pendingPhotos_;
    Q_EMIT streamingChanged(QStringLiteral("still"));
    const Camera &camera = cameras_[size_t(index_)];
    if (!send(OCAM_CAPTURE, { heldRotation(camera.orientation, camera.front) })) {
        --pendingPhotos_;
        Q_EMIT stillFailed(QStringLiteral("The camera service went away"));
    }
}

void StockCamera::requeue(const CameraFrame &frame)
{
    if (frame.generation == generation_ && apsPreviewActive_) {
        aps_->releasePreview(frame.buffer);
        return;
    }
    if (frame.generation == generation_ && streaming_ && frame.buffer >= 0)
        send(OCAM_RELEASE, { frame.buffer, OCAM_STREAM_VIEWFINDER });
}

void StockCamera::setPhotoMode(const QString &mode)
{
    if (mode == photoMode_ || pendingPhotos_ || recording_ || video_ ||
        (mode != QLatin1String("common") && mode != QLatin1String("night")))
        return;
    if (mode == QLatin1String("night")) {
        if (index_ < 0)
            return;
        const Camera &camera = cameras_[size_t(index_)];
        if (!camera.closeAck || !camera.logical || camera.front || camera.bridgeIndex != 0 || !StockApsJob::available())
            return;
    }
    photoMode_ = mode;
    if (mode == QLatin1String("night"))
        setFlash(OCAM_FLASH_OFF);
    setZoom(zoom_);
    reportZoomRange();
}

void StockCamera::setVideo(bool video)
{
    if (video == video_ || recording_)
        return;
    video_ = video;
    reportZoomRange();
    // The resident stock photo session holds the camera (the bridge is let
    // go): it ends, and finishAps() opens the preview again for video. One
    // still starting ends once ready (its settings no longer match).
    if (apsRestore_ && !apsBridgeBack_ && (apsWaiting_ || aps_->running())) {
        endApsForSettings();
        updateProcessing();
        return;
    }
    // Set up again for the other mode, as libcamera's worker does.
    if (streaming_ || index_ >= 0) {
        const bool was = streaming_ || apsWaiting_ || aps_->running();
        stopPreview();
        if (was)
            startPreview(size_);
        setZoom(zoom_);
    }
    updateProcessing();
}

void StockCamera::setLongExposure(int milliseconds, int blend)
{
    longMs_ = std::clamp(milliseconds, 0, 60000);
    longBlend_ = blend;
}

void StockCamera::startRecording(const QString &folder)
{
    QString error;
    if (!video_ || !streaming_ || !videoSize_.isValid()) {
        Q_EMIT recordingStopped({}, QStringLiteral("The camera is not set up for video"));
        return;
    }
    // Panorama: the video stream stitched, no file; it pans across the
    // picture as held (the frame's columns when held upright).
    if (panorama_ && !videoFrames_ && index_ >= 0) {
        const int rotation = heldRotation(cameras_[size_t(index_)].orientation, cameras_[size_t(index_)].front);
        pano_.start(videoSize_, videoStride_, videoUvOffset_, rotation % 180 ? 1 : 0, 5);
        panoFrames_ = 0;
        recording_ = true;
        send(OCAM_RECORD, { 1, 1 });
        Q_EMIT panoramaProgress(0, 0);
        return;
    }
    // Long exposure: the video stream into the blend, no file.
    if (longMs_ > 0 && !videoFrames_) {
        long_.start(videoSize_, videoStride_, videoUvOffset_,
                    longBlend_ ? LongExposure::Lighten : LongExposure::Average);
        longTimer_.start();
        recording_ = true;
        send(OCAM_RECORD, { 1 });
        return;
    }
    const int rotation = index_ >= 0 ? heldRotation(cameras_[size_t(index_)].orientation,
                                                    cameras_[size_t(index_)].front)
                                      : 0;
    // Dual view: both pictures as the phone is held now
    if (const int front = frontIndex(); front >= 0) {
        dualRecordRotation_ = rotation;
        dualFrontTurn_ = heldRotation(cameras_[size_t(front)].orientation, true);
    }
    // A stabilised time-lapse picks its frames (see hyperlapseFrame()).
    hyperlapse_ = lapseSpeed_ > 0 && wantedStabilize_ > 0 && !videoFrames_ && zeroCopy();
    recorder_.setSelected(hyperlapse_);
    best_ = Candidate();
    kept_ = FrameMotion::Profiles();
    lapsePath_ = HyperWarp::Path();
    windowEnd_ = -1;
    if (!recorder_.start(folder, videoSize_, videoFourcc_, rotation, &error, videoUvOffset_,
                         videoFps_, zeroCopy(), videoFps_ > 60 ? 30 : 0)) {
        Q_EMIT recordingStopped({}, error);
        return;
    }
    recording_ = true;
    send(OCAM_RECORD, { 1 });
}

void StockCamera::stopRecording()
{
    if (!recording_)
        return;
    if (long_.active()) {
        finishLongExposure();
        return;
    }
    if (pano_.active()) {
        finishPanorama();
        return;
    }
    send(OCAM_RECORD, { 0 });
    if (hyperlapse_)
        flushHyperlapse(true);
    recording_ = false;
    QString error;
    const QString path = recorder_.stop(&error);
    Q_EMIT recordingStopped(path, error);
}

// A video frame, to the recorder and straight back to the camera.
// Android stamps frames on the boot clock, which runs on through suspend; the
// recorder wants the monotonic clock. A stamp past the monotonic now is a
// boot-clock one.
// Video frames to the encoder as dma-bufs, without a copy (a copy keeps up
// with 1080p at 60 fps but not with 4K: about 25 fps; and it costs power);
// OMARCHY_CAMERA_ZEROCOPY=0 copies instead. Iris needs the frame rate in the
// caps for imported frames (see VideoRecorder::start()).
bool StockCamera::zeroCopy()
{
    static const bool on = qgetenv("OMARCHY_CAMERA_ZEROCOPY") != "0";
    return on;
}

qint64 StockCamera::monotonic(qint64 timestamp)
{
    timespec boot, monotonic;
    clock_gettime(CLOCK_BOOTTIME, &boot);
    clock_gettime(CLOCK_MONOTONIC, &monotonic);
    const qint64 monotonicNs = qint64(monotonic.tv_sec) * 1000000000 + monotonic.tv_nsec;
    if (timestamp > monotonicNs)
        timestamp -= qint64(boot.tv_sec - monotonic.tv_sec) * 1000000000 +
                     (boot.tv_nsec - monotonic.tv_nsec);
    return timestamp;
}

// A video buffer mapped for reading (kept for its next turns).
const uchar *StockCamera::mapVideo(int buffer, int fd)
{
    auto it = videoMaps_.find(buffer);
    if (it == videoMaps_.end()) {
        const size_t length = videoUvOffset_ + size_t(videoStride_) * size_t(videoSize_.height()) / 2;
        // Writable where it can be: dual view draws into the frames
        void *map = mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (map == MAP_FAILED) {
            map = mmap(nullptr, length, PROT_READ, MAP_SHARED, fd, 0);
            videoReadOnly_.insert(buffer);
        }
        if (map == MAP_FAILED)
            return nullptr;
        it = videoMaps_.emplace(buffer, std::make_pair(map, length)).first;
    }
    return static_cast<const uchar *>(it->second.first);
}

void StockCamera::record(int buffer, int fd, qint64 timestamp)
{
    const uchar *data = mapVideo(buffer, fd);
    if (!data)
        return;
    timestamp = monotonic(timestamp);
    dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
    ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
    recorder_.push(data, videoStride_, timestamp);
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
}

// A hyperlapse's frame: measured against the last kept one, held as the
// stretch's best so far or given back, and a finished stretch's best
// recorded.
void StockCamera::hyperlapseFrame(int buffer, int fd, qint64 timestamp)
{
    const qint64 ns = monotonic(timestamp);
    const qint64 interval = qint64(lapseSpeed_) * 1000000000 / 30;
    FrameMotion::Profiles profiles;
    if (const uchar *data = mapVideo(buffer, fd)) {
        dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
        ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
        profiles = FrameMotion::profiles(data, videoSize_, videoStride_);
        sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
        ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
    }
    if (windowEnd_ < 0)
        windowEnd_ = ns + interval;
    if (ns >= windowEnd_) {
        flushHyperlapse(true);
        windowEnd_ = ns >= windowEnd_ + interval ? ns + interval : windowEnd_ + interval;
    }
    const int cost = FrameMotion::distance(kept_, profiles);
    if (best_.buffer < 0 || cost < best_.cost) {
        if (best_.buffer >= 0)
            send(OCAM_RELEASE, { best_.buffer, OCAM_STREAM_VIDEO });
        best_ = Candidate{ buffer, fd, ns, cost, std::move(profiles) };
    } else {
        send(OCAM_RELEASE, { buffer, OCAM_STREAM_VIDEO });
    }
}

// The stretch's best to the recorder (record), or back to the camera.
void StockCamera::flushHyperlapse(bool record)
{
    if (best_.buffer < 0)
        return;
    const int buffer = best_.buffer;
    const quint64 generation = generation_;
    const size_t length = videoUvOffset_ + size_t(videoStride_) * size_t(videoSize_.height()) / 2;
    auto done = [this, buffer, generation] {
        QMetaObject::invokeMethod(this, [this, buffer, generation] {
            if (generation == generation_ && socket_ >= 0)
                send(OCAM_RELEASE, { buffer, OCAM_STREAM_VIDEO });
        });
    };
    // Onto the smoothed path: the move from the last kept frame, and the
    // shift that cancels its jitter, written into the frame itself (it is
    // ours until the encoder lets go).
    if (record && best_.profiles.valid() && !videoReadOnly_.count(buffer)) {
        double dx = 0, dy = 0, jx = 0, jy = 0;
        if (kept_.valid()) {
            dx = FrameMotion::shift(kept_.columns, best_.profiles.columns, int(best_.profiles.columns.size()) / 4) * 8.0;
            dy = FrameMotion::shift(kept_.rows, best_.profiles.rows, int(best_.profiles.rows.size()) / 4) * 8.0;
        }
        lapsePath_.advance(dx, dy, kLapseMargin * videoSize_.width(), kLapseMargin * videoSize_.height(), &jx, &jy);
        if (uchar *data = const_cast<uchar *>(mapVideo(buffer, best_.fd))) {
            dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_RW };
            ioctl(best_.fd, DMA_BUF_IOCTL_SYNC, &sync);
            HyperWarp::apply(data, videoSize_, videoStride_, videoUvOffset_, jx, jy, kLapseMargin);
            sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_RW;
            ioctl(best_.fd, DMA_BUF_IOCTL_SYNC, &sync);
        }
    }
    if (!record || !recorder_.pushDmabuf(best_.fd, length, videoStride_, best_.ns, done))
        send(OCAM_RELEASE, { buffer, OCAM_STREAM_VIDEO });
    else
        kept_ = std::move(best_.profiles);
    best_ = Candidate();
}

// The panorama is full (or the shutter ended it): what it covered as a photo.
void StockCamera::finishPanorama()
{
    send(OCAM_RECORD, { 0 });
    recording_ = false;
    const QImage image = pano_.finish();
    Q_EMIT recordingStopped({}, {});
    Q_EMIT panoramaProgress(0, 0);
    if (image.isNull() || index_ < 0) {
        Q_EMIT stillFailed(QStringLiteral("Move the phone slowly to one side for a panorama"));
        return;
    }
    const Camera &camera = cameras_[size_t(index_)];
    Q_EMIT stillCaptured(image, heldRotation(camera.orientation, camera.front), 0, 0, camera.name);
}

// The long exposure's time is up (or the shutter ended it): the blend as
// a photo, its exposure the time it took.
void StockCamera::finishLongExposure()
{
    send(OCAM_RECORD, { 0 });
    recording_ = false;
    const qint64 exposureUs = longTimer_.nsecsElapsed() / 1000;
    const QImage image = long_.finish();
    Q_EMIT recordingStopped({}, {});
    if (image.isNull() || index_ < 0) {
        Q_EMIT stillFailed(QStringLiteral("The long exposure got no frames"));
        return;
    }
    const Camera &camera = cameras_[size_t(index_)];
    Q_EMIT stillCaptured(image, heldRotation(camera.orientation, camera.front), exposureUs, 0, camera.name);
}

void StockCamera::readMessages()
{
    while (socket_ >= 0) {
        ocam_msg msg;
        int fd;
        if (!receive(socket_, &msg, &fd, MSG_DONTWAIT)) {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return;
            disconnectBridge(QStringLiteral("The camera service went away"));
            return;
        }
        handle(msg, fd);
    }
}

void StockCamera::handle(const ocam_msg &msg, int fd)
{
    switch (msg.type) {
    case OCAM_CLOSED:
        if (apsWaiting_ && msg.i[0] == apsCookie_) {
            apsWaiting_ = false;
            // The basic preview that a shot stock could not take waits for
            // never opened: a stock session took the camera first (at
            // another zoom, say; October 19 the shot was lost and the camera
            // kept it pending). That session takes the shot instead.
            if (apsBasicFallback_) {
                apsBasicFallback_ = false;
                ++apsQueued_;
                qInfo("a stock session before the basic preview: the shot stock could not take goes to it");
            }
            disconnectBridge({});
            aps_->start(apsZoom_, apsRotation_, apsMode_, apsFocusPinned_, apsFocusPoint_, apsPrewarming_,
                        apsPreviewSize_, apsFront_, apsHiRes_);
        }
        break;
    case OCAM_OPENED:
        // A new set of buffers: the viewfinder lets go of the old ones.
        forgetBuffers();
        ++generation_;
        size_ = QSize(msg.i[0], msg.i[1]);
        stride_ = quint32(msg.i[2]);
        uvOffset_ = quint32(msg.i[3]);
        fourcc_ = quint32(msg.i[4]);
        snapshot_ = video_ && msg.i[5] > 0;
        rawOpen_ = msg.i[7] != 0;
        streaming_ = true;
        opening_ = false;
        Q_EMIT streamingChanged(QStringLiteral("preview"));
        if (reopen_ && !recording_) {
            reopen_ = false;
            stopPreview();
            startPreview(size_);
        }
        if (apsBasicFallback_) {
            apsBasicFallback_ = false;
            qInfo("basic preview back: the shot stock could not take goes as a basic photo");
            captureBasic();
        }
        // Settle initial mode/zoom choices before handing the HAL to the
        // resident stock session. No shutter is implied.
        schedulePrewarm();
        updateProcessing();
        break;
    case OCAM_VIDEO_OPENED:
        videoSize_ = QSize(msg.i[0], msg.i[1]);
        videoStride_ = quint32(msg.i[2]);
        videoUvOffset_ = quint32(msg.i[3]);
        videoFourcc_ = quint32(msg.i[4]);
        videoFps_ = msg.i[5] > 0 ? msg.i[5] : 30;
        videoFrames_ = videoFourcc_ == OCAM_FOURCC_Q08C ? std::max(msg.i[7], 1) : 0;
        // Dual view's second camera, once this one runs
        updateDual();
        break;
    case OCAM_FRAME: {
        // A frame of the video stream: recorded, and back to the camera.
        if (msg.i[3] == OCAM_STREAM_VIDEO) {
            if (fd >= 0) {
                auto it = videoFds_.find(msg.i[0]);
                if (it != videoFds_.end())
                    ::close(it->second);
                // A new buffer in this slot: its mapping was the old one's
                // (the viewfinder's stale-frame case, October 18).
                if (auto map = videoMaps_.find(msg.i[0]); map != videoMaps_.end()) {
                    munmap(map->second.first, map->second.second);
                    videoMaps_.erase(map);
                }
                videoReadOnly_.erase(msg.i[0]);
                videoFds_[msg.i[0]] = fd;
                fd = -1;
            }
            auto it = videoFds_.find(msg.i[0]);
            // Panorama: into the stitch, and back.
            if (recording_ && pano_.active() && it != videoFds_.end()) {
                bool more = true;
                if (const uchar *data = mapVideo(msg.i[0], it->second)) {
                    dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
                    ioctl(it->second, DMA_BUF_IOCTL_SYNC, &sync);
                    more = pano_.add(data);
                    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
                    ioctl(it->second, DMA_BUF_IOCTL_SYNC, &sync);
                }
                send(OCAM_RELEASE, { msg.i[0], OCAM_STREAM_VIDEO });
                if (!more)
                    finishPanorama();
                else if (++panoFrames_ % 3 == 0)
                    Q_EMIT panoramaProgress(pano_.progress(), pano_.direction());
                break;
            }
            // Long exposure: into the blend, and back.
            if (recording_ && long_.active() && it != videoFds_.end()) {
                if (const uchar *data = mapVideo(msg.i[0], it->second)) {
                    dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
                    ioctl(it->second, DMA_BUF_IOCTL_SYNC, &sync);
                    long_.add(data);
                    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
                    ioctl(it->second, DMA_BUF_IOCTL_SYNC, &sync);
                }
                send(OCAM_RELEASE, { msg.i[0], OCAM_STREAM_VIDEO });
                if (longTimer_.elapsed() >= longMs_)
                    finishLongExposure();
                break;
            }
            if (recording_ && hyperlapse_ && it != videoFds_.end() && recorder_.zeroCopy()) {
                hyperlapseFrame(msg.i[0], it->second, msg.t);
                break;
            }
            if (recording_ && it != videoFds_.end()) {
                // Dual view: the second camera's picture into the frame
                if (dualLayout_ && dual_ && dual_->running())
                    composeDual(msg.i[0], it->second);
                // Straight to the encoder, given back when it is done.
                if (recorder_.zeroCopy()) {
                    const int buffer = msg.i[0];
                    const quint64 generation = generation_;
                    const size_t length = videoUvOffset_ +
                                          size_t(videoStride_) * size_t(videoSize_.height()) / 2;
                    auto done = [this, buffer, generation] {
                        QMetaObject::invokeMethod(this, [this, buffer, generation] {
                            if (generation == generation_ && socket_ >= 0)
                                send(OCAM_RELEASE, { buffer, OCAM_STREAM_VIDEO });
                        });
                    };
                    // Compressed slow motion: a batch of frames a buffer.
                    if (videoFrames_ ? recorder_.pushDmabufFrames(it->second, videoUvOffset_, videoFrames_,
                                                                  1000000000 / videoFps_,
                                                                  monotonic(msg.t), done)
                                     : recorder_.pushDmabuf(it->second, length, videoStride_,
                                                            monotonic(msg.t), done))
                        break;
                } else if (!videoFrames_) {	// compressed frames cannot be copied
                    record(msg.i[0], it->second, msg.t);
                }
            }
            send(OCAM_RELEASE, { msg.i[0], OCAM_STREAM_VIDEO });
            break;
        }
        // The viewfinder's: to the viewfinder, which gives it back.
        if (fd >= 0) {
            auto it = fds_.find(msg.i[0]);
            if (it != fds_.end())
                ::close(it->second);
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
        frame.offset = 0;
        frame.length = uvOffset_ + stride_ * quint32(size_.height()) / 2;
        frame.size = size_;
        frame.stride = stride_;
        frame.fourcc = fourcc_;
        frame.uvOffset = uvOffset_;
        frame.buffer = msg.i[0];
        frame.sequence = quint64(msg.i[2]);
        frames_->publish(frame);
        Q_EMIT frameReady();
        liveFrame(frame);
        break;
    }
    case OCAM_EXPOSURE:
        Q_EMIT exposureChanged(QVariantMap{ { QStringLiteral("iso"), msg.i[0] },
                                            { QStringLiteral("kelvin"), msg.i[1] },
                                            { QStringLiteral("exposureNs"), qint64(msg.t) },
                                            { QStringLiteral("focus"), double(msg.f[0]) } });
        break;
    case OCAM_FOCUS_STATE:
        Q_EMIT focusStateChanged(focusName(msg.i[0]));
        break;
    case OCAM_PHOTO: {
        QByteArray jpeg(msg.i[0], Qt::Uninitialized);
        const bool read = fd >= 0 && pread(fd, jpeg.data(), size_t(jpeg.size()), 0) == jpeg.size();
        qInfo("basic photo: %d bytes%s, %d pending", msg.i[0], read ? "" : " (unreadable)", pendingPhotos_);
        if (read && dualPhoto_) {
            dualPhotoPart(jpeg, false);
            break;
        }
        if (pendingPhotos_ > 0)
            --pendingPhotos_;
        if (streaming_)
            Q_EMIT streamingChanged(QStringLiteral("preview"));
        dualPhoto_ = false;
        if (read)
            Q_EMIT photoReady(StillWriter::tagSoftware(jpeg, video_ ? QStringLiteral("Omarchy Camera (video)")
                                                                    : QStringLiteral("Omarchy Camera (basic)")));
        else
            Q_EMIT stillFailed(QStringLiteral("The photo could not be read"));
        break;
    }
    case OCAM_RAW: {
        QByteArray raw(msg.i[0], Qt::Uninitialized);
        if (fd >= 0 && msg.i[0] > 0 && pread(fd, raw.data(), size_t(raw.size()), 0) == raw.size())
            Q_EMIT rawReady(raw);
        break;
    }
    case OCAM_ERROR: {
        const QString text = QString::fromUtf8(msg.text, int(strnlen(msg.text, sizeof(msg.text))));
        qInfo("camera bridge error: %s (%d pending, waiting %d)", qPrintable(text), pendingPhotos_, apsWaiting_);
        if (apsWaiting_) {
            apsWaiting_ = apsRestore_ = false;
            disconnectBridge({});
            finishAps({}, text);
            Q_EMIT failed(text);
            break;
        }
        if (pendingPhotos_ > 0) {
            --pendingPhotos_;
            if (streaming_)
                Q_EMIT streamingChanged(QStringLiteral("preview"));
            Q_EMIT stillFailed(text);
        } else {
            Q_EMIT failed(text);
        }
        break;
    }
    default:
        break;
    }
    if (fd >= 0)
        ::close(fd);
}

// The app's front camera (dual view's second), or -1
int StockCamera::frontIndex() const
{
    for (size_t i = 0; i < cameras_.size(); ++i)
        if (cameras_[i].front)
            return int(i);
    return -1;
}

void StockCamera::setDualView(int layout, bool mirror)
{
    dualLayout_ = dual_ && (layout == DualCompose::PictureInPicture || layout == DualCompose::Split) ? layout : 0;
    dualMirror_ = mirror;
    updateDual();
}

void StockCamera::requeueDual(const CameraFrame &frame)
{
    if (dual_)
        dual_->requeue(frame);
}

// Dual view's second camera runs while the back records video at 1080p
// (the provider's concurrent pair, checked at those sizes; see the docs).
void StockCamera::updateDual()
{
    if (!dual_)
        return;
    const int front = frontIndex();
    const bool wanted = dualLayout_ && video_ && streaming_ && index_ >= 0 && front >= 0 &&
                        !cameras_[size_t(index_)].front && !videoFrames_ && videoSize_ == QSize(1920, 1080);
    if (wanted && !dual_->running()) {
        dualRotation_ = cameras_[size_t(front)].orientation;
        if (!dual_->start(cameras_[size_t(front)].bridgeIndex, QSize(1440, 1080)))
            Q_EMIT dualChanged(false, 0);
    } else if (!wanted && dual_->running()) {
        dual_->stop();
        if (dualPhoto_) {
            dualPhoto_ = false;
            pendingPhotos_ = std::max(0, pendingPhotos_ - 1);
            Q_EMIT stillFailed(QStringLiteral("The second camera stopped"));
        }
        Q_EMIT dualChanged(false, 0);
    }
}

// Dual view: the second camera's newest frame drawn into this video frame
// before it is recorded (DualCompose, as the phone was held at the start).
void StockCamera::composeDual(int buffer, int fd)
{
    DualCamera::Picture front;
    uchar *data = const_cast<uchar *>(mapVideo(buffer, fd));
    if (!data || videoReadOnly_.count(buffer) || videoFrames_ || !dual_->latest(&front))
        return;
    constexpr quint32 nv21 = 0x3132564e;	// DRM 'N', 'V', '2', '1'
    const DualCompose::Picture into{ data, videoSize_, videoStride_, videoUvOffset_, videoFourcc_ == nv21 };
    const DualCompose::Picture second{ const_cast<uchar *>(front.data), front.size, front.stride, front.uvOffset,
                                       front.fourcc == nv21 };
    dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_RW };
    ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
    dma_buf_sync read = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
    ioctl(front.fd, DMA_BUF_IOCTL_SYNC, &read);
    DualCompose::compose(into, dualRecordRotation_, second, dualFrontTurn_, dualMirror_, dualLayout_, dualScratch_);
    read.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    ioctl(front.fd, DMA_BUF_IOCTL_SYNC, &read);
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_RW;
    ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
}

// One of a dual photo's two JPEGs (the back's, or the front's): with both,
// the front's picture laid into the back's, off this thread. The result
// keeps the back's metadata, its pixels turned back to the back JPEG's
// own orientation (its EXIF says the same).
void StockCamera::dualPhotoPart(const QByteArray &jpeg, bool front)
{
    if (!dualPhoto_)
        return;
    (front ? dualFrontJpeg_ : dualBackJpeg_) = jpeg;
    if (dualBackJpeg_.isEmpty() || dualFrontJpeg_.isEmpty())
        return;
    dualPhoto_ = false;
    const QByteArray back = dualBackJpeg_, second = dualFrontJpeg_;
    dualBackJpeg_.clear();
    dualFrontJpeg_.clear();
    const int layout = dualLayout_;
    const bool mirror = dualMirror_;
    QtConcurrent::run([back, second, layout, mirror]() -> QByteArray {
        QBuffer backBuffer, frontBuffer;
        backBuffer.setData(back);
        frontBuffer.setData(second);
        QImageReader backReader(&backBuffer, "jpeg"), frontReader(&frontBuffer, "jpeg");
        backReader.setAutoTransform(true);
        frontReader.setAutoTransform(true);
        const QImageIOHandler::Transformations turned = backReader.transformation();
        const QImage upright = backReader.read();
        QImage selfie = frontReader.read();
        if (upright.isNull() || selfie.isNull())
            return {};
        if (mirror)
            selfie = std::move(selfie).flipped(Qt::Horizontal);
        QImage out = DualCompose::composeImages(upright, selfie, layout);
        // back as the back JPEG keeps its pixels
        if (turned == QImageIOHandler::TransformationRotate90)
            out = out.transformed(QTransform().rotate(270));
        else if (turned == QImageIOHandler::TransformationRotate180)
            out = out.transformed(QTransform().rotate(180));
        else if (turned == QImageIOHandler::TransformationRotate270)
            out = out.transformed(QTransform().rotate(90));
        QBuffer encoded;
        encoded.open(QIODevice::WriteOnly);
        QImageWriter writer(&encoded, "jpeg");
        writer.setQuality(93);
        if (!writer.write(out))
            return {};
        return StillWriter::withMetadataOf(encoded.data(), back);
    }).then(this, [this](const QByteArray &jpeg) {
        pendingPhotos_ = std::max(0, pendingPhotos_ - 1);
        if (jpeg.isEmpty())
            Q_EMIT stillFailed(QStringLiteral("The dual view photo could not be made"));
        else
            Q_EMIT photoReady(StillWriter::tagSoftware(jpeg, QStringLiteral("Omarchy Camera (dual view)")));
    });
}

void StockCamera::setLivePhoto(bool on)
{
    live_ = on;
    if (!on) {
        liveRing_.clear();
        finishLive(true);
    }
}

namespace {

qint64 steadyNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

// A clip's moment: 2 s before the shutter, and after it until the viewfinder
// pauses (stock processing takes the sensor's frames for its burst; the
// clip ends there rather than jump) or 1.5 s
constexpr qint64 kLiveBeforeNs = 2000000000, kLiveAfterNs = 1500000000, kLiveGapNs = 250000000;

} // namespace

// Live photos: a copy of each viewfinder frame (as NV12, the encoder's)
// while on, the last 1.6 s of them kept; each shot's clip takes them on.
void StockCamera::liveFrame(const CameraFrame &frame)
{
    // OMARCHY_CAMERA_FPS_LOG=1: the viewfinder's frames a second and the
    // longest gap between two, every two seconds.
    static const bool fpsLog = qgetenv("OMARCHY_CAMERA_FPS_LOG") == "1";
    if (fpsLog) {
        static QElapsedTimer window, gap;
        static int frames = 0;
        static qint64 longest = 0;
        if (!window.isValid()) { window.start(); gap.start(); }
        longest = std::max(longest, gap.restart());
        if (++frames, window.elapsed() >= 2000) {
            qInfo("viewfinder: %.1f fps, longest gap %lld ms, %dx%d",
                         frames * 1000.0 / window.elapsed(), static_cast<long long>(longest),
                         frame.size.width(), frame.size.height());
            window.restart();
            frames = 0;
            longest = 0;
        }
    }
    constexpr quint32 nv12 = 0x3231564e, nv21 = 0x3132564e;
    if (!live_ || frame.fd < 0 || frame.size.isEmpty() || (frame.fourcc != nv12 && frame.fourcc != nv21) ||
        qint64(frame.size.width()) * frame.size.height() > 4096 * 3072)
        return;
    const int width = frame.size.width() & ~1, height = frame.size.height() & ~1;
    const size_t length = frame.offset + frame.length;
    void *map = mmap(nullptr, length, PROT_READ, MAP_SHARED, frame.fd, 0);
    if (map == MAP_FAILED)
        return;
    QByteArray copy(qsizetype(width) * height * 3 / 2, Qt::Uninitialized);
    dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
    ioctl(frame.fd, DMA_BUF_IOCTL_SYNC, &sync);
    const auto *base = static_cast<const uchar *>(map) + frame.offset;
    auto *to = reinterpret_cast<uchar *>(copy.data());
    for (int y = 0; y < height; ++y)
        std::memcpy(to + size_t(y) * width, base + size_t(y) * frame.stride, size_t(width));
    for (int y = 0; y < height / 2; ++y) {
        const uchar *row = base + frame.uvOffset + size_t(y) * frame.stride;
        uchar *out = to + size_t(width) * height + size_t(y) * width;
        if (frame.fourcc == nv12) {
            std::memcpy(out, row, size_t(width));
        } else {
            for (int x = 0; x < width; x += 2) {
                out[x] = row[x + 1];
                out[x + 1] = row[x];
            }
        }
    }
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    ioctl(frame.fd, DMA_BUF_IOCTL_SYNC, &sync);
    munmap(map, length);
    // One clip has one size: a new size starts the frames afresh
    if (liveSize_ != QSize(width, height)) {
        liveRing_.clear();
        finishLive(true);
        liveSize_ = QSize(width, height);
    }
    const qint64 now = steadyNs();
    liveRing_.push_back({ copy, now });
    while (now - liveRing_.front().ns > kLiveBeforeNs + 100000000)
        liveRing_.pop_front();
    for (LiveShot &shot : liveShots_)
        if (now <= shot.shutterNs + kLiveAfterNs && !shot.paused) {
            if (!shot.frames.empty() && now > shot.shutterNs && now - shot.frames.back().ns > kLiveGapNs)
                shot.paused = true;
            else
                shot.frames.push_back(liveRing_.back());
        }
    finishLive(false);
}

// A shutter: its clip starts with the frames of the last 1.5 s.
void StockCamera::liveShutter()
{
    std::shared_ptr<LiveClip> clip = std::move(nextLive_);
    if (!clip)
        return;
    if (!live_ || liveRing_.empty() || index_ < 0) {
        clip->finish({}, 0);
        return;
    }
    LiveShot shot;
    shot.clip = std::move(clip);
    shot.shutterNs = steadyNs();
    shot.rotation = heldRotation(cameras_[size_t(index_)].orientation, cameras_[size_t(index_)].front);
    for (const VideoRecorder::ClipFrame &frame : liveRing_)
        if (shot.shutterNs - frame.ns <= kLiveBeforeNs)
            shot.frames.push_back(frame);
    liveShots_.push_back(std::move(shot));
    // Without frames after it (the viewfinder stopped), with what came
    QTimer::singleShot(4000, this, [this] { finishLive(false); });
}

// The clips whose frames are all in (all: every one now), encoded off this
// thread; one with too few frames finishes empty.
void StockCamera::finishLive(bool all)
{
    const qint64 now = steadyNs();
    while (!liveShots_.empty()) {
        LiveShot &first = liveShots_.front();
        const bool complete = first.paused || (!first.frames.empty() &&
                                               first.frames.back().ns >= first.shutterNs + kLiveAfterNs - 50000000);
        if (!all && !complete && now - first.shutterNs < 3500000000LL)
            break;
        LiveShot shot = std::move(first);
        liveShots_.pop_front();
        if (shot.frames.size() < 10) {
            shot.clip->finish({}, 0);
            continue;
        }
        // On a pool of their own, one at a time (the photo's save waits for
        // its clip on the global pool; the encoder takes one at a time too)
        static QThreadPool *encoders = [] {
            auto *pool = new QThreadPool;
            pool->setMaxThreadCount(1);
            return pool;
        }();
        const QSize size = liveSize_;
        encoders->start([shot = std::move(shot), size]() {
            QByteArray mp4;
            QString error;
            if (!VideoRecorder::encodeClip(shot.frames, size, shot.rotation, &mp4, &error))
                qWarning().noquote() << "Live photo:" << error;
            shot.clip->finish(mp4, std::max<qint64>(0, (shot.shutterNs - shot.frames.front().ns) / 1000));
        });
    }
}
