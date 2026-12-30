#include "viewfinder.h"
#include "camerasession.h"
#include "videoplayer.h"

#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QQuickWindow>
#include <QRunnable>
#include <QSGGeometryNode>
#include <QSGMaterial>
#include <QSGMaterialShader>
#include <QSGSimpleTextureNode>
#include <QtQuick/qsgtexture_platform.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#include <linux/dma-buf.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace {

struct EglFunctions {
    PFNEGLCREATEIMAGEKHRPROC createImage = nullptr;
    PFNEGLDESTROYIMAGEKHRPROC destroyImage = nullptr;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC targetTexture = nullptr;

    static const EglFunctions &get()
    {
        static const EglFunctions functions = [] {
            EglFunctions f;
            f.createImage = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(
                eglGetProcAddress("eglCreateImageKHR"));
            f.destroyImage = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(
                eglGetProcAddress("eglDestroyImageKHR"));
            f.targetTexture = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
                eglGetProcAddress("glEGLImageTargetTexture2DOES"));
            return f;
        }();
        return functions;
    }

    bool usable() const { return createImage && destroyImage && targetTexture; }
};

constexpr quint32 fourcc(char a, char b, char c, char d)
{
    return quint32(a) | quint32(b) << 8 | quint32(c) << 16 | quint32(d) << 24;
}
constexpr quint32 kNV12 = fourcc('N', 'V', '1', '2');
constexpr quint32 kNV21 = fourcc('N', 'V', '2', '1');
constexpr quint32 kR8 = fourcc('R', '8', ' ', ' ');
constexpr quint32 kGR88 = fourcc('G', 'R', '8', '8');

bool twoPlaneYuv(quint32 format)
{
    return format == kNV12 || format == kNV21;
}

// A two-plane YUV frame: the luma and chroma planes as textures, turned into
// RGB by shaders/yuv.frag.
class YuvMaterial : public QSGMaterial
{
public:
    QSGTexture *luma = nullptr;
    QSGTexture *chroma = nullptr;
    bool swapChroma = false; // NV21: V before U

    QSGMaterialType *type() const override
    {
        static QSGMaterialType type;
        return &type;
    }
    QSGMaterialShader *createShader(QSGRendererInterface::RenderMode) const override;
    int compare(const QSGMaterial *other) const override
    {
        const auto *o = static_cast<const YuvMaterial *>(other);
        if (luma != o->luma)
            return luma < o->luma ? -1 : 1;
        if (chroma != o->chroma)
            return chroma < o->chroma ? -1 : 1;
        return int(swapChroma) - int(o->swapChroma);
    }
};

class YuvShader : public QSGMaterialShader
{
public:
    YuvShader()
    {
        setShaderFileName(VertexStage, QStringLiteral(":/omarchycamera/shaders/yuv.vert.qsb"));
        setShaderFileName(FragmentStage, QStringLiteral(":/omarchycamera/shaders/yuv.frag.qsb"));
    }

    bool updateUniformData(RenderState &state, QSGMaterial *material, QSGMaterial *) override
    {
        QByteArray *buffer = state.uniformData();
        if (state.isMatrixDirty()) {
            const QMatrix4x4 matrix = state.combinedMatrix();
            std::memcpy(buffer->data(), matrix.constData(), 64);
        }
        if (state.isOpacityDirty()) {
            const float opacity = state.opacity();
            std::memcpy(buffer->data() + 64, &opacity, 4);
        }
        const float swap = static_cast<YuvMaterial *>(material)->swapChroma ? 1.0f : 0.0f;
        std::memcpy(buffer->data() + 68, &swap, 4);
        return true;
    }

    void updateSampledImage(RenderState &state, int binding, QSGTexture **texture,
                            QSGMaterial *material, QSGMaterial *) override
    {
        auto *yuv = static_cast<YuvMaterial *>(material);
        QSGTexture *t = binding == 1 ? yuv->luma : yuv->chroma;
        if (t)
            t->commitTextureOperations(state.rhi(), state.resourceUpdateBatch());
        *texture = t;
    }
};

QSGMaterialShader *YuvMaterial::createShader(QSGRendererInterface::RenderMode) const
{
    return new YuvShader;
}

class YuvNode : public QSGGeometryNode
{
public:
    YuvNode() : geometry_(QSGGeometry::defaultAttributes_TexturedPoint2D(), 4)
    {
        setGeometry(&geometry_);
        setMaterial(&material_);
    }

