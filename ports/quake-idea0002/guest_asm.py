#!/usr/bin/env python3
"""Reproducible Motorola 68000, MOS 6502/6507, and Sony SPC700 guest assemblers for IDEA-0002.

Produces binary images, symbol maps, linker assertions, and disassembly listings
derived from the locked board contract (boards/idea0002-full-v1.generated.json).
"""
import struct


class Asm68k:
    """Big-endian Motorola 68000 assembler with label resolution and disassembly."""

    CC = {
        "bra": 0x0, "bhi": 0x2, "bls": 0x3, "bcc": 0x4, "bcs": 0x5,
        "bne": 0x6, "beq": 0x7, "bpl": 0xA, "bmi": 0xB, "bge": 0xC,
        "blt": 0xD, "bgt": 0xE, "ble": 0xF,
    }

    def __init__(self, base_addr=0, max_size=0x20000):
        self.base = base_addr
        self.max_size = max_size
        self.buf = bytearray()
        self.labels = {}
        self.fixups = []  # (offset, kind, label, inst_pc)
        self.listing = []

    @property
    def pc(self):
        return self.base + len(self.buf)

    def label(self, name):
        if name in self.labels:
            raise ValueError(f"duplicate 68k label: {name}")
        self.labels[name] = self.pc
        self.listing.append((self.pc, f"{name}:", b""))

    def emit_bytes(self, data, text=""):
        addr = self.pc
        self.buf.extend(data)
        if text:
            self.listing.append((addr, text, bytes(data)))

    def w(self, *words, text=""):
        data = b"".join(struct.pack(">H", x & 0xFFFF) for x in words)
        self.emit_bytes(data, text)

    def align2(self):
        if len(self.buf) & 1:
            self.buf.append(0)

    def reset_vectors(self, init_sp, entry_label):
        if len(self.buf) != 0:
            raise ValueError("reset_vectors must be at offset 0")
        self.emit_bytes(struct.pack(">I", init_sp), f"DC.L 0x{init_sp:08X} ; initial SP")
        off = len(self.buf)
        self.emit_bytes(b"\x00\x00\x00\x00", f"DC.L {entry_label} ; initial PC")
        self.fixups.append((off, "abs32", entry_label, self.base + off))

    def nop(self):
        self.w(0x4E71, text="NOP")

    def rts(self):
        self.w(0x4E75, text="RTS")

    def moveq(self, imm8, dn):
        self.w(0x7000 | (dn << 9) | (imm8 & 0xFF), text=f"MOVEQ #{imm8},D{dn}")

    def movea_l_imm(self, imm32, an):
        self.w(0x207C | (an << 9), (imm32 >> 16) & 0xFFFF, imm32 & 0xFFFF, text=f"MOVEA.L #0x{imm32:08X},A{an}")

    def movea_l_label(self, lbl, an):
        self.w(0x207C | (an << 9), text=f"MOVEA.L #{lbl},A{an}")
        off = len(self.buf)
        self.emit_bytes(b"\x00\x00\x00\x00")
        self.fixups.append((off, "abs32", lbl, self.base + off))

    def movea_l_dn(self, dn, an):
        self.w(0x2040 | (an << 9) | dn, text=f"MOVEA.L D{dn},A{an}")

    def move_l_an_dn(self, an, dn):
        self.w(0x2008 | (dn << 9) | an, text=f"MOVE.L A{an},D{dn}")

    def move_l_dn_dn(self, src, dst):
        self.w(0x2000 | (dst << 9) | src, text=f"MOVE.L D{src},D{dst}")

    def move_w_dn_dn(self, src, dst):
        self.w(0x3000 | (dst << 9) | src, text=f"MOVE.W D{src},D{dst}")

    def move_b_dn_dn(self, src, dst):
        self.w(0x1000 | (dst << 9) | src, text=f"MOVE.B D{src},D{dst}")

    def move_b_imm_abs(self, imm8, addr):
        self.w(0x13FC, imm8 & 0xFF, (addr >> 16) & 0xFFFF, addr & 0xFFFF, text=f"MOVE.B #0x{imm8:02X},0x{addr:06X}.L")

    def move_w_imm_abs(self, imm16, addr):
        self.w(0x33FC, imm16 & 0xFFFF, (addr >> 16) & 0xFFFF, addr & 0xFFFF, text=f"MOVE.W #0x{imm16:04X},0x{addr:06X}.L")

    def move_l_imm_abs(self, imm32, addr):
        self.w(0x23FC, (imm32 >> 16) & 0xFFFF, imm32 & 0xFFFF, (addr >> 16) & 0xFFFF, addr & 0xFFFF,
               text=f"MOVE.L #0x{imm32:08X},0x{addr:06X}.L")

    def move_b_abs_dn(self, addr, dn):
        self.w(0x1039 | (dn << 9), (addr >> 16) & 0xFFFF, addr & 0xFFFF, text=f"MOVE.B 0x{addr:06X}.L,D{dn}")

    def move_w_abs_dn(self, addr, dn):
        self.w(0x3039 | (dn << 9), (addr >> 16) & 0xFFFF, addr & 0xFFFF, text=f"MOVE.W 0x{addr:06X}.L,D{dn}")

    def move_l_abs_dn(self, addr, dn):
        self.w(0x2039 | (dn << 9), (addr >> 16) & 0xFFFF, addr & 0xFFFF, text=f"MOVE.L 0x{addr:06X}.L,D{dn}")

    def move_b_dn_abs(self, dn, addr):
        self.w(0x13C0 | dn, (addr >> 16) & 0xFFFF, addr & 0xFFFF, text=f"MOVE.B D{dn},0x{addr:06X}.L")

    def move_w_dn_abs(self, dn, addr):
        self.w(0x33C0 | dn, (addr >> 16) & 0xFFFF, addr & 0xFFFF, text=f"MOVE.W D{dn},0x{addr:06X}.L")

    def move_l_dn_abs(self, dn, addr):
        self.w(0x23C0 | dn, (addr >> 16) & 0xFFFF, addr & 0xFFFF, text=f"MOVE.L D{dn},0x{addr:06X}.L")

    def move_b_postinc_dn(self, an, dn):
        self.w(0x1018 | (dn << 9) | an, text=f"MOVE.B (A{an})+,D{dn}")

    def move_b_dn_postinc(self, dn, an):
        self.w(0x10C0 | (an << 9) | dn, text=f"MOVE.B D{dn},(A{an})+")

    def move_b_imm_postinc(self, imm8, an):
        self.w(0x10FC | (an << 9), imm8 & 0xFF, text=f"MOVE.B #0x{imm8:02X},(A{an})+")

    def move_b_ind_dn(self, an, dn):
        self.w(0x1010 | (dn << 9) | an, text=f"MOVE.B (A{an}),D{dn}")

    def move_b_dn_ind(self, dn, an):
        self.w(0x1080 | (an << 9) | dn, text=f"MOVE.B D{dn},(A{an})")

    def move_w_ind_dn(self, an, dn):
        self.w(0x3010 | (dn << 9) | an, text=f"MOVE.W (A{an}),D{dn}")

    def move_w_dn_ind(self, dn, an):
        self.w(0x3080 | (an << 9) | dn, text=f"MOVE.W D{dn},(A{an})")

    def move_w_postinc_dn(self, an, dn):
        self.w(0x3018 | (dn << 9) | an, text=f"MOVE.W (A{an})+,D{dn}")

    def move_w_dn_postinc(self, dn, an):
        self.w(0x30C0 | (an << 9) | dn, text=f"MOVE.W D{dn},(A{an})+")

    def move_l_postinc_dn(self, an, dn):
        self.w(0x2018 | (dn << 9) | an, text=f"MOVE.L (A{an})+,D{dn}")

    def move_l_dn_postinc(self, dn, an):
        self.w(0x20C0 | (an << 9) | dn, text=f"MOVE.L D{dn},(A{an})+")

    def move_b_idx_dn(self, an, dm, dn):
        self.w(0x1030 | (dn << 9) | an, (dm << 12), text=f"MOVE.B (A{an},D{dm}.W),D{dn}")

    def move_w_idx_dn(self, an, dm, dn):
        self.w(0x3030 | (dn << 9) | an, (dm << 12), text=f"MOVE.W (A{an},D{dm}.W),D{dn}")

    def move_w_dn_idx(self, dn, an, dm):
        self.w(0x3180 | (an << 9) | dn, (dm << 12), text=f"MOVE.W D{dn},(A{an},D{dm}.W)")

    def move_l_imm_dn(self, imm32, dn):
        self.w(0x203C | (dn << 9), (imm32 >> 16) & 0xFFFF, imm32 & 0xFFFF, text=f"MOVE.L #0x{imm32:08X},D{dn}")

    def clr_l(self, dn):
        self.w(0x4280 | dn, text=f"CLR.L D{dn}")

    def clr_w(self, dn):
        self.w(0x4240 | dn, text=f"CLR.W D{dn}")

    def clr_b(self, dn):
        self.w(0x4200 | dn, text=f"CLR.B D{dn}")

    def addq_l(self, imm, dn):
        self.w(0x5080 | ((imm & 7) << 9) | dn, text=f"ADDQ.L #{imm},D{dn}")

    def subq_l(self, imm, dn):
        self.w(0x5180 | ((imm & 7) << 9) | dn, text=f"SUBQ.L #{imm},D{dn}")

    def add_l(self, src, dst):
        self.w(0xD080 | (dst << 9) | src, text=f"ADD.L D{src},D{dst}")

    def adda_l(self, dn, an):
        self.w(0xD1C0 | (an << 9) | dn, text=f"ADDA.L D{dn},A{an}")

    def sub_l(self, src, dst):
        self.w(0x9080 | (dst << 9) | src, text=f"SUB.L D{src},D{dst}")

    def and_l(self, src, dst):
        self.w(0xC080 | (dst << 9) | src, text=f"AND.L D{src},D{dst}")

    def or_l(self, src, dst):
        self.w(0x8080 | (dst << 9) | src, text=f"OR.L D{src},D{dst}")

    def ori_l(self, imm32, dn):
        self.w(0x0080 | dn, (imm32 >> 16) & 0xFFFF, imm32 & 0xFFFF, text=f"ORI.L #0x{imm32:08X},D{dn}")

    def ext_l(self, dn):
        self.w(0x48C0 | dn, text=f"EXT.L D{dn}")

    def addi_l(self, imm32, dn):
        self.w(0x0680 | dn, (imm32 >> 16) & 0xFFFF, imm32 & 0xFFFF, text=f"ADDI.L #0x{imm32:08X},D{dn}")

    def andi_l(self, imm32, dn):
        self.w(0x0280 | dn, (imm32 >> 16) & 0xFFFF, imm32 & 0xFFFF, text=f"ANDI.L #0x{imm32:08X},D{dn}")

    def andi_b(self, imm8, dn):
        self.w(0x0200 | dn, imm8 & 0xFF, text=f"ANDI.B #0x{imm8:02X},D{dn}")

    def lsr_l(self, imm, dn):
        self.w(0xE088 | ((imm & 7) << 9) | dn, text=f"LSR.L #{imm},D{dn}")

    def lsl_l(self, imm, dn):
        self.w(0xE188 | ((imm & 7) << 9) | dn, text=f"LSL.L #{imm},D{dn}")

    def lsl_l_reg(self, cnt_dn, dst_dn):
        self.w(0xE1A8 | (cnt_dn << 9) | dst_dn, text=f"LSL.L D{cnt_dn},D{dst_dn}")

    def btst_dn(self, bit_dn, val_dn):
        self.w(0x0100 | (bit_dn << 9) | val_dn, text=f"BTST D{bit_dn},D{val_dn}")

    def tst_b(self, dn):
        self.w(0x4A00 | dn, text=f"TST.B D{dn}")

    def tst_w(self, dn):
        self.w(0x4A40 | dn, text=f"TST.W D{dn}")

    def tst_l(self, dn):
        self.w(0x4A80 | dn, text=f"TST.L D{dn}")

    def cmpi_b(self, imm8, dn):
        self.w(0x0C00 | dn, imm8 & 0xFF, text=f"CMPI.B #0x{imm8:02X},D{dn}")

    def cmpi_w(self, imm16, dn):
        self.w(0x0C40 | dn, imm16 & 0xFFFF, text=f"CMPI.W #0x{imm16:04X},D{dn}")

    def cmpi_l(self, imm32, dn):
        self.w(0x0C80 | dn, (imm32 >> 16) & 0xFFFF, imm32 & 0xFFFF, text=f"CMPI.L #0x{imm32:08X},D{dn}")

    def cmp_l(self, src, dst):
        self.w(0xB080 | (dst << 9) | src, text=f"CMP.L D{src},D{dst}")

    def cmp_w(self, src, dst):
        self.w(0xB040 | (dst << 9) | src, text=f"CMP.W D{src},D{dst}")

    def bcc(self, name, lbl):
        cc = self.CC[name.lower()]
        inst_pc = self.pc
        self.w(0x6000 | (cc << 8), text=f"{name.upper()}.W {lbl}")
        off = len(self.buf)
        self.emit_bytes(b"\x00\x00")
        self.fixups.append((off, "rel16", lbl, inst_pc + 2))

    def bsr(self, lbl):
        inst_pc = self.pc
        self.w(0x6100, text=f"BSR.W {lbl}")
        off = len(self.buf)
        self.emit_bytes(b"\x00\x00")
        self.fixups.append((off, "rel16", lbl, inst_pc + 2))

    def dbra(self, dn, lbl):
        inst_pc = self.pc
        self.w(0x51C8 | dn, text=f"DBRA D{dn},{lbl}")
        off = len(self.buf)
        self.emit_bytes(b"\x00\x00")
        self.fixups.append((off, "rel16", lbl, inst_pc + 2))

    def link(self):
        if len(self.buf) > self.max_size:
            raise ValueError(f"68k image size {len(self.buf)} exceeds linker bound {self.max_size}")
        out = bytearray(self.buf)
        for off, kind, lbl, ref_pc in self.fixups:
            if lbl not in self.labels:
                raise ValueError(f"undefined 68k label: {lbl}")
            target = self.labels[lbl]
            if kind == "abs32":
                struct.pack_into(">I", out, off, target)
            elif kind == "rel16":
                disp = target - ref_pc
                if not (-32768 <= disp <= 32767):
                    raise ValueError(f"rel16 branch out of range to {lbl}: {disp}")
                struct.pack_into(">h", out, off, disp)
        return bytes(out)

    def disassembly_text(self):
        lines = []
        for addr, text, raw in self.listing:
            lines.append(f"0x{addr:06X}: {raw.hex():16s} {text}")
        return "\n".join(lines) + "\n"


