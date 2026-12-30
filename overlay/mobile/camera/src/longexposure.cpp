#include "longexposure.h"

#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <cstring>

namespace {

// Rows in bands of 64, one band a task.
template<typename Body>
void bands(int rows, Body body)
{
    std::vector<int> starts;
    for (int y = 0; y < rows; y += 64)
        starts.push_back(y);
    QtConcurrent::blockingMap(starts, [&](int from) {
        for (int y = from; y < std::min(rows, from + 64); ++y)
            body(y);
    });
}

} // namespace

void LongExposure::start(QSize size, quint32 stride, quint32 uvOffset, Blend blend)
{
    size_ = QSize(size.width() & ~1, size.height() & ~1);
    stride_ = stride;
    uvOffset_ = uvOffset;
    blend_ = blend;
    frames_ = 0;
    const size_t pixels = size_t(size_.width()) * size_t(size_.height());
    luma_.assign(blend == Average ? pixels : 0, 0);
    chroma_.assign(pixels / 2, 0);
    if (blend_ == Lighten) {
        brightest_.assign(pixels, 0);
        blockLuma_.assign(pixels / 4, 0);
    } else {
        brightest_.clear();
        blockLuma_.clear();
    }
}

void LongExposure::add(const uchar *data)
{
    if (frames_ < 0)
        return;
    const int width = size_.width(), height = size_.height();
    if (blend_ == Average) {
        bands(height, [&](int y) {
            const uchar *in = data + size_t(y) * stride_;
            uint32_t *out = luma_.data() + size_t(y) * width;
            for (int x = 0; x < width; ++x)
                out[x] += in[x];
            if (!(y & 1)) {
                const uchar *uv = data + uvOffset_ + size_t(y / 2) * stride_;
                uint32_t *to = chroma_.data() + size_t(y / 2) * width;
                for (int x = 0; x < width; ++x)
                    to[x] += uv[x];
            }
        });
    } else {
        // A block's chroma comes with its brightest frame (summed luma of
        // the 2x2 block), so a light's colour stays its own.
        bands(height / 2, [&](int row) {
            const uchar *top = data + size_t(2 * row) * stride_;
            const uchar *bottom = top + stride_;
            const uchar *uv = data + uvOffset_ + size_t(row) * stride_;
            uint8_t *bright0 = brightest_.data() + size_t(2 * row) * width;
            uint8_t *bright1 = bright0 + width;
            uint16_t *block = blockLuma_.data() + size_t(row) * (width / 2);
            uint32_t *to = chroma_.data() + size_t(row) * width;
            for (int x = 0; x < width; x += 2) {
                bright0[x] = std::max(bright0[x], top[x]);
                bright0[x + 1] = std::max(bright0[x + 1], top[x + 1]);
                bright1[x] = std::max(bright1[x], bottom[x]);
                bright1[x + 1] = std::max(bright1[x + 1], bottom[x + 1]);
                const uint16_t sum = uint16_t(top[x] + top[x + 1] + bottom[x] + bottom[x + 1]);
                if (!frames_ || sum > block[x / 2]) {
                    block[x / 2] = sum;
                    to[x] = uv[x];
                    to[x + 1] = uv[x + 1];
                }
            }
        });
    }
    ++frames_;
}

QImage LongExposure::finish()
{
    const int count = frames_;
    frames_ = -1;
    if (count <= 0)
        return {};
    const int width = size_.width(), height = size_.height();
    QImage image(size_, QImage::Format_RGB888);
    const float scale = blend_ == Average ? 1.0f / float(count) : 1.0f;
    // BT.709, video range, to full-range RGB
    bands(height, [&](int y) {
        uchar *out = image.scanLine(y);
        const size_t row = size_t(y) * width, chromaRow = size_t(y / 2) * width;
        for (int x = 0; x < width; ++x) {
            const float luma = blend_ == Average ? float(luma_[row + x]) * scale : float(brightest_[row + x]);
            const float u = float(chroma_[chromaRow + (x & ~1)]) * scale - 128.0f;
            const float v = float(chroma_[chromaRow + (x & ~1) + 1]) * scale - 128.0f;
            const float l = 1.1644f * (luma - 16.0f);
            out[3 * x] = uchar(std::clamp(l + 1.7927f * v, 0.0f, 255.0f));
            out[3 * x + 1] = uchar(std::clamp(l - 0.2132f * u - 0.5329f * v, 0.0f, 255.0f));
            out[3 * x + 2] = uchar(std::clamp(l + 2.1124f * u, 0.0f, 255.0f));
        }
    });
    luma_ = {};
    chroma_ = {};
    brightest_ = {};
    blockLuma_ = {};
    return image;
}