    void set(QSGTexture *luma, QSGTexture *chroma, bool swapChroma, const QRectF &rect, const QRectF &source)
    {
        if (material_.luma != luma || material_.chroma != chroma ||
            material_.swapChroma != swapChroma) {
            material_.luma = luma;
            material_.chroma = chroma;
            material_.swapChroma = swapChroma;
            markDirty(DirtyMaterial);
        }
        if (rect != rect_ || source != source_) {
            rect_ = rect;
            source_ = source;
            QSGGeometry::updateTexturedRectGeometry(&geometry_, rect, source);
            markDirty(DirtyGeometry);
        }
    }

private:
    QSGGeometry geometry_;
    YuvMaterial material_;
    QRectF rect_, source_;
};

// The part of a frame taken at FRAME_ZOOM that shows ZOOM, in the frame's
// unit coordinates: the camera's frames follow a zoom change a few frames
// late, so the shown one is scaled up meanwhile (as stock's viewfinder does).
// Zooming out waits for the frames (they hold no more than they show).
QRectF zoomed(qreal zoom, float frameZoom)
{
    if (frameZoom <= 0 || zoom <= frameZoom * 1.001)
        return QRectF(0, 0, 1, 1);
    const qreal side = 1 / std::min<qreal>(zoom / frameZoom, 8);
    return QRectF((1 - side) / 2, (1 - side) / 2, side, side);
}

QRectF fitted(const QRectF &bounds, const QSizeF &frame)
{
    if (frame.isEmpty() || bounds.isEmpty())
        return bounds;
    const QSizeF size = frame.scaled(bounds.size(), Qt::KeepAspectRatio);
    return QRectF(bounds.x() + (bounds.width() - size.width()) / 2,
                  bounds.y() + (bounds.height() - size.height()) / 2, size.width(),
                  size.height());
}

} // namespace

// Textures for the frames on screen. Lives on the render thread.
class ViewfinderTextures
{
public:
    ~ViewfinderTextures()
    {
        clearImported();
        delete copied_;
    }

    // Returns the texture showing frame, or nullptr if it cannot be shown.
    // A two-plane YUV frame shows through yuvLuma() and yuvChroma() instead,
    // when they can be imported.
    QSGTexture *show(QQuickWindow *window, const CameraFrame &frame)
    {
        if (frame.generation != generation_) {
            // A new configuration: every old buffer is gone.
            clearImported();
            generation_ = frame.generation;
        }
        size_ = frame.size;
        zoom_ = frame.zoom;
        yuv_ = false;
        if (twoPlaneYuv(frame.fourcc)) {
            if (zeroCopy && importedYuv(window, frame)) {
                yuv_ = true;
                swapChroma_ = frame.fourcc == kNV21;
                return nullptr;
            }
            zeroCopy = false;
            return copyYuv(window, frame);
        }
        if (zeroCopy) {
            if (QSGTexture *texture = imported(window, frame))
                return texture;
            zeroCopy = false;
        }
        return copy(window, frame);
    }

    QSize size() const { return size_; }
    // The zoom ratio the shown frame was taken at (0: not known).
    float zoom() const { return zoom_; }
    bool yuv() const { return yuv_; }
    QSGTexture *yuvLuma() const { return luma_; }
    QSGTexture *yuvChroma() const { return chroma_; }
    bool swapChroma() const { return swapChroma_; }
    bool zeroCopy = true;

private:
    struct Entry {
        int fd;
        EGLImageKHR image;
        GLuint texture;
        QSGTexture *sgTexture;
        quint32 offset = 0; // two-plane YUV: which plane
        ino_t buffer = 0;   // the dma-buf's own inode
    };

    // The dma-buf an fd names. Imports are found by fd, but a closed fd's
    // number comes back for the next buffer opened, and a stock session that
    // follows another without a new generation (a camera or lens switch, a
    // setting's own session) hands its buffers over under the old numbers:
    // the old imports then showed the old buffers, frames from seconds before
    // and from the other camera cycling with the live ones (October 18).
    static ino_t bufferOf(int fd)
    {
        struct stat st;
        return fstat(fd, &st) == 0 ? st.st_ino : 0;
    }