class Asm6502:
    """Little-endian MOS 6502 / 6507 assembler with label resolution."""

    def __init__(self, base_addr=0x1000, rom_size=0x1000):
        self.base = base_addr
        self.rom_size = rom_size
        self.buf = bytearray()
        self.labels = {}
        self.fixups = []
        self.listing = []

    @property
    def pc(self):
        return self.base + len(self.buf)

    def label(self, name):
        self.labels[name] = self.pc
        self.listing.append((self.pc, f"{name}:"))

    def emit(self, bs, text=""):
        addr = self.pc
        self.buf.extend(bs)
        if text:
            self.listing.append((addr, text))

    def op0(self, opcode, text): self.emit([opcode], text)
    def op1(self, opcode, v, text): self.emit([opcode, v & 0xFF], text)
    def op2(self, opcode, v, text): self.emit([opcode, v & 0xFF, (v >> 8) & 0xFF], text)

    def lda_imm(self, v): self.op1(0xA9, v, f"LDA #${v:02X}")
    def lda_zp(self, a): self.op1(0xA5, a, f"LDA ${a:02X}")
    def lda_abs(self, a): self.op2(0xAD, a, f"LDA ${a:04X}")
    def ldx_imm(self, v): self.op1(0xA2, v, f"LDX #${v:02X}")
    def ldx_zp(self, a): self.op1(0xA6, a, f"LDX ${a:02X}")
    def ldy_imm(self, v): self.op1(0xA0, v, f"LDY #${v:02X}")
    def sta_zp(self, a): self.op1(0x85, a, f"STA ${a:02X}")
    def sta_abs(self, a): self.op2(0x8D, a, f"STA ${a:04X}")
    def stx_zp(self, a): self.op1(0x86, a, f"STX ${a:02X}")
    def stx_abs(self, a): self.op2(0x8E, a, f"STX ${a:04X}")
    def sty_zp(self, a): self.op1(0x84, a, f"STY ${a:02X}")
    def sty_abs(self, a): self.op2(0x8C, a, f"STY ${a:04X}")
    def txs(self): self.op0(0x9A, "TXS")
    def cld(self): self.op0(0xD8, "CLD")
    def sei(self): self.op0(0x78, "SEI")
    def clc(self): self.op0(0x18, "CLC")
    def nop(self): self.op0(0xEA, "NOP")
    def inx(self): self.op0(0xE8, "INX")
    def dex(self): self.op0(0xCA, "DEX")
    def iny(self): self.op0(0xC8, "INY")
    def dey(self): self.op0(0x88, "DEY")
    def inc_zp(self, a): self.op1(0xE6, a, f"INC ${a:02X}")
    def dec_zp(self, a): self.op1(0xC6, a, f"DEC ${a:02X}")
    def and_imm(self, v): self.op1(0x29, v, f"AND #${v:02X}")
    def ora_imm(self, v): self.op1(0x09, v, f"ORA #${v:02X}")
    def eor_imm(self, v): self.op1(0x49, v, f"EOR #${v:02X}")
    def eor_zp(self, a): self.op1(0x45, a, f"EOR ${a:02X}")
    def cmp_imm(self, v): self.op1(0xC9, v, f"CMP #${v:02X}")
    def cmp_zp(self, a): self.op1(0xC5, a, f"CMP ${a:02X}")
    def cpx_imm(self, v): self.op1(0xE0, v, f"CPX #${v:02X}")
    def lsr_a(self): self.op0(0x4A, "LSR A")

    def branch(self, opcode, name, lbl):
        self.emit([opcode], f"{name} {lbl}")
        off = len(self.buf)
        self.buf.append(0)
        self.fixups.append((off, "rel8", lbl, self.pc))

    def beq(self, lbl): self.branch(0xF0, "BEQ", lbl)
    def bne(self, lbl): self.branch(0xD0, "BNE", lbl)
    def bcc(self, lbl): self.branch(0x90, "BCC", lbl)
    def bcs(self, lbl): self.branch(0xB0, "BCS", lbl)
    def jmp(self, lbl):
        self.emit([0x4C], f"JMP {lbl}")
        off = len(self.buf)
        self.buf.extend(b"\x00\x00")
        self.fixups.append((off, "abs16", lbl, self.pc))

    def link(self, entry_label):
        if len(self.buf) > self.rom_size - 6:
            raise ValueError("6502 ROM image overflows vector table")
        out = bytearray([0xEA] * self.rom_size)
        out[:len(self.buf)] = self.buf
        for off, kind, lbl, ref_pc in self.fixups:
            target = self.labels[lbl]
            if kind == "rel8":
                disp = target - ref_pc
                if not (-128 <= disp <= 127):
                    raise ValueError(f"6502 branch out of range to {lbl}: {disp}")
                out[off] = disp & 0xFF
            elif kind == "abs16":
                struct.pack_into("<H", out, off, target)
        entry = self.labels[entry_label]
        struct.pack_into("<H", out, self.rom_size - 4, entry)  # Reset vector ($1FFC or $FFFC)
        struct.pack_into("<H", out, self.rom_size - 2, entry)  # IRQ/BRK vector
        return bytes(out)


