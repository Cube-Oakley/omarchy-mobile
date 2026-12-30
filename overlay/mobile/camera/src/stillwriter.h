#pragma once

#include <QByteArray>
#include <QImage>
#include <QRect>
#include <QString>

struct StillInfo;

namespace StillWriter {

// Turns the frame upright, saves it as a JPEG in folder and returns the
// path, or an empty string with *error set. Runs off the GUI thread.
QString write(const QImage &frame, const StillInfo &info, const QString &folder,
              QString *error);

// Saves a JPEG the camera made itself (its own orientation and metadata) in
// folder, named like the others; returns the path, or an empty string with
// *error set. Runs off the GUI thread.
QString save(const QByteArray &jpeg, const QString &folder, QString *error,
             const QString &extension = QStringLiteral("jpg"));

// The phone's name, from the device tree on ARM boards or DMI elsewhere.
QString deviceModel();

// The centre of a width x height frame in the shape aspect (long side over
// short side; under 1: the whole frame): the side too long for it is cut.
QRect aspectRect(int width, int height, double aspect);

// The JPEG cut to the shape aspect (see aspectRect) and mirrored left to
// right as it shows (by its EXIF orientation), without decoding it; its
// metadata kept (the size in EXIF updated, the thumbnail dropped).
// Unchanged for an aspect under 1 and no mirror, or where that fails. Runs
// off the GUI thread.
QByteArray reshape(const QByteArray &jpeg, double aspect, bool mirror);

// A JPEG made from another (an edit of it) with that one's metadata (its
// APPn segments but JFIF), the thumbnail in it unlinked.
QByteArray withMetadataOf(const QByteArray &encoded, const QByteArray &original);

// The JPEG with its EXIF Software tag set (unchanged where that fails), so a
// photo says which processing made it.
QByteArray tagSoftware(const QByteArray &jpeg, const QString &software);

} // namespace StillWriter
