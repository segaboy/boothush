// Synthetic messages for the hidden BootHush board CLI. Never set host
// focus, synthesize desktop input, show the HWND or open a sound device.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "custom_board.h"
#include <stdexcept>

namespace boothush::board {
void hidden_play_input(HWND hwnd, unsigned frame)
{
    if (!hwnd || IsWindowVisible(hwnd))
        throw std::runtime_error("expected a hidden playback window");
    auto post = [hwnd](UINT msg, WPARAM key = 0, LPARAM data = 0) {
        if (!PostMessageW(hwnd, msg, key, data))
            throw std::runtime_error("posting a test message failed");
    };
    // Index 1 is the spawn frame. Each later frame reflects one input poll.
    // Start with overlapping movement bindings, lose focus, then verify that
    // an ignored key and a between-poll restart tap cannot stick.
    switch (frame) {
    case 0:
        post(WM_SETFOCUS);
        post(WM_KEYDOWN, 'W');
        post(WM_KEYDOWN, VK_UP);
        post(WM_KEYUP, 'W');
        break;
    case 2:
        post(WM_KILLFOCUS);
        post(WM_KEYDOWN, VK_RIGHT);
        break;
    case 3:
        post(WM_SETFOCUS);
        post(WM_KEYDOWN, 'R');
        post(WM_KEYUP, 'R');
        break;
    case 4:
        post(WM_KEYDOWN, 'W');
        break;
    case 20:
        post(WM_KEYUP, 'W');
        post(WM_KEYDOWN, VK_SPACE);
        post(WM_KEYUP, VK_SPACE);
        break;
    case 21:
        post(WM_KEYDOWN, VK_UP);
        post(WM_KEYDOWN, 'F');
        break;
    case 64:
        post(WM_KEYUP, VK_UP);
        post(WM_KEYUP, 'F');
        post(WM_KEYDOWN, VK_RIGHT);
        break;
    case 80:
        post(WM_KEYUP, VK_RIGHT);
        post(WM_KEYDOWN, 'W');
        break;
    case 112:
        post(WM_KEYUP, 'W');
        post(WM_KEYDOWN, VK_SPACE);
        post(WM_KEYUP, VK_SPACE);
        break;
    case 114:
        post(WM_KEYDOWN, VK_ESCAPE);
        break;
    }
}
} // namespace boothush::board

int main(int argc, char **argv)
{
    return boothush_custom_board_cli(argc, argv);
}