class AsmSpc700:
    """Little-endian Sony SPC700 assembler + authentic Sony BRR sample encoder."""

    def __init__(self, base_addr=0x0200):
        self.base = base_addr
        self.buf = bytearray()
        self.labels = {}
        self.fixups = []
        self.listing = []

    @property
    def pc(self):
        return self.base + len(self.buf)

    def label(self, name):
        self.labels[name] = self.pc
        self.listing.append((self.pc, f"{name}:"))

    def emit(self, bs, text=""):
        addr = self.pc
        self.buf.extend(bs)
        if text:
            self.listing.append((addr, text))

    def mov_a_imm(self, v): self.emit([0xE8, v & 0xFF], f"MOV A,#${v:02X}")
    def mov_x_imm(self, v): self.emit([0xCD, v & 0xFF], f"MOV X,#${v:02X}")
    def mov_y_imm(self, v): self.emit([0x8D, v & 0xFF], f"MOV Y,#${v:02X}")
    def mov_sp_x(self): self.emit([0xBD], "MOV SP,X")
    def mov_dp_imm(self, dp, imm): self.emit([0x8F, imm & 0xFF, dp & 0xFF], f"MOV ${dp:02X},#${imm:02X}")
    def mov_a_dp(self, dp): self.emit([0xE4, dp & 0xFF], f"MOV A,${dp:02X}")
    def mov_dp_a(self, dp): self.emit([0xC4, dp & 0xFF], f"MOV ${dp:02X},A")
    def cmp_a_imm(self, v): self.emit([0x68, v & 0xFF], f"CMP A,#${v:02X}")
    def cmp_a_dp(self, dp): self.emit([0x64, dp & 0xFF], f"CMP A,${dp:02X}")
    def inc_a(self): self.emit([0xBC], "INC A")
    def clrp(self): self.emit([0x20], "CLRP")
    def nop(self): self.emit([0x00], "NOP")

    def write_dsp(self, reg, val):
        self.mov_dp_imm(0xF2, reg)
        self.mov_dp_imm(0xF3, val)

    def branch(self, op, name, lbl):
        self.emit([op], f"{name} {lbl}")
        off = len(self.buf)
        self.buf.append(0)
        self.fixups.append((off, "rel8", lbl, self.pc))

    def bra(self, lbl): self.branch(0x2F, "BRA", lbl)
    def beq(self, lbl): self.branch(0xF0, "BEQ", lbl)
    def bne(self, lbl): self.branch(0xD0, "BNE", lbl)

    def link_aram(self, entry_label, brr_blocks=None, brr_addr=0x1000, dir_page=0x04):
        aram = bytearray(65536)
        out = bytearray(self.buf)
        for off, kind, lbl, ref_pc in self.fixups:
            disp = self.labels[lbl] - ref_pc
            if not (-128 <= disp <= 127):
                raise ValueError(f"SPC700 branch out of range to {lbl}: {disp}")
            out[off] = disp & 0xFF
        aram[self.base:self.base + len(out)] = out
        entry = self.labels[entry_label]
        struct.pack_into("<H", aram, 0xFFFE, entry)
        if brr_blocks is not None:
            # Place source directory entry 0 at dir_page << 8
            dir_off = (dir_page & 0xFF) << 8
            struct.pack_into("<HH", aram, dir_off, brr_addr, brr_addr)
            aram[brr_addr:brr_addr + len(brr_blocks)] = brr_blocks
        return bytes(aram)


