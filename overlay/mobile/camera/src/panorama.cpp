#include "panorama.h"

#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <cmath>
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

constexpr int kStep = 4;	// the profiles' sampling, in pixels

} // namespace

void Panorama::start(QSize size, quint32 stride, quint32 uvOffset, int axis, double maxFrames)
{
    size_ = QSize(size.width() & ~1, size.height() & ~1);
    stride_ = stride;
    uvOffset_ = uvOffset;
    axis_ = axis ? 1 : 0;
    length_ = axis_ ? size_.height() : size_.width();
    breadth_ = axis_ ? size_.width() : size_.height();
    capacity_ = int(std::lround(length_ * std::clamp(maxFrames, 2.0, 8.0))) & ~1;
    active_ = true;
    direction_ = 0;
    position_ = drift_ = 0;
    frontier_ = back_ = 0;
    minDrift_ = maxDrift_ = 0;
    along_.clear();
    across_.clear();
    first_.clear();
    luma_.assign(size_t(capacity_) * breadth_, 0);
    chroma_.assign(size_t(capacity_) * breadth_ / 2, 128);
}

uint8_t Panorama::lumaAt(const uchar *data, int a, int b) const
{
    return axis_ ? data[size_t(a) * stride_ + b] : data[size_t(b) * stride_ + a];
}

const uchar *Panorama::chromaAt(const uchar *data, int a, int b) const
{
    const int x = axis_ ? b : a, y = axis_ ? a : b;
    return data + uvOffset_ + size_t(y / 2) * stride_ + size_t(x & ~1);
}

// Edge strength summed across the pan at each sample along it, and along
// the pan at each sample across it: a frame's two fingerprints.
void Panorama::profiles(const uchar *data, std::vector<int32_t> *along, std::vector<int32_t> *across) const
{
    const int na = length_ / kStep - 1, nb = breadth_ / kStep - 1;
    along->assign(size_t(na), 0);
    across->assign(size_t(nb), 0);
    for (int j = 0; j < nb; ++j) {
        const int b = j * kStep;
        int32_t sum = 0;
        for (int i = 0; i < na; ++i) {
            const int a = i * kStep;
            const int here = lumaAt(data, a, b);
            (*along)[size_t(i)] += std::abs(lumaAt(data, a + kStep, b) - here);
            sum += std::abs(lumaAt(data, a, b + kStep) - here);
        }
        (*across)[size_t(j)] = sum;
    }
}

// How far (in samples, to a fraction) the content moved from before to
// after: the offset with the least mean difference, refined on a parabola.
int Panorama::shift(const std::vector<int32_t> &before, const std::vector<int32_t> &after, int range)
{
    const int n = int(std::min(before.size(), after.size()));
    double best = -1;
    int bestShift = 0;
    std::vector<double> errors(size_t(2 * range + 1), 0);
    for (int s = -range; s <= range; ++s) {
        int64_t total = 0;
        int count = 0;
        for (int k = std::max(0, s); k < std::min(n, n + s); ++k) {
            total += std::abs(int64_t(after[size_t(k)]) - before[size_t(k - s)]);
            ++count;
        }
        const double error = count > n / 2 ? double(total) / count : 1e18;
        errors[size_t(s + range)] = error;
        if (best < 0 || error < best) {
            best = error;
            bestShift = s;
        }
    }
    // a fraction of a sample from the neighbours (in 1/16ths)
    double fraction = 0;
    if (bestShift > -range && bestShift < range) {
        const double l = errors[size_t(bestShift + range - 1)], m = best, r = errors[size_t(bestShift + range + 1)];
        const double curve = l - 2 * m + r;
        if (curve > 0)
            fraction = std::clamp(0.5 * (l - r) / curve, -0.5, 0.5);
    }
    return int(std::lround((bestShift + fraction) * 16));
}

// Canvas [from, to) along the pan from this frame, whose middle is at
// canvas centre, its rows offset by drift; the first feather pixels on the
// filled side blend into what is there.
void Panorama::paste(const uchar *data, int from, int to, int centre, int drift, int feather)
{
    from = std::clamp(from, 0, capacity_);
    to = std::clamp(to, 0, capacity_);
    if (to <= from)
        return;
    bands(breadth_, [&](int v) {
        const int b = v - drift;
        if (b < 0 || b >= breadth_)
            return;
        uint8_t *row = luma_.data() + size_t(v) * capacity_;
        uint8_t *chroma = chroma_.data() + size_t(v / 2) * capacity_;
        for (int c = from; c < to; ++c) {
            const int a = c - centre + length_ / 2;
            if (a < 0 || a >= length_)
                continue;
            // how much of the new frame: ramps up away from the seam
            const int into = direction_ > 0 ? c - from : to - 1 - c;
            const int weight = feather > 0 && into < feather ? (256 * into) / feather : 256;
            row[c] = uint8_t((row[c] * (256 - weight) + lumaAt(data, a, b) * weight) >> 8);
            if (!(v & 1) && !(c & 1)) {
                const uchar *uv = chromaAt(data, a, b);
                chroma[c] = uint8_t((chroma[c] * (256 - weight) + uv[0] * weight) >> 8);
                chroma[c + 1] = uint8_t((chroma[c + 1] * (256 - weight) + uv[1] * weight) >> 8);
            }
        }
    });
}

