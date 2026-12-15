"""Guest-only checks for the custom board's register bridges and memory lanes."""
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh

sys.path.insert(0, str(ROOT / "ports" / "quake-idea0002"))
from guest_asm import Asm68k


def program(sp=0x10FFFC):
    asm = Asm68k(0, 0x1000)
    asm.reset_vectors(sp, "start")
    asm.label("start")
    return asm


def finish(asm):
    asm.label("done")
    asm.bcc("bra", "done")
    return asm.link()


def copy_long(asm, src, dst):
    asm.move_l_abs_dn(src, 0)
    asm.move_l_dn_abs(0, dst)


class RegisterBridgeTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        boards = ROOT / "boards"
        source = json.loads((boards / "idea0002-full-v5.selection.json").read_text(encoding="utf-8"))
        source["board_id"] = "fixture-native-registers"
        source["catalog_path"] = str(boards / source["catalog_path"])
        for window in source["address_maps"]:
            if window["target_id"] in {"snes.addon_spc7110", "snes.addon_dsp1", "jaguar.jerry_asic",
                                       "genesis.addon_svp", "board.bank_sel_m68k_xfer"}:
                window["register_layout"] = "master-endian-v1"
        # A separate, deliberately odd-based mirror forces a 16-bit transfer
        # across the final byte of the physical RAM.
        source["address_maps"].append({
            "master_id": "genesis.cpu_m68000", "via_id": "board.addr_decoder_m68k",
            "target_id": "genesis.svp_dram_128k", "target_offset": 0x1FFFC,
            "base": 0x470001, "size": 8, "alias_mask": 3, "allowed_widths": [1, 2],
            "read": True, "write": True, "exec": False,
        })
        self.selection = source
        self.lock = self.root / "native.lock.json"
        result = self.resolve(self.lock, 0)
        self.digest = result["lock_sha256"]

    def resolve(self, path, expected):
        selection = self.root / "fixture.selection.json"
        selection.write_text(json.dumps(self.selection), encoding="utf-8")
        rc, out, err = run_bh("--board-resolve", selection, "--output", path)
        self.assertEqual(rc, expected, out + err)
        return json.loads(out)

    def run_guest(self, asm, *args, jaguar=False, expected=0):
        image = {"target_id": "genesis.boot_rom_128k", "path": "guest.bin", "offset": 0}
        if jaguar:
            image.update(target_id="jaguar.dram_2m", cpu_id="jaguar.cpu_m68000",
                         paired_audio_id="jaguar.jerry_asic")
        (self.root / "guest.bin").write_bytes(finish(asm))
        manifest = self.root / "images.json"
        manifest.write_text(json.dumps({"schema_version": "boothush.guest_images.v1",
                                        "board_lock_sha256": self.digest, "images": [image]}), encoding="utf-8")
        rc, out, err = run_bh("--machine", "custom", "--board", self.lock, "--images", manifest,
                              "--ticks", 10000, "--timeout-ms", 5000, *args)
        self.assertEqual(rc, expected, out + err)
        return json.loads(out)

    def test_split_longword_command_and_arithmetic_limits(self):
        asm = program()
        chip = 0x410400
        asm.move_l_imm_abs(0x12345678, chip + 4)
        asm.move_b_imm_abs(0xA5, chip + 5)
        asm.move_w_imm_abs(0xBEEF, chip + 6)
        copy_long(asm, chip + 4, 0x100000)
        asm.move_l_imm_abs(0x80000000, chip + 4)
        asm.move_l_imm_abs(0xFFFFFFFF, chip + 8)
        # The high halfword must not strobe opcode 1. Read the output before
        # writing the low halfword, then test a full MOVE.L with both halves set.
        asm.move_w_imm_abs(1, chip)
        copy_long(asm, chip + 40, 0x100004)
        asm.move_w_imm_abs(1, chip + 2)
        copy_long(asm, chip + 32, 0x100008)
        copy_long(asm, chip + 36, 0x10000C)
        asm.move_l_imm_abs(0x00010001, chip)
        copy_long(asm, chip + 40, 0x100010)
        copy_long(asm, chip, 0x100014)
        dsp1 = 0x410100
        asm.move_l_imm_abs(0x7FFFFFFF, dsp1 + 4)
        asm.move_l_imm_abs(3, dsp1 + 8)
        asm.move_l_imm_abs(7, dsp1 + 12)
        asm.move_b_imm_abs(2, dsp1 + 3)
        copy_long(asm, dsp1 + 32, 0x100018)
        result = self.run_guest(asm, "--inspect-bank", "genesis.work_ram_64k:0:28",
                                "--evidence", self.root / "math")
        self.assertEqual(result["inspections"][0]["bytes"],
                         "12a5beef000000008000000080000000373131300000000080000004")
        self.assertEqual(result["devices"]["snes.addon_spc7110"]["ops_executed"], 2)
        self.assertEqual(result["devices"]["snes.addon_dsp1"]["ops_executed"], 1)
        trace = [json.loads(row) for row in (self.root / "math" / "trace.jsonl").read_text().splitlines()]
        self.assertEqual([(row["address"], row["width"], row["value"], row["waits"]) for row in trace[:2]],
                         [(chip + 4, 2, 0x1234, 1), (chip + 6, 2, 0x5678, 1)])
        self.assertEqual(result["trace"]["dropped"], 0)

    def test_native_dsp_readback_partial_writes_and_mute(self):
        def run(tag, *flags):
            asm = program(0x1FFFFC)
            dsp = 0xF1A000
            # Enable a square wave, change the volume byte and then the low
            # frequency byte. A write to the reserved longword must not alter it.
            asm.move_l_imm_abs(0x824001B0, dsp)
            asm.move_b_imm_abs(0x80, dsp + 1)
            asm.move_b_imm_abs(0xB8, dsp + 3)
            asm.move_l_imm_abs(0, dsp + 4)
            copy_long(asm, dsp, 0x800)
            copy_long(asm, dsp + 4, 0x804)
            return self.run_guest(asm, "--inspect-bank", "jaguar.dram_2m:0x800:8",
                                  "--evidence", self.root / tag, *flags, jaguar=True)

        first = run("first")
        self.assertEqual(first, run("repeat"))
        self.assertEqual(first["inspections"][0]["bytes"], "828001b800000000")
        self.assertEqual(first["devices"]["jaguar.jerry_asic"]["reg_writes"], 4)
        self.assertEqual(first["audio"]["stems"]["jaguar.jerry_asic"]["peak"], 832)
        muted = run("muted", "--mute-audio", "jaguar.jerry_asic")
        self.assertEqual(muted["inspections"], first["inspections"])
        self.assertEqual(muted["artifacts"]["trace_sha256"], first["artifacts"]["trace_sha256"])
        self.assertEqual(muted["audio"]["stems"]["jaguar.jerry_asic"]["peak"], 0)

    def test_selector_bytes_and_memory_wrap(self):
        asm = program()
        asm.move_b_imm_abs(0xAB, 0x400010)
        asm.move_b_imm_abs(0xCD, 0x400011)
        asm.move_w_abs_dn(0x400010, 0)
        asm.move_w_dn_abs(0, 0x100000)
        asm.move_b_imm_abs(0, 0x400010)
        asm.move_l_imm_abs(0xDEADBEEF, 0x200000)
        asm.move_w_imm_abs(0x1234, 0x470004)
        asm.move_w_abs_dn(0x470004, 0)
        asm.move_w_dn_abs(0, 0x100002)
        result = self.run_guest(asm, "--inspect-bank", "genesis.work_ram_64k:0:4",
                                "--inspect-bank", "dreamcast.main_ram_16m:0xcd0000:4",
                                "--inspect-bank", "genesis.svp_dram_128k:0x1fffc:4")
        self.assertEqual([i["bytes"] for i in result["inspections"]], ["abcd1234", "deadbeef", "34000012"])
        stats = result["memory_banks"]["genesis.svp_dram_128k"]
        self.assertEqual((stats["reads"], stats["writes"], stats["high_water_written_offset"]), (1, 1, 0x20000))

    def test_bad_command_and_layout_fail_explicitly(self):
        asm = program()
        asm.move_l_imm_abs(0x000000FF, 0x410000)
        asm.move_l_imm_abs(1, 0x100000)
        result = self.run_guest(asm, "--inspect-bank", "genesis.work_ram_64k:0:4", expected=1)
        self.assertEqual(result["fault"]["code"], "unsupported_addon_command")
        self.assertEqual(result["devices"]["genesis.addon_svp"]["ops_executed"], 0)
        self.assertEqual(result["inspections"][0]["bytes"], "00000000")
        for window in self.selection["address_maps"]:
            if "register_layout" in window:
                window["register_layout"] = "invalid"
                break
        invalid = self.resolve(self.root / "bad.lock.json", 2)
        self.assertEqual(invalid["error_code"], "invalid_address_map")
