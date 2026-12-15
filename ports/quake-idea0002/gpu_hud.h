/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef TIDEWORKS_GPU_HUD_H
#define TIDEWORKS_GPU_HUD_H

#include "play_sim.h"

/* ARM60 startup. Set up the display and textures, then load the font
 * before validating the level so errors are also legible. */
void gpu_init(void);
void gpu_hud_init(void);
void gpu_hud(const PlayState *p);
void gpu_error(unsigned code);

#endif
