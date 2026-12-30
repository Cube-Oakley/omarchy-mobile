#pragma once

#include <QSize>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

// Hyperlapse stabilisation between kept frames: a smoothed camera path and,
// for each frame, the shift that puts it on that path, applied as a crop
// (margin on every side) scaled back to the frame's size. Stock's
// hyperlapse warps its kept frames the same way (APSSuperEISNode); the
// session's own EIS has already taken out the shake within each frame.
namespace HyperWarp {

struct Path {
    double x = 0, y = 0;	// where the content has moved since the first kept frame
    double smoothX = 0, smoothY = 0;
    bool started = false;

    // The next kept frame's content moved (dx, dy) pixels from the last
    // one's: the shift (jx, jy) that puts it on the smoothed path, within
    // the margin (pixels).
    void advance(double dx, double dy, double marginX, double marginY, double *jx, double *jy)
    {
        x += dx;
        y += dy;
        if (!started) {
            smoothX = x;
            smoothY = y;
            started = true;
        }
        // Follows a steady pan or walk within a few frames, drops jitter.
        smoothX += 0.3 * (x - smoothX);
        smoothY += 0.3 * (y - smoothY);
        *jx = std::clamp(x - smoothX, -marginX, marginX);
        *jy = std::clamp(y - smoothY, -marginY, marginY);
        // A shift held at the margin moves the path with it, so the next
        // frames start from the picture as shown.
        smoothX = x - *jx;
        smoothY = y - *jy;
    }
};

// One plane: output(u, v) = input(origin + (u, v) * scale) bilinearly, with
// `channels` interleaved bytes a sample.
inline void resample(uchar *out, const uchar *in, int width, int height, int stride, int channels,
                     double originX, double originY, double scaleX, double scaleY)
{
    std::vector<int> x0(static_cast<size_t>(width));
    std::vector<int> fx(static_cast<size_t>(width));
    for (int u = 0; u < width; ++u) {
        const double sx = std::clamp(originX + (u + 0.5) * scaleX - 0.5, 0.0, double(width - 1));
        x0[size_t(u)] = std::min(int(sx), width - 2);
        fx[size_t(u)] = int((sx - x0[size_t(u)]) * 256 + 0.5);
    }
    for (int v = 0; v < height; ++v) {
        const double sy = std::clamp(originY + (v + 0.5) * scaleY - 0.5, 0.0, double(height - 1));
        const int y0 = std::min(int(sy), height - 2);
        const int fy = int((sy - y0) * 256 + 0.5);
        const uchar *top = in + size_t(y0) * stride, *bottom = top + stride;
        uchar *row = out + size_t(v) * stride;
        for (int u = 0; u < width; ++u) {
            const int a = x0[size_t(u)] * channels, w = fx[size_t(u)];
            for (int c = 0; c < channels; ++c) {
                const int t = top[a + c] * (256 - w) + top[a + channels + c] * w;
                const int b = bottom[a + c] * (256 - w) + bottom[a + channels + c] * w;
                row[u * channels + c] = uchar((t * (256 - fy) + b * fy + 32768) >> 16);
            }
        }
    }
}

// A two-plane YUV 4:2:0 frame (luma, then interleaved chroma at uvOffset,
// the same stride) shifted by (jx, jy) pixels and cropped by `margin` (a
// fraction of each side), in place.
inline void apply(uchar *frame, QSize size, quint32 stride, quint32 uvOffset, double jx, double jy, double margin)
{
    const int w = size.width(), h = size.height();
    if (w < 16 || h < 16)
        return;
    const size_t bytes = size_t(uvOffset) + size_t(stride) * size_t(h / 2);
    const std::vector<uchar> source(frame, frame + bytes);
    const double scaleX = 1 - 2 * margin, scaleY = 1 - 2 * margin;
    resample(frame, source.data(), w, h, int(stride), 1, margin * w + jx, margin * h + jy, scaleX, scaleY);
    resample(frame + uvOffset, source.data() + uvOffset, w / 2, h / 2, int(stride), 2,
             (margin * w + jx) / 2, (margin * h + jy) / 2, scaleX, scaleY);
}

} // namespace HyperWarp
