#include "stockapsjob.h"
#include "stockbridge.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSocketNotifier>
#include <QUuid>
#include <cmath>
#include <cstring>
#include <cerrno>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

StockApsJob::Config StockApsJob::config()
{
    Config config;
    if (qEnvironmentVariableIsSet("OMARCHY_CAMERA_APS_SUPERVISOR")) {
        config.supervisor = qEnvironmentVariable("OMARCHY_CAMERA_APS_SUPERVISOR");
        config.livePreview = qEnvironmentVariableIntValue("OMARCHY_CAMERA_APS_LIVE_PREVIEW") == 1;
        config.session = qEnvironmentVariableIntValue("OMARCHY_CAMERA_APS_SESSION") == 1;
        config.prewarm = qEnvironmentVariableIntValue("OMARCHY_CAMERA_APS_PREWARM") == 1;
        return config;
    }
    // Only root's, and only root may change it: it names a program to run.
    QFile file(QStringLiteral("/run/omarchy-aps/ready"));
    const QFileInfo info(file);
    if (!info.exists() || info.isSymLink() || info.ownerId() != 0 || info.size() > 16384 ||
        (info.permissions() & (QFileDevice::WriteGroup | QFileDevice::WriteOther)) ||
        !file.open(QIODevice::ReadOnly))
        return config;
    const QJsonObject ready = QJsonDocument::fromJson(file.readAll()).object();
    const QString supervisor = ready.value(QStringLiteral("supervisor")).toString();
    const QJsonArray launcher = ready.value(QStringLiteral("launcher")).toArray();
    for (const QJsonValue &part : launcher)
        if (part.isString()) config.launcher << part.toString();
    const QFileInfo launcherProgram(config.launcher.value(0));
    if (config.launcher.size() != launcher.size() || (!config.launcher.isEmpty() &&
        (!launcherProgram.isAbsolute() || !launcherProgram.isFile() || launcherProgram.ownerId() != 0)))
        config.launcher.clear();
    // Through a launcher (a desktop not run by root) the supervisor is root's
    // to check: its package may be closed to this account.
    const QFileInfo program(supervisor);
    if (ready.value(QStringLiteral("version")).toInt() != 1 || !program.isAbsolute() ||
        (config.launcher.isEmpty() && (!program.isFile() || program.ownerId() != 0)))
        return config;
    config.supervisor = supervisor;
    config.livePreview = ready.value(QStringLiteral("livePreview")).toBool();
    config.session = ready.value(QStringLiteral("session")).toBool();
    config.prewarm = ready.value(QStringLiteral("prewarm")).toBool();
    const QJsonObject environment = ready.value(QStringLiteral("environment")).toObject();
    for (auto it = environment.begin(); it != environment.end(); ++it)
        if (it.key().startsWith(QLatin1String("APS_")) && it.value().isString())
            config.environment.insert(it.key(), it.value().toString());
    return config;
}

StockApsJob::~StockApsJob()
{
    cancel();
    stopPreview();
}

bool StockApsJob::listenPreview()
{
    // In the lab's sockets/ folder: this account's, root's group (aps-ready.sh).
    previewPath_ = QStringLiteral("/run/cam-hal/data/local/omarchy-aps/sockets/") + job_ + QStringLiteral(".preview.sock");
    const QByteArray path = previewPath_.toLocal8Bit();
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.size() >= qsizetype(sizeof(address.sun_path))) return false;
    std::memcpy(address.sun_path, path.constData(), size_t(path.size()) + 1);
    listener_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (listener_ < 0 || bind(listener_, reinterpret_cast<sockaddr *>(&address), sizeof(address))) return false;
    previewPathOwned_ = true;
    // The collector is root without capabilities: it reaches the socket
    // through the folder's group (root, inherited), never as its owner.
    if (chmod(path.constData(), 0660) || listen(listener_, 1)) return false;
    previewOpened_ = previewFailed_ = false;
    previewTimestamp_ = 0; previewSequence_ = -1; previewPoolSize_ = 0;
    previewNotifier_ = new QSocketNotifier(listener_, QSocketNotifier::Read, this);
    connect(previewNotifier_, &QSocketNotifier::activated, this, &StockApsJob::readPreview);
    return true;
}

