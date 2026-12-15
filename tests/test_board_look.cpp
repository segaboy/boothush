// Send messages only to our own invisible window. Never touch host input.
#ifndef BOOTHUSH_BOARD_WINDOW_TEST
#error This test requires the hidden window implementation.
#endif
#include "board_play_window.h"
#include <iostream>
#include <stdexcept>

namespace boothush::board {

static HWND test_window;
void hidden_play_input(HWND hwnd, unsigned, bool) {
    if (!hwnd || IsWindowVisible(hwnd)) throw std::runtime_error("expected an invisible test window");
    test_window = hwnd;
}

static void exercise(uint32_t mask) {
    BoardPlayWindow window;
    std::string error;
    if (!window.open(error, mask, true, true)) throw std::runtime_error(error);
    auto send = [](UINT msg, WPARAM key = 0, LPARAM data = 0) {
        SendMessageW(test_window, msg, key, data);
    };
    auto expect = [&](uint32_t expected) {
        const auto arm = window.keys(), m68k = window.keys(true);
        if (arm != expected || m68k != expected)
            throw std::runtime_error("expected " + std::to_string(expected) + ", got " +
                                     std::to_string(arm) + "/" + std::to_string(m68k));
    };
    constexpr auto origin = MAKELPARAM(40, 40);
    const bool look = mask & BoardPlayWindow::look_mask;
    send(WM_SETFOCUS);
    send(WM_KEYDOWN, VK_UP);
    send(WM_KEYDOWN, VK_CONTROL);
    send(WM_KEYDOWN, 'I');
    send(WM_KEYUP, 'I');
    expect(1 | 128 | (look ? 1024 : 0));
    expect(1 | 128);
    send(WM_KEYUP, VK_UP);
    send(WM_KEYUP, VK_CONTROL);
    send(WM_KEYDOWN, VK_DOWN);
    send(WM_KEYDOWN, 'K');
    expect(2 | (look ? 2048 : 0));
    send(WM_KEYUP, VK_DOWN);
    send(WM_KEYUP, 'K');
    send(WM_KEYDOWN, 'J');
    send(WM_KEYUP, 'J');
    expect(look ? 4096 : 0);
    expect(0);

    send(WM_LBUTTONDOWN, MK_LBUTTON, origin);
    send(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(48, 32));
    expect(look ? 128 : 0);
    send(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(50, 30));
    expect(look ? 128 : 32);
    send(WM_LBUTTONUP, 0, origin);
    expect(0);
    send(WM_RBUTTONDOWN, MK_RBUTTON, origin);
    send(WM_MOUSEMOVE, MK_RBUTTON, MAKELPARAM(25, 55));
    if (window.keys(true) || window.keys() != (look ? 0xfdfd0000u : 0u))
        throw std::runtime_error("wrong signed motion or 16-bit reader consumed it");
    expect(0);
    send(WM_LBUTTONDOWN, MK_RBUTTON | MK_LBUTTON, origin);
    send(WM_LBUTTONUP, MK_RBUTTON, origin);
    expect(look ? 128 : 0);
    expect(0);
    send(WM_MOUSEMOVE, MK_RBUTTON, MAKELPARAM(28, 52));
    expect(0);
    send(WM_MOUSEMOVE, MK_RBUTTON, MAKELPARAM(30, 50));
    send(WM_RBUTTONUP, 0, origin);
    if (window.keys() != (look ? 0x01010000u : 0u))
        throw std::runtime_error("lost movement between polls");
    expect(0);
    send(WM_RBUTTONDOWN, MK_RBUTTON, origin);
    send(WM_MOUSEMOVE, MK_RBUTTON, MAKELPARAM(80, 80));
    send(WM_LBUTTONDOWN, MK_RBUTTON | MK_LBUTTON, origin);
    send(WM_KEYDOWN, 'K');
    send(WM_KILLFOCUS);
    send(WM_KEYDOWN, 'I');
    send(WM_MOUSEMOVE, MK_RBUTTON | MK_LBUTTON, MAKELPARAM(26, 55));
    expect(0);
    send(WM_SETFOCUS);
    send(WM_RBUTTONDOWN, MK_RBUTTON, origin);
    send(WM_MOUSEMOVE, MK_RBUTTON, MAKELPARAM(40, 25));
    send(WM_MOUSELEAVE);
    expect(0);
    RECT client{};
    GetClientRect(test_window, &client);
    send(WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(client.right - 2, 40));
    send(WM_MOUSEMOVE, MK_RBUTTON, origin);
    expect(0);
}

} // namespace boothush::board

int main() {
    try {
        for (uint32_t mask : {511u, 1023u, 8191u}) boothush::board::exercise(mask);
        std::cout << "Hidden look controls, aliases, focus and legacy masks passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
