#pragma once

#include "board_memory.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace boothush::board {

// Opaque and punch-through PVR2 lists. Positions are in display pixels,
// z is reciprocal depth and texture coordinates are normalized. A render
// validates all input and builds its bounded tile lists before touching VRAM.
struct PvrTiles {
    struct Vertex { float x, y, z, u, v; uint32_t argb, oargb; };
    struct Triangle { Vertex a, b, c; uint32_t pcw, isp, tsp, tcw; };
    static constexpr unsigned width = 640, height = 480, tile_size = 32;
    static constexpr unsigned bank_bytes = 8 * 1024 * 1024, frame_bytes = width * height * 2;
    static constexpr unsigned max_triangles = 8192, max_references = 32768;
    uint64_t tiles = 0, references = 0, tested = 0, pixels = 0, texture_reads = 0, writes = 0;
    const char *error = nullptr;

    bool render(const std::vector<Triangle> &triangles, MemoryBank &vram, uint32_t destination) {
        error = nullptr;
        if (vram.read_only || vram.data.size() != bank_bytes || vram.usable_bytes != bank_bytes ||
            (vram.activity.capacity && vram.activity.capacity != bank_bytes))
            return fail("PVR2 requires writable 8 MiB VRAM");
        if ((destination & 7) || destination > bank_bytes - frame_bytes)
            return fail("invalid PVR2 render target");
        if (triangles.size() > max_triangles) return fail("PVR2 triangle limit reached");

        std::array<unsigned, bin_count + 1> offsets{};
        setup.clear();
        unsigned count = 0;
        for (const auto &t : triangles) {
            Surface s{};
            if (!prepare(s, t, destination)) return false;
            if (s.x0 >= s.x1 || s.y0 >= s.y1) continue;
            count += unsigned(((s.x1 - 1) / 32 - s.x0 / 32 + 1) *
                              ((s.y1 - 1) / 32 - s.y0 / 32 + 1));
            if (count > max_references) return fail("PVR2 tile reference limit reached");
            setup.push_back(s);
            bins(s, [&](unsigned bin) { ++offsets[bin + 1]; });
        }
        for (unsigned i = 0; i < bin_count; ++i) offsets[i + 1] += offsets[i];
        auto cursor = offsets;
        indices.resize(count);
        // Submit opaque polygons before punch-through, preserving order
        // within each list even if the CPU fed the two lists interleaved.
        for (bool punch : {false, true}) {
            for (unsigned i = 0; i < setup.size(); ++i) {
                if (setup[i].punch != punch) continue;
                bins(setup[i], [&](unsigned bin) { indices[cursor[bin]++] = uint16_t(i); });
            }
        }
        references += count;
        Sampler tex{vram.data.data()};
        Tile tile;
        for (unsigned bin = 0; bin < bin_count; ++bin) {
            const int x = (bin % columns) * 32, y = (bin / columns) * 32;
            auto *dst = vram.data.data() + destination + (y * width + x) * 2;
            if (offsets[bin] == offsets[bin + 1]) {
                for (unsigned row = 0; row < 32; ++row)
                    std::memset(dst + row * width * 2, 0, 64);
                continue;
            }
            ++tiles;
            tile.owner.fill(empty);
            tile.depth.fill(0);
            for (unsigned j = offsets[bin]; j < offsets[bin + 1]; ++j)
                raster(tile, x, y, indices[j], tex);
            // No opaque texture or shading work for hidden samples.
            for (unsigned row = 0; row < 32; ++row, dst += width * 2) {
                for (unsigned col = 0; col < 32; ++col) {
                    const unsigned k = row * 32 + col;
                    uint16_t word = 0;
                    if (tile.owner[k] != empty) {
                        ++pixels;
                        if (tile.owner[k] == cutout) word = tile.color[k];
                        else shade(setup[tile.owner[k]], tile.weights[k], tile.depth[k], tex, word);
                    }
                    dst[col * 2] = uint8_t(word);
                    dst[col * 2 + 1] = uint8_t(word >> 8);
                }
            }
        }
        // Every destination word, including transparent clear, is emitted
        // once. A bilinear sample fetches four 16-bit words even at a clamp.
        writes += width * height;
        vram.write_count += width * height;
        mark_bank_range(vram, destination, frame_bytes);
        if (tex.reads) {
            texture_reads += tex.reads;
            vram.read_count += tex.reads;
            vram.any_read = true;
            if (vram.activity.capacity) {
                vram.activity.read_bytes += 2 * tex.reads;
                vram.activity.read_end = (std::max)(vram.activity.read_end, uint64_t(tex.end));
            }
        }
        return true;
    }

private:
    static constexpr unsigned columns = width / tile_size, bin_count = columns * (height / tile_size);
    static constexpr uint16_t empty = 0xffff, cutout = 0xfffe;
    struct Point { int x, y; };
    struct Edge {
        int64_t dx, dy, origin, bias;
        void set(Point a, Point b) {
            dx = a.y - b.y;
            dy = b.x - a.x;
            origin = -dx * a.x - dy * a.y;
            bias = dx > 0 || (dx == 0 && dy > 0) ? 0 : 1;
        }
        int64_t at(int x, int y) const { return origin + dx * x + dy * y; }
    };
    struct Color {
        float a, r, g, b;
        static Color unpack(uint32_t c) {
            return {float(c >> 24), float((c >> 16) & 255), float((c >> 8) & 255), float(c & 255)};
        }
        Color operator+(Color q) const { return {a+q.a, r+q.r, g+q.g, b+q.b}; }
        Color operator*(float f) const { return {a*f, r*f, g*f, b*f}; }
        static Color mix(Color x, Color y, float t) { return x * (1 - t) + y * t; }
    };
    struct Weights { float a, b, c; };
    struct Tile {
        std::array<float, 1024> depth;
        std::array<uint16_t, 1024> owner, color;
        std::array<Weights, 1024> weights;
    };
    struct Attributes {
        float z, uz, vz;
        Color base, offset;
    };
    struct Surface {
        int x0, y0, x1, y1;
        Edge ea, eb, ec;
        float inverse_area;
        bool punch, equal, flat_depth, textured, gouraud, specular;
        unsigned address, tsp;
        int tw, th;
        bool rgb565;
        Attributes a, b, c;
    };
    std::vector<Surface> setup;
    std::vector<uint16_t> indices;

