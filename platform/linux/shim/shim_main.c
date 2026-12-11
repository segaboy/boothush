/* SPDX-License-Identifier: GPL-3.0-or-later
 * Entry point for the Linux build: converts the UTF-8 argument vector for the Windows wmain. */
#define _GNU_SOURCE
#include <locale.h>
#include <stdlib.h>
#include <wchar.h>
wchar_t *boothush_shim_from_utf8(const char *text);
/* The CLI is wmain on Windows; here main converts the UTF-8 argument vector. */
extern int wmain(int argc, wchar_t **argv);
int main(int argc, char **argv)
{
    setlocale(LC_ALL, "C.UTF-8");
    wchar_t **wide = calloc((size_t)argc + 1, sizeof *wide);
    for (int i = 0; i < argc; ++i) wide[i] = boothush_shim_from_utf8(argv[i]);
    return wmain(argc, wide);
}
