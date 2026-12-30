#include "dualcompose.h"

#include <QPainter>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace DualCompose {

namespace {

// The part of a picture of aspect `source` (width / height) that fills an
// area of aspect `area`, centred, in 0..1 of the picture.
QRectF cover(double source, double area)
{
    if (source > area) {
        const double w = area / source;
        return QRectF((1 - w) / 2, 0, w, 1);
    }
    const double h = source / area;
    return QRectF(0, (1 - h) / 2, 1, h);
}

// A W x H plane shown turned r degrees clockwise: where its pixel (x, y)
// shows upright, and which pixel shows at upright (u, v).
inline void toUpright(int r, int w, int h, int x, int y, int &u, int &v)
{
    switch (r) {
    case 90: u = h - 1 - y; v = x; break;
    case 180: u = w - 1 - x; v = h - 1 - y; break;
    case 270: u = y; v = w - 1 - x; break;
    default: u = x; v = y; break;
    }
}

inline void fromUpright(int r, int w, int h, int u, int v, int &x, int &y)
{
    switch (r) {
    case 90: x = v; y = h - 1 - u; break;
    case 180: x = w - 1 - u; y = h - 1 - v; break;
    case 270: x = w - 1 - v; y = u; break;
    default: x = u; y = v; break;
    }
}

QSize uprightSize(QSize size, int rotation)
{
    return rotation % 180 ? size.transposed() : size;
}

// One plane (luma: sub 1, one byte a sample; chroma: sub 2, two) of src's
// sourceRect (of it upright) into dest's destRect (of it upright).
void drawPlane(const Picture &dest, int rotation, const Picture &src, int srcRotation, bool mirror,
               const QRectF &destRect, const QRectF &sourceRect, int sub)
{
    const int w = dest.size.width() / sub, h = dest.size.height() / sub;
    const int sw = src.size.width() / sub, sh = src.size.height() / sub;
    const QSize up = uprightSize(QSize(w, h), rotation), srcUp = uprightSize(QSize(sw, sh), srcRotation);
    const int u0 = std::clamp(int(std::lround(destRect.left() * up.width())), 0, up.width());
    const int u1 = std::clamp(int(std::lround(destRect.right() * up.width())), u0, up.width());
    const int v0 = std::clamp(int(std::lround(destRect.top() * up.height())), 0, up.height());
    const int v1 = std::clamp(int(std::lround(destRect.bottom() * up.height())), v0, up.height());
    if (u1 <= u0 || v1 <= v0)
        return;
    // Upright source position for each upright column and row of the area
    std::vector<int> su(size_t(u1 - u0)), sv(size_t(v1 - v0));
    for (int u = u0; u < u1; ++u) {
        double s = (u - u0 + 0.5) / (u1 - u0);
        if (mirror)
            s = 1 - s;
        su[size_t(u - u0)] = std::clamp(int((sourceRect.left() + sourceRect.width() * s) * srcUp.width()), 0,
                                        srcUp.width() - 1);
    }
    for (int v = v0; v < v1; ++v) {
        const double t = (v - v0 + 0.5) / (v1 - v0);
        sv[size_t(v - v0)] = std::clamp(int((sourceRect.top() + sourceRect.height() * t) * srcUp.height()), 0,
                                        srcUp.height() - 1);
    }
    // Shrinking a lot: each sample the mean of four, which keeps fine
    // detail from flickering
    const bool average = double(sourceRect.width() * srcUp.width()) > 1.5 * (u1 - u0);
    // The area in dest's buffer
    int xa, ya, xb, yb;
    fromUpright(rotation, w, h, u0, v0, xa, ya);
    fromUpright(rotation, w, h, u1 - 1, v1 - 1, xb, yb);
    const int x0 = std::min(xa, xb), x1 = std::max(xa, xb), y0 = std::min(ya, yb), y1 = std::max(ya, yb);
    const uchar *from = src.data + (sub == 2 ? src.uvOffset : 0);
    uchar *to = dest.data + (sub == 2 ? dest.uvOffset : 0);
    const bool swap = src.vu != dest.vu;
    for (int y = y0; y <= y1; ++y) {
        uchar *row = to + size_t(y) * dest.stride;
        for (int x = x0; x <= x1; ++x) {
            int u, v, sx, sy;
            toUpright(rotation, w, h, x, y, u, v);
            fromUpright(srcRotation, sw, sh, su[size_t(u - u0)], sv[size_t(v - v0)], sx, sy);
            if (average) {
                sx = std::min(sx, sw - 2);
                sy = std::min(sy, sh - 2);
            }
            if (sub == 1) {
                const uchar *p = from + size_t(sy) * src.stride + sx;
                row[x] = average ? uchar((p[0] + p[1] + p[src.stride] + p[src.stride + 1] + 2) / 4) : p[0];
            } else {
                const uchar *p = from + size_t(sy) * src.stride + 2 * size_t(sx);
                uchar a, b;
                if (average) {
                    const uchar *q = p + src.stride;
                    a = uchar((p[0] + p[2] + q[0] + q[2] + 2) / 4);
                    b = uchar((p[1] + p[3] + q[1] + q[3] + 2) / 4);
                } else {
                    a = p[0];
                    b = p[1];
                }
                row[2 * x] = swap ? b : a;
                row[2 * x + 1] = swap ? a : b;
            }
        }
    }
}

// A white frame around destRect (of dest upright), `width` pixels inside it.
void frame(const Picture &dest, int rotation, const QRectF &destRect, int width)
{
    const int w = dest.size.width(), h = dest.size.height();
    const QSize up = uprightSize(dest.size, rotation);
    const int u0 = int(std::lround(destRect.left() * up.width())), u1 = int(std::lround(destRect.right() * up.width()));
    const int v0 = int(std::lround(destRect.top() * up.height())), v1 = int(std::lround(destRect.bottom() * up.height()));
    for (int v = std::max(0, v0); v < std::min(up.height(), v1); ++v)
        for (int u = std::max(0, u0); u < std::min(up.width(), u1); ++u) {
            if (u >= u0 + width && u < u1 - width && v >= v0 + width && v < v1 - width)
                continue;
            int x, y;
            fromUpright(rotation, w, h, u, v, x, y);
            dest.data[size_t(y) * dest.stride + x] = 235;
            uchar *chroma = dest.data + dest.uvOffset + size_t(y / 2) * dest.stride + 2 * size_t(x / 2);
            chroma[0] = chroma[1] = 128;
        }
}

} // namespace

