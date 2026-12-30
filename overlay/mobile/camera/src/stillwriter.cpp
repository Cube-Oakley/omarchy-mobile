#include "stillwriter.h"
#include "camerasession.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageWriter>
#include <QTransform>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>
#include <vector>

#ifdef HAVE_EXIV2
#include <exiv2/exiv2.hpp>
#endif

#include <fcntl.h>
#include <turbojpeg.h>
#include <unistd.h>

#include "tiffifd.h"

#include <QBuffer>

namespace {

constexpr int kJpegQuality = 92;

QString readFirstLine(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    // Device tree strings end in NUL.
    return QString::fromUtf8(file.readAll()).section(QChar(0), 0, 0).trimmed();
}


// Opens a new file for the photo, named after the time, as <name>.part: it
// becomes the photo only once complete, so nothing reads a partial file.
QString reservePath(const QString &folder, const QDateTime &when, QFile *part,
                    const QString &extension = QStringLiteral("jpg"))
{
    const QString stem = folder + QStringLiteral("/IMG_") +
                         when.toString(QStringLiteral("yyyyMMdd_HHmmss"));
    for (int n = 0; n < 100; ++n) {
        const QString path = n ? stem + QStringLiteral("_%1.%2").arg(n).arg(extension)
                               : stem + QLatin1Char('.') + extension;
        if (QFileInfo::exists(path))
            continue;
        part->setFileName(path + QStringLiteral(".part"));
        if (part->open(QIODevice::WriteOnly | QIODevice::NewOnly))
            return path;
    }
    return {};
}

// The written part (closed) on the disk, then under the photo's name, and
// the name on the disk too: a crash soon after a shot (a watchdog's reset)
// otherwise left an empty file under the name, the rename journaled before
// the data was. Removed where it fails.
bool commit(QFile *part, const QString &path, QString *error)
{
    const int fd = ::open(QFile::encodeName(part->fileName()).constData(), O_RDONLY | O_CLOEXEC);
    const bool synced = fd >= 0 && ::fsync(fd) == 0;
    if (fd >= 0)
        ::close(fd);
    if (!synced || !part->rename(path)) {
        *error = synced ? part->errorString() : QStringLiteral("Could not write %1").arg(path);
        part->remove();
        return false;
    }
    const int folder = ::open(QFile::encodeName(QFileInfo(path).absolutePath()).constData(),
                              O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (folder >= 0) {
        ::fsync(folder);
        ::close(folder);
    }
    return true;
}

#ifdef HAVE_EXIV2
void writeExif(const QString &path, const StillInfo &info, const QDateTime &when)
{
    try {
        auto image = Exiv2::ImageFactory::open(path.toStdString());
        image->readMetadata();
        Exiv2::ExifData &exif = image->exifData();

        const QString model = StillWriter::deviceModel();
        if (!model.isEmpty()) {
            exif["Exif.Image.Make"] = model.section(QLatin1Char(' '), 0, 0).toStdString();
            exif["Exif.Image.Model"] = model.toStdString();
        }
        const std::string stamp =
            when.toString(QStringLiteral("yyyy:MM:dd HH:mm:ss")).toStdString();
        exif["Exif.Image.DateTime"] = stamp;
        exif["Exif.Photo.DateTimeOriginal"] = stamp;
        exif["Exif.Image.Software"] = std::string("Omarchy Camera");
        // The pixels are already upright.
        exif["Exif.Image.Orientation"] = static_cast<uint16_t>(1);
        if (info.exposureUs > 0) {
            const uint32_t divisor = std::gcd(static_cast<uint32_t>(info.exposureUs), 1000000u);
            exif["Exif.Photo.ExposureTime"] =
                Exiv2::URational(static_cast<uint32_t>(info.exposureUs) / divisor,
                                 1000000u / divisor);
        }
        if (info.analogueGain > 0.0)
            exif["Exif.Photo.ISOSpeedRatings"] =
                static_cast<uint16_t>(std::lround(info.analogueGain * 100.0));
        image->writeMetadata();
    } catch (const Exiv2::Error &) {
        // The photo is saved; missing metadata is not worth failing it.
    }
}
#endif

#ifndef HAVE_EXIV2
// Without Exiv2: the photo's EXIF (the phone, the time, exposure and
// sensitivity; the pixels upright) as an APP1 segment after the JFIF one.
QByteArray withExif(const QByteArray &jpeg, const StillInfo &info, const QDateTime &when)
{
    if (jpeg.size() < 4 || uchar(jpeg[0]) != 0xff || uchar(jpeg[1]) != 0xd8)
        return jpeg;
    const QByteArray stamp = when.toString(QStringLiteral("yyyy:MM:dd HH:mm:ss")).toLatin1();
    const QByteArray model = StillWriter::deviceModel().toUtf8();
    Tiff::Ifd exif;
    if (info.exposureUs > 0) {
        std::vector<quint8> data;
        // a fraction of a second where it is shorter, else in ms
        if (info.exposureUs < 1000000) {
            Tiff::Ifd::put32(data, 1);
            Tiff::Ifd::put32(data, quint32(std::lround(1e6 / double(info.exposureUs))));
        } else {
            Tiff::Ifd::put32(data, quint32(info.exposureUs / 1000));
            Tiff::Ifd::put32(data, 1000);
        }
        exif.bytes(0x829a, Tiff::kRational, data, 1);	// ExposureTime
    }
    if (info.analogueGain > 0.0)
        exif.shorts(0x8827, { quint16(std::lround(info.analogueGain * 100.0)) });	// ISOSpeedRatings
    exif.ascii(0x9003, stamp);	// DateTimeOriginal
    Tiff::Ifd main;
    if (!model.isEmpty()) {
        main.ascii(0x010f, model.split(' ').first());	// Make
        main.ascii(0x0110, model);	// Model
    }
    main.shorts(0x0112, { 1 });	// Orientation: the pixels are upright
    main.ascii(0x0131, "Omarchy Camera");	// Software
    main.ascii(0x0132, stamp);	// DateTime
    main.longs(0x8769, { 0 });	// the EXIF IFD, set below
    QByteArray tiff("II*\0\x08\0\0\0", 8);
    main.longs(0x8769, { quint32(8 + main.size()) });
    main.write(tiff);
    exif.write(tiff);
    QByteArray segment("\xff\xe1\0\0Exif\0\0", 10);
    segment.append(tiff);
    if (segment.size() - 2 > 0xffff)
        return jpeg;
    segment[2] = char((segment.size() - 2) >> 8);
    segment[3] = char((segment.size() - 2) & 0xff);
    // After the JFIF APP0, where there is one
    qsizetype at = 2;
    if (jpeg.size() > 6 && uchar(jpeg[2]) == 0xff && uchar(jpeg[3]) == 0xe0)
        at = 4 + ((uchar(jpeg[4]) << 8) | uchar(jpeg[5]));
    return jpeg.left(at) + segment + jpeg.mid(at);
}
#endif

// A mild unsharp mask on the luma, as phone pipelines finish their stills:
// the software ISP and the merge leave pictures soft. A 5-tap binomial blur
// (sigma about 1 px) gives the detail; differences under kThreshold levels
// are left alone so flat noise is not raised, and the boost is capped so
// edges get no halos. Applied to R, G and B alike, so colours keep their
// hue. In row bands on all cores: a 12 MP still takes a fraction of a
// second.
constexpr float kAmount = 0.55f;
constexpr int kThreshold = 2;
constexpr int kMaxBoost = 28;

void sharpen(QImage &image)
{
    const int width = image.width();
    const int height = image.height();
    if (width < 8 || height < 8 || image.format() != QImage::Format_RGB888)
        return;
    std::vector<int16_t> luma(size_t(width) * height);
    std::vector<int16_t> across(luma.size());
    std::vector<int> bands;
    for (int y = 0; y < height; y += 64)
        bands.push_back(y);
    const auto rows = [&](int from, auto &&body) {
        for (int y = from; y < std::min(height, from + 64); ++y)
            body(y);
    };
    QtConcurrent::blockingMap(bands, [&](int from) {
        rows(from, [&](int y) {
            const uchar *in = image.constScanLine(y);
            int16_t *out = luma.data() + size_t(y) * width;
            for (int x = 0; x < width; ++x)
                out[x] = int16_t((77 * in[3 * x] + 150 * in[3 * x + 1] + 29 * in[3 * x + 2]) >> 8);
        });
    });
    QtConcurrent::blockingMap(bands, [&](int from) {
        rows(from, [&](int y) {
            const int16_t *in = luma.data() + size_t(y) * width;
            int16_t *out = across.data() + size_t(y) * width;
            for (int x = 0; x < width; ++x) {
                const int a = in[std::max(x - 2, 0)], b = in[std::max(x - 1, 0)];
                const int d = in[std::min(x + 1, width - 1)], e = in[std::min(x + 2, width - 1)];
                out[x] = int16_t((a + 4 * b + 6 * in[x] + 4 * d + e + 8) >> 4);
            }
        });
    });
    QtConcurrent::blockingMap(bands, [&](int from) {
        rows(from, [&](int y) {
            const int16_t *r0 = across.data() + size_t(std::max(y - 2, 0)) * width;
            const int16_t *r1 = across.data() + size_t(std::max(y - 1, 0)) * width;
            const int16_t *r2 = across.data() + size_t(y) * width;
            const int16_t *r3 = across.data() + size_t(std::min(y + 1, height - 1)) * width;
            const int16_t *r4 = across.data() + size_t(std::min(y + 2, height - 1)) * width;
            const int16_t *sharp = luma.data() + size_t(y) * width;
            uchar *px = image.scanLine(y);
            for (int x = 0; x < width; ++x) {
                const int blurred = (r0[x] + 4 * r1[x] + 6 * r2[x] + 4 * r3[x] + r4[x] + 8) >> 4;
                int detail = sharp[x] - blurred;
                if (std::abs(detail) <= kThreshold)
                    continue;
                detail -= detail > 0 ? kThreshold : -kThreshold;
                const int boost = std::clamp(int(std::lround(kAmount * detail)), -kMaxBoost, kMaxBoost);
                for (int c = 0; c < 3; ++c)
                    px[3 * x + c] = uchar(std::clamp(px[3 * x + c] + boost, 0, 255));
            }
        });
    });
}

} // namespace

namespace StillWriter {

QString write(const QImage &frame, const StillInfo &info, const QString &folder, QString *error)
{
    if (!QDir().mkpath(folder)) {
        *error = QStringLiteral("Could not create %1").arg(folder);
        return {};
    }

    // Digital zoom keeps the centre of the frame, at the sensor's own pixels.
    QImage upright = frame;
    if (info.zoom > 1.001) {
        const int width = qRound(frame.width() / info.zoom) & ~1;
        const int height = qRound(frame.height() / info.zoom) & ~1;
        upright = frame.copy((frame.width() - width) / 2, (frame.height() - height) / 2, width, height);
    }
    // The photo's shape, from the centre (either way up).
    if (info.aspect >= 1.0)
        upright = upright.copy(aspectRect(upright.width(), upright.height(), info.aspect));
    const int rotation = ((info.rotation % 360) + 360) % 360;
    if (rotation)
        upright = upright.transformed(QTransform().rotate(rotation));
    if (info.mirror)
        upright = upright.flipped(Qt::Horizontal);
    upright = upright.convertToFormat(QImage::Format_RGB888);
    sharpen(upright);

    const QDateTime when = QDateTime::currentDateTime();
    QFile part;
    const QString path = reservePath(folder, when, &part);
    if (path.isEmpty()) {
        *error = QStringLiteral("Could not create a file in %1").arg(folder);
        return {};
    }
#ifdef HAVE_EXIV2
    QImageWriter writer(&part, "jpeg");
    writer.setQuality(kJpegQuality);
    const bool written = writer.write(upright);
    part.close();
    if (!written) {
        *error = writer.errorString();
        part.remove();
        return {};
    }
    writeExif(part.fileName(), info, when);
#else
    QBuffer encoded;
    encoded.open(QIODevice::WriteOnly);
    QImageWriter writer(&encoded, "jpeg");
    writer.setQuality(kJpegQuality);
    const QByteArray jpeg = writer.write(upright) ? withExif(encoded.data(), info, when) : QByteArray();
    const bool written = !jpeg.isEmpty() && part.write(jpeg) == jpeg.size();
    part.close();
    if (!written) {
        *error = jpeg.isEmpty() ? writer.errorString() : part.errorString();
        part.remove();
        return {};
    }
#endif
    if (!commit(&part, path, error))
        return {};
    return path;
}

// Without Exiv2: an XMP packet naming the software (xmp:CreatorTool) in its
// own APP1 segment after the existing APPn segments; no offsets move.
// JPEGs that already carry XMP are left alone.
static QByteArray tagCreatorTool(const QByteArray &jpeg, const QString &software)
{
    static const QByteArray xmpId("http://ns.adobe.com/xap/1.0/", 29);	// with its NUL
    const auto *bytes = reinterpret_cast<const uchar *>(jpeg.constData());
    if (jpeg.size() < 4 || bytes[0] != 0xff || bytes[1] != 0xd8)
        return jpeg;
    qsizetype at = 2;
    while (at + 4 <= jpeg.size() && bytes[at] == 0xff && bytes[at + 1] >= 0xe0 && bytes[at + 1] <= 0xef) {
        const qsizetype length = (bytes[at + 2] << 8) | bytes[at + 3];
        if (length < 2 || at + 2 + length > jpeg.size())
            return jpeg;
        if (bytes[at + 1] == 0xe1 && jpeg.mid(at + 4, xmpId.size()) == xmpId)
            return jpeg;
        at += 2 + length;
    }
    QString escaped = software.toHtmlEscaped();
    const QByteArray packet = xmpId + QStringLiteral(
        "<?xpacket begin=\"\xfeff\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>"
        "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
        "<rdf:Description rdf:about=\"\" xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\" xmp:CreatorTool=\"%1\"/>"
        "</rdf:RDF></x:xmpmeta><?xpacket end=\"r\"?>").arg(escaped).toUtf8();
    if (packet.size() + 2 > 0xffff)
        return jpeg;
    QByteArray segment("\xff\xe1", 2);
    segment.append(char((packet.size() + 2) >> 8)).append(char((packet.size() + 2) & 0xff)).append(packet);
    return jpeg.left(at) + segment + jpeg.mid(at);
}

QByteArray tagSoftware(const QByteArray &jpeg, const QString &software)
{
#ifdef HAVE_EXIV2
    try {
        auto image = Exiv2::ImageFactory::open(reinterpret_cast<const Exiv2::byte *>(jpeg.constData()),
                                               size_t(jpeg.size()));
        image->readMetadata();
        image->exifData()["Exif.Image.Software"] = software.toStdString();
        image->writeMetadata();
        Exiv2::BasicIo &io = image->io();
        io.seek(0, Exiv2::BasicIo::beg);
        const Exiv2::DataBuf data = io.read(io.size());
        return QByteArray(reinterpret_cast<const char *>(data.c_data()), qsizetype(data.size()));
    } catch (const Exiv2::Error &) {
    }
#endif
    return tagCreatorTool(jpeg, software);
}

QString deviceModel()
{
    QString model = readFirstLine(QStringLiteral("/sys/firmware/devicetree/base/model"));
    if (model.isEmpty())
        model = readFirstLine(QStringLiteral("/sys/class/dmi/id/product_name"));
    return model;
}

QRect aspectRect(int width, int height, double aspect)
{
    if (aspect < 1.0 || width <= 0 || height <= 0)
        return QRect(0, 0, width, height);
    const bool wide = width >= height;
    int longSide = wide ? width : height;
    int shortSide = wide ? height : width;
    if (double(longSide) / shortSide > aspect)
        longSide = std::min(longSide, int(std::lround(shortSide * aspect)) & ~1);
    else
        shortSide = std::min(shortSide, int(std::lround(longSide / aspect)) & ~1);
    const int w = wide ? longSide : shortSide;
    const int h = wide ? shortSide : longSide;
    return QRect((width - w) / 2, (height - h) / 2, w, h);
}

// A JPEG's EXIF block (its TIFF structure, found through the APPn segments
// after the start), read and written in its byte order.
struct Exif {
    uchar *tiff = nullptr;
    qsizetype size = 0;
    bool little = false;

