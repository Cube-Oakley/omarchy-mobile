#include "idphoto.h"

#include "imageblur.h"
#include "portrait.h"

#include <QBuffer>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace ImageBlur;

namespace IdPhoto {

QByteArray apply(const QByteArray &jpeg, const QStringList &helper, QRgb background, QSizeF millimetres,
                 QString *error)
{
    QBuffer input;
    input.setData(jpeg);
    QImageReader reader(&input, "jpeg");
    reader.setAutoTransform(true);
    const QImage image = reader.read().convertToFormat(QImage::Format_RGB888);
    if (image.isNull() || millimetres.isEmpty()) {
        *error = QStringLiteral("The photo could not be read");
        return {};
    }
    int mw = 0, mh = 0;
    std::vector<float> matte = Portrait::matte(image, helper, &mw, &mh, error);
    if (matte.empty())
        return {};
    // Someone framed for an ID photo: one region (the matte finds bits of a
    // scene with no one in it, here and there) with most of the matte, at
    // least a twelfth of the picture, down to its bottom edge. The rest of
    // the matte goes.
    std::vector<int> region(matte.size(), 0);
    int largest = 0, largestSize = 0, regions = 0;
    size_t person = 0;
    for (size_t start = 0; start < matte.size(); ++start) {
        if (matte[start] <= 0.5f || region[start])
            continue;
        const int id = ++regions;
        int size = 0;
        std::vector<size_t> stack = { start };
        region[start] = id;
        while (!stack.empty()) {
            const size_t at = stack.back();
            stack.pop_back();
            ++size;
            const int x = int(at % size_t(mw)), y = int(at / size_t(mw));
            const size_t next[4] = { x > 0 ? at - 1 : at, x + 1 < mw ? at + 1 : at,
                                     y > 0 ? at - size_t(mw) : at, y + 1 < mh ? at + size_t(mw) : at };
            for (size_t n : next)
                if (n != at && !region[n] && matte[n] > 0.5f) {
                    region[n] = id;
                    stack.push_back(n);
                }
        }
        person += size_t(size);
        if (size > largestSize) {
            largestSize = size;
            largest = id;
        }
    }
    int bottomWidth = 0;
    for (int x = 0; x < mw; ++x)
        bottomWidth += region[size_t(mh - 1) * mw + x] == largest;
    if (!largest || largestSize < 0.85 * double(person) || largestSize < double(matte.size()) / 12 ||
        bottomWidth < mw / 10) {
        *error = QStringLiteral("No one is in the picture: frame a head and shoulders");
        return {};
    }
    for (size_t i = 0; i < matte.size(); ++i)
        if (matte[i] > 0.5f && region[i] != largest)
            matte[i] = 0;

    // The person in the matte: each row's width, the top of the head
    std::vector<int> widths(static_cast<size_t>(mh), 0), firsts(static_cast<size_t>(mh), -1);
    int top = -1, bottom = -1;
    for (int y = 0; y < mh; ++y) {
        int first = -1, last = -1;
        for (int x = 0; x < mw; ++x)
            if (matte[size_t(y) * mw + x] > 0.5f) {
                if (first < 0)
                    first = x;
                last = x;
            }
        if (first < 0)
            continue;
        widths[size_t(y)] = last - first + 1;
        firsts[size_t(y)] = first;
        if (top < 0)
            top = y;
        bottom = y;
    }
    if (top < 0 || bottom - top < mh / 8) {
        *error = QStringLiteral("No one is in the picture");
        return {};
    }
    // The head: widest before the neck narrows (below eight tenths of the
    // widest so far); its middle there
    int headWidth = 0, headRow = top;
    for (int y = top; y <= bottom; ++y) {
        if (widths[size_t(y)] > headWidth) {
            headWidth = widths[size_t(y)];
            headRow = y;
        }
        if (y > top + 4 && widths[size_t(y)] < 0.8 * headWidth)
            break;
        if (y - top > (bottom - top) * 2 / 5) {	// no neck in sight: the top's width
            headRow = std::min(bottom, top + (bottom - top) / 7);
            headWidth = widths[size_t(headRow)];
            break;
        }
    }
    const double centre = firsts[size_t(headRow)] + headWidth / 2.0;

    // The cut, in the picture's pixels: the head (about 1.3 times as tall as
    // wide) about two thirds of its height, its top a tenth down
    const double toX = double(image.width()) / mw, toY = double(image.height()) / mh;
    const double aspect = millimetres.width() / millimetres.height();
    double height = 1.3 * headWidth * toX / 0.68, width = height * aspect;
    if (width > image.width()) {
        width = image.width();
        height = width / aspect;
    }
    if (height > image.height()) {
        height = image.height();
        width = height * aspect;
    }
    const double left = std::clamp(centre * toX - width / 2, 0.0, image.width() - width);
    const double upper = std::clamp(top * toY - 0.09 * height, 0.0, image.height() - height);

    // At 600 dpi, the person over the background
    const int outWidth = int(std::lround(millimetres.width() / 25.4 * 600));
    const int outHeight = int(std::lround(millimetres.height() / 25.4 * 600));
    const QImage cut = image.copy(QRect(int(left), int(upper), int(width), int(height)))
                           .scaled(outWidth, outHeight, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    QImage out(outWidth, outHeight, QImage::Format_RGB888);
    const float back[3] = { float(qRed(background)), float(qGreen(background)), float(qBlue(background)) };
    bands(outHeight, [&](int y) {
        const uchar *in = cut.constScanLine(y);
        uchar *to = out.scanLine(y);
        const float my = float((upper + (y + 0.5) * height / outHeight) / toY - 0.5);
        for (int x = 0; x < outWidth; ++x) {
            const float mx = float((left + (x + 0.5) * width / outWidth) / toX - 0.5);
            const float a = sample(matte, mw, mh, 1, 0, mx, my);
            for (int k = 0; k < 3; ++k)
                to[3 * x + k] = uchar(std::clamp(a * in[3 * x + k] + (1 - a) * back[k] + 0.5f, 0.0f, 255.0f));
        }
    });
    const int dotsPerMetre = int(std::lround(600 / 0.0254));
    out.setDotsPerMeterX(dotsPerMetre);
    out.setDotsPerMeterY(dotsPerMetre);
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    QImageWriter writer(&buffer, "jpeg");
    writer.setQuality(95);
    if (!writer.write(out)) {
        *error = writer.errorString();
        return {};
    }
    return buffer.data();
}

} // namespace IdPhoto
