#pragma once

#include "board_memory.h"

#include <algorithm>
#include <bit>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace boothush::board {

// Synchronous, CPU-fed PS1 GPU subset. See docs/idea0002-ps1-gpu.md.
class Ps1Gpu {
public:
    static constexpr unsigned kWidth = 320, kHeight = 240;
    static constexpr unsigned kVramBytes = 1024 * 512 * 2;
    static constexpr unsigned kBitmapBytes = kVramBytes / 16 / 8;

    uint64_t pixels_written = 0, high_water_written_offset = 0;
    uint64_t gp0_words = 0, gp1_words = 0;
    uint64_t gp0_submitted = 0, gp0_completed = 0, gp0_aborted = 0;
    mutable uint64_t texture_words = 0;
    uint64_t triangles = 0, rectangles = 0, uploads = 0, fills = 0;
    mutable uint64_t vram_reads = 0, display_reads = 0;
    bool display_disabled = true, mode_320x240 = false;
    bool wide_allowed = false, mode_640x480 = false;
    // Boards with a motion decoder also show 320x240 in 24-bit color and let
    // DMA fill the GPU. See docs/mdec.md.
    bool deep_allowed = false, mode_24bit = false;
    unsigned dma_direction = 0;
    unsigned display_x = 0, display_y = 0;
    std::string error;

    // The board owns the live VRAM bank and optional one-bit-per-16-byte
    // write bitmap. Neither is erased by a GPU reset.
    void reset(uint8_t *vram, uint8_t *written_bitmap = nullptr, ByteFootprint *activity = nullptr) {
        *this = Ps1Gpu{};
        vram_ = vram;
        bitmap_ = written_bitmap;
        activity_ = activity;
    }

    bool pending() const { return used_ != 0 || remaining_ != 0; }

    uint32_t status() const {
        // Always ready for synchronous PIO, non-interlaced, no IRQ.
        return 0x14002000u | (mode_ & 0x7ffu) | (mask_ << 11) |
               (mode_640x480 ? 0x27u << 17 : mode_24bit ? 0x11u << 17 : mode_320x240 ? 1u << 17 : 0u) |
               (display_disabled ? 1u << 23 : 0u) | (dma_direction ? 1u << 25 | dma_direction << 29 : 0u);
    }

    bool write(unsigned offset, uint32_t value) {
        if (!error.empty()) return false;
        if (!vram_) return fail("Missing PS1 GPU VRAM", value);
        if (offset == 4) {
            ++gp1_words;
            return control(value);
        }
        if (offset != 0) return fail("Invalid PS1 GPU write offset", offset);
        ++gp0_words;
        if (remaining_) {
            upload_pixel(static_cast<uint16_t>(value));
            if (remaining_) upload_pixel(static_cast<uint16_t>(value >> 16));
            return true;
        }
        if (!used_) {
            needed_ = packet_length(value >> 24);
            if (!needed_) return fail("Unsupported PS1 GPU GP0 command", value);
            ++gp0_submitted;
        }
        packet_[used_++] = value;
        if (used_ != needed_) return true;
        used_ = 0;
        if (!execute()) return false;
        if (!remaining_) ++gp0_completed;
        return true;
    }

    // Transfer one row of the full-frame keyed layer to the v11 scanout bus.
    bool wide_row(unsigned y, uint16_t *out) const {
        if (!mode_640x480 || display_disabled || !vram_ || y >= 480) return false;
        unsigned first = (std::min)(640u, 1024 - display_x);
        auto copy = [this, &out](unsigned offset, unsigned count) {
            if (activity_) activity_->read(offset, 2*count);
            if constexpr (std::endian::native == std::endian::little) {
                std::memcpy(out, vram_ + offset, count * 2);
                out += count;
            } else {
                for (unsigned i = 0; i < count; ++i, offset += 2)
                    *out++ = uint16_t(vram_[offset] | (vram_[offset+1] << 8));
            }
        };
        copy(address(display_x, display_y+y), first);
        if (first < 640) copy(address(0, display_y+y), 640-first);
        display_reads += 640;
        vram_reads += 640;
        return true;
    }

    bool deep() const { return mode_24bit && !display_disabled && vram_; }

