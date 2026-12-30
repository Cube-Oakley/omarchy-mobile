#include "dngwriter.h"

#include "stillwriter.h"
#include "stockbridge.h"
#include "tiffifd.h"

#include <QDateTime>
#include <QFile>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>

namespace {

using Tiff::Ifd;
using Tiff::kByte;
using Tiff::kRational;
using Tiff::kUndefined;

// DNG's opcode lists are big-endian whatever the file's order.
void putBig32(std::vector<quint8> &to, quint32 v)
{
    for (int i = 3; i >= 0; --i) to.push_back(quint8(v >> (8 * i)));
}
void putBigDouble(std::vector<quint8> &to, double v)
{
    quint64 bits;
    std::memcpy(&bits, &v, sizeof(bits));
    for (int i = 7; i >= 0; --i) to.push_back(quint8(bits >> (8 * i)));
}
void putBigFloat(std::vector<quint8> &to, float v)
{
    quint32 bits;
    std::memcpy(&bits, &v, sizeof(bits));
    putBig32(to, bits);
}

// The lens shading map as four GainMap opcodes (DNG 1.3, opcode 9), one per
// site of the 2x2 pattern, each over every other row and column from it.
std::vector<quint8> gainMaps(const ocam_raw &raw, const float *map)
{
    // Where R, green on even rows, green on odd rows and B sit in the 2x2
    // pattern (row, column), by the arrangement.
    static const int sites[4][4][2] = {
        { { 0, 0 }, { 0, 1 }, { 1, 0 }, { 1, 1 } },	// RGGB
        { { 0, 1 }, { 0, 0 }, { 1, 1 }, { 1, 0 } },	// GRBG
        { { 1, 0 }, { 0, 0 }, { 1, 1 }, { 0, 1 } },	// GBRG
        { { 1, 1 }, { 0, 1 }, { 1, 0 }, { 0, 0 } },	// BGGR
    };
    const int columns = int(raw.shadingWidth), rows = int(raw.shadingHeight);
    std::vector<quint8> list;
    putBig32(list, 4);
    for (int channel = 0; channel < 4; ++channel) {
        std::vector<quint8> params;
        putBig32(params, quint32(sites[raw.cfa][channel][0]));	// top
        putBig32(params, quint32(sites[raw.cfa][channel][1]));	// left
        putBig32(params, raw.height);	// bottom
        putBig32(params, raw.width);	// right
        putBig32(params, 0);	// plane
        putBig32(params, 1);	// planes
        putBig32(params, 2);	// row pitch
        putBig32(params, 2);	// column pitch
        putBig32(params, quint32(rows));
        putBig32(params, quint32(columns));
        putBigDouble(params, rows > 1 ? 1.0 / (rows - 1) : 1.0);	// spacing, relative
        putBigDouble(params, columns > 1 ? 1.0 / (columns - 1) : 1.0);
        putBigDouble(params, 0.0);	// origin
        putBigDouble(params, 0.0);
        putBig32(params, 1);	// map planes
        for (int y = 0; y < rows; ++y)
            for (int x = 0; x < columns; ++x)
                putBigFloat(params, map[(size_t(y) * columns + x) * 4 + channel]);
        putBig32(list, 9);	// GainMap
        putBig32(list, 0x01030000);	// DNG 1.3
        putBig32(list, 0);	// flags: not optional
        putBig32(list, quint32(params.size()));
        list.insert(list.end(), params.begin(), params.end());
    }
    return list;
}

quint16 tiffOrientation(int degrees)
{
    switch (((degrees % 360) + 360) % 360) {
    case 90: return 6;
    case 180: return 3;
    case 270: return 8;
    default: return 1;
    }
}

} // namespace

