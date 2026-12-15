/* Original Sluice guest simulation. Coordinates are Q8 tiles, angles wrap at 256. */
#ifndef SLUICE_PLAY_SIM_H
#define SLUICE_PLAY_SIM_H

#include <stdint.h>

extern int origins[12];
#define KEY_X origins[4]
#define KEY_Y origins[5]
#define MED_X origins[6]
#define MED_Y origins[7]
#define DOOR_X (origins[8]>>8)
#define DOOR_Y (origins[9]>>8)
#define EXIT_X (origins[10]>>8)
#define EXIT_Y (origins[11]>>8)

int load_entities(const char *text, unsigned size, int *xy);

typedef struct PlayState {
    int32_t x, y, yaw, hp, key, door, kills, won;
    int32_t enemy_x, enemy_y, enemy_hp, ticks;
    int32_t enemy_dir, hurt, flash, enemy_flash, cooldown, locked, med;
    uint32_t last_keys;
#ifdef TIDEWORKS_3D
    /* Preserve the 80-byte v8 telemetry prefix. z measures the feet in Q8
     * tiles. vz is displacement per tick, blocked_step is a one-poll flag. */
    int32_t z, vz, grounded, jumps, landings, blocked_step, max_z;
#ifdef TIDEWORKS_CAMPAIGN
    int32_t stage, circuits, phase, charge, on_grid, floor_hits, shots, pulse_hits;
    uint32_t load_us, transfers, first_ticks, pad_notice;
#endif
#endif
} PlayState;

#ifdef TIDEWORKS_CAMPAIGN
extern PlayState player;
#define WORLD_OFFSET (player.stage ? 0x80000u : 0u)
#define STAGE_NUMBER (*(volatile uint32_t *)0x1013c)
void relay_reset(PlayState *s);
void relay_tick(PlayState *s, int tracking);
static inline int relay_tile(int x,int y)
{
    if (y==7 && x==9) return 1;
    if (y==7 && x==13) return 2;
    if (y==8 && x>=8 && x<=14) return 3;
    return 0;
}
#else
#define WORLD_OFFSET 0u
#endif

int load_map(void);
#ifdef TIDEWORKS_3D
int floor_height(int x, int y);
#endif
extern volatile uint32_t map_error;
int load_progs(void);
int interaction(const PlayState *s, int touch, int tile);
int hull_contents(int x, int y);
int view_leaf(int x, int y, uint8_t *row);
int32_t play_cos(int angle);
int32_t play_sin(int angle);
void play_init(PlayState *s);
void play_step(PlayState *s, uint32_t keys);
int play_tile(const PlayState *s, int x, int y);

#endif
