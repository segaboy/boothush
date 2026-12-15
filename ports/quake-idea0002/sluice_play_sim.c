/* Tideworks, an original 15 Hz guest level for The Sluice.
 * The intake and dry well lie west of the locked pump hall. Its southeast
 * channel leads to the spillway. Positions and directions have 8 fraction bits.
 */
#include "play_sim.h"

#define GRID ((const char *)(0x38000+WORLD_OFFSET))

enum { FORWARD = 1, BACK = 2, LEFT = 4, RIGHT = 8, TURN_L = 16, TURN_R = 32,
       USE = 64, PULSE = 128, RESTART = 256 };

#ifdef TIDEWORKS_3D
enum { JUMP = 512, CEILING = 384, BODY = 152, STEP = 32, LIFT = 48, GRAVITY = 7 };
#endif

int play_tile(const PlayState *s, int x, int y)
{
    if ((unsigned)x >= 16 || (unsigned)y >= 16) return 1;
    int c = GRID[y*16+x];
    if (c=='.' || (c=='4' && s->door)) return 0;
    return c>='1' && c<='5' ? c-'0' : 1;
}

void play_init(PlayState *s)
{
    s->x = origins[0];
    s->y = origins[1];
    s->yaw = 0;
    s->hp = 100;
    s->key = s->door = s->kills = s->won = 0;
    s->enemy_x = origins[2];
    s->enemy_y = origins[3];
    s->enemy_hp = 2;
    s->enemy_dir = 1;
    s->ticks = s->hurt = s->flash = s->enemy_flash = 0;
    s->cooldown = s->locked = s->med = 0;
    s->last_keys = 0;
#ifdef TIDEWORKS_3D
    /* Spawn origins are cell centers, clear of adjoining risers. */
    s->z = s->max_z = floor_height(s->x, s->y);
    s->grounded = 1;
    s->vz = s->jumps = s->landings = s->blocked_step = 0;
#endif
#ifdef TIDEWORKS_CAMPAIGN
    s->circuits=s->phase=s->charge=0;
    s->on_grid=s->floor_hits=s->shots=s->pulse_hits=0;
    s->transfers=s->pad_notice=0;
    if (s->stage) {
        s->enemy_hp=4;
        relay_reset(s);
    }
#endif
}

static int magnitude(int d) { return d < 0 ? -d : d; }

static int close_to(const PlayState *s, int x, int y, int radius)
{
    int dx = x - s->x, dy = y - s->y;
    return dx * dx + dy * dy <= radius * radius;
}

/* A square hull smaller than one cell can touch at most four cells. Test
 * each axis separately so a step into a wall can slide along its face.
 * The maximum component of a step is 48, smaller than the hull radius.
 */
static int blocked(const PlayState *s, int x, int y)
{
    int x0 = (x - 52) >> 8, x1 = (x + 52) >> 8;
    int y0 = (y - 52) >> 8, y1 = (y + 52) >> 8;
    if (!s->door && x0<=DOOR_X && x1>=DOOR_X && y0<=DOOR_Y && y1>=DOOR_Y) return 1;
    return hull_contents(x-52,y-52)!=-1 || hull_contents(x+52,y-52)!=-1 ||
           hull_contents(x-52,y+52)!=-1 || hull_contents(x+52,y+52)!=-1;
}

static void slide(const PlayState *s, int *x, int *y, int dx, int dy)
{
    if (dx && !blocked(s, *x + dx, *y)) *x += dx;
    if (dy && !blocked(s, *x, *y + dy)) *y += dy;
}

#ifdef TIDEWORKS_3D
/* Fixed-step adaptation of the dry-walk path of WinQuake/sv_phys.c
 * (SV_Physics_Client, SV_AddGravity, SV_WalkMove), id Software 1996-1997,
 * GPL-2.0, commit bf4ac424ce754894ac8f1dae6a3981954bc9852d. Gravity
 * precedes movement and stair assistance requires prior ground contact.
 * The guest uses integral, axis-aligned floor faces and a level ceiling.
 * A footprint test replaces swept hull traces and slope classification.
 * The jump impulse and dimensions are specific to this level.
 */
static int support(int x, int y)
{
    int z = floor_height(x-52, y-52);
    int other = floor_height(x+52, y-52);
    if (other > z) z = other;
    other = floor_height(x-52, y+52);
    if (other > z) z = other;
    other = floor_height(x+52, y+52);
    return other > z ? other : z;
}

static void walk_axis(PlayState *s, int x, int y, int reach)
{
    if (blocked(s, x, y)) return;
    int floor = support(x, y);
    if (floor > reach || floor > CEILING - BODY) {
        s->blocked_step = 1;
        return;
    }
    s->x = x;
    s->y = y;
}

static void walk(PlayState *s, int dx, int dy, uint32_t pressed)
{
    s->blocked_step = 0;
    if (s->grounded && (pressed & JUMP)) {
        s->grounded = 0;
        s->vz = LIFT;
        ++s->jumps;
    }
    s->vz -= GRAVITY;
    int feet = s->z + s->vz;
    if (feet >= CEILING - BODY) {
        feet = CEILING - BODY;
        s->vz = 0;
    }

    /* A descending body can land on a surface it cleared. While rising,
     * its feet must reach the top before the leading edge can enter.
     * Both axes share one step budget, even on a diagonal. */
    int reach = s->grounded ? s->z + STEP : (feet > s->z ? feet : s->z);
    if (dx) walk_axis(s, s->x + dx, s->y, reach);
    if (dy) walk_axis(s, s->x, s->y + dy, reach);
    int floor = support(s->x, s->y);
    if (feet <= floor) {
        if (!s->grounded) ++s->landings;
        s->grounded = 1;
        feet = floor;
        s->vz = 0;
    } else {
        s->grounded = 0;
    }
    s->z = feet;
    if (feet > s->max_z) s->max_z = feet;
}
#endif

