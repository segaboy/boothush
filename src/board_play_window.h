#pragma once

#if defined(_WIN32) && !defined(_WIN32_WINNT)
#define _WIN32_WINNT 0x0a00
#endif

#include <algorithm>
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
#include <xinput.h>
#pragma pop_macro("ERROR")
#pragma pop_macro("interface")
#pragma pop_macro("small")
#pragma pop_macro("far")
#pragma pop_macro("near")
#pragma pop_macro("max")
#pragma pop_macro("min")
#pragma pop_macro("NOMINMAX")
#pragma pop_macro("WIN32_LEAN_AND_MEAN")
#else
#include "panel_gdi.h"
#endif

#include "board_dashboard.h"
#include "board_display.h"
#include "board_model.h"

namespace boothush::board {

#if defined(_WIN32) && defined(BOOTHUSH_BOARD_WINDOW_TEST)
// Only the separate hidden test CLI provides this event source.
void hidden_play_input(HWND hwnd, unsigned frame, bool jump_enabled);
#endif

// Optional owner-thread display. Only focused window messages feed the guest.
// The window needs Windows. Offscreen dashboard captures work on every host.
class BoardPlayWindow {
    Scanlines scanlines_ = Scanlines::off;
    bool paired_ = false;
public:
    void set_display(bool paired, Scanlines mode) {
        paired_ = paired;
        scanlines_ = mode;
    }
    Scanlines scanlines() const { return scanlines_; }
    // Optional v10 play-port extension. Keep host aliases above the 16-bit guest word.
    static constexpr uint32_t look_up = 1024, look_down = 2048, look_center = 4096;
    static constexpr uint32_t look_mask = look_up | look_down | look_center;
    // V22 has four other buttons in their place, and the display button is not one of the look controls.
    static constexpr uint32_t hand_brake = 1024, look_back = 2048, camera = 4096, display_button = 8192;
    static constexpr bool looks(uint32_t play_mask) { return (play_mask & look_mask) && !(play_mask & display_button); }
    BoardPlayWindow() = default;
    BoardPlayWindow(const BoardPlayWindow &) = delete;
    BoardPlayWindow &operator=(const BoardPlayWindow &) = delete;

    bool configure_dashboard(const std::string &labels, std::string &err) {
        return dashboard_.configure(labels, err);
    }
    void activity(const ActivityFrame &frame) { dashboard_.update(frame); }
    void add_profile(JsonValue &report) const { dashboard_.add_profile(report); }

    bool save_dashboard(const std::string &path, const std::vector<uint8_t> &rgb, std::string &err) {
        const int h = dashboard_.detailed() ? 1080 : 960;
        const int scale = rgb.size() == 640*480*3 ? 2 : 1;
        if (rgb.size() != size_t(320 * 240 * 3 * scale * scale) || !canvas_.resize(1920, h)) {
            err = "dashboard needs a 320x240 or 640x480 publication and an offscreen canvas";
            return false;
        }
        if (!display_.latch(rgb.data(), 320*scale, 240*scale, paired_)) {
            err = "unexpected display geometry";
            return false;
        }
        draw(canvas_.dc, 1920, h, dashboard_.detailed() ? 480 : 640);
        return canvas_.save(path, err);
    }

    bool save_panel(const std::string &path, std::string &err) {
        const int w = dashboard_.detailed() ? 480 : 640, h = dashboard_.detailed() ? 1080 : 960;
        if (!canvas_.resize(w, h)) {
            err = "cannot allocate dashboard panel";
            return false;
        }
        dashboard_.draw(canvas_.dc, 0, w, h);
        return canvas_.save(path, err);
    }

private:
    BoardDashboard dashboard_;
    BoardCanvas canvas_;
    BoardDisplay display_;