void StockApsJob::stopPreview()
{
    Q_EMIT previewStopped(); // Clear the frame queue before closing its descriptors.
    if (previewNotifier_) {
        previewNotifier_->setEnabled(false);
        previewNotifier_->deleteLater();
    }
    previewNotifier_ = nullptr;
    if (listener_ >= 0) ::close(listener_);
    if (previewSocket_ >= 0) ::close(previewSocket_);
    listener_ = previewSocket_ = -1;
    for (const auto &[id, fd] : previewFds_) ::close(fd);
    previewFds_.clear(); previewLeases_.clear();
    previewOpened_ = false;
    if (previewPathOwned_) QFile::remove(previewPath_);
    previewPathOwned_ = false;
    previewPath_.clear();
}

void StockApsJob::previewError()
{
    previewFailed_ = true;
    stopPreview();
    if (process_) process_->terminate();
}

void StockApsJob::releasePreview(int buffer)
{
    if (previewSocket_ < 0 || !previewLeases_.erase(buffer)) return;
    ocam_msg msg{};
    msg.version = OCAM_VERSION; msg.type = OCAM_RELEASE;
    msg.i[0] = buffer; msg.i[1] = OCAM_STREAM_VIEWFINDER;
    if (::send(previewSocket_, &msg, sizeof(msg), MSG_NOSIGNAL | MSG_DONTWAIT) != sizeof(msg))
        previewError();
}

