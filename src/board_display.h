#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

namespace boothush::board {

enum class Scanlines { off, soft, strong };
inline bool parse_scanlines(std::string_view s, Scanlines &mode) {
    if (s == "off") mode = Scanlines::off;
    else if (s == "soft") mode = Scanlines::soft;
    else if (s == "strong") mode = Scanlines::strong;
    else return false;
    return true;
}
inline const char *scanline_name(Scanlines mode) {
    return mode == Scanlines::off ? "off" : mode == Scanlines::soft ? "soft" : "strong";
}

// CPU presentation shared by window, screenshots and offline video. The
// published RGB24 frame remains the unfiltered API/measurement contract.
class BoardDisplay {
    struct Tap { int a, b; uint32_t weight; };
    struct Line { Tap y; std::array<uint8_t,256> light; };
    int sw_ = 0, sh_ = 0, dw_ = 0, dh_ = 0;
    Scanlines last_ = Scanlines::off;
    bool paired_ = false;
    std::vector<Tap> columns_;
    std::vector<Line> lines_;
    std::vector<uint32_t> raster_, row_, screen_;

    // Integrate a square pixel over the destination footprint. Only the
    // pixel crossing a boundary blends, with a small beam spread in CRT mode.
    static Tap tap(int i, int src, int dst, double spread) {
        const double step = double(src) / dst;
        const double center = (i + .5) * step;
        const int boundary = int(std::floor(center + .5));
        const double fraction = .5 + (center - boundary) / std::min(1., std::max(step, spread));
        const auto weight = uint32_t(std::clamp(fraction, 0., 1.) * 256. + .5);
        return {std::max(0,boundary-1), std::min(src-1,boundary), weight};
    }

    static uint32_t mix(uint32_t p, uint32_t q, uint32_t a) {
        const uint32_t b = 256 - a;
        const uint32_t rb = ((p & 0xff00ff) * b + (q & 0xff00ff) * a + 0x800080) >> 8;
        const uint32_t g = ((p & 0xff00) * b + (q & 0xff00) * a + 0x8000) >> 8;
        return (rb & 0xff00ff) | (g & 0xff00);
    }

    void prepare(int w, int h, Scanlines mode) {
        if (dw_ == w && dh_ == h && last_ == mode) return;
        dw_ = w; dh_ = h; last_ = mode;
        row_.resize(sw_);
        screen_.resize(size_t(w) * h);
        columns_.resize(w);
        lines_.resize(h);
        const bool crt = mode != Scanlines::off;
        for (int x = 0; x < w; ++x)
            columns_[x] = tap(x, sw_, w, crt ? .36 : 0.);

        // One beam per source line. Average the cosine over each physical
        // display pixel and roll off near Nyquist to avoid crawling bands.
        const double pi = std::acos(-1.);
        const double step = pi * sh_ / h;
        const double visibility = std::clamp((double(h) / sh_ - 2.) / 1.2, 0., 1.);
        const double depth = (mode == Scanlines::strong ? .25 : .145) *
                             visibility * std::sin(step) / step;
        for (int y = 0; y < h; ++y) {
            auto &line = lines_[y];
            line.y = tap(y, sh_, h, crt ? .30 : 0.);
            const double beam = -std::cos((2*y + 1) * step);
            for (int v = 0; v < 256; ++v) {
                // Leave black black. Ease off the lift as a channel nears
                // white, retaining detail in lettering and bright sprites.
                const double headroom = 1. - (v / 255.) * (v / 255.);
                const double gain = beam > 0. ? beam * headroom : beam;
                line.light[v] = uint8_t(std::clamp(v * (1. + depth*gain) + .5, 0., 255.));
            }
        }
    }
public:
    bool empty() const { return raster_.empty(); }
    int width() const { return sw_; }
    int height() const { return sh_; }
    const uint32_t *data() const { return raster_.data(); }
    bool latch(const uint8_t *rgb, int w, int h, bool paired) {
        if (!rgb || !((w == 320 && h == 240) || (!paired && w == 640 && h == 480))) return false;
        const int width = paired ? 256 : w, height = paired ? 224 : h;
        if (sw_ != width || sh_ != height) dw_ = 0;
        paired_ = paired;
        sw_ = width; sh_ = height;
        raster_.resize(sw_ * sh_);
        // PceVideo::compose uses floor(x*256/320), floor(y*224/240).
        // Selecting the first exact occurrence recovers every original
        // sample, also for old recordings. No averaging of duplicate rows.
        for (int y = 0; y < sh_; ++y) {
            const int sy = paired ? (y * 240 + 223) / 224 : y;
            const auto *row = rgb + sy * w * 3;
            for (int x = 0; x < sw_; ++x) {
                const auto *p = row + 3 * (paired ? (x * 320 + 255) / 256 : x);
                raster_[y*sw_+x] = (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | p[2];
            }
        }
        return true;
    }

    const uint32_t *render(int w, int h, Scanlines mode) {
        if (empty() || w < 1 || h < 1 || w > 8192 || h > 6144) return nullptr;
        prepare(w, h, mode);
        for (int y = 0; y < h; ++y) {
            auto *dst = screen_.data() + size_t(y)*w;
            if (!paired_ && mode == Scanlines::off) {
                // Preserve COLORONCOLOR sampling for other guest profiles.
                const auto *src = raster_.data() + ((2*y+1)*sh_/(2*h))*sw_;
                for (int x = 0; x < w; ++x) dst[x] = src[(2*x+1)*sw_/(2*w)];
                continue;
            }
            const Line &line = lines_[y];
            const auto *a = raster_.data() + line.y.a * sw_;
            const auto *b = raster_.data() + line.y.b * sw_;
            const auto &lut = line.light;
            for (int x = 0; x < sw_; ++x) {
                const auto v = mix(a[x], b[x], line.y.weight);
                row_[x] = mode == Scanlines::off ? v :
                    (uint32_t(lut[v>>16])<<16) | (uint32_t(lut[(v>>8)&255])<<8) | lut[v&255];
            }
            for (int x = 0; x < w; ++x) {
                const Tap &t = columns_[x];
                dst[x] = mix(row_[t.a], row_[t.b], t.weight);
            }
        }
        return screen_.data();
    }
};

} // namespace boothush::board
