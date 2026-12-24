// SPDX-License-Identifier: GPL-3.0-or-later
// The part of GDI that the board dashboard draws with, for hosts without GDI.
// It covers solid boxes, one line of text and pictures on a 32-bit bitmap in memory,
// so --dashboard-bmp and --dashboard-frames need neither a display nor an installed
// font. Windows never includes this file. Its panels come from GDI itself.
//
// Letters are the outlines in panel_font.inl, filled with their exact share of each
// pixel. Equal activity therefore gives equal images on every host.
#pragma once

#include "windows.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <utility>
#include <vector>

extern "C" wchar_t *boothush_shim_from_utf8(const char *text);

namespace boothush::gdi {

struct Letter { int advance; int start; };
struct Face { int x_height, capital; const Letter *letters; const int16_t *points; };
#include "panel_font.inl"

struct Object { virtual ~Object() = default; };
struct Brush : Object {};
struct Font : Object {
    const Face *face = nullptr;
    int size = 0; // pixels per em
};
struct Bitmap : Object {
    int width = 1, height = 1;
    std::vector<uint32_t> pixels{0}; // 0x00RRGGBB from the top left
};

} // namespace boothush::gdi

using UINT = unsigned int;
using COLORREF = uint32_t; // 0x00BBGGRR
struct RECT { LONG left, top, right, bottom; };
struct SIZE { LONG cx, cy; };
struct BITMAPINFOHEADER {
    DWORD biSize;
    LONG biWidth, biHeight;
    WORD biPlanes, biBitCount;
    DWORD biCompression, biSizeImage;
    LONG biXPelsPerMeter, biYPelsPerMeter;
    DWORD biClrUsed, biClrImportant;
};
struct BITMAPINFO { BITMAPINFOHEADER bmiHeader; DWORD bmiColors[1]; };
#pragma pack(push, 2)
struct BITMAPFILEHEADER { WORD bfType; DWORD bfSize; WORD bfReserved1, bfReserved2; DWORD bfOffBits; };
#pragma pack(pop)

namespace boothush::gdi {

struct State {
    Font *font = nullptr;
    int left = 0, top = 0;     // origin of the viewport
    RECT clip{0, 0, 1, 1};     // in pixels of the bitmap
    COLORREF text = 0, brush = 0xffffff;
};
struct Context : State {
    Bitmap stock; // what a new memory context holds until a bitmap is selected
    Bitmap *bitmap = &stock;
    std::vector<State> saved;
};

} // namespace boothush::gdi

using HGDIOBJ = boothush::gdi::Object *;
using HBITMAP = boothush::gdi::Bitmap *;
using HBRUSH = boothush::gdi::Brush *;
using HFONT = boothush::gdi::Font *;
using HDC = boothush::gdi::Context *;

inline constexpr DWORD BI_RGB = 0;
inline constexpr UINT DIB_RGB_COLORS = 0;
inline constexpr DWORD SRCCOPY = 0x00cc0020, BLACKNESS = 0x00000042;
inline constexpr int COLORONCOLOR = 3, TRANSPARENT = 1, DC_BRUSH = 18;
inline constexpr int FW_NORMAL = 400, FW_SEMIBOLD = 600, FW_BOLD = 700;
inline constexpr DWORD DEFAULT_CHARSET = 1, OUT_DEFAULT_PRECIS = 0, CLIP_DEFAULT_PRECIS = 0,
                       ANTIALIASED_QUALITY = 4, DEFAULT_PITCH = 0;
inline constexpr UINT DT_LEFT = 0, DT_CENTER = 1, DT_RIGHT = 2, DT_VCENTER = 4, DT_SINGLELINE = 0x20,
                      DT_NOPREFIX = 0x800, DT_END_ELLIPSIS = 0x8000;
inline constexpr UINT CP_UTF8 = 65001;

