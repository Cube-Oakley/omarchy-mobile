// hyperwarp-test.cpp (laptop): a synthetic hyperlapse through FrameMotion and
// HyperWarp (overlay/mobile/camera/src): a non-repeating scene panned 12 px a
// kept frame with up to 14 px of jitter; prints the jitter between kept frames
// before and after the warp. Build:
//   g++ -std=c++17 -O2 -I overlay/mobile/camera/src $(pkg-config --cflags Qt6Core) \
//       hyperwarp-test.cpp -o hyperwarp-test $(pkg-config --libs Qt6Core)
#include "framemotion.h"
#include "hyperwarp.h"
#include <cstdio>
#include <random>
int main() {
    const int W = 640, H = 360, S = 640, scene = 2000;
    std::vector<uchar> world(size_t(scene) * scene);
    std::mt19937 rng(1);
    for (auto &v : world) v = uchar(100 + rng() % 16);
    for (int r = 0; r < 4000; ++r) {	// random rectangles: a non-repeating scene
        const int x0 = rng() % scene, y0 = rng() % scene, w = 5 + rng() % 80, h = 5 + rng() % 80, c = rng() % 256;
        for (int y = y0; y < std::min(scene, y0 + h); ++y) for (int x = x0; x < std::min(scene, x0 + w); ++x) world[size_t(y) * scene + x] = uchar(c);
    }
    std::uniform_real_distribution<double> jit(-14, 14);
    FrameMotion::Profiles kept; HyperWarp::Path path;
    double camX = 300, camY = 300;
    double sumBefore = 0, sumAfter = 0; int n = 0;
    double prevRaw = 0, prevOutX = 0;
    for (int f = 0; f < 30; ++f) {
        camX += 12; // steady pan
        const double jx = jit(rng), jy = jit(rng);
        const int ox = int(camX + jx), oy = int(camY + jy);
        std::vector<uchar> frame(size_t(S) * H * 3 / 2, 128);
        for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) frame[size_t(y) * S + x] = world[size_t(oy + y) * scene + ox + x];
        FrameMotion::Profiles p = FrameMotion::profiles(frame.data(), QSize(W, H), S);
        double dx = 0, dy = 0;
        if (kept.valid()) {
            dx = FrameMotion::shift(kept.columns, p.columns, int(p.columns.size()) / 4) * 8.0;
            dy = FrameMotion::shift(kept.rows, p.rows, int(p.rows.size()) / 4) * 8.0;
        }
        double sx, sy;
        path.advance(dx, dy, W * 0.06, H * 0.06, &sx, &sy);
        HyperWarp::apply(frame.data(), QSize(W, H), S, S * H, sx, sy, 0.06);
        // where the output frame's centre looks in the world: ox + margin + centre*scale + shift
        const double outCenter = ox + 0.06 * W + (W / 2.0) * 0.88 + sx;
        const double rawCenter = ox + W / 2.0;
        if (f > 0) {
            // jitter = deviation of frame-to-frame movement from the steady 12 px pan
            sumBefore += std::fabs((rawCenter - prevRaw) - 12); sumAfter += std::fabs((outCenter - prevOutX) - 12); ++n;
        }
        prevRaw = rawCenter; prevOutX = outCenter;
        kept = p;
        if (f < 5 || f % 7 == 0) std::printf("frame %d: true jitter %+.1f, measured move %+.0f,%+.0f, shift %+.1f,%+.1f\n", f, jx, dx, dy, sx, sy);
    }
    if (!n) return 1;
    std::printf("mean |jitter| between kept frames: before %.1f px, after %.1f px\n", sumBefore / n, sumAfter / n);
    if (!std::isfinite(sumAfter) || sumAfter >= sumBefore) {
        std::fprintf(stderr, "expected stabilization to reduce synthetic pan jitter\n");
        return 1;
    }
    return 0;
}
