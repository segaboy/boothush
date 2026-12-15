/* SPDX-License-Identifier: GPL-2.0-only
 * Tideworks. Freestanding ARM board guest. All input sampling, simulation,
 * visibility, HUD and frame publication run here. v9 and v10 delegate
 * projection and the opaque world and billboard passes to the ST018.
 */
#include "play_sim.h"
#include "pvs_worker.h"

#define W 160
#define H 120
#define VIEW 104
#define FB ((uint32_t *)ARM60_VRAM_BASE)
#define PORT(address) (*(volatile uint32_t *)(address))
#define PALETTE ((const uint32_t *)0x20000)
#define SHEET(id) ((const uint8_t *)0x20400 + (id) * 4096)
#define SINE ((const int32_t *)0x2a400)
#define INVERSE ((const uint32_t *)0x2a800)
#define COLOR(r,g,b) ((r) | ((g)<<8) | ((b)<<16))
#define GOLD COLOR(255,196,69)
#define WHITE COLOR(230,247,240)
#define CYAN COLOR(53,234,216)
#define RED COLOR(251,81,61)
#define NAVY COLOR(11,19,27)

__attribute__((section(".state"))) PlayState player;
__attribute__((section(".visibility"))) volatile uint32_t map_error;
#ifdef TIDEWORKS_3D
#include "render_job.h"
#define shades ((uint32_t (*)[256])SHADE_OFFSET)
#define JOB ((volatile RenderJob *)JOB_OFFSET)
__attribute__((noreturn)) static void level_error(void);
#else
static int depth[W];
static uint32_t shades[4][256];
#endif
static bsp_node_t nodes[5];
static bsp_world_t level;
static uint8_t visible, scratch;
static int old_door;

int32_t play_sin(int angle) { return SINE[angle & 255]; }
int32_t play_cos(int angle) { return play_sin(angle + 64); }
#ifndef TIDEWORKS_3D
static int absval(int a) { return a < 0 ? -a : a; }
static int min(int a,int b) { return a < b ? a : b; }
static int max(int a,int b) { return a > b ? a : b; }
static int reciprocal(int d) { return (int)INVERSE[min(8191, max(1, d))]; }
#endif

static void visibility(void)
{
    /* Three leaves of the level. Opening the portal invalidates the cached
     * visframe even if the viewer has stayed in the intake. */
    uint8_t row;
    int leaf = view_leaf(player.x,player.y,&row);
    if (old_door != player.door) level.oldviewleaf = -1;
    old_door = player.door;
    if (leaf == 1 && !player.door) row &= 1;
    if (quake_mark_leaves(&level, leaf, &row, 1, &visible, 1, &scratch, 1, 0) != PVS_OK)
        visible = 0;
}

#ifdef TIDEWORKS_GPU
#include "gpu_hud.h"

/* Only the camera and drone are interpolated. Never predict input, move a
 * collision hull or change game physics for the intermediate view. */
static void pose(void)
{
    JOB->view_x=player.x; JOB->view_y=player.y;
    JOB->view_z=player.z; JOB->view_yaw=player.yaw;
    JOB->monster_x=player.enemy_x; JOB->monster_y=player.enemy_y;
}

static void halfway(void)
{
    if (!player.ticks) { pose(); return; }  /* Restart snaps to spawn. */
    JOB->view_x=(JOB->view_x+player.x)>>1;
    JOB->view_y=(JOB->view_y+player.y)>>1;
    JOB->view_z=(JOB->view_z+player.z)>>1;
    int delta=((player.yaw-JOB->view_yaw+128)&255)-128;
    JOB->view_yaw=(JOB->view_yaw+delta/2)&255;
    JOB->monster_x=(JOB->monster_x+player.enemy_x)>>1;
    JOB->monster_y=(JOB->monster_y+player.enemy_y)>>1;
}
#else
static void rect(int x,int y,int w,int h,uint32_t color)
{
    for (int j=0; j<h; ++j) {
        uint32_t *p = FB + (y+j)*W + x;
        for (int i=0; i<w; ++i) p[i] = color;
    }
}

