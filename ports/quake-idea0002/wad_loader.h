/*
 * Freestanding, endian-safe, bounds-checked Quake I WAD2 loader.
 * Derived from id Software WinQuake (commit bf4ac424ce754894ac8f1dae6a3981954bc9852d):
 *   - WinQuake/wad.h, WinQuake/wad.c (W_CleanupName, W_LoadWadFile, W_GetLumpinfo)
 * Licensed under GNU General Public License Version 2 (GPL-2.0).
 */
#ifndef IDEA0002_WAD_LOADER_H
#define IDEA0002_WAD_LOADER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define QUAKE_WAD_CMP_NONE    0
#define QUAKE_WAD_TYP_PALETTE 64
#define QUAKE_WAD_TYP_QPIC    66
#define QUAKE_WAD_TYP_MIPTEX  68

typedef enum {
    WAD_OK = 0,
    WAD_ERR_BAD_MAGIC = -1,
    WAD_ERR_TRUNCATED = -2,
    WAD_ERR_BAD_DIRECTORY = -3,
    WAD_ERR_BAD_LUMP_BOUNDS = -4,
    WAD_ERR_UNSUPPORTED_COMPRESSION = -5,
    WAD_ERR_NOT_FOUND = -6,
    WAD_ERR_BAD_PAYLOAD = -7,
} wad_status_t;

typedef struct {
    uint32_t filepos;
    uint32_t disksize;
    uint32_t size;
    uint8_t type;
    uint8_t compression;
    char name[16];
} wad_lump_entry_t;

typedef struct {
    const uint8_t *base;
    size_t total_size;
    uint32_t numlumps;
    uint32_t infotableofs;
} wad_archive_t;

typedef struct {
    uint32_t width;
    uint32_t height;
    const uint8_t *pixels;
} wad_qpic_view_t;

typedef struct {
    char name[16];
    uint32_t width;
    uint32_t height;
    uint32_t offsets[4];
    const uint8_t *mip[4];
} wad_miptex_view_t;

void wad_cleanup_name(const char *in, char out[16]);
wad_status_t wad_open_memory(const uint8_t *data, size_t size, wad_archive_t *out);
wad_status_t wad_get_lump_by_index(const wad_archive_t *wad, uint32_t index, wad_lump_entry_t *out);
wad_status_t wad_find_lump(const wad_archive_t *wad, const char *name, wad_lump_entry_t *out);
wad_status_t wad_decode_qpic(const wad_archive_t *wad, const wad_lump_entry_t *lump, wad_qpic_view_t *out);
wad_status_t wad_decode_miptex(const wad_archive_t *wad, const wad_lump_entry_t *lump, wad_miptex_view_t *out);

#ifdef __cplusplus
}
#endif

#endif
