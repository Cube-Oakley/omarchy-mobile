#pragma once

#include <QByteArray>
#include <QString>

namespace Watermark {

// Stock's photo watermark, ours unbranded: a white band under the picture
// as it shows, the phone's name on the left and how the photo was taken on
// the right (focal length as 35 mm film's, aperture, shutter, ISO, from its
// EXIF). The pixels stay in the JPEG's own orientation, its metadata kept.
// Empty, with *error set, where it fails. Runs off the GUI thread.
QByteArray apply(const QByteArray &jpeg, const QString &phone, QString *error);

} // namespace Watermark
