#include "camerasession.h"
#include "codescanner.h"
#include "dualcompose.h"
#include "idphoto.h"
#include "motionphoto.h"
#include "watermark.h"
#include "dngwriter.h"
#include "portrait.h"
#include "stillwriter.h"
#include "stockcamera.h"
#include "tiltshift.h"

#include <QBuffer>
#include <QImageWriter>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTransform>
#include <QTextStream>
#include <QtConcurrent/QtConcurrentMap>
#include <QtConcurrent/QtConcurrentRun>

#include <linux/dma-buf.h>
#include <sys/ioctl.h>
#include <sys/mman.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <numeric>

using namespace libcamera;

static void filterImage(QImage &image, const QVector<float> &m);

namespace {

// A still skips at least this many frames while the lens settles after the
// stream restart...
constexpr int kStillMinFrames = 3;
// ...then waits for exposure, gain and white balance to repeat on this many,
// since an image processor may start them over on a new configuration...
constexpr int kStillStableFrames = 2;
// ...but never waits for more than this many.
constexpr int kStillMaxFrames = 15;
// Enough buffers that the viewfinder can hold three while the camera fills
// the rest.
constexpr unsigned int kPreviewBuffers = 6;
constexpr unsigned int kStillBuffers = 3;
// A shutter press while autofocus still scans (just after opening the camera
// or switching lenses) waits this long at most for the focus.
constexpr auto kBurstFocusWait = std::chrono::seconds(3);
// Video is 16:9 1080p from the processed stream.
constexpr QSize kVideoSize{1920, 1080};

QString focusName(int state)
{
    switch (state) {
    case controls::AfStateScanning:
        return QStringLiteral("scanning");
    case controls::AfStateFocused:
        return QStringLiteral("focused");
    case controls::AfStateFailed:
        return QStringLiteral("failed");
    default:
        return QStringLiteral("idle");
    }
}

QImage::Format imageFormat(quint32 fourcc)
{
    // DRM names list components from the most significant bit, so the
    // little-endian byte order is reversed: ABGR8888 is R, G, B, A in memory.
    if (fourcc == formats::ABGR8888.fourcc())
        return QImage::Format_RGBA8888;
    if (fourcc == formats::XBGR8888.fourcc())
        return QImage::Format_RGBX8888;
    if (fourcc == formats::ARGB8888.fourcc())
        return QImage::Format_ARGB32;
    if (fourcc == formats::XRGB8888.fourcc())
        return QImage::Format_RGB32;
    return QImage::Format_Invalid;
}

QImage copyFrame(const FrameBuffer *buffer, QSize size, unsigned int stride, quint32 fourcc)
{
    const QImage::Format format = imageFormat(fourcc);
    if (format == QImage::Format_Invalid || buffer->planes().empty())
        return {};

    const FrameBuffer::Plane &plane = buffer->planes()[0];
    const int fd = plane.fd.get();
    const size_t length = plane.offset + plane.length;
    void *map = mmap(nullptr, length, PROT_READ, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED)
        return {};

    dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
    ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
    const QImage view(static_cast<const uchar *>(map) + plane.offset, size.width(),
                      size.height(), stride, format);
    QImage copy = view.copy();
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
    munmap(map, length);
    return copy;
}

bool supports(const std::shared_ptr<Camera> &camera, const ControlId &id)
{
    return camera->controls().find(&id) != camera->controls().end();
}

// Back, front, then external or unknown.
int side(const std::shared_ptr<Camera> &camera)
{
    const auto location = camera->properties().get(properties::Location);
    if (!location)
        return 2;
    switch (*location) {
    case properties::CameraLocationBack:
        return 0;
    case properties::CameraLocationFront:
        return 1;
    default:
        return 2;
    }
}

qint64 pixels(const std::shared_ptr<Camera> &camera)
{
    const auto size = camera->properties().get(properties::PixelArraySize);
    return size ? qint64(size->width) * size->height : 0;
}

qint64 sensorArea(const std::shared_ptr<Camera> &camera)
{
    const auto cell = camera->properties().get(properties::UnitCellSize);
    return cell ? pixels(camera) * cell->width * cell->height : 0;
}

QString modelName(const std::shared_ptr<Camera> &camera)
{
    const auto model = camera->properties().get(properties::Model);
    return model ? QString::fromUtf8(model->data(), qsizetype(model->size()))
                 : QString::fromStdString(camera->id());
}

} // namespace

CameraSession::CameraSession(QObject *parent)
    : QObject(parent),
      frames_([this](const CameraFrame &frame) {
          // Any thread: the worker gives the buffer back to the camera.
          CameraBackend *worker = worker_;
          QMetaObject::invokeMethod(worker, [worker, frame] { worker->requeue(frame); },
                                    Qt::QueuedConnection);
      }),
      dualFrames_([this](const CameraFrame &frame) {
          CameraBackend *worker = worker_;
          QMetaObject::invokeMethod(worker, [worker, frame] { worker->requeueDual(frame); },
                                    Qt::QueuedConnection);
      })
{
    photoFolder_ = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation) +
                   QStringLiteral("/Camera");

    // A phone's own camera stack behind the camera bridge where there is one,
    // else libcamera.
    if (StockCamera::available())
        worker_ = new StockCamera(&frames_, &dualFrames_);
    else
        worker_ = new CameraWorker(&frames_);
    worker_->moveToThread(&thread_);
    connect(&thread_, &QThread::finished, worker_, &QObject::deleteLater);
    connect(worker_, &CameraBackend::camerasFound, this, [this](const QVariantList &cameras) {
        cameras_ = cameras;
        Q_EMIT camerasChanged();
        Q_EMIT photoModesChanged();
    });
    connect(worker_, &CameraBackend::opened, this,
            [this](int index, const QString &name, int rotation, bool canFocus) {
                opened_ = true;
                cameraIndex_ = index;
                cameraName_ = name;
                rotation_ = rotation;
                canFocus_ = canFocus;
                Q_EMIT cameraChanged();
                Q_EMIT photoModesChanged();
            });
    connect(worker_, &CameraBackend::failed, this,
            [this](const QString &message) { setState(QStringLiteral("error"), message); });
    connect(worker_, &CameraBackend::processingChanged, this, [this](const QString &processing) {
        if (processing == processing_)
            return;
        processing_ = processing;
        Q_EMIT processingChanged();
    });
    connect(worker_, &CameraBackend::streamingChanged, this, [this](const QString &mode) {
        if (mode == QLatin1String("preview"))
            setState(QStringLiteral("preview"));
        else if (mode == QLatin1String("still"))
            setState(QStringLiteral("capturing"));
        else if (mode == QLatin1String("starting"))
            setState(QStringLiteral("starting"));
        else if (state_ != QLatin1String("error"))
            setState(QStringLiteral("off"));
    });
    connect(worker_, &CameraBackend::frameReady, this, &CameraSession::frameReady);
    connect(this, &CameraSession::frameReady, this, &CameraSession::scanFrame);
    connect(worker_, &CameraBackend::exposureChanged, this, [this](const QVariantMap &exposure) {
        exposure_ = exposure;
        Q_EMIT exposureChanged();
    });
    connect(worker_, &CameraBackend::focusStateChanged, this, [this](const QString &state) {
        focusState_ = state;
        Q_EMIT focusChanged();
    });
    connect(worker_, &CameraBackend::stillCaptured, this,
            [this](const QImage &image, int rotation, qint64 exposureUs, double gain,
                   const QString &model) {
                const PhotoShape shape = takeShape();
                QImage still = image;
                filterImage(still, shape.filter);
                writeStill(still, StillInfo{ rotation, exposureUs, gain, model, captureZoom_, shape.aspect,
                                             shape.mirror });
            });
    connect(worker_, &CameraBackend::stillFailed, this, [this](const QString &message) {
        takeShape();
        pending_ = std::max(0, pending_ - 1);
        Q_EMIT pendingChanged();
        Q_EMIT photoFailed(message);
    });
    connect(worker_, &CameraBackend::recordingStopped, this,
            [this](const QString &path, const QString &error) {
                recording_ = false;
                Q_EMIT recordingChanged();
                if (path.isEmpty()) {
                    // (none from a long exposure: its photo comes instead)
                    if (!error.isEmpty())
                        Q_EMIT videoFailed(error);
                    return;
                }
                lastVideo_ = path;
                Q_EMIT lastVideoChanged();
                Q_EMIT videoSaved(path);
            });
    connect(worker_, &CameraBackend::zoomRange, this, [this](double min, double max) {
        minZoom_ = min;
        maxZoom_ = max;
        zoom_ = max > 0 ? std::clamp(zoom_, min, max) : 1.0;
        Q_EMIT zoomRangeChanged();
        Q_EMIT zoomChanged();
    });
    connect(worker_, &CameraBackend::dualChanged, this, [this](bool running, int rotation) {
        dualRunning_ = running;
        dualRotation_ = rotation;
        Q_EMIT dualViewChanged();
    });
    connect(worker_, &CameraBackend::dualFrameReady, this, &CameraSession::dualFrameReady);
    connect(worker_, &CameraBackend::panoramaProgress, this, [this](double progress, int direction) {
        panoramaProgress_ = progress;
        panoramaDirection_ = direction;
        Q_EMIT panoramaChanged();
    });
    connect(worker_, &CameraBackend::rawReady, this, [this](const QByteArray &raw) {
        const QString folder = photoFolder_;
        QtConcurrent::run([raw, folder]() {
            QString error;
            const QByteArray dng = DngWriter::fromBridge(raw, &error);
            const QString path = dng.isEmpty() ? QString() : StillWriter::save(dng, folder, &error, QStringLiteral("dng"));
            return path.isEmpty() ? QStringLiteral("!") + error : path;
        }).then(this, [this](const QString &result) {
            if (result.startsWith(QLatin1Char('!')))
                Q_EMIT photoFailed(QStringLiteral("The RAW was not saved: ") + result.mid(1));
            else
                Q_EMIT rawSaved(result);
        });
    });
    connect(worker_, &CameraBackend::photoReady, this,
            [this](const QByteArray &jpeg) { writeJpeg(jpeg, takeShape()); });
    worker_->burstDone = [this](std::shared_ptr<std::vector<RawFrame>> frames, RawLayout layout,
                                int rotation, QString model) {
        QMetaObject::invokeMethod(this, [this, frames, layout, rotation, model] {
            mergeBurst(frames, layout, rotation, model, takeShape());
        }, Qt::QueuedConnection);
    };

    canRecord_ = worker_->canRecord();

    thread_.setObjectName(QStringLiteral("camera"));
    thread_.start();
}

