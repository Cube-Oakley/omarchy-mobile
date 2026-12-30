#pragma once

#include "camerabackend.h"
#include "framequeue.h"
#include "rawmerge.h"
#include "videorecorder.h"

#include <QColor>
#include <QElapsedTimer>
#include <QImage>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include <QtQml/qqmlregistration.h>

#include <array>
#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include <libcamera/libcamera.h>

// What the photo writer needs to know about a still.
struct StillInfo {
    int rotation = 0;           // degrees clockwise to turn the frame upright
    qint64 exposureUs = 0;
    double analogueGain = 0.0;
    QString model;              // sensor model, from libcamera
    double zoom = 1.0;          // digital zoom: the photo is the centre 1/zoom of the frame
    double aspect = 0.0;        // long side / short side to cut the photo to (0: the frame's)
    bool mirror = false;        // turned left to right (a selfie as the preview showed it)
};

// How a photo is to be saved: its shape and whether it is mirrored.
struct PhotoShape {
    qreal aspect = 0.0;
    bool mirror = false;
    bool portrait = false;	// the background blurred (Portrait::apply())
    QVector<float> filter;	// a colour filter: 3x4 affine, row by row (empty: none)
    // Tilt-shift (TiltShift::apply()): the sharp band down the screen, and how
    // the phone was held
    bool tiltShift = false;
    qreal tiltCenter = 0.5, tiltHalfWidth = 0.1;
    int turn = 0;
    // An ID photo instead (IdPhoto::apply()): its background and size (mm)
    bool idPhoto = false;
    QRgb idBackground = 0xffffffff;
    QSizeF idSize;
    // A live photo's clip, which the backend makes (MotionPhoto)
    std::shared_ptr<LiveClip> live;
    bool watermark = false;	// Watermark::apply()
};

class CameraWorker;