    template<class F>
    static void bins(const Surface &s, F fn) {
        for (int y = s.y0 / 32; y <= (s.y1 - 1) / 32; ++y)
            for (int x = s.x0 / 32; x <= (s.x1 - 1) / 32; ++x)
                fn(y * columns + x);
    }
    bool fail(const char *why) {
        error = why;
        return false;
    }
    static bool valid(const Vertex &v) {
        // Positive tests reject NaN and bound all fixed-point conversions,
        // edge products, reciprocal depths and perspective divisions.
        return std::abs(v.x) <= 8192 && std::abs(v.y) <= 8192 &&
               v.z >= 1.0e-12f && v.z <= 1.0e12f &&
               std::abs(v.u) <= 65536 && std::abs(v.v) <= 65536;
    }
    bool prepare(Surface &s, const Triangle &t, unsigned destination) {
        if ((t.pcw & ~0x048c000eu) != 0x80000000u) return fail("unsupported PVR2 polygon control");
        s.textured = t.pcw & 8;
        s.gouraud = t.pcw & 2;
        s.specular = t.pcw & 4;
        s.punch = t.pcw & 0x04000000;
        s.equal = (t.isp >> 29) == 6;
        if ((!s.equal && (t.isp >> 29) != 4) ||
            (t.isp & 0x1fffffffu) != (s.textured ? 0x02000000u : 0u))
            return fail("unsupported PVR2 ISP mode");
        // ONE/ZERO, no accumulation buffers, fog off. Mip bias has no
        // effect on the supported single-level textures.
        if ((t.tsp & ~0x001fafFFu) != 0x20800000u)
            return fail("unsupported PVR2 TSP mode");
        s.tsp = t.tsp;
        if (s.textured) {
            if ((t.tcw & ~0x080fffffu) != 0x04000000u)
                return fail("unsupported PVR2 texture format");
            s.address = (t.tcw & 0xfffff) * 8;
            s.rgb565 = t.tcw & 0x08000000;
            s.tw = 8 << ((t.tsp >> 3) & 7);
            s.th = 8 << (t.tsp & 7);
            unsigned end = s.address + 2 * s.tw * s.th;
            if (end > bank_bytes ||
                (s.address < destination + frame_bytes && end > destination))
                return fail("invalid or overlapping PVR2 texture range");
        } else if (t.tcw) return fail("unexpected PVR2 texture control");
        if (!valid(t.a) || !valid(t.b) || !valid(t.c)) return fail("invalid PVR2 vertex");
        auto point = [](const Vertex &v) {
            return Point{int(std::round(v.x * 16)), int(std::round(v.y * 16))};
        };
        Point a = point(t.a), b = point(t.b), c = point(t.c);
        s.ea.set(b,c);
        int64_t area = s.ea.at(a.x, a.y);
        if (!area) return true;
        if (area < 0) {
            s.ea.set(c,b); s.eb.set(a,c); s.ec.set(b,a);
            area = -area;
        } else {
            s.eb.set(c,a); s.ec.set(a,b);
        }
        s.inverse_area = 1.f / float(area);
        s.x0 = (std::max)(0, ((std::min)({a.x,b.x,c.x}) + 7) / 16);
        s.y0 = (std::max)(0, ((std::min)({a.y,b.y,c.y}) + 7) / 16);
        s.x1 = (std::min)(int(width), ((std::max)({a.x,b.x,c.x}) + 7) / 16);
        s.y1 = (std::min)(int(height), ((std::max)({a.y,b.y,c.y}) + 7) / 16);
        auto attributes = [&](const Vertex &v) {
            auto base = Color::unpack(v.argb);
            if (!(t.tsp & (1 << 20))) base.a = 255;
            return Attributes{v.z, v.u * v.z * s.tw, v.v * v.z * s.th,
                              base, Color::unpack(v.oargb)};
        };
        s.a = attributes(t.a);
        s.b = attributes(t.b);
        s.c = attributes(t.c);
        s.flat_depth = t.a.z == t.b.z && t.a.z == t.c.z;
        return true;
    }