void StockApsJob::readPreview()
{
    if (listener_ >= 0) {
        const int fd = accept4(listener_, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (fd < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
        ucred peer{};
        socklen_t size = sizeof(peer);
        if (fd < 0 || getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) || peer.uid != 0) {
            if (fd >= 0) ::close(fd);
            previewError(); return;
        }
        ::close(listener_); listener_ = -1;
        previewNotifier_->setEnabled(false);
        previewNotifier_->deleteLater();
        previewSocket_ = fd;
        previewNotifier_ = new QSocketNotifier(fd, QSocketNotifier::Read, this);
        connect(previewNotifier_, &QSocketNotifier::activated, this, &StockApsJob::readPreview);
    }
    for (int packet = 0; packet < 32 && previewSocket_ >= 0; ++packet) {
        ocam_msg msg{};
        char control[CMSG_SPACE(4 * sizeof(int))]{};
        iovec iov{&msg, sizeof(msg)};
        msghdr header{}; header.msg_iov = &iov; header.msg_iovlen = 1;
        header.msg_control = control; header.msg_controllen = sizeof(control);
        const ssize_t n = recvmsg(previewSocket_, &header, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
        int fd = -1, descriptors = 0;
        for (cmsghdr *c = CMSG_FIRSTHDR(&header); c; c = CMSG_NXTHDR(&header, c)) {
            if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
            const size_t count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            for (size_t i = 0; i < count; ++i) {
                int received;
                std::memcpy(&received, CMSG_DATA(c) + i * sizeof(int), sizeof(int));
                if (!descriptors++) fd = received; else ::close(received);
            }
        }
        auto reject = [&] { if (fd >= 0) ::close(fd); previewError(); };
        if (!n) { if (fd >= 0) ::close(fd); stopPreview(); return; }
        if (n != sizeof(msg) || (header.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) || descriptors > 1 ||
            msg.version != OCAM_VERSION) { reject(); return; }
        if (msg.type == OCAM_OPENED) {
            // The collector checked this layout against the mapper's and the
            // dma-buf's own pixels; bound it before mapping anything.
            const int width = msg.i[0], height = msg.i[1], stride = msg.i[2], uvOffset = msg.i[3];
            if (previewOpened_ || fd >= 0 || width < 320 || height < 240 || width > 1920 || height > 1440 ||
                width % 2 || height % 2 || stride < width || stride > 8192 ||
                qint64(uvOffset) < qint64(stride) * height || qint64(uvOffset) > qint64(stride) * (height + 256) ||
                msg.i[4] != 0x3132564e || msg.i[5] < 0 || msg.i[5] > 1024) { reject(); return; }
            // Older private collectors omit the pool declaration. Keep their
            // original bound; new sessions declare the actual fixed allocation.
            previewPoolSize_ = msg.i[5];
            previewLayout_ = {};
            previewLayout_.size = QSize(width, height);
            previewLayout_.stride = stride; previewLayout_.uvOffset = uvOffset;
            previewLayout_.fourcc = quint32(msg.i[4]);
            previewLayout_.length = previewLayout_.uvOffset + previewLayout_.stride * (height / 2);
            previewOpened_ = true;
        } else if (msg.type == OCAM_FRAME) {
            const int id = msg.i[0];
            if (!previewOpened_ || id <= 0 || id > (previewPoolSize_ ? previewPoolSize_ : 1024) || msg.i[3] != OCAM_STREAM_VIEWFINDER ||
                (msg.i[1] != 0 && msg.i[1] != 1) || bool(msg.i[1]) != (fd >= 0) ||
                msg.i[2] <= previewSequence_ || msg.t <= previewTimestamp_ ||
                previewLeases_.count(id) || previewLeases_.size() >= 4) { reject(); return; }
            if (fd >= 0) {
                if (previewFds_.count(id) || previewFds_.size() >= size_t(previewPoolSize_ ? previewPoolSize_ : 128) ||
                    lseek(fd, 0, SEEK_END) < off_t(previewLayout_.length)) { reject(); return; }
                previewFds_[id] = fd; fd = -1;
            }
            if (!previewFds_.count(id)) { reject(); return; }
            previewLeases_.insert(id);
            previewSequence_ = msg.i[2]; previewTimestamp_ = msg.t;
            CameraFrame frame = previewLayout_;
            frame.fd = previewFds_.at(id); frame.buffer = id; frame.sequence = msg.i[2];
            frame.zoom = std::isfinite(msg.f[0]) && msg.f[0] > 0 && msg.f[0] <= 1000 ? msg.f[0] : 0;
            Q_EMIT previewFrameReady(frame);
        } else { reject(); return; }
    }
}

void StockApsJob::start(double zoom, int rotation, const QString &mode, bool focusEnabled, QPointF focus, bool prewarm,
                        QSize previewSize, bool front, bool hires)
{
    if (process_)
        return;
    cancelled_ = false;
    previewFailed_ = false;
    mode_ = mode;
    focus_ = focus;
    job_ = QStringLiteral("app_photo_") + QUuid::createUuid().toString(QUuid::Id128);
    const Config settings = config();
    const bool live = settings.livePreview;
    // A pinned focus point goes live into a controlled session (setFocus());
    // only a session of a shot's own takes it at its start.
    controlledSession_ = live && settings.session;
    focusEnabled_ = focusEnabled && !controlledSession_;
    prewarm_ = prewarm && controlledSession_;
    startupReady_ = false;
    if (prewarm && !prewarm_) {
        Q_EMIT finished({}, QStringLiteral("Prewarming requires a live reusable stock session"));
        return;
    }
    earlyResult_ = live && (controlledSession_ || qEnvironmentVariableIntValue("OMARCHY_CAMERA_APS_EARLY_RESULT") == 1);
    shot_ = prewarm_ ? 0 : 1; sessionIdle_ = closing_ = released_ = false;
    pipeline_ = prewarm_ && (qEnvironmentVariableIntValue("APS_PIPELINE") == 1 ||
                             settings.environment.value(QStringLiteral("APS_PIPELINE")) == QLatin1String("1"));
    captured_ = delivered_ = 0;
    photoDelivered_ = streamClosed_ = false;
    eventBuffer_.clear(); deliveredHash_.clear(); streamError_.clear();
    if (live && !listenPreview()) {
        stopPreview();
        Q_EMIT finished({}, QStringLiteral("The stock preview channel could not start"));
        return;
    }
    process_ = new QProcess(this);
    if (earlyResult_) connect(process_, &QProcess::readyReadStandardOutput, this, &StockApsJob::readEvents);
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            complete(false);
    });
    connect(process_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus status) {
                complete(status == QProcess::NormalExit && code == 0);
            });
    if (!controlledSession_) process_->setStandardInputFile(QProcess::nullDevice());
    if (live) {
        auto environment = QProcessEnvironment::systemEnvironment();
        for (auto it = settings.environment.begin(); it != settings.environment.end(); ++it)
            environment.insert(it.key(), it.value());
        environment.insert(QStringLiteral("APS_SHARED_WORKER"), QStringLiteral("1"));
        environment.insert(QStringLiteral("APS_KEEP_PREVIEW"), QStringLiteral("1"));
        environment.insert(QStringLiteral("APS_PREVIEW_SOCKET"),
            QStringLiteral("/data/local/omarchy-aps/sockets/") + job_ + QStringLiteral(".preview.sock"));
        if (earlyResult_) {
            environment.insert(QStringLiteral("APS_SESSION_FIRST"), QStringLiteral("1"));
            environment.insert(QStringLiteral("APS_REFRESH_DECISION"), QStringLiteral("1"));
            environment.insert(QStringLiteral("APS_LIVE_PAIR"), QStringLiteral("0"));
            environment.insert(QStringLiteral("APS_HAL_PAIR"), QStringLiteral("0"));
            environment.insert(QStringLiteral("APS_SESSION_CONTROL"), QStringLiteral("0"));
        }
        if (prewarm_) {
            environment.insert(QStringLiteral("APS_OVERLAP_INIT"), QStringLiteral("1"));
        } else {
            // A shot's own session (a pinned focus point): the lab refuses
            // the prewarmed session's options (overlapped start, a RAW set
            // shared with it, pipelined shots, the fast shutter) without a
            // prewarm.
            for (const char *name : { "APS_OVERLAP_INIT", "APS_SHARED_RAW", "APS_VERIFY_SHARED_RAW",
                                      "APS_PIPELINE", "APS_FAST_SHUTTER" })
                environment.remove(QString::fromLatin1(name));
        }
        // A 4:3 viewfinder takes stock's own preview size, 1920x1440: at
        // 3.1-3.3x SAT runs both lenses and blends them into the viewfinder,
        // and at 1440x1080 the blend lost the telephoto's colour (200 and
        // 300 green frames in two of four runs on a monitor; none in four at
        // 1920x1440; October 19). 30 fps and the photos hold at it.
        QSize stockSize = previewSize;
        if (previewSize.width() * 3 == previewSize.height() * 4 && previewSize.width() <= 1920)
            stockSize = QSize(1920, 1440);
        if (stockSize.width() >= 320 && stockSize.height() >= 240 &&
            stockSize.width() <= 1920 && stockSize.height() <= 1440)
            environment.insert(QStringLiteral("APS_PREVIEW_SIZE"),
                QStringLiteral("%1x%2").arg(stockSize.width()).arg(stockSize.height()));
        process_->setProcessEnvironment(environment);
    }
    QStringList arguments{settings.supervisor, QStringLiteral("--job"), job_, QStringLiteral("--zoom"),
                          QString::number(zoom, 'g', 9), QStringLiteral("--rotation"), QString::number(rotation),
                          QStringLiteral("--mode"), mode_};
    if (front) arguments << QStringLiteral("--camera") << QStringLiteral("front");
    if (hires) arguments << QStringLiteral("--hires");
    if (earlyResult_) arguments << QStringLiteral("--stream-results");
    if (controlledSession_) arguments << QStringLiteral("--session-control");
    if (prewarm_) arguments << QStringLiteral("--prewarm");
    if (focusEnabled_) arguments << QStringLiteral("--focus-x") << QString::number(focus_.x(), 'f', 9)
                                 << QStringLiteral("--focus-y") << QString::number(focus_.y(), 'f', 9);
    if (ev_) arguments << QStringLiteral("--ev") << QString::number(ev_);
    evApplied_ = true;
    if (geteuid() != 0 && !settings.launcher.isEmpty()) {
        // The supervisor runs as root (it enters the camera lab): through
        // the launcher, which takes the settings as flags (pkexec clears
        // the environment) and finds the supervisor itself.
        QStringList launch = settings.launcher.mid(1);
        const QProcessEnvironment environment = process_->processEnvironment().isEmpty()
            ? QProcessEnvironment::systemEnvironment() : process_->processEnvironment();
        for (const QString &name : environment.keys())
            if (name.startsWith(QLatin1String("APS_")))
                launch << QStringLiteral("--env") << name + QLatin1Char('=') + environment.value(name);
        launch << arguments.mid(1);
        process_->start(settings.launcher.first(), launch);
    } else {
        process_->start(QStringLiteral("/usr/bin/python3"), arguments);
    }
    if (controlledSession_ && focusEnabled)
        setFocus(true, focus);
}