    // The import of fd (at offset) while it still names the same buffer; an
    // import of another buffer under that number is released.
    QSGTexture *cached(int fd, quint32 offset, ino_t buffer)
    {
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->fd != fd || it->offset != offset)
                continue;
            if (it->buffer == buffer)
                return it->sgTexture;
            if (it->sgTexture == luma_ || it->sgTexture == chroma_)
                luma_ = chroma_ = nullptr;
            release(*it);
            entries_.erase(it);
            return nullptr;
        }
        return nullptr;
    }

    static void release(const Entry &entry)
    {
        QOpenGLContext *context = QOpenGLContext::currentContext();
        const EglFunctions &egl = EglFunctions::get();
        const EGLDisplay display = eglGetCurrentDisplay();
        delete entry.sgTexture;
        if (context)
            context->functions()->glDeleteTextures(1, &entry.texture);
        if (egl.usable() && display != EGL_NO_DISPLAY)
            egl.destroyImage(display, entry.image);
    }

    // One plane of a dma-buf as a texture of format, w x h at offset.
    QSGTexture *importPlane(QQuickWindow *window, int fd, quint32 format, QSize size,
                            quint32 offset, quint32 stride)
    {
        const ino_t buffer = bufferOf(fd);
        if (QSGTexture *texture = cached(fd, offset, buffer))
            return texture;
        const EglFunctions &egl = EglFunctions::get();
        QOpenGLContext *context = QOpenGLContext::currentContext();
        const EGLDisplay display = eglGetCurrentDisplay();
        if (!egl.usable() || !context || display == EGL_NO_DISPLAY)
            return nullptr;
        const EGLint attributes[] = {
            EGL_WIDTH, size.width(),
            EGL_HEIGHT, size.height(),
            EGL_LINUX_DRM_FOURCC_EXT, static_cast<EGLint>(format),
            EGL_DMA_BUF_PLANE0_FD_EXT, fd,
            EGL_DMA_BUF_PLANE0_OFFSET_EXT, static_cast<EGLint>(offset),
            EGL_DMA_BUF_PLANE0_PITCH_EXT, static_cast<EGLint>(stride),
            EGL_NONE,
        };
        const EGLImageKHR image = egl.createImage(display, EGL_NO_CONTEXT,
                                                  EGL_LINUX_DMA_BUF_EXT, nullptr, attributes);
        if (image == EGL_NO_IMAGE_KHR)
            return nullptr;
        QOpenGLFunctions *gl = context->functions();
        GLuint texture = 0;
        gl->glGenTextures(1, &texture);
        gl->glBindTexture(GL_TEXTURE_2D, texture);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        egl.targetTexture(GL_TEXTURE_2D, image);
        gl->glBindTexture(GL_TEXTURE_2D, 0);
        QSGTexture *sgTexture = QNativeInterface::QSGOpenGLTexture::fromNative(
            texture, window, size, QQuickWindow::TextureIsOpaque);
        entries_.push_back({ fd, image, texture, sgTexture, offset, buffer });
        return sgTexture;
    }

    // The luma plane as R8, the chroma plane as GR88 at half size.
    bool importedYuv(QQuickWindow *window, const CameraFrame &frame)
    {
        QSGTexture *luma = importPlane(window, frame.fd, kR8, frame.size, frame.offset, frame.stride);
        QSGTexture *chroma = luma ? importPlane(window, frame.fd, kGR88, frame.size / 2,
                                                frame.offset + frame.uvOffset, frame.stride)
                                  : nullptr;
        if (!chroma)
            return false;
        luma_ = luma;
        chroma_ = chroma;
        return true;
    }

    // Without imports: the frame converted on the CPU (full-range BT.601).
    QSGTexture *copyYuv(QQuickWindow *window, const CameraFrame &frame)
    {
        const size_t length = frame.offset + frame.length;
        void *map = mmap(nullptr, length, PROT_READ, MAP_SHARED, frame.fd, 0);
        if (map == MAP_FAILED)
            return copied_;
        dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
        ioctl(frame.fd, DMA_BUF_IOCTL_SYNC, &sync);
        const auto *base = static_cast<const uchar *>(map) + frame.offset;
        const bool nv21 = frame.fourcc == kNV21;
        QImage image(frame.size, QImage::Format_RGBX8888);
        for (int y = 0; y < frame.size.height(); ++y) {
            const uchar *luma = base + size_t(y) * frame.stride;
            const uchar *chroma = base + frame.uvOffset + size_t(y / 2) * frame.stride;
            uchar *out = image.scanLine(y);
            for (int x = 0; x < frame.size.width(); ++x) {
                const float l = luma[x];
                const float u = chroma[(x & ~1) + (nv21 ? 1 : 0)] - 128.0f;
                const float v = chroma[(x & ~1) + (nv21 ? 0 : 1)] - 128.0f;
                out[4 * x] = uchar(std::clamp(l + 1.402f * v, 0.0f, 255.0f));
                out[4 * x + 1] = uchar(std::clamp(l - 0.344136f * u - 0.714136f * v, 0.0f, 255.0f));
                out[4 * x + 2] = uchar(std::clamp(l + 1.772f * u, 0.0f, 255.0f));
                out[4 * x + 3] = 255;
            }
        }
        sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
        ioctl(frame.fd, DMA_BUF_IOCTL_SYNC, &sync);
        munmap(map, length);
        delete copied_;
        copied_ = window->createTextureFromImage(image);
        return copied_;
    }

    QSGTexture *imported(QQuickWindow *window, const CameraFrame &frame)
    {
        const ino_t buffer = bufferOf(frame.fd);
        if (QSGTexture *texture = cached(frame.fd, 0, buffer))
            return texture;

        const EglFunctions &egl = EglFunctions::get();
        QOpenGLContext *context = QOpenGLContext::currentContext();
        const EGLDisplay display = eglGetCurrentDisplay();
        if (!egl.usable() || !context || display == EGL_NO_DISPLAY)
            return nullptr;

        const EGLint attributes[] = {
            EGL_WIDTH, frame.size.width(),
            EGL_HEIGHT, frame.size.height(),
            EGL_LINUX_DRM_FOURCC_EXT, static_cast<EGLint>(frame.fourcc),
            EGL_DMA_BUF_PLANE0_FD_EXT, frame.fd,
            EGL_DMA_BUF_PLANE0_OFFSET_EXT, static_cast<EGLint>(frame.offset),
            EGL_DMA_BUF_PLANE0_PITCH_EXT, static_cast<EGLint>(frame.stride),
            EGL_NONE,
        };
        const EGLImageKHR image = egl.createImage(display, EGL_NO_CONTEXT,
                                                  EGL_LINUX_DMA_BUF_EXT, nullptr, attributes);
        if (image == EGL_NO_IMAGE_KHR)
            return nullptr;

        QOpenGLFunctions *gl = context->functions();
        GLuint texture = 0;
        gl->glGenTextures(1, &texture);
        gl->glBindTexture(GL_TEXTURE_2D, texture);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        egl.targetTexture(GL_TEXTURE_2D, image);
        gl->glBindTexture(GL_TEXTURE_2D, 0);

        QSGTexture *sgTexture = QNativeInterface::QSGOpenGLTexture::fromNative(
            texture, window, frame.size, QQuickWindow::TextureIsOpaque);
        entries_.push_back({ frame.fd, image, texture, sgTexture, 0, buffer });
        return sgTexture;
    }

    QSGTexture *copy(QQuickWindow *window, const CameraFrame &frame)
    {
        const size_t length = frame.offset + frame.length;
        void *map = mmap(nullptr, length, PROT_READ, MAP_SHARED, frame.fd, 0);
        if (map == MAP_FAILED)
            return copied_;

        dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
        ioctl(frame.fd, DMA_BUF_IOCTL_SYNC, &sync);
        // Byte order R, G, B, X: right for ABGR8888 and XBGR8888, which the
        // session asks for first. The ARGB fallbacks would show R and B swapped.
        const QImage view(static_cast<const uchar *>(map) + frame.offset, frame.size.width(),
                          frame.size.height(), frame.stride, QImage::Format_RGBX8888);
        const QImage image = view.copy();
        sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
        ioctl(frame.fd, DMA_BUF_IOCTL_SYNC, &sync);
        munmap(map, length);

        delete copied_;
        copied_ = window->createTextureFromImage(image);
        return copied_;
    }

    void clearImported()
    {
        for (const Entry &entry : entries_)
            release(entry);
        entries_.clear();
        luma_ = chroma_ = nullptr;
    }

    std::vector<Entry> entries_;
    QSGTexture *luma_ = nullptr;
    QSGTexture *chroma_ = nullptr;
    bool yuv_ = false;
    bool swapChroma_ = false;
    QSGTexture *copied_ = nullptr;
    quint64 generation_ = 0;
    QSize size_;
    float zoom_ = 0;
};

