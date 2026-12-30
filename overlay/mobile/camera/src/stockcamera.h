#pragma once

#include "camerabackend.h"
#include "dualcamera.h"
#include "framemotion.h"
#include "hyperwarp.h"
#include "gpuawake.h"
#include "longexposure.h"
#include "panorama.h"
#include "videorecorder.h"

#include <QElapsedTimer>
#include <QSize>
#include <QString>

#include <deque>
#include <map>
#include <memory>
#include <set>
#include <vector>

class QSocketNotifier;
class QTimer;
class StockApsJob;
struct ocam_msg;

// A phone's own camera stack, run as a service behind the camera bridge
// (stockbridge.h): the OnePlus 13's stock camera HAL in its lab. The bridge
// sends viewfinder frames as NV21 dma-bufs, focuses, zooms (switching lenses
// itself) and makes the photos, JPEGs with the stack's own processing.
// Lives on the session's camera thread; the socket is read there.
class StockCamera : public CameraBackend
{
    Q_OBJECT

public:
    // dualFrames: dual view's second camera's (setDualView())
    explicit StockCamera(FrameQueue *frames, FrameQueue *dualFrames = nullptr);
    ~StockCamera() override;

    // Whether a bridge is there to talk to.
    static bool available();

    void open(int index) override;
    void close() override;
    void startPreview(QSize size) override;
    void stopPreview() override;
    void setFocusWindow(QPointF framePoint, bool enabled) override;
    void capture() override;
    void requeue(const CameraFrame &frame) override;
    void setVideo(bool video) override;
    void setPhotoMode(const QString &mode) override;
    void startRecording(const QString &folder) override;
    void stopRecording() override;
    void setZoom(double zoom) override;
    void setFlash(int mode) override;
    void setManual(const QVariantMap &manual) override;
    void setExposureCompensation(int steps) override;
    void setLongExposure(int milliseconds, int blend) override;
    void setPanorama(bool on) override { panorama_ = on; }
    void setDualView(int layout, bool mirror) override;
    void requeueDual(const CameraFrame &frame) override;
    void setLivePhoto(bool on) override;
    void setHiRes(bool on) override;
    void setLiveClip(std::shared_ptr<LiveClip> clip) override { nextLive_ = std::move(clip); }
    void setVideoFormat(QSize size, int fps, int stabilization, bool night, int lapse) override;
    void setVideoCodec(bool hevc) override { recorder_.setHevc(hevc); }
    bool canRecord() const override { return VideoRecorder::available(); }

private:
    struct Camera {
        int bridgeIndex = 0;
        bool front = false;
        int orientation = 0;
        bool canFocus = false;
        bool logical = false;
        bool flash = false;
        bool closeAck = false;
        bool video4k = false, video60 = false, stabilize = false, night = false, lapse = false;
        bool video8k = false;
        bool raw = false;	// photos can come with their RAW (OCAM_HAS_RAW)
        int slowMotion = 0;	// OCAM_VIDEO_120/240/480
        double zoomMin = 1, zoomMax = 1;
        double stockZoomMin = 0, stockZoomMax = 0;
        // Pro mode (OCAM_MANUAL_CAPS): the OCAM_MANUAL_* it takes, its ranges
        int manual = 0;
        int isoMin = 0, isoMax = 0, kelvinMin = 0, kelvinMax = 0, evMin = 0, evMax = 0;
        qint64 exposureMin = 0, exposureMax = 0;
        double focusMax = 0, evStep = 0;
        QString name;
    };

    bool connectBridge();
    void disconnectBridge(const QString &why);
    bool send(int type, std::initializer_list<int> ints = {}, std::initializer_list<float> floats = {});
    void readMessages();
    void handle(const ocam_msg &msg, int fd);
    void forgetBuffers();
    void record(int buffer, int fd, qint64 timestamp);
    static qint64 monotonic(qint64 timestamp);
    static bool zeroCopy();
    void captureAps(bool prewarm = false);
    void captureBasic();
    bool apsAvailable() const;
    bool apsSupported() const;
    bool stockSettings(const Camera &camera) const;
    void updateProcessing();
    void schedulePrewarm();
    void fireQueued();
    void finishAps(const QByteArray &jpeg, const QString &error);
    bool apsSettingsMatch() const;
    void endApsForSettings();
    bool stockPhotoZoom() const;
    void reportZoomRange();

