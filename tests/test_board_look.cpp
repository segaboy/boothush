// Send messages only to our own invisible window. Never touch host input.
#ifndef BOOTHUSH_BOARD_WINDOW_TEST
#error This test requires the hidden window implementation.
#endif
#include "board_play_window.h"
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <utility>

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
    const bool look = BoardPlayWindow::looks(mask);
    send(WM_SETFOCUS);
    XINPUT_GAMEPAD ignored{};
    ignored.wButtons = XINPUT_GAMEPAD_A;
    window.test_pad(ignored);
    expect(0);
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

static void wide_panel_and_pad() {
    // No XInput DLL is ever loaded by a hidden test binary.
    char temp[MAX_PATH]{}, path[MAX_PATH]{};
    if (!GetTempPathA(MAX_PATH, temp) || !GetTempFileNameA(temp, "bht", 0, path))
        throw std::runtime_error("cannot reserve test labels");
    std::ofstream(path) << R"({"$panel":{"details":true,"profile":true,"borderless":true},
         "z.pin":{"priority":3},"y.pin":{"priority":2}})";
    BoardPlayWindow window;
    BoardDashboard dashboard;
    std::string error;
    bool ok = window.open(error, 1023, true, true, path, true) && dashboard.configure(path, error);
    DeleteFileA(path);
    if (!ok) throw std::runtime_error(error);
    ActivityFrame ranks;
    ranks.publications = 1;
    ranks.time_ns = 20000000;
    ranks.cpus = {{"z.pin"}, {"y.pin"}, {"t.store"}, {"m.result"}, {"r.reply"}, {"a.wait"}};
    ranks.cpus[2].writes = 900;
    ranks.cpus[3].probed = true;
    ranks.cpus[3].changes = 1;
    ranks.cpus[4].job.monitored = true;
    ranks.cpus[4].job.changes = 5;
    ranks.cpus[5].job.monitored = ranks.cpus[5].job.pending = true;
    ranks.cpus[5].writes = 999999;
    ranks.banks = {{"a.quiet"}, {"b.busy"}, {"ps1.vram_1m"}};
    ranks.banks[1].read_bytes = 4096;
    // Leave only three CPU slots. Two inactive pins take the first two.
    for (int i=0; i<51; ++i) ranks.banks.push_back({"more." + std::to_string(i)});
    auto check_order = [&](int active, int hidden, const std::string &third, const std::string &bank) {
        JsonValue doc;
        dashboard.update(ranks);
        dashboard.add_profile(doc);
        auto &s = doc.at("panel_sample");
        auto &c = s.at("cpu_order").as_array();
        auto &b = s.at("bank_order").as_array();
        if (s.at("active_cpus").as_int() != active || s.at("pinned_cpus").as_int() != 2 ||
            s.at("first_page_cpu_rows").as_int() != 3 || s.at("first_page_active_hidden").as_int() != hidden ||
            c.size() != 6 || c[0].as_string() != "z.pin" || c[1].as_string() != "y.pin" ||
            c[2].as_string() != third || b.size() != 54 || b[0].as_string() != "ps1.vram_1m" ||
            b[1].as_string() != bank)
            throw std::runtime_error("unexpected ranking " + json_canonical(s));
        if (ranks.publications == 1 && (c[3].as_string() != "r.reply" || c[4].as_string() != "t.store" ||
                                       c[5].as_string() != "a.wait"))
            throw std::runtime_error("reply, raw store or waiting priority");
    };
    check_order(3, 2, "m.result", "b.busy");
    ++ranks.publications;
    ranks.time_ns = 500000000;
    ranks.banks[0].written_bytes = 8192;
    ranks.cpus[4].job.changes = 7;
    check_order(3, 2, "m.result", "b.busy"); // hold ranking until a full second
    ++ranks.publications;
    ranks.time_ns = 1100000000;
    check_order(1, 0, "r.reply", "a.quiet"); // old probes expired, waiting stores still excluded
    ++ranks.publications;
    ranks.time_ns = 2200000000;
    check_order(0, 0, "a.wait", "a.quiet"); // ID order resolves idle ties
    auto expect = [&](uint32_t bits) {
        auto a = window.keys(), b = window.keys(true);
        if (a != bits || b != bits)
            throw std::runtime_error("pad mismatch " + std::to_string(a) + "/" + std::to_string(b));
    };
    auto expect_axes = [&](int x, int y, int left, int right) {
        const auto word = uint32_t(uint8_t(x)) | uint32_t(uint8_t(y)) << 8 |
                          uint32_t(left) << 16 | uint32_t(right) << 24;
        if (window.axes() != word) throw std::runtime_error("axes mismatch " + std::to_string(window.axes()));
    };
    auto key = [](UINT key) {
        SendMessageW(test_window, WM_KEYDOWN, key, 0);
        SendMessageW(test_window, WM_KEYUP, key, 0);
    };
    XINPUT_GAMEPAD p{};
    p.bRightTrigger = 255;
    p.sThumbLX = -18000;
    p.wButtons = XINPUT_GAMEPAD_A;
    window.test_pad(p);
    const LPARAM inside = MAKELPARAM(32, 45);
    if (SendMessageW(test_window, WM_MOUSEACTIVATE, 0, MAKELPARAM(HTCLIENT, WM_LBUTTONDOWN))
            != MA_ACTIVATEANDEAT)
        throw std::runtime_error("focus click was not consumed");
    SendMessageW(test_window, WM_LBUTTONDOWN, MK_LBUTTON, inside);
    SendMessageW(test_window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(88, 45));
    expect(0);
    SendMessageW(test_window, WM_SETFOCUS, 0, 0);
    SendMessageW(test_window, WM_LBUTTONDOWN, MK_LBUTTON, inside);
    SendMessageW(test_window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(88, 45));
    expect(32);
    SendMessageW(test_window, WM_LBUTTONUP, 0, MAKELPARAM(88, 45));
    expect(0);
    SendMessageW(test_window, WM_LBUTTONDOWN, MK_LBUTTON, inside);
    SendMessageW(test_window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(8, 45));
    expect(16);
    SendMessageW(test_window, WM_KILLFOCUS, 0, 0);
    SendMessageW(test_window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(99, 45));
    expect(0);
    SendMessageW(test_window, WM_SETFOCUS, 0, 0);
    window.test_pad(p);
    expect(1 | 4 | 128);
    expect_axes(-52, 0, 0, 255); // (18000-7849)*127 / (32767-7849), rounded up
    key('D');
    expect(1 | 4 | 8 | 128);
    window.test_pad(p, false);
    expect(0);
    expect_axes(0, 0, 0, 0);
    p.bRightTrigger = XINPUT_GAMEPAD_TRIGGER_THRESHOLD;
    p.sThumbLX = XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE;
    p.wButtons = XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_START | XINPUT_GAMEPAD_BACK;
    window.test_pad(p);
    expect_axes(0, 0, 0, 0); // the edge of each dead zone
    window.test_pad({});
    expect(512 | 64 | 256);
    expect(0);
    p.bRightTrigger = XINPUT_GAMEPAD_TRIGGER_THRESHOLD + 1;
    p.sThumbLX = -32768;
    p.sThumbLY = XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE + 1;
    window.test_pad(p);
    expect_axes(-127, 1, 0, 2);
    window.test_pad({});
    expect(512 | 64 | 256 | 1 | 4);
    p.sThumbLY = 0;
    p.bRightTrigger = 0;
    p.bLeftTrigger = 180;
    p.sThumbLX = 18000;
    p.wButtons = XINPUT_GAMEPAD_LEFT_SHOULDER;
    window.test_pad(p);
    expect(2 | 8 | 16);
    SendMessageW(test_window, WM_KILLFOCUS, 0, 0);
    expect(0);
    expect_axes(0, 0, 0, 0);
    SendMessageW(test_window, WM_SETFOCUS, 0, 0);
    p = {};
    p.wButtons = XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_RIGHT_SHOULDER;
    window.test_pad(p);
    expect(1 | 4 | 32);
    p.wButtons = XINPUT_GAMEPAD_X | XINPUT_GAMEPAD_Y | XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB;
    window.test_pad(p); // Only board v22 has buttons for them.
    expect(0);
    auto aspect = [&](int w, int h) {
        RECT rect{}, client{};
        GetClientRect(test_window, &client);
        GetWindowRect(test_window, &rect);
        if (client.right*h != client.bottom*w || rect.right-rect.left != client.right ||
            rect.bottom-rect.top != client.bottom || IsWindowVisible(test_window))
            throw std::runtime_error("incorrect hidden client or borderless bounds");
        for (UINT dpi : {96u, 144u}) {
            for (RECT r : {RECT{0,0,1920,1040}, RECT{-2560,0,0,1440}, RECT{0,0,1366,768}}) {
                const auto b = window.test_bounds(r, dpi);
                if ((b.right-b.left)*h != (b.bottom-b.top)*w ||
                    b.left < r.left || b.right > r.right || b.top < r.top || b.bottom > r.bottom)
                    throw std::runtime_error("incorrect scaled window fit");
            }
        }
    };
    aspect(16, 9);
    key(VK_F11);
    aspect(16, 9);
    key(VK_F2);
    aspect(4, 3);
    key(VK_F2);
    key(VK_F11);
    aspect(16, 9);
    ActivityFrame f;
    f.gpu.present = f.gpu.dreamcast = true;
    f.cpus.push_back({"a.cpu", 16000000, 10, 20});
    f.banks.push_back({"a.ram", 65536, 4096});
    for (int i = 0; i < 40; ++i)
        f.roster.push_back({"chip." + std::to_string(i), "cpu", "test", 16000000});
    std::vector<uint8_t> rgb(640 * 480 * 3, 125);
    for (int i = 0; i < 6; ++i) {
        ++f.publications;
        f.time_ns += 33333333;
        window.activity(f);
        window.present(rgb, 640, 480);
        key(VK_NEXT);
    }
    JsonValue doc;
    window.add_profile(doc);
    const auto &profile = doc.at("host_profile");
    if (profile.at("draws").as_u64() < 6 || profile.at("unique_painted").as_u64() != 6 ||
        !profile.at("panel_ns").as_u64())
        throw std::runtime_error("hidden panel paint timing not reported");
    std::cout << "Hidden 640x480 panel and synthetic XInput passed " << json_canonical(doc) << '\n';
}

