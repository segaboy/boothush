/* SPDX-License-Identifier: GPL-2.0-only
 * Freestanding loader for Tideworks' BSP29 face subset. Disk layouts follow
 * WinQuake/bspfile.h as identified in UPSTREAM.md. Only the original map's
 * axis-aligned quad convention and external texture sheets are supported.
 */
#include "surface.h"
#include "play_sim.h"

#define COUNT (*(volatile uint32_t *)SURFACE_COUNT_OFFSET)
#define SURFACES ((Surface *)SURFACE_DATA_OFFSET)
#define LEAVES ((uint32_t *)SURFACE_LEAF_OFFSET)
#define GRID ((const char *)(0x38000+WORLD_OFFSET))
#define MAX_VERTS 512
#define MAX_TEXTURES 24
#define CEILING 384

/* Coordinates are decoded once. A surfedge references a pair of indices
 * in the edge list, with negative values reversing the vertices. */
typedef struct { int xyz[3]; } Vertex;
typedef struct { int axis, material; } Texture;
static Vertex vertices[MAX_VERTS];
static Texture textures[MAX_TEXTURES];
static uint32_t nverts, nedges, ntextures;
static const volatile uint32_t *edges, *surfedges;
static uint8_t heights[256], covered[256];

int floor_height(int x, int y)
{
    if ((unsigned)x>=4096 || (unsigned)y>=4096) return 0;
    return heights[(y>>8)*16+(x>>8)];
}

static int load_vertices(void)
{
    const uint32_t *src=surface_lump(3,12,MAX_VERTS,&nverts);
    if (!src) return 0;
    for (unsigned i=0; i<nverts; ++i,src+=3) {
        int x=surface_coord(src[0]), y=surface_coord(src[1]), z=surface_coord(src[2]);
        if ((x&255) || (y&255) || z<0 || z>CEILING || (z&31)) return 0;
        vertices[i].xyz[0]=x;
        vertices[i].xyz[1]=y;
        vertices[i].xyz[2]=z;
    }
    return 1;
}

static int load_textures(void)
{
    /* The miptex lump declares external sheets only. Validate the S,T
     * vectors because the rasterizer specializes the quarter-scale mapping. */
    uint32_t n;
    const uint32_t *sheets=surface_lump(2,4,9,&n);
    if (!sheets || n!=9 || sheets[0]!=8) return 0;
    for (unsigned i=1; i<n; ++i) if (sheets[i]!=UINT32_MAX) return 0;
    const uint32_t *src=surface_lump(6,40,MAX_TEXTURES,&ntextures);
    if (!src) return 0;
    for (unsigned i=0; i<ntextures; ++i,src+=10) {
        const unsigned quarter=0x3e800000u;
        if (src[2] || src[3] || src[4] || src[7] || src[8]>=8 || src[9]) return 0;
        int axis;
        if (src[5]==quarter && !src[6]) {
            if (src[0]!=quarter || src[1]) return 0;
            axis=2;
        } else {
            if (src[5] || src[6]!=(quarter|0x80000000u)) return 0;
            if (!src[0] && src[1]==quarter) axis=0;
            else if (src[0]==quarter && !src[1]) axis=1;
            else return 0;
        }
        textures[i].axis=axis;
        textures[i].material=(int)src[8];
    }
    return 1;
}

static int load_leaf_ranges(unsigned nfaces)
{
    /* Faces are contiguous in leaf order. The three ranges are stored as
     * four start offsets, with the final offset one past the last face. */
    uint32_t n;
    const uint32_t *model=surface_lump(14,64,1,&n);
    if (!model || model[14] || model[15]!=nfaces) return 0;
    const volatile uint32_t *leaf=surface_lump(10,28,4,&n);
    if (!leaf || n!=4 || leaf[5]) return 0;
    unsigned start=0;
    for (unsigned i=0; i<3; ++i) {
        uint32_t pair=leaf[7*(i+1)+5];
        unsigned count=pair>>16;
        if ((pair&65535u)!=start || !count || count>nfaces-start) return 0;
        LEAVES[i]=start;
        start+=count;
    }
    if (start!=nfaces) return 0;
    LEAVES[3]=nfaces;
    const volatile uint8_t *marks=(const volatile uint8_t *)surface_lump(11,2,SURFACE_CAP,&n);
    if (!marks || n!=nfaces) return 0;
    for (unsigned i=0; i<n; ++i)
        if ((marks[2*i] | ((unsigned)marks[2*i+1]<<8))!=i) return 0;
    return 1;
}

