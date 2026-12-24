// The drawing layer that stands in for GDI when the board panel is captured on Linux.
#include "panel_gdi.h"

#include <cstdio>
#include <string>

#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition); return 1; } } while (0)

namespace {

struct Page {
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = nullptr;
    HGDIOBJ stock = nullptr;
    int width, height;
    Page(int w, int h) : width(w), height(h) {
        BITMAPINFO info{};
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h;
        info.bmiHeader.biBitCount = 32;
        void *bits = nullptr;
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        stock = SelectObject(dc, bitmap);
    }
    ~Page() {
        SelectObject(dc, stock);
        DeleteObject(bitmap);
        DeleteDC(dc);
    }
    uint32_t at(int x, int y) const { return bitmap->pixels[size_t(y) * width + x]; }
    void clear() { std::fill(bitmap->pixels.begin(), bitmap->pixels.end(), 0); }
    // Smallest box around everything that was drawn, and the sum of the blue channel.
    RECT ink() const {
        RECT r{width, height, 0, 0};
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
                if (at(x, y)) r = {std::min(r.left, x), std::min(r.top, y), std::max(r.right, x + 1), std::max(r.bottom, y + 1)};
        return r;
    }
    double sum() const {
        double total = 0;
        for (uint32_t p : bitmap->pixels) total += (p & 255) / 255.;
        return total;
    }
};

HFONT font(int pixels, int weight, const wchar_t *face = L"Segoe UI") {
    return CreateFontW(-pixels, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, face);
}
void write(HDC dc, const std::wstring &s, RECT box, UINT align = DT_LEFT) {
    DrawTextW(dc, s.data(), int(s.size()), &box, align | DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
}

} // namespace

int main() {
    static_assert(sizeof(BITMAPFILEHEADER) == 14 && sizeof(BITMAPINFOHEADER) == 40);
    CHECK(MulDiv(7, 480, 640) == 5 && MulDiv(-7, 480, 640) == -5 && MulDiv(3, 1, 2) == 2);
    CHECK(GetRValue(RGB(1, 2, 3)) == 1 && GetGValue(RGB(1, 2, 3)) == 2 && GetBValue(RGB(1, 2, 3)) == 3);

    // One, two, three and four byte letters, then a broken sequence and a lone continuation byte.
    const std::string bytes = "A\xc3\xa9\xe2\x82\xac\xf0\x9f\x9a\x97" "\xe2\x82" "B" "\x80";
    wchar_t wide[16];
    CHECK(MultiByteToWideChar(CP_UTF8, 0, bytes.data(), int(bytes.size()), wide, 16) == 7);
    CHECK(wide[0] == L'A' && wide[1] == 0xe9 && wide[2] == 0x20ac && wide[3] == 0x1f697);
    CHECK(wide[4] == 0xfffd && wide[5] == L'B' && wide[6] == 0xfffd);
    CHECK(MultiByteToWideChar(CP_UTF8, 0, bytes.data(), int(bytes.size()), wide, 2) == 2);

    // Boxes move with the viewport, stay inside the clip and take the color of the context.
    Page page(100, 60);
    CHECK(page.stock && !page.sum());
    const int outer = SaveDC(page.dc);
    SetViewportOrgEx(page.dc, 20, 10, nullptr);
    IntersectClipRect(page.dc, 0, 0, 30, 20);
    SetDCBrushColor(page.dc, RGB(0x12, 0x34, 0x56));
    RECT box{-5, 4, 90, 9};
    FillRect(page.dc, &box, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    RECT ink = page.ink();
    CHECK(ink.left == 20 && ink.top == 14 && ink.right == 50 && ink.bottom == 19);
    CHECK(page.at(20, 14) == 0x123456 && page.at(49, 18) == 0x123456);
    CHECK(RestoreDC(page.dc, outer) && !RestoreDC(page.dc, outer));
    box = {0, 0, 1, 1};
    FillRect(page.dc, &box, nullptr);
    CHECK(page.at(0, 0) == 0xffffff);

    // At 20 pixels per em an H fits the grid exactly. Its ink must equal the area of its outline,
    // and its capitals stand in the middle of the box.
    page.clear();
    HFONT bold = font(20, FW_BOLD);
    CHECK(!SelectObject(page.dc, bold));
    SetTextColor(page.dc, RGB(255, 255, 255));
    write(page.dc, L"H", {10, 10, 90, 50});
    ink = page.ink();
    CHECK(ink.top == 23 && ink.bottom == 37 && ink.left >= 10 && ink.right <= 30);
    const auto *h = boothush::gdi::bold.letters + ('H' - 0x20);
    const int16_t *points = boothush::gdi::bold.points + h->start;
    const int count = *points++;
    double area = 0;
    for (int i = 0; i < count; ++i) {
        const int16_t *a = points + 2 * i, *b = points + 2 * ((i + 1) % count);
        CHECK(a[0] & 1); // straight lines only
        area += (a[0] >> 1) * double(b[1]) - (b[0] >> 1) * double(a[1]);
    }
    area = std::abs(area) / 2 * .02 * .02;
    CHECK(std::abs(page.sum() - area) < area * .01);

    // The hole of an O stays open and the letter closes on every side.
    page.clear();
    write(page.dc, L"O", {10, 10, 90, 50});
    ink = page.ink();
    CHECK(!page.at((ink.left + ink.right) / 2, 30));
    CHECK(page.at(ink.left + 1, 30) && page.at(ink.right - 2, 30) && page.at((ink.left + ink.right) / 2, 23));

    // Alignment, and the exact color where a letter covers a pixel completely.
    SetTextColor(page.dc, RGB(10, 200, 30));
    SIZE size{};
    CHECK(GetTextExtentPoint32W(page.dc, L"HH", 2, &size) && size.cx > 20 && size.cx < 60);
    page.clear();
    write(page.dc, L"HH", {10, 10, 90, 50}, DT_RIGHT);
    ink = page.ink();
    CHECK(ink.right <= 90 && ink.right >= 87 && ink.left > 50);
    page.clear();
    write(page.dc, L"HH", {10, 10, 90, 50}, DT_CENTER);
    ink = page.ink();
    CHECK(std::abs((ink.left - 10) - (90 - ink.right)) <= 1);
    CHECK(std::count(page.bitmap->pixels.begin(), page.bitmap->pixels.end(), 0x0ac81eu) > 40);

    // A long line ends with three dots and never leaves its box.
    page.clear();
    write(page.dc, L"HHHHHHHHHHHH", {10, 10, 90, 50});
    ink = page.ink();
    CHECK(ink.left >= 10 && ink.right <= 90 && ink.right > 80);
    for (int y = 0; y < 34; ++y) CHECK(!page.at(ink.right - 2, y)); // the last dot has nothing above it

    // Figures of the narrow face advance alike. An unknown letter leaves an empty box.
    HFONT mono = font(20, FW_NORMAL, L"Consolas");
    CHECK(SelectObject(page.dc, mono) == bold);
    SIZE one{}, eight{};
    GetTextExtentPoint32W(page.dc, L"1111", 4, &one);
    GetTextExtentPoint32W(page.dc, L"8888", 4, &eight);
    CHECK(one.cx == eight.cx && one.cx == 44);
    page.clear();
    write(page.dc, L"\u00e9", {10, 10, 90, 50});
    CHECK(page.sum() > 0 && !page.at(16, 30));

    // Pictures take the nearest source pixel, ties to the right and below.
    const uint32_t source[4] = {1, 2, 3, 4};
    page.clear();
    StretchDIBits(page.dc, 1, 1, 7, 3, 0, 0, 2, 2, source, nullptr, DIB_RGB_COLORS, SRCCOPY);
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 7; ++x)
            CHECK(page.at(1 + x, 1 + y) == source[(2 * y + 1) * 2 / 6 * 2 + (2 * x + 1) * 2 / 14]);
    PatBlt(page.dc, 0, 0, 100, 60, BLACKNESS);
    CHECK(!page.sum());
    DeleteObject(mono);
    DeleteObject(bold);
    std::puts("panel drawing: ok");
    return 0;
}