// The four buttons and the two motors of board v22.
static void more_buttons_and_motors() {
    BoardPlayWindow window;
    std::string error;
    if (!window.open(error, 16383, true, false, {}, true)) throw std::runtime_error(error);
    auto expect = [&](uint32_t bits) {
        const auto a = window.keys(), b = window.keys(true);
        if (a != bits || b != bits)
            throw std::runtime_error("expected button " + std::to_string(bits) + ", got " + std::to_string(a) +
                                     "/" + std::to_string(b));
    };
    SendMessageW(test_window, WM_SETFOCUS, 0, 0);
    constexpr std::pair<WPARAM, uint32_t> keys[] = {{VK_SHIFT, 1024}, {'B', 2048}, {'C', 4096}, {'Q', 8192}};
    for (const auto &[key, bit] : keys) {
        SendMessageW(test_window, WM_KEYDOWN, key, 0);
        expect(bit);
        expect(bit);
        SendMessageW(test_window, WM_KEYUP, key, 0);
        expect(0);
    }
    constexpr std::pair<WORD, uint32_t> buttons[] = {
        {WORD(XINPUT_GAMEPAD_X), 1024}, {WORD(XINPUT_GAMEPAD_Y), 2048},
        {WORD(XINPUT_GAMEPAD_RIGHT_THUMB), 4096}, {WORD(XINPUT_GAMEPAD_LEFT_THUMB), 8192}};
    XINPUT_GAMEPAD pad{};
    for (const auto &[button, bit] : buttons) {
        pad.wButtons = button;
        window.test_pad(pad);
        expect(bit);
    }
    window.test_pad({});
    expect(0);

    auto motors = [&](uint64_t later, uint32_t word) {
        const auto now = window.test_motors(later);
        if (now != word)
            throw std::runtime_error("expected motors " + std::to_string(word) + ", got " + std::to_string(now));
    };
    motors(0, 0);
    window.motors(0x40ff);
    motors(0, 0x40ff);
    motors(249, 0x40ff);
    motors(1, 0); // They rest a quarter of a second after the last word.
    window.motors(0x0102);
    motors(200, 0x0102);
    window.motors(0x0102);
    motors(200, 0x0102);
    window.test_pad({}, false);
    motors(0, 0);
    window.test_pad({});
    motors(0, 0x0102);
    SendMessageW(test_window, WM_KILLFOCUS, 0, 0);
    motors(0, 0);
    SendMessageW(test_window, WM_SETFOCUS, 0, 0);
    motors(0, 0x0102);
    window.motors(0);
    motors(0, 0);
}

} // namespace boothush::board

int main() {
    try {
        for (uint32_t mask : {511u, 1023u, 8191u, 16383u}) boothush::board::exercise(mask);
        boothush::board::more_buttons_and_motors();
        boothush::board::wide_panel_and_pad();
        std::cout << "Hidden look controls, aliases, focus and legacy masks passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