CameraSession::~CameraSession()
{
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker] { worker->close(); },
                              Qt::BlockingQueuedConnection);
    thread_.quit();
    thread_.wait();
}

void CameraSession::setActive(bool active)
{
    if (active == active_)
        return;
    active_ = active;
    Q_EMIT activeChanged();

    CameraBackend *worker = worker_;
    if (active) {
        setState(QStringLiteral("starting"));
        const QSize size = previewSize_;
        const int index = cameraIndex_;
        QMetaObject::invokeMethod(worker, [worker, size, index] {
            worker->open(index);
            worker->startPreview(size);
        });
    } else {
        QMetaObject::invokeMethod(worker, [worker] { worker->stopPreview(); });
    }
}

void CameraSession::setCameraIndex(int index)
{
    // Not while a photo is being taken or a video recorded on the camera in use.
    if (index == cameraIndex_ || index < 0 || index >= cameras_.size() ||
        state_ == QLatin1String("capturing") || pending_ || recording_)
        return;
    cameraIndex_ = index;
    if (!photoModes().contains(photoMode_))
        setPhotoMode(QStringLiteral("common"));
    Q_EMIT cameraChanged();
    Q_EMIT photoModesChanged();
    if (!active_)
        return;

    setState(QStringLiteral("starting"));
    focusPoint_ = { -1, -1 };
    focusState_ = QStringLiteral("idle");
    Q_EMIT focusChanged();
    CameraBackend *worker = worker_;
    const QSize size = previewSize_;
    QMetaObject::invokeMethod(worker, [worker, size, index] {
        worker->open(index);
        worker->startPreview(size);
    });
}

void CameraSession::setPreviewSize(const QSize &size)
{
    if (size == previewSize_ || !size.isValid())
        return;
    previewSize_ = size;
    Q_EMIT previewSizeChanged();
}

void CameraSession::setPhotoFolder(const QString &folder)
{
    if (folder == photoFolder_)
        return;
    photoFolder_ = folder;
    Q_EMIT photoFolderChanged();
}

void CameraSession::focusAt(qreal x, qreal y)
{
    if (!canFocus_)
        return;
    x = std::clamp(x, 0.0, 1.0);
    y = std::clamp(y, 0.0, 1.0);

    // The preview shows the frame turned clockwise by rotation_; undo that
    // to find the point in the frame.
    QPointF frame;
    switch (((rotation_ % 360) + 360) % 360) {
    case 90:
        frame = { y, 1.0 - x };
        break;
    case 180:
        frame = { 1.0 - x, 1.0 - y };
        break;
    case 270:
        frame = { 1.0 - y, x };
        break;
    default:
        frame = { x, y };
        break;
    }

    focusPoint_ = { x, y };
    Q_EMIT focusChanged();
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, frame] { worker->setFocusWindow(frame, true); });
}

void CameraSession::resetFocus()
{
    focusPoint_ = { -1, -1 };
    Q_EMIT focusChanged();
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker] { worker->setFocusWindow({}, false); });
}

void CameraSession::setDigitalZoom(qreal zoom)
{
    zoom = std::clamp(zoom, 1.0, 8.0);
    if (qFuzzyCompare(zoom, digitalZoom_))
        return;
    digitalZoom_ = zoom;
    Q_EMIT digitalZoomChanged();
}

void CameraSession::setPhotoAspect(qreal aspect)
{
    aspect = aspect >= 1.0 ? std::min<qreal>(aspect, 4.0) : 0.0;
    if (qFuzzyCompare(aspect + 1.0, photoAspect_ + 1.0))
        return;
    photoAspect_ = aspect;
    Q_EMIT photoAspectChanged();
}

void CameraSession::setMirrorFront(bool on)
{
    if (on == mirrorFront_)
        return;
    mirrorFront_ = on;
    Q_EMIT mirrorFrontChanged();
    if (dualView_ != QLatin1String("off"))
        applyDualView();
}

void CameraSession::setZoom(qreal zoom)
{
    if (!hardwareZoom())
        return;
    zoom = std::clamp(zoom, minZoom_, maxZoom_);
    if (qFuzzyCompare(zoom, zoom_))
        return;
    zoom_ = zoom;
    Q_EMIT zoomChanged();
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, zoom] { worker->setZoom(zoom); });
}

void CameraSession::setDeviceRotation(int degrees)
{
    degrees = ((degrees % 360) + 360) % 360;
    if (degrees == deviceRotation_)
        return;
    deviceRotation_ = degrees;
    Q_EMIT deviceRotationChanged();
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, degrees] { worker->setDeviceRotation(degrees); });
}

void CameraSession::setFlash(const QString &mode)
{
    static const QStringList modes = { QStringLiteral("off"), QStringLiteral("auto"),
                                       QStringLiteral("on"), QStringLiteral("torch") };
    const int index = modes.indexOf(mode);
    if (index < 0 || mode == flash_ || (photoMode_ == QLatin1String("night") && index != 0))
        return;
    flash_ = mode;
    Q_EMIT flashChanged();
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, index] { worker->setFlash(index); });
}

void CameraSession::setManual(const QVariantMap &manual)
{
    if (manual == manual_)
        return;
    manual_ = manual;
    Q_EMIT manualChanged();
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, manual] { worker->setManual(manual); });
}