namespace {

class CleanupJob : public QRunnable
{
public:
    explicit CleanupJob(ViewfinderTextures *textures) : textures_(textures) {}
    void run() override { delete textures_; }

private:
    ViewfinderTextures *textures_;
};

} // namespace

Viewfinder::Viewfinder(QQuickItem *parent)
    : QQuickItem(parent)
{
    setFlag(ItemHasContents);
}

Viewfinder::~Viewfinder() = default;

void Viewfinder::setSession(CameraSession *session)
{
    if (session == session_)
        return;
    if (session_)
        disconnect(session_, nullptr, this, nullptr);
    session_ = session;
    connectSession();
    Q_EMIT sessionChanged();
    update();
}

void Viewfinder::setSecondary(bool secondary)
{
    if (secondary == secondary_)
        return;
    if (session_)
        disconnect(session_, nullptr, this, nullptr);
    secondary_ = secondary;
    connectSession();
    Q_EMIT secondaryChanged();
    update();
}

void Viewfinder::connectSession()
{
    if (!session_)
        return;
    if (secondary_) {
        connect(session_, &CameraSession::dualFrameReady, this, &QQuickItem::update);
        return;
    }
    connect(session_, &CameraSession::frameReady, this, &QQuickItem::update);
    // Between frames too: the shown one follows the zoom (see zoomed()).
    connect(session_, &CameraSession::zoomChanged, this, &QQuickItem::update);
}

