// Synthetic messages for the hidden BootHush board CLI. Never set host
// focus, synthesize desktop input, show the HWND or open a sound device.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "custom_board.h"
#include <stdexcept>
#include <string_view>

namespace boothush::board {
static bool campaign = false;

void hidden_play_input(HWND hwnd, unsigned frame, bool jump_enabled)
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
    if (jump_enabled) {
        // V9 inserts a poll before focus loss. Space is up while Up remains
        // held. The original sequence resumes one presentation later.
        if (frame == 2) {
            post(WM_KEYUP, VK_SPACE);
            return;
        }
        if (frame > 2) --frame;
    }
    // Only the test CLI can opt into this extension. Keep E held
    // across the first exit, release, then tap it to leave the score card.
    // Loading does not publish frames, so the next event targets spawn.
    if (campaign && frame >= 112) {
        switch (frame) {
        case 112: post(WM_KEYUP, 'W'); post(WM_KEYDOWN, 'E'); break;
        case 114: post(WM_KEYUP, 'E'); break;
        case 115: post(WM_KEYDOWN, 'E'); post(WM_KEYUP, 'E'); break;
        case 116: post(WM_KEYDOWN, 'W'); break;
        case 132: post(WM_KEYUP, 'W'); post(WM_KEYDOWN, 'E'); post(WM_KEYUP, 'E'); break;
        case 133: post(WM_KEYDOWN, VK_CONTROL); break;
        case 150: post(WM_KEYUP, VK_CONTROL); post(WM_KEYDOWN, 'W'); break;
        case 171: post(WM_KEYUP, 'W'); post(WM_KEYDOWN, VK_RIGHT); break;
        case 187: post(WM_KEYUP, VK_RIGHT); post(WM_KEYDOWN, 'W'); break;
        case 209: post(WM_KEYUP, 'W'); post(WM_KEYDOWN, 'A'); break;
        case 230: post(WM_KEYUP, 'A'); post(WM_KEYDOWN, 'D'); break;
        case 240: post(WM_KEYUP, 'D'); post(WM_KEYDOWN, 'W'); break;
        case 253: post(WM_KEYDOWN, VK_SPACE); break;
        case 254: post(WM_KEYUP, VK_SPACE); break;
        case 271: post(WM_KEYUP, 'W'); post(WM_KEYDOWN, 'E'); post(WM_KEYUP, 'E'); break;
        case 273: post(WM_KEYDOWN, VK_ESCAPE); break;
        }
        return;
    }
    switch (frame) {
    case 0:
        post(WM_SETFOCUS);
        post(WM_KEYDOWN, VK_F3);
        post(WM_KEYDOWN, VK_F3, 1L << 30); // auto-repeat must not change strength
        post(WM_KEYUP, VK_F3);
        post(WM_KEYDOWN, VK_F2);
        post(WM_KEYDOWN, VK_F2, 1L << 30); // auto-repeat cannot toggle twice
        post(WM_KEYDOWN, VK_F2);
        post(WM_KEYDOWN, VK_F11);
        post(WM_KEYDOWN, VK_F11);
        post(WM_KEYDOWN, VK_NEXT);
        post(WM_KEYDOWN, VK_PRIOR);
        post(WM_KEYDOWN, 'W');
        post(WM_KEYDOWN, VK_UP);
        post(WM_KEYUP, 'W');
        if (jump_enabled) post(WM_KEYDOWN, VK_SPACE);
        break;
    case 2:
        if (jump_enabled) post(WM_KEYDOWN, VK_SPACE); // clear held and pending Space on focus loss
        post(WM_KILLFOCUS);
        post(WM_KEYDOWN, VK_RIGHT);
        if (jump_enabled) post(WM_KEYDOWN, VK_SPACE); // ignored when unfocused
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
        post(WM_KEYDOWN, 'E');
        post(WM_KEYUP, 'E');
        break;
    case 21:
        post(WM_KEYDOWN, VK_UP);
        post(WM_KEYDOWN, 'F');
        post(WM_KEYDOWN, VK_CONTROL);
        post(WM_KEYUP, VK_CONTROL); // releasing the alias must keep F down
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
    case 94:
        // Fourteen forward polls on the stairs, one forward jump,
        // then seventeen more forward polls before using the exit.
        if (jump_enabled) post(WM_KEYDOWN, VK_SPACE);
        break;
    case 95:
        if (jump_enabled) post(WM_KEYDOWN, VK_SPACE, 1L << 30);
        break;
    case 111:
        // Hold through landing. A fresh jump would change the final state.
        if (jump_enabled) post(WM_KEYUP, VK_SPACE);
        break;
    case 112:
        post(WM_KEYUP, 'W');
        post(WM_KEYDOWN, 'E');
        post(WM_KEYUP, 'E');
        break;
    case 114:
        post(WM_KEYDOWN, VK_ESCAPE);
        break;
    }
}
} // namespace boothush::board

int main(int argc, char **argv)
{
    if (argc > 1 && std::string_view(argv[1]) == "--test-campaign") {
        boothush::board::campaign = true;
        argv[1] = argv[0];
        return boothush_custom_board_cli(argc - 1, argv + 1);
    }
    return boothush_custom_board_cli(argc, argv);
}