QByteArray StockApsJob::decodeResult(const QJsonObject &result, int shot) const
{
    const QString expected = QStringLiteral("/run/cam-hal/data/local/omarchy-aps/") +
                             job_ + (controlledSession_ && shot > 1 ? QStringLiteral(".shot-") + QString::number(shot) : QString{}) +
                             QStringLiteral(".processed/output-1.jpg");
    const qint64 size = result.value(QStringLiteral("bytes")).toInteger();
    const QJsonArray focus = result.value(QStringLiteral("focus")).toArray();
    const bool focusMatches = !focusEnabled_ ? result.value(QStringLiteral("focus")).isNull() :
        (focus.size() == 2 && focus[0].isDouble() && focus[1].isDouble() &&
         std::abs(focus[0].toDouble() - focus_.x()) < 1e-7 && std::abs(focus[1].toDouble() - focus_.y()) < 1e-7);
    QFile file(expected);
    if ((controlledSession_ && result.value(QStringLiteral("shot")).toInt(-1) != shot) || !focusMatches || result.value(QStringLiteral("job")).toString() != job_ ||
        result.value(QStringLiteral("mode")).toString() != mode_ ||
        result.value(QStringLiteral("output")).toString() != expected ||
        QFileInfo(file).isSymLink() || size < 4 || size > 64 * 1024 * 1024 ||
        !file.open(QIODevice::ReadOnly) || file.size() != size) return {};
    const QByteArray jpeg = file.readAll();
    if (jpeg.size() != size || !jpeg.startsWith(QByteArray::fromHex("ffd8")) ||
        QCryptographicHash::hash(jpeg, QCryptographicHash::Sha256).toHex() !=
            result.value(QStringLiteral("sha256")).toString().toLatin1()) return {};
    return jpeg;
}