def encode_brr_waveform(samples_int16, loop=True):
    """Encode 16-sample chunks into Sony S-DSP filter-0 9-byte BRR blocks."""
    n = (len(samples_int16) + 15) // 16 * 16
    padded = list(samples_int16) + [0] * (n - len(samples_int16))
    out = bytearray()
    num_blocks = n // 16
    for bi in range(num_blocks):
        chunk = padded[bi * 16:(bi + 1) * 16]
        peak = max(abs(x) for x in chunk) if chunk else 0
        # Filter 0 decodes as (nib << shift) >> 1; max |nib|=7 -> max = (7 << shift) >> 1
        shift = 0
        while shift < 12 and ((7 << shift) >> 1) < peak:
            shift += 1
        flags = 0
        if bi == num_blocks - 1:
            flags |= 1  # END
            if loop:
                flags |= 2  # LOOP
        hdr = ((shift & 0x0F) << 4) | flags
        out.append(hdr)
        scale = max(1, (1 << shift) >> 1) if shift > 0 else 1
        for i in range(0, 16, 2):
            n0 = max(-8, min(7, int(round(chunk[i] / scale))))
            n1 = max(-8, min(7, int(round(chunk[i + 1] / scale))))
            out.append(((n0 & 0x0F) << 4) | (n1 & 0x0F))
    return bytes(out)