    // One row of a 24-bit picture. Three bytes per pixel, so its 320 pixels
    // take 480 halfwords.
    void deep_row(unsigned y, uint8_t *out) const {
        constexpr unsigned words = kWidth * 3 / 2;
        const unsigned first = (std::min)(words, 1024 - display_x);
        const auto copy = [this, &out](unsigned offset, unsigned count) {
            if (activity_) activity_->read(offset, 2*count);
            std::memcpy(out, vram_ + offset, count * 2);
            out += count * 2;
        };
        copy(address(display_x, display_y+y), first);
        if (first < words) copy(address(0, display_y+y), words-first);
        display_reads += words;
        vram_reads += words;
    }

    std::vector<uint8_t> render_rgb24() const {
        std::vector<uint8_t> rgb(kWidth * kHeight * 3, 0);
        if (!vram_ || display_disabled || !mode_320x240) return rgb;
        auto *out = rgb.data();
        const unsigned first = (std::min)(kWidth, 1024 - display_x);
        for (unsigned y = 0; y < kHeight; ++y) {
            scanout(address(display_x, display_y + y), first, out);
            if (first < kWidth) scanout(address(0, display_y + y), kWidth - first, out);
        }
        vram_reads += kWidth * kHeight;
        display_reads += kWidth * kHeight;
        return rgb;
    }

private:
    uint8_t *vram_ = nullptr;
    uint8_t *bitmap_ = nullptr;
    ByteFootprint *activity_ = nullptr;
    std::array<uint32_t, 9> packet_{};
    unsigned used_ = 0, needed_ = 0;
    unsigned upload_x_ = 0, upload_y_ = 0, width_ = 0, column_ = 0, remaining_ = 0;
    unsigned mode_ = 0, mask_ = 0;
    int left_ = 0, top_ = 0, right_ = 0, bottom_ = 0, dx_ = 0, dy_ = 0;
    struct Window {
        unsigned keep = 255, replace = 0;
        void set(unsigned mask, unsigned offset) {
            mask = (mask & 31) * 8;
            keep = 255 ^ mask;
            replace = (offset * 8) & mask;
        }
        unsigned apply(unsigned coordinate) const { return (coordinate & keep) | replace; }
    } u_window_, v_window_;

    bool fail(const char *reason, uint32_t value) {
        error = reason;
        error += " 0x";
        for (int shift = 28; shift >= 0; shift -= 4)
            error += "0123456789abcdef"[(value >> shift) & 15];
        return false;
    }

    bool control(uint32_t value) {
        switch (value >> 24) {
        case 0x00:
            display_disabled = true;
            mode_320x240 = mode_640x480 = mode_24bit = false;
            dma_direction = 0;
            display_x = display_y = 0;
            mode_ = mask_ = 0;
            left_ = top_ = right_ = bottom_ = dx_ = dy_ = 0;
            u_window_ = v_window_ = Window{};
            [[fallthrough]];
        case 0x01:
            if (pending()) ++gp0_aborted;
            used_ = remaining_ = 0;
            return true;
        case 0x02: return true; // IRQ acknowledge with no pending IRQ.
        case 0x03: display_disabled = (value & 1) != 0; return true;
        case 0x04:
            if ((value & 3) && !(deep_allowed && (value & 3) == 2))
                return fail("Unsupported PS1 GPU DMA direction", value);
            dma_direction = value & 3;
            return true;
        case 0x05:
            display_x = value & 1023;
            display_y = (value >> 10) & 511;
            return true;
        case 0x08:
            if ((value & 255) != 1 && !(wide_allowed && (value & 255) == 0x27) &&
                !(deep_allowed && (value & 255) == 0x11))
                return fail("Unsupported PS1 GPU display mode", value);
            mode_320x240 = (value & 255) == 1;
            mode_640x480 = (value & 255) == 0x27;
            mode_24bit = (value & 255) == 0x11;
            return true;
        default: return fail("Unsupported PS1 GPU GP1 command", value);
        }
    }

    static unsigned packet_length(unsigned op) {
        switch (op) {
        case 0x00: case 0x01: case 0xe1: case 0xe2: case 0xe3:
        case 0xe4: case 0xe5: case 0xe6: return 1;
        case 0x02: case 0x60: case 0x62: case 0xa0: return 3;
        case 0x20: case 0x64: case 0x65: case 0x66: case 0x67: return 4;
        case 0x28: return 5;
        case 0x24: case 0x25: return 7;
        case 0x2c: case 0x2d: case 0x2e: case 0x2f: return 9;
        default: return 0;
        }
    }

