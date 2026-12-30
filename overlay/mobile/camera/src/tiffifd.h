#pragma once

#include <QByteArray>

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

// A TIFF IFD under construction, for DNG and EXIF: entries by tag (TIFF
// wants them in order), each with its values in TIFF's little-endian
// layout; written at the end of a buffer, its values after it.
namespace Tiff {

// TIFF field types
enum : quint16 { kByte = 1, kAscii = 2, kShort = 3, kLong = 4, kRational = 5, kUndefined = 7,
                 kSRational = 10 };

class Ifd
{
public:
    void bytes(quint16 tag, quint16 type, std::vector<quint8> data, quint32 count)
    {
        entries_[tag] = { type, count, std::move(data) };
    }
    void ascii(quint16 tag, const QByteArray &text)
    {
        std::vector<quint8> data(text.begin(), text.end());
        data.push_back(0);
        bytes(tag, kAscii, data, quint32(data.size()));
    }
    void shorts(quint16 tag, std::initializer_list<quint16> values)
    {
        std::vector<quint8> data;
        for (quint16 v : values) put16(data, v);
        bytes(tag, kShort, data, quint32(values.size()));
    }
    void longs(quint16 tag, std::initializer_list<quint32> values)
    {
        std::vector<quint8> data;
        for (quint32 v : values) put32(data, v);
        bytes(tag, kLong, data, quint32(values.size()));
    }
    void byteValues(quint16 tag, std::initializer_list<quint8> values)
    {
        bytes(tag, kByte, std::vector<quint8>(values), quint32(values.size()));
    }
    // Unsigned rationals over a fixed denominator.
    void rationals(quint16 tag, const float *values, int count, quint32 denominator = 10000)
    {
        std::vector<quint8> data;
        for (int i = 0; i < count; ++i) {
            put32(data, quint32(std::lround(std::max(0.0f, values[i]) * denominator)));
            put32(data, denominator);
        }
        bytes(tag, kRational, data, quint32(count));
    }
    void signedRationals(quint16 tag, const float *values, int count)
    {
        std::vector<quint8> data;
        for (int i = 0; i < count; ++i) {
            put32(data, quint32(qint32(std::lround(values[i] * 10000))));
            put32(data, 10000);
        }
        bytes(tag, kSRational, data, quint32(count));
    }

    // The IFD at the end of out, its values after it.
    void write(QByteArray &out) const
    {
        const size_t offset = size_t(out.size());
        const size_t values = offset + 2 + entries_.size() * 12 + 4;
        QByteArray ifd;
        QByteArray extra;
        auto push16 = [](QByteArray &to, quint16 v) { to.append(char(v & 0xff)).append(char(v >> 8)); };
        auto push32 = [](QByteArray &to, quint32 v) {
            for (int i = 0; i < 4; ++i) to.append(char((v >> (8 * i)) & 0xff));
        };
        push16(ifd, quint16(entries_.size()));
        for (const auto &[tag, entry] : entries_) {
            push16(ifd, tag);
            push16(ifd, entry.type);
            push32(ifd, entry.count);
            if (entry.data.size() <= 4) {
                QByteArray inline4(reinterpret_cast<const char *>(entry.data.data()), qsizetype(entry.data.size()));
                inline4.resize(4, '\0');
                ifd.append(inline4);
            } else {
                push32(ifd, quint32(values + size_t(extra.size())));
                extra.append(reinterpret_cast<const char *>(entry.data.data()), qsizetype(entry.data.size()));
                if (extra.size() & 1) extra.append('\0');
            }
        }
        push32(ifd, 0);	// no next IFD
        out.append(ifd);
        out.append(extra);
    }
    size_t size() const
    {
        size_t total = 2 + entries_.size() * 12 + 4;
        for (const auto &[tag, entry] : entries_)
            if (entry.data.size() > 4) total += (entry.data.size() + 1) & ~size_t(1);
        return total;
    }

    static void put16(std::vector<quint8> &to, quint16 v) { to.push_back(quint8(v)); to.push_back(quint8(v >> 8)); }
    static void put32(std::vector<quint8> &to, quint32 v)
    {
        for (int i = 0; i < 4; ++i) to.push_back(quint8(v >> (8 * i)));
    }

private:
    struct Entry {
        quint16 type;
        quint32 count;
        std::vector<quint8> data;
    };
    std::map<quint16, Entry> entries_;
};

} // namespace Tiff
