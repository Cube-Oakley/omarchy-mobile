#pragma once

#include <QByteArray>
#include <QString>

// Live photos as motion photos (Google's format, which galleries read): the
// JPEG with an XMP packet saying so, its clip (MP4) appended to the file.
namespace MotionPhoto {

// The motion photo of jpeg and its clip, the photo taken presentationUs into
// the clip. An XMP packet already in the JPEG keeps what it says.
QByteArray make(const QByteArray &jpeg, const QByteArray &mp4, qint64 presentationUs);

// The clip in a motion photo file: where it starts (0: none).
qint64 clipOffset(const QString &path);

// The clip of a motion photo, as a file of its own for a player (made once,
// in the cache); empty if it has none.
QString clipFile(const QString &path);

} // namespace MotionPhoto
