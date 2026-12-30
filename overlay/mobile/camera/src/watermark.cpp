#include "watermark.h"

#include "stillwriter.h"

#include <QBuffer>
#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QRegularExpression>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QPainter>
#include <QStringList>
#include <QTransform>

#include <cmath>
#include <map>
#include <tuple>

namespace Watermark {

namespace {

// What a photo's EXIF says of how it was taken
struct Shot {
    QString model;
    double exposure = 0, fNumber = 0, focal = 0;
    int iso = 0, focal35 = 0;
};

// IFD0's model and the EXIF IFD's exposure, aperture, ISO and focal lengths
Shot readExif(const QByteArray &jpeg)
{
    Shot shot;
    qsizetype at = 2;
    while (at + 4 <= jpeg.size() && uchar(jpeg[at]) == 0xff) {
        const uchar marker = uchar(jpeg[at + 1]);
        const qsizetype length = (uchar(jpeg[at + 2]) << 8) | uchar(jpeg[at + 3]);
        if (marker == 0xda || length < 2)
            break;
        if (marker == 0xe1 && jpeg.mid(at + 4, 6) == QByteArray("Exif\0\0", 6)) {
            const QByteArray tiff = jpeg.mid(at + 10, length - 8);
            const bool little = tiff.startsWith("II");
            const auto u16 = [&](qsizetype p) -> quint32 {
                if (p < 0 || p + 2 > tiff.size()) return 0;
                const uchar a = uchar(tiff[p]), b = uchar(tiff[p + 1]);
                return little ? quint32(a | b << 8) : quint32(a << 8 | b);
            };
            const auto u32 = [&](qsizetype p) -> quint32 {
                return little ? u16(p) | u16(p + 2) << 16 : u16(p) << 16 | u16(p + 2);
            };
            // Each entry of the IFD at offset: tag -> (type, count, value or offset)
            const auto entries = [&](quint32 offset) {
                std::map<quint16, std::tuple<quint16, quint32, quint32>> out;
                const quint32 count = u16(offset);
                for (quint32 i = 0; i < count && i < 512; ++i) {
                    const qsizetype entry = offset + 2 + 12 * i;
                    out[quint16(u16(entry))] = { quint16(u16(entry + 2)), u32(entry + 4), quint32(entry + 8) };
                }
                return out;
            };
            const auto value = [&](const std::tuple<quint16, quint32, quint32> &e) -> double {
                const auto [type, count, place] = e;
                if (type == 3)	// SHORT
                    return u16(place);
                if (type == 4)	// LONG
                    return u32(place);
                if (type == 5) {	// RATIONAL, at an offset
                    const quint32 offset = u32(place);
                    const quint32 d = u32(offset + 4);
                    return d ? double(u32(offset)) / d : 0;
                }
                return 0;
            };
            const auto ifd0 = entries(u32(4));
            if (auto model = ifd0.find(0x0110); model != ifd0.end()) {
                const auto [type, count, place] = model->second;
                const qsizetype from = count > 4 ? qsizetype(u32(place)) : qsizetype(place);
                shot.model = QString::fromLatin1(tiff.mid(from, count)).trimmed().remove(QChar(0));
            }
            if (auto exif = ifd0.find(0x8769); exif != ifd0.end()) {
                const auto tags = entries(u32(std::get<2>(exif->second)));
                const auto get = [&](quint16 tag) {
                    auto e = tags.find(tag);
                    return e == tags.end() ? 0.0 : value(e->second);
                };
                shot.exposure = get(0x829a);
                shot.fNumber = get(0x829d);
                shot.iso = int(get(0x8827));
                shot.focal = get(0x920a);
                shot.focal35 = int(get(0xa405));
            }
            break;
        }
        at += 2 + length;
    }
    return shot;
}

// The phone's name without what follows it in a device tree's model (its
// model number, a build's note): "OnePlus 13 CPH2655 ..." is "OnePlus 13"
QString shortName(const QString &model)
{
    QStringList kept;
    static const QRegularExpression code(QStringLiteral("^[A-Z]{2,}[0-9]{3,}$"));
    for (const QString &word : model.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        if (code.match(word).hasMatch() || word.contains(QLatin1String("Omarchy")))
            break;
        kept << word;
    }
    return kept.join(QLatin1Char(' '));
}

QString shutter(double seconds)
{
    if (seconds <= 0)
        return {};
    if (seconds >= 0.5)
        return QString::number(seconds, 'g', 2) + QLatin1Char('s');
    return QStringLiteral("1/%1s").arg(qRound(1 / seconds));
}

} // namespace

QByteArray apply(const QByteArray &jpeg, const QString &phone, QString *error)
{
    QBuffer input;
    input.setData(jpeg);
    QImageReader reader(&input, "jpeg");
    reader.setAutoTransform(true);
    const QImageIOHandler::Transformations turned = reader.transformation();
    const QImage picture = reader.read().convertToFormat(QImage::Format_RGB32);
    if (picture.isNull()) {
        *error = QStringLiteral("The photo could not be read");
        return {};
    }
    const Shot shot = readExif(jpeg);
    QStringList taken;
    if (shot.focal35 > 0)
        taken << QStringLiteral("%1mm").arg(shot.focal35);
    else if (shot.focal > 0)
        taken << QStringLiteral("%1mm").arg(shot.focal, 0, 'f', 1);
    if (shot.fNumber > 0)
        taken << QStringLiteral("f/%1").arg(shot.fNumber, 0, 'g', 2);
    if (!shutter(shot.exposure).isEmpty())
        taken << shutter(shot.exposure);
    if (shot.iso > 0)
        taken << QStringLiteral("ISO %1").arg(shot.iso);

    // The band: a tenth of the short side, under the picture
    const int band = std::max(48, std::min(picture.width(), picture.height()) / 10);
    QImage out(picture.width(), picture.height() + band, QImage::Format_RGB32);
    out.fill(Qt::white);
    QPainter painter(&out);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.drawImage(0, 0, picture);
    const int margin = band * 2 / 5;
    const QRect area(margin, picture.height(), out.width() - 2 * margin, band);
    // How it was taken on the right (smaller where it would take more than
    // half the band), the name in what is left
    QFont details(QStringLiteral("Sans"));
    details.setPixelSize(band * 24 / 100);
    const QString detailText = taken.join(QStringLiteral("  "));
    int detailWidth = QFontMetrics(details).horizontalAdvance(detailText);
    if (detailWidth > area.width() / 2) {
        details.setPixelSize(std::max(8, details.pixelSize() * area.width() / 2 / detailWidth));
        detailWidth = QFontMetrics(details).horizontalAdvance(detailText);
    }
    painter.setFont(details);
    painter.setPen(QColor(0x60, 0x60, 0x60));
    painter.drawText(area, Qt::AlignRight | Qt::AlignVCenter, detailText);
    QFont name(QStringLiteral("Sans"));
    name.setPixelSize(band * 32 / 100);
    name.setWeight(QFont::DemiBold);
    painter.setFont(name);
    painter.setPen(QColor(0x20, 0x20, 0x20));
    const QString phoneName = shortName(phone).isEmpty() ? shot.model : shortName(phone);
    painter.drawText(area, Qt::AlignLeft | Qt::AlignVCenter,
                     QFontMetrics(name).elidedText(phoneName, Qt::ElideRight, area.width() - detailWidth - margin));
    painter.end();

    // Back as the JPEG keeps its pixels (its EXIF turns them upright)
    if (turned == QImageIOHandler::TransformationRotate90)
        out = out.transformed(QTransform().rotate(270));
    else if (turned == QImageIOHandler::TransformationRotate180)
        out = out.transformed(QTransform().rotate(180));
    else if (turned == QImageIOHandler::TransformationRotate270)
        out = out.transformed(QTransform().rotate(90));
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    QImageWriter writer(&buffer, "jpeg");
    writer.setQuality(94);
    if (!writer.write(out)) {
        *error = writer.errorString();
        return {};
    }
    return StillWriter::withMetadataOf(buffer.data(), jpeg);
}

} // namespace Watermark