class AsmZ80:
    """Little-endian Zilog Z80A assembler for Genesis Z80 sound driver & future Z80 donors."""

    def __init__(self, base_addr=0x0000, max_size=0x2000):
        self.base = base_addr
        self.max_size = max_size
        self.buf = bytearray()
        self.labels = {}
        self.fixups = []
        self.listing = []

    @property
    def pc(self):
        return self.base + len(self.buf)

    def label(self, name):
        if name in self.labels:
            raise ValueError(f"duplicate Z80 label: {name}")
        self.labels[name] = self.pc
        self.listing.append((self.pc, f"{name}:", b""))

    def emit(self, bs, text=""):
        addr = self.pc
        data = bytes(bs)
        self.buf.extend(data)
        if text:
            self.listing.append((addr, text, data))

    def nop(self): self.emit([0x00], "NOP")
    def di(self): self.emit([0xF3], "DI")
    def halt(self): self.emit([0x76], "HALT")
    def ret(self): self.emit([0xC9], "RET")
    def ld_sp_imm(self, v): self.emit([0x31, v & 0xFF, (v >> 8) & 0xFF], f"LD SP,0x{v:04X}")
    def ld_bc_imm(self, v): self.emit([0x01, v & 0xFF, (v >> 8) & 0xFF], f"LD BC,0x{v:04X}")
    def ld_de_imm(self, v): self.emit([0x11, v & 0xFF, (v >> 8) & 0xFF], f"LD DE,0x{v:04X}")
    def ld_hl_imm(self, v): self.emit([0x21, v & 0xFF, (v >> 8) & 0xFF], f"LD HL,0x{v:04X}")
    def ld_a_imm(self, v): self.emit([0x3E, v & 0xFF], f"LD A,0x{v:02X}")
    def ld_b_imm(self, v): self.emit([0x06, v & 0xFF], f"LD B,0x{v:02X}")
    def ld_c_imm(self, v): self.emit([0x0E, v & 0xFF], f"LD C,0x{v:02X}")
    def ld_d_imm(self, v): self.emit([0x16, v & 0xFF], f"LD D,0x{v:02X}")
    def ld_e_imm(self, v): self.emit([0x1E, v & 0xFF], f"LD E,0x{v:02X}")
    def ld_a_mem(self, addr): self.emit([0x3A, addr & 0xFF, (addr >> 8) & 0xFF], f"LD A,(0x{addr:04X})")
    def ld_mem_a(self, addr): self.emit([0x32, addr & 0xFF, (addr >> 8) & 0xFF], f"LD (0x{addr:04X}),A")
    def ld_hl_a(self): self.emit([0x77], "LD (HL),A")
    def ld_a_hl(self): self.emit([0x7E], "LD A,(HL)")
    def inc_a(self): self.emit([0x3C], "INC A")
    def dec_a(self): self.emit([0x3D], "DEC A")
    def inc_b(self): self.emit([0x04], "INC B")
    def dec_b(self): self.emit([0x05], "DEC B")
    def inc_c(self): self.emit([0x0C], "INC C")
    def inc_hl(self): self.emit([0x23], "INC HL")
    def cp_imm(self, v): self.emit([0xFE, v & 0xFF], f"CP 0x{v:02X}")
    def or_a(self): self.emit([0xB7], "OR A")
    def xor_a(self): self.emit([0xAF], "XOR A")
    def and_imm(self, v): self.emit([0xE6, v & 0xFF], f"AND 0x{v:02X}")
    def or_imm(self, v): self.emit([0xF6, v & 0xFF], f"OR 0x{v:02X}")
    def add_a_imm(self, v): self.emit([0xC6, v & 0xFF], f"ADD A,0x{v:02X}")

    def _rel(self, op, name, lbl):
        self.emit([op], f"{name} {lbl}")
        off = len(self.buf)
        self.buf.append(0)
        self.fixups.append((off, "rel8", lbl, self.pc))

    def _abs(self, op, name, lbl):
        self.emit([op], f"{name} {lbl}")
        off = len(self.buf)
        self.buf.extend(b"\x00\x00")
        self.fixups.append((off, "abs16", lbl, self.pc))

    def jr(self, lbl): self._rel(0x18, "JR", lbl)
    def jr_nz(self, lbl): self._rel(0x20, "JR NZ,", lbl)
    def jr_z(self, lbl): self._rel(0x28, "JR Z,", lbl)
    def djnz(self, lbl): self._rel(0x10, "DJNZ", lbl)
    def jp(self, lbl): self._abs(0xC3, "JP", lbl)
    def jp_nz(self, lbl): self._abs(0xC2, "JP NZ,", lbl)
    def jp_z(self, lbl): self._abs(0xCA, "JP Z,", lbl)
    def call(self, lbl): self._abs(0xCD, "CALL", lbl)

    def ym_write(self, reg, val, bank=0):
        base = 0x4000 if bank == 0 else 0x4002
        self.ld_a_imm(reg)
        self.ld_mem_a(base)
        self.ld_a_imm(val)
        self.ld_mem_a(base + 1)

    def psg_write(self, val):
        self.ld_a_imm(val)
        self.ld_mem_a(0x7F11)

    def link(self):
        out = bytearray(self.buf)
        for off, kind, lbl, ref_pc in self.fixups:
            if lbl not in self.labels:
                raise KeyError(f"undefined Z80 label: {lbl}")
            target = self.labels[lbl]
            if kind == "rel8":
                disp = target - ref_pc
                if not (-128 <= disp <= 127):
                    raise ValueError(f"Z80 rel8 out of range to {lbl}: {disp}")
                out[off] = disp & 0xFF
            elif kind == "abs16":
                struct.pack_into("<H", out, off, target & 0xFFFF)
        if len(out) > self.max_size:
            raise ValueError(f"Z80 image {len(out)} exceeds max_size {self.max_size}")
        return bytes(out)


