/* SPDX-License-Identifier: GPL-3.0-or-later
 * Linux builds are headless. Visible live windows and the PC keyboard window are unavailable. The hidden
 * Macintosh test window used by --window-mouse is modelled in memory: it carries no OS window, but turns
 * the same logical primary-button and pointer events into the same guest-pixel motion and button samples
 * as the Windows window procedure does for a 512x342 client area at scale one, with the same acceptance
 * rules, anchoring and 512-event queue. Scheduled guest input (--mouse-motion, --mouse-button, --key)
 * never uses these functions. */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "mac_live_window.h"

struct mac_live_window {
    mac_live_event events[512];
    size_t next, count;
    bool pressed, anchored, overflow;
    int guest_x, guest_y;
};

static void enqueue(mac_live_window *window, mac_live_event event)
{
    const size_t capacity = sizeof window->events / sizeof window->events[0];
    if (window->count == capacity) {
        window->overflow = true;
        return;
    }
    window->events[(window->next + window->count) % capacity] = event;
    ++window->count;
}

static void change_button(mac_live_window *window, bool down)
{
    if (window->pressed != down) {
        window->pressed = down;
        enqueue(window, (mac_live_event){0, 0, true, down});
    }
}

/* The in-bounds case of the Windows pointer_position: clamping is a no-op for validated coordinates. */
static void pointer_position(mac_live_window *window, int x, int y)
{
    if (window->anchored && (x != window->guest_x || y != window->guest_y))
        enqueue(window, (mac_live_event){x - window->guest_x, y - window->guest_y, false, window->pressed});
    window->guest_x = x;
    window->guest_y = y;
    window->anchored = true;
}

/* Only the hidden window at scale one exists; a visible or scaled window is unavailable here. */
mac_live_window *mac_live_window_create(unsigned scale, bool visible)
{
    if (visible || scale != 1u) return NULL;
    return calloc(1, sizeof(mac_live_window));
}
void mac_live_window_destroy(mac_live_window *window) { free(window); }
mac_live_status mac_live_window_pump(mac_live_window *window)
{
    return window && window->overflow ? MAC_LIVE_INPUT_OVERFLOW : window ? MAC_LIVE_RUNNING : MAC_LIVE_CLOSED;
}
bool mac_live_window_next_event(mac_live_window *window, mac_live_event *event)
{
    if (!window || !event || window->count == 0) return false;
    *event = window->events[window->next];
    window->next = (window->next + 1) % (sizeof window->events / sizeof window->events[0]);
    --window->count;
    return true;
}
/* Actions: 0 move, 1 press, 2 move with the button held, 3 release. Mirrors WM_MOUSEMOVE, WM_LBUTTONDOWN
 * and WM_LBUTTONUP for a window that always accepts input. */
bool mac_live_window_inject(mac_live_window *window, unsigned x, unsigned y, unsigned action)
{
    if (!window || x >= MAC128K_FRAME_WIDTH || y >= MAC128K_FRAME_HEIGHT || action > 3) return false;
    if ((action == 0 || action == 1) ? window->pressed : !window->pressed) return false;
    if (action == 1) {
        pointer_position(window, (int)x, (int)y);
        change_button(window, true);
    } else if (action == 3) {
        pointer_position(window, (int)x, (int)y);
        change_button(window, false);
    } else {
        if (window->pressed && action != 2) {
            window->anchored = false;
            change_button(window, false);
        }
        pointer_position(window, (int)x, (int)y);
    }
    return !window->overflow;
}
void mac_live_window_present(mac_live_window *window, const uint8_t frame[MAC128K_FRAME_SIZE]) { (void)window; (void)frame; }
bool mac_live_window_enable_pointer_log(mac_live_window *window) { (void)window; return false; }
const mac_live_pointer_sample *mac_live_window_pointer_log(const mac_live_window *window, uint32_t *count, uint64_t *dropped)
{ (void)window; if (count) *count = 0; if (dropped) *dropped = 0; return NULL; }
bool mac_live_window_relative_mode(mac_live_window *window, bool enabled) { (void)window; (void)enabled; return false; }
bool mac_live_window_relative_options(mac_live_window *window, bool enabled, bool confine) { (void)window; (void)enabled; (void)confine; return false; }
bool mac_live_window_relative_gain(mac_live_window *window, unsigned percent) { (void)window; (void)percent; return false; }
mac_live_pointer_state mac_live_window_pointer_state(const mac_live_window *window)
{ (void)window; mac_live_pointer_state state; memset(&state, 0, sizeof state); state.failure = "live windows are not available on Linux"; return state; }
bool mac_live_window_inject_relative(mac_live_window *window, int32_t dx, int32_t dy) { (void)window; (void)dx; (void)dy; return false; }
bh_live_window *bh_live_window_create(bh_live_profile profile, unsigned scale, bool visible) { (void)profile; (void)scale; (void)visible; return NULL; }
void bh_live_window_present_rgb(bh_live_window *window, const uint8_t *rgb) { (void)window; (void)rgb; }
bool bh_live_window_next_key(bh_live_window *window, bh_live_key *key) { (void)window; (void)key; return false; }
size_t bh_live_window_pending_keys(const bh_live_window *window) { (void)window; return 0; }
unsigned bh_live_window_focus_losses(const bh_live_window *window) { (void)window; return 0; }
