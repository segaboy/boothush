#pragma once

#include <cstdint>
#include <string>
#include <vector>

#ifdef _WIN32
#pragma push_macro("WIN32_LEAN_AND_MEAN")
#pragma push_macro("NOMINMAX")
#pragma push_macro("min")
#pragma push_macro("max")
#pragma push_macro("near")
#pragma push_macro("far")
#pragma push_macro("small")
#pragma push_macro("interface")
#pragma push_macro("ERROR")
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#pragma pop_macro("ERROR")
#pragma pop_macro("interface")
#pragma pop_macro("small")
#pragma pop_macro("far")
#pragma pop_macro("near")
#pragma pop_macro("max")
#pragma pop_macro("min")
#pragma pop_macro("NOMINMAX")
#pragma pop_macro("WIN32_LEAN_AND_MEAN")
#endif

namespace boothush::board {

#if defined(_WIN32) && defined(BOOTHUSH_BOARD_WINDOW_TEST)
// Only the separate hidden test CLI provides this event source.
void hidden_play_input(HWND hwnd, unsigned frame, bool jump_enabled);
#endif

// Optional owner-thread display. Only focused window messages feed the guest.
class BoardPlayWindow {
public:
    BoardPlayWindow() = default;
    BoardPlayWindow(const BoardPlayWindow &) = delete;
    BoardPlayWindow &operator=(const BoardPlayWindow &) = delete;

#ifdef _WIN32
    ~BoardPlayWindow() { if (hwnd_) DestroyWindow(hwnd_); }

    bool open(std::string &error, uint32_t play_mask = 511, [[maybe_unused]] bool double_rate = false)
    {
        if (hwnd_) return true;
        play_mask_ = play_mask;
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"BootHushBoardPlayWindow";
        wc.lpfnWndProc = dispatch;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            error = "Could not register the board window, Win32 error " + std::to_string(GetLastError());
            return false;
        }

        constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        RECT area{};
        if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0)) {
            area = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        }
        int w = 0, h = 0;
        for (int scale = 4; scale > 0; --scale) {
            RECT rect{0, 0, 320 * scale, 240 * scale};
            if (!AdjustWindowRectEx(&rect, style, FALSE, 0)) {
                error = "Could not size the board window, Win32 error " + std::to_string(GetLastError());
                return false;
            }
            w = rect.right - rect.left;
            h = rect.bottom - rect.top;
            if (w <= area.right - area.left && h <= area.bottom - area.top) break;
        }
        std::wstring title = L"BootHush | Click to focus | W/S or Up/Down move | A/D strafe | "
                             L"Left/Right or drag turn | Space use | F/LCtrl fire | ";
        if (play_mask_ & 512u) title += L"J jump | ";
        title += L"R restart | Esc quit";
        if (!CreateWindowExW(0, wc.lpszClassName, title.c_str(), style,
                             area.left + (area.right - area.left - w) / 2,
                             area.top + (area.bottom - area.top - h) / 2,
                             w, h, nullptr, nullptr, wc.hInstance, this)) {
            error = "Could not create the board window, Win32 error " + std::to_string(GetLastError());
            return false;
        }
#ifdef BOOTHUSH_BOARD_WINDOW_TEST
        double_rate_ = double_rate;
        hidden_play_input(hwnd_, 0, (play_mask_ & 512u) != 0);