/* First solid cell along a segment from the player's center. Compare
 * crossing times by cross multiplication. A ray through a grid corner
 * cannot pass through either of its two adjacent solid cells.
 */
static int trace(const PlayState *s, int dx, int dy)
{
    int x = s->x >> 8, y = s->y >> 8;
    int end_x = (s->x + dx) >> 8, end_y = (s->y + dy) >> 8;
    int sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1;
    int ax = magnitude(dx), ay = magnitude(dy);
    int tx = (dx < 0 ? s->x & 255 : 256 - (s->x & 255)) * ay;
    int ty = (dy < 0 ? s->y & 255 : 256 - (s->y & 255)) * ax;
    while (x != end_x || y != end_y) {
        int cross_x = x != end_x && (y == end_y || tx <= ty);
        int cross_y = y != end_y && (x == end_x || ty <= tx);
        if (cross_x && cross_y) {
            int tile = play_tile(s, x + sx, y);
            if (tile) return tile;
            tile = play_tile(s, x, y + sy);
            if (tile) return tile;
        }
        if (cross_x) { x += sx; tx += ay * 256; }
        if (cross_y) { y += sy; ty += ax * 256; }
        int tile = play_tile(s, x, y);
        if (tile) return tile;
    }
    return 0;
}

static int chase_step(int d)
{
    return d < -16 ? -16 : d > 16 ? 16 : d;
}

static void skimmer(PlayState *s, int c, int sn, int pulse)
{
    int dx = s->enemy_x - s->x, dy = s->enemy_y - s->y;
    int visible = s->door && !trace(s, dx, dy);
    int ahead = dx * c + dy * sn;
    int side = magnitude(dy * c - dx * sn);
    if (pulse && visible && ahead > 0 && side <= 80 * 256 + ahead / 8) {
        s->enemy_flash = 3;
#ifdef TIDEWORKS_CAMPAIGN
        if (s->stage) ++s->pulse_hits;
#endif
        if (--s->enemy_hp == 0) {
            s->kills = 1;
            s->locked = 0;
            return;
        }
    }
#ifdef TIDEWORKS_CAMPAIGN
    if (s->stage) return; /* The Relay sentry holds its position. */
#endif
    if (!visible) {
        /* Guard the gate's sight line even if the player waits at spawn.
         * After a chase, reverse at a wall when the player leaves view. */
        if (!s->door) {
            if (s->enemy_y >= origins[3]+128) s->enemy_dir = -1;
            if (s->enemy_y <= origins[3]-128) s->enemy_dir = 1;
        }
        int old_y = s->enemy_y;
        slide(s, &s->enemy_x, &s->enemy_y, 0, s->enemy_dir * 12);
        if (old_y == s->enemy_y) s->enemy_dir = -s->enemy_dir;
    } else if (!close_to(s, s->enemy_x, s->enemy_y, 132)) {
        slide(s, &s->enemy_x, &s->enemy_y, chase_step(-dx), chase_step(-dy));
    } else if (!s->hurt) {
        s->hp -= 20;
        s->hurt = 15;
    }
}

void play_step(PlayState *s, uint32_t keys)
{
    uint32_t pressed = keys & ~s->last_keys;
    if (pressed & RESTART) play_init(s);
    s->last_keys = keys;
    if ((pressed & RESTART) || s->won || !s->hp) return;

    s->ticks = (s->ticks + 1u) & 0x7fffffffu;
    if (s->hurt) --s->hurt;
    if (s->flash) --s->flash;
    if (s->enemy_flash) --s->enemy_flash;
    if (s->cooldown) --s->cooldown;
    if (s->locked) --s->locked;

    s->yaw = (s->yaw + 4 * (!!(keys & TURN_R) - !!(keys & TURN_L))) & 255;
    int c = play_cos(s->yaw), sn = play_sin(s->yaw);
    int forward = !!(keys & FORWARD) - !!(keys & BACK);
    int right = !!(keys & RIGHT) - !!(keys & LEFT);
    int step = forward && right ? 34 : 48;
#ifdef TIDEWORKS_3D
    walk(s, step * (forward * c - right * sn) / 256,
            step * (forward * sn + right * c) / 256, pressed);
#else
    slide(s, &s->x, &s->y, step * (forward * c - right * sn) / 256,
                            step * (forward * sn + right * c) / 256);
#endif

    if (interaction(s,close_to(s, KEY_X, KEY_Y, 144),0)&1) {
        s->key = 1;
        s->locked = 0;
    }
    if (!s->med && s->hp < 100 && close_to(s, MED_X, MED_Y, 144)) {
        s->med = 1;
        s->hp = s->hp > 60 ? 100 : s->hp + 40;
    }
    int pulse = (keys & PULSE) && !s->cooldown;
    if (pulse) { s->flash = 2; s->cooldown = 5; }
    if (s->enemy_hp) skimmer(s, c, sn, pulse);
#ifdef TIDEWORKS_CAMPAIGN
    if (s->stage) {
        int tracking=s->enemy_hp && s->door && !trace(s,s->enemy_x-s->x,s->enemy_y-s->y);
        relay_tick(s,tracking);
        if (map_error) return;
    }
#endif
    if ((keys & USE) && s->hp) {
        int tile = trace(s, c + c / 4, sn + sn / 4);
        if (tile == 4 || tile == 5) {
            int flags=interaction(s,0,tile);
            if (flags&1) s->door=1;
            if (flags&2) s->won=1;
            if (flags&4) s->locked=20;
        }
    }
}