void StockApsJob::readEvents()
{
    if (!process_) return;
    eventBuffer_ += process_->readAllStandardOutput();
    if (eventBuffer_.size() > 32768) { previewError(); return; }
    while (eventBuffer_.contains('\n')) {
        const auto end = eventBuffer_.indexOf('\n');
        const QByteArray line = eventBuffer_.left(end);
        eventBuffer_.remove(0, end + 1);
        QJsonParseError parse;
        const QJsonDocument document = QJsonDocument::fromJson(line, &parse);
        const QJsonObject result = document.object();
        if (line.size() > 16384 || parse.error != QJsonParseError::NoError || !document.isObject() ||
            streamClosed_ || !streamError_.isEmpty() || result.value(QStringLiteral("job")).toString() != job_) {
            previewError(); return;
        }
        const QString event = result.value(QStringLiteral("event")).toString();
        if (event == QLatin1String("ready")) {
            if (!prewarm_ || startupReady_ || shot_ != 0 || closing_ ||
                result.value(QStringLiteral("shot")).toInt(-1) != 0 || result.value(QStringLiteral("mode")).toString() != mode_) {
                previewError(); return;
            }
            startupReady_ = sessionIdle_ = true;
            Q_EMIT sessionReady();
            continue;
        }
        if (event == QLatin1String("closed") && prewarm_ && shot_ == 0) {
            if (!startupReady_ || !closing_ || photoDelivered_ ||
                result.value(QStringLiteral("shot")).toInt(-1) != 0 ||
                result.value(QStringLiteral("captures")).toInt(-1) != 0 || result.value(QStringLiteral("mode")).toString() != mode_) {
                previewError(); return;
            }
            streamClosed_ = true;
            continue;
        }
        if (event == QLatin1String("released")) {
            if (!closing_ || released_ || result.value(QStringLiteral("shot")).toInt(-1) != shot_ ||
                result.value(QStringLiteral("mode")).toString() != mode_) {
                previewError(); return;
            }
            released_ = true;
            Q_EMIT cameraReleased();
            continue;
        }
        if (event == QLatin1String("captured")) {
            if (!pipeline_ || closing_ || captured_ >= shot_ || result.value(QStringLiteral("shot")).toInt(-1) != captured_ + 1 ||
                result.value(QStringLiteral("mode")).toString() != mode_) {
                previewError(); return;
            }
            ++captured_;
            Q_EMIT captured();
            continue;
        }
        if (pipeline_ && (event == QLatin1String("photo") || event == QLatin1String("closed"))) {
            const int shot = result.value(QStringLiteral("shot")).toInt(-1);
            const bool photo = event == QLatin1String("photo");
            if (photo ? shot != delivered_ + 1 || shot > captured_ : !closing_ || shot != shot_ || delivered_ != shot_) {
                previewError(); return;
            }
            const QByteArray hash = result.value(QStringLiteral("sha256")).toString().toLatin1();
            // "closed" names the last photo, already read and checked; its
            // files may be gone (the supervisor clears the session).
            if (!photo) {
                if (hash != deliveredHash_) { previewError(); return; }
                streamClosed_ = true; continue;
            }
            const QByteArray jpeg = decodeResult(result, shot);
            if (jpeg.isEmpty()) { previewError(); return; }
            delivered_ = shot; deliveredHash_ = hash; photoDelivered_ = true;
            if (!cancelled_) Q_EMIT photoReady(jpeg);
            continue;
        }
        if (event == QLatin1String("error")) {
            streamError_ = result.value(QStringLiteral("error")).toString();
            if (streamError_.isEmpty()) previewError();
            continue;
        }
        if ((event != QLatin1String("photo") && event != QLatin1String("closed")) ||
            (event == QLatin1String("photo") ? photoDelivered_ || closing_ : !photoDelivered_) ||
            (controlledSession_ && event == QLatin1String("closed") && !closing_)) {
            previewError(); return;
        }
        const QByteArray jpeg = decodeResult(result, shot_);
        if (jpeg.isEmpty()) { previewError(); return; }
        const QByteArray hash = result.value(QStringLiteral("sha256")).toString().toLatin1();
        if (event == QLatin1String("photo")) {
            if (cancelled_) continue;
            photoDelivered_ = true; deliveredHash_ = hash;
            if (controlledSession_) sessionIdle_ = true;
            Q_EMIT photoReady(jpeg);
        } else {
            if (hash != deliveredHash_) { previewError(); return; }
            streamClosed_ = true;
        }
    }
}