    struct Sampler {
        const uint8_t *ram;
        uint64_t reads = 0;
        unsigned end = 0;
        static float five(unsigned v) {
            static constexpr auto levels = [] {
                std::array<float, 32> table{};
                for (unsigned i = 0; i < 32; ++i) table[i] = float((i << 3) | (i >> 2));
                return table;
            }();
            return levels[v & 31];
        }
        Color texel(const Surface &s, unsigned a) const {
            const unsigned c = ram[a] | (ram[a+1] << 8);
            if (s.rgb565) {
                unsigned g = (c >> 5) & 63;
                return {255, five(c >> 11), float((g << 2) | (g >> 4)), five(c)};
            }
            const float alpha = (c & 0x8000) || (s.tsp & (1 << 19)) ? 255.f : 0.f;
            return {alpha, five(c >> 10), five(c >> 5), five(c)};
        }
        static int axis(int p, int n, unsigned mode, unsigned bit) {
            if (mode & bit) return std::clamp(p, 0, n - 1);
            if ((mode & (bit << 2)) && (p & n)) p = ~p;
            return p & (n - 1);
        }
        Color sample(const Surface &s, float u, float v) {
            const bool linear = s.tsp & (1 << 13);
            if (linear) { u -= 0.5f; v -= 0.5f; }
            // Texture coordinates are bounded by valid() and the largest
            // texture side. Correct truncation for negative fractions only.
            auto floor_int = [](float f) { int i = int(f); return i - int(f < float(i)); };
            const int x = floor_int(u), y = floor_int(v);
            unsigned x0 = 2 * axis(x, s.tw, s.tsp, 1 << 16);
            unsigned y0 = s.address + 2 * s.tw * axis(y, s.th, s.tsp, 1 << 15);
            if (!linear) {
                ++reads;
                end = (std::max)(end, y0 + x0 + 2);
                return texel(s, y0 + x0);
            }
            unsigned x1 = 2 * axis(x+1, s.tw, s.tsp, 1 << 16);
            unsigned y1 = s.address + 2 * s.tw * axis(y+1, s.th, s.tsp, 1 << 15);
            // The four words form a Cartesian product, even across wraps.
            reads += 4;
            end = (std::max)(end, (std::max)(y0,y1) + (std::max)(x0,x1) + 2);
            Color a = texel(s,y0+x0), b = texel(s,y0+x1);
            Color c = texel(s,y1+x0), d = texel(s,y1+x1);
            return Color::mix(Color::mix(a,b,u-x), Color::mix(c,d,u-x), v-y);
        }
    };

