# Letters of the board panel

Without GDI, [`panel_gdi.h`](../../platform/linux/shim/panel_gdi.h) draws the
[board dashboard](../../docs/board-activity.md) with the outlines in
`platform/linux/shim/panel_font.inl`. That table is derived from two fonts of
Microsoft Corporation under the SIL Open Font License 1.1. The table stays
under the same license.

| Used for | Source | npm package | License |
| --- | --- | --- | --- |
| Titles, labels and names | Selawik Bold and Semibold 1.01, which has the widths of Segoe UI | `@fontsource/selawik` 5.2.1 | [LICENSE-Selawik](LICENSE-Selawik) |
| Numbers | Cascadia Mono Regular 2407.024 | `@fontsource/cascadia-mono` 5.3.1 | [LICENSE-Cascadia-Mono](LICENSE-Cascadia-Mono) |

The copyright lines come from the font files. "Selawik" is a reserved font
name, so the derived table does not carry it as its own.

What changed: only the 95 characters from space to tilde remain, the outlines
are rounded to a grid of 1,000 units per em, and the letters of Cascadia Mono
are 6 percent narrower, which gives them the advance of Consolas. Hinting,
kerning and all other font tables are left out.

To write the table again, unpack the two packages and run:

```sh
python3 scripts/make_panel_font.py --bold selawik-latin-700-normal.woff \
    --semibold selawik-latin-600-normal.woff --mono cascadia-mono-latin-400-normal.woff \
    --output platform/linux/shim/panel_font.inl
```

The script needs `fonttools`. The table lists the SHA-256 of each source file.