    void draw(HDC dc, int width, int height, int panel) {
        const bool wide = panel && dashboard_.detailed();
        const int fit = std::min(width/16, height/9);
        const int left = wide ? fit*12 : width-panel;
        const int unit = wide ? fit*3 : std::min(left/4, height/3);
        const int w = unit*4, h = unit*3;
        const int x = wide ? (width-16*fit)/2 : (left-w)/2;
        const int y = (height-h)/2;
        if (wide) panel = fit*4;
        if (width != w+panel || height != h || display_.empty())
            PatBlt(dc, 0, 0, width, height, BLACKNESS);
        if (!display_.empty() && w > 0 && h > 0) {
            const auto *scaled = (paired_ || scanlines_ != Scanlines::off)
                               ? display_.render(w, h, scanlines_) : nullptr;
            const int sw = scaled ? w : display_.width();
            const int sh = scaled ? h : display_.height();
            BITMAPINFO dib{};
            dib.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            dib.bmiHeader.biWidth = sw;
            dib.bmiHeader.biHeight = -sh;
            dib.bmiHeader.biPlanes = 1;
            dib.bmiHeader.biBitCount = 32;
            dib.bmiHeader.biCompression = BI_RGB;
            SetStretchBltMode(dc, COLORONCOLOR);
            StretchDIBits(dc, x, y, w, h,
                          0, 0, sw, sh, scaled ? scaled : display_.data(), &dib, DIB_RGB_COLORS, SRCCOPY);
        }
        if (panel) dashboard_.draw(dc, wide ? x+w : left, panel, wide ? h : height, wide ? y : 0);
    }

public:
#ifdef _WIN32
    ~BoardPlayWindow() {
        clear_pad(); // This stops the motors.
        if (hwnd_) DestroyWindow(hwnd_);
#ifndef BOOTHUSH_BOARD_WINDOW_TEST
        if (xinput_) FreeLibrary(xinput_);
#endif
        if (old_context_) SetThreadDpiAwarenessContext(old_context_);
    }

    // Two motors of the gamepad, the heavy one in the low byte. They stop on their own, so that a guest
    // which has stopped or lost the window never leaves them running.
    void motors(uint32_t word) {
        motors_ = word;
        motors_until_ = clock() + play_motors_ns/1000000;
    }

    bool open(std::string &error, uint32_t play_mask = 511, [[maybe_unused]] bool double_rate = false,
              bool dashboard = false, const std::string &labels = {}, bool gamepad = false)
    {
        if (hwnd_) return true;
        configured_ = show_panel_ = dashboard;
        if (dashboard && !configure_dashboard(labels, error)) return false;
        dashboard_.live();
        if (dashboard_.borderless()) style = WS_POPUP;
        gamepad_ = gamepad;
#ifndef BOOTHUSH_BOARD_WINDOW_TEST
        if (gamepad_) {
            xinput_ = LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (xinput_)
                get_state_ = reinterpret_cast<decltype(get_state_)>(GetProcAddress(xinput_, "XInputGetState"));
            if (xinput_)
                set_state_ = reinterpret_cast<decltype(set_state_)>(GetProcAddress(xinput_, "XInputSetState"));
            if (!get_state_ || !set_state_) {
                error = "XInput 1.4 unavailable. Remove --gamepad for keyboard-only play";
                return false;
            }
        }
#endif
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

        std::wstring title = L"BootHush  |  Click to focus  |  WASD move  |  ";
        title += looks(play_mask_) ? L"Right drag look  |  Left click fire  |  " : L"Arrows or drag turn  |  ";
        if (play_mask_ & 512u) title += L"Space jump  |  E use  |  ";
        else title += L"E / Space use  |  ";
        if (looks(play_mask_)) title += L"I/K tilt  |  J center  |  ";
        if (play_mask_ & display_button) title += L"Shift hand brake  |  B look back  |  C camera  |  Q display  |  ";
        title += L"F / LCtrl fire  |  R restart  |  Esc quit";
        if (dashboard_.detailed()) title = dashboard_.title() + L"  |  Esc quit";
        if (configured_) title += L"  |  F2 panel  |  F11 size";
        base_title_ = title + L"  |  F3 scanlines: ";
        title = display_title();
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
        if (hwnd_ && gamepad_) {
            poll_pad();
            shake(clock() < motors_until_ ? motors_ : 0);
        }
        return hwnd_ != nullptr;
    }

    uint32_t keys(bool m68k = false)
    {
        // A tap survives until each master samples its own input port.
        // Neither reader can clear an edge intended for the other.
        auto &pending = m68k ? m68k_taps_ : taps_;
        auto &pad_pending = m68k ? m68k_pad_taps_ : pad_taps_;
        const uint32_t k = held_ | pending | pad_ | pad_pending;
        pad_pending = 0;
        pending = 0;
        // Keep physical aliases distinct so releasing W cannot release Up.
        uint32_t word = (k & play_mask_) | ((k >> 16) & 3u) | ((k & (ctrl_fire | mouse_fire)) ? 128u : 0u) | turn_;
        // The 32-bit play-port reader owns relative movement. Preserve
        // sub-step motion between polls without drifting at rest.
        if (!m68k && looks(play_mask_)) {
            auto take = [](int &pixels) -> uint32_t {
                const int delta = std::clamp(pixels / 5, -127, 127);
                pixels %= 5;
                return static_cast<uint8_t>(delta);
            };
            word |= take(motion_x_) << 16;
            word |= take(motion_y_) << 24;
        }
        return word;
    }

