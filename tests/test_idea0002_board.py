"""Gate A & Gate B automated tests for IDEA-0002 custom board resolver, runner, and multi-chip cooperation."""
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "ports" / "quake-idea0002"))
from guest_asm import Asm68k, Asm6502, AsmSpc700, encode_brr_waveform


def run_bh(*args):
    exe = os.environ["BOOTHUSH_EXE"]
    proc = subprocess.run(
        [exe, *map(str, args)],
        capture_output=True,
        text=True,
        timeout=30,
        creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
    )
    return proc.returncode, proc.stdout, proc.stderr


class Idea0002GateAGateBTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)
        self.full_lock = ROOT / "boards" / "idea0002-full-v1.lock.json"
        self.full_lock_data = json.loads(self.full_lock.read_text(encoding="utf-8"))
        self.full_hash = self.full_lock_data["lock_sha256"]

    def test_gate_a_canonical_regeneration_and_validation(self):
        out_a = self.dir / "regen_a.lock.json"
        out_b = self.dir / "regen_b.lock.json"
        rc1, s1, e1 = run_bh("--board-resolve", ROOT / "boards" / "idea0002-full-v1.selection.json", "--output", out_a)
        rc2, s2, e2 = run_bh("--board-resolve", ROOT / "boards" / "idea0002-full-v1.selection.json", "--output", out_b)
        self.assertEqual((rc1, rc2, e1, e2), (0, 0, "", ""))
        self.assertEqual(out_a.read_bytes(), out_b.read_bytes())
        self.assertEqual(out_a.read_bytes(), self.full_lock.read_bytes())
        j1 = json.loads(s1)
        self.assertEqual(j1["lock_sha256"], self.full_hash)
        self.assertEqual(j1["summary"]["counts"]["total_instances"], 166)
        self.assertFalse(j1["summary"]["full_board_runnable"])
        self.assertTrue(j1["summary"]["prefix_runnable"])

        # Tampered lock must fail validation with lock_hash_mismatch.
        tampered = json.loads(out_a.read_text(encoding="utf-8"))
        tampered["board_id"] = "tampered-id"
        tampered_path = self.dir / "tampered.lock.json"
        tampered_path.write_text(json.dumps(tampered), encoding="utf-8")
        rc_t, st, _ = run_bh("--board-validate", tampered_path)
        self.assertEqual(rc_t, 2)
        self.assertEqual(json.loads(st)["error_code"], "lock_hash_mismatch")

    def test_gate_a_all_required_conformance_fixtures(self):
        expected = {
            "nes_dreamcast_16m_ram.selection.json": (0, None),
            "nes_dreamcast_16m_no_ctrl_invalid.selection.json": (2, "missing_route_controller"),
            "nes_dreamcast_all_pools.selection.json": (0, None),
            "n64_32x_memory_flat320x240_invalid.selection.json": (2, "framebuffer_exceeds_bank"),
            "n64_32x_memory_packed_valid.selection.json": (0, None),
            "ps1_ram_128m_expansion.selection.json": (0, None),
            "ps1_ram_640k_cap.selection.json": (0, None),
            "ps1_saturn_banks_transplant.selection.json": (0, None),
            "ps1_stranded_master_invalid.selection.json": (2, "stranded_master"),
            "genesis_snes_sound.selection.json": (0, None),
            "genesis_snes_no_spc_invalid.selection.json": (2, "missing_dependency"),
            "jaguar_n64_sms_no_rsp_invalid.selection.json": (2, "missing_dependency"),
            "jaguar_n64_sms_direct_rdp_valid.selection.json": (0, None),
            "saturn_tia_timed_valid.selection.json": (0, None),
            "saturn_tia_cosmetic_invalid.selection.json": (2, "cosmetic_filter_not_hardware"),
            "invalid_boot_cpu_no_toolchain.selection.json": (2, "invalid_boot_toolchain"),
            "invalid_wiring_cycle.selection.json": (2, "wiring_cycle"),
            "invalid_address_overlap.selection.json": (2, "address_overlap"),
        }
        fix_dir = ROOT / "boards" / "fixtures"
        for name, (exp_rc, exp_code) in expected.items():
            with self.subTest(fixture=name):
                out_f = self.dir / (name + ".lock.json")
                rc, stdout, stderr = run_bh("--board-resolve", fix_dir / name, "--output", out_f)
                self.assertEqual(stderr, "")
                self.assertEqual(rc, exp_rc, stdout)
                res = json.loads(stdout)
                if exp_code:
                    self.assertEqual(res["error_code"], exp_code)

    def test_gate_b_strict_full_reports_missing_backends(self):
        img = self.dir / "dummy.bin"
        img.write_bytes(b"\x00" * 16)
        man = self.dir / "images.json"
        man.write_text(json.dumps({"board_lock_sha256": self.full_hash, "images": []}), encoding="utf-8")
        rc, stdout, _ = run_bh("--machine", "custom", "--board", self.full_lock, "--images", man,
                               "--ticks", "100", "--timeout-ms", "5000", "--strict-full")
        self.assertEqual(rc, 1)
        j = json.loads(stdout)
        self.assertEqual(j["status"], "missing_backend")
        self.assertIn("dreamcast.cpu_sh4", j["unsupported_instance_ids"])

    def test_gate_b_68000_boot_memory_banks_and_negative_faults(self):
        # 1. Valid 68000 diagnostic: write work RAM, bank 1 & bank 200 in Dreamcast 16 MiB window, verify isolation.
        a = Asm68k(0, 0x20000)
        a.reset_vectors(0x10FFFC, "start")
        a.label("start")
        a.move_l_imm_abs(0x11223344, 0x100000)
        # Select bank 1 -> write 0xAA to 0x200010
        a.move_w_imm_abs(1, 0x400010)
        a.move_b_imm_abs(0xAA, 0x200010)
        # Select bank 200 -> write 0x55 to 0x200010
        a.move_w_imm_abs(200, 0x400010)
        a.move_b_imm_abs(0x55, 0x200010)
        # Switch back to bank 1 -> read 0x200010 -> store at 0x100004
        a.move_w_imm_abs(1, 0x400010)
        a.move_b_abs_dn(0x200010, 0)
        a.move_b_dn_abs(0, 0x100004)
        # Switch to bank 200 -> read 0x200010 -> store at 0x100005
        a.move_w_imm_abs(200, 0x400010)
        a.move_b_abs_dn(0x200010, 1)
        a.move_b_dn_abs(1, 0x100005)
        a.label("done")
        a.bcc("bra", "done")
        rom_bytes = a.link()

        rom_path = self.dir / "diag68k.bin"
        rom_path.write_bytes(rom_bytes)
        man_path = self.dir / "images.json"
        man_path.write_text(json.dumps({
            "board_lock_sha256": self.full_hash,
            "images": [{"target_id": "genesis.boot_rom_128k", "path": "diag68k.bin", "offset": 0}],
        }), encoding="utf-8")

        ev_dir = self.dir / "ev_diag"
        rc, stdout, stderr = run_bh("--machine", "custom", "--board", self.full_lock, "--images", man_path,
                                    "--ticks", "200", "--timeout-ms", "5000", "--evidence", ev_dir,
                                    "--inspect-bank", "genesis.work_ram_64k:0:6")
        self.assertEqual((rc, stderr), (0, ""), stdout)
        res = json.loads(stdout)
        self.assertEqual(res["status"], "tick_limit")
        self.assertEqual(res["inspections"][0]["bytes"], "11223344aa55")
        self.assertGreater(res["masters"]["genesis.cpu_m68000"]["wait_cycles"], 0)

        # 2. Negative test: mismatched board lock hash refused BEFORE executing an instruction.
        bad_man = self.dir / "bad_hash.json"
        bad_man.write_text(json.dumps({
            "board_lock_sha256": "0" * 64,
            "images": [{"target_id": "genesis.boot_rom_128k", "path": "diag68k.bin", "offset": 0}],
        }), encoding="utf-8")
        rc, stdout, _ = run_bh("--machine", "custom", "--board", self.full_lock, "--images", bad_man,
                               "--ticks", "50", "--timeout-ms", "5000")
        self.assertEqual(rc, 2)
        self.assertIn("board_lock_sha256 mismatch", json.loads(stdout)["error"])

        # 3. Negative test: write to read-only Boot ROM faults cleanly.
        rom_wr = Asm68k(0, 0x20000)
        rom_wr.reset_vectors(0x10FFFC, "start")
        rom_wr.label("start")
        rom_wr.move_b_imm_abs(0x99, 0x000010)
        (self.dir / "bad_rom_write.bin").write_bytes(rom_wr.link())
        man_rw = self.dir / "man_rw.json"
        man_rw.write_text(json.dumps({
            "board_lock_sha256": self.full_hash,
            "images": [{"target_id": "genesis.boot_rom_128k", "path": "bad_rom_write.bin", "offset": 0}],
        }), encoding="utf-8")
        rc, stdout, _ = run_bh("--machine", "custom", "--board", self.full_lock, "--images", man_rw,
                               "--ticks", "50", "--timeout-ms", "5000")
        self.assertEqual(rc, 1)
        j = json.loads(stdout)
        self.assertEqual(j["status"], "bus_fault")
        self.assertEqual(j["fault"]["code"], "write_to_readonly")
        self.assertEqual(j["fault"]["address"], 0x10)

        # 4. Negative test: illegal even byte lane to SPC700 bridge faults BEFORE mutating SPC700.
        bad_lane = Asm68k(0, 0x20000)
        bad_lane.reset_vectors(0x10FFFC, "start")
        bad_lane.label("start")
        bad_lane.move_b_imm_abs(0x42, 0x300000)  # Even lane forbidden!
        (self.dir / "bad_lane.bin").write_bytes(bad_lane.link())
        man_lane = self.dir / "man_lane.json"
        man_lane.write_text(json.dumps({
            "board_lock_sha256": self.full_hash,
            "images": [{"target_id": "genesis.boot_rom_128k", "path": "bad_lane.bin", "offset": 0}],
        }), encoding="utf-8")
        rc, stdout, _ = run_bh("--machine", "custom", "--board", self.full_lock, "--images", man_lane,
                               "--ticks", "50", "--timeout-ms", "5000")
        self.assertEqual(rc, 1)
        j = json.loads(stdout)
        self.assertEqual(j["fault"]["code"], "illegal_byte_lane")
        self.assertEqual(j["devices"]["board.bridge_m68k_to_spc700"]["transactions"], 0)

        # 5. Negative test: bad reset vector (odd PC) refused before execution.
        odd_pc = bytearray(16)
        struct.pack_into(">II", odd_pc, 0, 0x10FFFC, 0x000009)
        (self.dir / "odd_pc.bin").write_bytes(odd_pc)
        man_odd = self.dir / "man_odd.json"
        man_odd.write_text(json.dumps({
            "board_lock_sha256": self.full_hash,
            "images": [{"target_id": "genesis.boot_rom_128k", "path": "odd_pc.bin", "offset": 0}],
        }), encoding="utf-8")
        rc, stdout, _ = run_bh("--machine", "custom", "--board", self.full_lock, "--images", man_odd,
                               "--ticks", "50", "--timeout-ms", "5000")
        self.assertEqual(rc, 2)
        self.assertIn("unaligned initial PC", json.loads(stdout)["error"])

    def test_gate_b_nes_dreamcast_16m_bank_isolation_execution(self):
        # Resolve the NES+Dreamcast 16 MiB fixture and run a real 6502 program switching banks 1 and 2047!
        lock_path = self.dir / "nes_dc16m.lock.json"
        rc, s, _ = run_bh("--board-resolve", ROOT / "boards" / "fixtures" / "nes_dreamcast_16m_ram.selection.json",
                          "--output", lock_path)
        self.assertEqual(rc, 0, s)
        lock_hash = json.loads(s)["lock_sha256"]

        p = Asm6502(0x8000, 0x8000)
        p.label("reset")
        p.sei()
        p.cld()
        p.ldx_imm(0xFF)
        p.txs()
        # Write stack sentinel at $01FC
        p.lda_imm(0x5A)
        p.sta_abs(0x01FC)
        # Select bank 1 ($5000=1, $5001=0) -> store 0xA1 at $6123
        p.lda_imm(0x01)
        p.sta_abs(0x5000)
        p.lda_imm(0x00)
        p.sta_abs(0x5001)
        p.lda_imm(0xA1)
        p.sta_abs(0x6123)
        # Select bank 2047 ($5000=0xFF, $5001=0x07) -> store 0xF7 at $6123
        p.lda_imm(0xFF)
        p.sta_abs(0x5000)
        p.lda_imm(0x07)
        p.sta_abs(0x5001)
        p.lda_imm(0xF7)
        p.sta_abs(0x6123)
        # Switch back to bank 1 -> read $6123 -> store at $0010
        p.lda_imm(0x01)
        p.sta_abs(0x5000)
        p.lda_imm(0x00)
        p.sta_abs(0x5001)
        p.lda_abs(0x6123)
        p.sta_zp(0x10)
        # Switch back to bank 2047 -> read $6123 -> store at $0011
        p.lda_imm(0xFF)
        p.sta_abs(0x5000)
        p.lda_imm(0x07)
        p.sta_abs(0x5001)
        p.lda_abs(0x6123)
        p.sta_zp(0x11)
        # Copy stack sentinel $01FC -> $0012
        p.lda_abs(0x01FC)
        p.sta_zp(0x12)
        p.label("halt")
        p.jmp("halt")

        rom_path = self.dir / "nes_dc.bin"
        rom_path.write_bytes(p.link("reset"))
        man = self.dir / "nes_dc_images.json"
        man.write_text(json.dumps({
            "board_lock_sha256": lock_hash,
            "images": [{"target_id": "nes.boot_rom_32k", "path": "nes_dc.bin", "offset": 0}],
        }), encoding="utf-8")

        rc, stdout, stderr = run_bh(
            "--machine", "custom", "--board", lock_path, "--images", man,
            "--ticks", "200", "--timeout-ms", "5000",
            "--inspect-bank", "dreamcast.main_ram_16m:0x10:3",
            "--inspect-bank", f"dreamcast.main_ram_16m:{1 * 8192 + 0x123}:1",
            "--inspect-bank", f"dreamcast.main_ram_16m:{2047 * 8192 + 0x123}:1",
        )
        self.assertEqual((rc, stderr), (0, ""), stdout)
        j = json.loads(stdout)
        self.assertEqual(j["inspections"][0]["bytes"], "a1f75a")
        self.assertEqual(j["inspections"][1]["bytes"], "a1")
        self.assertEqual(j["inspections"][2]["bytes"], "f7")

    def test_gate_b_three_cpu_cooperation_2600_68000_spc700(self):
        # Atari 2600 6507 samples RIOT SWCHA -> updates RIOT RAM -> writes cartridge latch ($0F80)
        # -> Genesis 68000 reads & acks -> sends 0x5A to SNES SPC700 across odd byte lane (0x300001)
        # -> SPC700 reads $F4, writes opposite-direction ack 0xA5 to $F4, keys on S-DSP voice 0
        # -> 68000 reads 0xA5 from 0x300001 and publishes 0xCAFEBABE in work RAM!
        a2600 = Asm6502(0x1000, 0x1000)
        a2600.label("reset")
        a2600.sei()
        a2600.cld()
        a2600.lda_imm(0xFF)
        a2600.sta_zp(0x80)  # prev SWCHA in RIOT RAM
        a2600.lda_imm(0x00)
        a2600.sta_zp(0x81)  # event sequence in RIOT RAM
        a2600.label("poll")
        a2600.lda_abs(0x0280)  # read RIOT SWCHA
        a2600.cmp_zp(0x80)
        a2600.beq("poll")
        a2600.sta_zp(0x80)     # save new state in RIOT RAM
        a2600.inc_zp(0x81)     # increment sequence in RIOT RAM
        a2600.eor_imm(0xFF)    # active-high pressed bits (0xEF -> 0x10 = Forward)
        a2600.sta_abs(0x0F80)  # write movement byte to decoded cartridge latch!
        a2600.label("done")
        a2600.jmp("done")

        m68k = Asm68k(0, 0x20000)
        m68k.reset_vectors(0x10FFFC, "start")
        m68k.label("start")
        m68k.label("wait_2600")
        m68k.move_b_abs_dn(0x400003, 0)  # latch status
        m68k.andi_b(0x01, 0)
        m68k.bcc("beq", "wait_2600")
        m68k.move_b_abs_dn(0x400001, 1)  # read movement byte from 6507 (expect 0x10)
        m68k.move_b_dn_abs(1, 0x100000)  # save consumed byte in work RAM
        m68k.move_b_imm_abs(0x01, 0x400005)  # ack latch!
        # Send command 0x5A to SNES SPC700 across odd byte lane 0x300001
        m68k.move_b_imm_abs(0x5A, 0x300001)
        m68k.label("wait_spc")
        m68k.move_b_abs_dn(0x300001, 2)  # read opposite-direction ack from SPC700
        m68k.cmpi_b(0xA5, 2)
        m68k.bcc("bne", "wait_spc")
        m68k.move_b_dn_abs(2, 0x100001)
        m68k.move_l_imm_abs(0xCAFEBABE, 0x100004)
        m68k.label("halt")
        m68k.bcc("bra", "halt")

        spc = AsmSpc700(0x0200)
        spc.label("entry")
        spc.clrp()
        spc.mov_x_imm(0xEF)
        spc.mov_sp_x()
        spc.write_dsp(0x0C, 0x7F)  # MVOLL
        spc.write_dsp(0x1C, 0x7F)  # MVOLR
        spc.write_dsp(0x5D, 0x04)  # DIR page 0x0400
        spc.write_dsp(0x00, 0x7F)  # V0 VOLL
        spc.write_dsp(0x01, 0x7F)  # V0 VOLR
        spc.write_dsp(0x02, 0x00)  # V0 PITCHL
        spc.write_dsp(0x03, 0x10)  # V0 PITCHH
        spc.write_dsp(0x04, 0x00)  # V0 SRCN = 0
        spc.label("wait_host")
        spc.mov_a_dp(0xF4)  # read host_to_spc[0]
        spc.cmp_a_imm(0x5A)
        spc.bne("wait_host")
        spc.write_dsp(0x4C, 0x01)  # KON voice 0!
        spc.mov_a_imm(0xA5)
        spc.mov_dp_a(0xF4)  # write spc_to_host[0] = 0xA5 ack!
        spc.label("loop")
        spc.bra("loop")

        # Synthesize a crisp 64-sample sine wave into genuine Sony BRR blocks
        sine = [int(20000 * math.sin(2.0 * math.pi * i / 16.0)) for i in range(64)]
        brr = encode_brr_waveform(sine, loop=True)

        (self.dir / "a2600.bin").write_bytes(a2600.link("reset"))
        (self.dir / "m68k.bin").write_bytes(m68k.link())
        (self.dir / "spc.bin").write_bytes(spc.link_aram("entry", brr_blocks=brr))
        man = self.dir / "coop_images.json"
        man.write_text(json.dumps({
            "board_lock_sha256": self.full_hash,
            "images": [
                {"target_id": "genesis.boot_rom_128k", "path": "m68k.bin", "offset": 0},
                {"target_id": "atari2600.boot_rom_4k", "path": "a2600.bin", "offset": 0},
                {"target_id": "snes.aram_64k", "path": "spc.bin", "offset": 0, "entry_pc": 0x0200},
            ],
        }), encoding="utf-8")
        inp = self.dir / "replay.json"
        inp.write_text(json.dumps({
            "events": [{"time_ns": 50000, "device_id": "atari2600.riot_6532", "pin": "swcha", "value": 0xEF}]
        }), encoding="utf-8")

        ev_dir = self.dir / "ev_coop"
        rc, stdout, stderr = run_bh(
            "--machine", "custom", "--board", self.full_lock, "--images", man, "--input", inp,
            "--ticks", "12000", "--timeout-ms", "10000", "--evidence", ev_dir,
            "--inspect-bank", "genesis.work_ram_64k:0:8",
            "--inspect-bank", "atari2600.riot_ram_128b:0:2",
        )
        self.assertEqual((rc, stderr), (0, ""), stdout)
        j = json.loads(stdout)
        self.assertEqual(j["status"], "tick_limit")
        self.assertEqual(j["inspections"][0]["bytes"], "10a50000cafebabe")
        self.assertEqual(j["inspections"][1]["bytes"], "ef01")
        self.assertEqual(j["devices"]["board.bridge_2600_to_m68k"]["writes_from_2600"], 1)
        self.assertEqual(j["devices"]["board.bridge_2600_to_m68k"]["acks_by_m68k"], 1)
        self.assertGreater(j["masters"]["snes.cpu_spc700"]["sdsp_kon_events"], 0)
        self.assertGreater(j["audio"]["stems"]["snes.dsp_sdsp"]["peak"], 1000)


if __name__ == "__main__":
    unittest.main()