    static int signed11(unsigned bits) {
        return static_cast<int>((bits & 2047) ^ 1024) - 1024;
    }

    bool execute() {
        uint32_t word = packet_[0];
        switch (word >> 24) {
        case 0x00: case 0x01: break; // No texture cache to flush.
        case 0x02: fill(); break;
        case 0x20: case 0x28: case 0x24: case 0x25: case 0x2c: case 0x2d: case 0x2e: case 0x2f:
            polygon(); break;
        case 0x60: case 0x62: case 0x64: case 0x65: case 0x66: case 0x67:
            rectangle(); break;
        case 0xa0:
            upload_x_ = packet_[1] & 1023;
            upload_y_ = (packet_[1] >> 16) & 511;
            column_ = 0;
            width_ = ((packet_[2] - 1) & 1023) + 1;
            remaining_ = width_ * ((((packet_[2] >> 16) - 1) & 511) + 1);
            break;
        case 0xe1: mode_ = word & 0x37ff; break; // 1 MiB VRAM, no second Y bank bit.
        case 0xe2:
            u_window_.set(word, word >> 10);
            v_window_.set(word >> 5, word >> 15);
            break;
        case 0xe3: left_ = word & 1023; top_ = (word >> 10) & 511; break;
        case 0xe4: right_ = word & 1023; bottom_ = (word >> 10) & 511; break;
        case 0xe5: dx_ = signed11(word); dy_ = signed11(word >> 11); break;
        case 0xe6: mask_ = word & 3; break;
        default: return fail("Unsupported PS1 GPU GP0 command", word);
        }
        return true;
    }

    static unsigned address(unsigned x, unsigned y) {
        return ((y & 511) * 1024 + (x & 1023)) * 2;
    }

    // One contiguous segment of a scanline. Account for the whole byte
    // range once, while still counting each 16-bit transfer above.
    void scanout(unsigned a, unsigned count, uint8_t *&out) const {
        if (activity_) activity_->read(a, count * 2);
        const uint8_t *src = vram_ + a;
        for (unsigned i = 0; i < count; ++i) {
            unsigned pixel = src[2*i] | (src[2*i + 1] << 8);
            for (unsigned shift = 0; shift < 15; shift += 5) {
                unsigned component = (pixel >> shift) & 31u;
                *out++ = static_cast<uint8_t>((component << 3) | (component >> 2));
            }
        }
    }

    uint16_t read(unsigned x, unsigned y) const {
        unsigned a = address(x, y);
        if (activity_) activity_->read(a, 2);
        ++vram_reads;
        return static_cast<uint16_t>(vram_[a] | (vram_[a + 1] << 8));
    }

    void write_vram(unsigned x, unsigned y, uint16_t color) {
        unsigned a = address(x, y);
        vram_[a] = static_cast<uint8_t>(color);
        vram_[a + 1] = static_cast<uint8_t>(color >> 8);
        if (bitmap_) bitmap_[a >> 7] |= static_cast<uint8_t>(1u << ((a >> 4) & 7));
        if (a + 2 > high_water_written_offset) high_water_written_offset = a + 2;
        if (activity_) activity_->mark(a, 2);
        ++pixels_written;
    }

    static uint16_t blend_mode(unsigned mode, uint16_t back, uint16_t front) {
        // Three independent 5-bit lanes. Use their high bits as temporary
        // carries, then expand overflow to 31 in just the affected lanes.
        constexpr unsigned high=0x4210u, low=0x3defu;
        const unsigned mask=front & 0x8000;
        unsigned f=front, bias=0;
        bool subtract=false;
        switch (mode) {
        case 0: return uint16_t(mask | ((back & front & 0x7fff) + (((back ^ front) & 0x7bde) >> 1)));
        case 2: f=~f; bias=0x421; subtract=true; break; // b + ~f + 1
        case 3: f=(f >> 2) & 0x1ce7; break;
        }
        const unsigned sum=(back & low)+(f & low)+bias;
        const unsigned overflow=((sum & (back | f)) | (back & f)) & high;
        const unsigned lanes=(overflow >> 4)*31;
        const unsigned result=sum ^ ((back ^ f) & high);
        return uint16_t(mask | (subtract ? result & lanes : result | lanes));
    }