/* Packed 3x5 capitals and digits, one row per three bits. */
static const uint32_t letters[] = {
    0x2bed,0x6bae,0x3923,0x6b6e,0x79a7,0x79a4,0x396b,0x5bed,0x7497,
    0x126a,0x5bad,0x4927,0x5f6d,0x5ffd,0x2b6a,0x6ba4,0x2b7b,0x6bad,
    0x79cf,0x7492,0x5b6f,0x5b6a,0x5b7d,0x5aad,0x5a92,0x72a7
};
static const uint32_t digits[] = {
    0x7b6f,0x3497,0x73e7,0x73cf,0x5bc9,0x79cf,0x79ef,0x7249,0x7bef,0x7bcf
};
static void text(int x,int y,const char *s,uint32_t color)
{
    for (; *s; ++s,x+=4) {
        unsigned c = (unsigned char)*s;
        if (c == ' ') continue;
        unsigned bits = c >= 'A' && c <= 'Z' ? letters[c-'A'] :
                        c >= '0' && c <= '9' ? digits[c-'0'] : 0;
        for (int i=0; i<5; ++i)
            for (int j=0; j<3; ++j)
                if (bits & (0x4000u >> (3*i+j))) FB[(y+i)*W + x+j] = color;
    }
}

#ifndef TIDEWORKS_3D
static void walls(int c,int s)
{
    /* Integer grid traversal. The ray is a point on the camera plane, so its
     * depth parameter already measures distance along the forward vector. */
    for (int x=0; x<W; ++x) {
        int lateral = (x-80)*3;
        int dx = c - ((s*lateral)>>8), dy = s + ((c*lateral)>>8);
        int ax = absval(dx), ay = absval(dy);
        int mx = player.x>>8, my = player.y>>8;
        int ix = dx<0 ? -1 : 1, iy = dy<0 ? -1 : 1;
        int u = dx<0 ? player.x&255 : 256-(player.x&255);
        int v = dy<0 ? player.y&255 : 256-(player.y&255);
        int side = 0, dist = 8191, tile = 1, along = 0;
        for (int step=0; step<32; ++step) {
            side = u*ay > v*ax;
            if (side) my += iy;
            else mx += ix;
            tile = play_tile(&player,mx,my);
            if (tile) {
                dist = (int)(((uint32_t)(side ? v : u) * (uint32_t)reciprocal(side ? ay : ax)) >> 12);
                along = side ? player.x + ((dx*dist)>>8) : player.y + ((dy*dist)>>8);
                break;
            }
            if (side) v += 256;
            else u += 256;
        }
        depth[x] = dist;
        int height = max(1,(3*reciprocal(dist))>>7);
        int y0 = (VIEW-height)>>1;
        int start = max(0,y0), end = min(VIEW,y0+height);
        int delta = reciprocal(height)>>6;
        int t = (start-y0)*delta;
        const uint8_t *tex = SHEET(tile-1) + ((along>>2)&63);
        const uint32_t *lut = shades[tile>=4 ? 0 : min(3,side + (dist>>9))];
        uint32_t *pixel = FB + start*W + x;
        for (int y=start; y<end; ++y, t+=delta) {
            *pixel = lut[tex[(t>>2)&4032]];
            pixel += W;
        }
    }
}

