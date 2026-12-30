#pragma once

#include <QByteArray>
#include <QMap>
#include <QObject>
#include <QFileInfo>
#include <QPointF>
#include <QString>
#include "framequeue.h"
#include <map>
#include <set>

class QJsonObject;
class QProcess;
class QSocketNotifier;

// Experimental root-lab adapter. The supervisor owns all processing children;
// successful JPEG bytes already include stock EXIF and HDR container data.
class StockApsJob : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    ~StockApsJob() override;
    // How stock processing runs here. The camera lab's setup writes it to
    // /run/omarchy-aps/ready (root's, JSON) once everything it needs is up,
    // and removes it when not; OMARCHY_CAMERA_APS_SUPERVISOR and the other
    // OMARCHY_CAMERA_APS_* variables override it (lab tests).
    struct Config {
        QString supervisor;	// empty: no stock processing
        bool livePreview = false, session = false, prewarm = false;
        QMap<QString, QString> environment;	// for the supervisor
        // A desktop not run by root: the root-owned program, and its first
        // arguments, that starts the supervisor (pkexec and the device's
        // root entry point); the settings go as --env NAME=VALUE.
        QStringList launcher;
    };
    static Config config();
    static QString supervisor() { return config().supervisor; }
    // Stock processing can start: a supervisor the launcher starts (it sits
    // in root's package, which the desktop's account cannot see), or one this
    // account can run itself.
    static bool available()
    {
        const Config c = config();
        if (c.supervisor.isEmpty())
            return false;
        if (!c.launcher.isEmpty())
            return true;
        const QFileInfo file(c.supervisor);
        return file.isAbsolute() && file.isFile();
    }
    // The session configures the main sensor's full-resolution stream
    // (APS_FULLSIZE_RAW), which stock's 1.4-2x plan needs.
    static bool fullSizeRaw();
    static bool anyLens();
    bool running() const { return process_ != nullptr; }
    // previewSize: the viewfinder the session streams (an advertised YUV size).
    // front: the front camera (stock's front_main) instead of the back one.
    // hires: stock's Hi-Res session (the main lens as camera 2, 50 MP).
    void start(double zoom, int rotation, const QString &mode, bool focusEnabled = false, QPointF focus = {},
               bool prewarm = false, QSize previewSize = {}, bool front = false, bool hires = false);
    void cancel();
    bool reusable() const { return process_ && controlledSession_; }
    // Pipelined (APS_PIPELINE=1): the next shutter is allowed once the last
    // shot's RAW is with APS ("captured") and at most one photo is processing.
    bool readyForCapture() const {
        return reusable() && !closing_ && (pipeline_ ? startupReady_ && captured_ == shot_ && shot_ - delivered_ < 2
                                                     : sessionIdle_);
    }
    bool pipelined() const { return pipeline_; }
    // Live zoom (pipelined sessions) stays within one capture graph:
    // ultrawide 0.6-1x, main 1-3x, telephoto 3-60x, AI-HD 60-120x; with
    // anyLens the ultrawide and main share one, and with teleMerged (see
    // anyLensTele()) every zoom does. Another band needs a new session.
    static int zoomBand(double zoom, bool anyLens = false, bool teleMerged = false)
    {
        if (anyLens && teleMerged) return 0;
        return zoom < 1 ? (anyLens ? 0 : 3) : zoom < 3 ? 0 : zoom < 60 ? 1 : 2;
    }
    // APS_ANY_LENS_TELE: the telephoto in that session too (StockCamera
    // splits it off for a while after a feature 64 plan).
    static bool anyLensTele();
    bool setZoom(double zoom);
    // The app's exposure compensation (the camera's steps): kept for the
    // next session's start, and sent at once to a session that takes live
    // commands. Whether the running session has it.
    void setEv(int steps);
    bool evApplied() const { return evApplied_; }
    // A tapped point for focus and metering (live sessions; false: the whole
    // frame again), at once; whether it went (else a session starts again).
    bool setFocus(bool enabled, QPointF point);
    // hires: the shot's main sensor read out at full resolution as well,
    // kept in its RAW directory (hires-full.*) for a 50 MP photo (HiRes)
    bool requestCapture(bool hires = false);
    // The last shot asked for, the last one delivered (pipelined), and where
    // a shot's RAW lies while the session lasts
    int shot() const { return shot_; }
    int deliveredShot() const { return delivered_; }
    QString shotRawDirectory(int shot) const;
    bool finishSession();
    void releasePreview(int buffer);

Q_SIGNALS:
    void finished(const QByteArray &jpeg, const QString &error);
    void photoReady(const QByteArray &jpeg);
    void sessionReady();
    void captured();
    // Closing: the camera is free again, the session still tearing down
    // (finished() follows).
    void cameraReleased();
    void previewFrameReady(const CameraFrame &frame);
    void previewStopped();

private:
    void complete(bool success);
    void readEvents();
    QByteArray decodeResult(const QJsonObject &result, int shot) const;
    bool listenPreview();
    void readPreview();
    void stopPreview();
    void previewError();
    QProcess *process_ = nullptr;
    QString job_;
    QString mode_;
    bool cancelled_ = false;
    bool controlledSession_ = false, sessionIdle_ = false, closing_ = false, released_ = false;
    bool prewarm_ = false, startupReady_ = false;
    int shot_ = 1;
    bool pipeline_ = false;
    int captured_ = 0, delivered_ = 0;
    int zoomSequence_ = 0;
    int ev_ = 0, evSequence_ = 0;
    bool evApplied_ = true;
    int focusSequence_ = 0;
    bool earlyResult_ = false, photoDelivered_ = false, streamClosed_ = false;
    QByteArray eventBuffer_, deliveredHash_;
    QString streamError_;
    bool focusEnabled_ = false;
    QPointF focus_;
    int listener_ = -1, previewSocket_ = -1;
    QSocketNotifier *previewNotifier_ = nullptr;
    QString previewPath_;
    std::map<int, int> previewFds_;
    std::set<int> previewLeases_;
    CameraFrame previewLayout_;
    qint64 previewTimestamp_ = 0;
    int previewSequence_ = -1;
    int previewPoolSize_ = 0;
    bool previewOpened_ = false, previewFailed_ = false;
    bool previewPathOwned_ = false;
};
