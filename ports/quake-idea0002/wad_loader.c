/*
 * Freestanding, endian-safe, bounds-checked Quake I WAD2 loader.
 * Derived from id Software WinQuake (commit bf4ac424ce754894ac8f1dae6a3981954bc9852d):
 *   - WinQuake/wad.h, WinQuake/wad.c
 * Modified 2026-12-14 for BootHush IDEA-0002: explicit little-endian decoding
 * (safe on big-endian 68000), strict directory/lump/qpic/miptex bounds checking.
 * Licensed under GNU General Public License Version 2 (GPL-2.0).
 */
#include "wad_loader.h"

#include <string.h>

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void wad_cleanup_name(const char *in, char out[16])
{
    int i;
    for (i = 0; i < 16; ++i) {
        char c = in[i];
        if (!c) break;
        if (c >= 'A' && c <= 'Z') c = (char)(c + ('a' - 'A'));
        out[i] = c;
    }
    for (; i < 16; ++i) out[i] = '\0';
}

wad_status_t wad_open_memory(const uint8_t *data, size_t size, wad_archive_t *out)
{
    if (!data || !out || size < 12u) return WAD_ERR_TRUNCATED;
    if (data[0] != 'W' || data[1] != 'A' || data[2] != 'D' || data[3] != '2') {
        return WAD_ERR_BAD_MAGIC;
    }
    uint32_t numlumps = read_le32(data + 4);
    uint32_t infotableofs = read_le32(data + 8);
    if (numlumps == 0 || numlumps > 4096u) return WAD_ERR_BAD_DIRECTORY;
    size_t dir_bytes = (size_t)numlumps * 32u;
    if ((size_t)infotableofs > size || dir_bytes > size - (size_t)infotableofs) {
        return WAD_ERR_BAD_DIRECTORY;
    }
    out->base = data;
    out->total_size = size;
    out->numlumps = numlumps;
    out->infotableofs = infotableofs;

    /* Validate every lump directory entry up front. */
    for (uint32_t i = 0; i < numlumps; ++i) {
        wad_lump_entry_t e;
        wad_status_t st = wad_get_lump_by_index(out, i, &e);
        if (st != WAD_OK) return st;
    }
    return WAD_OK;
}

wad_status_t wad_get_lump_by_index(const wad_archive_t *wad, uint32_t index, wad_lump_entry_t *out)
{
    if (!wad || !out || index >= wad->numlumps) return WAD_ERR_NOT_FOUND;
    const uint8_t *p = wad->base + wad->infotableofs + (size_t)index * 32u;
    out->filepos = read_le32(p + 0);
    out->disksize = read_le32(p + 4);
    out->size = read_le32(p + 8);
    out->type = p[12];
    out->compression = p[13];
    if (out->compression != QUAKE_WAD_CMP_NONE) return WAD_ERR_UNSUPPORTED_COMPRESSION;
    if (out->disksize != out->size) return WAD_ERR_BAD_LUMP_BOUNDS;
    if ((size_t)out->filepos > wad->total_size || (size_t)out->size > wad->total_size - (size_t)out->filepos) {
        return WAD_ERR_BAD_LUMP_BOUNDS;
    }
    char raw_name[17];
    memcpy(raw_name, p + 16, 16);
    raw_name[16] = '\0';
    wad_cleanup_name(raw_name, out->name);
    return WAD_OK;
}

wad_status_t wad_find_lump(const wad_archive_t *wad, const char *name, wad_lump_entry_t *out)
{
    if (!wad || !name || !out) return WAD_ERR_NOT_FOUND;
    char clean[16];
    wad_cleanup_name(name, clean);
    for (uint32_t i = 0; i < wad->numlumps; ++i) {
        wad_lump_entry_t e;
        if (wad_get_lump_by_index(wad, i, &e) != WAD_OK) return WAD_ERR_BAD_DIRECTORY;
        if (memcmp(clean, e.name, 16) == 0) {
            *out = e;
            return WAD_OK;
        }
    }
    return WAD_ERR_NOT_FOUND;
}

wad_status_t wad_decode_qpic(const wad_archive_t *wad, const wad_lump_entry_t *lump, wad_qpic_view_t *out)
{
    if (!wad || !lump || !out || lump->type != QUAKE_WAD_TYP_QPIC || lump->size < 8u) {
        return WAD_ERR_BAD_PAYLOAD;
    }
    const uint8_t *p = wad->base + lump->filepos;
    uint32_t w = read_le32(p + 0);
    uint32_t h = read_le32(p + 4);
    if (w == 0 || h == 0 || w > 1024u || h > 1024u) return WAD_ERR_BAD_PAYLOAD;
    if ((size_t)w * (size_t)h != (size_t)lump->size - 8u) return WAD_ERR_BAD_PAYLOAD;
    out->width = w;
    out->height = h;
    out->pixels = p + 8;
    return WAD_OK;
}

wad_status_t wad_decode_miptex(const wad_archive_t *wad, const wad_lump_entry_t *lump, wad_miptex_view_t *out)
{
    if (!wad || !lump || !out || lump->type != QUAKE_WAD_TYP_MIPTEX || lump->size < 40u) {
        return WAD_ERR_BAD_PAYLOAD;
    }
    const uint8_t *p = wad->base + lump->filepos;
    char raw_name[17];
    memcpy(raw_name, p, 16);
    raw_name[16] = '\0';
    wad_cleanup_name(raw_name, out->name);
    out->width = read_le32(p + 16);
    out->height = read_le32(p + 20);
    if (out->width == 0 || out->height == 0 || (out->width & 15u) != 0 || (out->height & 15u) != 0 ||
        out->width > 1024u || out->height > 1024u) {
        return WAD_ERR_BAD_PAYLOAD;
    }
    for (int m = 0; m < 4; ++m) {
        uint32_t ofs = read_le32(p + 24 + (size_t)m * 4u);
        size_t mw = (size_t)(out->width >> m);
        size_t mh = (size_t)(out->height >> m);
        size_t mbytes = mw * mh;
        if ((size_t)ofs > lump->size || mbytes > (size_t)lump->size - (size_t)ofs) {
            return WAD_ERR_BAD_PAYLOAD;
        }
        out->offsets[m] = ofs;
        out->mip[m] = p + ofs;
    }
    return WAD_OK;
}
