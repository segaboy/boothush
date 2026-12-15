/* SPDX-License-Identifier: GPL-2.0-only
 * Original axial-quad rasterizer for Tideworks. One camera ray per pair
 * of columns. Slice the actual leaf polygons, including the decks, against
 * each vertical view plane. No occupancy map or host drawing operations.
 */
#include "render_job.h"
#include "play_sim.h"
#include "surface.h"

#define DRAM(addr) (ST018_DRAM_BASE+(addr))
#define JOB ((volatile RenderJob *)DRAM(JOB_OFFSET))
#define P ((const PlayState *)DRAM(0x10000))
#define SHADE ((const uint32_t (*)[256])DRAM(SHADE_OFFSET))
#define SHEET(id) ((const uint8_t *)DRAM(0x20400)+(id)*4096)
#define SINE ((const int32_t *)DRAM(0x2a400))
#define INV ((const int32_t *)DRAM(0x2a800))
#define FACES ((const Surface *)DRAM(SURFACE_DATA_OFFSET))
#define RANGES ((const uint32_t *)DRAM(SURFACE_LEAF_OFFSET))
#define FB ((uint32_t *)ST018_VRAM_BASE)
#define W 160
#define H 104
#define F 80
#define FAR 8191

typedef struct {
    int dx, dy, tx[17], ty[17];
    int limit, along;
    const Surface *wall;
} Column;
typedef struct {
    Column col[W/2];
    int depth[W/2][H];
} Scratch;
#define WORK ((Scratch *)ST018_SCRATCH_BASE)
_Static_assert(sizeof(Scratch)<=0x100000,"scratch too large");

static int eye, c, s;
static unsigned spans;

static int min(int a,int b) { return a<b ? a : b; }
static int max(int a,int b) { return a>b ? a : b; }
static int absval(int a) { return a<0 ? -a : a; }

/* Screen edges round to the nearest pixel. All shared edges in the map
 * use the same world-plane crossing, including at oblique headings. */
static int project(int dz,int depth)
{
    int y=H/2+((dz*F*(INV[max(depth,8)]>>4)+32768)>>16);
    return min(H,max(0,y));
}

static void crossings(int *out,int delta,int origin)
{
    /* Signed depth of each map boundary. A parallel ray belongs to the
     * half-open interval containing its origin. Only whole-tile XY vertices
     * pass the BSP loader, so these 17 entries suffice for every polygon. */
    if (!delta) {
        for (int i=0;i<=16;++i) out[i]=i*256<=origin ? -FAR : FAR;
        return;
    }
    int inv=INV[absval(delta)];
    for (int i=0;i<=16;++i) {
        int d=i*256-origin;
        /* Origin stays inside the hull. |d| < 4096 even at the outer rim. */
        int t=min(FAR,(int)(((uint32_t)absval(d)*(uint32_t)inv)>>12));
        out[i]=(d^delta)<0 ? -t : t;
    }
}

static void setup(void)
{
    eye=P->z+112;
    c=SINE[(P->yaw+64)&255];
    s=SINE[P->yaw&255];
    spans=0;
    for (int x=0;x<W/2;++x) {
        Column *r=&WORK->col[x];
        int lateral=2*x+1-F;
        r->dx=c-((s*lateral*819+32768)>>16);
        r->dy=s+((c*lateral*819+32768)>>16);
        crossings(r->tx,r->dx,P->x);
        crossings(r->ty,r->dy,P->y);
        r->limit=FAR;
        r->wall=0;
        for (int y=0;y<H;++y) WORK->depth[x][y]=FAR;
    }
}

/* Vertical rectangles have constant depth within a column. Keep the
 * nearest full wall before shading. Partial stair fronts are independent. */
static void strip(const Surface *a,int x,int d,int along)
{
    int top=project(eye-a->v1,d), end=project(eye-a->v0,d);
    if (top>=end) return;
    ++spans;
    const uint32_t *lut=SHADE[a->material>=3 ? 0 : min(3,a->axis+(d>>9))];
    const uint8_t *tex=SHEET(a->material)+((along>>2)&63);
    int *z=WORK->depth[x];
    int dt=(d*819)>>8; /* Q8 world height per pixel */
    int t=(top-H/2)*dt+(dt>>1)-eye*256;
    uint32_t *dst=FB+top*W+2*x;
    if (a->material==7) {
        for (int y=top;y<end;++y,t+=dt,dst+=W) {
            if (z[y]<=d) continue;
            z[y]=d;
            dst[0]=dst[1]=((along+(t>>8))&32) ? 0x003aaaef : 0x001f1813;
        }
    } else {
        for (int y=top;y<end;++y,t+=dt,dst+=W) {
            z[y]=d;
            dst[0]=dst[1]=lut[tex[(t>>4)&4032]];
        }
    }
}

static void vertical(const Surface *a)
{
    int axis=a->axis, plane=a->dist>>8;
    int origin=axis ? P->x : P->y;
    for (int x=0;x<W/2;++x) {
        Column *r=&WORK->col[x];
        int d=(axis ? r->ty : r->tx)[plane];
        if (d<=0 || d>=r->limit) continue;
        const int *edge=axis ? r->tx : r->ty;
        int lo=edge[a->u0>>8], hi=edge[a->u1>>8];
        if (d<min(lo,hi) || d>max(lo,hi)) continue;
        int u=origin+(((axis ? r->dx : r->dy)*d)>>8);
        if (a->material==7) strip(a,x,d,u);
        else {
            r->wall=a;
            r->limit=d;
            r->along=u;
        }
    }
}

