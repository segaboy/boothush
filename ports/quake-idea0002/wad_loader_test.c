/*
 * Standalone unit + file-validation test for the IDEA-0002 Quake I WAD2 loader.
 * With no arguments: validates synthetic WAD2 + malformed rejection tests.
 * With a WAD path argument: validates the ClasSICK Quake WAD2 archive & every lump!
 */
#include "wad_loader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "wad_loader_test FAILED at line %d: %s\n", __LINE__, #cond); \
        return 1; \
    } \
} while (0)

static int validate_wad_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL);
    CHECK(fseek(f, 0, SEEK_END) == 0);
    long sz = ftell(f);
    CHECK(sz > 0 && sz < 16 * 1024 * 1024);
    rewind(f);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    CHECK(buf != NULL);
    CHECK(fread(buf, 1, (size_t)sz, f) == (size_t)sz);
    fclose(f);

    wad_archive_t wad;
    CHECK(wad_open_memory(buf, (size_t)sz, &wad) == WAD_OK);
    CHECK(wad.numlumps == 18u);

    wad_lump_entry_t pal;
    CHECK(wad_find_lump(&wad, "PALETTE", &pal) == WAD_OK);
    CHECK(pal.type == QUAKE_WAD_TYP_PALETTE && pal.size == 768u);

    const char *faces[5] = {"FACE1", "FACE2", "FACE3", "FACE4", "FACE5"};
    for (int i = 0; i < 5; ++i) {
        wad_lump_entry_t l;
        wad_qpic_view_t qp;
        CHECK(wad_find_lump(&wad, faces[i], &l) == WAD_OK);
        CHECK(wad_decode_qpic(&wad, &l, &qp) == WAD_OK);
        CHECK(qp.width == 24u && qp.height == 24u);
    }

    const char *walls[7] = {"W_CURT", "W_DOT", "W_CHIP", "W_WES", "W_SEYMOUR", "W_SLUICE_WALL", "W_SLUICE_GATE"};
    for (int i = 0; i < 7; ++i) {
        wad_lump_entry_t l;
        wad_miptex_view_t mt;
        CHECK(wad_find_lump(&wad, walls[i], &l) == WAD_OK);
        CHECK(wad_decode_miptex(&wad, &l, &mt) == WAD_OK);
        CHECK(mt.width == 64u && mt.height == 64u);
    }

    wad_lump_entry_t logo_l, mon_l, cb_l, cc_l;
    wad_qpic_view_t logo_q, mon_q, cb_q;
    CHECK(wad_find_lump(&wad, "CLASSICK_LOGO", &logo_l) == WAD_OK);
    CHECK(wad_decode_qpic(&wad, &logo_l, &logo_q) == WAD_OK);
    CHECK(logo_q.width == 160u && logo_q.height == 32u);
    CHECK(wad_find_lump(&wad, "MENU_MONITOR", &mon_l) == WAD_OK);
    CHECK(wad_decode_qpic(&wad, &mon_l, &mon_q) == WAD_OK);
    CHECK(mon_q.width == 16u && mon_q.height == 16u);
    CHECK(wad_find_lump(&wad, "CONBACK", &cb_l) == WAD_OK);
    CHECK(wad_decode_qpic(&wad, &cb_l, &cb_q) == WAD_OK);
    CHECK(cb_q.width == 160u && cb_q.height == 100u);
    CHECK(wad_find_lump(&wad, "CONCHARS", &cc_l) == WAD_OK);
    CHECK(cc_l.size == 128u * 128u);

    free(buf);
    printf("wad_loader_test: validated %s (%u lumps OK)\n", path, wad.numlumps);
    return 0;
}

int main(int argc, char **argv)
{
    /* Synthetic negative checks */
    const uint8_t bad_magic[12] = {'I','W','A','D', 1,0,0,0, 12,0,0,0};
    wad_archive_t wad;
    CHECK(wad_open_memory(bad_magic, sizeof(bad_magic), &wad) == WAD_ERR_BAD_MAGIC);
    const uint8_t trunc[8] = {'W','A','D','2', 1,0,0,0};
    CHECK(wad_open_memory(trunc, sizeof(trunc), &wad) == WAD_ERR_TRUNCATED);
    const uint8_t bad_dir[12] = {'W','A','D','2', 1,0,0,0, 100,0,0,0};
    CHECK(wad_open_memory(bad_dir, sizeof(bad_dir), &wad) == WAD_ERR_BAD_DIRECTORY);

    char clean[16];
    wad_cleanup_name("W_SEYMOUR", clean);
    CHECK(strcmp(clean, "w_seymour") == 0);

    if (argc >= 2) {
        return validate_wad_file(argv[1]);
    }
    puts("wad_loader_test: synthetic checks PASSED");
    return 0;
}