constexpr COLORREF RGB(int r, int g, int b) { return COLORREF(r) | COLORREF(g) << 8 | COLORREF(b) << 16; }
constexpr int GetRValue(COLORREF c) { return int(c & 255); }
constexpr int GetGValue(COLORREF c) { return int(c >> 8 & 255); }
constexpr int GetBValue(COLORREF c) { return int(c >> 16 & 255); }

inline int MulDiv(int number, int numerator, int denominator) {
    const int64_t product = int64_t(number) * numerator, half = denominator / 2;
    return int((product < 0 ? product - half : product + half) / denominator);
}

inline int MultiByteToWideChar(UINT, DWORD, const char *text, int bytes, wchar_t *out, int capacity) {
    int count = 0;
    for (int i = 0; i < bytes && count < capacity;) {
        uint32_t code = uint8_t(text[i++]);
        const int extra = code < 0xc0 ? 0 : code < 0xe0 ? 1 : code < 0xf0 ? 2 : 3;
        if (extra) code &= 63u >> extra;
        else if (code >= 0x80) code = 0xfffd; // a continuation byte on its own
        for (int k = 0; k < extra; ++k) {
            if (i >= bytes || (uint8_t(text[i]) & 0xc0) != 0x80) { code = 0xfffd; break; }
            code = code << 6 | (uint8_t(text[i++]) & 63u);
        }
        out[count++] = wchar_t(code);
    }
    return count;
}

inline HANDLE CreateFileA(const char *path, DWORD access, DWORD share, void *security, DWORD disposition,
                          DWORD flags, HANDLE model) {
    wchar_t *wide = boothush_shim_from_utf8(path);
    if (!wide) return INVALID_HANDLE_VALUE;
    HANDLE file = CreateFileW(wide, access, share, security, disposition, flags, model);
    std::free(wide);
    return file;
}

// Contexts and objects
inline HDC CreateCompatibleDC(HDC) { return new boothush::gdi::Context; }
inline BOOL DeleteDC(HDC dc) { delete dc; return TRUE; }
inline BOOL DeleteObject(HGDIOBJ object) { delete object; return TRUE; }
inline BOOL GdiFlush() { return TRUE; } // every call draws at once

inline HGDIOBJ GetStockObject(int) {
    static boothush::gdi::Brush brush; // DC_BRUSH: the color lies in the context
    return &brush;
}
inline HGDIOBJ SelectObject(HDC dc, HGDIOBJ object) {
    if (auto *font = dynamic_cast<HFONT>(object)) return std::exchange(dc->font, font);
    if (auto *bitmap = dynamic_cast<HBITMAP>(object)) {
        dc->clip = {0, 0, bitmap->width, bitmap->height};
        return std::exchange(dc->bitmap, bitmap);
    }
    return nullptr;
}
inline HBITMAP CreateDIBSection(HDC, const BITMAPINFO *info, UINT, void **bits, HANDLE, DWORD) {
    const auto &h = info->bmiHeader;
    if (h.biWidth <= 0 || h.biHeight >= 0 || h.biBitCount != 32 || h.biCompression != BI_RGB) return nullptr;
    auto *bitmap = new boothush::gdi::Bitmap;
    bitmap->width = h.biWidth;
    bitmap->height = -h.biHeight;
    bitmap->pixels.assign(size_t(bitmap->width) * bitmap->height, 0);
    *bits = bitmap->pixels.data();
    return bitmap;
}
inline HFONT CreateFontW(int height, int, int, int, int weight, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD,
                         DWORD, DWORD, const wchar_t *name) {
    auto *font = new boothush::gdi::Font;
    font->size = std::abs(height);
    font->face = std::wstring_view(name) == L"Consolas" ? &boothush::gdi::mono :
                 weight >= FW_BOLD ? &boothush::gdi::bold : &boothush::gdi::semibold;
    return font;
}

