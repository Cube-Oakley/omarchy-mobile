#include "portrait.h"

#include "imageblur.h"
#include "stillwriter.h"

#include <QBuffer>
#include <QImage>
#include <QImageWriter>
#include <QProcess>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace ImageBlur;

namespace Portrait {

std::vector<float> matte(const QImage &image, const QStringList &helper, int *mw, int *mh, QString *error)
{
    if (helper.size() < 2) {
        *error = QStringLiteral("Portrait mode is not set up");
        return {};
    }
    // At the model's size: the shorter side 512, both sides in 32s
    const double scale = 512.0 / std::min(image.width(), image.height());
    *mw = std::max(32, int(std::lround(image.width() * scale / 32)) * 32);
    *mh = std::max(32, int(std::lround(image.height() * scale / 32)) * 32);
    const QImage small = image.scaled(*mw, *mh, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                             .convertToFormat(QImage::Format_RGB888);
    QProcess process;
    process.start(helper.first(), helper.mid(1));
    if (!process.waitForStarted(5000)) {
        *error = QStringLiteral("Portrait mode's helper did not start");
        return {};
    }
    process.write(QByteArray::number(*mw) + ' ' + QByteArray::number(*mh) + '\n');
    for (int y = 0; y < *mh; ++y)
        process.write(reinterpret_cast<const char *>(small.constScanLine(y)), *mw * 3);
    process.closeWriteChannel();
    if (!process.waitForFinished(20000) || process.exitCode() != 0) {
        process.kill();
        *error = QStringLiteral("Portrait mode could not find the person");
        return {};
    }
    const QByteArray matteBytes = process.readAllStandardOutput();
    if (matteBytes.size() != qsizetype(*mw) * *mh) {
        *error = QStringLiteral("Portrait mode could not find the person");
        return {};
    }
    std::vector<float> values(size_t(*mw) * *mh);
    for (size_t i = 0; i < values.size(); ++i)
        values[i] = uchar(matteBytes[qsizetype(i)]) / 255.0f;
    return values;
}

QByteArray apply(const QByteArray &jpeg, const QStringList &helper, double strength, QString *error)
{
    const QImage image = QImage::fromData(jpeg, "JPEG").convertToFormat(QImage::Format_RGB888);
    if (image.isNull()) {
        *error = QStringLiteral("The photo could not be read");
        return {};
    }
    const int width = image.width(), height = image.height();
    int mw = 0, mh = 0;
    const std::vector<float> matte = Portrait::matte(image, helper, &mw, &mh, error);
    if (matte.empty())
        return {};

    // The background, blurred at a quarter of the size as a normalised
    // convolution: each pixel weighted by how much it is background, so the
    // person's colour does not run into the blur around them.
    const int qw = std::max(16, width / 4), qh = std::max(16, height / 4);
    const QImage quarter = image.scaled(qw, qh, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    std::vector<float> weighted(size_t(qw) * qh * 4);
    bands(qh, [&](int y) {
        const uchar *row = quarter.constScanLine(y);
        for (int x = 0; x < qw; ++x) {
            const float a = sample(matte, mw, mh, 1, 0, (x + 0.5f) * mw / qw - 0.5f, (y + 0.5f) * mh / qh - 0.5f);
            const float w = (1 - a) * (1 - a);
            float *out = weighted.data() + (size_t(y) * qw + x) * 4;
            out[0] = row[3 * x] * w;
            out[1] = row[3 * x + 1] * w;
            out[2] = row[3 * x + 2] * w;
            out[3] = w;
        }
    });
    const int radius = std::max(2, int(std::lround(qw * (0.006 + 0.018 * std::clamp(strength, 0.0, 1.0)))));
    for (int pass = 0; pass < 3; ++pass)
        boxBlur(weighted, qw, qh, 4, radius);

    // The person over the blurred background, at full size
    QImage out(width, height, QImage::Format_RGB888);
    bands(height, [&](int y) {
        const uchar *in = image.constScanLine(y);
        uchar *to = out.scanLine(y);
        const float my = (y + 0.5f) * mh / height - 0.5f, qy = (y + 0.5f) * qh / height - 0.5f;
        for (int x = 0; x < width; ++x) {
            const float a = sample(matte, mw, mh, 1, 0, (x + 0.5f) * mw / width - 0.5f, my);
            const float qx = (x + 0.5f) * qw / width - 0.5f;
            const float w = sample(weighted, qw, qh, 4, 3, qx, qy);
            for (int c = 0; c < 3; ++c) {
                const float background = w > 0.02f ? sample(weighted, qw, qh, 4, c, qx, qy) / w : float(in[3 * x + c]);
                to[3 * x + c] = uchar(std::clamp(a * in[3 * x + c] + (1 - a) * background + 0.5f, 0.0f, 255.0f));
            }
        }
    });
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    QImageWriter writer(&buffer, "jpeg");
    writer.setQuality(92);
    if (!writer.write(out)) {
        *error = writer.errorString();
        return {};
    }
    return StillWriter::withMetadataOf(buffer.data(), jpeg);
}

} // namespace Portrait
