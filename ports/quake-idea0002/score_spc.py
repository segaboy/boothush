"""Assemble the v7 SPC700 gate and melody player in one 64 KiB ARAM image."""
from pathlib import Path

from build_sluice_guest import build_spc700_sluice
from guest_asm import AsmSpc700
from score_instruments import SHARED_SPC_BRR, SHARED_SPC_BRR_OFFSET, SHARED_SPC_DIR, SHARED_SPC_DIR_OFFSET, voice


PORTS = {"snes.dsp_sdsp": 0x300003}
GATE_LAST = 0x20
MELODY_LAST = 0x21
GAIN = 0x0500
PITCH_LOW = 0x0600
PITCH_HIGH = 0x0700
TABLE_REGS = ((GAIN, 0x10), (PITCH_LOW, 0x12), (PITCH_HIGH, 0x13))


def _player(abi, score=None):
    """CPUIO0 accepts a gate edge, CPUIO1 accepts a held musical command.

    Idle rearms the mailbox. 0x80 releases voice 1. Other bytes hold a
    seven-bit pitch and an accent bit. Only handled commands are echoed.
    """
    from undertow import compose

    gate, impact = build_spc700_sluice(abi)
    s = AsmSpc700(abi["spc700_driver_entry"])
    s.label("entry")
    # Preserve the existing driver setup, global gain, directory and voice 0.
    # Its straight-line prefix has no branches to relocate.
    init = gate.labels["poll_host"] - gate.base
    if any(offset < init for offset, *_ in gate.fixups):
        raise ValueError("SPC700 gate initialization requires relocation")
    s.emit(gate.buf[:init], "Sluice gate initialization")
    s.write_dsp(0x14, 1)  # Voice 1 uses the second directory entry.
    s.label("poll")
    s.mov_a_dp(0xF4)
    s.cmp_a_dp(GATE_LAST)
    s.beq("music")
    s.mov_dp_a(GATE_LAST)
    s.cmp_a_imm(0x5A)
    s.bne("music")
    s.write_dsp(0x4C, 1)
    s.mov_dp_imm(0xF4, 0xA5)

    s.label("music")
    s.mov_a_dp(0xF5)
    s.cmp_a_dp(MELODY_LAST)
    s.beq("poll")
    s.mov_dp_a(MELODY_LAST)
    s.cmp_a_imm(0)
    s.beq("poll")
    s.cmp_a_imm(0x80)
    s.bne("note")
    s.write_dsp(0x5C, 2)
    s.bra("ack")

    s.label("note")
    s.emit([0x5D], "MOV X,A")
    for table, reg in TABLE_REGS:
        s.emit([0xF5, 0, table >> 8], f"MOV A,!{table:04X}+X")
        if table == GAIN:
            s.beq("poll")  # Unused command, no register changes or ACK.
        s.mov_dp_imm(0xF2, reg)
        s.mov_dp_a(0xF3)
        if table == GAIN:
            s.mov_dp_imm(0xF2, 0x11)
            s.mov_dp_a(0xF3)
    s.write_dsp(0x5C, 0)
    s.write_dsp(0x4C, 2)
    s.label("ack")
    s.mov_a_dp(MELODY_LAST)
    s.mov_dp_a(0xF5)
    s.bra("poll")

    if s.pc > 0x0400:
        raise ValueError("SPC700 player overlaps BRR source directory")
    aram = bytearray(s.link_aram("entry", brr_blocks=impact))
    aram[SHARED_SPC_DIR_OFFSET:SHARED_SPC_DIR_OFFSET + len(SHARED_SPC_DIR)] = SHARED_SPC_DIR
    aram[SHARED_SPC_BRR_OFFSET:SHARED_SPC_BRR_OFFSET + len(SHARED_SPC_BRR)] = SHARED_SPC_BRR
    for _, part, note, _, gain in compose() if score is None else score:
        if part not in PORTS:
            continue
        if not 1 <= note <= 127 or gain not in (9, 11):
            raise ValueError(f"cannot encode SPC700 command for note {note} gain {gain}")
        command = note | (0x80 if gain == 11 else 0)
        regs = {reg: value for reg, _, value in voice(part, note, gain, shared=True)}
        for table, reg in TABLE_REGS:
            aram[table + command] = regs[reg]
    return bytes(aram)


def configure_spc(manifest, directory, abi, score=None):
    """Replace the existing SPC700 program or install it in an audio-only guest."""
    if abi["m68k_spc_port_addrs"][:2] != [0x300001, PORTS["snes.dsp_sdsp"]]:
        raise ValueError("unexpected SPC700 mailbox mapping")
    path = Path(directory) / "spc_score.aram"
    program = _player(abi, score)
    with path.open("xb") as out:
        out.write(program)
    image = dict(target_id="snes.aram_64k", path=path.name, offset=0, entry_pc=abi["spc700_driver_entry"])
    images = manifest["images"]
    images[:] = [entry for entry in images if entry["target_id"] != image["target_id"]]
    images.append(image)
