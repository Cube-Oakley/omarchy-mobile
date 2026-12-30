#pragma once

#include <QByteArray>
#include <QString>

namespace TiltShift {

// Tilt-shift's miniature look on a finished JPEG, as stock's mode makes it:
// sharp across a band, blurring more with the distance from it, the colours
// a little stronger. The band is across the screen as the viewfinder showed
// it (centre and half its width in 0..1 down the screen); turn is how the
// phone was held (degrees clockwise from upright, CameraBackend's device
// rotation), which turns the screen's band into the picture's. The pixels
// stay in the JPEG's own orientation, its metadata kept. Empty, with
// *error set, where it fails. Runs off the GUI thread.
QByteArray apply(const QByteArray &jpeg, double center, double halfWidth, int turn, QString *error);

} // namespace TiltShift
