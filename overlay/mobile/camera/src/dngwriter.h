#pragma once

#include <QByteArray>
#include <QString>

namespace DngWriter {

// A DNG (1.4, uncompressed) from a camera bridge's RAW (struct ocam_raw,
// its pixels and lens shading map, see stockbridge.h): the Bayer pattern,
// black and white levels, both calibrations with their illuminants, the
// white point as shot, exposure and lens, the orientation, and the lens
// shading as GainMap opcodes (as Android's DngCreator writes them), so a raw
// developer shows what the camera saw. Empty, with *error set, if raw is not
// one. Runs off the GUI thread.
QByteArray fromBridge(const QByteArray &raw, QString *error);

} // namespace DngWriter
