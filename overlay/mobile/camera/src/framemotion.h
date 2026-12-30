#pragma once

#include <QSize>
#include <QtGlobal>

#include <cstdint>
#include <cstdlib>
#include <vector>

// How far the picture moved between two frames, cheaply: each frame's luma
// edge strength summed down its columns and along its rows (sampled every
// `step` pixels), and the offsets that match those profiles best.
namespace FrameMotion {

struct Profiles {
    std::vector<int32_t> columns, rows;
    bool valid() const { return !columns.empty(); }
};

inline Profiles profiles(const uchar *luma, QSize size, quint32 stride, int step = 8)
{
    Profiles p;
    const int nx = size.width() / step - 1, ny = size.height() / step - 1;
    if (nx < 8 || ny < 8)
        return p;
    p.columns.assign(size_t(nx), 0);
    p.rows.assign(size_t(ny), 0);
    for (int j = 0; j < ny; ++j) {
        const uchar *row = luma + size_t(j) * step * stride;
        const uchar *below = row + size_t(step) * stride;
        int32_t sum = 0;
        for (int i = 0; i < nx; ++i) {
            const int here = row[i * step];
            p.columns[size_t(i)] += std::abs(row[(i + 1) * step] - here);
            sum += std::abs(below[i * step] - here);
        }
        p.rows[size_t(j)] = sum;
    }
    return p;
}

// The offset (in samples) from before to after with the least mean
// difference, within range.
inline int shift(const std::vector<int32_t> &before, const std::vector<int32_t> &after, int range)
{
    const int n = int(std::min(before.size(), after.size()));
    double best = -1;
    int bestShift = 0;
    for (int s = -range; s <= range; ++s) {
        int64_t total = 0;
        int count = 0;
        for (int k = std::max(0, s); k < std::min(n, n + s); ++k) {
            total += std::abs(int64_t(after[size_t(k)]) - before[size_t(k - s)]);
            ++count;
        }
        if (count <= n / 2)
            continue;
        const double error = double(total) / count;
        if (best < 0 || error < best) {
            best = error;
            bestShift = s;
        }
    }
    return bestShift;
}

// How far (in pixels, both ways summed) the picture moved from before.
inline int distance(const Profiles &before, const Profiles &after, int step = 8)
{
    if (!before.valid() || !after.valid())
        return 0;
    const int dx = shift(before.columns, after.columns, int(after.columns.size()) / 4);
    const int dy = shift(before.rows, after.rows, int(after.rows.size()) / 4);
    return (std::abs(dx) + std::abs(dy)) * step;
}

} // namespace FrameMotion
