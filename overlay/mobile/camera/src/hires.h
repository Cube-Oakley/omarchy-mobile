#pragma once

#include <QByteArray>
#include <QString>

// 50 MP photos in bright light, as stock's Hi-Res reads the sensor out at
// full resolution there (darker, APS upscales its own photo). On the main
// camera the stock session reads the sensor out at full resolution for the
// shot (feature 73's plan; see the collector's Plan::toHires) and APS makes
// its 12 MP photo of it. This makes the 50 MP one: APS's photo upscaled
// twice, its tone, colour and noise kept, times the fine detail of the full
// readout's green, in linear light. The readout is quad-Bayer (2x2 cells of
// one colour, RGGB at the cell level); green at the red and blue cells comes
// from its nearest green neighbours along the edge. Detail within the
// sensor's noise (its noise profile, scaled from the binned mode's) is let go.
namespace HiRes {

// The 50 MP JPEG (APS's photo's metadata kept) from APS's JPEG (in the
// sensor's orientation, 4096x3072), the readout (RAW10, 8192x6144, rows of
// stride bytes) and the readout's result metadata (camera_metadata_t).
// Empty, with *error set, where it fails. Runs off the GUI thread.
QByteArray compose(const QByteArray &apsJpeg, const QByteArray &raw10, const QByteArray &result, QString *error);

} // namespace HiRes