static void sprite(int x,int y,int id,int scale,int height,int flash)
{
    int c=play_cos(player.yaw), s=play_sin(player.yaw);
    int dx=x-player.x, dy=y-player.y;
    int z=(dx*c+dy*s)>>8, side=(dy*c-dx*s)>>8;
    if (z < 40 || absval(side)>z+160) return;
    int inv=reciprocal(z);
    int size=max(1,(scale*inv)>>14);
    int mid=80+((side*(inv>>4)*85)>>16);
    int left=mid-(size>>1), top=52+((height*inv)>>14)-(size>>1);
    int du=reciprocal(size)>>6;
    int end=min(VIEW,top+size), bottom=min(W,left+size);
    /* At contact distance a single source texel covers several pixels.
     * Sample vertical pairs once, still testing wall depth in every column.
     * This keeps close encounters inside the input tick's cycle budget. */
    if (size>=128) {
        int start=max(0,top);
        for (int i=max(0,left); i<bottom; ++i) {
            if (depth[i]<=z) continue;
            const uint8_t *tex=SHEET(id)+(((i-left)*du)>>8);
            int v=(start-top)*du;
            uint32_t *out=FB+start*W+i;
            for (int j=start; j<end; j+=2,v+=2*du,out+=2*W) {
                int index=tex[(v>>2)&4032];
                if (index) {
                    uint32_t rgb=flash ? WHITE : PALETTE[index];
                    out[0]=rgb;
                    if (j+1<end) out[W]=rgb;
                }
            }
        }
        return;
    }
    for (int i=max(0,left);i<bottom;++i) {
        if (depth[i] <= z) continue;
        const uint8_t *tex=SHEET(id)+(((i-left)*du)>>8);
        int start=max(0,top), v=(start-top)*du;
        for (int j=start; j<end; ++j,v+=du) {
            int index=tex[(v>>2)&4032];
            if (index) FB[j*W+i]=flash ? WHITE : PALETTE[index];
        }
    }
}

#endif

/* North stays up. Cyan is the player, white indicates the facing direction,
 * and gold follows the current objective. Never reveal an occluded enemy. */
static void chart(void)
{
    const int x=125, y=3;
    rect(x-1,y-1,34,34,NAVY);
    for (int j=0; j<16; ++j)
        for (int i=0; i<16; ++i)
            if (play_tile(&player,i,j))
                rect(x+2*i,y+2*j,2,2,COLOR(57,81,94));
    int i=player.x>>7, j=player.y>>7;
    if (!player.key) rect(x+(KEY_X>>7)-1,y+(KEY_Y>>7)-1,3,3,GOLD);
    else if (!player.door) rect(x+2*DOOR_X,y+2*DOOR_Y,3,3,GOLD);
    else if (player.kills) rect(x+2*EXIT_X,y+2*EXIT_Y,3,3,GOLD);
    if (!player.med && player.hp<100) rect(x+(MED_X>>7),y+(MED_Y>>7),2,2,RED);
    rect(x+i-1,y+j-1,3,3,CYAN);
    int dx=(play_cos(player.yaw)*3+128)>>8, dy=(play_sin(player.yaw)*3+128)>>8;
    rect(x+i+dx,y+j+dy,1,1,WHITE);
}

static void hud(void)
{
    int hp=player.hp;
    uint32_t focus=player.flash ? GOLD : WHITE;
    rect(76,52,3,1,focus); rect(82,52,3,1,focus);
    rect(80,48,1,3,focus); rect(80,54,1,3,focus);
    if (player.flash) {
        rect(78,50,5,5,CYAN); rect(79,51,3,3,WHITE);
    }
    if (player.hurt>10) {
        rect(0,0,160,2,RED); rect(0,2,2,102,RED); rect(158,2,2,102,RED);
    }
    rect(0,104,W,16,NAVY); rect(0,104,160,1,player.hurt ? RED : CYAN);
    rect(4,109,7,3,RED); rect(6,107,3,7,RED);
    char life[4] = {'1','0','0',0};
    if (hp<100) {
        life[0]=' ';
        life[1]=(char)('0'+((hp*205)>>11));
    }
    text(13,108,life,WHITE);
    rect(28,109,50,4,COLOR(40,51,60)); rect(28,109,hp>>1,4,hp>30 ? CYAN : RED);
    text(85,108,player.key ? "KEY" : "   ",GOLD);
    text(110,108,player.kills ? "CLEAR" : "SKIMMER",player.kills ? CYAN : RED);
    chart();
    const char *mission=player.won ? "EXIT ONLINE" : !hp ? "OFFLINE" :
                        !player.key ? "FIND THE KEY" : !player.door ? "SPACE OPEN GATE" :
                        !player.kills ? "F PULSE" :
#ifdef TIDEWORKS_3D
                        player.x<12*256 ? "HEAD EAST" :
                        player.y<7*256 ? "TURN SOUTH" :
                        player.y<10*256 ? "J JUMP BARRIER" :
#endif
                        "SPACE USE EXIT";
    rect(2,2,67,9,NAVY); text(5,4,mission,GOLD);
    if (player.locked) {
        rect(43,72,74,9,NAVY); text(50,74,"ACCESS DENIED",RED);
    }
    if (player.won || hp==0) {
        rect(23,36,114,32,NAVY);
        rect(23,36,114,2,player.won ? CYAN : RED);
        text(42,44,player.won ? "TIDEWORKS COMPLETE" : "SIGNAL LOST",WHITE);
        text(52,56,"R TO RESTART",GOLD);
    }
}