    uint16_t blend(uint16_t back, uint16_t front) const {
        return blend_mode((mode_ >> 5) & 3, back, front);
    }

    // A constant, translucent fill with no mask protection always reads
    // and writes a whole span. Account for each transfer once per row.
    void blend_span(unsigned a, unsigned count, uint16_t color) {
        const unsigned mode = (mode_ >> 5) & 3;
        uint8_t *dst = vram_ + a;
        for (unsigned i = 0; i < count; ++i) {
            uint16_t back = uint16_t(dst[2*i] | (dst[2*i+1] << 8));
            uint16_t result = blend_mode(mode, back, color);
            dst[2*i] = uint8_t(result);
            dst[2*i+1] = uint8_t(result >> 8);
        }
        if (activity_) activity_->read(a, count * 2);
        vram_reads += count;
        mark_span(a, count);
    }

    void store(unsigned x, unsigned y, uint16_t color, bool translucent = false) {
        // Blending and mask protection share one destination fetch.
        if (translucent || (mask_ & 2)) {
            uint16_t back = read(x, y);
            if ((mask_ & 2) && (back & 0x8000)) return;
            if (translucent) color = blend(back, color);
        }
        if (mask_ & 1) color |= 0x8000;
        write_vram(x, y, color);
    }

    void upload_pixel(uint16_t color) {
        store(upload_x_ + column_, upload_y_, color);
        if (++column_ == width_) {
            column_ = 0;
            ++upload_y_;
        }
        if (--remaining_ == 0) {
            ++uploads;
            ++gp0_completed;
        }
    }

    static uint16_t solid(uint32_t color) {
        return static_cast<uint16_t>(((color >> 3) & 31) | ((color >> 6) & 0x3e0) |
                                     ((color >> 9) & 0x7c00));
    }

    // Only for complete, unconditional writes inside one VRAM row. Texture
    // feedback, protected pixels and blends still require individual stores.
    void solid_span(unsigned a, unsigned count, uint16_t color) {
        uint8_t *dst = vram_ + a;
        for (unsigned i = 0; i < count; ++i) {
            dst[2*i] = static_cast<uint8_t>(color);
            dst[2*i + 1] = static_cast<uint8_t>(color >> 8);
        }
        mark_span(a, count);
    }

    void mark_span(unsigned a, unsigned count) {
        const unsigned end = a + count * 2;
        if (bitmap_) {
            for (unsigned block = a >> 4; block <= ((end - 1) >> 4); ++block)
                bitmap_[block >> 3] |= static_cast<uint8_t>(1u << (block & 7));
        }
        if (end > high_water_written_offset) high_water_written_offset = end;
        if (activity_) activity_->mark(a, count * 2);
        pixels_written += count;
    }

    void fill() {
        ++fills;
        unsigned x0 = packet_[1] & 0x3f0, y0 = (packet_[1] >> 16) & 511;
        unsigned width = ((packet_[2] & 1023) + 15) & ~15u;
        unsigned height = (packet_[2] >> 16) & 511;
        uint16_t color = solid(packet_[0]);
        if (!width) return;
        const unsigned first = (std::min)(width, 1024 - x0);
        for (unsigned y = 0; y < height; ++y) {
            solid_span(address(x0, y0 + y), first, color);
            if (first < width) solid_span(address(0, y0 + y), width - first, color);
        }
    }

    // 4/8-bit pages use packed indices. Transparency is tested after the
    // palette lookup, so palette index zero can be opaque.
    uint16_t texel(unsigned u, unsigned v) const {
        u = u_window_.apply(u);
        v = v_window_.apply(v);
        unsigned page_x = (mode_ & 15) * 64;
        unsigned page_y = (mode_ & 16) * 16;
        unsigned depth = (mode_ >> 7) & 3;
        // Indexed texels require the packed word and a palette lookup.
        texture_words += depth >= 2 ? 1 : 2;
        if (depth >= 2) return read(page_x + u, page_y + v);

        unsigned index;
        if (depth == 0) {
            unsigned packed = read(page_x + u / 4, page_y + v);
            index = (packed >> ((u & 3) * 4)) & 15;
        } else {
            unsigned packed = read(page_x + u / 2, page_y + v);
            index = (packed >> ((u & 1) * 8)) & 255;
        }
        unsigned clut = packet_[2] >> 16;
        return read((clut & 63) * 16 + index, clut >> 6);
    }