    FrameQueue *frames_;
    int socket_ = -1;
    QSocketNotifier *notifier_ = nullptr;
    std::vector<Camera> cameras_;   // the app's order: back first
    int index_ = -1;                // the app's camera
    bool streaming_ = false;
    quint64 generation_ = 0;
    QSize size_;
    quint32 stride_ = 0, uvOffset_ = 0, fourcc_ = 0;
    std::map<int, int> fds_;        // the bridge's buffer number -> our dma-buf
    int pendingPhotos_ = 0;
    int flash_ = 0;
    // Pro mode's controls (OCAM_MANUAL): those in manualMask_ set by hand
    int manualMask_ = 0, manualIso_ = 0, manualKelvin_ = 0, manualEv_ = 0;
    qint64 manualExposure_ = 0;
    float manualFocus_ = 0;
    bool sendManual();
    StockApsJob *aps_ = nullptr;
    // 50 MP (Photo at 1x on the back camera, stock processing): the shots
    // that asked for it, until their photo comes
    bool hiRes_ = false;
    std::set<int> apsHiresShots_;
    // The last session, closing beside the next one's start (startNextBeside())
    StockApsJob *apsOld_ = nullptr;
    QTimer *prewarmTimer_ = nullptr;
    QTimer *queueWatchdog_ = nullptr;	// queued shots that never go (constructor)
    QString processing_;
    // Shutters pressed while stock processing warms up (or the session
    // restarts): taken in turn as soon as it is ready, never quietly as basic
    // photos. Stock's camera never refuses a shutter; a few may wait.
    int apsQueued_ = 0;
    static constexpr int kMaxQueued = 5;
    bool apsWaiting_ = false, apsRestore_ = false, focusPinned_ = false;
    bool apsPreviewActive_ = false;
    bool apsPrewarming_ = false;
    bool apsPrewarmFailed_ = false;
    // Stock sessions in a row that ended in an error without a photo: at
    // kMaxFailStreak stock processing stays off until the camera reopens
    // (a session failing at once must never restart in a loop).
    int apsFailStreak_ = 0;
    static constexpr int kMaxFailStreak = 3;
    bool apsPhotoDelivered_ = false;
    bool apsFocusPinned_ = false;
    // Stock chose a plan Omarchy cannot capture yet: that shot is taken as a
    // basic photo once the preview is back, and the same zoom and mode stay
    // basic for a while (the scene usually still wants that plan).
    bool apsBasicFallback_ = false;
    QElapsedTimer apsUnsupported_;
    // The session across all zooms planned the telephoto's feature 64 (bright
    // light after a live zoom; not ported): the telephoto has sessions of its
    // own for a while, opened at its zoom (they plan 63).
    QElapsedTimer apsTeleSplit_;
    bool teleMerged() const;
    double apsUnsupportedZoom_ = 0;
    QString apsUnsupportedMode_;
    QPointF focusPoint_, apsFocusPoint_;
    int apsCookie_ = 0, apsRotation_ = 0;
    int apsIndex_ = -1;	// the camera the stock session runs on
    bool apsFront_ = false;
    bool apsHiRes_ = false;	// the stock session is stock's Hi-Res (camera 2)
    QElapsedTimer apsHiresRefused_;	// a Hi-Res plan not ported: 12 MP sessions meanwhile
    double zoom_ = 1, apsZoom_ = 1;
    double apsLiveZoom_ = 1;	// the zoom the stock session last applied
    QString photoMode_ = QStringLiteral("common"), apsMode_;
    QSize apsPreviewSize_;
    // Video: the camera's own stream, recorded while recording_; the format
    // asked for (the bridge falls back to 1080p30) and the one it runs.
    bool video_ = false;
    QSize wantedVideoSize_ = QSize(1920, 1080);
    int wantedFps_ = 30;
    GpuAwake gpuAwake_;	// while a slow motion session runs
    int wantedStabilize_ = 1;
    bool wantedNight_ = false;
    bool wantedLapse_ = false;
    // Pro mode's RAW beside each photo ("raw" in setManual()); a session
    // opened for it says so in OPENED.
    bool wantedRaw_ = false;
    // Exposure compensation outside pro mode (steps), for the bridge's
    // preview and stock processing alike
    int photoEv_ = 0;
    // Long exposure: the video stream blended into a photo while "recording"
    int longMs_ = 0, longBlend_ = 0;
    LongExposure long_;
    QElapsedTimer longTimer_;
    void finishLongExposure();
    // Panorama: the video stream stitched while "recording"
    bool panorama_ = false;
    Panorama pano_;
    int panoFrames_ = 0;
    void finishPanorama();
    // Hyperlapse (a stabilised time-lapse): of each stretch of frames, the
    // one that moved least from the last kept one is recorded (held until
    // the stretch is over, the others given back at once).
    int lapseSpeed_ = 0;
    bool hyperlapse_ = false;
    struct Candidate {
        int buffer = -1, fd = -1;
        qint64 ns = 0;
        int cost = 0;
        FrameMotion::Profiles profiles;
    };
    Candidate best_;
    FrameMotion::Profiles kept_;
    // The kept frames' smoothed path; each is shifted onto it inside a crop
    // of kLapseMargin a side (hyperwarp.h), as stock's hyperlapse warps.
    HyperWarp::Path lapsePath_;
    static constexpr double kLapseMargin = 0.06;
    qint64 windowEnd_ = -1;
    void hyperlapseFrame(int buffer, int fd, qint64 timestamp);
    void flushHyperlapse(bool record);
    const uchar *mapVideo(int buffer, int fd);
    bool rawOpen_ = false;
    bool snapshot_ = false;	// video mode: photos while recording
    bool apsBridgeBack_ = false;	// preview reopened before the session ended
    bool apsDirectNext_ = false;	// the next stock session follows at once
    bool directNext() const;
    void startNextSession();
    StockApsJob *newApsJob();
    bool hiresShotWanted() const;
    bool hiresSession() const;
    void deliverPhoto(const QByteArray &jpeg, int shot);
    bool startNextBeside();
    int videoFps_ = 30;
    bool opening_ = false;          // OPEN sent, OPENED not back yet
    bool reopen_ = false;           // a new video format while opening
    bool recording_ = false;
    QSize videoSize_;
    quint32 videoStride_ = 0, videoUvOffset_ = 0, videoFourcc_ = 0;
    int videoFrames_ = 0;	// compressed video: frames in a buffer, each uvOffset bytes
    // Dual view (video mode): the front camera at once with the back,
    // through the bridge's second socket; its picture laid into each
    // recorded frame (DualCompose) and each photo (the two cameras' JPEGs
    // made one). dualRotation_ shows its frames upright with the phone
    // upright; the recording's turns (the back's, the front's) are taken
    // as it starts.
    DualCamera *dual_ = nullptr;
    int dualLayout_ = 0;
    bool dualMirror_ = true;
    int dualRotation_ = 0, dualRecordRotation_ = 0, dualFrontTurn_ = 0;
    std::vector<uchar> dualScratch_;
    bool dualPhoto_ = false;	// a dual photo's two JPEGs are coming
    QByteArray dualBackJpeg_, dualFrontJpeg_;
    int frontIndex() const;
    void updateDual();
    void composeDual(int buffer, int fd);
    void dualPhotoPart(const QByteArray &jpeg, bool front);
    // Live photos: the viewfinder's last frames (NV12 copies, about 2 s),
    // and each shot's clip, which the frames after its shutter complete (up
    // to 1.5 s, or until the viewfinder pauses, or a timeout).
    std::shared_ptr<LiveClip> nextLive_;
    std::deque<VideoRecorder::ClipFrame> liveRing_;
    QSize liveSize_;
    struct LiveShot {
        std::shared_ptr<LiveClip> clip;
        qint64 shutterNs = 0;
        int rotation = 0;
        bool paused = false;	// the viewfinder paused after the shutter
        std::vector<VideoRecorder::ClipFrame> frames;
    };
    std::deque<LiveShot> liveShots_;
    bool live_ = false;
    void liveFrame(const CameraFrame &frame);
    void liveShutter();
    void finishLive(bool all);
    std::map<int, int> videoFds_;
    std::map<int, std::pair<void *, size_t>> videoMaps_;   // by buffer number
    std::set<int> videoReadOnly_;	// mapped read-only: nothing drawn into them
    VideoRecorder recorder_;
};