#endif

static void render(void)
{
    visibility();
#ifdef TIDEWORKS_3D
    /* Snapshot ownership passes to the ST018 until it has finished every
     * world store. Neither simulation nor the HUD runs during that interval. */
    uint32_t mask=0, next=JOB->request+1;
    for (int i=1; i<=3; ++i)
        if (nodes[i].visframe==level.visframecount) mask|=1u<<(i-1);
    JOB->leaves=mask;
    JOB->key_x=KEY_X; JOB->key_y=KEY_Y;
    JOB->med_x=MED_X; JOB->med_y=MED_Y;
    uint32_t start=PORT(ARM60_TIMER_US);
    __asm__ volatile ("" ::: "memory");
    JOB->request=next;
    while (JOB->complete!=next) {
        if (PORT(ARM60_TIMER_US)-start>=250000) {
            map_error=30;
            level_error();
        }
        __asm__ volatile ("swi 0" ::: "memory");
    }
    uint32_t elapsed=PORT(ARM60_TIMER_US)-start;
    if (elapsed>JOB->max_render_us) JOB->max_render_us=elapsed;
#else
    /* Textured deck recedes into the distance. Sky and deck darken at
     * the horizon. Use two-pixel strips to fit the ARM instruction budget. */
    int c=play_cos(player.yaw),s=play_sin(player.yaw);
    for (int j=0; j<52; ++j) {
        int d=min(6000,(3*reciprocal(j+1))>>8);
        int u=(player.x<<8)+d*(c+((s*240)>>8));
        int v=(player.y<<8)+d*(s-((c*240)>>8));
        int du=-(d*s*3>>7), dv=d*c*3>>7;
        const uint32_t *lut=shades[min(3,1+(d>>9))];
        uint32_t *a=FB+(51-j)*W, *b=FB+(52+j)*W;
        for (int i=0; i<W; i+=2,u+=du,v+=dv) {
            int off=((u>>10)&63) | ((v>>4)&4032);
            a[i]=a[i+1]=lut[SHEET(5)[off]];
            b[i]=b[i+1]=lut[SHEET(6)[off]];
        }
    }
    walls(c,s);
    if (!player.key && nodes[1].visframe==level.visframecount)
        sprite(KEY_X,KEY_Y,8,176,46,0);
    if (!player.med && player.hp<100 && nodes[2].visframe==level.visframecount)
        sprite(MED_X,MED_Y,9,160,78,0);
    if (player.enemy_hp && nodes[2].visframe==level.visframecount)
        sprite(player.enemy_x,player.enemy_y,7,300,0,player.enemy_flash);
#endif
#ifdef TIDEWORKS_GPU
    gpu_hud(&player);
#else
    hud();
#endif
}

__attribute__((noreturn))
static void level_error(void)
{
#ifdef TIDEWORKS_GPU
    gpu_error(map_error);
#else
    rect(0,0,W,H,NAVY);
    text(42,58,map_error==30 ? "RENDER TIMEOUT" :
         map_error>=20 ? "INVALID SURFACES" :
         map_error>=13 ? "INVALID GAME RULES" : "INVALID LEVEL DATA",RED);
#endif
    __asm__ volatile ("" ::: "memory");
    PORT(ARM60_FRAME_PUBLISH)=0;
    for (;;) __asm__ volatile ("swi 0");
}

