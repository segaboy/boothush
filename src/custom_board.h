#ifndef BOOTHUSH_CUSTOM_BOARD_H
#define BOOTHUSH_CUSTOM_BOARD_H

#ifdef __cplusplus
extern "C" {
#endif

/* Narrow UTF-8 C entry points invoked from src/main.c before legacy Mac/PC dispatch. */
int boothush_board_resolve_cli(int argc, const char *const *argv);
int boothush_board_catalog_cli(int argc, const char *const *argv);
int boothush_board_validate_cli(int argc, const char *const *argv);
int boothush_custom_board_cli(int argc, const char *const *argv);
int boothush_snes_inspect_cli(int argc, const char *const *argv);
int boothush_snes_compare_cli(int argc, const char *const *argv);
int boothush_verify_suite_cli(int argc, const char *const *argv);

#ifdef __cplusplus
}
#endif

#endif
