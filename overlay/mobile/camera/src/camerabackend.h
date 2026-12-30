#pragma once

#include "framequeue.h"
#include "rawmerge.h"

#include <QByteArray>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QWaitCondition>
#include <QPointF>
#include <QSize>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

// A live photo's clip, made by the backend for one photo and waited for where
// the photo is saved: an MP4 (empty if none could be made) and where in it
// the photo was taken.
struct LiveClip {
    void finish(const QByteArray &clip, qint64 presentationUs)
    {
        QMutexLocker hold(&mutex_);
        mp4 = clip;
        atUs = presentationUs;
        finished_ = true;
        done_.wakeAll();
    }
    // Whether it is finished, after waiting up to ms
    bool wait(int ms)
    {
        QMutexLocker hold(&mutex_);
        if (!finished_)
            done_.wait(&mutex_, ms);
        return finished_;
    }
    QByteArray mp4;
    qint64 atUs = 0;

private:
    QMutex mutex_;
    QWaitCondition done_;
    bool finished_ = false;
};

// What drives the camera for a CameraSession, on the session's camera thread:
// libcamera (CameraWorker), or a camera HAL run as a service behind the
// camera bridge (StockCamera). Every call comes on that thread.
class CameraBackend : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    // Opens cameras()[index] of the ordered list, releasing another one.
    virtual void open(int index) = 0;
    virtual void close() = 0;
    virtual void startPreview(QSize size) = 0;
    virtual void stopPreview() = 0;
    virtual void setFocusWindow(QPointF framePoint, bool enabled) = 0;
    virtual void capture() = 0;
    virtual void requeue(const CameraFrame &frame) = 0;
    virtual void setVideo(bool video) = 0;
    // Optional still modes advertised by each camera's "photoModes" entry.
    virtual void setPhotoMode(const QString &) {}
    virtual void startRecording(const QString &folder) = 0;
    virtual void stopRecording() = 0;
    // The camera's own zoom, where it has one (see zoomRange()).
    virtual void setZoom(double) {}
    // The flash: 0 off, 1 auto, 2 on (photos), 3 a steady light, on cameras
    // that list "flash" in camerasFound().
    virtual void setFlash(int) {}
    // Video mode's stream: size, frames a second, stabilisation (0 off, 1 on,
    // 2 ultra steady) and night video, on cameras that list them in
    // camerasFound() ("videoFormats", "stabilization", "ultraSteady",
    // "nightVideo"); others record what they always do. The time-lapse
    // speed (0: none) goes to the recorder, and to the camera where it lists
    // "timeLapse" (stock's time-lapse session).
    virtual void setVideoFormat(QSize, int, int, bool, int) {}
    // HEVC instead of H.264 for the next recording, where it is installed.
    virtual void setVideoCodec(bool) {}
    // Pro mode's controls, on cameras that list "manual" in camerasFound():
    // those set by hand ("iso", "exposureNs", "kelvin", "ev" in the camera's
    // steps, "focus" in diopters), the others automatic; empty: all
    // automatic. Photos then come from the camera alone, not stock's
    // processing; "pro": true asks for that with everything automatic too.
    virtual void setManual(const QVariantMap &) {}
    // Exposure compensation outside pro mode (the camera's steps, see its
    // "manual" entry's evStep), kept with the phone maker's processing.
    virtual void setExposureCompensation(int) {}
    // Long exposure (video mode): recording blends this many milliseconds
    // of the video stream into one photo (stillCaptured), the frames
    // averaged (blend 0) or the brightest kept (1); 0 records video.
    virtual void setLongExposure(int, int) {}
    // Panorama (video mode): recording stitches the video stream as the
    // phone pans into one photo (stillCaptured), progress as it goes.
    virtual void setPanorama(bool) {}
    // Dual view (video mode, on cameras that list "dual" in camerasFound()):
    // the front camera at once with the back, its picture laid into the
    // recording and photos (DualCompose's layouts: 1 picture in picture, 2
    // split; 0 off), mirrored as a selfie with mirror. Its frames go to the
    // queue the backend was made with, and come back through requeueDual().
    virtual void setDualView(int, bool) {}
    virtual void requeueDual(const CameraFrame &) {}
    // Live photos (photo mode): while on, the viewfinder's last frames are
    // kept, and the next capture() makes this clip too from the frames
    // around its shutter; a backend without them finishes it empty.
    virtual void setLivePhoto(bool) {}
    // 50 MP photos (Photo at 1x on a back camera that reads out at full
    // resolution, as stock's Hi-Res): a backend without them takes its own.
    virtual void setHiRes(bool) {}
    virtual void setLiveClip(std::shared_ptr<LiveClip> clip)
    {
        if (clip)
            clip->finish({}, 0);
    }
    // How the phone is held: degrees clockwise from upright (90: its left
    // edge up), as Android counts. Photos and videos are tagged to match.
    void setDeviceRotation(int degrees) { deviceRotation_ = ((degrees % 360) + 360) % 360; }
    virtual bool canRecord() const = 0;

    // Called on the camera's thread with a finished burst (libcamera).
    std::function<void(std::shared_ptr<std::vector<RawFrame>>, RawLayout, int, QString)> burstDone;

Q_SIGNALS:
    void camerasFound(const QVariantList &cameras);
    void opened(int index, const QString &name, int rotation, bool canFocus);
    // A camera that zooms itself (switching lenses on the way), between min
    // and max; 0, 0 when the app zooms digitally.
    void zoomRange(double min, double max);
    void failed(const QString &message);
    void streamingChanged(const QString &mode);
    void frameReady();
    void focusStateChanged(const QString &state);
    // What the camera exposes with now, for pro mode's readout: "iso",
    // "exposureNs", "kelvin" (0 unknown), "focus" (diopters).
    void exposureChanged(const QVariantMap &exposure);
    void stillCaptured(const QImage &image, int rotation, qint64 exposureUs,
                       double gain, const QString &model);
    // A finished JPEG from a camera that makes its own photos.
    void photoReady(const QByteArray &jpeg);
    // A photo's RAW beside it, from a camera bridge (struct ocam_raw, see
    // stockbridge.h): Pro mode's "raw".
    void rawReady(const QByteArray &raw);
    // A panorama's progress (0 to 1) and the way it pans (1, -1; 0 not yet).
    void panoramaProgress(double progress, int direction);
    // Dual view's second camera runs, its frames shown upright turned
    // rotation degrees clockwise; or it stopped.
    void dualChanged(bool running, int rotation);
    // A frame from dual view's second camera (in its queue)
    void dualFrameReady();
    // Which processing the next photo gets, where a camera has a choice:
    // "stock" (the phone maker's own multi-frame processing), "starting"
    // (that processing is warming up; a shot waits for it) or "basic" (the
    // camera driver's single photo); empty where there is no choice.
    void processingChanged(const QString &processing);
    void burstStarted();
    void stillFailed(const QString &message);
    // A video ended: path empty on failure, with the reason in error.
    void recordingStopped(const QString &path, const QString &error);

protected:
    // The turn (degrees clockwise) that shows a picture upright, from the one
    // that does with the phone upright: a back camera turns with the phone, a
    // front one, facing the other way, against it (Android's rule).
    int heldRotation(int uprightRotation, bool front) const
    {
        const int turn = front ? uprightRotation - deviceRotation_ : uprightRotation + deviceRotation_;
        return ((turn % 360) + 360) % 360;
    }

private:
    std::atomic<int> deviceRotation_{0};   // read on libcamera's thread too
};