// The camera as QML sees it: a preview for a Viewfinder, tap to focus, and
// full-resolution stills. It uses libcamera's public API only, so it works
// on any phone libcamera supports; board specifics live below libcamera.
// Where a phone's own camera stack runs as a service behind the camera
// bridge (stockbridge.h), that drives the camera instead (StockCamera).
class CameraSession : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(QString state READ state NOTIFY stateChanged)
    // See CameraBackend::processingChanged: shown so that a photo is never
    // quietly taken without the processing the camera usually gives it.
    Q_PROPERTY(QString processing READ processing NOTIFY processingChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    // The cameras, back ones first and the largest sensor first on each
    // side, so the main camera leads: [{model, location}], and the one in use.
    Q_PROPERTY(QVariantList cameras READ cameras NOTIFY camerasChanged)
    Q_PROPERTY(int cameraIndex READ cameraIndex WRITE setCameraIndex NOTIFY cameraChanged)
    Q_PROPERTY(QString cameraName READ cameraName NOTIFY cameraChanged)
    Q_PROPERTY(int rotation READ rotation NOTIFY cameraChanged)
    Q_PROPERTY(bool canFocus READ canFocus NOTIFY cameraChanged)
    Q_PROPERTY(QSize previewSize READ previewSize WRITE setPreviewSize NOTIFY previewSizeChanged)
    Q_PROPERTY(QString focusState READ focusState NOTIFY focusChanged)
    Q_PROPERTY(QPointF focusPoint READ focusPoint NOTIFY focusChanged)
    Q_PROPERTY(QString photoFolder READ photoFolder WRITE setPhotoFolder NOTIFY photoFolderChanged)
    Q_PROPERTY(QString lastPhoto READ lastPhoto NOTIFY lastPhotoChanged)
    // Photos taken but still being merged and saved.
    Q_PROPERTY(int pending READ pending NOTIFY pendingChanged)
    // Video: whether an encoder is installed, whether the camera is set up
    // for video (16:9, no photos) or photos, whether it is recording, and
    // the newest video saved.
    Q_PROPERTY(bool canRecord READ canRecord CONSTANT)
    Q_PROPERTY(bool video READ video WRITE setVideo NOTIFY videoChanged)
    Q_PROPERTY(QStringList photoModes READ photoModes NOTIFY photoModesChanged)
    Q_PROPERTY(QString photoMode READ photoMode WRITE setPhotoMode NOTIFY photoModeChanged)
    Q_PROPERTY(bool recording READ recording NOTIFY recordingChanged)
    Q_PROPERTY(QString lastVideo READ lastVideo NOTIFY lastVideoChanged)
    // Digital zoom on top of the lens (1 = none): the app scales the preview,
    // and photos keep the centre 1/zoom of the frame.
    Q_PROPERTY(qreal digitalZoom READ digitalZoom WRITE setDigitalZoom NOTIFY digitalZoomChanged)
    // The photos' shape, long side over short side (16/9, 1), cut from the
    // centre of the frame; 0 (the default) keeps the frame's own (4:3).
    // Each photo keeps the shape it was taken in.
    Q_PROPERTY(qreal photoAspect READ photoAspect WRITE setPhotoAspect NOTIFY photoAspectChanged)
    // Photos from a front camera saved as its preview shows them, mirrored
    // (stock's "mirror selfies"); else as the camera sees.
    Q_PROPERTY(bool mirrorFront READ mirrorFront WRITE setMirrorFront NOTIFY mirrorFrontChanged)
    // A camera that zooms itself, switching lenses on the way (a phone's own
    // camera stack): the app sets zoom between minZoom and maxZoom instead of
    // changing lenses and scaling the preview.
    Q_PROPERTY(bool hardwareZoom READ hardwareZoom NOTIFY zoomRangeChanged)
    Q_PROPERTY(qreal minZoom READ minZoom NOTIFY zoomRangeChanged)
    Q_PROPERTY(qreal maxZoom READ maxZoom NOTIFY zoomRangeChanged)
    Q_PROPERTY(qreal zoom READ zoom WRITE setZoom NOTIFY zoomChanged)
    // How the phone is held, degrees clockwise from upright (90: its left
    // edge up): photos and videos are tagged to show upright.
    Q_PROPERTY(int deviceRotation READ deviceRotation WRITE setDeviceRotation NOTIFY deviceRotationChanged)
    // The flash, on cameras whose entry in cameras says "flash": off, auto
    // or on for photos, torch for a steady light (video).
    Q_PROPERTY(QString flash READ flash WRITE setFlash NOTIFY flashChanged)
    // Pro mode, on cameras whose entry in cameras has "manual" (what they
    // take, and the ranges): the controls set by hand ("iso", "exposureNs",
    // "kelvin", "ev" in the camera's steps, "focus" in diopters), the rest
    // automatic. Photos are then the camera's own, not stock processing's
    // ("pro": true for that with everything automatic).
    Q_PROPERTY(QVariantMap manual READ manual WRITE setManual NOTIFY manualChanged)
    // Exposure compensation outside pro mode, in the camera's steps (its
    // "manual" entry's evStep, evMin to evMax), with automatic exposure and
    // the phone maker's processing kept.
    Q_PROPERTY(int exposureCompensation READ exposureCompensation WRITE setExposureCompensation
               NOTIFY exposureCompensationChanged)
    // Long exposure (video mode): recording blends this many milliseconds of
    // the video stream into one photo instead, "average" (silky water) or
    // "lighten" (light trails); 0 records video.
    Q_PROPERTY(int longExposure READ longExposure WRITE setLongExposure NOTIFY longExposureChanged)
    Q_PROPERTY(QString longExposureBlend READ longExposureBlend WRITE setLongExposureBlend
               NOTIFY longExposureChanged)
    // Panorama (video mode): recording stitches the video stream as the
    // phone pans into one photo; how far it has got (0 to 1) and which way
    // (1, -1; 0 not moving yet).
    Q_PROPERTY(bool panorama READ panorama WRITE setPanorama NOTIFY panoramaChanged)
    // Dual view (video mode, on a back camera that lists "dual"): the front
    // camera at once, laid into the recording and photos: "pip" (picture in
    // picture, top right), "split" (halves along the long side), "off". While
    // dualRunning its frames show in a Viewfinder with secondary, turned
    // dualRotation degrees clockwise (and mirrored with mirrorFront, as
    // recorded); dualPlacement() says where.
    Q_PROPERTY(QString dualView READ dualView WRITE setDualView NOTIFY dualViewChanged)
    Q_PROPERTY(bool dualRunning READ dualRunning NOTIFY dualViewChanged)
    Q_PROPERTY(int dualRotation READ dualRotation NOTIFY dualViewChanged)
    // Tilt-shift (photos): the miniature look, sharp across a band of the
    // screen (its centre and half its width, 0..1 down the screen), blurred
    // beyond it.
    Q_PROPERTY(bool tiltShift READ tiltShift WRITE setTiltShift NOTIFY tiltShiftChanged)
    Q_PROPERTY(qreal tiltShiftCenter READ tiltShiftCenter WRITE setTiltShiftCenter NOTIFY tiltShiftChanged)
    Q_PROPERTY(qreal tiltShiftWidth READ tiltShiftWidth WRITE setTiltShiftWidth NOTIFY tiltShiftChanged)
    // The viewfinder's picture at the last shutter, small and upright (a file
    // URL; empty before one): the thumbnail while that photo is processed,
    // as stock's shows it at once.
    Q_PROPERTY(QString quickThumbnail READ quickThumbnail NOTIFY quickThumbnailChanged)
    // The watermark under each photo (the phone's name, how it was taken)
    Q_PROPERTY(bool watermark READ watermark WRITE setWatermark NOTIFY watermarkChanged)
    // Live photos: each photo with its moving moment (1.5 s of the
    // viewfinder before the shutter and after it), as a motion photo
    // (IMG_*.MP.jpg; MotionPhoto).
    Q_PROPERTY(bool livePhoto READ livePhoto WRITE setLivePhoto NOTIFY livePhotoChanged)
    // 50 MP photos (stock's Hi-Res: Photo at 1x on the back camera, where
    // stock processing runs and the light allows it; 12 MP otherwise)
    Q_PROPERTY(bool hiRes READ hiRes WRITE setHiRes NOTIFY hiResChanged)
    // ID photo (photos, where Portrait's helper is set up): the person over
    // a plain idPhotoBackground, cut around head and shoulders to
    // idPhotoSize (millimetres) at 600 dpi.
    Q_PROPERTY(bool idPhoto READ idPhoto WRITE setIdPhoto NOTIFY idPhotoChanged)
    Q_PROPERTY(QColor idPhotoBackground READ idPhotoBackground WRITE setIdPhotoBackground NOTIFY idPhotoChanged)
    Q_PROPERTY(QSizeF idPhotoSize READ idPhotoSize WRITE setIdPhotoSize NOTIFY idPhotoChanged)
    // Portrait: each photo's background blurred around the person, by
    // portraitHelper (a command, see portrait-matte.py), strength 0..1.
    Q_PROPERTY(bool portrait READ portrait WRITE setPortrait NOTIFY portraitChanged)
    // A colour filter for photos: twelve numbers, a 3x4 affine matrix row by
    // row on RGB in 0..1 (empty: none); the viewfinder shows it the same way.
    Q_PROPERTY(QVariantList colorFilter READ colorFilter WRITE setColorFilter NOTIFY colorFilterChanged)
    // QR codes in the viewfinder, while scanCodes: the text of the one in
    // sight (empty: none).
    Q_PROPERTY(bool scanCodes READ scanCodes WRITE setScanCodes NOTIFY scanCodesChanged)
    Q_PROPERTY(QString code READ code NOTIFY codeChanged)
    Q_PROPERTY(QStringList portraitHelper MEMBER portraitHelper_ NOTIFY portraitChanged)
    Q_PROPERTY(qreal portraitStrength MEMBER portraitStrength_ NOTIFY portraitChanged)
    Q_PROPERTY(qreal panoramaProgress READ panoramaProgress NOTIFY panoramaChanged)
    Q_PROPERTY(int panoramaDirection READ panoramaDirection NOTIFY panoramaChanged)
    // What the camera exposes with now ("iso", "exposureNs", "kelvin" (0
    // unknown), "focus"), for pro mode's readout of the automatic values.
    Q_PROPERTY(QVariantMap exposure READ exposure NOTIFY exposureChanged)
    // Video mode's format, one of the camera's "videoFormats" (1080p30,
    // 1080p60, 4k30, 4k60), and stabilisation where it says "stabilization".
    Q_PROPERTY(QString videoQuality READ videoQuality WRITE setVideoQuality NOTIFY videoQualityChanged)
    Q_PROPERTY(bool stabilization READ stabilization WRITE setStabilization NOTIFY videoQualityChanged)
    // Stock's ultra steady (with stabilization, at 1080p30, where the camera
    // lists "ultraSteady"): a tighter crop for steadier handheld video.
    Q_PROPERTY(bool ultraSteady READ ultraSteady WRITE setUltraSteady NOTIFY videoQualityChanged)
    // Stock's night video (at 30 fps, where the camera lists "nightVideo"):
    // brighter, cleaner video in low light.
    Q_PROPERTY(bool nightVideo READ nightVideo WRITE setNightVideo NOTIFY videoQualityChanged)
    // Time-lapse (video mode): speed times faster than life, 15 to 1920 as
    // stock offers, at 30 fps without ultra steady or night video, silent;
    // 0 for ordinary video.
    Q_PROPERTY(int timeLapse READ timeLapse WRITE setTimeLapse NOTIFY videoQualityChanged)
    // "h264" or "hevc" (where hevcAvailable: the hardware encoder has it).
    Q_PROPERTY(QString videoCodec READ videoCodec WRITE setVideoCodec NOTIFY videoQualityChanged)
    Q_PROPERTY(bool hevcAvailable READ hevcAvailable CONSTANT)

public:
    explicit CameraSession(QObject *parent = nullptr);
    ~CameraSession() override;

    bool active() const { return active_; }
    void setActive(bool active);
    QString state() const { return state_; }
    QString processing() const { return processing_; }
    QString error() const { return error_; }
    QVariantList cameras() const { return cameras_; }
    int cameraIndex() const { return cameraIndex_; }
    void setCameraIndex(int index);
    QString cameraName() const { return cameraName_; }
    int rotation() const { return rotation_; }
    bool canFocus() const { return canFocus_; }
    QSize previewSize() const { return previewSize_; }
    void setPreviewSize(const QSize &size);
    QString focusState() const { return focusState_; }
    QPointF focusPoint() const { return focusPoint_; }
    QString photoFolder() const { return photoFolder_; }
    void setPhotoFolder(const QString &folder);
    QString lastPhoto() const { return lastPhoto_; }
    int pending() const { return pending_; }
    bool canRecord() const { return canRecord_; }
    bool video() const { return video_; }
    void setVideo(bool video);
    QStringList photoModes() const;
    QString photoMode() const { return photoMode_; }
    void setPhotoMode(const QString &mode);
    bool recording() const { return recording_; }
    QString lastVideo() const { return lastVideo_; }
    qreal digitalZoom() const { return digitalZoom_; }
    void setDigitalZoom(qreal zoom);
    qreal photoAspect() const { return photoAspect_; }
    void setPhotoAspect(qreal aspect);
    bool mirrorFront() const { return mirrorFront_; }
    void setMirrorFront(bool on);
    bool hardwareZoom() const { return maxZoom_ > 0; }
    qreal minZoom() const { return minZoom_; }
    qreal maxZoom() const { return maxZoom_; }
    qreal zoom() const { return zoom_; }
    void setZoom(qreal zoom);
    int deviceRotation() const { return deviceRotation_; }
    void setDeviceRotation(int degrees);
    QString flash() const { return flash_; }
    void setFlash(const QString &mode);
    QVariantMap manual() const { return manual_; }
    void setManual(const QVariantMap &manual);
    int exposureCompensation() const { return exposureCompensation_; }
    void setExposureCompensation(int steps);
    int longExposure() const { return longExposure_; }
    void setLongExposure(int milliseconds);
    QString longExposureBlend() const { return longExposureBlend_; }
    void setLongExposureBlend(const QString &blend);
    bool scanCodes() const { return scanCodes_; }
    void setScanCodes(bool on);
    QString code() const { return code_; }
    QVariantList colorFilter() const { return colorFilter_; }
    void setColorFilter(const QVariantList &filter);
    bool portrait() const { return portrait_; }
    void setPortrait(bool on);
    QString quickThumbnail() const { return quickThumbnail_; }
    bool watermark() const { return watermark_; }
    void setWatermark(bool on);
    bool livePhoto() const { return livePhoto_; }
    void setLivePhoto(bool on);
    bool hiRes() const { return hiRes_; }
    void setHiRes(bool on);
    // The clip of a motion photo, as a file for a VideoPlayer (empty if it
    // has none)
    Q_INVOKABLE QString motionClip(const QString &path) const;
    bool idPhoto() const { return idPhoto_; }
    void setIdPhoto(bool on);
    QColor idPhotoBackground() const { return idBackground_; }
    void setIdPhotoBackground(const QColor &color);
    QSizeF idPhotoSize() const { return idSize_; }
    void setIdPhotoSize(QSizeF millimetres);
    bool tiltShift() const { return tiltShift_; }
    void setTiltShift(bool on);
    qreal tiltShiftCenter() const { return tiltCenter_; }
    void setTiltShiftCenter(qreal center);
    qreal tiltShiftWidth() const { return tiltHalfWidth_; }
    void setTiltShiftWidth(qreal halfWidth);
    bool panorama() const { return panorama_; }
    void setPanorama(bool on);
    QString dualView() const { return dualView_; }
    void setDualView(const QString &layout);
    bool dualRunning() const { return dualRunning_; }
    int dualRotation() const { return dualRotation_; }
    // Where dual view's second picture goes in the first, both upright
    // (their sizes as shown): "second" and "first" (rects in 0..1 of the
    // first), "secondSource" and "firstSource" (the parts of each shown).
    Q_INVOKABLE QVariantMap dualPlacement(qreal width, qreal height, qreal secondWidth, qreal secondHeight) const;
    qreal panoramaProgress() const { return panoramaProgress_; }
    int panoramaDirection() const { return panoramaDirection_; }
    QVariantMap exposure() const { return exposure_; }
    QString videoQuality() const { return videoQuality_; }
    void setVideoQuality(const QString &quality);
    bool stabilization() const { return stabilization_; }
    bool ultraSteady() const { return ultraSteady_; }
    bool nightVideo() const { return nightVideo_; }
    int timeLapse() const { return timeLapse_; }
    QString videoCodec() const { return videoCodec_; }
    void setVideoCodec(const QString &codec);
    bool hevcAvailable() const { return VideoRecorder::hevcAvailable(); }
    void setStabilization(bool on);
    void setUltraSteady(bool on);
    void setNightVideo(bool on);
    void setTimeLapse(int speed);

    FrameQueue *frames() { return &frames_; }
    FrameQueue *dualFrames() { return &dualFrames_; }

    // x and y are 0..1 across the upright preview, as the user sees it.
    Q_INVOKABLE void focusAt(qreal x, qreal y);
    Q_INVOKABLE void resetFocus();
    Q_INVOKABLE void capture();
    // In video mode: video (videoQuality where the camera offers it, else
    // 1080p) with sound into the photo folder, until stopRecording(); slow
    // motion (slowN) without sound, played back at 30 fps.
    Q_INVOKABLE void startRecording();
    Q_INVOKABLE void stopRecording();

Q_SIGNALS:
    void activeChanged();
    void stateChanged();
    void processingChanged();
    void camerasChanged();
    void cameraChanged();
    void previewSizeChanged();
    void focusChanged();
    void photoFolderChanged();
    void lastPhotoChanged();
    void pendingChanged();
    void frameReady();
    void photoSaved(const QString &path);
    // Pro mode's RAW of a photo, as a DNG beside it.
    void rawSaved(const QString &path);
    void photoFailed(const QString &reason);
    void videoChanged();
    void photoModesChanged();
    void photoModeChanged();
    void recordingChanged();
    void lastVideoChanged();
    void videoSaved(const QString &path);
    void videoFailed(const QString &reason);
    void digitalZoomChanged();
    void photoAspectChanged();
    void mirrorFrontChanged();
    void zoomRangeChanged();
    void zoomChanged();
    void deviceRotationChanged();
    void flashChanged();
    void manualChanged();
    void exposureCompensationChanged();
    void longExposureChanged();
    void panoramaChanged();
    void dualViewChanged();
    // A frame from dual view's second camera
    void dualFrameReady();
    void portraitChanged();
    void tiltShiftChanged();
    void idPhotoChanged();
    void livePhotoChanged();
    void hiResChanged();
    void watermarkChanged();
    void quickThumbnailChanged();
    void colorFilterChanged();
    void scanCodesChanged();
    void codeChanged();
    void exposureChanged();
    void videoQualityChanged();

private:
    void setState(const QString &state, const QString &error = {});
    void writeStill(QImage image, StillInfo info);
    void writeJpeg(QByteArray jpeg, PhotoShape shape);
    void mergeBurst(std::shared_ptr<std::vector<RawFrame>> frames, RawLayout layout,
                    int rotation, QString model, PhotoShape shape);
    PhotoShape takeShape();
    void finishPhoto(const QString &result);

    FrameQueue frames_;
    FrameQueue dualFrames_;
    QString dualView_ = QStringLiteral("off");
    bool dualRunning_ = false;
    int dualRotation_ = 0;
    void applyDualView();
    qreal digitalZoom_ = 1.0;
    qreal minZoom_ = 0.0, maxZoom_ = 0.0, zoom_ = 1.0;
    // The digital zoom when the photo being saved was taken.
    qreal captureZoom_ = 1.0;
    qreal photoAspect_ = 0.0;
    bool mirrorFront_ = false;
    // The shape of each photo in flight, oldest first (each ends in one
    // still, JPEG, burst or failure, in order).
    std::deque<PhotoShape> captureShapes_;
    int deviceRotation_ = 0;
    QString flash_ = QStringLiteral("off");
    QVariantMap manual_, exposure_;
    int exposureCompensation_ = 0;
    int longExposure_ = 0;
    QString longExposureBlend_ = QStringLiteral("average");
    bool panorama_ = false;
    bool portrait_ = false;
    bool tiltShift_ = false;
    qreal tiltCenter_ = 0.5, tiltHalfWidth_ = 0.1;
    bool livePhoto_ = false;
    bool hiRes_ = false;
    bool watermark_ = false;
    QString quickThumbnail_;
    int quickCount_ = 0;
    void snapshotThumbnail(bool mirror);
    bool idPhoto_ = false;
    QColor idBackground_ = Qt::white;
    QSizeF idSize_ = QSizeF(35, 45);
    QVariantList colorFilter_;
    bool scanCodes_ = false, codeBusy_ = false;
    QString code_;
    QElapsedTimer codeClock_, codeSeen_;
    void scanFrame();
    QStringList portraitHelper_;
    qreal portraitStrength_ = 0.5;
    qreal panoramaProgress_ = 0;
    int panoramaDirection_ = 0;
    QString videoQuality_ = QStringLiteral("1080p30");
    bool stabilization_ = true;
    bool ultraSteady_ = false;
    bool nightVideo_ = false;
    int timeLapse_ = 0;
    QString videoCodec_ = QStringLiteral("h264");
    void sendVideoFormat();
    QThread thread_;
    CameraBackend *worker_ = nullptr;
    bool active_ = false;
    bool opened_ = false;
    QString state_ = QStringLiteral("off");
    QString error_;
    QVariantList cameras_;
    int cameraIndex_ = 0;
    QString cameraName_;
    int rotation_ = 0;
    bool canFocus_ = false;
    QSize previewSize_{1440, 1080};
    QString focusState_ = QStringLiteral("idle");
    QPointF focusPoint_{-1, -1};
    QString photoFolder_;
    QString lastPhoto_;
    int pending_ = 0;
    bool canRecord_ = false;
    bool video_ = false;
    QString photoMode_ = QStringLiteral("common");
    QString processing_;
    bool recording_ = false;
    QString lastVideo_;
};

