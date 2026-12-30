#include "hires.h"

#include "stillwriter.h"

#include <QBuffer>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QtConcurrent/QtConcurrentMap>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numeric>
#include <vector>

namespace HiRes {

namespace {

constexpr int kWidth = 8192, kHeight = 6144;	// the full readout
constexpr int kStrip = 128;			// rows a task makes

// One entry of a camera_metadata_t blob (Android's layout: a 48-byte
// header, 16-byte entries, data inline up to four bytes)
bool entry(const QByteArray &blob, uint32_t tag, int *type, uint32_t *count, const char **data)
{
    if (blob.size() < 48)
        return false;
    uint32_t header[9];
    std::memcpy(header, blob.constData(), sizeof(header));
    const uint32_t entries = header[3], entriesStart = header[5], dataStart = header[8];
    static const int sizes[] = { 1, 4, 4, 8, 8, 8 };
    for (uint32_t i = 0; i < entries; ++i) {
        const qsizetype at = qsizetype(entriesStart) + 16 * qsizetype(i);
        if (at + 16 > blob.size())
            return false;
        uint32_t fields[3];
        std::memcpy(fields, blob.constData() + at, sizeof(fields));
        if (fields[0] != tag)
            continue;
        const int kind = uint8_t(blob[at + 12]);
        if (kind > 5)
            return false;
        const qsizetype bytes = qsizetype(fields[1]) * sizes[kind];
        const qsizetype from = bytes <= 4 ? at + 8 : qsizetype(dataStart) + fields[2];
        if (from + bytes > blob.size())
            return false;
        *type = kind;
        *count = fields[1];
        *data = blob.constData() + from;
        return true;
    }
    return false;
}

double number(const QByteArray &blob, uint32_t tag, int index, double fallback)
{
    int type;
    uint32_t count;
    const char *data;
    if (!entry(blob, tag, &type, &count, &data) || uint32_t(index) >= count)
        return fallback;
    switch (type) {
    case 1: { int32_t v; std::memcpy(&v, data + 4 * index, 4); return v; }
    case 2: { float v; std::memcpy(&v, data + 4 * index, 4); return v; }
    case 4: { double v; std::memcpy(&v, data + 8 * index, 8); return v; }
    default: return fallback;
    }
}

// The JPEG with its EXIF's picture size (IFD0's ImageWidth and ImageLength,
// the EXIF IFD's PixelXDimension and PixelYDimension) set to width x height,
// in place: APS's metadata names its 12 MP size
QByteArray withSize(QByteArray jpeg, int width, int height)
{
    qsizetype at = 2;
    while (at + 4 <= jpeg.size() && uchar(jpeg[at]) == 0xff) {
        const uchar marker = uchar(jpeg[at + 1]);
        const qsizetype length = (uchar(jpeg[at + 2]) << 8) | uchar(jpeg[at + 3]);
        if (marker == 0xda || length < 2)
            break;
        if (marker == 0xe1 && jpeg.mid(at + 4, 6) == QByteArray("Exif\0\0", 6)) {
            const qsizetype tiff = at + 10, end = at + 2 + length;
            const bool little = jpeg.mid(tiff, 2) == "II";
            const auto u16 = [&](qsizetype p) -> quint32 {
                if (p < tiff || p + 2 > end) return 0;
                const uchar a = uchar(jpeg[p]), b = uchar(jpeg[p + 1]);
                return little ? quint32(a | b << 8) : quint32(a << 8 | b);
            };
            const auto u32 = [&](qsizetype p) { return little ? u16(p) | u16(p + 2) << 16 : u16(p) << 16 | u16(p + 2); };
            const auto put = [&](qsizetype p, quint32 value, bool wide) {
                const int bytes = wide ? 4 : 2;
                if (p + bytes > end) return;
                for (int i = 0; i < bytes; ++i)
                    jpeg[p + i] = char(little ? (value >> (8 * i)) & 0xff : (value >> (8 * (bytes - 1 - i))) & 0xff);
            };
            const auto patch = [&](quint32 ifd, quint16 tagX, quint16 tagY, quint32 *exifIfd) {
                const qsizetype base = tiff + ifd;
                const quint32 count = u16(base);
                for (quint32 i = 0; i < count && i < 512; ++i) {
                    const qsizetype entry = base + 2 + 12 * qsizetype(i);
                    const quint32 tag = u16(entry), type = u16(entry + 2);
                    if (tag == 0x8769 && exifIfd)
                        *exifIfd = u32(entry + 8);
                    if ((tag == tagX || tag == tagY) && u32(entry + 4) == 1 && (type == 3 || type == 4))
                        put(entry + 8, tag == tagX ? quint32(width) : quint32(height), type == 4);
                }
            };
            quint32 exifIfd = 0;
            patch(u32(tiff + 4), 0x0100, 0x0101, &exifIfd);
            if (exifIfd)
                patch(exifIfd, 0xa002, 0xa003, nullptr);
            break;
        }
        at += 2 + length;
    }
    return jpeg;
}

} // namespace

QByteArray compose(const QByteArray &apsJpeg, const QByteArray &raw10, const QByteArray &result, QString *error)
{
    QBuffer input;
    input.setData(apsJpeg);
    QImageReader reader(&input, "jpeg");
    reader.setAutoTransform(false);	// the sensor's orientation, as the readout's
    const QImage aps = reader.read().convertToFormat(QImage::Format_RGB888);
    if (aps.width() != kWidth / 2 || aps.height() != kHeight / 2) {
        *error = QStringLiteral("The photo is not the full readout's half size");
        return {};
    }
    const qsizetype stride = raw10.size() / kHeight;
    if (stride < kWidth / 4 * 5 || stride * kHeight != raw10.size()) {
        *error = QStringLiteral("The full readout has an unexpected size");
        return {};
    }
    // ANDROID_SENSOR_DYNAMIC_BLACK_LEVEL, _DYNAMIC_WHITE_LEVEL, _NOISE_PROFILE
    const float black = float(number(result, 0xe001c, 1, 64));
    const float range = float(number(result, 0xe001d, 0, 1023)) - black;
    // The noise profile (variance = S x + O, x in 0..1) is the binned mode's:
    // a full readout's pixel collects a quarter of the light, and the green
    // at the red and blue cells averages several (twice the variance, as a
    // compromise; tuned on an indoor shot at ISO 930)
    const float noiseS = float(2 * number(result, 0xe0013, 2, 4e-4));
    const float noiseO = float(2 * number(result, 0xe0013, 3, 1e-6));
    if (range < 64) {
        *error = QStringLiteral("The full readout's levels are missing");
        return {};
    }

    float toLinear[256];
    for (int i = 0; i < 256; ++i) {
        const float v = i / 255.0f;
        toLinear[i] = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
    }
    std::vector<uint8_t> toSrgb(4096);
    for (int i = 0; i < 4096; ++i) {
        const float v = i / 4095.0f;
        const float s = v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f;
        toSrgb[size_t(i)] = uint8_t(std::clamp(s, 0.0f, 1.0f) * 255 + 0.5f);
    }

    QImage out(kWidth, kHeight, QImage::Format_RGB888);
    if (out.isNull()) {
        *error = QStringLiteral("No memory for the 50 MP photo");
        return {};
    }
    // The upsampling's columns: source column and weight, for x and x + 1
    std::vector<int> col0(kWidth);
    std::vector<float> colWeight(kWidth);
    for (int x = 0; x < kWidth; ++x) {
        const float source = (x + 0.5f) / 2 - 0.5f;
        const int c = int(std::floor(source));
        col0[size_t(x)] = std::clamp(c, 0, kWidth / 2 - 2);
        colWeight[size_t(x)] = std::clamp(source - col0[size_t(x)], 0.0f, 1.0f);
    }

    std::vector<int> strips(kHeight / kStrip);
    std::iota(strips.begin(), strips.end(), 0);
    const auto pixel = [&](const uint8_t *row, int x) {
        const uint8_t *group = row + x / 4 * 5;
        const int i = x % 4;
        return float((group[i] << 2) | ((group[4] >> (2 * i)) & 3));
    };
    QtConcurrent::blockingMap(strips, [&](int strip) {
        const int y0 = strip * kStrip, y1 = y0 + kStrip;
        // The readout's rows y0 - 4 .. y1 + 4 (edges repeated), black taken off
        const int rawFirst = y0 - 4, rawRows = kStrip + 8;
        std::vector<float> raw(size_t(rawRows) * kWidth);
        for (int r = 0; r < rawRows; ++r) {
            const int y = std::clamp(rawFirst + r, 0, kHeight - 1);
            const auto *row = reinterpret_cast<const uint8_t *>(raw10.constData() + stride * y);
            float *dst = raw.data() + size_t(r) * kWidth;
            for (int x = 0; x < kWidth; ++x)
                dst[x] = std::max(pixel(row, x) - black, 0.0f);
        }
        const auto at = [&](int y, int x) {
            x = std::clamp(x, 0, kWidth - 1);
            return raw[size_t(y - rawFirst) * kWidth + size_t(x)];
        };
        // Green at rows y0 - 2 .. y1 + 2
        const int greenFirst = y0 - 2, greenRows = kStrip + 4;
        std::vector<float> green(size_t(greenRows) * kWidth);
        for (int r = 0; r < greenRows; ++r) {
            const int y = greenFirst + r;
            const int cellRow = ((std::clamp(y, 0, kHeight - 1) / 2) % 2);
            float *dst = green.data() + size_t(r) * kWidth;
            for (int x = 0; x < kWidth; ++x) {
                const int cell = cellRow * 2 + (x / 2) % 2;	// 0 R, 1 Gr, 2 Gb, 3 B
                if (cell == 1 || cell == 2) {
                    dst[x] = at(y, x);
                    continue;
                }
                // The nearest greens: the neighbour just outside the cell and
                // the one beyond it on the other side, across and down
                const bool left = x % 2 == 0, top = y % 2 == 0;
                const float nearH = at(y, left ? x - 1 : x + 1), farH = at(y, left ? x + 2 : x - 2);
                const float nearV = at(top ? y - 1 : y + 1, x), farV = at(top ? y + 2 : y - 2, x);
                const float gh = (2 * nearH + farH) / 3, gv = (2 * nearV + farV) / 3;
                const float wh = 1 / (std::fabs(nearH - farH) + 1), wv = 1 / (std::fabs(nearV - farV) + 1);
                dst[x] = (gh * wh + gv * wv) / (wh + wv);
            }
        }
        // Its low-pass at the 12 MP scale: [1 2 3 2 1] / 9 both ways
        std::vector<float> across(size_t(greenRows) * kWidth);
        for (int r = 0; r < greenRows; ++r) {
            const float *g = green.data() + size_t(r) * kWidth;
            float *dst = across.data() + size_t(r) * kWidth;
            for (int x = 0; x < kWidth; ++x) {
                const auto v = [&](int dx) { return g[std::clamp(x + dx, 0, kWidth - 1)]; };
                dst[x] = (v(-2) + 2 * v(-1) + 3 * v(0) + 2 * v(1) + v(2)) / 9;
            }
        }
        for (int y = y0; y < y1; ++y) {
            const int r = y - greenFirst;
            const float *g = green.data() + size_t(r) * kWidth;
            const float *a[5];
            for (int k = 0; k < 5; ++k)
                a[k] = across.data() + size_t(r - 2 + k) * kWidth;
            // APS's rows for this one
            const float source = (y + 0.5f) / 2 - 0.5f;
            const int s0 = std::clamp(int(std::floor(source)), 0, kHeight / 2 - 2);
            const float wy = std::clamp(source - s0, 0.0f, 1.0f);
            const uint8_t *p0 = aps.constScanLine(s0), *p1 = aps.constScanLine(s0 + 1);
            uint8_t *dst = out.scanLine(y);
            for (int x = 0; x < kWidth; ++x) {
                const float low = (a[0][x] + 2 * a[1][x] + 3 * a[2][x] + 2 * a[3][x] + a[4][x]) / 9;
                float detail = (g[x] - low) / (low + 8);
                // Within the noise at this level: not detail
                const float level = std::max(low, 0.0f) / range;
                const float sigma = std::sqrt(noiseS * level + noiseO) * range / (low + 8);
                const float keep = std::max(std::fabs(detail) - 0.6f * sigma, 0.0f);
                detail = std::clamp(std::copysign(keep, detail), -0.4f, 0.6f);
                const int c = col0[size_t(x)];
                const float wx = colWeight[size_t(x)];
                for (int ch = 0; ch < 3; ++ch) {
                    const float top = toLinear[p0[3 * c + ch]] * (1 - wx) + toLinear[p0[3 * c + 3 + ch]] * wx;
                    const float bottom = toLinear[p1[3 * c + ch]] * (1 - wx) + toLinear[p1[3 * c + 3 + ch]] * wx;
                    const float value = (top * (1 - wy) + bottom * wy) * (1 + detail);
                    dst[3 * x + ch] = toSrgb[size_t(std::clamp(value, 0.0f, 1.0f) * 4095 + 0.5f)];
                }
            }
        }
    });

    QBuffer encoded;
    encoded.open(QIODevice::WriteOnly);
    QImageWriter writer(&encoded, "jpeg");
    writer.setQuality(92);
    if (!writer.write(out)) {
        *error = writer.errorString();
        return {};
    }
    return withSize(StillWriter::withMetadataOf(encoded.data(), apsJpeg), kWidth, kHeight);
}

} // namespace HiRes