class AsmSh4:
    """Hitachi SH-4 (LE) / SH-2 (BE) 32-bit RISC assembler with automatic literal pools and disassembly."""

    def __init__(self, base_addr=0x0C000000, max_size=0x100000, big_endian=False):
        self.base = base_addr
        self.max_size = max_size
        self.big_endian = big_endian
        self.fmt_w = ">H" if big_endian else "<H"
        self.fmt_l = ">I" if big_endian else "<I"
        self.buf = bytearray()
        self.labels = {}
        self.fixups = []
        self.pool = []  # list of (inst_off, inst_pc, val_or_label)
        self.listing = []

    @property
    def pc(self):
        return self.base + len(self.buf)

    def label(self, name):
        if name in self.labels:
            raise ValueError(f"duplicate SH-4 label: {name}")
        self.labels[name] = self.pc
        self.listing.append((self.pc, f"{name}:", b""))

    def w(self, word, text=""):
        addr = self.pc
        data = struct.pack(self.fmt_w, word & 0xFFFF)
        self.buf.extend(data)
        if text:
            self.listing.append((addr, text, data))

    def align4(self):
        while len(self.buf) & 3:
            self.w(0x0009, "NOP ; align4")

    def nop(self): self.w(0x0009, "NOP")
    def sleep(self): self.w(0x001B, "SLEEP")
    def rts(self): self.w(0x000B, "RTS")
    def clrt(self): self.w(0x0008, "CLRT")
    def sett(self): self.w(0x0018, "SETT")

    def mov_imm(self, imm8, rn):
        if not (-128 <= imm8 <= 127):
            raise ValueError(f"SH-4 MOV #imm out of range: {imm8}")
        self.w(0xE000 | (rn << 8) | (imm8 & 0xFF), f"MOV #{imm8},R{rn}")

    def mov_r(self, rm, rn): self.w(0x6003 | (rn << 8) | (rm << 4), f"MOV R{rm},R{rn}")
    def mov_l_imm32(self, val32, rn):
        off = len(self.buf)
        ipc = self.pc
        self.w(0xD000 | (rn << 8), f"MOV.L #0x{val32 & 0xFFFFFFFF:08X},R{rn}")
        self.pool.append((off, ipc, val32 & 0xFFFFFFFF))

    def mov_l_label(self, lbl, rn):
        off = len(self.buf)
        ipc = self.pc
        self.w(0xD000 | (rn << 8), f"MOV.L ={lbl},R{rn}")
        self.pool.append((off, ipc, lbl))

    def flush_pool(self):
        if not self.pool:
            return
        self.align4()
        dedup = {}
        for inst_off, inst_pc, item in self.pool:
            if item not in dedup:
                slot_addr = self.pc
                if isinstance(item, int):
                    self.buf.extend(struct.pack(self.fmt_l, item & 0xFFFFFFFF))
                else:
                    slot_off = len(self.buf)
                    self.buf.extend(b"\x00\x00\x00\x00")
                    self.fixups.append((slot_off, "abs32", item, slot_addr))
                dedup[item] = slot_addr
            slot_addr = dedup[item]
            base_pc = (inst_pc + 4) & 0xFFFFFFFC
            disp = (slot_addr - base_pc) // 4
            if not (0 <= disp <= 255):
                raise ValueError(f"SH-4 literal pool too far from 0x{inst_pc:08X} to 0x{slot_addr:08X} (disp={disp})")
            old_w = struct.unpack_from(self.fmt_w, self.buf, inst_off)[0]
            struct.pack_into(self.fmt_w, self.buf, inst_off, (old_w & 0xFF00) | disp)
        self.pool.clear()

    # Memory loads/stores
    def mov_b_ld(self, rm, rn): self.w(0x6000 | (rn << 8) | (rm << 4), f"MOV.B @R{rm},R{rn}")
    def mov_w_ld(self, rm, rn): self.w(0x6001 | (rn << 8) | (rm << 4), f"MOV.W @R{rm},R{rn}")
    def mov_l_ld(self, rm, rn): self.w(0x6002 | (rn << 8) | (rm << 4), f"MOV.L @R{rm},R{rn}")
    def mov_b_ld_inc(self, rm, rn): self.w(0x6004 | (rn << 8) | (rm << 4), f"MOV.B @R{rm}+,R{rn}")
    def mov_l_ld_inc(self, rm, rn): self.w(0x6006 | (rn << 8) | (rm << 4), f"MOV.L @R{rm}+,R{rn}")
    def mov_b_st(self, rm, rn): self.w(0x2000 | (rn << 8) | (rm << 4), f"MOV.B R{rm},@R{rn}")
    def mov_w_st(self, rm, rn): self.w(0x2001 | (rn << 8) | (rm << 4), f"MOV.W R{rm},@R{rn}")
    def mov_l_st(self, rm, rn): self.w(0x2002 | (rn << 8) | (rm << 4), f"MOV.L R{rm},@R{rn}")
    def mov_l_st_dec(self, rm, rn): self.w(0x2006 | (rn << 8) | (rm << 4), f"MOV.L R{rm},@-R{rn}")
    def mov_l_ld_disp(self, disp4, rm, rn): self.w(0x5000 | (rn << 8) | (rm << 4) | (disp4 & 0xF), f"MOV.L @({disp4*4},R{rm}),R{rn}")
    def mov_l_st_disp(self, rm, disp4, rn): self.w(0x1000 | (rn << 8) | (rm << 4) | (disp4 & 0xF), f"MOV.L R{rm},@({disp4*4},R{rn})")
    def mov_b_ld_r0(self, rm, rn): self.w(0x000C | (rn << 8) | (rm << 4), f"MOV.B @(R0,R{rm}),R{rn}")
    def mov_l_ld_r0(self, rm, rn): self.w(0x000E | (rn << 8) | (rm << 4), f"MOV.L @(R0,R{rm}),R{rn}")
    def mov_b_st_r0(self, rm, rn): self.w(0x0004 | (rn << 8) | (rm << 4), f"MOV.B R{rm},@(R0,R{rn})")
    def mov_l_st_r0(self, rm, rn): self.w(0x0006 | (rn << 8) | (rm << 4), f"MOV.L R{rm},@(R0,R{rn})")

    # ALU & Shifts & Multiply
    def add_r(self, rm, rn): self.w(0x300C | (rn << 8) | (rm << 4), f"ADD R{rm},R{rn}")
    def sub_r(self, rm, rn): self.w(0x3008 | (rn << 8) | (rm << 4), f"SUB R{rm},R{rn}")
    def add_imm(self, imm8, rn): self.w(0x7000 | (rn << 8) | (imm8 & 0xFF), f"ADD #{imm8},R{rn}")
    def and_r(self, rm, rn): self.w(0x2009 | (rn << 8) | (rm << 4), f"AND R{rm},R{rn}")
    def or_r(self, rm, rn): self.w(0x200B | (rn << 8) | (rm << 4), f"OR R{rm},R{rn}")
    def xor_r(self, rm, rn): self.w(0x200A | (rn << 8) | (rm << 4), f"XOR R{rm},R{rn}")
    def and_imm_r0(self, imm8): self.w(0xC900 | (imm8 & 0xFF), f"AND #0x{imm8:02X},R0")
    def or_imm_r0(self, imm8): self.w(0xCB00 | (imm8 & 0xFF), f"OR #0x{imm8:02X},R0")
    def tst_imm_r0(self, imm8): self.w(0xC800 | (imm8 & 0xFF), f"TST #0x{imm8:02X},R0")
    def extu_b(self, rm, rn): self.w(0x600C | (rn << 8) | (rm << 4), f"EXTU.B R{rm},R{rn}")
    def extu_w(self, rm, rn): self.w(0x600D | (rn << 8) | (rm << 4), f"EXTU.W R{rm},R{rn}")
    def neg(self, rm, rn): self.w(0x600B | (rn << 8) | (rm << 4), f"NEG R{rm},R{rn}")
    def mul_l(self, rm, rn): self.w(0x0007 | (rn << 8) | (rm << 4), f"MUL.L R{rm},R{rn}")
    def sts_macl(self, rn): self.w(0x001A | (rn << 8), f"STS MACL,R{rn}")
    def sts_l_pr_dec(self, rn): self.w(0x4022 | (rn << 8), f"STS.L PR,@-R{rn}")
    def lds_l_inc_pr(self, rn): self.w(0x4026 | (rn << 8), f"LDS.L @R{rn}+,PR")
    def dt(self, rn): self.w(0x4010 | (rn << 8), f"DT R{rn}")
    def shll(self, rn): self.w(0x4000 | (rn << 8), f"SHLL R{rn}")
    def shlr(self, rn): self.w(0x4001 | (rn << 8), f"SHLR R{rn}")
    def shar(self, rn): self.w(0x4021 | (rn << 8), f"SHAR R{rn}")
    def shll2(self, rn): self.w(0x4008 | (rn << 8), f"SHLL2 R{rn}")
    def shlr2(self, rn): self.w(0x4009 | (rn << 8), f"SHLR2 R{rn}")
    def shll8(self, rn): self.w(0x4018 | (rn << 8), f"SHLL8 R{rn}")
    def shlr8(self, rn): self.w(0x4019 | (rn << 8), f"SHLR8 R{rn}")
    def shll16(self, rn): self.w(0x4028 | (rn << 8), f"SHLL16 R{rn}")
    def shlr16(self, rn): self.w(0x4029 | (rn << 8), f"SHLR16 R{rn}")
    def shld(self, rm, rn): self.w(0x400D | (rn << 8) | (rm << 4), f"SHLD R{rm},R{rn}")
    def shad(self, rm, rn): self.w(0x400C | (rn << 8) | (rm << 4), f"SHAD R{rm},R{rn}")

    # Comparisons
    def cmp_eq(self, rm, rn): self.w(0x3000 | (rn << 8) | (rm << 4), f"CMP/EQ R{rm},R{rn}")
    def cmp_hs(self, rm, rn): self.w(0x3002 | (rn << 8) | (rm << 4), f"CMP/HS R{rm},R{rn}")
    def cmp_ge(self, rm, rn): self.w(0x3003 | (rn << 8) | (rm << 4), f"CMP/GE R{rm},R{rn}")
    def cmp_hi(self, rm, rn): self.w(0x3006 | (rn << 8) | (rm << 4), f"CMP/HI R{rm},R{rn}")
    def cmp_gt(self, rm, rn): self.w(0x3007 | (rn << 8) | (rm << 4), f"CMP/GT R{rm},R{rn}")
    def cmp_pz(self, rn): self.w(0x4011 | (rn << 8), f"CMP/PZ R{rn}")
    def cmp_pl(self, rn): self.w(0x4015 | (rn << 8), f"CMP/PL R{rn}")
    def cmp_eq_imm(self, imm8): self.w(0x8800 | (imm8 & 0xFF), f"CMP/EQ #{imm8},R0")

    # Branches (remember SH-4 delay slots on BRA/BSR/BT/S/BF/S/JSR/JMP/RTS!)
    def _br8(self, op_hi, name, lbl):
        off = len(self.buf)
        ipc = self.pc
        self.w(op_hi, f"{name} {lbl}")
        self.fixups.append((off, "sh4_br8", lbl, ipc))

    def _br12(self, op_hi, name, lbl):
        off = len(self.buf)
        ipc = self.pc
        self.w(op_hi, f"{name} {lbl}")
        self.fixups.append((off, "sh4_br12", lbl, ipc))

    def bt(self, lbl): self._br8(0x8900, "BT", lbl)
    def bf(self, lbl): self._br8(0x8B00, "BF", lbl)
    def bt_s(self, lbl): self._br8(0x8D00, "BT/S", lbl)
    def bf_s(self, lbl): self._br8(0x8F00, "BF/S", lbl)
    def bra(self, lbl): self._br12(0xA000, "BRA", lbl)
    def bsr(self, lbl): self._br12(0xB000, "BSR", lbl)
    def jsr(self, rn): self.w(0x400B | (rn << 8), f"JSR @R{rn}")
    def jmp(self, rn): self.w(0x402B | (rn << 8), f"JMP @R{rn}")

    def link(self):
        self.flush_pool()
        out = bytearray(self.buf)
        for off, kind, lbl, ipc in self.fixups:
            if lbl not in self.labels:
                raise KeyError(f"undefined SH-4 label: {lbl}")
            target = self.labels[lbl]
            if kind == "abs32":
                struct.pack_into(self.fmt_l, out, off, target & 0xFFFFFFFF)
            elif kind == "sh4_br8":
                disp = (target - (ipc + 4)) // 2
                if not (-128 <= disp <= 127):
                    raise ValueError(f"SH-4 br8 out of range to {lbl}: {disp}")
                old_w = struct.unpack_from(self.fmt_w, out, off)[0]
                struct.pack_into(self.fmt_w, out, off, (old_w & 0xFF00) | (disp & 0xFF))
            elif kind == "sh4_br12":
                disp = (target - (ipc + 4)) // 2
                if not (-2048 <= disp <= 2047):
                    raise ValueError(f"SH-4 br12 out of range to {lbl}: {disp}")
                old_w = struct.unpack_from(self.fmt_w, out, off)[0]
                struct.pack_into(self.fmt_w, out, off, (old_w & 0xF000) | (disp & 0xFFF))
        if len(out) > self.max_size:
            raise ValueError(f"SH-4 image {len(out)} exceeds max_size {self.max_size}")
        return bytes(out)