// Owns libcamera. Every libcamera call except queueRequest() happens on this
// object's thread; completed requests arrive on libcamera's own thread, and
// bursts end there (burstDone).
class CameraWorker : public CameraBackend
{
    Q_OBJECT

public:
    explicit CameraWorker(FrameQueue *frames);
    ~CameraWorker() override;

    void open(int index) override;
    void close() override;
    void startPreview(QSize size) override;
    void stopPreview() override;
    void setFocusWindow(QPointF framePoint, bool enabled) override;
    void capture() override;
    void requeue(const CameraFrame &frame) override;
    void setVideo(bool video) override;
    void startRecording(const QString &folder) override;
    void stopRecording() override;
    bool canRecord() const override { return VideoRecorder::available(); }
    void setVideoCodec(bool hevc) override { recorder_.setHevc(hevc); }
    void setVideoFormat(QSize, int, int, bool, int lapse) override { recorder_.setTimeLapse(lapse); }

private:
    enum Mode { Off, Preview, Still };

    void release();
    bool configure(libcamera::StreamRole role, QSize size, unsigned int buffers, bool withRaw);
    bool startStream(const libcamera::ControlList &initial);
    void stopStream();
    void queue(libcamera::Request *request);
    void onRequestCompleted(libcamera::Request *request);
    void handleStill(libcamera::Request *request, const libcamera::FrameBuffer *buffer);
    void finishStill(const QImage &image, qint64 exposureUs, double gain);
    libcamera::ControlList focusControls() const;
    void captureBurst();
    void keepBurstFrame(libcamera::Request *request, const libcamera::FrameBuffer *raw);
    void dumpBurstFrame(libcamera::Request *request, const RawFrame &frame);
    void recordFrame(libcamera::Request *request, const libcamera::FrameBuffer *buffer);
    void unmapFrames();