    // The left stick in two signed bytes, to the right and up, then the left
    // and the right trigger. Zero at rest and without a gamepad.
    uint32_t axes() const { return axes_; }

    void present(const std::vector<uint8_t> &rgb, int width, int height)
    {
        if (!hwnd_ || width <= 0 || height <= 0 ||
            static_cast<uint64_t>(width) * height * 3 != rgb.size()) return;
        if (!display_.latch(rgb.data(), width, height, paired_)) return;
#ifdef BOOTHUSH_BOARD_WINDOW_TEST
        // A hidden HWND need not receive WM_PAINT. In the explicit profiling
        // mode, exercise the identical composition path in a private DIB.
        if (dashboard_.profiling() && show_panel_) {
            RECT rect{};
            GetClientRect(hwnd_, &rect);
            if (canvas_.resize(rect.right, rect.bottom)) {
                draw(canvas_.dc, rect.right, rect.bottom, rect.right/4);
                dashboard_.painted();
            }
        } else
#endif
        {
            InvalidateRect(hwnd_, nullptr, FALSE);
            UpdateWindow(hwnd_);
        }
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
    bool show_panel_ = false, configured_ = false, compact_ = false;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;

    // Pick whole 4:3 units after reserving the monitor, including on a
    // scaled desktop. F11 resizes without entering a modal drag loop.
    RECT bounds(RECT work, UINT dpi) const {
        RECT trim{};
        AdjustWindowRectExForDpi(&trim, style, FALSE, 0, dpi);
        const int tw = trim.right-trim.left, th = trim.bottom-trim.top;
        const int avail_w = std::max(4, int(work.right-work.left) - tw);
        const int avail_h = std::max(3, int(work.bottom-work.top) - th);
        if (dashboard_.detailed()) {
            // Keep the client in whole 16x9 units. F2 leaves a 12x9 game.
            const int columns = show_panel_ ? 16 : 12;
            const int units = std::max(1, std::min({avail_h/9, avail_w/columns,
                                             MulDiv(compact_ ? 80 : 120, dpi, 96)}));
            const int w = units * columns + tw, h = units * 9 + th;
            const auto x = (work.left + work.right - w)/2;
            const auto y = (work.top + work.bottom - h)/2;
            return {x, y, x+w, y+h};
        }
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
    XINPUT_GAMEPAD test_pad_{};
    bool test_connected_ = false;
    uint64_t test_clock_ = 0;
    uint64_t clock() const { return test_clock_; }
    static void send_state(uint32_t) {}
public:
    // What the motors do after so many milliseconds.
    uint32_t test_motors(uint64_t milliseconds) {
        test_clock_ += milliseconds;
        pump();
        return shaken_;
    }
    RECT test_bounds(RECT work, UINT dpi) const { return bounds(work, dpi); }
    void test_pad(const XINPUT_GAMEPAD &pad, bool connected = true) {
        test_pad_ = pad;
        test_connected_ = connected;
        if (gamepad_) poll_pad();
    }
private:
#else
    bool focused() const { return GetFocus() == hwnd_; }
    HMODULE xinput_ = nullptr;
    decltype(&XInputGetState) get_state_ = nullptr;
    decltype(&XInputSetState) set_state_ = nullptr;
    ULONGLONG next_pad_check_ = 0;
    static uint64_t clock() { return GetTickCount64(); }
    void send_state(uint32_t word) {
        XINPUT_VIBRATION speeds{WORD((word & 255)*257), WORD((word >> 8 & 255)*257)};
        if (set_state_) set_state_(0, &speeds);
    }
#endif
    bool gamepad_ = false, pad_there_ = false;
    uint32_t pad_ = 0, pad_taps_ = 0, m68k_pad_taps_ = 0, axes_ = 0;
    uint32_t motors_ = 0, shaken_ = 0; // What the guest wants, and what the gamepad does.
    uint64_t motors_until_ = 0;
    // One call for each change. Without the focus the motors rest.
    void shake(uint32_t word) {
        if (!pad_there_) word = 0;
        if (word == shaken_) return;
        shaken_ = word;
        send_state(word);
    }
    void clear_pad() {
        pad_ = pad_taps_ = m68k_pad_taps_ = axes_ = 0;
        pad_there_ = false;
        shake(0);
    }

    // Outside its dead zone a stick or trigger starts at one and not at the
    // size of the zone, so that gentle moves stay possible.
    static int travel(int value, int rest, int limit, int scale) {
        const int beyond = std::min(std::abs(value), limit) - rest;
        const int part = beyond > 0 ? (beyond * scale + limit - rest - 1) / (limit - rest) : 0;
        return value < 0 ? -part : part;
    }

    void poll_pad() {
        if (!focused()) return clear_pad();
#ifdef BOOTHUSH_BOARD_WINDOW_TEST
        if (!test_connected_) return clear_pad();
        const auto &p = test_pad_;
#else
        if (GetForegroundWindow() != hwnd_ || IsIconic(hwnd_)) return clear_pad();
        auto now = GetTickCount64();
        if (now < next_pad_check_) return;
        XINPUT_STATE state{};
        if (!get_state_ || get_state_(0, &state) != ERROR_SUCCESS) {
            next_pad_check_ = now + 500;
            return clear_pad();
        }
        const auto &p = state.Gamepad;
#endif
        pad_there_ = true;
        uint32_t keys = p.wButtons & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN |
                                     XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT);
        if (p.bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD) keys |= 1;
        if (p.bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD) keys |= 2;
        if (p.sThumbLX < -XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE) keys |= 4;
        if (p.sThumbLX > XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE) keys |= 8;
        if (p.wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER) keys |= 16;
        if (p.wButtons & XINPUT_GAMEPAD_RIGHT_SHOULDER) keys |= 32;
        if (p.wButtons & XINPUT_GAMEPAD_START) keys |= 64;
        if (p.wButtons & XINPUT_GAMEPAD_A) keys |= 128;
        if (p.wButtons & XINPUT_GAMEPAD_BACK) keys |= 256;
        if (p.wButtons & XINPUT_GAMEPAD_B) keys |= (play_mask_ & 512u) ? 512 : 64;
        if (play_mask_ & display_button) {
            if (p.wButtons & XINPUT_GAMEPAD_X) keys |= hand_brake;
            if (p.wButtons & XINPUT_GAMEPAD_Y) keys |= look_back;
            if (p.wButtons & XINPUT_GAMEPAD_RIGHT_THUMB) keys |= camera;
            if (p.wButtons & XINPUT_GAMEPAD_LEFT_THUMB) keys |= display_button;
        }
        pad_taps_ |= keys & ~pad_;
        m68k_pad_taps_ |= keys & ~pad_;
        pad_ = keys;
        const auto stick = [](int v) {
            return uint32_t{static_cast<uint8_t>(travel(v, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE, 32767, 127))};
        };
        const auto trigger = [](int v) {
            return static_cast<uint32_t>(travel(v, XINPUT_GAMEPAD_TRIGGER_THRESHOLD, 255, 255));
        };
        axes_ = stick(p.sThumbLX) | stick(p.sThumbLY) << 8 | trigger(p.bLeftTrigger) << 16 |
                trigger(p.bRightTrigger) << 24;
    }
    std::wstring base_title_;
    std::wstring display_title() const {
        return base_title_ + (scanlines_ == Scanlines::off ? L"off" :
                              scanlines_ == Scanlines::soft ? L"soft" : L"strong");
    }
    uint32_t held_ = 0, taps_ = 0, m68k_taps_ = 0, turn_ = 0;
    uint32_t play_mask_ = 511;
    static constexpr uint32_t ctrl_fire = 1u << 18, mouse_fire = 1u << 19;
    int drag_x_ = 0, drag_y_ = 0;
    int motion_x_ = 0, motion_y_ = 0;
    WPARAM drag_button_ = 0;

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
        case 'I': return looks(play_mask_) ? look_up : 0;
        case 'K': return looks(play_mask_) ? look_down : 0;
        case 'J': return looks(play_mask_) ? look_center : 0;
        case VK_UP: return 1u << 16;
        case VK_DOWN: return 1u << 17;
        case VK_LCONTROL: return ctrl_fire;
        case VK_CONTROL: return (flags & (1L << 24)) ? 0 : ctrl_fire;
        default: break;
        }
        if (!(play_mask_ & display_button)) return 0;
        switch (key) {
        case VK_SHIFT: return hand_brake;
        case 'B': return look_back;
        case 'C': return camera;
        case 'Q': return display_button;
        default: return 0;
        }
    }

