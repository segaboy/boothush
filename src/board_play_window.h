#pragma once

#if defined(_WIN32) && !defined(_WIN32_WINNT)
#define _WIN32_WINNT 0x0a00
#endif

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

#include "board_dashboard.h"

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
    ~BoardPlayWindow() {
        if (hwnd_) DestroyWindow(hwnd_);
        if (old_context_) SetThreadDpiAwarenessContext(old_context_);
    }

    bool configure_dashboard(const std::string &labels, std::string &err) {
        return dashboard_.configure(labels, err);
    }
    void activity(const ActivityFrame &frame) { dashboard_.update(frame); }

    bool save_dashboard(const std::string &path, const std::vector<uint8_t> &rgb, std::string &err) {
        if (rgb.size() != 320 * 240 * 3 || !canvas_.resize(1920, 960)) {
            err = "dashboard needs a 320x240 publication and an offscreen canvas";
            return false;
        }
        latch(rgb, 320, 240);
        draw(canvas_.dc, 1920, 960, 640);
        return canvas_.save(path, err);
    }

    bool save_panel(const std::string &path, std::string &err) {
        if (!canvas_.resize(640, 960)) {
            err = "cannot allocate dashboard panel";
            return false;
        }
        dashboard_.draw(canvas_.dc, 0, 640, 960);
        return canvas_.save(path, err);
    }

    bool open(std::string &error, uint32_t play_mask = 511, [[maybe_unused]] bool double_rate = false,
              bool dashboard = false, const std::string &labels = {})
    {
        if (hwnd_) return true;
        configured_ = show_panel_ = dashboard;
        if (dashboard && !configure_dashboard(labels, error)) return false;
        play_mask_ = play_mask;
        old_context_ = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"BootHushBoardPlayWindow";
        wc.lpfnWndProc = dispatch;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            error = "Could not register the board window, Win32 error " + std::to_string(GetLastError());
            return false;
        }

        std::wstring title = L"BootHush  |  Click to focus  |  WASD move  |  Arrows or drag turn  |  ";
        if (play_mask_ & 512u) title += L"Space jump  |  E use  |  ";
        else title += L"E / Space use  |  ";
        title += L"F / LCtrl fire  |  R restart  |  Esc quit";
        if (configured_) title += L"  |  F2 panel  |  F11 size";
        RECT area{};
        if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0))
            area = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        const auto r = bounds(area, GetDpiForSystem());
        if (!CreateWindowExW(0, wc.lpszClassName, title.c_str(), style,
                             r.left, r.top, r.right-r.left, r.bottom-r.top,
                             nullptr, nullptr, wc.hInstance, this)) {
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
        latch(rgb, width, height);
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
    DPI_AWARENESS_CONTEXT old_context_ = nullptr;
    BoardDashboard dashboard_;
    BoardCanvas canvas_;
    bool show_panel_ = false, configured_ = false, compact_ = false;
    static constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;

    // Pick whole 4:3 units after reserving the monitor, including on a
    // scaled desktop. F11 resizes without entering a modal drag loop.
    RECT bounds(RECT work, UINT dpi) const {
        RECT trim{};
        AdjustWindowRectExForDpi(&trim, style, FALSE, 0, dpi);
        const int tw = trim.right-trim.left, th = trim.bottom-trim.top;
        const int avail_w = std::max(4, int(work.right-work.left) - tw);
        const int avail_h = std::max(3, int(work.bottom-work.top) - th);
        int units = std::min({avail_h / 3, avail_w / (show_panel_ ? 6 : 4),
                              MulDiv(320, dpi, 96)});
        if (compact_) units = std::min(units, std::max(220, units*3/4));
        if (!configured_ && units >= 80) units = std::min(4, units/80)*80;
        const int w = units * (show_panel_ ? 6 : 4) + tw, h = units*3 + th;
        const auto x = (work.left + work.right - w)/2;
        const auto y = (work.top + work.bottom - h)/2;
        return {x, y, x+w, y+h};
    }
    void refit(UINT dpi, RECT *suggestion = nullptr) {
        const auto monitor = suggestion ? MonitorFromRect(suggestion, MONITOR_DEFAULTTONEAREST) :
                                          MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(monitor, &info)) return;
        const auto r = bounds(info.rcWork, dpi);
        SetWindowPos(hwnd_, nullptr, r.left, r.top, r.right-r.left, r.bottom-r.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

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

    uint32_t binding(WPARAM key, LPARAM flags) const
    {
        switch (key) {
        case 'W': return 1;
        case 'S': return 2;
        case 'A': return 4;
        case 'D': return 8;
        case VK_LEFT: return 16;
        case VK_RIGHT: return 32;
        case 'E': return 64;
        case VK_SPACE: return (play_mask_ & 512u) ? 512 : 64;
        case 'F': return 128;
        case 'R': return 256;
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

    void latch(const std::vector<uint8_t> &rgb, int width, int height) {
        pixels_.resize(rgb.size() / 3);
        for (size_t i = 0; i < pixels_.size(); ++i) {
            pixels_[i] = (uint32_t(rgb[3*i]) << 16) | (uint32_t(rgb[3*i+1]) << 8) | rgb[3*i+2];
        }
        width_ = width;
        height_ = height;
    }

    void draw(HDC dc, int width, int height, int panel) {
        const int left = width-panel;
        const int unit = std::min(left/4, height/3);
        const int w = unit*4, h = unit*3;
        if (left != w || height != h || pixels_.empty())
            PatBlt(dc, 0, 0, left, height, BLACKNESS);
        if (!pixels_.empty()) {
            BITMAPINFO dib{};
            dib.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            dib.bmiHeader.biWidth = width_;
            dib.bmiHeader.biHeight = -height_;
            dib.bmiHeader.biPlanes = 1;
            dib.bmiHeader.biBitCount = 32;
            dib.bmiHeader.biCompression = BI_RGB;
            SetStretchBltMode(dc, COLORONCOLOR);
            StretchDIBits(dc, (left - w) / 2, (height - h) / 2, w, h,
                          0, 0, width_, height_, pixels_.data(), &dib, DIB_RGB_COLORS, SRCCOPY);
        }
        if (panel) dashboard_.draw(dc, left, panel, height);
    }

    void paint() {
        PAINTSTRUCT ps{};
        HDC target = BeginPaint(hwnd_, &ps);
        RECT client{};
        GetClientRect(hwnd_, &client);
        int w = client.right, h = client.bottom;
        if (show_panel_ && canvas_.resize(w,h)) {
            draw(canvas_.dc,w,h,std::min(w/3,h*2/3));
            BitBlt(target, 0, 0, w, h, canvas_.dc, 0, 0, SRCCOPY);
        } else draw(target,w,h,0);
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
                if (self->configured_ && (key == VK_F2 || key == VK_F11)) {
                    if (key == VK_F2) self->show_panel_ = !self->show_panel_;
                    else self->compact_ = !self->compact_;
                    self->refit(GetDpiForWindow(hwnd));
                    return 0;
                }
                if (self->show_panel_ && (key == VK_PRIOR || key == VK_NEXT)) {
                    self->dashboard_.flip(key == VK_NEXT ? 1 : -1);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                const uint32_t bit = self->binding(key, data);
                self->held_ |= bit;
                self->taps_ |= bit;
                self->m68k_taps_ |= bit;
            }
            return 0;
        case WM_SYSKEYUP:
        case WM_KEYUP:
            self->held_ &= ~self->binding(key, data);
            break;
        case WM_LBUTTONDOWN:
            if (self->focused()) {
                RECT client{};
                GetClientRect(hwnd, &client);
                if (self->show_panel_ && static_cast<short>(LOWORD(data)) >=
                        client.right - std::min(client.right/3, client.bottom*2/3)) return 0;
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
        case WM_DPICHANGED:
            self->refit(HIWORD(key), reinterpret_cast<RECT *>(data));
            return 0;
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
    bool configure_dashboard(const std::string &, std::string &error) {
        error = "Board dashboard rendering requires Windows";
        return false;
    }
    void activity(const ActivityFrame &) {}
    bool save_dashboard(const std::string &, const std::vector<uint8_t> &, std::string &error) {
        return configure_dashboard({}, error);
    }
    bool save_panel(const std::string &, std::string &error) { return configure_dashboard({}, error); }
    bool open(std::string &error, uint32_t = 511, bool = false, bool = false, const std::string & = {})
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