    FrameQueue *frames_;
    std::unique_ptr<libcamera::CameraManager> manager_;
    std::vector<std::shared_ptr<libcamera::Camera>> cameras_;
    std::shared_ptr<libcamera::Camera> camera_;
    std::unique_ptr<libcamera::CameraConfiguration> config_;
    std::unique_ptr<libcamera::FrameBufferAllocator> allocator_;
    std::vector<std::unique_ptr<libcamera::Request>> requests_;
    libcamera::Stream *stream_ = nullptr;
    // The sensor's raw frames, alongside the preview where the pipeline
    // offers them, for merged stills without reconfiguring.
    libcamera::Stream *rawStream_ = nullptr;
    RawLayout rawLayout_;
    libcamera::ControlList pending_;
    bool pendingSet_ = false;

    std::atomic<quint64> generation_{0};
    std::atomic<int> mode_{Off};
    std::atomic<bool> stillTaken_{false};
    std::atomic<float> lensPosition_{-1.0f};
    std::atomic<int> focusState_{-1};
    std::atomic<double> totalGain_{1.0};
    // Whether frames carry the white balance and colour matrix the merge
    // needs to render raw frames the way the image processor does.
    std::atomic<bool> rawRenderable_{false};
    std::atomic<int> burstWanted_{0};
    // Until autofocus stops scanning (or kBurstFocusWait passes), the burst
    // keeps no frames; the deadline is steady_clock nanoseconds.
    std::atomic<bool> burstWaitsForFocus_{false};
    std::atomic<qint64> burstFocusDeadline_{0};
    // Burst frames, filled on libcamera's thread while burstWanted_ counts down.
    std::shared_ptr<std::vector<RawFrame>> burst_;

    // Still capture, touched only from libcamera's thread while streaming.
    int stillFrames_ = 0;
    qint64 lastExposure_ = -1;
    double lastGain_ = -1.0;
    std::array<float, 2> lastColour_{ -1.0f, -1.0f };
    int stableFrames_ = 0;

    QSize previewSize_;
    QSize streamSize_;
    unsigned int stride_ = 0;
    quint32 fourcc_ = 0;
    libcamera::Rectangle activeArea_;
    int rotation_ = 0;
    bool front_ = false;
    bool canFocus_ = false;
    QString model_;
    bool focusWindow_ = false;
    QPointF focusPoint_;
    // Video: the preview is set up for recording, and frames go to the
    // recorder from libcamera's thread while recordingFrames_ is set.
    bool video_ = false;
    VideoRecorder recorder_;
    std::atomic<bool> recordingFrames_{false};
    // Frame buffers mapped for the recorder, by dma-buf fd: address, length.
    std::unordered_map<int, std::pair<void *, size_t>> maps_;
};
