#pragma once

#include <QImage>
#include <QSize>

#include <cstdint>
#include <vector>

// Stock's panorama, from a stream of two-plane YUV video frames (NV12,
// BT.709 video range) while the phone pans: each frame's motion along the
// pan (and its drift across it) from gradient profiles, and the middle of
// each frame laid down where the camera has got to, seams feathered. The
// phone may pan either way; the picture stops growing at maxFrames frame
// lengths.
class Panorama
{
public:
    // axis: the frame's axis the scene moves along as the phone pans (0 its
    // rows, x; 1 its columns, y).
    void start(QSize size, quint32 stride, quint32 uvOffset, int axis, double maxFrames = 5);
    bool active() const { return active_; }
    // One frame; false once the panorama is full.
    bool add(const uchar *data);
    // How far it has got, 0 to 1, and which way (1, -1; 0 not yet moving).
    double progress() const;
    int direction() const { return direction_; }
    // What was covered as an RGB picture (the frames' orientation), and the
    // end of this one; null if the phone did not pan.
    QImage finish();

private:
    void profiles(const uchar *data, std::vector<int32_t> *along, std::vector<int32_t> *across) const;
    static int shift(const std::vector<int32_t> &before, const std::vector<int32_t> &after, int range);
    void paste(const uchar *data, int from, int to, int centre, int drift, int feather);
    uint8_t lumaAt(const uchar *data, int a, int b) const;
    const uchar *chromaAt(const uchar *data, int a, int b) const;

    QSize size_;
    quint32 stride_ = 0, uvOffset_ = 0;
    int axis_ = 0;
    int length_ = 0, breadth_ = 0;	// the frame along and across the pan
    int capacity_ = 0;	// the canvas along the pan
    bool active_ = false;
    int direction_ = 0;
    double position_ = 0, drift_ = 0;	// the camera, in pixels from the first frame
    int frontier_ = 0, back_ = 0;	// the canvas filled between back_ and frontier_
    int minDrift_ = 0, maxDrift_ = 0;
    std::vector<int32_t> along_, across_;
    std::vector<uint8_t> first_;	// the first frame, laid down once the direction is known
    // The canvas, in pan coordinates: luma capacity_ x breadth_, chroma
    // (U, V) at half resolution both ways.
    std::vector<uint8_t> luma_, chroma_;
};