void StockApsJob::complete(bool success)
{
    if (!process_) return;
    if (earlyResult_) readEvents();
    QProcess *process = process_;
    process_ = nullptr;
    stopPreview();
    const QByteArray reply = process->readAllStandardOutput();
    process->deleteLater();
    QByteArray jpeg;
    QString error = cancelled_ ? QStringLiteral("The photo was cancelled") :
        streamError_.isEmpty() ? QStringLiteral("Stock photo processing failed") : streamError_;
    if (success && !cancelled_ && !previewFailed_) {
        if (earlyResult_) {
            if ((photoDelivered_ || (prewarm_ && startupReady_ && shot_ == 0)) &&
                streamClosed_ && eventBuffer_.isEmpty() && streamError_.isEmpty()) error.clear();
        } else if (reply.size() <= 16384) {
            QJsonParseError parse;
            const QJsonDocument document = QJsonDocument::fromJson(reply, &parse);
            if (parse.error == QJsonParseError::NoError && document.isObject()) jpeg = decodeResult(document.object(), shot_);
            if (!jpeg.isEmpty()) error.clear();
        }
    }
    Q_EMIT finished(jpeg, error);
}

bool StockApsJob::requestCapture(bool hires)
{
    if (!readyForCapture() || shot_ >= 1000000) return false;
    QJsonObject capture{{QStringLiteral("command"), QStringLiteral("capture")}, {QStringLiteral("shot"), shot_ + 1}};
    if (hires)
        capture.insert(QStringLiteral("hires"), true);
    const QByteArray command = QJsonDocument(capture).toJson(QJsonDocument::Compact) + '\n';
    if (process_->write(command) != command.size()) { previewError(); return false; }
    ++shot_; sessionIdle_ = false;
    if (!pipeline_) { photoDelivered_ = false; deliveredHash_.clear(); }
    return true;
}

