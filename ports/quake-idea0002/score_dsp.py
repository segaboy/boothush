"""Undertow players for the custom AICA ARM and Saturn 68EC000 audio buses.

One held mailbox byte selects a pitch from the instrument's score, or 128
for release. Zero rearms the command detector. Only game command 2 replies.
Voice 0 holds music while voice 1 plays and releases the independent gate cue.
"""
import hashlib
from pathlib import Path
import struct

from guest_asm import Asm68k
from score_instruments import voice


AICA = "dreamcast.aica_dsp"
SCSP = "saturn.scsp_fh1"
PORTS = {AICA: 0x40007d, SCSP: 0x400079}
TABLE = 0x1000
LAST_COMMAND = 0x1800
WORKERS = {
    AICA: ("dreamcast.aica_arm7", "dreamcast.audio_ram_2m"),
    SCSP: ("saturn.cpu_m68ec000", "saturn.sound_ram_512k"),
}


def _table(part, score):
    """Pack frequency and volume/control words in the reader's native byte order."""
    table = bytearray(256 * 4)
    levels = {}
    for _, instrument, pitch, _, gain in score:
        if instrument != part:
            continue
        if pitch == 2 or not 1 <= pitch <= 127 or levels.setdefault(pitch, gain) != gain:
            raise ValueError(f"Unencodable pitch {pitch} on {part}")
        packet = voice(part, pitch, gain)
        if [(reg, width) for reg, width, _ in packet] != [(i, 1) for i in range(4)]:
            raise ValueError(f"Unexpected DSP register layout on {part}")
        lo, hi, level, control = (value for _, _, value in packet)
        struct.pack_into("<HH" if part == AICA else ">HH", table, 4 * pitch,
                         lo | (hi << 8), level | (control << 8))
    if not levels:
        raise ValueError(f"Missing score part {part}")
    return table


def _arm():
    # ARM state, little-endian. R0/R1 point at the mailbox and sound device,
    # R2/R3 at the pitch table and RAM status. R4 is the last sampled byte.
    words, labels, branches = [], {}, []

    def branch(condition, target):
        branches.append((len(words), target))
        words.append(condition << 28 | 0x0a000000)

    words.extend([0xe3a00608,   # MOV r0,#0x00800000
                  0xe2801a01,   # ADD r1,r0,#0x1000
                  0xe2800a02,   # ADD r0,r0,#0x2000
                  0xe3a02a01,   # MOV r2,#0x1000
                  0xe2823b02,   # ADD r3,r2,#0x800
                  0xe3a04000,   # MOV r4,#0
                  0xe3a05000,   # MOV r5,#0 (gate countdown)
                  0xe3a08000])  # MOV r8,#0 (voice off)
    labels["poll"] = len(words)
    words.extend([0xef000000] * 8)  # Modeled standby between samples.
    words.append(0xe3550000)       # CMP r5,#0
    branch(0, "read")
    words.extend([0xe2555001,      # SUBS r5,r5,#1
                  0x05c1800b])     # STRBEQ r8,[r1,#11]
    labels["read"] = len(words)
    words.extend([0xe5d06000,      # LDRB r6,[r0]
                  0xe1560004])     # CMP r6,r4
    branch(0, "poll")
    words.extend([0xe1a04006,      # MOV r4,r6
                  0xe3540002])     # CMP r4,#2
    branch(0, "gate")
    words.extend([0xe3540080,      # CMP r4,#128
                  0x05c18003])     # STRBEQ r8,[r1,#3]
    branch(0, "record")
    words.extend([0xe7927104,      # LDR r7,[r2,r4,LSL #2]
                  0xe3570000])     # CMP r7,#0 (idle or unused pitch)
    branch(0, "poll")
    words.append(0xe5817000)       # STR r7,[r1]
    labels["record"] = len(words)
    words.append(0xe5c34000)       # STRB r4,[r3]
    branch(14, "poll")
    labels["gate"] = len(words)
    words.extend([0xe59f7010,      # LDR r7,[pc,#16] -> gate packet
                  0xe5817008,      # STR r7,[r1,#8]
                  0xe3a05a02,      # MOV r5,#8192 (about 96 ms)
                  0xe3a0708b,      # MOV r7,#0x8b
                  0xe5c07000])     # STRB r7,[r0]
    branch(14, "poll")
    words.append(0x80d00000 | 659)
    for index, target in branches:
        words[index] |= (labels[target] - index - 2) & 0xffffff
    return struct.pack(f"<{len(words)}I", *words)


