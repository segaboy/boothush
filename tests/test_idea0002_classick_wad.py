"""ClasSICK custom Quake I WAD2 builder, C WAD2 loader validation, and 68000+Genesis VDP rendering test."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "ports" / "quake-idea0002"))
from build_classick_wad import build_classick_palette, build_wad, read_wad2_for_preview
from guest_asm import Asm68k

ASSETS_REPO = Path(os.environ.get("BOOTHUSH_CLASSICK_ASSETS", r"C:\Repos\ClasSICK-Assets"))

# 16-color Genesis 9-bit BGR CRAM palette tuned for the 5 ClasSICK characters (index 0 = dark BG)
GENESIS_CAST_PALETTE_RGB = [
    (24, 28, 36),     # 0: BG dark slate
    (28, 24, 24),     # 1: near-black hair/outlines
    (84, 52, 36),     # 2: dark brown / wood / Chip boots
    (156, 92, 52),    # 3: auburn / terracotta / Seymour cane
    (196, 168, 132),  # 4: CRT plastic mid beige
    (232, 212, 180),  # 5: warm CRT cream highlight
    (252, 252, 244),  # 6: crisp CRT screen white
    (0, 180, 184),    # 7: CuRT Watts bright teal 'c'
    (184, 44, 44),    # 8: Dot Reed red glasses
    (180, 116, 132),  # 9: Dot Reed dusty-rose bow/gloves
    (244, 164, 44),   # 10: Chip & Seymour amber/orange phosphor
    (72, 108, 144),   # 11: Wes Weaver slate-blue case
    (136, 240, 164),  # 12: Wes Weaver mint CRT face
    (68, 68, 68),     # 13: Chip charcoal case
    (184, 84, 48),    # 14: Wes rust beanie / copper hands
    (44, 168, 76),    # 15: Sluice emerald green accent
]


def rgb_to_genesis_cram(r, g, b):
    # Genesis 9-bit BGR: 0000 BBB0 GGG0 RRR0
    r3 = min(7, (r + 18) // 36)
    g3 = min(7, (g + 18) // 36)
    b3 = min(7, (b + 18) // 36)
    return (b3 << 9) | (g3 << 5) | (r3 << 1)


def build_pal256_to_cram4_lut():
    """Map each of the 256 WAD2 palette entries to its nearest Genesis 4bpp CRAM index (1..15)."""
    pal256 = build_classick_palette()
    lut = bytearray(256)
    for idx, (r, g, b) in enumerate(pal256):
        if idx == 255:
            lut[idx] = 0
            continue
        best_c, best_d = 1, 1 << 30
        for ci in range(1, 16):
            cr, cg, cb = GENESIS_CAST_PALETTE_RGB[ci]
            d = (r - cr) ** 2 * 3 + (g - cg) ** 2 * 4 + (b - cb) ** 2 * 2
            if d < best_d:
                best_d, best_c = d, ci
        lut[idx] = best_c
    return bytes(lut)


def emit_le32_read(a: Asm68k, an: int, dst_dn: int, tmp_dn: int):
    """Read little-endian uint32 from (A<an>)+ into D<dst_dn> on big-endian 68000."""
    a.clr_l(dst_dn)
    a.clr_l(tmp_dn)
    a.move_b_postinc_dn(an, dst_dn)  # b0
    a.move_b_postinc_dn(an, tmp_dn)  # b1
    a.lsl_l(8, tmp_dn)
    a.add_l(tmp_dn, dst_dn)
    a.clr_l(tmp_dn)
    a.move_b_postinc_dn(an, tmp_dn)  # b2
    a.lsl_l(8, tmp_dn)
    a.lsl_l(8, tmp_dn)
    a.add_l(tmp_dn, dst_dn)
    a.clr_l(tmp_dn)
    a.move_b_postinc_dn(an, tmp_dn)  # b3
    a.lsl_l(8, tmp_dn)
    a.lsl_l(8, tmp_dn)
    a.lsl_l(8, tmp_dn)
    a.add_l(tmp_dn, dst_dn)


def build_m68k_wad_viewer(abi):
    """68000 guest that parses real WAD2 from Dreamcast SDRAM Banks 2-3 & renders FACE1..FACE5 on Genesis VDP."""
    vdp_data = abi["m68k_vdp_data_addr"]
    vdp_ctrl = abi["m68k_vdp_ctrl_addr"]
    bank_reg = abi["m68k_xfer_bank_reg"]
    xfer = abi["m68k_xfer_window_base"]
    ram = abi["m68k_work_ram_base"]

    # Work RAM layout:
    # ram+0x00: WAD2 magic ('WAD2'), +0x04: numlumps, +0x08: infotableofs, +0x0C: faces_loaded
    # ram+0x10..0x23: 5x uint32 filepos for FACE1..FACE5
    # ram+0x24..0x2B: last face width & height (24, 24)
    # ram+0x100..0x1FF: 256-byte WAD2->Genesis4bpp LUT (copied from ROM table)
    a = Asm68k(0, 0x20000)
    a.reset_vectors(ram + 0xFFFC, "start")

    a.label("lut_table")
    a.emit_bytes(build_pal256_to_cram4_lut(), "DC.B pal256->cram4 LUT (256 bytes)")

    a.label("start")
    # 1. Copy 256-byte LUT into work RAM at ram+0x100
    a.movea_l_label("lut_table", 0)
    a.movea_l_imm(ram + 0x100, 1)
    a.moveq(63, 2)
    a.label("copy_lut")
    a.move_l_postinc_dn(0, 3)
    a.move_l_dn_postinc(3, 1)
    a.dbra(2, "copy_lut")

    # 2. Initialize Genesis 315-5313 VDP & load 16-color ClasSICK CRAM palette
    a.move_w_imm_abs(0x8230, vdp_ctrl)  # Plane A = 0xC000
    a.move_w_imm_abs(0x8700, vdp_ctrl)  # BG = color 0
    a.move_w_imm_abs(0x8F02, vdp_ctrl)  # Auto-inc = 2
    a.move_l_imm_abs(0xC0000000, vdp_ctrl)  # CRAM write @ 0
    for r, g, b in GENESIS_CAST_PALETTE_RGB:
        a.move_w_imm_abs(rgb_to_genesis_cram(r, g, b), vdp_data)

    # Clear Tile 0 (transparent background tile, 32 bytes)
    a.move_l_imm_abs(0x40000000, vdp_ctrl)
    for _ in range(8):
        a.move_l_imm_abs(0, vdp_data)

    # 3. Select Dreamcast SDRAM Bank 2 (holds WAD2 start at phys 0x20000) and parse wadinfo_t!
    a.move_w_imm_abs(2, bank_reg)
    a.movea_l_imm(xfer, 0)
    a.move_l_postinc_dn(0, 1)  # 'WAD2'
    a.move_l_dn_abs(1, ram + 0x00)
    emit_le32_read(a, 0, 2, 3)  # D2 = numlumps (LE32 -> 18)
    a.move_l_dn_abs(2, ram + 0x04)
    emit_le32_read(a, 0, 4, 3)  # D4 = infotableofs (LE32)
    a.move_l_dn_abs(4, ram + 0x08)

    # 4. Walk WAD2 lump directory (selecting bank = 2 + (infotableofs >> 16)) to find FACE1..FACE5!
    #    Directory indices for FACE1..FACE5 are 1, 3, 5, 7, 9 (each entry = 32 bytes).
    a.move_l_dn_dn(4, 5)
    a.lsr_l(8, 5)
    a.lsr_l(8, 5)
    a.addq_l(2, 5)  # bank index for directory
    a.move_w_dn_abs(5, bank_reg)

    a.andi_l(0xFFFF, 4)  # D4 = dir offset within bank
    a.addi_l(xfer, 4)    # D4 = 68k address of lump[0] in directory
    a.movea_l_imm(ram + 0x10, 5)  # A5 = destination table for 5 FACE filepos values
    for lump_idx in (1, 3, 5, 7, 9):
        a.move_l_dn_dn(4, 6)
        a.addi_l(lump_idx * 32, 6)
        a.movea_l_dn(6, 0)
        emit_le32_read(a, 0, 1, 3)  # D1 = filepos of FACEk
        a.move_l_dn_postinc(1, 5)

    # 5. Switch back to Bank 2, decode each 24x24 qpic_t (FACE1..FACE5) into 3x3=9 Genesis 4bpp VRAM tiles!
    a.move_w_imm_abs(2, bank_reg)
    a.move_l_imm_abs(0, ram + 0x0C)
    a.movea_l_imm(ram + 0x100, 4)  # A4 = LUT base

    # VRAM tile write starts at tile index 1 (VRAM addr 0x0020)
    a.move_l_imm_abs(0x40200000, vdp_ctrl)

    for face_i in range(5):
        a.move_l_abs_dn(ram + 0x10 + face_i * 4, 0)  # D0 = filepos in Bank 2
        a.addi_l(xfer, 0)
        a.movea_l_dn(0, 0)  # A0 -> qpic_t header
        emit_le32_read(a, 0, 1, 3)  # width (24)
        a.move_l_dn_abs(1, ram + 0x24)
        emit_le32_read(a, 0, 2, 3)  # height (24)
        a.move_l_dn_abs(2, ram + 0x28)
        # A0 now points to 24x24 pixel array! Save base in A5.
        a.move_l_an_dn(0, 6)
        a.movea_l_dn(6, 5)

        # Convert 3x3 tiles (ty=0..2, tx=0..2), each 8x8 pixels -> 16 16-bit VDP data writes!
        for ty in range(3):
            for tx in range(3):
                for py in range(8):
                    row_off = (ty * 8 + py) * 24 + tx * 8
                    # Pack 2 words (4 pixels per word) for this 8-pixel tile row
                    for half in (0, 4):
                        # Build 16-bit word in D7: (c0<<12)|(c1<<8)|(c2<<4)|c3
                        a.clr_l(7)
                        for k in range(4):
                            a.move_l_an_dn(5, 0)
                            a.addi_l(row_off + half + k, 0)
                            a.movea_l_dn(0, 1)
                            a.clr_l(2)
                            a.move_b_ind_dn(1, 2)     # pixel index 0..255
                            a.clr_l(3)
                            a.move_b_idx_dn(4, 2, 3)  # cram4 = LUT[pixel]
                            if k > 0:
                                a.lsl_l(4, 7)
                            a.add_l(3, 7)
                        a.move_w_dn_abs(7, vdp_data)

        a.move_l_abs_dn(ram + 0x0C, 1)
        a.addq_l(1, 1)
        a.move_l_dn_abs(1, ram + 0x0C)

    # 6. Stamp all 5 3x3 character portraits onto Genesis VDP Plane A (centered horizontally on rows 10..12)
    #    Portrait i placed at cols (4 + i*7 .. 6 + i*7), tile indices (1 + i*9 .. 9 + i*9)!
    for face_i in range(5):
        col0 = 4 + face_i * 7
        base_tile = 1 + face_i * 9
        for ty in range(3):
            vram_addr = 0xC000 + ((10 + ty) * 64 + col0) * 2
            cmd = 0x40000000 | ((vram_addr & 0x3FFF) << 16) | ((vram_addr >> 14) & 3)
            a.move_l_imm_abs(cmd, vdp_ctrl)
            for tx in range(3):
                a.move_w_imm_abs(base_tile + ty * 3 + tx, vdp_data)

    a.label("done")
    a.bcc("bra", "done")
    return a


class ClasSICKWadTests(unittest.TestCase):
    def setUp(self):
        if not ASSETS_REPO.is_dir():
            self.skipTest(f"Local ClasSICK-Assets repo not found at {ASSETS_REPO}")
        self.tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)

    def test_build_validate_and_render_classick_wad_on_68000_vdp(self):
        wad_a = self.dir / "classick_a.wad"
        wad_b = self.dir / "classick_b.wad"
        m_a = build_wad(ASSETS_REPO, wad_a, preview_dir=self.dir / "preview")
        m_b = build_wad(ASSETS_REPO, wad_b)
        self.assertEqual(m_a["wad_sha256"], m_b["wad_sha256"])
        self.assertEqual(len(m_a["lumps"]), 18)

        # Roundtrip parse check
        pal, lumps = read_wad2_for_preview(wad_a)
        self.assertEqual(len(pal), 256)
        for req in ("palette", "face1", "face2", "face3", "face4", "face5",
                    "w_curt", "w_dot", "w_chip", "w_wes", "w_seymour",
                    "w_logo", "w_sluice_wall", "w_sluice_gate",
                    "classick_logo", "menu_monitor", "conback", "conchars"):
            self.assertIn(req, lumps)

        # Validate with freestanding C WAD2 loader if present beside BOOTHUSH_EXE
        exe = Path(os.environ["BOOTHUSH_EXE"]).resolve(strict=True)
        wad_test_exe = exe.parent / "boothush_quake_wad_loader_test.exe"
        if wad_test_exe.is_file():
            proc = subprocess.run([str(wad_test_exe), str(wad_a)], capture_output=True, text=True, timeout=15,
                                  creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn("18 lumps OK", proc.stdout)

        # Execute real 68000 guest parsing classick_quake.wad from Dreamcast SDRAM Banks 2-3 -> Genesis VDP!
        contract = json.loads((ROOT / "boards" / "idea0002-full-v1.generated.json").read_text(encoding="utf-8"))
        lock_path = ROOT / "boards" / "idea0002-full-v1.lock.json"
        m68k_bin = build_m68k_wad_viewer(contract["guest_abi"]).link()
        (self.dir / "wad_viewer_68k.bin").write_bytes(m68k_bin)

        man = self.dir / "wad_images.json"
        man.write_text(json.dumps({
            "board_lock_sha256": contract["board_lock_sha256"],
            "images": [
                {"target_id": "genesis.boot_rom_128k", "path": "wad_viewer_68k.bin", "offset": 0},
                {"target_id": "dreamcast.main_ram_16m", "path": wad_a.name, "offset": 0x20000},
            ],
        }), encoding="utf-8")

        ev_dir = self.dir / "ev_wad_vdp"
        proc = subprocess.run(
            [str(exe), "--machine", "custom", "--board", str(lock_path), "--images", str(man),
             "--ticks", "120000", "--timeout-ms", "15000", "--evidence", str(ev_dir),
             "--inspect-bank", "genesis.work_ram_64k:0:44"],
            capture_output=True, text=True, timeout=30,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        self.assertEqual((proc.returncode, proc.stderr), (0, ""), proc.stdout)
        res = json.loads(proc.stdout)
        ram = bytes.fromhex(res["inspections"][0]["bytes"])
        magic, numlumps, infotableofs, faces_loaded = struct.unpack_from(">4I", ram, 0)
        face_w, face_h = struct.unpack_from(">2I", ram, 0x24)
        self.assertEqual(magic, 0x57414432)  # 'WAD2'
        self.assertEqual(numlumps, 18)
        self.assertGreater(infotableofs, 0x10000)  # Directory genuinely in Bank 3!
        self.assertEqual(faces_loaded, 5)
        self.assertEqual((face_w, face_h), (24, 24))
        self.assertTrue((ev_dir / "frame_vdp_layer.ppm").is_file())
        self.assertGreater(res["devices"]["genesis.vdp_315_5313"]["data_writes"], 700)


if __name__ == "__main__":
    unittest.main()
