#include "motionphoto.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>

namespace MotionPhoto {

namespace {

const QByteArray xmpHeader("http://ns.adobe.com/xap/1.0/", 29);	// with its NUL

} // namespace

QByteArray make(const QByteArray &jpeg, const QByteArray &mp4, qint64 presentationUs)
{
    if (jpeg.size() < 4 || uchar(jpeg[0]) != 0xff || uchar(jpeg[1]) != 0xd8 || mp4.isEmpty())
        return jpeg;
    // The segments before the picture: where the EXIF one ends, and an XMP
    // one (kept: its CreatorTool, which says which processing made it)
    qsizetype at = 2, afterExif = 2, xmpStart = -1, xmpEnd = -1;
    QString creator;
    while (at + 4 <= jpeg.size() && uchar(jpeg[at]) == 0xff) {
        const uchar marker = uchar(jpeg[at + 1]);
        if (marker == 0xda || marker == 0xd9)
            break;
        const qsizetype length = (uchar(jpeg[at + 2]) << 8) | uchar(jpeg[at + 3]);
        const qsizetype end = at + 2 + length;
        if (length < 2 || end > jpeg.size())
            return jpeg;
        if (marker == 0xe1 && jpeg.mid(at + 4, 6) == QByteArray("Exif\0\0", 6))
            afterExif = end;
        if (marker == 0xe1 && jpeg.mid(at + 4, xmpHeader.size()) == xmpHeader) {
            xmpStart = at;
            xmpEnd = end;
            const QString packet = QString::fromUtf8(jpeg.mid(at + 4 + xmpHeader.size(), end - at - 4 - xmpHeader.size()));
            const QRegularExpressionMatch tool =
                QRegularExpression(QStringLiteral("xmp:CreatorTool=\"([^\"]*)\"")).match(packet);
            if (tool.hasMatch())
                creator = tool.captured(1);
        }
        if (marker == 0xe0 && afterExif == 2)
            afterExif = end;
        at = end;
    }
    const QString us = QString::number(presentationUs), length = QString::number(mp4.size());
    const QString packet =
        QStringLiteral("<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">"
                       "<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
                       "<rdf:Description rdf:about=\"\""
                       " xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\""
                       " xmlns:GCamera=\"http://ns.google.com/photos/1.0/camera/\""
                       " xmlns:Container=\"http://ns.google.com/photos/1.0/container/\""
                       " xmlns:Item=\"http://ns.google.com/photos/1.0/container/item/\"") +
        (creator.isEmpty() ? QString() : QStringLiteral(" xmp:CreatorTool=\"%1\"").arg(creator)) +
        QStringLiteral(" GCamera:MotionPhoto=\"1\" GCamera:MotionPhotoVersion=\"1\""
                       " GCamera:MotionPhotoPresentationTimestampUs=\"%1\""
                       " GCamera:MicroVideo=\"1\" GCamera:MicroVideoVersion=\"1\""
                       " GCamera:MicroVideoOffset=\"%2\" GCamera:MicroVideoPresentationTimestampUs=\"%1\">"
                       "<Container:Directory><rdf:Seq>"
                       "<rdf:li rdf:parseType=\"Resource\"><Container:Item Item:Mime=\"image/jpeg\""
                       " Item:Semantic=\"Primary\" Item:Length=\"0\" Item:Padding=\"0\"/></rdf:li>"
                       "<rdf:li rdf:parseType=\"Resource\"><Container:Item Item:Mime=\"video/mp4\""
                       " Item:Semantic=\"MotionPhoto\" Item:Length=\"%2\" Item:Padding=\"0\"/></rdf:li>"
                       "</rdf:Seq></Container:Directory>"
                       "</rdf:Description></rdf:RDF></x:xmpmeta>")
            .arg(us, length);
    const QByteArray body = xmpHeader + packet.toUtf8();
    if (body.size() + 2 > 0xffff)
        return jpeg;
    QByteArray segment("\xff\xe1", 2);
    segment.append(char((body.size() + 2) >> 8)).append(char((body.size() + 2) & 0xff)).append(body);
    QByteArray out;
    out.reserve(jpeg.size() + segment.size() + mp4.size());
    if (xmpStart >= 0) {
        out.append(jpeg.left(xmpStart)).append(segment).append(jpeg.mid(xmpEnd));
    } else {
        out.append(jpeg.left(afterExif)).append(segment).append(jpeg.mid(afterExif));
    }
    return out.append(mp4);
}

qint64 clipOffset(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return 0;
    const QByteArray head = file.read(128 * 1024);
    const QRegularExpressionMatch offset =
        QRegularExpression(QStringLiteral("GCamera:MicroVideoOffset=\"(\\d+)\"")).match(QString::fromLatin1(head));
    const qint64 length = offset.hasMatch() ? offset.captured(1).toLongLong() : 0;
    if (length <= 0 || length >= file.size())
        return 0;
    // The clip starts with its ftyp box
    file.seek(file.size() - length);
    return file.read(8).mid(4, 4) == "ftyp" ? file.size() - length : 0;
}

QString clipFile(const QString &path)
{
    const qint64 offset = clipOffset(path);
    if (offset <= 0)
        return {};
    const QFileInfo info(path);
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) +
                           QStringLiteral("/omarchy-mobile/camera-motion");
    const QString clip = folder + QLatin1Char('/') + info.completeBaseName() + QStringLiteral(".mp4");
    if (QFileInfo(clip).size() == info.size() - offset && QFileInfo(clip).lastModified() >= info.lastModified())
        return clip;
    QDir().mkpath(folder);
    QFile in(path), out(clip + QStringLiteral(".part"));
    if (!in.open(QIODevice::ReadOnly) || !in.seek(offset) || !out.open(QIODevice::WriteOnly))
        return {};
    if (out.write(in.readAll()) != info.size() - offset) {
        out.remove();
        return {};
    }
    out.close();
    QFile::remove(clip);
    return out.rename(clip) ? clip : QString();
}

} // namespace MotionPhoto