static void horizontal(const Surface *a)
{
    int dz=eye-a->dist;
    const uint8_t *tex=SHEET(a->material);
    for (int x=0;x<W/2;++x) {
        Column *r=&WORK->col[x];
        int xl=r->tx[a->u0>>8], xr=r->tx[a->u1>>8];
        int yl=r->ty[a->v0>>8], yr=r->ty[a->v1>>8];
        int first=max(1,max(min(xl,xr),min(yl,yr)));
        int last=min(r->limit,min(max(xl,xr),max(yl,yr)));
        if (first>=last) continue;
        int y0=project(dz,first), y1=project(dz,last);
        int top=min(y0,y1), end=max(y0,y1);
        if (top==end) continue;
        ++spans;
        int *z=WORK->depth[x];
        uint32_t *dst=FB+top*W+2*x;
        int scale=absval(dz)*2*F;
        for (int y=top;y<end;++y,dst+=W) {
            int d=(scale*(INV[absval(2*y+1-H)]>>6))>>14;
            if (d>=z[y]) continue;
            z[y]=d;
            int u=P->x*256+d*r->dx, v=P->y*256+d*r->dy;
            int off=((u>>10)&63)|((v>>4)&4032);
            dst[0]=dst[1]=SHADE[min(3,1+(d>>9))][tex[off]];
        }
    }
}

static void billboard(int x,int y,int id,int scale,int center,int flash)
{
    int dx=x-P->x, dy=y-P->y;
    int d=(dx*c+dy*s)>>8, side=(dy*c-dx*s)>>8;
    if (d<40 || absval(side)>d+scale) return;
    int inv=INV[d]>>4, size=max(1,(scale*F*inv)>>16);
    int left=F+((side*F*inv)>>16)-(size>>1);
    int top=H/2+(((eye-center)*F*inv)>>16)-(size>>1);
    int du=INV[size]>>6;
    int end=min(H,top+size), start=max(0,top);
    for (int i=max(0,left);i<min(W,left+size);++i) {
        const uint8_t *tex=SHEET(id)+(((i-left)*du)>>8);
        const int *z=WORK->depth[i>>1];
        int t=(start-top)*du;
        uint32_t *dst=FB+start*W+i;
        for (int j=start;j<end;++j,t+=du,dst+=W) {
            int index=tex[(t>>2)&4032];
            if (index && d<z[j]) *dst=flash ? 0x00f0f7e6 : SHADE[0][index];
        }
    }
}

/* Reject a rectangle only if its most favorable corner still lies outside
 * one of the 90 degree view wedge's supporting half-planes. Leave a margin
 * of 32 world units for quantized column directions and reciprocal error. */
static int outside(int nx,int ny,int x0,int x1,int y0,int y1)
{
    return nx*(nx<0 ? x0 : x1)+ny*(ny<0 ? y0 : y1)<-32*256;
}

static int facing(const Surface *a)
{
    int origin=a->axis==2 ? eye : a->axis ? P->y : P->x;
    if (a->side ? origin>=a->dist : origin<=a->dist) return 0;
    int x0=(a->axis==0 ? a->dist : a->u0)-P->x;
    int x1=(a->axis==0 ? a->dist : a->u1)-P->x;
    int y0=(a->axis==0 ? a->u0 : a->axis==1 ? a->dist : a->v0)-P->y;
    int y1=(a->axis==0 ? a->u1 : a->axis==1 ? a->dist : a->v1)-P->y;
    return !outside(c+s,s-c,x0,x1,y0,y1) && !outside(c-s,s+c,x0,x1,y0,y1);
}

static void draw(void)
{
    setup();
    unsigned mask=JOB->leaves, seen=0, submitted=0;
    for (int pass=0;pass<2;++pass) {
        for (int leaf=0;leaf<3;++leaf) {
            if (!(mask&(1u<<leaf))) continue;
            for (unsigned i=RANGES[leaf];i<RANGES[leaf+1];++i) {
                const Surface *a=&FACES[i];
                if ((a->axis==2 || a->material==7)!=pass) continue;
                ++seen;
                if (!facing(a) || (a->material==3 && P->door)) continue;
                ++submitted;
                if (a->axis==2) horizontal(a);
                else vertical(a);
            }
        }
        if (!pass) {
            for (int x=0;x<W/2;++x) {
                Column *r=&WORK->col[x];
                if (r->wall) strip(r->wall,x,r->limit,r->along);
            }
        }
    }
    /* Uncovered samples (e.g. a closed visibility boundary) must never
     * retain color from a previous frame. */
    for (int x=0;x<W/2;++x) {
        uint32_t *dst=FB+2*x;
        for (int y=0;y<H;++y,dst+=W)
            if (WORK->depth[x][y]==FAR) dst[0]=dst[1]=0x001b130b;
    }
    if (!P->key && (mask&1)) billboard(JOB->key_x,JOB->key_y,8,160,90,0);
    if (!P->med && P->hp<100 && (mask&2)) billboard(JOB->med_x,JOB->med_y,9,136,68,0);
    if (P->enemy_hp && (mask&2))
        billboard(P->enemy_x,P->enemy_y,7,238,122,P->enemy_flash);
    JOB->considered=seen;
    JOB->drawn=submitted;
    JOB->spans=spans;
}

__attribute__((section(".text.entry"),noreturn))
void boot(void)
{
    for (;;) {
        uint32_t request=JOB->request;
        if (request==JOB->complete) {
            __asm__ volatile ("swi 0" ::: "memory");
            continue;
        }
        __asm__ volatile ("" ::: "memory");
        draw();
        __asm__ volatile ("" ::: "memory");
        JOB->complete=request;
    }
}