inline int SaveDC(HDC dc) {
    dc->saved.push_back(*dc);
    return int(dc->saved.size());
}
inline BOOL RestoreDC(HDC dc, int level) {
    if (level < 1 || size_t(level) > dc->saved.size()) return FALSE;
    static_cast<boothush::gdi::State &>(*dc) = dc->saved[level - 1];
    dc->saved.resize(level - 1);
    return TRUE;
}
inline BOOL SetViewportOrgEx(HDC dc, int x, int y, void *) { dc->left = x; dc->top = y; return TRUE; }
inline int IntersectClipRect(HDC dc, int left, int top, int right, int bottom) {
    auto &c = dc->clip;
    c = {std::max(c.left, dc->left + left), std::max(c.top, dc->top + top),
         std::min(c.right, dc->left + right), std::min(c.bottom, dc->top + bottom)};
    return c.left < c.right && c.top < c.bottom ? 2 : 1; // SIMPLEREGION or NULLREGION
}
inline int SetBkMode(HDC, int) { return TRANSPARENT; } // text never fills its background here
inline int SetStretchBltMode(HDC, int) { return COLORONCOLOR; }
inline COLORREF SetTextColor(HDC dc, COLORREF color) { return std::exchange(dc->text, color); }
inline COLORREF SetDCBrushColor(HDC dc, COLORREF color) { return std::exchange(dc->brush, color); }

// Drawing
namespace boothush::gdi {

inline RECT visible(HDC dc, const RECT &r) {
    return {std::max(dc->clip.left, dc->left + r.left), std::max(dc->clip.top, dc->top + r.top),
            std::min(dc->clip.right, dc->left + r.right), std::min(dc->clip.bottom, dc->top + r.bottom)};
}
inline void fill(HDC dc, const RECT &r, COLORREF color) {
    const RECT v = visible(dc, r);
    const uint32_t pixel = uint32_t(GetRValue(color)) << 16 | uint32_t(GetGValue(color)) << 8 | GetBValue(color);
    if (v.left < v.right)
        for (int y = v.top; y < v.bottom; ++y)
            std::fill_n(dc->bitmap->pixels.data() + size_t(y) * dc->bitmap->width + v.left, v.right - v.left, pixel);
}

inline const Letter *letter(const Face &face, wchar_t c) {
    return c >= 0x20 && c <= 0x7e ? face.letters + (c - 0x20) : nullptr;
}
// A letter outside the table is drawn as an empty box, 600 units wide.
inline double advance(const Font &font, wchar_t c) {
    const auto *l = letter(*font.face, c);
    return (l ? l->advance : 600) * font.size / 1000.;
}
inline double measure(const Font &font, const wchar_t *text, int count) {
    double width = 0;
    for (int i = 0; i < count; ++i) width += advance(font, text[i]);
    return width;
}

// Signed area to the right of every edge. The running sum of a row is the coverage.
class Coverage {
    int width_, height_;
    std::vector<float> area_;

public:
    Coverage(int width, int height) : width_(width), height_(height), area_(size_t(width + 1) * height) {}
    int width() const { return width_; }
    int height() const { return height_; }
    const float *row(int y) const { return area_.data() + size_t(y) * (width_ + 1); }