void CameraSession::setExposureCompensation(int steps)
{
    if (steps == exposureCompensation_)
        return;
    exposureCompensation_ = steps;
    Q_EMIT exposureCompensationChanged();
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, steps] { worker->setExposureCompensation(steps); });
}

void CameraSession::setLongExposure(int milliseconds)
{
    milliseconds = std::clamp(milliseconds, 0, 60000);
    if (milliseconds == longExposure_)
        return;
    longExposure_ = milliseconds;
    Q_EMIT longExposureChanged();
    const int blend = longExposureBlend_ == QLatin1String("lighten") ? 1 : 0;
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, milliseconds, blend] { worker->setLongExposure(milliseconds, blend); });
}

void CameraSession::setScanCodes(bool on)
{
    if (on == scanCodes_)
        return;
    scanCodes_ = on;
    if (!on && !code_.isEmpty()) {
        code_.clear();
        Q_EMIT codeChanged();
    }
    Q_EMIT scanCodesChanged();
}

// A QR code in the viewfinder: the newest frame's luma (every other pixel
// of a large one) looked at a few times a second, one at a time, off the
// GUI thread; a code stays shown a moment after it leaves the picture.
void CameraSession::scanFrame()
{
    if (!scanCodes_ || codeBusy_ || state_ != QLatin1String("preview") ||
        (codeClock_.isValid() && codeClock_.elapsed() < 300))
        return;
    const std::optional<CameraFrame> frame = frames_.peek();
    constexpr quint32 nv12 = 0x3231564e, nv21 = 0x3132564e;
    if (!frame || frame->fd < 0 || (frame->fourcc != nv12 && frame->fourcc != nv21) || frame->size.isEmpty())
        return;
    codeClock_.restart();
    const size_t length = frame->offset + size_t(frame->stride) * size_t(frame->size.height());
    void *map = mmap(nullptr, length, PROT_READ, MAP_SHARED, frame->fd, 0);
    if (map == MAP_FAILED)
        return;
    const int step = frame->size.width() > 1600 ? 2 : 1;
    const QSize size(frame->size.width() / step, frame->size.height() / step);
    QByteArray luma(qsizetype(size.width()) * size.height(), Qt::Uninitialized);
    dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
    ioctl(frame->fd, DMA_BUF_IOCTL_SYNC, &sync);
    const auto *base = static_cast<const uchar *>(map) + frame->offset;
    for (int y = 0; y < size.height(); ++y) {
        const uchar *row = base + size_t(y) * step * frame->stride;
        char *out = luma.data() + qsizetype(y) * size.width();
        if (step == 1)
            std::memcpy(out, row, size_t(size.width()));
        else
            for (int x = 0; x < size.width(); ++x)
                out[x] = char(row[x * step]);
    }
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    ioctl(frame->fd, DMA_BUF_IOCTL_SYNC, &sync);
    munmap(map, length);
    codeBusy_ = true;
    QtConcurrent::run([luma, size] { return CodeScanner::decode(luma, size); })
        .then(this, [this](const QString &text) {
            codeBusy_ = false;
            if (!scanCodes_)
                return;
            if (!text.isEmpty()) {
                codeSeen_.restart();
                if (text != code_) {
                    code_ = text;
                    Q_EMIT codeChanged();
                }
            } else if (!code_.isEmpty() && codeSeen_.elapsed() > 2500) {
                code_.clear();
                Q_EMIT codeChanged();
            }
        });
}

void CameraSession::setColorFilter(const QVariantList &filter)
{
    if (filter == colorFilter_ || (!filter.isEmpty() && filter.size() != 12))
        return;
    colorFilter_ = filter;
    Q_EMIT colorFilterChanged();
}

// A photo through a colour filter (3x4 affine on RGB in 0..1).
static void filterImage(QImage &image, const QVector<float> &m)
{
    if (m.size() != 12)
        return;
    image = image.convertToFormat(QImage::Format_RGB888);
    std::vector<int> rows(size_t(image.height()));
    std::iota(rows.begin(), rows.end(), 0);
    QtConcurrent::blockingMap(rows, [&](int y) {
        uchar *p = image.scanLine(y);
        for (int x = 0; x < image.width(); ++x, p += 3) {
            const float r = p[0] / 255.0f, g = p[1] / 255.0f, b = p[2] / 255.0f;
            for (int c = 0; c < 3; ++c) {
                const float v = m[4 * c] * r + m[4 * c + 1] * g + m[4 * c + 2] * b + m[4 * c + 3];
                p[c] = uchar(std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f));
            }
        }
    });
}

void CameraSession::setPortrait(bool on)
{
    if (on == portrait_)
        return;
    portrait_ = on;
    Q_EMIT portraitChanged();
}

void CameraSession::setPanorama(bool on)
{
    if (on == panorama_)
        return;
    panorama_ = on;
    Q_EMIT panoramaChanged();
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, on] { worker->setPanorama(on); });
}

// The newest viewfinder frame, about 240 pixels across, upright as the
// viewfinder shows it, into the cache: the thumbnail until the photo is in.
void CameraSession::snapshotThumbnail(bool mirror)
{
    const std::optional<CameraFrame> frame = frames_.peek();
    constexpr quint32 nv12 = 0x3231564e, nv21 = 0x3132564e;
    if (!frame || frame->fd < 0 || (frame->fourcc != nv12 && frame->fourcc != nv21) || frame->size.isEmpty())
        return;
    const size_t length = frame->offset + frame->length;
    void *map = mmap(nullptr, length, PROT_READ, MAP_SHARED, frame->fd, 0);
    if (map == MAP_FAILED)
        return;
    const int step = std::max(2, frame->size.width() / 240) & ~1;
    QImage small(frame->size.width() / step, frame->size.height() / step, QImage::Format_RGB32);
    dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
    ioctl(frame->fd, DMA_BUF_IOCTL_SYNC, &sync);
    const auto *base = static_cast<const uchar *>(map) + frame->offset;
    const bool vu = frame->fourcc == nv21;
    for (int y = 0; y < small.height(); ++y) {
        auto *out = reinterpret_cast<QRgb *>(small.scanLine(y));
        const uchar *luma = base + size_t(y * step) * frame->stride;
        const uchar *chroma = base + frame->uvOffset + size_t(y * step / 2) * frame->stride;
        for (int x = 0; x < small.width(); ++x) {
            const int Y = luma[x * step] - 16;
            const uchar *c = chroma + (x * step / 2) * 2;
            const int U = (vu ? c[1] : c[0]) - 128, V = (vu ? c[0] : c[1]) - 128;
            out[x] = qRgb(std::clamp((298 * Y + 409 * V + 128) >> 8, 0, 255),
                          std::clamp((298 * Y - 100 * U - 208 * V + 128) >> 8, 0, 255),
                          std::clamp((298 * Y + 516 * U + 128) >> 8, 0, 255));
        }
    }
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    ioctl(frame->fd, DMA_BUF_IOCTL_SYNC, &sync);
    munmap(map, length);
    QImage upright = small.transformed(QTransform().rotate(rotation_));
    if (mirror)
        upright = std::move(upright).flipped(Qt::Horizontal);
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) +
                           QStringLiteral("/omarchy-mobile");
    QDir().mkpath(folder);
    // Two names in turn, so the thumbnail's image reloads
    const QString path = folder + QStringLiteral("/camera-quick-%1.jpg").arg(++quickCount_ % 2);
    if (!upright.save(path, "JPEG", 85))
        return;
    quickThumbnail_ = QStringLiteral("file://") + path + QStringLiteral("?") + QString::number(quickCount_);
    Q_EMIT quickThumbnailChanged();
}

void CameraSession::setWatermark(bool on)
{
    if (on == watermark_)
        return;
    watermark_ = on;
    Q_EMIT watermarkChanged();
}