namespace DngWriter {

QByteArray fromBridge(const QByteArray &raw, QString *error)
{
    ocam_raw h;
    if (size_t(raw.size()) < sizeof(h)) {
        *error = QStringLiteral("The RAW is incomplete");
        return {};
    }
    std::memcpy(&h, raw.constData(), sizeof(h));
    const size_t rowBytes = size_t(h.width) * 2;
    if (h.size != sizeof(h) || !h.width || !h.height || h.stride < rowBytes || h.cfa > 3 ||
        size_t(h.pixelOffset) + size_t(h.stride) * h.height > size_t(raw.size())) {
        *error = QStringLiteral("The RAW is not one this camera writes");
        return {};
    }
    const size_t points = size_t(h.shadingWidth) * h.shadingHeight;
    const bool shading = points && size_t(h.shadingOffset) + points * 16 <= size_t(raw.size());

    Ifd ifd;
    ifd.longs(254, { 0 });	// NewSubfileType: the main image
    ifd.longs(256, { h.width });
    ifd.longs(257, { h.height });
    ifd.shorts(258, { 16 });	// BitsPerSample
    ifd.shorts(259, { 1 });	// Compression: none
    ifd.shorts(262, { 32803 });	// PhotometricInterpretation: CFA
    // The phone (Make its first word), and which of its cameras
    const QByteArray phone = StillWriter::deviceModel().toUtf8();
    const QByteArray camera = QByteArray(h.model, int(strnlen(h.model, sizeof(h.model))));
    ifd.ascii(271, phone.isEmpty() ? QByteArray("Unknown") : phone.split(' ').first());	// Make
    ifd.ascii(272, phone.isEmpty() ? QByteArray("Unknown") : phone);	// Model
    ifd.longs(273, { 0 });	// StripOffsets, set below
    ifd.shorts(274, { tiffOrientation(h.orientation) });
    ifd.shorts(277, { 1 });	// SamplesPerPixel
    ifd.longs(278, { h.height });	// RowsPerStrip
    ifd.longs(279, { quint32(rowBytes * h.height) });	// StripByteCounts
    ifd.shorts(284, { 1 });	// PlanarConfiguration
    ifd.ascii(305, "Omarchy Camera (RAW)");	// Software
    ifd.ascii(306, QDateTime::currentDateTime().toString(QStringLiteral("yyyy:MM:dd HH:mm:ss")).toLatin1());
    ifd.shorts(33421, { 2, 2 });	// CFARepeatPatternDim
    static const quint8 patterns[4][4] = { { 0, 1, 1, 2 }, { 1, 0, 2, 1 }, { 1, 2, 0, 1 }, { 2, 1, 1, 0 } };
    ifd.bytes(33422, kByte, std::vector<quint8>(patterns[h.cfa], patterns[h.cfa] + 4), 4);	// CFAPattern
    if (h.exposureNs > 0) {
        std::vector<quint8> data;
        // as a fraction of a second where it is shorter (1/250), else in ms
        if (h.exposureNs < 1000000000LL) {
            Ifd::put32(data, 1);
            Ifd::put32(data, quint32(std::lround(1e9 / double(h.exposureNs))));
        } else {
            Ifd::put32(data, quint32(h.exposureNs / 1000000));
            Ifd::put32(data, 1000);
        }
        ifd.bytes(33434, kRational, data, 1);	// ExposureTime
    }
    if (h.aperture > 0)
        ifd.rationals(33437, &h.aperture, 1, 100);	// FNumber
    if (h.iso > 0)
        ifd.shorts(34855, { quint16(std::min(h.iso, 65535)) });	// ISOSpeedRatings
    if (h.focalLength > 0)
        ifd.rationals(37386, &h.focalLength, 1, 100);	// FocalLength
    ifd.byteValues(50706, { 1, 4, 0, 0 });	// DNGVersion
    ifd.byteValues(50707, { 1, 1, 0, 0 });	// DNGBackwardVersion
    ifd.ascii(50708, (phone + ' ' + camera).trimmed());	// UniqueCameraModel
    ifd.shorts(50713, { 2, 2 });	// BlackLevelRepeatDim
    ifd.rationals(50714, h.black, 4, 100);	// BlackLevel
    ifd.longs(50717, { quint32(std::lround(h.white > 0 ? h.white : 1023)) });	// WhiteLevel
    const auto hasMatrix = [](const float *m) { return std::any_of(m, m + 9, [](float v) { return v != 0; }); };
    if (hasMatrix(h.colour1))
        ifd.signedRationals(50721, h.colour1, 9);	// ColorMatrix1
    if (hasMatrix(h.colour2))
        ifd.signedRationals(50722, h.colour2, 9);
    if (hasMatrix(h.calibration1))
        ifd.signedRationals(50723, h.calibration1, 9);	// CameraCalibration1
    if (hasMatrix(h.calibration2))
        ifd.signedRationals(50724, h.calibration2, 9);
    if (h.neutral[0] > 0 && h.neutral[1] > 0 && h.neutral[2] > 0)
        ifd.rationals(50728, h.neutral, 3, 1000000);	// AsShotNeutral
    if (h.illuminant1)
        ifd.shorts(50778, { quint16(h.illuminant1) });	// CalibrationIlluminant1
    if (h.illuminant2)
        ifd.shorts(50779, { quint16(h.illuminant2) });
    if (hasMatrix(h.forward1))
        ifd.signedRationals(50964, h.forward1, 9);	// ForwardMatrix1
    if (hasMatrix(h.forward2))
        ifd.signedRationals(50965, h.forward2, 9);
    if (shading) {
        const std::vector<quint8> list =
            gainMaps(h, reinterpret_cast<const float *>(raw.constData() + h.shadingOffset));
        ifd.bytes(51009, kUndefined, list, quint32(list.size()));	// OpcodeList2
    }

    // Header, the IFD and its values, then the pixels (rows packed).
    const size_t pixels = (8 + ifd.size() + 15) & ~size_t(15);
    ifd.longs(273, { quint32(pixels) });
    QByteArray out("II*\0\x08\0\0\0", 8);
    ifd.write(out);
    out.resize(qsizetype(pixels), '\0');
    out.reserve(qsizetype(pixels + rowBytes * h.height));
    for (quint32 y = 0; y < h.height; ++y)
        out.append(raw.constData() + h.pixelOffset + size_t(y) * h.stride, qsizetype(rowBytes));
    return out;
}

} // namespace DngWriter
