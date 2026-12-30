#include "tiltshift.h"

#include "imageblur.h"
#include "stillwriter.h"

#include <QBuffer>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace ImageBlur;

namespace TiltShift {

QByteArray apply(const QByteArray &jpeg, double center, double halfWidth, int turn, QString *error)
{
    QBuffer input;
    input.setData(jpeg);
    QImageReader reader(&input, "jpeg");
    reader.setAutoTransform(false);
    const QImageIOHandler::Transformations stored = reader.transformation();
    const QImage image = reader.read().convertToFormat(QImage::Format_RGB888);
    if (image.isNull()) {
        *error = QStringLiteral("The photo could not be read");
        return {};
    }
    // The band across the picture as held: rows at c (across) or columns.
    // The phone turned 90 clockwise has the screen's top on the right.
    turn = ((turn % 360) + 360) % 360;
    bool across = turn == 0 || turn == 180;
    double c = turn == 90 || turn == 180 ? 1 - center : center;
    // ...and in the JPEG's own pixels, which its orientation turns upright
    // (90: upright (u, v) is stored (v, 1 - u); 270: (1 - v, u)).
    if (stored == QImageIOHandler::TransformationRotate90) {
        if (!across)
            c = 1 - c;
        across = !across;
    } else if (stored == QImageIOHandler::TransformationRotate270) {
        if (across)
            c = 1 - c;
        across = !across;
    } else if (stored == QImageIOHandler::TransformationRotate180) {
        c = 1 - c;
    }

    // Two blurs at a quarter of the size: a little, and a lot
    const int width = image.width(), height = image.height();
    const int qw = std::max(16, width / 4), qh = std::max(16, height / 4);
    const QImage quarter = image.scaled(qw, qh, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    std::vector<float> near(size_t(qw) * qh * 3);
    bands(qh, [&](int y) {
        const uchar *row = quarter.constScanLine(y);
        for (int i = 0; i < qw * 3; ++i)
            near[size_t(y) * qw * 3 + i] = row[i];
    });
    std::vector<float> far = near;
    const int shortSide = std::min(qw, qh);
    for (int pass = 0; pass < 3; ++pass) {
        boxBlur(near, qw, qh, 3, std::max(1, int(std::lround(shortSide * 0.006))));
        boxBlur(far, qw, qh, 3, std::max(2, int(std::lround(shortSide * 0.024))));
    }
    // How blurred each row (or column) is: not in the band, then more and
    // more over a quarter of the picture beyond it
    const int along = across ? height : width;
    std::vector<float> amount(static_cast<size_t>(along));
    for (int i = 0; i < along; ++i) {
        const double d = std::max(0.0, std::abs((i + 0.5) / along - c) - halfWidth);
        const double t = std::clamp(d / 0.25, 0.0, 1.0);
        amount[size_t(i)] = float(t * t * (3 - 2 * t));
    }

    QImage out(width, height, QImage::Format_RGB888);
    bands(height, [&](int y) {
        const uchar *in = image.constScanLine(y);
        uchar *to = out.scanLine(y);
        const float qy = (y + 0.5f) * qh / height - 0.5f;
        for (int x = 0; x < width; ++x) {
            const float a = amount[size_t(across ? y : x)];
            float rgb[3];
            for (int k = 0; k < 3; ++k)
                rgb[k] = in[3 * x + k];
            if (a > 0) {
                const float qx = (x + 0.5f) * qw / width - 0.5f;
                for (int k = 0; k < 3; ++k) {
                    const float n = sample(near, qw, qh, 3, k, qx, qy);
                    rgb[k] = a < 0.5f ? rgb[k] + (n - rgb[k]) * 2 * a
                                      : n + (sample(far, qw, qh, 3, k, qx, qy) - n) * (2 * a - 1);
                }
            }
            // The miniature's colours: more saturated, a little more contrast
            const float luma = 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
            for (int k = 0; k < 3; ++k) {
                const float v = (luma + (rgb[k] - luma) * 1.25f - 128) * 1.06f + 128;
                to[3 * x + k] = uchar(std::clamp(v + 0.5f, 0.0f, 255.0f));
            }
        }
    });
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    QImageWriter writer(&buffer, "jpeg");
    writer.setQuality(93);
    if (!writer.write(out)) {
        *error = writer.errorString();
        return {};
    }
    return StillWriter::withMetadataOf(buffer.data(), jpeg);
}

} // namespace TiltShift