class AsmMips:
    """MIPS I (PS1 R3000A LE) / VR4300 (N64 BE) 32-bit RISC assembler."""

    def __init__(self, base_addr=0x00000000, big_endian=False):
        self.base = base_addr
        self.fmt = ">I" if big_endian else "<I"
        self.buf = bytearray()
        self.labels = {}
        self.fixups = []

    @property
    def pc(self):
        return self.base + len(self.buf)

    def label(self, name):
        self.labels[name] = self.pc

    def emit(self, word):
        self.buf.extend(struct.pack(self.fmt, word & 0xFFFFFFFF))

    def nop(self): self.emit(0x00000000)
    def wait(self): self.emit(0x42000020)
    def lui(self, rt, imm16): self.emit((0x0F << 26) | (rt << 16) | (imm16 & 0xFFFF))
    def ori(self, rt, rs, imm16): self.emit((0x0D << 26) | (rs << 21) | (rt << 16) | (imm16 & 0xFFFF))
    def addiu(self, rt, rs, imm16): self.emit((0x09 << 26) | (rs << 21) | (rt << 16) | (imm16 & 0xFFFF))
    def addu(self, rd, rs, rt): self.emit((rs << 21) | (rt << 16) | (rd << 11) | 0x21)
    def lbu(self, rt, off16, rs): self.emit((0x24 << 26) | (rs << 21) | (rt << 16) | (off16 & 0xFFFF))
    def sb(self, rt, off16, rs): self.emit((0x28 << 26) | (rs << 21) | (rt << 16) | (off16 & 0xFFFF))
    def sh(self, rt, off16, rs): self.emit((0x29 << 26) | (rs << 21) | (rt << 16) | (off16 & 0xFFFF))
    def sw(self, rt, off16, rs): self.emit((0x2B << 26) | (rs << 21) | (rt << 16) | (off16 & 0xFFFF))
    def lw(self, rt, off16, rs): self.emit((0x23 << 26) | (rs << 21) | (rt << 16) | (off16 & 0xFFFF))

    def li32(self, rt, val32):
        hi = (val32 >> 16) & 0xFFFF
        lo = val32 & 0xFFFF
        self.lui(rt, hi)
        if lo:
            self.ori(rt, rt, lo)

    def _br(self, op, rs, rt, lbl):
        off = len(self.buf)
        ipc = self.pc
        self.emit((op << 26) | (rs << 21) | (rt << 16))
        self.fixups.append((off, "br", lbl, ipc))

    def beq(self, rs, rt, lbl): self._br(0x04, rs, rt, lbl)
    def bne(self, rs, rt, lbl): self._br(0x05, rs, rt, lbl)

    def j(self, lbl):
        off = len(self.buf)
        ipc = self.pc
        self.emit(0x02 << 26)
        self.fixups.append((off, "j", lbl, ipc))

    def link(self):
        out = bytearray(self.buf)
        for off, kind, lbl, ipc in self.fixups:
            target = self.labels[lbl]
            word = struct.unpack_from(self.fmt, out, off)[0]
            if kind == "br":
                disp = (target - (ipc + 4)) // 4
                word |= (disp & 0xFFFF)
            elif kind == "j":
                word |= ((target >> 2) & 0x03FFFFFF)
            struct.pack_into(self.fmt, out, off, word)
        return bytes(out)