QString StockApsJob::shotRawDirectory(int shot) const
{
    return QStringLiteral("/run/cam-hal/data/local/omarchy-aps/") + job_ +
        (shot > 1 ? QStringLiteral(".shot-%1").arg(shot) : QString()) + QStringLiteral(".raw");
}

bool StockApsJob::fullSizeRaw()
{
    return qEnvironmentVariableIntValue("APS_FULLSIZE_RAW") == 1 ||
           config().environment.value(QStringLiteral("APS_FULLSIZE_RAW")) == QLatin1String("1");
}

// One back session across lenses (stock's sat_photo_case): live zoom moves
// between the ultrawide and the main camera without restarting the session.
bool StockApsJob::anyLens()
{
    return qEnvironmentVariableIntValue("APS_ANY_LENS") == 1 ||
           config().environment.value(QStringLiteral("APS_ANY_LENS")) == QLatin1String("1");
}

bool StockApsJob::anyLensTele()
{
    return qEnvironmentVariableIntValue("APS_ANY_LENS_TELE") == 1 ||
           config().environment.value(QStringLiteral("APS_ANY_LENS_TELE")) == QLatin1String("1");
}

bool StockApsJob::setZoom(double zoom)
{
    if (!reusable() || !pipeline_ || closing_ || !std::isfinite(zoom) || zoom < 0.6 || zoom > 120)
        return false;
    const QByteArray command = QJsonDocument(QJsonObject{{QStringLiteral("command"), QStringLiteral("zoom")},
        {QStringLiteral("ratio"), zoom}, {QStringLiteral("sequence"), ++zoomSequence_}}).toJson(QJsonDocument::Compact) + '\n';
    if (process_->write(command) != command.size()) { previewError(); return false; }
    return true;
}

void StockApsJob::setEv(int steps)
{
    if (steps == ev_)
        return;
    ev_ = steps;
    evApplied_ = false;
    if (!reusable() || closing_)
        return;
    const QByteArray command = QJsonDocument(QJsonObject{{QStringLiteral("command"), QStringLiteral("ev")},
        {QStringLiteral("steps"), steps}, {QStringLiteral("sequence"), ++evSequence_}}).toJson(QJsonDocument::Compact) + '\n';
    if (process_->write(command) != command.size()) { previewError(); return; }
    evApplied_ = true;
}

bool StockApsJob::setFocus(bool enabled, QPointF point)
{
    if (!reusable() || closing_)
        return false;
    const QByteArray command = QJsonDocument(QJsonObject{{QStringLiteral("command"), QStringLiteral("focus")},
        {QStringLiteral("x"), enabled ? point.x() : -1.0}, {QStringLiteral("y"), enabled ? point.y() : -1.0},
        {QStringLiteral("sequence"), ++focusSequence_}}).toJson(QJsonDocument::Compact) + '\n';
    if (process_->write(command) != command.size()) { previewError(); return false; }
    return true;
}

bool StockApsJob::finishSession()
{
    // Pipelined, close may follow the last capture while photos still process.
    if (pipeline_ ? !reusable() || closing_ || !startupReady_ || captured_ != shot_ : !readyForCapture()) return false;
    const QByteArray command = QJsonDocument(QJsonObject{{QStringLiteral("command"), QStringLiteral("close")},
        {QStringLiteral("shot"), shot_}}).toJson(QJsonDocument::Compact) + '\n';
    if (process_->write(command) != command.size()) { previewError(); return false; }
    closing_ = true; sessionIdle_ = false;
    return true;
}

void StockApsJob::cancel()
{
    if (!process_)
        return;
    const bool graceful = finishSession();
    cancelled_ = true;
    QProcess *process = process_;
    if (!graceful) process->terminate(); // Supervisor kills only its fresh capture cgroup.
    if (!process->waitForFinished(10000)) {
        // A failed supervisor must not leave its QProcess object running at
        // destruction. Its own bounded child workers remain a lab limitation.
        process->kill();
        process->waitForFinished(1000);
    }
    if (process_)
        complete(false);
}