static int load_face(unsigned index, const volatile uint32_t *src)
{
    /* Fetch the paired shorts as complete words on ARM60. */
    unsigned plane=src[0], first=src[1], info=src[2];
    int dist, axis=surface_plane(plane&65535u,&dist), side=(int)(plane>>16);
    unsigned tex=info>>16;
    if (axis<0 || side>1 || first!=index*4 || (info&65535u)!=4 ||
        tex>=ntextures || textures[tex].axis!=axis ||
        src[3]!=UINT32_MAX || src[4]!=UINT32_MAX) return 25;
    int material=textures[tex].material;
    if (axis==2) {
        if (side ? (material!=5 || dist!=CEILING) : (material!=6 || dist>CEILING-152))
            return 25;
    } else if (material==5 || material==6) return 25;

    int u[4], v[4];
    unsigned start=0, next=0;
    for (unsigned j=0; j<4; ++j) {
        uint32_t ref=surfedges[first+j];
        unsigned reverse=ref>>31, edge=reverse ? 0u-ref : ref;
        if (!edge || edge>=nedges) return 26;
        uint32_t pair=edges[edge];
        if (reverse) pair=(pair<<16)|(pair>>16);
        unsigned vertex=pair&65535u;
        if (vertex>=nverts || (j && vertex!=next)) return 26;
        if (!j) start=vertex;
        next=pair>>16;
        const int *point=vertices[vertex].xyz;
        if (point[axis]!=dist) return 27;
        u[j]=point[axis==0];
        v[j]=point[axis==2 ? 1 : 2];
    }
    if (next!=start) return 26;
    /* Opposite corners determine the bounds. Check that the two other
     * corners are distinct and adjacent. A Y wall reverses UV handedness. */
    if (u[0]==u[2] || v[0]==v[2]) return 27;
    int horizontal=(u[0]!=u[1]);
    if (u[1]!=u[horizontal ? 2 : 0] || v[1]!=v[horizontal ? 0 : 2] ||
        u[3]!=u[horizontal ? 0 : 2] || v[3]!=v[horizontal ? 2 : 0]) return 27;
    int positive=horizontal ^ (u[2]<u[0]) ^ (v[2]<v[0]);
    if (positive!=(side ^ (axis==1))) return 27;
    Surface *out=&SURFACES[index];
    out->axis=axis;
    out->dist=dist;
    out->side=side;
    out->material=material;
    out->u0=u[0]<u[2] ? u[0] : u[2];
    out->u1=u[0]<u[2] ? u[2] : u[0];
    out->v0=v[0]<v[2] ? v[0] : v[2];
    out->v1=v[0]<v[2] ? v[2] : v[0];
    if (axis==2) {
        unsigned bit=1u<<side;
        for (int y=out->v0>>8; y<(out->v1>>8); ++y)
            for (int x=out->u0>>8; x<(out->u1>>8); ++x) {
                int cell=16*y+x;
                if (covered[cell]&bit) return 28;
                covered[cell]|=bit;
                if (!side) heights[cell]=(uint8_t)dist;
            }
    }
    return 0;
}

int load_surfaces(void)
{
    COUNT=0;
    uint32_t count, nsurfedges;
    const uint32_t *faces=surface_lump(7,20,SURFACE_CAP,&count);
    if (!faces) return 20;
    if (!load_vertices()) return 21;
    if (!load_textures()) return 22;
    edges=surface_lump(12,4,4*SURFACE_CAP+1,&nedges);
    surfedges=surface_lump(13,4,4*SURFACE_CAP,&nsurfedges);
    if (!edges || edges[0] || !surfedges || nsurfedges!=4*count) return 23;
    if (!load_leaf_ranges(count)) return 24;
    for (int i=0; i<256; ++i) covered[i]=heights[i]=0;
    for (unsigned i=0; i<count; ++i) {
        int error=load_face(i,faces+5*i);
        if (error) return error;
    }
    for (int i=0; i<256; ++i) {
        int open=GRID[i]=='.' || GRID[i]=='4';
        if (covered[i]!=(open ? 3 : 0)) return 28;
    }
    /* Publish only after the entire list and floor index have validated. */
    __asm__ volatile ("" ::: "memory");
    COUNT=count;
    return 0;
}