    explicit Exif(QByteArray &jpeg) : Exif(reinterpret_cast<uchar *>(jpeg.data()), jpeg.size()) {}
    // Only to read: the bytes are not written unless dropThumbnail() is called.
    explicit Exif(const QByteArray &jpeg)
        : Exif(const_cast<uchar *>(reinterpret_cast<const uchar *>(jpeg.constData())), jpeg.size()) {}
    Exif(uchar *bytes, qsizetype total)
    {
        if (total < 4 || bytes[0] != 0xff || bytes[1] != 0xd8)
            return;
        qsizetype at = 2;
        while (at + 4 <= total && bytes[at] == 0xff && bytes[at + 1] >= 0xe0 && bytes[at + 1] <= 0xef) {
            const qsizetype length = (bytes[at + 2] << 8) | bytes[at + 3];
            if (length < 2 || at + 2 + length > total)
                return;
            if (bytes[at + 1] == 0xe1 && length >= 16 && std::memcmp(bytes + at + 4, "Exif\0\0", 6) == 0) {
                little = bytes[at + 10] == 'I' && bytes[at + 11] == 'I';
                if (little || (bytes[at + 10] == 'M' && bytes[at + 11] == 'M')) {
                    tiff = bytes + at + 10;
                    size = length - 8;
                }
                return;
            }
            at += 2 + length;
        }
    }
    quint32 read16(qsizetype at) const
    {
        return little ? tiff[at] | tiff[at + 1] << 8 : tiff[at] << 8 | tiff[at + 1];
    }
    quint32 read32(qsizetype at) const
    {
        return little ? read16(at) | read16(at + 2) << 16 : read16(at) << 16 | read16(at + 2);
    }
    // IFD0: its offset, or 0 without a usable one.
    qsizetype ifd0() const
    {
        if (!tiff || size < 8)
            return 0;
        const qsizetype at = read32(4);
        return at >= 8 && at + 2 <= size ? at : 0;
    }
    // The orientation tag (1-8; 1 without one).
    int orientation() const
    {
        const qsizetype ifd = ifd0();
        if (!ifd)
            return 1;
        const qsizetype count = read16(ifd);
        for (qsizetype i = 0; i < count && ifd + 2 + 12 * (i + 1) <= size; ++i) {
            const qsizetype entry = ifd + 2 + 12 * i;
            if (read16(entry) == 0x0112) {
                const int value = int(read16(entry + 8));
                return value >= 1 && value <= 8 ? value : 1;
            }
        }
        return 1;
    }
    // The thumbnail (IFD1) unlinked from IFD0, so readers no longer find it
    // (its bytes stay): after a crop it would still show the whole frame.
    void dropThumbnail()
    {
        const qsizetype ifd = ifd0();
        if (!ifd)
            return;
        const qsizetype next = ifd + 2 + 12 * qsizetype(read16(ifd));
        if (next + 4 <= size)
            std::memset(tiff + next, 0, 4);
    }
};

QByteArray withMetadataOf(const QByteArray &encoded, const QByteArray &original)
{
    // A JPEG's APPn segments, in order: marker, offset, length (with marker).
    struct Segment { uchar marker; qsizetype at, length; };
    const auto segments = [](const QByteArray &jpeg) {
        std::vector<Segment> found;
        const auto *b = reinterpret_cast<const uchar *>(jpeg.constData());
        if (jpeg.size() < 4 || b[0] != 0xff || b[1] != 0xd8)
            return found;
        qsizetype at = 2;
        while (at + 4 <= jpeg.size() && b[at] == 0xff && b[at + 1] >= 0xe0 && b[at + 1] <= 0xef) {
            const qsizetype length = (b[at + 2] << 8) | b[at + 3];
            if (length < 2 || at + 2 + length > jpeg.size())
                break;
            found.push_back({ b[at + 1], at, 2 + length });
            at += 2 + length;
        }
        return found;
    };
    const auto isIcc = [](const QByteArray &jpeg, const Segment &s) {
        return s.marker == 0xe2 && jpeg.mid(s.at + 4, 12) == QByteArray("ICC_PROFILE\0", 12);
    };
    const std::vector<Segment> made = segments(encoded), from = segments(original);
    if (from.empty())
        return encoded;
    bool encoderIcc = false;
    for (const Segment &s : made)
        encoderIcc = encoderIcc || isIcc(encoded, s);
    // EXIF and XMP (APP1); the colour profile only where the encoder wrote
    // none; never the multi-picture index (its pictures are not here).
    QByteArray copied;
    for (const Segment &s : from)
        if (s.marker == 0xe1 || (!encoderIcc && isIcc(original, s)))
            copied += original.mid(s.at, s.length);
    // After the new JPEG's JFIF segment, where it has one
    const qsizetype into = !made.empty() && made.front().marker == 0xe0 ? made.front().at + made.front().length : 2;
    QByteArray result = encoded.left(into) + copied + encoded.mid(into);
    Exif(result).dropThumbnail();
    return result;
}

// libjpeg-turbo's lossless transform, as jpegtran -crop and -flip: whole
// blocks are kept, so the cut's left and top edges fall on the block grid
// (at most 15 pixels off the centre). The mirror is left to right as the
// photo shows: across the stored rows when its orientation turns it a
// quarter.
QByteArray reshape(const QByteArray &jpeg, double aspect, bool mirror)
{
    if (aspect < 1.0 && !mirror)
        return jpeg;
    tjhandle tj = tj3Init(TJINIT_TRANSFORM);
    if (!tj)
        return jpeg;
    QByteArray result = jpeg;
    const auto *data = reinterpret_cast<const unsigned char *>(jpeg.constData());
    if (tj3DecompressHeader(tj, data, size_t(jpeg.size())) == 0) {
        const int width = tj3Get(tj, TJPARAM_JPEGWIDTH);
        const int height = tj3Get(tj, TJPARAM_JPEGHEIGHT);
        const int subsampling = tj3Get(tj, TJPARAM_SUBSAMP);
        const int blockWidth = subsampling >= 0 && subsampling < TJ_NUMSAMP ? tjMCUWidth[subsampling] : 16;
        const int blockHeight = subsampling >= 0 && subsampling < TJ_NUMSAMP ? tjMCUHeight[subsampling] : 16;
        const QRect cut = aspectRect(width, height, aspect);
        tjtransform transform{};
        transform.op = TJXOP_NONE;
        transform.options = TJXOPT_TRIM;
        if (mirror)
            transform.op = Exif(jpeg).orientation() >= 5 ? TJXOP_VFLIP : TJXOP_HFLIP;
        if (cut.size() != QSize(width, height)) {
            transform.r.x = cut.x() / blockWidth * blockWidth;
            transform.r.y = cut.y() / blockHeight * blockHeight;
            transform.r.w = cut.width();
            transform.r.h = cut.height();
            transform.options |= TJXOPT_CROP;
        }
        if (transform.op != TJXOP_NONE || (transform.options & TJXOPT_CROP)) {
            unsigned char *out = nullptr;
            size_t outSize = 0;
            // The transform updates the size in EXIF itself.
            if (tj3Transform(tj, data, size_t(jpeg.size()), 1, &out, &outSize, &transform) == 0) {
                result = QByteArray(reinterpret_cast<const char *>(out), qsizetype(outSize));
                Exif(result).dropThumbnail();
            }
            tj3Free(out);
        }
    }
    tj3Destroy(tj);
    return result;
}

QString save(const QByteArray &jpeg, const QString &folder, QString *error, const QString &extension)
{
    if (!QDir().mkpath(folder)) {
        *error = QStringLiteral("Could not create %1").arg(folder);
        return {};
    }
    QFile part;
    const QString path = reservePath(folder, QDateTime::currentDateTime(), &part, extension);
    if (path.isEmpty()) {
        *error = QStringLiteral("Could not create a file in %1").arg(folder);
        return {};
    }
    const bool written = part.write(jpeg) == jpeg.size();
    part.close();
    if (!written) {
        *error = part.errorString();
        part.remove();
        return {};
    }
    if (!commit(&part, path, error))
        return {};
    return path;
}

} // namespace StillWriter