    void press(uint32_t bit)
    {
        held_ |= bit;
        taps_ |= bit;
        m68k_taps_ |= bit;
    }

    void end_drag()
    {
        drag_button_ = 0;
        turn_ = 0;
    }

    void clear_input()
    {
        clear_pad();
        held_ = taps_ = m68k_taps_ = 0;
        motion_x_ = motion_y_ = 0;
        end_drag();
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
        if (w && h) dashboard_.painted();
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
                if (key == VK_F3) {
                    auto &mode = self->scanlines_;
                    mode = mode == Scanlines::off ? Scanlines::soft :
                           mode == Scanlines::soft ? Scanlines::strong : Scanlines::off;
                    SetWindowTextW(hwnd, self->display_title().c_str());
                    InvalidateRect(hwnd, nullptr, FALSE);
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
                self->press(self->binding(key, data));
            }
            return 0;
        case WM_SYSKEYUP:
        case WM_KEYUP:
            self->held_ &= ~self->binding(key, data);
            break;
        case WM_RBUTTONDOWN:
            if (!looks(self->play_mask_)) break;
            [[fallthrough]];
        case WM_LBUTTONDOWN:
            if (self->focused()) {
                RECT client{};
                GetClientRect(hwnd, &client);
                const auto panel_width = self->dashboard_.detailed()
                    ? 4*std::min(client.right/16, client.bottom/9)
                    : std::min(client.right/3, client.bottom*2/3);
                if (self->show_panel_ && static_cast<short>(LOWORD(data)) >=
                        client.right - panel_width) return 0;
#ifndef BOOTHUSH_BOARD_WINDOW_TEST
                // Hidden tests explicitly post WM_MOUSELEAVE, independent of the host pointer.
                TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
                if (!TrackMouseEvent(&tracking)) return 0;
#endif
                if (message == WM_LBUTTONDOWN && looks(self->play_mask_)) {
                    self->press(mouse_fire);
                    return 0;
                }
                self->end_drag();
                self->drag_button_ = message == WM_RBUTTONDOWN ? MK_RBUTTON : MK_LBUTTON;
                self->drag_x_ = static_cast<short>(LOWORD(data));
                self->drag_y_ = static_cast<short>(HIWORD(data));
            }
            return 0;
        case WM_MOUSEMOVE:
            if (key & self->drag_button_) {
                const int dx = static_cast<short>(LOWORD(data)) - self->drag_x_;
                if (looks(self->play_mask_)) {
                    const int dy = static_cast<short>(HIWORD(data)) - self->drag_y_;
                    self->motion_x_ = std::clamp(self->motion_x_ + dx, -635, 635);
                    self->motion_y_ = std::clamp(self->motion_y_ - dy, -635, 635);
                    self->drag_x_ += dx;
                    self->drag_y_ += dy;
                } else self->turn_ = dx < -8 ? 16u : dx > 8 ? 32u : 0u;
                return 0;
            }
            if (!(key & MK_LBUTTON)) self->held_ &= ~mouse_fire;
            self->end_drag();
            break;
        case WM_MOUSELEAVE:
            self->held_ &= ~mouse_fire;
            self->motion_x_ = self->motion_y_ = 0;
            self->end_drag();
            return 0;
        case WM_LBUTTONUP:
            self->held_ &= ~mouse_fire;
            if (self->drag_button_ == MK_LBUTTON) self->end_drag();
            return 0;
        case WM_RBUTTONUP:
            if (!looks(self->play_mask_)) break;
            if (self->drag_button_ == MK_RBUTTON) self->end_drag();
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
    bool open(std::string &error, uint32_t = 511, bool = false, bool = false,
              const std::string & = {}, bool = false)
    {
        error = "The custom board play window requires Windows";
        return false;
    }
    bool pump() { return false; }
    uint32_t keys(bool = false) const { return 0; }
    uint32_t axes() const { return 0; }
    void motors(uint32_t) {}
    void present(const std::vector<uint8_t> &, int, int) {}
#endif
};

} // namespace boothush::board
