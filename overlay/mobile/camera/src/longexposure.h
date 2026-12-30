#pragma once

#include <QImage>
#include <QSize>

#include <cstdint>
#include <vector>

// Stock's long exposure, from a stream of two-plane YUV video frames (NV12,
// BT.709 video range) blended into one picture: the average of every frame
// (silky water, crowds gone) or the brightest of each pixel (light trails,
// light painting). A frame's turn takes a few milliseconds on all cores.
class LongExposure
{
public:
    enum Blend { Average, Lighten };

    void start(QSize size, quint32 stride, quint32 uvOffset, Blend blend);
    bool active() const { return frames_ >= 0; }
    int frames() const { return frames_; }
    // One frame: luma rows of stride bytes at data, chroma at uvOffset.
    void add(const uchar *data);
    // The blend so far as an RGB picture (the frame's orientation), and the
    // end of this one.
    QImage finish();

private:
    QSize size_;
    quint32 stride_ = 0, uvOffset_ = 0;
    Blend blend_ = Average;
    int frames_ = -1;
    // Average: sums. Lighten: the brightest luma, and for each chroma sample
    // the chroma of the frame whose 2x2 block was brightest there.
    std::vector<uint32_t> luma_, chroma_;
    std::vector<uint8_t> brightest_;
    std::vector<uint16_t> blockLuma_;
};