void CameraSession::setLivePhoto(bool on)
{
    if (on == livePhoto_)
        return;
    livePhoto_ = on;
    Q_EMIT livePhotoChanged();
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, on] { worker->setLivePhoto(on); });
}

void CameraSession::setHiRes(bool on)
{
    if (on == hiRes_)
        return;
    hiRes_ = on;
    Q_EMIT hiResChanged();
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, on] { worker->setHiRes(on); });
}

QString CameraSession::motionClip(const QString &path) const
{
    return MotionPhoto::clipFile(path);
}

void CameraSession::setIdPhoto(bool on)
{
    if (on == idPhoto_)
        return;
    idPhoto_ = on;
    Q_EMIT idPhotoChanged();
}

void CameraSession::setIdPhotoBackground(const QColor &color)
{
    if (color == idBackground_ || !color.isValid())
        return;
    idBackground_ = color;
    Q_EMIT idPhotoChanged();
}

void CameraSession::setIdPhotoSize(QSizeF millimetres)
{
    if (millimetres == idSize_ || millimetres.isEmpty())
        return;
    idSize_ = millimetres;
    Q_EMIT idPhotoChanged();
}

void CameraSession::setTiltShift(bool on)
{
    if (on == tiltShift_)
        return;
    tiltShift_ = on;
    Q_EMIT tiltShiftChanged();
}

void CameraSession::setTiltShiftCenter(qreal center)
{
    center = std::clamp(center, 0.0, 1.0);
    if (std::abs(center - tiltCenter_) < 1e-6)
        return;
    tiltCenter_ = center;
    Q_EMIT tiltShiftChanged();
}

void CameraSession::setTiltShiftWidth(qreal halfWidth)
{
    halfWidth = std::clamp(halfWidth, 0.02, 0.4);
    if (std::abs(halfWidth - tiltHalfWidth_) < 1e-6)
        return;
    tiltHalfWidth_ = halfWidth;
    Q_EMIT tiltShiftChanged();
}

void CameraSession::setDualView(const QString &layout)
{
    if (layout == dualView_ || (layout != QLatin1String("pip") && layout != QLatin1String("split") &&
                                layout != QLatin1String("off")))
        return;
    dualView_ = layout;
    Q_EMIT dualViewChanged();
    applyDualView();
}

void CameraSession::applyDualView()
{
    const int layout = dualView_ == QLatin1String("pip")     ? DualCompose::PictureInPicture
                       : dualView_ == QLatin1String("split") ? DualCompose::Split
                                                             : DualCompose::Off;
    const bool mirror = mirrorFront_;
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, layout, mirror] { worker->setDualView(layout, mirror); });
}

QVariantMap CameraSession::dualPlacement(qreal width, qreal height, qreal secondWidth, qreal secondHeight) const
{
    const int layout = dualView_ == QLatin1String("split") ? DualCompose::Split : DualCompose::PictureInPicture;
    const DualCompose::Placement p = DualCompose::place(QSizeF(width, height), QSizeF(secondWidth, secondHeight), layout);
    return { { QStringLiteral("second"), p.second },
             { QStringLiteral("secondSource"), p.secondSource },
             { QStringLiteral("first"), p.first },
             { QStringLiteral("firstSource"), p.firstSource } };
}

void CameraSession::setLongExposureBlend(const QString &blend)
{
    if (blend == longExposureBlend_ || (blend != QLatin1String("average") && blend != QLatin1String("lighten")))
        return;
    longExposureBlend_ = blend;
    Q_EMIT longExposureChanged();
    const int milliseconds = longExposure_;
    const int lighten = blend == QLatin1String("lighten") ? 1 : 0;
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, milliseconds, lighten] { worker->setLongExposure(milliseconds, lighten); });
}

void CameraSession::setVideoQuality(const QString &quality)
{
    static const QStringList qualities = { QStringLiteral("1080p30"), QStringLiteral("1080p60"),
                                           QStringLiteral("4k30"),    QStringLiteral("4k60"),
                                           QStringLiteral("8k30"),
                                           QStringLiteral("slow120"), QStringLiteral("slow240"),
                                           QStringLiteral("slow480") };
    if (!qualities.contains(quality) || quality == videoQuality_)
        return;
    videoQuality_ = quality;
    Q_EMIT videoQualityChanged();
    sendVideoFormat();
}

void CameraSession::setStabilization(bool on)
{
    if (on == stabilization_)
        return;
    stabilization_ = on;
    Q_EMIT videoQualityChanged();
    sendVideoFormat();
}

void CameraSession::setUltraSteady(bool on)
{
    if (on == ultraSteady_)
        return;
    ultraSteady_ = on;
    Q_EMIT videoQualityChanged();
    sendVideoFormat();
}

void CameraSession::setNightVideo(bool on)
{
    if (on == nightVideo_)
        return;
    nightVideo_ = on;
    Q_EMIT videoQualityChanged();
    sendVideoFormat();
}

void CameraSession::setTimeLapse(int speed)
{
    speed = std::clamp(speed, 0, 1920);
    if (speed == 1)
        speed = 0;
    if (speed == timeLapse_)
        return;
    timeLapse_ = speed;
    Q_EMIT videoQualityChanged();
    sendVideoFormat();
}

void CameraSession::setVideoCodec(const QString &codec)
{
    const QString wanted = codec == QLatin1String("hevc") && hevcAvailable() ? codec
                                                                              : QStringLiteral("h264");
    if (wanted == videoCodec_)
        return;
    videoCodec_ = wanted;
    Q_EMIT videoQualityChanged();
    const bool hevc = wanted == QLatin1String("hevc");
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, hevc] { worker->setVideoCodec(hevc); });
}

void CameraSession::sendVideoFormat()
{
    const bool uhd = videoQuality_.startsWith(QLatin1String("4k")) || videoQuality_.startsWith(QLatin1String("8k"));
    const QSize size = videoQuality_.startsWith(QLatin1String("8k")) ? QSize(7680, 4320)
                     : uhd ? QSize(3840, 2160) : QSize(1920, 1080);
    // slowN: N fps slow motion (1080p, 720p at 480); time-lapse at 30 fps, unstabilised
    const int lapse = timeLapse_;
    const int fps = lapse ? 30
                  : videoQuality_.startsWith(QLatin1String("slow")) ? videoQuality_.mid(4).toInt()
                  : videoQuality_.endsWith(QLatin1String("60"))  ? 60
                                                                 : 30;
    const int stabilization = !stabilization_ ? 0
                            : ultraSteady_ && !uhd && fps == 30 && !lapse ? 2 : 1;
    const bool night = nightVideo_ && fps == 30 && !lapse;
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, size, fps, stabilization, night, lapse] {
        worker->setVideoFormat(size, fps, stabilization, night, lapse);
    });
}

void CameraSession::capture()
{
    captureZoom_ = digitalZoom_;
    // At most two photos in flight: each merge holds several raw frames.
    // Stock processing queues and pipelines its own shots (StockCamera), so
    // like stock's camera it takes a few more, also while it captures or its
    // session starts.
    const bool stock = processing_ == QLatin1String("stock") || processing_ == QLatin1String("starting");
    const bool ready = state_ == QLatin1String("preview") ||
        (stock && (state_ == QLatin1String("capturing") || state_ == QLatin1String("starting")));
    // In video mode only while recording, on cameras that list
    // "videoSnapshot" (a photo from the video session).
    const bool snapshot = video_ && recording_ && cameraIndex_ >= 0 && cameraIndex_ < cameras_.size() &&
        cameras_[cameraIndex_].toMap().value(QStringLiteral("videoSnapshot")).toBool();
    if (!ready || pending_ >= (stock ? 5 : 2) || (video_ && !snapshot))
        return;
    ++pending_;
    const bool front = cameraIndex_ >= 0 && cameraIndex_ < cameras_.size() &&
        cameras_[cameraIndex_].toMap().value(QStringLiteral("location")) == QLatin1String("front");
    QVector<float> filter;
    for (const QVariant &value : colorFilter_)
        filter << value.toFloat();
    PhotoShape shape = video_ ? PhotoShape()
                       : idPhoto_ ? PhotoShape{ 0, false, false, {}, false, 0.5, 0.1, 0, true,
                                                idBackground_.rgb(), idSize_ }
                       : PhotoShape{ photoAspect_, front && mirrorFront_, portrait_, filter,
                                     tiltShift_ && !front, tiltCenter_, tiltHalfWidth_,
                                     deviceRotation_ };
    shape.watermark = watermark_ && !video_ && !idPhoto_;
    // A live photo: its clip comes from the backend
    std::shared_ptr<LiveClip> live;
    if (livePhoto_ && !video_ && !idPhoto_)
        live = shape.live = std::make_shared<LiveClip>();
    captureShapes_.push_back(shape);
    if (!video_)
        snapshotThumbnail(front);
    Q_EMIT pendingChanged();
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, live] {
        if (live)
            worker->setLiveClip(live);
        worker->capture();
    });
}