    static uint16_t modulate(uint16_t color, uint32_t command, int x, int y, bool dither) {
        // Modulated polygons may dither before the final 8-to-5-bit
        // conversion. Neither raw textures nor sprites do so.
        static constexpr int adjustment[4][4] = {
            {-4, 0, -3, 1}, {2, -2, 3, -1}, {-3, 1, -4, 0}, {3, -1, 2, -2}
        };
        int bias = dither ? adjustment[y & 3][x & 3] : 0;
        auto channel = [&](unsigned index) {
            int component = (color >> (index * 5)) & 31;
            int factor = (command >> (index * 8)) & 255;
            int value = ((component * factor) >> 4) + bias;
            return std::clamp(value, 0, 255) >> 3;
        };
        return static_cast<uint16_t>((color & 0x8000) | channel(0) |
                                     (channel(1) << 5) | (channel(2) << 10));
    }

    void textured_pixel(int x, int y, unsigned u, unsigned v, bool dither) {
        uint16_t color = texel(u, v);
        if (!color) return;
        if (!(packet_[0] & 0x01000000))
            color = modulate(color, packet_[0], x, y, dither);
        // A semi-transparent sprite may mix opaque and blended texels.
        // E6 force-mask must not make an opaque texel blend.
        store(x, y, color, (packet_[0] & 0x02000000) && (color & 0x8000));
    }

    void rectangle() {
        ++rectangles;
        bool textured = (packet_[0] & 0x04000000) != 0;
        unsigned size = packet_[textured ? 3 : 2];
        int x0 = signed11(packet_[1]) + dx_, y0 = signed11(packet_[1] >> 16) + dy_;
        int x1 = x0 + static_cast<int>(size & 1023);
        int y1 = y0 + static_cast<int>((size >> 16) & 511);
        int left = (std::max)(left_, x0), right = (std::min)(right_ + 1, x1);
        int top = (std::max)(top_, y0), bottom = (std::min)(bottom_ + 1, y1);
        if (left >= right || top >= bottom) return;
        uint16_t color = solid(packet_[0]);
        if (!textured && !(mask_ & 2) &&
            (!(packet_[0] & 0x02000000) || !activity_ || activity_->capacity >= kVramBytes)) {
            if (mask_ & 1) color |= 0x8000;
            for (int y = top; y < bottom; ++y) {
                if (packet_[0] & 0x02000000) blend_span(address(left, y), right - left, color);
                else solid_span(address(left, y), right - left, color);
            }
            return;
        }
        int du = (mode_ & 0x1000) ? -1 : 1, dv = (mode_ & 0x2000) ? -1 : 1;
        int u0 = static_cast<int>(packet_[2] & 255) + (left - x0) * du;
        int v = static_cast<int>((packet_[2] >> 8) & 255) + (top - y0) * dv;
        for (int y = top; y < bottom; ++y, v += dv) {
            int u = u0;
            for (int x = left; x < right; ++x, u += du) {
                if (textured) textured_pixel(x, y, u, v, false);
                else store(x, y, color, (packet_[0] & 0x02000000) != 0);
            }
        }
    }

    struct Vertex {
        int x, y, u, v;
    };

    // Each edge evaluates to twice a signed area. With clockwise vertices
    // in screen coordinates, include the top and left edges only on ties.
    struct Edge {
        int step_x, step_y, threshold;
        Edge(Vertex a, Vertex b)
            : step_x(a.y - b.y), step_y(b.x - a.x),
              threshold(step_x > 0 || (!step_x && step_y > 0) ? 0 : 1) {}
        int at(Vertex a, int x, int y) const {
            return (x - a.x) * step_x + (y - a.y) * step_y;
        }
        // Intersect [lo, hi) with w + x*step_x >= threshold. Distances
        // are relative to the leftmost column of the drawing box.
        void clip(int w, int &lo, int &hi) const {
            const int d = w - threshold;
            if (d < 0) {
                if (step_x <= 0) hi = 0;
                else lo = (std::max)(lo, 1 + (-1 - d) / step_x);
            } else if (step_x < 0) {
                hi = (std::min)(hi, 1 + d / -step_x);
            }
        }
    };

