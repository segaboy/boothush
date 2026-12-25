# Pictures in the README

All of them show original test material. Keep pictures of commercial games
out of this folder.

| File | How to make it again |
| --- | --- |
| `full-board.gif`, `panel.png` | Build the made-up city of [NSFU-BH](https://github.com/segaboy/NSFU-BH) with its `--demo` option. Its `docs/demo.md` records the game together with the [wide panel](../board-activity.md#wide-view), without a window. |
| `ship.gif` | Run [`examples/player.py`](../../examples/player.py) with more events in `buttons.json` and `video_fps=60`. Keep one frame of each publication and draw the held keys below it. |
| `desktop-build.png`, `desktop-test.png` | Open [Desktop](../desktop.md) from a checkout. Choose **Build cartridge**, **Try sample** and `Starfield.bin`, then **Build & verify**. |

`.gitignore` skips GIFs everywhere else. Keep each file under 6 MB. A GIF of
the panel needs about 4 MB for five seconds at 853×480 and ten frames per second.