PhotoShape CameraSession::takeShape()
{
    if (captureShapes_.empty())
        return {};
    const PhotoShape shape = captureShapes_.front();
    captureShapes_.pop_front();
    return shape;
}

QStringList CameraSession::photoModes() const
{
    if (cameraIndex_ >= 0 && cameraIndex_ < cameras_.size()) {
        const QStringList modes = cameras_[cameraIndex_].toMap().value(QStringLiteral("photoModes")).toStringList();
        if (!modes.isEmpty())
            return modes;
    }
    return { QStringLiteral("common") };
}

void CameraSession::setPhotoMode(const QString &mode)
{
    if (mode == photoMode_ || !photoModes().contains(mode) || pending_ || recording_ ||
        state_ == QLatin1String("capturing") || video_)
        return;
    photoMode_ = mode;
    if (mode == QLatin1String("night")) {
        setFlash(QStringLiteral("off"));
        setDigitalZoom(1);
    }
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, mode] { worker->setPhotoMode(mode); });
    Q_EMIT photoModeChanged();
}

void CameraSession::setVideo(bool video)
{
    if (video == video_ || pending_ || state_ == QLatin1String("capturing") || recording_ || (video && !canRecord_))
        return;
    if (video)
        setPhotoMode(QStringLiteral("common"));
    video_ = video;
    Q_EMIT videoChanged();
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker, video] { worker->setVideo(video); });
}

void CameraSession::startRecording()
{
    if (!video_ || recording_ || state_ != QLatin1String("preview"))
        return;
    recording_ = true;
    Q_EMIT recordingChanged();
    CameraBackend *worker = worker_;
    const QString folder = photoFolder_;
    QMetaObject::invokeMethod(worker, [worker, folder] { worker->startRecording(folder); });
}

void CameraSession::stopRecording()
{
    if (!recording_)
        return;
    CameraBackend *worker = worker_;
    QMetaObject::invokeMethod(worker, [worker] { worker->stopRecording(); });
}

void CameraSession::setState(const QString &state, const QString &error)
{
    if (state == state_ && error == error_)
        return;
    state_ = state;
    error_ = error;
    Q_EMIT stateChanged();
}

void CameraSession::writeStill(QImage image, StillInfo info)
{
    const QString folder = photoFolder_;
    QtConcurrent::run([image = std::move(image), info, folder]() {
        QString error;
        const QString path = StillWriter::write(image, info, folder, &error);
        return path.isEmpty() ? QStringLiteral("!") + error : path;
    }).then(this, [this](const QString &result) { finishPhoto(result); });
}

void CameraSession::mergeBurst(std::shared_ptr<std::vector<RawFrame>> frames, RawLayout layout,
                               int rotation, QString model, PhotoShape shape)
{
    const QString folder = photoFolder_;
    const double zoom = captureZoom_;
    QtConcurrent::run([frames, layout, rotation, model, folder, zoom, shape]() {
        MergeReport report;
        const QImage image = RawMerge::process(*frames, layout, model, &report);
        QStringList shifts;
        for (size_t i = 0; i < report.shifts.size(); ++i)
            shifts << QStringLiteral("%1,%2 (%3% left out)")
                          .arg(report.shifts[i][0]).arg(report.shifts[i][1])
                          .arg(qRound(report.rejected[i] * 100));
        QStringList sharpness;
        for (double value : report.sharpness)
            sharpness << QString::number(value, 'f', 2);
        qInfo().noquote() << "Merged" << report.frames << "frames in" << report.milliseconds
                          << "ms on frame" << report.reference << "(sharpness"
                          << sharpness.join(QStringLiteral(" ")) + QStringLiteral("); shifts")
                          << shifts.join(QStringLiteral("; "));
        if (image.isNull())
            return QStringLiteral("!The photo could not be processed");
        const RawFrame &first = frames->front();
        const StillInfo info{ rotation, first.exposureUs,
                              first.analogueGain * first.digitalGain, model, zoom, shape.aspect,
                              shape.mirror };
        QString error;
        const QString path = StillWriter::write(image, info, folder, &error);
        return path.isEmpty() ? QStringLiteral("!") + error : path;
    }).then(this, [this](const QString &result) { finishPhoto(result); });
}

void CameraSession::writeJpeg(QByteArray jpeg, PhotoShape shape)
{
    const QString folder = photoFolder_;
    const QStringList helper = portraitHelper_;
    const double strength = portraitStrength_;
    QtConcurrent::run([jpeg = std::move(jpeg), folder, shape, helper, strength]() mutable {
        QString error;
        // An ID photo: nothing else is done to it
        if (shape.idPhoto) {
            const QByteArray id = IdPhoto::apply(jpeg, helper, shape.idBackground, shape.idSize, &error);
            const QString path = id.isEmpty() ? QString() : StillWriter::save(id, folder, &error);
            return path.isEmpty() ? QStringLiteral("!") + error : path;
        }
        // Portrait: the background blurred; the photo as it came if that
        // fails (the reason in the log).
        if (shape.portrait) {
            QString portraitError;
            const QByteArray blurred = Portrait::apply(jpeg, helper, strength, &portraitError);
            if (!blurred.isEmpty())
                jpeg = blurred;
            else
                qWarning().noquote() << "Portrait:" << portraitError;
        }
        // Tilt-shift: the miniature look; as it came if that fails
        if (shape.tiltShift) {
            QString tiltError;
            const QByteArray tilted = TiltShift::apply(jpeg, shape.tiltCenter, shape.tiltHalfWidth, shape.turn, &tiltError);
            if (!tilted.isEmpty())
                jpeg = tilted;
            else
                qWarning().noquote() << "Tilt-shift:" << tiltError;
        }
        // A colour filter: decoded, filtered, encoded again, its metadata kept.
        if (shape.filter.size() == 12) {
            QImage image = QImage::fromData(jpeg, "JPEG");
            if (!image.isNull()) {
                filterImage(image, shape.filter);
                QBuffer buffer;
                buffer.open(QIODevice::WriteOnly);
                QImageWriter writer(&buffer, "jpeg");
                writer.setQuality(94);
                if (writer.write(image))
                    jpeg = StillWriter::withMetadataOf(buffer.data(), jpeg);
            }
        }
        QByteArray shaped = StillWriter::reshape(jpeg, shape.aspect, shape.mirror);
        // The watermark under it, as cut; as it came if that fails
        if (shape.watermark) {
            QString markError;
            const QByteArray marked = Watermark::apply(shaped, StillWriter::deviceModel(), &markError);
            if (!marked.isEmpty())
                shaped = marked;
            else
                qWarning().noquote() << "Watermark:" << markError;
        }
        // A live photo: its clip after it (a motion photo), once it is made
        QString extension = QStringLiteral("jpg");
        if (shape.live && shape.live->wait(8000) && !shape.live->mp4.isEmpty()) {
            shaped = MotionPhoto::make(shaped, shape.live->mp4, shape.live->atUs);
            extension = QStringLiteral("MP.jpg");
        }
        const QString path = StillWriter::save(shaped, folder, &error, extension);
        return path.isEmpty() ? QStringLiteral("!") + error : path;
    }).then(this, [this](const QString &result) { finishPhoto(result); });
}