#else
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
#endif
        return true;
    }

    bool pump()
    {
        for (int i = 0; hwnd_ && i < 128; ++i) {
            MSG msg{};
            if (!PeekMessageW(&msg, hwnd_, 0, 0, PM_REMOVE)) break;
            if (msg.message == WM_QUIT) {
                PostQuitMessage(static_cast<int>(msg.wParam));
                return false;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return hwnd_ != nullptr;
    }

    uint32_t keys(bool m68k = false)
    {
        // A tap survives until each master samples its own input port.
        // Neither reader can clear an edge intended for the other.
        auto &pending = m68k ? m68k_taps_ : taps_;
        const uint32_t k = held_ | pending;
        pending = 0;
        // Keep physical aliases distinct so releasing W cannot release Up.
        return (k & play_mask_) | ((k >> 10) & 3u) | ((k & 4096u) ? 128u : 0u) | turn_;
    }

    void present(const std::vector<uint8_t> &rgb, int width, int height)
    {
        if (!hwnd_ || width <= 0 || height <= 0 ||
            static_cast<uint64_t>(width) * height * 3 != rgb.size()) return;
        pixels_.resize(rgb.size() / 3);
        for (size_t i = 0; i < pixels_.size(); ++i) {
            pixels_[i] = (uint32_t(rgb[3*i]) << 16) | (uint32_t(rgb[3*i+1]) << 8) | rgb[3*i+2];
        }
        width_ = width;
        height_ = height;
        InvalidateRect(hwnd_, nullptr, FALSE);
        UpdateWindow(hwnd_);
#ifdef BOOTHUSH_BOARD_WINDOW_TEST
        // The 30 Hz renderer publishes two frames per 15 Hz input poll.
        // Deliver the same script at publications 1, 3, 5 ... including spawn.
        ++presented_;
        if (!double_rate_ || (presented_ & 1u)) {
            const unsigned frame = double_rate_ ? presented_ / 2 + 1 : presented_;
            hidden_play_input(hwnd_, frame, (play_mask_ & 512u) != 0);
        }
#endif
    }

private:
    HWND hwnd_ = nullptr;
#ifdef BOOTHUSH_BOARD_WINDOW_TEST
    unsigned presented_ = 0;
    bool double_rate_ = false;
    bool test_focus_ = false;
    bool focused() const { return test_focus_; }
#else
    bool focused() const { return GetFocus() == hwnd_; }
#endif
    std::vector<uint32_t> pixels_;
    int width_ = 0, height_ = 0;
    uint32_t held_ = 0, taps_ = 0, m68k_taps_ = 0, turn_ = 0;
    uint32_t play_mask_ = 511;
    int drag_x_ = 0;
    bool dragging_ = false;

    static uint32_t binding(WPARAM key, LPARAM flags)
    {
        switch (key) {
        case 'W': return 1;
        case 'S': return 2;
        case 'A': return 4;
        case 'D': return 8;
        case VK_LEFT: return 16;
        case VK_RIGHT: return 32;
        case VK_SPACE: return 64;
        case 'F': return 128;
        case 'R': return 256;
        case 'J': return 512;
        case VK_UP: return 1024;
        case VK_DOWN: return 2048;
        case VK_LCONTROL: return 4096;
        case VK_CONTROL: return (flags & (1L << 24)) ? 0 : 4096;
        default: return 0;
        }
    }

    void clear_input()
    {
        held_ = taps_ = m68k_taps_ = turn_ = 0;
        dragging_ = false;
    }

    void paint()
    {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd_, &ps);
        RECT client{};
        GetClientRect(hwnd_, &client);
        int scale = 4;
        while (scale > 1 && (width_ > client.right / scale || height_ > client.bottom / scale)) --scale;
        const int w = width_ * scale, h = height_ * scale;
        if (w != client.right || h != client.bottom) {
            PatBlt(dc, 0, 0, client.right, client.bottom, BLACKNESS);
        }
        if (!pixels_.empty()) {
            BITMAPINFO dib{};
            dib.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            dib.bmiHeader.biWidth = width_;
            dib.bmiHeader.biHeight = -height_;
            dib.bmiHeader.biPlanes = 1;
            dib.bmiHeader.biBitCount = 32;
            dib.bmiHeader.biCompression = BI_RGB;
            SetStretchBltMode(dc, COLORONCOLOR);
            StretchDIBits(dc, (client.right - w) / 2, (client.bottom - h) / 2, w, h,
                          0, 0, width_, height_, pixels_.data(), &dib, DIB_RGB_COLORS, SRCCOPY);
        }
        EndPaint(hwnd_, &ps);
    }

    static LRESULT CALLBACK dispatch(HWND hwnd, UINT message, WPARAM key, LPARAM data)
    {
        auto *self = reinterpret_cast<BoardPlayWindow *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<BoardPlayWindow *>(reinterpret_cast<CREATESTRUCTW *>(data)->lpCreateParams);
            self->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(hwnd, message, key, data);
        switch (message) {
        case WM_MOUSEACTIVATE:
            if (LOWORD(data) == HTCLIENT && !self->focused()) return MA_ACTIVATEANDEAT;
            break;
        case WM_KEYDOWN:
            if (self->focused() && !(data & (1L << 30))) {
                if (key == VK_ESCAPE) {
                    DestroyWindow(hwnd);
                    return 0;
                }
                const uint32_t bit = binding(key, data);
                self->held_ |= bit;
                self->taps_ |= bit;
                self->m68k_taps_ |= bit;
            }
            return 0;
        case WM_SYSKEYUP:
        case WM_KEYUP:
            self->held_ &= ~binding(key, data);
            break;
        case WM_LBUTTONDOWN:
            if (self->focused()) {
                TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
                self->dragging_ = TrackMouseEvent(&tracking) != FALSE;
                self->drag_x_ = static_cast<short>(LOWORD(data));
                self->turn_ = 0;
            }
            return 0;
        case WM_MOUSEMOVE:
            if (self->dragging_ && (key & MK_LBUTTON)) {
                const int dx = static_cast<short>(LOWORD(data)) - self->drag_x_;
                self->turn_ = dx < -8 ? 16u : dx > 8 ? 32u : 0u;
                return 0;
            }
            [[fallthrough]];
        case WM_MOUSELEAVE:
        case WM_LBUTTONUP:
            self->dragging_ = false;
            self->turn_ = 0;
            return 0;
#ifdef BOOTHUSH_BOARD_WINDOW_TEST
        case WM_SETFOCUS:
            self->test_focus_ = true;
            return 0;
        case WM_KILLFOCUS:
            self->test_focus_ = false;
            self->clear_input();
            return 0;
#else
        case WM_KILLFOCUS:
#endif
        case WM_CANCELMODE:
            self->clear_input();
            break;
        case WM_ACTIVATE:
            if (LOWORD(key) == WA_INACTIVE) self->clear_input();
            break;
        case WM_SIZE:
            if (key == SIZE_MINIMIZED) self->clear_input();
            break;
        case WM_SYSCOMMAND:
            // Keep the guest clock out of modal move, resize and menu loops.
            switch (key & 0xfff0) {
            case SC_MOVE: case SC_SIZE: case SC_MAXIMIZE: case SC_MOUSEMENU: case SC_KEYMENU:
                return 0;
            }
            break;
        case WM_CONTEXTMENU: return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT:
            self->paint();
            return 0;
        case WM_NCDESTROY:
            self->clear_input();
            self->hwnd_ = nullptr;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            break;
        }
        return DefWindowProcW(hwnd, message, key, data);
    }
#else
    bool open(std::string &error, uint32_t = 511, bool = false)
    {
        error = "The custom board play window requires Windows";
        return false;
    }
    bool pump() { return false; }
    uint32_t keys(bool = false) const { return 0; }
    void present(const std::vector<uint8_t> &, int, int) {}
#endif
};

} // namespace boothush::board
