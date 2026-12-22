# V20 media drive and saves

[All chips v20](../boards/all-chips-v20.bhm) pins
`d57fa3e05e59c3c793f5e28130036bae27183f8d9fb21bc360ae2413d0e957b3`.
The [generator](../scripts/generate_idea0002_v20.py) verifies the frozen v19
inputs, keeps their 254 entries and wiring, and adds `board.media_drive`.
V19 images still select the v19 lock. Rebuild images to opt into v20.

The drive lets a guest load data while it runs. A game is no longer limited
to what fits in the board's memories at reset. It is board storage, not a
model of any console's disc controller.

## Registers

The ARM60 sees 32-bit registers at `0x1a000000`. Sectors hold 2048 bytes.

| Offset | Name | Access | Meaning |
| --- | --- | --- | --- |
| `0x00` | ID | read | `0x31444d42` |
| `0x04` | STATUS | read | 1 busy, 2 done, 4 failed, 8 disc present, 16 save mounted |
| `0x08` | ERROR | read | See below |
| `0x0c` | SECTORS | read | Disc size |
| `0x10` | LBA | read, write | First sector |
| `0x14` | COUNT | read, write | Sectors to read |
| `0x18` | TARGET | read, write | Index into `guest_abi.media_targets` |
| `0x1c` | OFFSET | read, write | Byte offset in the target memory |
| `0x20` | COMMAND | read, write | 1 read, 2 commit save, 3 cancel |
| `0x24` | COMPLETED | read | Sectors already in memory |

Errors are 1 no disc, 2 sector range, 3 target or offset, 4 host read
failure, 5 no save mounted, 6 save not written and 7 cancelled. A new command
clears the previous result. Unknown commands, and writes other than cancel
while the drive is busy, stop the guest with a bus fault.

A read costs 8 ms if it does not continue from the previous sector, then
250 us per sector (about 8 MB/s). Each sector lands whole at its own
deadline on the board clock, so host disk speed never changes a run. Other
processors keep working during a transfer. The host copies bytes unchanged.
Prepare the data in the byte order of the processor that reads it.

## Image manifest

~~~json
{
  "media": {"path": "game.disc", "sha256": "..."},
  "save": {"target_id": "3do.dram_2m", "offset": 1703936, "length": 1024}
}
~~~

Pass `media=` and `save=` to `BootHush.write_images`. A disc is 1 to 2,097,152
complete sectors (4 GiB). BootHush checks its hash at startup, then reads
sectors as needed. `save` names 1 byte to 1 MiB of writable memory with no
guest image in it, and works on every board.

The manifest never names a host file for the save. Supply one with
`--save-file PATH`, `save_file=` in the SDK, or `bh_board_mount_save`. It
uses the same format and safety checks as
[`--battery-file`](idea0002-operator-guide.md#optional-battery-backed-ram).
The CLI also writes it when a run ends normally. The guest should still
commit after each important change, because a commit survives a later crash.
A commit takes 10 ms. Library hosts can call `bh_board_commit_save` as well.

[Cartridges](cartridges.md) carry the disc as an ordinary hashed member and
require `device:board.media_drive`.

Run `python -B tests/test_media_drive.py` with `BOOTHUSH_EXE` set.