void CameraSession::finishPhoto(const QString &result)
{
    pending_ = std::max(0, pending_ - 1);
    // Nothing in flight: no shape is waiting either.
    if (!pending_)
        captureShapes_.clear();
    Q_EMIT pendingChanged();
    if (result.startsWith(QLatin1Char('!'))) {
        Q_EMIT photoFailed(result.mid(1));
        return;
    }
    lastPhoto_ = result;
    Q_EMIT lastPhotoChanged();
    Q_EMIT photoSaved(result);
}

CameraWorker::CameraWorker(FrameQueue *frames)
    : frames_(frames)
{
}

CameraWorker::~CameraWorker()
{
    close();
}

void CameraWorker::open(int index)
{
    if (!manager_) {
        manager_ = std::make_unique<CameraManager>();
        if (manager_->start()) {
            manager_.reset();
            Q_EMIT failed(QStringLiteral("The camera system did not start"));
            return;
        }
        cameras_ = manager_->cameras();
        if (cameras_.empty()) {
            // Look again next time: the camera drivers may still be loading.
            manager_.reset();
            Q_EMIT failed(QStringLiteral("No camera found"));
            return;
        }
        // Equal megapixel counts do not identify the main lens. Use physical
        // sensor area when every camera on that side supplies pixel pitch.
        // Choose one metric per side so missing metadata cannot make the
        // comparator inconsistent; otherwise retain pixel-count ordering.
        std::array<bool, 3> haveSensorArea{ true, true, true };
        for (const auto &camera : cameras_)
            haveSensorArea[side(camera)] &= sensorArea(camera) > 0;
        std::stable_sort(cameras_.begin(), cameras_.end(), [&haveSensorArea](const auto &a, const auto &b) {
            if (side(a) != side(b))
                return side(a) < side(b);
            return haveSensorArea[side(a)] ? sensorArea(a) > sensorArea(b)
                                          : pixels(a) > pixels(b);
        });
        static const char *const sides[] = { "back", "front", "external" };
        QVariantList list;
        for (const auto &camera : cameras_)
            list.append(QVariantMap{ { QStringLiteral("model"), modelName(camera) },
                                     { QStringLiteral("location"),
                                       QString::fromLatin1(sides[side(camera)]) } });
        Q_EMIT camerasFound(list);
    }

    index = std::clamp(index, 0, int(cameras_.size()) - 1);
    const std::shared_ptr<Camera> chosen = cameras_[index];
    if (camera_ == chosen)
        return;
    release();
    if (chosen->acquire()) {
        Q_EMIT failed(QStringLiteral("Another app is using the camera"));
        return;
    }

    camera_ = chosen;
    camera_->requestCompleted.connect(this, &CameraWorker::onRequestCompleted);

    const ControlList &props = camera_->properties();
    // libcamera states the mounting rotation counter-clockwise; the preview
    // and photos turn the frame clockwise by the rest of a full turn.
    rotation_ = (360 - props.get(properties::Rotation).value_or(0) % 360) % 360;
    front_ = side(camera_) == 1;
    model_ = modelName(camera_);
    activeArea_ = {};
    if (const auto areas = props.get(properties::PixelArrayActiveAreas); areas && !areas->empty())
        activeArea_ = (*areas)[0];
    else if (const auto size = props.get(properties::PixelArraySize))
        activeArea_ = Rectangle(*size);
    canFocus_ = supports(camera_, controls::AfMode);
    pending_ = ControlList(camera_->controls());
    pendingSet_ = false;
    focusWindow_ = false;
    lensPosition_ = -1.0f;

    Q_EMIT opened(index, model_, rotation_, canFocus_);
}

void CameraWorker::release()
{
    if (!camera_)
        return;
    stopStream();
    mode_ = Off;
    camera_->requestCompleted.disconnect(this);
    camera_->release();
    camera_.reset();
}

void CameraWorker::close()
{
    if (camera_)
        stopPreview();
    release();
    cameras_.clear();
    manager_.reset();
}

bool CameraWorker::configure(StreamRole role, QSize size, unsigned int buffers, bool withRaw)
{
    rawStream_ = nullptr;
    config_ = withRaw ? camera_->generateConfiguration({ role, StreamRole::Raw })
                      : camera_->generateConfiguration({ role });
    if (!config_ || config_->empty() || (withRaw && config_->size() < 2))
        return false;

    StreamConfiguration &cfg = config_->at(0);
    // 32-bit RGB, which the viewfinder can hand to the GPU as it is.
    const std::vector<PixelFormat> offered = cfg.formats().pixelformats();
    for (const PixelFormat &format : { formats::ABGR8888, formats::XBGR8888,
                                       formats::ARGB8888, formats::XRGB8888 }) {
        if (std::find(offered.begin(), offered.end(), format) != offered.end()) {
            cfg.pixelFormat = format;
            break;
        }
    }
    if (size.isValid())
        cfg.size = Size(size.width(), size.height());
    cfg.bufferCount = buffers;

    if (withRaw)
        config_->at(1).bufferCount = buffers;

    if (config_->validate() == CameraConfiguration::Invalid ||
        camera_->configure(config_.get()))
        return false;

    stream_ = cfg.stream();
    streamSize_ = QSize(cfg.size.width, cfg.size.height);
    stride_ = cfg.stride;
    fourcc_ = cfg.pixelFormat.fourcc();
    if (withRaw) {
        const StreamConfiguration &raw = config_->at(1);
        if (!RawLayout::fromName(QString::fromStdString(raw.pixelFormat.toString()),
                                 QSize(raw.size.width, raw.size.height), raw.stride,
                                 &rawLayout_))
            return false;
        rawStream_ = raw.stream();
    }

    allocator_ = std::make_unique<FrameBufferAllocator>(camera_);
    if (allocator_->allocate(stream_) < 0 || (rawStream_ && allocator_->allocate(rawStream_) < 0))
        return false;

    requests_.clear();
    const auto &frames = allocator_->buffers(stream_);
    for (size_t i = 0; i < frames.size(); ++i) {
        std::unique_ptr<Request> request = camera_->createRequest();
        if (!request || request->addBuffer(stream_, frames[i].get()))
            return false;
        if (rawStream_) {
            const auto &raws = allocator_->buffers(rawStream_);
            if (i >= raws.size() || request->addBuffer(rawStream_, raws[i].get()))
                return false;
        }
        requests_.push_back(std::move(request));
    }
    return true;
}

bool CameraWorker::startStream(const ControlList &initial)
{
    ++generation_;
    stillFrames_ = 0;
    stableFrames_ = 0;
    lastExposure_ = -1;
    lastGain_ = -1.0;
    lastColour_ = { -1.0f, -1.0f };
    stillTaken_ = false;
    focusState_ = -1;

    if (camera_->start(initial.empty() ? nullptr : &initial))
        return false;
    for (const std::unique_ptr<Request> &request : requests_)
        queue(request.get());
    return true;
}

void CameraWorker::stopStream()
{
    if (!camera_ || !stream_)
        return;
    // Leaving the stream, for any reason, ends a video.
    if (recordingFrames_.exchange(false)) {
        QString error;
        const QString path = recorder_.stop(&error);
        Q_EMIT recordingStopped(path, error);
    }
    // A photo cut short, by the app going to the background or a switch of
    // camera, still has to leave the count of photos in flight.
    const bool interrupted = burst_ || (mode_ == Still && !stillTaken_);
    camera_->stop();
    unmapFrames();
    ++generation_;
    burstWanted_ = 0;
    burst_.reset();
    frames_->clear();
    requests_.clear();
    allocator_.reset();
    config_.reset();
    stream_ = nullptr;
    rawStream_ = nullptr;
    if (interrupted)
        Q_EMIT stillFailed(QStringLiteral("The photo was interrupted"));
}