    static bool shade(const Surface &s, Weights w, float z, Sampler &tex, uint16_t &word) {
        auto interpolate = [&](Color a, Color b, Color c) {
            return s.gouraud ? a * w.a + b * w.b + c * w.c : c;
        };
        Color col = interpolate(s.a.base, s.b.base, s.c.base);
        if (s.textured) {
            const float inv = 1.f / z;
            const float u = (s.a.uz*w.a + s.b.uz*w.b + s.c.uz*w.c) * inv;
            const float v = (s.a.vz*w.a + s.b.vz*w.b + s.c.vz*w.c) * inv;
            const Color t = tex.sample(s, u, v);
            switch ((s.tsp >> 6) & 3) {
            case 0: col = t; break;
            case 2: {
                const float alpha = col.a;
                col = Color::mix(col, t, t.a / 255.f);
                col.a = alpha;
                break;
            }
            default:
                col.a = (s.tsp & 128) ? t.a * col.a / 255.f : t.a;
                col.r *= t.r / 255.f;
                col.g *= t.g / 255.f;
                col.b *= t.b / 255.f;
                break;
            }
        }
        if (s.punch && col.a < 127.5f) return false;
        if (s.specular) col = col + interpolate(s.a.offset, s.b.offset, s.c.offset);
        auto byte = [](float v) { return (std::min)(255u, unsigned(v + .5f)); };
        word = uint16_t(((byte(col.r) >> 3) << 11) | ((byte(col.g) >> 2) << 5) | (byte(col.b) >> 3));
        return true;
    }

    void raster(Tile &tile, int tx, int ty, uint16_t index, Sampler &tex) {
        const auto &s = setup[index];
        const int x0 = (std::max)(s.x0, tx), x1 = (std::min)(s.x1, tx + 32);
        const int y0 = (std::max)(s.y0, ty), y1 = (std::min)(s.y1, ty + 32);
        for (int y = y0; y < y1; ++y) {
            int64_t a = s.ea.at(x0*16+8, y*16+8);
            int64_t b = s.eb.at(x0*16+8, y*16+8);
            int64_t c = s.ec.at(x0*16+8, y*16+8);
            unsigned k = unsigned((y - ty) * 32 + x0 - tx);
            for (int x = x0; x < x1; ++x, ++k, a += s.ea.dx*16, b += s.eb.dx*16, c += s.ec.dx*16) {
                if (a < s.ea.bias || b < s.eb.bias || c < s.ec.bias) continue;
                ++tested;
                Weights w{float(a)*s.inverse_area, float(b)*s.inverse_area, float(c)*s.inverse_area};
                const float z = s.flat_depth ? s.a.z : s.a.z*w.a + s.b.z*w.b + s.c.z*w.c;
                if (z < tile.depth[k] || (!s.equal && z == tile.depth[k])) continue;
                if (s.punch) {
                    if (!shade(s, w, z, tex, tile.color[k])) continue;
                    tile.owner[k] = cutout;
                } else {
                    tile.owner[k] = index;
                    tile.weights[k] = w;
                }
                tile.depth[k] = z;
            }
        }
    }
};

} // namespace boothush::board
