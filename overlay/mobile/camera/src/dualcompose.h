#pragma once

#include <QImage>
#include <QRectF>
#include <QSize>
#include <QtGlobal>

#include <vector>

// Dual view's pictures as one: the second camera's (the front) laid into
// the first's (the back), as both are seen upright. Layout 1 puts the
// second in a corner (picture in picture, top right, a third of the short
// side), 2 splits the picture in two along its long side (the first's
// middle in the upper or left half, the second's in the other), each
// filling its half.
namespace DualCompose {

enum Layout { Off = 0, PictureInPicture = 1, Split = 2 };

// Where the second picture goes in the upright first one (its size), and
// the part of each picture shown there, all in 0..1 of what they cover:
// for the second (its upright aspect) and, in a split, the first.
struct Placement {
    QRectF second;		// in the upright first picture
    QRectF secondSource;	// of the upright second picture
    QRectF first;		// where the first shows (all of it, or its half)
    QRectF firstSource;	// of the upright first picture
};
Placement place(QSizeF upright, QSizeF secondUpright, int layout);

// A two-plane YUV picture (luma, then interleaved chroma at uvOffset with
// the same stride); vu: NV21's order (V first) rather than NV12's.
struct Picture {
    uchar *data = nullptr;
    QSize size;
    quint32 stride = 0, uvOffset = 0;
    bool vu = false;
};

// Into a video frame: into (its buffer as the camera wrote it, shown upright
// turned rotation degrees clockwise), the second likewise with
// secondRotation, mirrored left to right as seen when mirror. scratch keeps
// a copy of the first between calls (a split moves its pixels).
void compose(const Picture &into, int rotation, const Picture &second, int secondRotation, bool mirror,
             int layout, std::vector<uchar> &scratch);

// The same for photos, both upright (the second mirrored already as it
// should show): the result has the first's size.
QImage composeImages(const QImage &first, const QImage &second, int layout);

} // namespace DualCompose