void CameraWorker::startPreview(QSize size)
{
    if (!camera_ || mode_ == Preview)
        return;
    previewSize_ = size;
    // Video: the viewfinder shows the recording's own 16:9 frames, so it
    // frames what is recorded. Photos: with the raw stream where the
    // pipeline offers it; otherwise stills reconfigure to full resolution.
    const bool ready = video_
        ? configure(StreamRole::VideoRecording, kVideoSize, kPreviewBuffers, false)
        : configure(StreamRole::Viewfinder, size, kPreviewBuffers, true) ||
              configure(StreamRole::Viewfinder, size, kPreviewBuffers, false);
    if (!ready) {
        Q_EMIT failed(QStringLiteral("The camera could not be set up"));
        return;
    }
    mode_ = Preview;
    // As for stills, the first request repeats the start controls: after a
    // still in manual focus, continuous focus must reach the image processor.
    const ControlList initial = focusControls();
    pending_ = initial;
    pendingSet_ = true;
    if (!startStream(initial)) {
        mode_ = Off;
        Q_EMIT failed(QStringLiteral("The camera did not start"));
        return;
    }
    Q_EMIT streamingChanged(QStringLiteral("preview"));
}

void CameraWorker::stopPreview()
{
    stopStream();
    mode_ = Off;
    Q_EMIT streamingChanged(QStringLiteral("off"));
}

void CameraWorker::setVideo(bool video)
{
    if (video == video_)
        return;
    video_ = video;
    if (mode_ != Preview)
        return;
    stopStream();
    mode_ = Off;
    startPreview(previewSize_);
}

void CameraWorker::startRecording(const QString &folder)
{
    QString error;
    if (!video_ || mode_ != Preview || recordingFrames_)
        error = QStringLiteral("The camera is busy");
    else if (recorder_.start(folder, streamSize_, fourcc_, heldRotation(rotation_, front_), &error))
        recordingFrames_ = true;
    if (!recordingFrames_)
        Q_EMIT recordingStopped({}, error);
}

void CameraWorker::stopRecording()
{
    if (!recordingFrames_.exchange(false))
        return;
    QString error;
    const QString path = recorder_.stop(&error);
    Q_EMIT recordingStopped(path, error);
}

void CameraWorker::recordFrame(Request *request, const FrameBuffer *buffer)
{
    // libcamera's thread. Buffers are mapped once each and kept until the
    // stream stops.
    const FrameBuffer::Plane &plane = buffer->planes()[0];
    const int fd = plane.fd.get();
    auto it = maps_.find(fd);
    if (it == maps_.end()) {
        const size_t length = plane.offset + plane.length;
        void *map = mmap(nullptr, length, PROT_READ, MAP_SHARED, fd, 0);
        if (map == MAP_FAILED)
            return;
        it = maps_.emplace(fd, std::make_pair(map, length)).first;
    }
    dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
    ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
    const qint64 captured = request->metadata().get(controls::SensorTimestamp)
                                .value_or(qint64(buffer->metadata().timestamp));
    recorder_.push(static_cast<const uchar *>(it->second.first) + plane.offset, stride_, captured);
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
}

void CameraWorker::unmapFrames()
{
    for (const auto &[fd, map] : maps_)
        munmap(map.first, map.second);
    maps_.clear();
}

ControlList CameraWorker::focusControls() const
{
    ControlList controls(camera_->controls());
    if (!canFocus_)
        return controls;

    controls.set(controls::AfMode, controls::AfModeContinuous);
    if (!supports(camera_, controls::AfMetering))
        return controls;

    if (focusWindow_ && supports(camera_, controls::AfWindows)) {
        // A window a fifth of the frame across, centred on the tap.
        const Rectangle &area = activeArea_;
        const int width = area.width / 5;
        const int height = area.height / 5;
        const int x = std::clamp(area.x + int(focusPoint_.x() * area.width) - width / 2,
                                 area.x, area.x + int(area.width) - width);
        const int y = std::clamp(area.y + int(focusPoint_.y() * area.height) - height / 2,
                                 area.y, area.y + int(area.height) - height);
        controls.set(controls::AfMetering, controls::AfMeteringWindows);
        controls.set(controls::AfWindows, { Rectangle(x, y, width, height) });
    } else {
        controls.set(controls::AfMetering, controls::AfMeteringAuto);
    }
    return controls;
}

void CameraWorker::setFocusWindow(QPointF framePoint, bool enabled)
{
    focusWindow_ = enabled;
    focusPoint_ = framePoint;
    if (!canFocus_ || mode_ != Preview)
        return;
    pending_ = focusControls();
    pendingSet_ = true;
}

void CameraWorker::queue(Request *request)
{
    if (pendingSet_) {
        request->controls().merge(pending_);
        pending_.clear();
        pendingSet_ = false;
    }
    camera_->queueRequest(request);
}

void CameraWorker::requeue(const CameraFrame &frame)
{
    if (frame.generation != generation_ || mode_ != Preview || !camera_)
        return;
    frame.request->reuse(Request::ReuseBuffers);
    queue(frame.request);
}

void CameraWorker::capture()
{
    if (mode_ != Preview || video_) {
        Q_EMIT stillFailed(QStringLiteral("The camera is not ready"));
        return;
    }
    if (rawStream_ && rawRenderable_ && !burst_) {
        captureBurst();
        return;
    }

    // Keep the focus the preview found: the still is a new configuration,
    // and continuous autofocus would otherwise scan again.
    const float lens = lensPosition_;
    stopStream();
    mode_ = Still;
    Q_EMIT streamingChanged(QStringLiteral("still"));

    if (!configure(StreamRole::StillCapture, QSize(), kStillBuffers, false)) {
        mode_ = Off;
        Q_EMIT stillFailed(QStringLiteral("The camera could not take a photo"));
        startPreview(previewSize_);
        return;
    }
    // Start controls do not reach every pipeline's image processor, so the
    // first request carries the focus as well.
    ControlList initial(camera_->controls());
    if (canFocus_ && lens >= 0.0f && supports(camera_, controls::LensPosition)) {
        initial.set(controls::AfMode, controls::AfModeManual);
        initial.set(controls::LensPosition, lens);
        pending_ = initial;
        pendingSet_ = true;
    }
    if (!startStream(initial)) {
        mode_ = Off;
        Q_EMIT stillFailed(QStringLiteral("The camera could not take a photo"));
        startPreview(previewSize_);
    }
}

void CameraWorker::captureBurst()
{
    // The next frames, as many as the light needs: one in good light, up to
    // eight in the dark. The preview keeps running throughout.
    const int count = RawMerge::framesForGain(totalGain_);
    auto frames = std::make_shared<std::vector<RawFrame>>();
    frames->reserve(count);
    burst_ = frames;
    burstWaitsForFocus_ = canFocus_;
    burstFocusDeadline_ = std::chrono::duration_cast<std::chrono::nanoseconds>(
        (std::chrono::steady_clock::now() + kBurstFocusWait).time_since_epoch()).count();
    burstWanted_ = count;
    Q_EMIT burstStarted();
}