def _saturn():
    mailbox, sound = 0x100800, 0x100000
    a = Asm68k(0, TABLE)
    a.reset_vectors(0x07fffc, "start")
    a.label("start")
    a.movea_l_imm(TABLE, 0)
    a.moveq(0, 0)
    a.moveq(0, 4)
    a.moveq(0, 5)
    a.label("poll")
    # Bounded delay between samples. Keep servicing music during the gate cue.
    a.move_l_imm_dn(54321, 6)
    a.w(0x8cfc, 7, text="DIVU.W #7,D6")
    a.tst_l(5)
    a.bcc("beq", "read")
    a.subq_l(1, 5)
    a.bcc("bne", "read")
    a.move_b_imm_abs(0, sound + 11)
    a.label("read")
    a.move_b_abs_dn(mailbox, 0)
    a.cmp_l(0, 4)
    a.bcc("beq", "poll")
    a.move_l_dn_dn(0, 4)
    a.cmpi_b(2, 0)
    a.bcc("beq", "gate")
    a.cmpi_b(128, 0)
    a.bcc("beq", "release")
    a.move_l_dn_dn(0, 1)
    a.lsl_l(2, 1)
    a.move_w_idx_dn(0, 1, 3)
    a.bcc("beq", "poll")   # No frequency for idle or an unused pitch.
    a.move_w_dn_abs(3, sound)
    a.addq_l(2, 1)
    a.move_w_idx_dn(0, 1, 3)
    a.move_w_dn_abs(3, sound + 2)
    a.bcc("bra", "record")
    a.label("release")
    a.move_b_imm_abs(0, sound + 3)
    a.label("record")
    a.move_b_dn_abs(0, LAST_COMMAND)
    a.bcc("bra", "poll")
    a.label("gate")
    a.move_w_imm_abs(523, sound + 8)
    a.move_w_imm_abs(0x80d0, sound + 10)
    a.move_l_imm_dn(5000, 5)
    a.move_b_imm_abs(0x8a, mailbox)
    a.bcc("bra", "poll")
    return a.link()


def configure_dsp(manifest, directory, score=None):
    """Replace the Sluice worker paths or install both workers for preview."""
    from undertow import compose

    if score is None:
        score = compose()
    images = manifest["images"]
    for part, (cpu, bank) in WORKERS.items():
        entries = [image for image in images if image.get("cpu_id") == cpu]
        if len(entries) > 1 or (entries and entries[0]["target_id"] != bank):
            raise ValueError(f"Ambiguous or incorrect sound RAM for {cpu}")
        code = _arm() if part == AICA else _saturn()
        if len(code) > TABLE:
            raise ValueError(f"Player overlaps pitch table for {cpu}")
        program = code.ljust(TABLE, b"\x00") + _table(part, score)
        path = Path(directory) / (cpu.replace(".", "_") + "_score.bin")
        with path.open("xb") as output:
            output.write(program)
        if entries:
            image = entries[0]
        else:
            image = {"target_id": bank, "offset": 0, "cpu_id": cpu, "paired_audio_id": part}
            if part == AICA:
                image.update(entry_pc=0, init_sp=0x001ff000)
            images.append(image)
        image["path"] = path.name
        if "sha256" in image:
            image["sha256"] = hashlib.sha256(program).hexdigest()
