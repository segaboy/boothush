/* SPDX-License-Identifier: GPL-2.0-only
 * Tideworks display setup and instrument panel. World
 * rendering owns rows 0..207 and must restore its own texture page.
 */
#include "gpu_hud.h"

#define GP0 (*(volatile uint32_t *)PS1_GPU_BASE)
#define GP1 (*(volatile uint32_t *)(PS1_GPU_BASE+4))
#define RGB(r,g,b) ((r) | ((g)<<8) | ((b)<<16))
enum {
    INK=RGB(6,13,22), DECK=RGB(13,28,39), RAIL=RGB(37,63,76),
    STEEL=RGB(76,106,118), PALE=RGB(162,198,204), WHITE=RGB(240,251,245),
    CYAN=RGB(59,232,215), GOLD=RGB(255,199,77), RED=RGB(255,94,74)
};

/* Original 5x7 lettering. Rows start at bit 4. Digits precede capitals. */
static const unsigned char font[36][7] = {
    {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14}, {14,17,1,2,4,8,31},
    {30,1,1,14,1,1,30}, {2,6,10,18,31,2,2}, {31,16,16,30,1,1,30},
    {6,8,16,30,17,17,14}, {31,1,2,4,8,8,8}, {14,17,17,14,17,17,14},
    {14,17,17,15,1,2,12},
    {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30}, {15,16,16,16,16,16,15},
    {30,17,17,17,17,17,30}, {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
    {15,16,16,23,17,17,15}, {17,17,17,31,17,17,17}, {14,4,4,4,4,4,14},
    {7,2,2,2,2,18,12}, {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17}, {17,25,25,21,19,19,17}, {14,17,17,17,17,17,14},
    {30,17,17,30,16,16,16}, {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
    {15,16,16,14,1,1,30}, {31,4,4,4,4,4,4}, {17,17,17,17,17,17,14},
    {17,17,17,17,17,10,4}, {17,17,17,21,21,27,17}, {17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4}, {31,1,2,4,8,16,31}
};

static uint32_t xy(unsigned x, unsigned y) { return x | (y<<16); }

static unsigned opaque(unsigned rgb)
{
    unsigned c=((rgb>>3)&31) | ((rgb>>6)&0x3e0) | ((rgb>>9)&0x7c00);
    return c ? c : 0x8000;  /* A zero texel would punch a hole in the wall. */
}

void gpu_init(void)
{
    GP1=0; GP1=0x08000001; GP1=0x05000000; GP1=0x03000000;
    GP0=0xe3000000; GP0=0xe403bd3f; GP0=0xe5000000; GP0=0xe6000000;

    /* Four 8-bit indices per ARM word, two per VRAM word. Keep the
     * sheets at independent 64-word texture page boundaries. */
    const uint32_t *src=(const uint32_t *)0x20400;
    for (unsigned id=0;id<10;++id) {
        GP0=0xa0000000; GP0=xy(id*64,256); GP0=xy(32,64);
        for (unsigned i=0;i<1024;++i) GP0=*src++;
    }

    const uint32_t *palette=(const uint32_t *)0x20000;
    for (unsigned row=0;row<2;++row) {
        GP0=0xa0000000; GP0=xy(0,240+row); GP0=xy(256,1);
        for (unsigned i=0;i<256;i+=2) {
            unsigned lo=row && !i ? 0 : opaque(palette[i]);
            GP0=lo | (opaque(palette[i+1])<<16);
        }
    }

    /* Direct-color hazard stripes repeat every sixteen pixels. */
    const unsigned dark=opaque(RGB(30,35,45)), gold=opaque(GOLD);
    GP0=0xa0000000; GP0=xy(640,256); GP0=xy(64,64);
    for (unsigned y=0;y<64;++y) {
        for (unsigned x=0;x<64;x+=2) {
            unsigned lo=(x+y)&8 ? gold : dark;
            unsigned hi=(x+y+1)&8 ? gold : dark;
            GP0=lo | (hi<<16);
        }
    }
}

void gpu_hud_init(void)
{
    /* A0h CPU-to-VRAM, two pixels per word. RGB555 (16,16,16) gives
     * unit modulation with GP0 64h. A zero texel leaves the scene intact. */
    const unsigned dot = 0x4210;
    GP0=0xa0000000; GP0=xy(768,256); GP0=xy(6,252);
    for (int g=0;g<36;++g) {
        const volatile unsigned char *rows=font[g];
        for (int y=0;y<7;++y) {
            unsigned b=rows[y];
            GP0=(b&16 ? dot : 0) | (b&8 ? dot<<16 : 0);
            GP0=(b&4  ? dot : 0) | (b&2 ? dot<<16 : 0);
            GP0=b&1 ? dot : 0;
        }
    }
    GP0=0xa0000000; GP0=xy(774,256); GP0=xy(10,140);
    for (int g=0;g<10;++g) {
        const volatile unsigned char *rows=font[g];
        for (int y=0;y<14;++y) {
            unsigned b=rows[y>>1];
            for (unsigned bit=16;bit;bit>>=1) GP0=b&bit ? dot | (dot<<16) : 0;
        }
    }
}

static void page(void)
{
    GP0=0xe2000000;             /* No texture window. */
    GP0=0xe100011c;             /* Direct color page at (768,256). */
}

static void rect(int x,int y,int w,int h,unsigned color)
{
    GP0=0x60000000 | color; GP0=xy(x,y); GP0=xy(w,h);
}

static void glyph(int x,int y,unsigned id,int large,unsigned color)
{
    GP0=0x64000000 | color; GP0=xy(x,y);
    GP0=large ? 6 + id*14*256 : id*7*256;
    GP0=large ? xy(10,14) : xy(5,7);
}

static void text(int x,int y,const char *s,unsigned color)
{
    for (;*s;++s,x+=6) {
        unsigned c=*s;
        if (c!=' ') glyph(x,y,c>='A' ? c-'A'+10 : c-'0',0,color);
    }
}

/* Right-aligned decimal for the bounded health, elevation and error codes. */
static void number(int x,int y,unsigned n,int large,unsigned color)
{
    unsigned hundreds=(n*41)>>12;
    n-=100*hundreds;
    unsigned tens=(n*205)>>11;
    int advance=large ? 12 : 6;
    if (hundreds) glyph(x,y,hundreds,large,color);
    if (hundreds || tens) glyph(x+advance,y,tens,large,color);
    glyph(x+2*advance,y,n-10*tens,large,color);
}

static void instruments(const PlayState *p)
{
    unsigned health=p->hp>30 ? CYAN : RED;
    unsigned key=p->key ? GOLD : STEEL;
    rect(0,208,320,32,INK);
    rect(0,209,320,1,p->hurt ? RED : CYAN);
    rect(0,211,320,27,DECK);
    rect(0,238,320,1,RAIL);
    for (int x=125;x<=249;x+=62) {
        rect(x,213,1,23,INK);
        rect(x+1,213,1,23,RAIL);
    }

    rect(8,222,14,5,RED); rect(13,217,4,15,RED);
    number(25,218,p->hp,1,p->hp>30 ? WHITE : RED);
    text(67,215,"LIFE",PALE);
    for (int i=0;i<5;++i) {
        int x=67+i*10, lit=p->hp>i*20;
        rect(x,226,8,6,lit ? health : RAIL);
        if (lit) rect(x,226,8,1,PALE);
    }

    /* Key silhouette and the two vanes of the skimmer. */
    rect(133,220,9,9,key); rect(135,222,5,5,DECK);
    rect(142,223,9,2,key); rect(146,225,2,3,key); rect(149,225,2,2,key);
    text(157,215,"KEY",PALE);
    text(157,226,p->key ? "HELD" : "NONE",p->key ? GOLD : WHITE);
    unsigned target=p->kills ? CYAN : RED;
    rect(194,220,3,7,target); rect(204,220,3,7,target);
    rect(197,223,7,6,target); rect(199,224,3,2,INK);
    text(213,215,"KILLS",PALE);
    text(213,226,p->kills ? "1" : "0",p->kills ? CYAN : WHITE);
    rect(223,229,18,1,RAIL);

    text(257,215,"HEIGHT",PALE);
    number(257,226,p->z,0,WHITE);
    if (!p->grounded) text(280,226,"AIR",GOLD);
    for (int i=0;i<8;++i)
        rect(302,231-2*i,10,1,p->z>32*i ? GOLD : RAIL);
}

/* North-up chart. Merge wall runs to bound GP0 traffic, even on a
 * checkerboard. Only objective and aid locations are marked. Never
 * disclose a skimmer's location through an occluding wall. */
static void chart(const PlayState *p)
{
    const int x=263, y=9;
    rect(x-4,y-4,56,56,INK); rect(x-3,y-3,54,54,RAIL);
    rect(x-2,y-2,52,52,DECK);
    for (int j=0;j<16;++j) {
        int first=0;
        for (int i=0;i<=16;++i) {
            if (i<16 && play_tile(p,i,j)) continue;
            if (i>first) rect(x+3*first,y+3*j,3*(i-first),3,STEEL);
            first=i+1;
        }
    }
    rect(x+22,y-3,5,1,CYAN); rect(x+23,y-4,3,1,CYAN);
    if (!p->key || !p->door || p->kills) {
        int i=!p->key ? KEY_X>>8 : !p->door ? DOOR_X : EXIT_X;
        int j=!p->key ? KEY_Y>>8 : !p->door ? DOOR_Y : EXIT_Y;
        rect(x+3*i-1,y+3*j,5,3,GOLD); rect(x+3*i,y+3*j-1,3,5,GOLD);
    }
    if (!p->med && p->hp<100) {
        int mx=x+3*(MED_X>>8), my=y+3*(MED_Y>>8);
        rect(mx+1,my,1,3,RED); rect(mx,my+1,3,1,RED);
    }
    int px=x+((p->x*3)>>8), py=y+((p->y*3)>>8);
    int dx=(play_cos(p->yaw)*4+128)>>8, dy=(play_sin(p->yaw)*4+128)>>8;
    rect(px-2,py-2,5,5,INK); rect(px-1,py-1,3,3,CYAN);
    rect(px+dx,py+dy,2,2,WHITE);
}

static void objective(const PlayState *p)
{
    const char *task=!p->key ? "FIND THE KEY" : !p->door ? "SPACE  OPEN GATE" :
                     !p->kills ? "F  FIRE PULSE" : p->x<12*256 ? "MOVE EAST" :
                     p->y<7*256 ? "TURN SOUTH" : p->y<10*256 ? "J  JUMP THE LEDGE" :
                     "SPACE  USE EXIT";
    rect(5,5,118,29,INK); rect(6,6,116,13,DECK);
    rect(5,5,2,29,GOLD);
    text(13,9,"TIDEWORKS",CYAN);
    int phase=p->key+p->door+p->kills;
    for (int i=0;i<4;++i)
        rect(80+i*10,11,7,3,i<phase ? CYAN : i==phase ? GOLD : RAIL);
    text(13,23,task,GOLD);
    if (p->ticks<75 && !p->key) {
        rect(5,188,149,15,INK);
        text(11,192,"WASD MOVE   ARROWS TURN",WHITE);
    }
    if (p->locked) {
        rect(111,141,98,17,INK);
        text(121,146,"ACCESS DENIED",RED);
    }
}

void gpu_hud(const PlayState *p)
{
    page();
    instruments(p);
    chart(p);
    if (p->won || !p->hp) {
        unsigned color=p->won ? CYAN : RED;
        rect(80,81,160,46,INK); rect(80,81,160,2,color);
        rect(82,85,156,20,DECK);
        if (p->won) text(107,92,"TIDEWORKS COMPLETE",WHITE);
        else text(128,92,"SIGNAL LOST",RED);
        text(125,113,"R TO RESTART",GOLD);
        return;
    }
    objective(p);
    unsigned focus=p->flash ? GOLD : WHITE;
    for (int i=-1;i<=1;i+=2) {
        rect(157+6*i,102,6,4,INK); rect(158+6*i,103,4,2,focus);
        rect(158,101+6*i,4,6,INK); rect(159,102+6*i,2,4,focus);
    }
    if (p->flash) {
        rect(157,101,6,6,CYAN); rect(158,102,4,4,WHITE);
    }
    if (p->hurt>10) {
        rect(0,0,320,3,RED); rect(0,3,3,205,RED); rect(317,3,3,205,RED);
    }
}

void gpu_error(unsigned code)
{
    page();
    rect(0,0,320,240,INK);
    rect(64,90,192,60,DECK); rect(64,90,192,2,RED);
    text(76,103,"TIDEWORKS",CYAN);
    text(76,117,"STARTUP ERROR",WHITE);
    number(210,103,code&255,1,GOLD);
    text(76,135,code==30 ? "RENDER TIMEOUT" : code>=20 ? "INVALID SURFACES" :
         code>=13 ? "INVALID GAME RULES" : "INVALID LEVEL DATA",RED);
}