void CameraWorker::keepBurstFrame(Request *request, const FrameBuffer *raw)
{
    // libcamera's thread.
    std::shared_ptr<std::vector<RawFrame>> frames = burst_;
    if (!frames || raw->planes().empty())
        return;
    // Frames taken while the lens still moves would blur the merge: wait for
    // autofocus to settle (October 15: a tele burst shot mid-scan was soft).
    if (burstWaitsForFocus_) {
        const auto state = request->metadata().get(controls::AfState);
        const qint64 now = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        if (state && *state == controls::AfStateScanning && now < burstFocusDeadline_)
            return;
        burstWaitsForFocus_ = false;
    }

    const FrameBuffer::Plane &plane = raw->planes()[0];
    const size_t bytes = size_t(rawLayout_.stride) * rawLayout_.size.height();
    const size_t length = plane.offset + plane.length;
    void *map = mmap(nullptr, length, PROT_READ, MAP_SHARED, plane.fd.get(), 0);
    if (map == MAP_FAILED)
        return;

    RawFrame frame;
    frame.data.resize(bytes);
    dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
    ioctl(plane.fd.get(), DMA_BUF_IOCTL_SYNC, &sync);
    std::memcpy(frame.data.data(), static_cast<const uint8_t *>(map) + plane.offset,
                std::min<size_t>(bytes, plane.length));
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    ioctl(plane.fd.get(), DMA_BUF_IOCTL_SYNC, &sync);
    munmap(map, length);

    const ControlList &metadata = request->metadata();
    frame.exposureUs = metadata.get(controls::ExposureTime).value_or(0);
    frame.analogueGain = metadata.get(controls::AnalogueGain).value_or(1.0f);
    frame.digitalGain = metadata.get(controls::DigitalGain).value_or(1.0f);
    if (const auto gains = metadata.get(controls::ColourGains))
        frame.colourGains = { (*gains)[0], (*gains)[1] };
    if (const auto ccm = metadata.get(controls::ColourCorrectionMatrix))
        std::copy(ccm->begin(), ccm->end(), frame.ccm.begin());
    frame.saturation = metadata.get(controls::Saturation).value_or(1.0f);
    frame.contrast = metadata.get(controls::Contrast).value_or(1.0f);
    frame.gamma = metadata.get(controls::Gamma).value_or(2.2f);
    if (const auto black = metadata.get(controls::SensorBlackLevels))
        frame.blackLevel16 = (*black)[0];
    frame.colourTemperature = metadata.get(controls::ColourTemperature).value_or(0);
    if (frames->empty())
        dumpBurstFrame(request, frame);
    frames->push_back(std::move(frame));

    if (--burstWanted_ == 0) {
        burst_.reset();
        if (burstDone)
            burstDone(frames, rawLayout_, heldRotation(rotation_, front_), model_);
    }
}

void CameraWorker::dumpBurstFrame(Request *request, const RawFrame &frame)
{
    // For tuning: OMARCHY_CAMERA_DUMP=<folder> keeps the first raw frame of
    // each burst, its settings, and the image processor's own rendering of it.
    const QString folder = qEnvironmentVariable("OMARCHY_CAMERA_DUMP");
    if (folder.isEmpty() || !QDir().mkpath(folder))
        return;
    QFile raw(folder + QStringLiteral("/raw.bin"));
    if (raw.open(QIODevice::WriteOnly))
        raw.write(reinterpret_cast<const char *>(frame.data.data()), qint64(frame.data.size()));
    QFile info(folder + QStringLiteral("/raw.txt"));
    if (info.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QTextStream out(&info);
        out << "size " << rawLayout_.size.width() << ' ' << rawLayout_.size.height() << '\n'
            << "stride " << rawLayout_.stride << '\n'
            << "bits " << rawLayout_.bits << '\n'
            << "packed " << int(rawLayout_.csi2Packed) << '\n'
            << "red " << rawLayout_.redX << ' ' << rawLayout_.redY << '\n'
            << "exposure " << frame.exposureUs << '\n'
            << "analogue " << frame.analogueGain << '\n'
            << "digital " << frame.digitalGain << '\n'
            << "gains " << frame.colourGains[0] << ' ' << frame.colourGains[1] << '\n'
            << "ccm";
        for (float v : frame.ccm)
            out << ' ' << v;
        out << '\n'
            << "saturation " << frame.saturation << '\n'
            << "contrast " << frame.contrast << '\n'
            << "gamma " << frame.gamma << '\n'
            << "black " << frame.blackLevel16 << '\n'
            << "kelvin " << frame.colourTemperature << '\n'
            << "model " << model_ << '\n';
    }
    if (const FrameBuffer *buffer = request->findBuffer(stream_))
        copyFrame(buffer, streamSize_, stride_, fourcc_).save(folder + QStringLiteral("/isp.png"));
}

void CameraWorker::onRequestCompleted(Request *request)
{
    // libcamera's thread.
    if (request->status() == Request::RequestCancelled)
        return;

    const ControlList &metadata = request->metadata();
    if (const auto state = metadata.get(controls::AfState)) {
        if (focusState_.exchange(*state) != *state && mode_ == Preview)
            Q_EMIT focusStateChanged(focusName(*state));
    }
    if (const auto lens = metadata.get(controls::LensPosition); lens && mode_ == Preview)
        lensPosition_ = *lens;

    if (const auto gain = metadata.get(controls::AnalogueGain))
        totalGain_ = *gain * metadata.get(controls::DigitalGain).value_or(1.0f);
    rawRenderable_ = metadata.contains(controls::ColourGains.id()) &&
                     metadata.contains(controls::ColourCorrectionMatrix.id());

    const FrameBuffer *buffer = stream_ ? request->findBuffer(stream_) : nullptr;
    if (!buffer)
        return;
    if (mode_ == Preview && rawStream_ && burstWanted_ > 0) {
        if (const FrameBuffer *raw = request->findBuffer(rawStream_))
            keepBurstFrame(request, raw);
    }

    if (mode_ == Still) {
        handleStill(request, buffer);
        return;
    }
    if (mode_ != Preview || buffer->planes().empty())
        return;
    if (recordingFrames_)
        recordFrame(request, buffer);

    const FrameBuffer::Plane &plane = buffer->planes()[0];
    CameraFrame frame;
    frame.request = request;
    frame.generation = generation_;
    frame.fd = plane.fd.get();
    frame.offset = plane.offset;
    frame.length = plane.length;
    frame.size = streamSize_;
    frame.stride = stride_;
    frame.fourcc = fourcc_;
    frame.sequence = buffer->metadata().sequence;
    frames_->publish(frame);
    Q_EMIT frameReady();
}

void CameraWorker::handleStill(Request *request, const FrameBuffer *buffer)
{
    // libcamera's thread.
    if (stillTaken_)
        return;

    const ControlList &metadata = request->metadata();
    const qint64 exposure = metadata.get(controls::ExposureTime).value_or(-1);
    const double gain = metadata.get(controls::AnalogueGain).value_or(-1.0f);
    std::array<float, 2> colour{ -1.0f, -1.0f };
    if (const auto gains = metadata.get(controls::ColourGains))
        colour = { (*gains)[0], (*gains)[1] };
    const auto near = [](float a, float b) { return std::abs(a - b) <= 0.01f * std::max(a, b); };

    ++stillFrames_;
    const bool same = exposure == lastExposure_ && gain == lastGain_ &&
                      near(colour[0], lastColour_[0]) && near(colour[1], lastColour_[1]);
    stableFrames_ = same ? stableFrames_ + 1 : 0;
    lastExposure_ = exposure;
    lastGain_ = gain;
    lastColour_ = colour;

    const bool settled = stillFrames_ > kStillMinFrames && stableFrames_ >= kStillStableFrames;
    if (!settled && stillFrames_ < kStillMaxFrames) {
        request->reuse(Request::ReuseBuffers);
        camera_->queueRequest(request);
        return;
    }

    stillTaken_ = true;
    const QImage image = copyFrame(buffer, streamSize_, stride_, fourcc_);
    QMetaObject::invokeMethod(this, [this, image, exposure, gain] {
        finishStill(image, exposure, gain);
    }, Qt::QueuedConnection);
}

void CameraWorker::finishStill(const QImage &image, qint64 exposureUs, double gain)
{
    stopStream();
    mode_ = Off;
    if (image.isNull())
        Q_EMIT failed(QStringLiteral("The photo could not be read from the camera"));
    else
        Q_EMIT stillCaptured(image, heldRotation(rotation_, front_), exposureUs, gain, model_);
    startPreview(previewSize_);
}