    // Cache the eight possible modulation results per palette entry.
    // Both CPU and GPU can change a CLUT between commands, so validate
    // the full source on reuse and bypass this path on self-overlap.
    struct ShadedClut {
        unsigned key;
        std::array<uint8_t,512> source;
        std::array<int,8*256> values;
    };
    std::vector<ShadedClut> cluts_;
    unsigned next_clut_ = 0;

    const int *shaded_clut(unsigned command, unsigned palette, unsigned base, bool dither,
                           int left, int right, int top, int bottom, int area) {
        const int row = int(palette >> 11);
        if ((command & 0x01000000) || area < 128 || base > 1536 ||
            (row >= top && row < bottom && int(base) < 2*right && int(base)+512 > 2*left))
            return nullptr;
        constexpr unsigned capacity = 32;
        const unsigned key = (command & 0xffffff) | (unsigned(dither) << 24);
        const auto *src = vram_ + palette + base;
        for (const auto &old : cluts_)
            if (old.key == key && std::memcmp(old.source.data(),src,512)==0)
                return old.values.data();
        if (area < 2048) return nullptr;
        if (cluts_.empty()) cluts_.reserve(capacity);
        if (cluts_.size() < capacity) cluts_.emplace_back();
        auto &entry = cluts_[next_clut_++ & (capacity-1)];
        entry.key = key;
        std::memcpy(entry.source.data(),src,512);
        for (int phase=0;phase<(dither?8:1);++phase) {
            for (unsigned i=0;i<256;++i) {
                uint16_t color = uint16_t(src[2*i] | (src[2*i+1] << 8));
                // A nonzero texel can modulate to black and must still write.
                entry.values[phase*256+i] = color ? modulate(color,command,phase,phase>>2,dither) : -1;
            }
        }
        return entry.values.data();
    }

