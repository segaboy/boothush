"""Build original, firmware-free guests for the BootHush .bhm examples.

From the repository root, with the emulator available on disk, try

    python examples/machine_guests.py build/boothush mips-16bit out/relay --run

The output directory must be new. The generated images.json can be loaded
separately with --machine custom --board boards/mips-16bit.bhm --images
out/relay/images.json --ticks 50000 --inspect-bank n64.rdram_4m:0x400:1.
"""
import argparse
import json
from pathlib import Path
import struct
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "sdk"))
from boothush import BoardError, BootHush

ATARI = "atari7800.cpu_6502c"
SDRAM = "dreamcast.main_ram_16m"
PSG = "genesis.psg_sn76489"
FM = "genesis.fm_ym2612"
MIPS = "n64.cpu_vr4300"
RDRAM = "n64.rdram_4m"
# Same order as the VR4300 address windows on mips-16bit.bhm.
SHARED = ["snes.wram_128k", "genesis.work_ram_64k", "segacd.prg_ram_512k",
          "neogeo.work_ram_64k", "sega32x.sdram_256k"]


def nes_tones():
    # SN76489 channel 0, period 128. YM2612 channel 0, carrier TL 8,
    # block 4, F-number 541. These are test tones, not music.
    writes = [(0x7F11, value) for value in (0x80, 8, 0x90)]
    for register, value in [(0x48, 8), (0xA4, 0x22), (0xA0, 0x1D), (0x28, 0xF0)]:
        writes.extend([(0x7F00, register), (0x7F01, value)])
    # LDA #value / STA address for each byte, then JMP to self.
    code = b"".join(struct.pack("<BBBH", 0xA9, value, 0x8D, address) for address, value in writes)
    code += struct.pack("<BH", 0x4C, 0x8000 + len(code))
    image = bytearray(32768)
    image[:len(code)] = code
    struct.pack_into("<H", image, 0x7FFC, 0x8000)
    return image


def mips_relay(seed):
    # r1 is a token. Send it to each processor in sequence, waiting for
    # that processor's reply in the next byte before starting the next hop.
    code = [0x24010000 | seed]  # ADDIU r1,zero,seed
    for i in range(len(SHARED)):
        code += [
            0x3C020100 + i * 0x10,  # LUI r2, base >> 16  ($01000000 + i * $100000)
            0xA0410400,             # SB r1,$400(r2)
            0x90410401,             # wait: LBU r1,$401(r2)
            0,                      # load delay
            0x1020FFFD,             # BEQ r1,zero,wait
            0,                      # branch delay
        ]
    code += [0xA0010400, 0x1000FFFF, 0]  # SB r1,$400(zero) / B . / NOP
    return struct.pack(f">{len(code)}I", *code)


def m68k_reply(ram_base):
    # Initial stack and reset vectors. Poll nonzero request, increment and
    # store reply. MOVE.B abs.l,D0 / BEQ.S / ADDQ.B #1,D0 / MOVE.B D0,abs.l / BRA.S
    return struct.pack(">IIHIHHHIH", ram_base + 0x8000, 8, 0x1039, ram_base + 0x400,
                       0x67F8, 0x5200, 0x13C0, ram_base + 0x401, 0x60FE)


def atari_banks():
    code = bytes.fromhex(
        "a9 ff 8d f0 7f a9 03 8d f1 7f "  # page $3ff of 1024
        "a9 5a 8d ff bf "                 # write last byte of window
        "a9 00 8d f1 7f "                 # page $ff
        "a9 27 8d ff bf "                 # same address, different bank
        "a9 03 8d f1 7f "                 # restore page $3ff
        "ad ff bf 85 10 4c 23 02"         # copy to fixed RAM and loop
    )
    return code


def relay_images(image, seed):
    # 5A22 in emulation mode: LDA / BEQ / CLC / ADC #1 / STA / JMP .
    snes = bytes.fromhex("ad 00 04 f0 fb 18 69 01 8d 01 04 4c 0b 02")
    # SH-2: MOV.B @R15,R0 / CMP/EQ #0,R0 / BT / ADD #1,R0 /
    # MOV.B R0,@(1,R15) / BRA . / NOP. R15 points at the request byte.
    sh2 = struct.pack(">7H", 0x60F0, 0x8800, 0x89FC, 0x7001, 0x80F1, 0xAFFE, 0x0009)
    return [
        image(RDRAM, mips_relay(seed), cpu_id=MIPS, entry_pc=0),
        image("snes.wram_128k", snes, cpu_id="snes.cpu_5a22", entry_pc=512, offset=512),
        image("genesis.boot_rom_128k", m68k_reply(0x100000)),
        image("segacd.prg_ram_512k", m68k_reply(0), cpu_id="segacd.cpu_m68000_sub"),
        image("neogeo.work_ram_64k", m68k_reply(0), cpu_id="neogeo.cpu_m68000"),
        image("sega32x.sdram_256k", sh2, cpu_id="sega32x.cpu_sh2_master",
              entry_pc=0x06000000, init_sp=0x06000400),
    ]


def generate(api, name, output, *, run=False, seed=0x41):
    """Create a new directory and bind the images to the effective board digest."""
    board = ROOT / "boards" / (name + ".bhm")
    manifest = output / "images.json"
    output.mkdir(parents=True, exist_ok=False)

    def image(target, code, **fields):
        path = output / (target + ".bin")
        with path.open("xb") as stream:
            stream.write(code)
        return dict(target_id=target, path=path, **fields)

    if name == "atari-dreamcast":
        images = [image(SDRAM, atari_banks(), cpu_id=ATARI, entry_pc=512, offset=512)]
        options = dict(ticks=128, inspect=[(SDRAM, n, 1) for n in (0x10, 0x3FFFFF, 0xFFFFFF)])
    elif name == "nes-genesis":
        images = [image("nes.boot_rom_32k", nes_tones(), extra_audio_ids=[PSG, FM])]
        options = dict(ticks=50000, evidence=output / "evidence")
    elif name == "mips-16bit":
        images = relay_images(image, seed)
        options = dict(ticks=50000, inspect=[(bank, 0x400, 2) for bank in SHARED]
                       + [(RDRAM, 0x400, 1)])
    else:
        raise ValueError("Unknown machine example")
    bound = api.write_images(manifest, board, images)
    result = dict(board=str(board), manifest=str(manifest), lock_sha256=bound["board_lock_sha256"])
    if run:
        result["run"] = api.run(board, manifest, **options)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("executable", type=Path, help="path to the BootHush executable")
    parser.add_argument("machine", choices=["atari-dreamcast", "nes-genesis", "mips-16bit"])
    parser.add_argument("output", type=Path, help="new directory for guest images and manifest")
    parser.add_argument("--run", action="store_true", help="also run headlessly and print the JSON report")
    args = parser.parse_args()
    try:
        result = generate(BootHush(args.executable), args.machine, args.output, run=args.run)
    except (BoardError, OSError, ValueError, subprocess.TimeoutExpired) as exc:
        parser.error(str(exc))
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
