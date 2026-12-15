/* SPDX-License-Identifier: GPL-2.0-only
 * Fixed-point subset port of WinQuake Mod_LoadClipnodes, Mod_PointInLeaf
 * and SV_HullPointContents. Based on id Software Quake bf4ac424ce754894ac8f1dae6a3981954bc9852d.
 * Only the positive X/Y split planes of the generated Tideworks hull are accepted.
 */
#include "play_sim.h"

#define MAP ((const uint32_t *)(0x40000+WORLD_OFFSET))
#define SIZE (*(const uint32_t *)(0x3fffc+WORLD_OFFSET))
#ifdef TIDEWORKS_3D
#include "surface.h"
#define MAX_PLANES 64
#else
#define MAX_PLANES 32
#endif
#define MAX_CLIPS 255

typedef struct { int axis, dist; } Plane;
typedef struct { int plane, child[2]; } Split;
static Plane planes[MAX_PLANES];
static Split clip[MAX_CLIPS], node[2];
static uint32_t plane_count, clip_count;
static uint8_t pvs[3];
int origins[12];

static const uint32_t *lump(unsigned id, unsigned stride, unsigned max_count, uint32_t *count)
{
    uint32_t offset = MAP[1+2*id], size = MAP[2+2*id];
    if (offset < 124 || offset > SIZE || offset%4 || !size || size > SIZE-offset)
        return 0;
    /* All supported arrays are tiny. Do not require compiler division helpers. */
    unsigned n=0;
    while (size>=stride && n<max_count) { size-=stride; ++n; }
    if (size) return 0;
    *count=n;
    return MAP+(offset>>2);
}

#ifdef TIDEWORKS_3D
const uint32_t *surface_lump(unsigned id, unsigned stride, unsigned cap, uint32_t *count)
{
    return lump(id,stride,cap,count);
}

int surface_plane(unsigned index, int *dist)
{
    if (index>=plane_count) return -1;
    *dist=planes[index].dist;
    return planes[index].axis;
}
#endif

static int load_splits(unsigned id, unsigned stride, unsigned cap, Split *out, uint32_t *count)
{
    const uint32_t *src=lump(id,stride,cap,count);
    if (!src) return 0;
    for (unsigned i=0; i<*count; ++i,src+=stride>>2) {
        if (src[0]>=plane_count) return 0;
#ifdef TIDEWORKS_3D
        /* Only surface records may use the added Z planes. */
        if (planes[src[0]].axis==2) return 0;
#endif
        out[i].plane=(int)src[0];
        /* Read both shorts in one word. ARM60 has no LDRH. */
        uint32_t children=*(const volatile uint32_t *)(src+1);
        for (int side=0; side<2; ++side) {
            int child=(int)((children>>(side*16))&65535u);
            if (child>=32768) child-=65536;
            /* The builder writes parents before children. Reject cycles,
             * missing children and all other contents codes at load time. */
            if (child>=0 ? ((unsigned)child<=i || (unsigned)child>=*count) :
                (id==9 ? child < -2 : (child < -4 || child == -1))) return 0;
            out[i].child[side]=child;
        }
    }
    return 1;
}

int load_map(void)
{
    if (SIZE<124 || SIZE>65536 || MAP[0]!=29) return 1;
    const uint32_t *src=lump(1,20,MAX_PLANES,&plane_count);
    if (!src) return 2;
    for (unsigned i=0; i<plane_count; ++i,src+=5) {
        unsigned axis=src[4];
#ifdef TIDEWORKS_3D
        if (axis==2) {
            if (src[0] || src[1] || src[2]!=0x3f800000) return 3;
            int z=surface_coord(src[3]);
            if (z<0 || z>384 || (z&31)) return 4;
            planes[i].axis=2;
            planes[i].dist=z;
            continue;
        }
#endif
        if (axis>1 || src[axis]!=0x3f800000 || src[1-axis] || src[2]) return 3;
        /* Exact binary32 integral plane distances in [256,3840]. */
        unsigned exp=src[3]>>23, mantissa=(src[3]&0x7fffff)|0x800000;
        if (exp<135 || exp>138) return 4;
        unsigned d=mantissa>>(150-exp);
        if ((d<<(150-exp))!=mantissa || (d&255)) return 4;
        planes[i].axis=(int)axis;
        planes[i].dist=(int)d;
    }
    uint32_t n=0;
    if (!load_splits(9,8,MAX_CLIPS,clip,&clip_count)) return 5;
    if (!load_splits(5,24,2,node,&n) || n!=2) return 6;
    const uint32_t *model=lump(14,64,1,&n);
    if (!model || model[9]!=0 || model[10]!=0 || model[13]!=3) return 7;
    const uint32_t *leaf=lump(10,28,4,&n);
    if (!leaf || n!=4 || leaf[0]!=0xfffffffeu) return 8;
    const uint8_t *vis=(const uint8_t *)lump(4,1,3,&n);
    if (!vis || n!=3) return 9;
    for (unsigned i=0;i<3;++i) {
        unsigned offset=leaf[(i+1)*7+1];
        if (leaf[(i+1)*7]!=0xffffffffu || offset>=n || !vis[offset] || vis[offset]>7)
            return 10;
        pvs[i]=vis[offset];
    }
    const char *entities=(const char *)lump(0,1,2048,&n);
    if (!entities || !load_entities(entities,n,origins)) return 11;
    /* Objects must agree with the map used by the material renderer.
     * Keep collision independent so malformed hulls can be diagnosed. */
    const char *grid=(const char *)(0x38000+WORLD_OFFSET);
    for (int i=0; i<6; ++i) {
        int x=origins[2*i]>>8, y=origins[2*i+1]>>8;
        if (grid[16*y+x] != "....45"[i]) return 12;
        for (int j=0; j<i; ++j)
            if (origins[2*j]==origins[2*i] && origins[2*j+1]==origins[2*i+1]) return 12;
    }
#ifdef TIDEWORKS_3D
    return load_surfaces();
#else
    return 0;
#endif
}

/* SV_HullPointContents classifies points on a split into the positive side. */
int hull_contents(int x, int y)
{
    if ((unsigned)x>=4096 || (unsigned)y>=4096) return -2;
    int i=0;
    while (i>=0) {
        const Split *split=&clip[i];
        Plane p=planes[split->plane];
        i=split->child[(p.axis ? y : x)<p.dist];
    }
    return i;
}

/* Mod_PointInLeaf uses the opposite tie rule. Dnode children encode
 * -(leafIndex+1). Solid leaf zero cannot appear in the region tree. */
int view_leaf(int x, int y, uint8_t *row)
{
    int i=0;
    while (i>=0) {
        const Split *split=&node[i];
        Plane p=planes[split->plane];
        i=split->child[(p.axis ? y : x)<=p.dist];
    }
    int index=-1-i;
    *row=pvs[index-1];
    return index;
}