Placement place(QSizeF upright, QSizeF secondUpright, int layout)
{
    Placement p;
    p.first = p.firstSource = p.secondSource = QRectF(0, 0, 1, 1);
    if (upright.isEmpty() || secondUpright.isEmpty())
        return p;
    const double aspect = upright.width() / upright.height();
    const double secondAspect = secondUpright.width() / secondUpright.height();
    if (layout == Split) {
        const bool portrait = upright.height() >= upright.width();
        p.first = portrait ? QRectF(0, 0, 1, 0.5) : QRectF(0, 0, 0.5, 1);
        p.second = portrait ? QRectF(0, 0.5, 1, 0.5) : QRectF(0.5, 0, 0.5, 1);
        const double half = portrait ? aspect * 2 : aspect / 2;
        p.firstSource = cover(aspect, half);
        p.secondSource = cover(secondAspect, half);
        return p;
    }
    // Picture in picture: the short side a third of the picture's (less a
    // little), in from the top right corner
    const double shortSide = std::min(upright.width(), upright.height());
    const double small = 0.3 * shortSide, margin = 0.04 * shortSide;
    const double w = secondAspect < 1 ? small : small * secondAspect;
    const double h = secondAspect < 1 ? small / secondAspect : small;
    p.second = QRectF((upright.width() - margin - w) / upright.width(), margin / upright.height(),
                      w / upright.width(), h / upright.height());
    return p;
}

void compose(const Picture &into, int rotation, const Picture &second, int secondRotation, bool mirror,
             int layout, std::vector<uchar> &scratch)
{
    if (layout != PictureInPicture && layout != Split)
        return;
    const QSize upright = uprightSize(into.size, rotation);
    const Placement p = place(upright, uprightSize(second.size, secondRotation), layout);
    if (layout == Split) {
        // The first's middle moves into its half: from a copy
        const size_t bytes = into.uvOffset + size_t(into.stride) * size_t(into.size.height()) / 2;
        scratch.resize(bytes);
        std::memcpy(scratch.data(), into.data, bytes);
        Picture first = into;
        first.data = scratch.data();
        for (int sub : { 1, 2 })
            drawPlane(into, rotation, first, rotation, false, p.first, p.firstSource, sub);
    }
    for (int sub : { 1, 2 })
        drawPlane(into, rotation, second, secondRotation, mirror, p.second, p.secondSource, sub);
    if (layout == PictureInPicture)
        frame(into, rotation, p.second, std::max(2, std::min(upright.width(), upright.height()) / 270));
}

QImage composeImages(const QImage &first, const QImage &second, int layout)
{
    QImage out = first.convertToFormat(QImage::Format_RGB32);
    if ((layout != PictureInPicture && layout != Split) || second.isNull())
        return out;
    const Placement p = place(first.size(), second.size(), layout);
    const auto in = [](const QRectF &r, QSizeF size) {
        return QRectF(r.x() * size.width(), r.y() * size.height(), r.width() * size.width(),
                      r.height() * size.height());
    };
    QPainter painter(&out);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    if (layout == Split)
        painter.drawImage(in(p.first, out.size()), first, in(p.firstSource, first.size()));
    const QRectF target = in(p.second, out.size());
    painter.drawImage(target, second, in(p.secondSource, second.size()));
    if (layout == PictureInPicture) {
        const double width = std::max(2.0, std::min(out.width(), out.height()) / 270.0);
        painter.setPen(QPen(Qt::white, width));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(target.adjusted(width / 2, width / 2, -width / 2, -width / 2));
    }
    return out;
}

} // namespace DualCompose
