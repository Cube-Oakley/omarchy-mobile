#pragma once

#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <vector>

// Blurs for photo effects (Portrait, Tilt-shift): float planes, interleaved,
// worked in bands of rows on the thread pool.
namespace ImageBlur {

// Rows in bands of 32, one band a task.
template<typename Body>
void bands(int rows, Body body)
{
    std::vector<int> starts;
    for (int y = 0; y < rows; y += 32)
        starts.push_back(y);
    QtConcurrent::blockingMap(starts, [&](int from) {
        for (int y = from; y < std::min(rows, from + 32); ++y)
            body(y);
    });
}

// A box blur of `planes` interleaved float planes, radius r, rows then
// columns.
inline void boxBlur(std::vector<float> &values, int width, int height, int planes, int r)
{
    std::vector<float> out(values.size());
    bands(height, [&](int y) {
        std::vector<float> sum(size_t(planes), 0);
        int count = 0;
        const float *in = values.data() + size_t(y) * width * planes;
        float *to = out.data() + size_t(y) * width * planes;
        for (int x = -r; x < width + r; ++x) {
            if (x + r < width) { for (int p = 0; p < planes; ++p) sum[size_t(p)] += in[size_t(x + r) * planes + p]; ++count; }
            if (x - r - 1 >= 0) { for (int p = 0; p < planes; ++p) sum[size_t(p)] -= in[size_t(x - r - 1) * planes + p]; --count; }
            if (x >= 0 && x < width)
                for (int p = 0; p < planes; ++p) to[size_t(x) * planes + p] = sum[size_t(p)] / std::max(count, 1);
        }
    });
    std::vector<int> columns;
    for (int x = 0; x < width; x += 16)
        columns.push_back(x);
    QtConcurrent::blockingMap(columns, [&](int from) {
        for (int x = from; x < std::min(width, from + 16); ++x) {
            std::vector<float> sum(size_t(planes), 0);
            int count = 0;
            for (int y = -r; y < height + r; ++y) {
                if (y + r < height) { for (int p = 0; p < planes; ++p) sum[size_t(p)] += out[(size_t(y + r) * width + x) * planes + p]; ++count; }
                if (y - r - 1 >= 0) { for (int p = 0; p < planes; ++p) sum[size_t(p)] -= out[(size_t(y - r - 1) * width + x) * planes + p]; --count; }
                if (y >= 0 && y < height)
                    for (int p = 0; p < planes; ++p) values[(size_t(y) * width + x) * planes + p] = sum[size_t(p)] / std::max(count, 1);
            }
        }
    });
}

// A plane of width x height sampled at a point given in another size's
// pixels (bilinear).
inline float sample(const std::vector<float> &plane, int width, int height, int planes, int p, float x, float y)
{
    x = std::clamp(x, 0.0f, float(width - 1));
    y = std::clamp(y, 0.0f, float(height - 1));
    const int x0 = std::min(int(x), width - 2 < 0 ? 0 : width - 2), y0 = std::min(int(y), height - 2 < 0 ? 0 : height - 2);
    const float fx = x - x0, fy = y - y0;
    const auto at = [&](int xx, int yy) { return plane[(size_t(yy) * width + xx) * planes + p]; };
    return (at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) + (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy;
}

} // namespace ImageBlur