void Viewfinder::setPlayer(VideoPlayer *player)
{
    if (player == player_)
        return;
    if (player_)
        disconnect(player_, nullptr, this, nullptr);
    player_ = player;
    if (player_)
        connect(player_, &VideoPlayer::frameReady, this, &QQuickItem::update);
    Q_EMIT playerChanged();
    update();
}

QSGNode *Viewfinder::updatePaintNode(QSGNode *old, UpdatePaintNodeData *)
{
    // The camera's frames (dual view's second camera's with secondary), or
    // a video's (neither zoomed).
    FrameQueue *queue = session_ ? (secondary_ ? session_->dualFrames() : session_->frames())
                        : player_ ? player_->frames() : nullptr;
    if (!queue) {
        delete old;
        return nullptr;
    }
    const qreal zoom = session_ && !secondary_ ? session_->zoom() : 0;

    if (!textures_)
        textures_ = new ViewfinderTextures;
    if (window()->rendererInterface()->graphicsApi() != QSGRendererInterface::OpenGL)
        textures_->zeroCopy = false;

    // The kind of node follows the frames: YUV planes through the YUV
    // material, everything else as one RGB texture.
    auto *simple = dynamic_cast<QSGSimpleTextureNode *>(old);
    QSGTexture *texture = simple ? simple->texture() : nullptr;
    if (const std::optional<CameraFrame> frame = queue->take())
        texture = textures_->show(window(), *frame);

    if (textures_->yuv()) {
        auto *node = dynamic_cast<YuvNode *>(old);
        if (!node) {
            delete old;
            node = new YuvNode;
        }
        node->set(textures_->yuvLuma(), textures_->yuvChroma(), textures_->swapChroma(),
                  fitted(boundingRect(), textures_->size()), zoomed(zoom, textures_->zoom()));
        if (textures_->zeroCopy != zeroCopy_) {
            zeroCopy_ = textures_->zeroCopy;
            QMetaObject::invokeMethod(this, &Viewfinder::zeroCopyChanged, Qt::QueuedConnection);
        }
        return node;
    }
    if (!simple && old) {
        delete old;
        old = nullptr;
    }
    auto *node = simple;

    if (textures_->zeroCopy != zeroCopy_) {
        zeroCopy_ = textures_->zeroCopy;
        QMetaObject::invokeMethod(this, &Viewfinder::zeroCopyChanged, Qt::QueuedConnection);
    }

    if (!texture) {
        delete node;
        return nullptr;
    }
    if (!node) {
        node = new QSGSimpleTextureNode;
        node->setOwnsTexture(false);
        node->setFiltering(QSGTexture::Linear);
    }
    node->setTexture(texture);
    node->setRect(fitted(boundingRect(), textures_->size()));
    const QRectF source = zoomed(zoom, textures_->zoom());
    const QSizeF pixels = texture->textureSize();
    node->setSourceRect(QRectF(source.x() * pixels.width(), source.y() * pixels.height(),
                               source.width() * pixels.width(), source.height() * pixels.height()));
    return node;
}

void Viewfinder::releaseResources()
{
    if (textures_ && window()) {
        window()->scheduleRenderJob(new CleanupJob(textures_),
                                    QQuickWindow::BeforeSynchronizingStage);
        textures_ = nullptr;
    }
}

void Viewfinder::itemChange(ItemChange change, const ItemChangeData &value)
{
    if (change == ItemSceneChange && value.window)
        connect(value.window, &QQuickWindow::sceneGraphInvalidated, this,
                &Viewfinder::invalidateSceneGraph, Qt::DirectConnection);
    QQuickItem::itemChange(change, value);
}

void Viewfinder::invalidateSceneGraph()
{
    // Render thread, GL context current.
    delete textures_;
    textures_ = nullptr;
}