    void line(double x0, double y0, double x1, double y1) {
        if (y0 == y1) return;
        const double sign = y0 < y1 ? 1 : -1;
        if (sign < 0) { std::swap(x0, x1); std::swap(y0, y1); }
        const double slope = (x1 - x0) / (y1 - y0);
        const int last = std::min(height_, int(std::ceil(y1)));
        for (int y = std::max(0, int(std::floor(y0))); y < last; ++y) {
            const double top = std::max(y0, double(y)), bottom = std::min(y1, double(y + 1));
            const double a = x0 + (top - y0) * slope, b = x0 + (bottom - y0) * slope;
            span(area_.data() + size_t(y) * (width_ + 1), std::clamp(std::min(a, b), 0., double(width_)),
                 std::clamp(std::max(a, b), 0., double(width_)), sign * (bottom - top));
        }
    }

private:
    // Spread one row's share of an edge over the pixels between left and right.
    void span(float *row, double left, double right, double rise) const {
        const int first = std::min(width_ - 1, int(left));
        const int last = std::min(width_ - 1, int(right));
        if (first == last) {
            const double inside = 1 - ((left + right) / 2 - first);
            row[first] += float(rise * inside);
            row[first + 1] += float(rise * (1 - inside));
            return;
        }
        double before = 0; // share of the previous pixel that lies to the right of the edge
        for (int x = first; x <= last; ++x) {
            const double start = std::max(left, double(x)), end = std::min(right, double(x + 1));
            // The edge has passed below this pixel's left side, then crosses the pixel itself.
            const double passed = (start - left) / (right - left), crossed = (end - start) / (right - left);
            const double covered = passed + crossed * (x + 1 - (start + end) / 2);
            row[x] += float(rise * (covered - before));
            before = covered;
        }
        row[last + 1] += float(rise * (1 - before));
    }
};

// Keep the height of capitals and small letters on whole pixels, so that their edges stay sharp.
struct Fit {
    double scale, small, capital, x_height, height;
    explicit Fit(const Font &font)
        : scale(font.size / 1000.), small(font.face->x_height), capital(font.face->capital),
          x_height(std::round(small * scale)), height(std::round(capital * scale)) {}
    double operator()(double y) const {
        return y <= 0 ? y * scale : y <= small ? y * x_height / small :
               y <= capital ? x_height + (y - small) * (height - x_height) / (capital - small) :
               height + (y - capital) * scale;
    }
};

inline void trace(Coverage &out, const Font &font, const Fit &fit, wchar_t c, double left, double baseline) {
    static constexpr int16_t box[] = {4, 161, 0, 1041, 0, 1041, 700, 161, 700,
                                      4, 281, 60, 281, 640, 921, 640, 921, 60};
    const auto *l = letter(*font.face, c);
    const int16_t *points = l ? font.face->points + l->start : box;
    const int16_t *end = l ? font.face->points + l[1].start : box + std::size(box);
    struct Point { double x, y; bool on; };
    while (points < end) {
        const int count = *points++;
        auto at = [&](int i) {
            const int16_t *p = points + i % count * 2;
            return Point{left + (p[0] >> 1) * fit.scale, baseline - fit(p[1]), (p[0] & 1) != 0};
        };
        auto middle = [](const Point &a, const Point &b) { return Point{(a.x + b.x) / 2, (a.y + b.y) / 2, true}; };
        // Two control points in a row share a point on the curve halfway between them.
        const Point first = at(0), final = at(count - 1);
        Point pen = first.on ? first : final.on ? final : middle(final, first);
        for (int i = first.on ? 1 : 0, n = 0; n < count; ++i, ++n) {
            const Point p = at(i);
            if (p.on) {
                out.line(pen.x, pen.y, p.x, p.y);
                pen = p;
                continue;
            }
            const Point next = at(i + 1), stop = next.on ? next : middle(p, next), start = pen;
            constexpr int steps = 6;
            for (int k = 1; k <= steps; ++k) {
                const double t = double(k) / steps, u = 1 - t;
                const Point q{u * u * start.x + 2 * u * t * p.x + t * t * stop.x,
                              u * u * start.y + 2 * u * t * p.y + t * t * stop.y, true};
                out.line(pen.x, pen.y, q.x, q.y);
                pen = q;
            }
        }
        points += count * 2;
    }
}

} // namespace boothush::gdi

inline BOOL PatBlt(HDC dc, int x, int y, int width, int height, DWORD) { // BLACKNESS only
    boothush::gdi::fill(dc, {x, y, x + width, y + height}, 0);
    return TRUE;
}
inline int FillRect(HDC dc, const RECT *r, HBRUSH) {
    boothush::gdi::fill(dc, *r, dc->brush);
    return 1;
}

