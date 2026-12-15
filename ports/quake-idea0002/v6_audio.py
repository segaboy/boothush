"""Original guest diagnostics for the two additional IDEA-0002 v6 audio devices.

Each worker writes to both a base device and an expansion on its own bus.
Addresses refer to the custom board. No host audio generation is involved.
"""
from pathlib import Path
import struct


def _atari7800():
    code = bytearray()
    # TIA channel 0, then POKEY channel 1 at 1789773 / (2 * 28 * 64) Hz.
    for addr, value in ((0xE815, 4), (0xE817, 20), (0xE819, 3),
                        (0x4008, 0), (0x4000, 63), (0x4001, 0xAA), (0x4009, 0)):
        code.extend((0xA9, value, 0x8D, addr & 255, addr >> 8))  # LDA #imm / STA abs
    code.extend(struct.pack("<BH", 0x4C, 0x200 + len(code)))  # JMP to self
    return bytes(code)


def _intellivision():
    words = []
    # CP1610 word addresses. Independent PSG channel A periods and volumes
    # give each device a distinct, measurable frequency and peak amplitude.
    for base, period, volume in ((0x180, 160, 12), (0x1A0, 96, 9)):
        for reg, value in ((0, period), (4, 0), (8, 0x3E), (11, volume)):
            words.extend((0x02B8, value, 0x0240, base + reg))  # MVII #imm,R0 / MVO R0,addr
    words.extend((0x02BF, len(words)))  # MVII #here,R7 (PC)
    return struct.pack(f">{len(words)}H", *words)


def add_audio_workers(image, directory):
    """Append the two independent programs to a guest image manifest in place."""
    workers = (
        ("atari7800.cpu_6502c", "atari7800.sram_4k", "atari7800.tia_audio",
         "atari7800.addon_pokey", 0x200, "a7800_audio_v6.bin", _atari7800()),
        ("intellivision.cpu_cp1610", "intellivision.ram_scratch_240b", "intellivision.psg_8914",
         "intellivision.addon_ecs_psg", 0, "intv_audio_v6.bin", _intellivision()),
    )
    for cpu, target, base_chip, expansion, start, name, code in workers:
        with (Path(directory) / name).open("xb") as binary:
            binary.write(code)
        image["images"].append({"target_id": target, "path": name, "offset": start, "cpu_id": cpu,
                                "entry_pc": start, "paired_audio_id": base_chip,
                                "extra_audio_ids": [expansion]})