class AsmGb:
    """Sharp LR35902 (Game Boy / GBC) assembler."""

    def __init__(self, base_addr=0xC000):
        self.base = base_addr
        self.buf = bytearray()
        self.labels = {}
        self.fixups = []

    @property
    def pc(self):
        return self.base + len(self.buf)

    def label(self, name):
        self.labels[name] = self.pc

    def emit(self, bs):
        self.buf.extend(bytes(bs))

    def di(self): self.emit([0xF3])
    def nop(self): self.emit([0x00])
    def ld_sp_imm(self, v): self.emit([0x31, v & 0xFF, (v >> 8) & 0xFF])
    def ld_a_imm(self, v): self.emit([0x3E, v & 0xFF])
    def ld_a_mem(self, addr): self.emit([0xFA, addr & 0xFF, (addr >> 8) & 0xFF])
    def ld_mem_a(self, addr): self.emit([0xEA, addr & 0xFF, (addr >> 8) & 0xFF])
    def ldh_mem_a(self, reg_lo): self.emit([0xE0, reg_lo & 0xFF])
    def cp_imm(self, v): self.emit([0xFE, v & 0xFF])
    def or_a(self): self.emit([0xB7])

    def _rel(self, op, lbl):
        self.emit([op])
        off = len(self.buf)
        self.buf.append(0)
        self.fixups.append((off, "rel8", lbl, self.pc))

    def jr(self, lbl): self._rel(0x18, lbl)
    def jr_nz(self, lbl): self._rel(0x20, lbl)
    def jr_z(self, lbl): self._rel(0x28, lbl)
    def jp(self, lbl):
        self.emit([0xC3])
        off = len(self.buf)
        self.buf.extend(b"\x00\x00")
        self.fixups.append((off, "abs16", lbl, self.pc))

    def apu_write(self, addr, val):
        self.ld_a_imm(val)
        self.ldh_mem_a(addr & 0xFF)

    def link(self):
        out = bytearray(self.buf)
        for off, kind, lbl, ref_pc in self.fixups:
            target = self.labels[lbl]
            if kind == "rel8":
                out[off] = (target - ref_pc) & 0xFF
            elif kind == "abs16":
                struct.pack_into("<H", out, off, target & 0xFFFF)
        return bytes(out)
