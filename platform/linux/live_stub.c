/* SPDX-License-Identifier: GPL-3.0-or-later
 * Linux builds are headless: every live-window entry point reports "unavailable". The CLI treats a
 * NULL window as an error, so --live, --window-mouse and the PC keyboard window do not run here.
 * Scheduled guest input (--mouse-motion, --mouse-button, --key) never uses these functions. */
#include <stddef.h>
#include <string.h>
#include "mac_live_window.h"

mac_live_window *mac_live_window_create(unsigned scale, bool visible) { (void)scale; (void)visible; return NULL; }
void mac_live_window_destroy(mac_live_window *window) { (void)window; }
mac_live_status mac_live_window_pump(mac_live_window *window) { (void)window; return MAC_LIVE_CLOSED; }
bool mac_live_window_next_event(mac_live_window *window, mac_live_event *event) { (void)window; (void)event; return false; }
bool mac_live_window_inject(mac_live_window *window, unsigned x, unsigned y, unsigned action) { (void)window; (void)x; (void)y; (void)action; return false; }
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
