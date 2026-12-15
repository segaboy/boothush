/* SPDX-License-Identifier: GPL-2.0-only
 * One synchronized update through the existing bidirectional cartridge
 * bridges. The 68000 forwards bytes between Genesis RAM and each worker.
 */
#include "play_sim.h"

#define BRIDGE ((volatile uint8_t *)(ARM60_GENESIS_RAM_BASE+0x610))
#define TIMER (*(volatile uint32_t *)ARM60_TIMER_US)
static unsigned tag;

static void update(PlayState *s, int pad, int tick, int target)
{
    tag=(tag^128)|64;
    BRIDGE[0]=tag|pad;
    BRIDGE[1]=tag|tick;
    BRIDGE[2]=tag|target;
    uint32_t start=TIMER;
    int values[3];
    for (int i=0;i<3;i++) {
        while ((BRIDGE[i+4]&192)!=tag) {
            if (TIMER-start>=20000) { map_error=31+i; return; }
            __asm__ volatile ("swi 0" ::: "memory");
        }
        values[i]=BRIDGE[i+4]&63;
    }
    if (values[0]>3 || values[1]>=60 || values[2]>45) { map_error=34; return; }
    if (tick && values[0]!=s->circuits) s->pad_notice=18;
    s->circuits=values[0];
    s->phase=values[1];
    s->charge=values[2];
    ++s->transfers;
}

void relay_reset(PlayState *s)
{
    update(s,0,0,0);
}

static void damage(PlayState *s)
{
    if (s->hurt) return;
    s->hurt=15;
    s->hp=s->hp>20 ? s->hp-20 : 0;
}

void relay_tick(PlayState *s,int tracking)
{
    int tile=relay_tile(s->x>>8,s->y>>8);
    s->on_grid=s->grounded && tile==3;
    if (s->pad_notice) --s->pad_notice;
    int pad=s->grounded && tile<3 ? tile : 0;
    update(s,4|pad,1,tracking ? 2 : 1);
    if (map_error) return;
    if (s->on_grid && s->phase>=48 && !s->hurt) {
        damage(s);
        ++s->floor_hits;
    }
    if (s->charge==45) {
        ++s->shots;
        damage(s);
    }
}