    // The biased UV numerators are affine in X and Y. Multiplication by the
    // common reciprocal distributes across additions modulo 2^64. Values
    // outside coverage may wrap. Every covered sample fits exactly.
    // Direct pages hold 15-bit colors, the others 8-bit indices.
    template<bool Track, bool Direct>
    void spans_triangle(Vertex a, Vertex b, Vertex c, int left, int right, int top, int bottom,
                        int area, uint64_t reciprocal) {
        const Edge ea(b, c), eb(c, a), ec(a, b);
        int wa = ea.at(b, left, top), wb = eb.at(c, left, top), wc = ec.at(a, left, top);
        const uint64_t du = (ea.step_x * a.u + eb.step_x * b.u + ec.step_x * c.u) * reciprocal;
        const uint64_t dv = (ea.step_x * a.v + eb.step_x * b.v + ec.step_x * c.v) * reciprocal;
        const unsigned command = packet_[0], clut = packet_[2] >> 16;
        const unsigned palette = address(0, clut >> 6), base = (clut & 63) * 32;
        const unsigned page_x = (mode_ & 15) * 128, page_y = (mode_ & 16) * 16;
        const bool raw = command & 0x01000000, semi = command & 0x02000000;
        const bool dither = mode_ & 0x200;
        const auto uw = u_window_, vw = v_window_;
        const uint16_t force = mask_ & 1 ? 0x8000 : 0;
        // The last two rows of the 4x4 dither matrix are the first
        // two rows with their halves exchanged.
        const int *lookup = Direct ? nullptr :
            shaded_clut(command,palette,base,dither,left,right,top,bottom,area);
        unsigned samples = 0, blends = 0, last = 0;
        const bool linear = lookup && uw.keep == 255 && vw.keep == 255 && page_x <= 1792;
        const unsigned origin = (page_y << 11) | page_x;
        const unsigned phase_mask = dither ? 3u : 0u;
        unsigned max_byte = 0, max_index = 0;
        auto *ram = vram_;
        for (int y = top; y < bottom; ++y, wa += ea.step_y, wb += eb.step_y, wc += ec.step_y) {
            int lo = 0, hi = right - left;
            ea.clip(wa, lo, hi);
            eb.clip(wb, lo, hi);
            ec.clip(wc, lo, hi);
            if (lo >= hi) continue;
            samples += hi - lo;
            uint64_t u = (wa * a.u + wb * b.u + wc * c.u + area / 2) * reciprocal + lo * du;
            uint64_t v = (wa * a.v + wb * b.v + wc * c.v + area / 2) * reciprocal + lo * dv;
            unsigned dst = address(left + lo, y), start = dst;
            if (linear) {
                // Unwindowed, non-wrapping 8-bit pages can add both UV
                // coordinates directly. The cache guarantees a contiguous
                // palette, so track the two address maxima independently.
                // Texture feedback is still resolved in raster order.
                const auto *row = lookup + ((y & 1) && dither ? 1024 : 0);
                for (int x = left + lo; x < left + hi; ++x, dst += 2, u += du, v += dv) {
                    const unsigned offset = unsigned(v >> 48) * 2048 + unsigned(u >> 48);
                    const unsigned index = ram[origin + offset];
                    const unsigned phase = (x ^ (y & 2)) & phase_mask;
                    const int tex = row[phase * 256 + index];
                    if constexpr (Track) {
                        max_byte = (std::max)(max_byte, offset);
                        max_index = (std::max)(max_index, index);
                    }
                    if (tex < 0) {
                        if (start < dst) mark_span(start, (dst - start) / 2);
                        start = dst + 2;
                        continue;
                    }
                    uint16_t color = uint16_t(tex);
                    if (semi && (color & 0x8000)) {
                        color = blend(uint16_t(ram[dst] | (ram[dst + 1] << 8)), color);
                        ++blends;
                        if constexpr (Track) last = (std::max)(last, dst);
                    }
                    color |= force;
                    ram[dst] = uint8_t(color);
                    ram[dst + 1] = uint8_t(color >> 8);
                }
                if (start < dst) mark_span(start, (dst - start) / 2);
                continue;
            }
            for (int x = left + lo; x < left + hi; ++x, dst += 2, u += du, v += dv) {
                // Texture and palette reads stay live in raster order
                // even when the target overlaps.
                const unsigned row = (page_y + vw.apply(unsigned(v >> 48))) << 11;
                const unsigned column = uw.apply(unsigned(u >> 48));
                int tex;
                if constexpr (Direct) {
                    const unsigned p = row | ((page_x + 2 * column) & 2047);
                    tex = ram[p] | (ram[p + 1] << 8);
                    if constexpr (Track) last = (std::max)(last, p);
                } else {
                    // Select the byte lane directly.
                    const unsigned byte = row | ((page_x + column) & 2047);
                    const unsigned index = ram[byte];
                    const unsigned p = palette | ((base + 2 * index) & 2047);
                    const unsigned phase = dither ? ((y & 1) << 2) | ((x ^ (y & 2)) & 3) : 0;
                    tex = lookup ? lookup[phase*256+index] : int(ram[p] | (ram[p + 1] << 8));
                    if constexpr (Track) last = (std::max)({last, byte & ~1u, p});
                }
                if (lookup ? tex < 0 : tex == 0) {
                    if (start < dst) mark_span(start, (dst - start) / 2);
                    start = dst + 2;
                    continue;
                }
                uint16_t color = uint16_t(tex);
                if (!lookup && !raw) color = modulate(color, command, x, y, dither);
                if (semi && (color & 0x8000)) {
                    color = blend(uint16_t(ram[dst] | (ram[dst + 1] << 8)), color);
                    ++blends;
                    if constexpr (Track) last = (std::max)(last, dst);
                }
                color |= force;
                ram[dst] = uint8_t(color);
                ram[dst + 1] = uint8_t(color >> 8);
            }
            if (start < dst) mark_span(start, (dst - start) / 2);
        }
        // An index and its palette entry are two halfwords, a color is one.
        constexpr unsigned fetches = Direct ? 1 : 2;
        texture_words += fetches * samples;
        vram_reads += fetches * samples + blends;
        if constexpr (Track) {
            // ByteFootprint stores a total and a high-water mark for reads.
            // Both index and CLUT accesses are physical halfword transfers.
            if (samples) {
                if (linear) last = (std::max)({last, origin + (max_byte & ~1u), palette + base + 2*max_index});
                activity_->read_bytes += 2 * (fetches * samples + blends);
                activity_->read_end = (std::max)(activity_->read_end, uint64_t(last + 2));
            }
        }
    }