// COLORONCOLOR: each pixel of the target takes the nearest pixel of the source.
inline int StretchDIBits(HDC dc, int x, int y, int width, int height, int, int, int source_width,
                         int source_height, const void *bits, const BITMAPINFO *, UINT, DWORD) {
    const RECT v = boothush::gdi::visible(dc, {x, y, x + width, y + height});
    const auto *source = static_cast<const uint32_t *>(bits);
    for (int py = v.top; py < v.bottom; ++py) {
        const auto *from = source + (2 * int64_t(py - dc->top - y) + 1) * source_height / (2 * height) * source_width;
        auto *to = dc->bitmap->pixels.data() + size_t(py) * dc->bitmap->width;
        for (int px = v.left; px < v.right; ++px)
            to[px] = from[(2 * int64_t(px - dc->left - x) + 1) * source_width / (2 * width)] & 0xffffff;
    }
    return source_height;
}

inline BOOL GetTextExtentPoint32W(HDC dc, const wchar_t *text, int count, SIZE *size) {
    if (!dc->font) return FALSE;
    *size = {LONG(std::ceil(boothush::gdi::measure(*dc->font, text, count))), dc->font->size};
    return TRUE;
}

// One line, with its capitals centered between the top and the bottom of the box.
inline int DrawTextW(HDC dc, const wchar_t *text, int count, RECT *box, UINT format) {
    using namespace boothush::gdi;
    if (!dc->font || count <= 0) return 0;
    const Font &font = *dc->font;
    const Fit fit(font);
    const double room = box->right - box->left;
    std::vector<wchar_t> line(text, text + count);
    double width = measure(font, text, count);
    if ((format & DT_END_ELLIPSIS) && width > room) {
        const double dots = 3 * advance(font, L'.');
        while (!line.empty() && width + dots > room) {
            width -= advance(font, line.back());
            line.pop_back();
        }
        line.insert(line.end(), 3, L'.');
        width += dots;
    }
    const double left = format & DT_RIGHT ? box->right - width : format & DT_CENTER ? box->left + (room - width) / 2 :
                                                                                       double(box->left);
    const int baseline = int(std::floor((box->top + box->bottom + fit.height) / 2.));

    // Fill the whole line at once, with a margin for strokes beyond their advance.
    const int x0 = int(std::floor(left)) - font.size, y0 = baseline - font.size * 5 / 4;
    Coverage area(int(std::ceil(width)) + 2 * font.size + 2, font.size * 7 / 4);
    double pen = left - x0;
    for (wchar_t c : line) {
        trace(area, font, fit, c, pen, baseline - y0);
        pen += advance(font, c);
    }
    const RECT v = visible(dc, {std::max<LONG>(box->left, x0), std::max<LONG>(box->top, y0),
                                std::min<LONG>(box->right, x0 + area.width()),
                                std::min<LONG>(box->bottom, y0 + area.height())});
    const int ink[3] = {GetBValue(dc->text), GetGValue(dc->text), GetRValue(dc->text)};
    for (int y = v.top; y < v.bottom; ++y) {
        const float *row = area.row(y - dc->top - y0);
        auto *to = dc->bitmap->pixels.data() + size_t(y) * dc->bitmap->width;
        double sum = 0;
        int x = dc->left + x0;
        for (; x < v.left; ++x) sum += row[x - dc->left - x0];
        for (; x < v.right; ++x) {
            sum += row[x - dc->left - x0];
            const int share = int(std::min(1., std::abs(sum)) * 256 + .5);
            if (!share) continue;
            uint32_t pixel = 0;
            for (int channel = 0; channel < 3; ++channel) {
                const int under = int(to[x] >> (8 * channel) & 255);
                pixel |= uint32_t(under + ((ink[channel] - under) * share + 128) / 256) << (8 * channel);
            }
            to[x] = pixel;
        }
    }
    return font.size;
}