static void enter_world(void)
{
#ifdef TIDEWORKS_GPU
    gpu_init();
    gpu_hud_init();
#endif
    map_error=(unsigned)load_map();
    if (!map_error) map_error=(unsigned)load_progs();
    if (map_error) level_error();
    play_init(&player);
    if (map_error) level_error();
    for (int i=0; i<5; ++i) nodes[i].parent_index=i==4 ? -1 : 4;
    level.nodes=nodes; level.numnodes=5; level.numleafs=3; level.oldviewleaf=-1;
#ifndef TIDEWORKS_GPU
    for (int i=0;i<256;++i) {
        uint32_t color=PALETTE[i];
        shades[0][i]=color;
        uint32_t half=(color&0xfefefeu)>>1;
        shades[1][i]=half+((color&0xfcfcfcu)>>2);
        shades[2][i]=half;
        shades[3][i]=half-((color&0xfcfcfcu)>>2);
    }
#endif
}

__attribute__((section(".text.entry"),noreturn))
void boot(void)
{
#ifdef TIDEWORKS_CAMPAIGN
    player.stage=STAGE_NUMBER==1;
    *(volatile uint8_t *)(ARM60_GENESIS_RAM_BASE+0x600)=2*player.stage;
#endif
    enter_world();
    uint32_t frame=0, due=0;
#ifdef TIDEWORKS_3D
    due=START_US;
#endif
    for (;;) {
        while ((int32_t)(PORT(ARM60_TIMER_US)-due)<0)
            __asm__ volatile ("swi 0" ::: "memory");
#ifdef TIDEWORKS_GPU
        pose();
        if (frame && !(frame&1)) {
#else
        if (frame) {
#endif
            int hp=player.hp,key=player.key,won=player.won;
            uint32_t keys=PORT(ARM60_PLAY_CONTROLS);
#ifdef TIDEWORKS_CAMPAIGN
            /* Wait for a fresh Space, so holding Use on an exit leaves
             * the score card up. Stop issuing jobs while replacing data.
             * Three polls are reserved for the level change. */
            if (won && (keys & ~player.last_keys & 64) && !(keys&256)) {
                uint32_t start=PORT(ARM60_TIMER_US);
                player.first_ticks=player.stage ? 0 : player.ticks;
                player.stage^=1;
                *(volatile uint8_t *)(ARM60_GENESIS_RAM_BASE+0x600)=2*player.stage;
                enter_world();
                player.last_keys=keys;
                player.load_us=PORT(ARM60_TIMER_US)-start;
                due+=3*66667;
                while ((int32_t)(PORT(ARM60_TIMER_US)-due)<0)
                    __asm__ volatile ("swi 0" ::: "memory");
                hp=player.hp; key=player.key;
                pose();
            } else
#endif
            play_step(&player,keys);
            if (map_error) level_error();
#ifdef TIDEWORKS_GPU
            halfway();
#endif
            int effect=player.won&&!won ? 4 : player.hp<hp ? 3 : player.flash==2 ? 2 :
#ifdef TIDEWORKS_CAMPAIGN
                       player.pad_notice==18 ? 1 :
#endif
                       player.key>key || (player.hp>hp && player.ticks) ? 1 : 0;
            volatile uint8_t *sound=(volatile uint8_t *)(ARM60_GENESIS_RAM_BASE+0x601);
            if (effect && !*sound) *sound=(uint8_t)effect;
        }
        unsigned cue=player.door;
#ifdef TIDEWORKS_CAMPAIGN
        cue+=2*player.stage;
#endif
        *(volatile uint8_t *)(ARM60_GENESIS_RAM_BASE+0x600)=cue;
        render();
        __asm__ volatile ("" ::: "memory");
        PORT(ARM60_FRAME_PUBLISH)=++frame;
#ifdef TIDEWORKS_GPU
        uint32_t cost=PORT(ARM60_TIMER_US)-due;
        if (cost>JOB->max_frame_us) JOB->max_frame_us=cost;
        due+=(frame&1) ? 33333 : 33334;
#else
        due+=66667;
#endif
        /* Never burst through stale input polls to repay missed deadlines. */
        uint32_t now=PORT(ARM60_TIMER_US);
        if ((int32_t)(now-due)>0) {
#ifdef TIDEWORKS_3D
            ++JOB->late_frames;
#endif
            due=now;
        }
    }
}