    void triangle(Vertex a, Vertex b, Vertex c, bool textured) {
        ++triangles;
        int left = (std::min)({a.x, b.x, c.x}), right = (std::max)({a.x, b.x, c.x});
        int top = (std::min)({a.y, b.y, c.y}), bottom = (std::max)({a.y, b.y, c.y});
        if (right - left > 1023 || bottom - top > 511) return;
        left = (std::max)(left, left_);
        right = (std::min)(right, right_ + 1);
        top = (std::max)(top, top_);
        bottom = (std::min)(bottom, bottom_ + 1);
        if (left >= right || top >= bottom) return;

        int area = Edge(a, b).at(a, c.x, c.y);
        if (!area) return;
        if (area < 0) {
            area = -area;
            std::swap(b, c);
        }
        const Edge ea(b, c), eb(c, a), ec(a, b);
        int row_a = ea.at(b, left, top), row_b = eb.at(c, left, top);
        int row_c = ec.at(a, left, top);
        uint16_t color = solid(packet_[0]);
        if (!textured && !(mask_ & 2)) {
            // Flat polygons without a destination mask have no per-pixel
            // inputs. Clip once per scanline using the same top-left rule.
            if (mask_ & 1) color |= 0x8000;
            for (int y = top; y < bottom; ++y) {
                int lo = 0, hi = right - left;
                ea.clip(row_a, lo, hi);
                eb.clip(row_b, lo, hi);
                ec.clip(row_c, lo, hi);
                if (lo < hi) solid_span(address(left + lo, y), hi - lo, color);
                row_a += ea.step_y;
                row_b += eb.step_y;
                row_c += ec.step_y;
            }
            return;
        }
        bool dither = (mode_ & 0x200) != 0;
        // Exact division by a constant area for every covered texel. Area
        // is below 2^19 and each rounded UV numerator is below 2^27. Rounding
        // the reciprocal up adds less than 2^-21 to the quotient, smaller
        // than the minimum gap 1/area to the next integer. Products fit in
        // 64 bits since the true coordinate is at most 255.5.
        const uint64_t reciprocal = textured ? ((UINT64_C(1) << 48) + area - 1) / area : 0;
        // Four-bit pages and draws that respect the mask go pixel by pixel.
        if (textured && (mode_ & 0x180) && !(mask_ & 2) && (!activity_ || activity_->capacity >= kVramBytes)) {
            const auto draw = [&](auto track) {
                if (mode_ & 0x100)
                    spans_triangle<track.value, true>(a, b, c, left, right, top, bottom, area, reciprocal);
                else
                    spans_triangle<track.value, false>(a, b, c, left, right, top, bottom, area, reciprocal);
            };
            if (activity_) draw(std::true_type{});
            else draw(std::false_type{});
            return;
        }
        for (int y = top; y < bottom; ++y) {
            int wa = row_a, wb = row_b, wc = row_c;
            for (int x = left; x < right; ++x,
                 wa += ea.step_x, wb += eb.step_x, wc += ec.step_x) {
                if (wa < ea.threshold || wb < eb.threshold || wc < ec.threshold) continue;
                if (!textured) {
                    store(x, y, color);
                    continue;
                }
                int u = ((wa * a.u + wb * b.u + wc * c.u + area / 2) * reciprocal) >> 48;
                int v = ((wa * a.v + wb * b.v + wc * c.v + area / 2) * reciprocal) >> 48;
                textured_pixel(x, y, u, v, dither);
            }
            row_a += ea.step_y;
            row_b += eb.step_y;
            row_c += ec.step_y;
        }
    }

    void polygon() {
        bool textured = (packet_[0] & 0x04000000) != 0;
        bool quad = (packet_[0] & 0x08000000) != 0;
        if (textured) mode_ = (mode_ & ~511u) | ((packet_[4] >> 16) & 511);
        auto vertex = [&](unsigned index) {
            unsigned i = 1 + index * (textured ? 2 : 1);
            unsigned xy = packet_[i], uv = textured ? packet_[i + 1] : 0;
            return Vertex{signed11(xy) + dx_, signed11(xy >> 16) + dy_,
                          static_cast<int>(uv & 255), static_cast<int>((uv >> 8) & 255)};
        };
        Vertex a = vertex(0), b = vertex(1), c = vertex(2);
        triangle(a, b, c, textured);
        if (quad) triangle(b, c, vertex(3), textured);
    }
};

} // namespace boothush::board