bool Panorama::add(const uchar *data)
{
    if (!active_)
        return false;
    std::vector<int32_t> along, across;
    profiles(data, &along, &across);
    if (along_.empty()) {
        // The first frame: kept until the pan's direction shows.
        const size_t bytes = uvOffset_ + size_t(stride_) * size_.height() / 2;
        first_.assign(data, data + bytes);
    } else {
        const int moved = shift(along_, along, int(along.size()) / 3);
        const int sideways = shift(across_, across, int(across.size()) / 12);
        // The content moved one way: the camera the other.
        position_ -= moved / 16.0 * kStep;
        drift_ -= sideways / 16.0 * kStep;
    }
    along_ = std::move(along);
    across_ = std::move(across);

    const int half = length_ / 8;	// the frame's middle quarter is used
    const int feather = std::min(32, half);
    if (!direction_) {
        if (std::abs(position_) < length_ / 20.0)
            return true;
        direction_ = position_ > 0 ? 1 : -1;
        // The first frame up to its middle quarter's far edge
        const int base = direction_ > 0 ? 0 : capacity_ - length_;
        const int centre = base + length_ / 2;
        if (direction_ > 0) {
            paste(first_.data(), base, centre + half, centre, 0, 0);
            back_ = base;
            frontier_ = centre + half;
        } else {
            paste(first_.data(), centre - half, base + length_, centre, 0, 0);
            back_ = base + length_;
            frontier_ = centre - half;
        }
        first_ = {};
    }
    const int base = direction_ > 0 ? 0 : capacity_ - length_;
    const int centre = base + length_ / 2 + int(std::lround(position_));
    const int drift = int(std::lround(drift_));
    if (direction_ > 0 && centre + half > frontier_ + 16) {
        const int to = std::min(capacity_, centre + half);
        paste(data, frontier_ - feather, to, centre, drift, feather);
        frontier_ = to;
        minDrift_ = std::min(minDrift_, drift);
        maxDrift_ = std::max(maxDrift_, drift);
    } else if (direction_ < 0 && centre - half < frontier_ - 16) {
        const int from = std::max(0, centre - half);
        paste(data, from, frontier_ + feather, centre, drift, feather);
        frontier_ = from;
        minDrift_ = std::min(minDrift_, drift);
        maxDrift_ = std::max(maxDrift_, drift);
    }
    return direction_ > 0 ? frontier_ < capacity_ : frontier_ > 0;
}

double Panorama::progress() const
{
    if (!direction_)
        return 0;
    const int span = capacity_ - length_ / 2 - length_ / 8;
    const int done = std::abs(frontier_ - back_) - length_ / 2 - length_ / 8;
    return std::clamp(double(done) / std::max(1, span), 0.0, 1.0);
}

QImage Panorama::finish()
{
    active_ = false;
    first_ = {};
    if (!direction_ || std::abs(frontier_ - back_) < length_) {
        luma_ = {};
        chroma_ = {};
        return {};
    }
    const int c0 = std::min(back_, frontier_), c1 = std::max(back_, frontier_);
    // the rows every strip covered
    const int v0 = (std::max(0, maxDrift_) + 1) & ~1, v1 = (breadth_ + std::min(0, minDrift_)) & ~1;
    const int length = (c1 - c0) & ~1, breadth = v1 - v0;
    if (breadth < breadth_ / 2) {
        luma_ = {};
        chroma_ = {};
        return {};
    }
    QImage image = axis_ ? QImage(breadth, length, QImage::Format_RGB888) : QImage(length, breadth, QImage::Format_RGB888);
    // BT.709, video range, to full-range RGB
    bands(breadth, [&](int j) {
        const int v = v0 + j;
        const uint8_t *row = luma_.data() + size_t(v) * capacity_;
        const uint8_t *chroma = chroma_.data() + size_t(v / 2) * capacity_;
        for (int i = 0; i < length; ++i) {
            const int c = c0 + i;
            const float l = 1.1644f * (float(row[c]) - 16.0f);
            const float u = float(chroma[c & ~1]) - 128.0f, w = float(chroma[(c & ~1) + 1]) - 128.0f;
            const int x = axis_ ? j : i, y = axis_ ? i : j;
            uchar *out = image.scanLine(y) + 3 * x;
            out[0] = uchar(std::clamp(l + 1.7927f * w, 0.0f, 255.0f));
            out[1] = uchar(std::clamp(l - 0.2132f * u - 0.5329f * w, 0.0f, 255.0f));
            out[2] = uchar(std::clamp(l + 2.1124f * u, 0.0f, 255.0f));
        }
    });
    luma_ = {};
    chroma_ = {};
    return image;
}
