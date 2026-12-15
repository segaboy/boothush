# SPDX-License-Identifier: GPL-2.0-only
"""Assemble the three Relay gameplay workers and the 68000 mailbox bridge.

One request at a time per port. The ARM60 sets bit 6 and alternates bit 7
even when the low six argument bits stay unchanged. The worker echoes both
high bits and puts its result in bits 0-5. Argument zero resets its state.
In each worker's own RAM, offsets 0x80 and 0x81 hold command and state.
"""
from hashlib import sha256

from guest_asm import Asm6502, AsmGb, AsmZ80


def emit_bridge(a, abi):
    """Inline in the conductor's poll loop. Clobbers D0, D1 and flags."""
    base = abi["m68k_work_ram_base"]
    for i, part in enumerate(("sms", "5200", "gb")):
        port = abi[f"m68k_{part}_mbox_addr"]
        # The mailboxes have independent read and write latches. Forward
        # changes only. Never wait on the music CPU for a worker to reply.
        for src, dst, saved, name in (
            (base + 0x610 + i, port, base + 0x618 + i, "posted"),
            (port, base + 0x614 + i, base + 0x614 + i, "replied"),
        ):
            skip = f"relay_{part}_{name}"
            a.move_b_abs_dn(src, 0)
            a.move_b_abs_dn(saved, 1)
            a.w(0xb001, text="CMP.B D1,D0")
            a.bcc("beq", skip)
            a.move_b_dn_abs(0, dst)
            if dst != saved:
                a.move_b_dn_abs(0, saved)
            a.label(skip)


def _plates():
    """Master System Z80A. Latch either or both pressed plates until reset."""
    port = 0x6000
    a = AsmZ80()
    a.ld_bc_imm(0)  # B = last command, C = circuit bits
    a.label("poll")
    a.ld_a_mem(port)
    a.emit([0xb8], "CP B")
    a.jr_z("poll")
    a.emit([0x47], "LD B,A")
    a.ld_mem_a(0x80)
    a.and_imm(63)
    a.jr_z("store")
    a.and_imm(3)
    a.emit([0xb1], "OR C")
    a.label("store")
    a.emit([0x4f], "LD C,A")
    a.ld_mem_a(0x81)
    a.emit([0x78], "LD A,B")
    a.and_imm(0xc0)
    a.emit([0xb1], "OR C")
    a.ld_mem_a(port)
    a.jr("poll")
    return a.link()


def _floor():
    """Atari 5200 6502C. One 60-step period per four seconds of game time."""
    port, last, phase = 0xe900, 0x80, 0x81
    a = Asm6502(0x200, rom_size=0x100)
    a.label("start")
    a.lda_imm(0)
    a.sta_zp(last)
    a.sta_zp(phase)
    a.label("poll")
    a.lda_abs(port)
    a.cmp_zp(last)
    a.beq("poll")
    a.sta_zp(last)
    a.and_imm(63)
    a.beq("reset")
    a.inc_zp(phase)
    a.lda_zp(phase)
    a.cmp_imm(60)
    a.bcc("reply")
    a.label("reset")
    a.lda_imm(0)
    a.sta_zp(phase)
    a.label("reply")
    a.lda_zp(last)
    a.and_imm(0xc0)
    a.eor_zp(phase)  # disjoint tag and state bits
    a.sta_abs(port)
    a.jmp("poll")
    # The board starts directly in RAM at $0200, without ROM vectors.
    return a.link("start")[:len(a.buf)]


def _sentry():
    """Game Boy LR35902. Require 45 consecutive tracking polls per shot."""
    port = 0xfe00
    a = AsmGb()
    a.emit([0x01, 0, 0])  # LD BC,0. B = last command, C = charge
    a.label("poll")
    a.ld_a_mem(port)
    a.emit([0xb8])  # CP B
    a.jr_z("poll")
    a.emit([0x47])  # LD B,A
    a.ld_mem_a(0xc080)
    a.emit([0xe6, 63])  # AND 63
    a.cp_imm(2)
    a.jr_nz("reset")
    a.emit([0x79])  # LD A,C
    a.cp_imm(45)
    a.jr_nz("advance")
    a.ld_a_imm(0)
    a.label("advance")
    a.emit([0x3c])  # INC A
    a.jr("store")
    a.label("reset")
    a.ld_a_imm(0)
    a.label("store")
    a.emit([0x4f])  # LD C,A
    a.ld_mem_a(0xc081)
    a.emit([0x78, 0xe6, 0xc0, 0xb1])  # LD A,B / AND $C0 / OR C
    a.ld_mem_a(port)
    a.jr("poll")
    return a.link()


def add_workers(directory, manifest):
    """The three audio devices remain driven by the Genesis conductor."""
    for name, cpu, bank, offset, pc, data in (
        ("plates", "sms.cpu_z80a", "sms.ram_8k", 0, 0, _plates()),
        ("floor", "atari5200.cpu_6502c", "atari5200.ram_16k", 0x200, 0x200, _floor()),
        ("sentry", "gameboy.cpu_lr35902", "gameboy.wram_8k", 0, 0xc000, _sentry()),
    ):
        path = directory / f"relay_{name}.bin"
        with path.open("xb") as output:
            output.write(data)
        manifest["images"].append(dict(target_id=bank, path=path.name, offset=offset,
                                       cpu_id=cpu, entry_pc=pc, sha256=sha256(data).hexdigest()))
