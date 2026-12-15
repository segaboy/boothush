"""Guest tests for 68000 sound register ownership and the v6 microsecond ports."""
import json
import os
from pathlib import Path
import struct
import tempfile
import unittest
import wave

from test_idea0002_board import ROOT, run_bh
from build_sluice_guest import build_spc700_sluice
from guest_asm import Asm68k
from score_instruments import SHARED_SPC_DIR, SHARED_SPC_DIR_OFFSET, SHARED_SPC_BRR, SHARED_SPC_BRR_OFFSET, voice


class DirectAudioTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.lock = ROOT / "boards" / "idea0002-full-v6.lock.json"
        cfg = json.loads(self.lock.read_text(encoding="utf-8"))
        self.digest = cfg["lock_sha256"]
        self.abi = cfg["guest_abi"]
        self.clock = {dev["instance_id"]: dev["clock_hz"] for dev in cfg["instances"]}
        self.base = {w["target_id"]: w["base"] for w in cfg["address_maps"]
                     if w["master_id"] == "genesis.cpu_m68000"}
        self.seq = 0

    def image(self, target, data, **fields):
        path = target + str(fields.get("offset", 0)) + ".bin"
        (self.root / path).write_bytes(data)
        return {"target_id": target, "path": path, **fields}

    def main(self, ids, *, slow=False):
        a = Asm68k(0, 0x1000)
        a.reset_vectors(0x10FFFC, "start")
        a.label("start")
        for v in (0x80, 8, 0x90):
            a.move_b_imm_abs(v, self.base["genesis.psg_sn76489"])
        a.label("sample")
        if slow:
            # DIVU.W #1,D0 on a zero dividend. Spend guest time without
            # generating bus observations or touching the PSG again.
            a.w(0x80FC, 1)
        else:
            for offset in (0, 2):
                a.move_w_abs_dn(0x442020 + offset, 0)
                a.move_w_dn_abs(0, 0x100000 + offset)
        a.bcc("bra", "sample")
        return self.image("genesis.boot_rom_128k", a.link(), extra_audio_ids=ids)

    def guest(self, images, *args, ticks=140000, expected=0):
        self.seq += 1
        manifest = self.root / "images.json"
        manifest.write_text(json.dumps({"schema_version": "boothush.guest_images.v1",
                                        "board_lock_sha256": self.digest, "images": images}), encoding="utf-8")
        rc, out, err = run_bh("--machine", "custom", "--board", self.lock, "--images", manifest,
                              "--ticks", ticks, "--timeout-ms", 10000,
                              "--evidence", self.root / f"run-{self.seq}", *args)
        self.assertEqual(rc, expected, (out + err)[:1200])
        return json.loads(out)

    def test_timer_ports_across_multiple_carries(self):
        psg = "genesis.psg_sn76489"
        main = self.main([psg])
        result = self.guest([main], "--inspect-bank", "genesis.work_ram_64k:0:4")
        raw = bytes.fromhex(result["inspections"][0]["bytes"])
        low, high = struct.unpack(">HH", raw)
        self.assertGreater(high, 1)
        us = result["masters"]["genesis.cpu_m68000"]["guest_time_ns"] // 1000
        self.assertAlmostEqual((high << 16) | low, us, delta=20)
        self.assertGreater(result["devices"]["dreamcast.tmu0"]["reads"], 1000)
        stem = result["audio"]["stems"][psg]
        self.assertTrue(stem["clocked_by_68000"])
        self.assertEqual(stem["peak"], 2400)
        self.assertEqual(self.guest([main], "--mute-audio", psg)["audio"]["mix"]["peak"], 0)

    def test_native_clocks_win_in_either_image_order(self):
        owners = {"genesis.psg_sn76489": "genesis.cpu_z80a",
                  "genesis.fm_ym2612": "genesis.cpu_z80a",
                  "snes.dsp_sdsp": "snes.cpu_spc700",
                  "nes.apu_2a03": "nes.cpu_2a03",
                  "nes.addon_vrc6": "nes.cpu_2a03",
                  "atari5200.pokey": "atari5200.cpu_6502c"}
        nes = bytearray(32768)
        nes[:3] = b"\x4c\x00\x80"  # JMP $8000
        nes[0x7FFC:0x7FFE] = b"\x00\x80"
        images = [self.main(list(owners)), self.image("genesis.z80_sram_8k", b"\x76", entry_pc=0),
                  self.image("snes.aram_64k", b"\xef", entry_pc=0), self.image("nes.boot_rom_32k", nes),
                  self.image("atari5200.ram_16k", b"\x4c\x00\x02", cpu_id="atari5200.cpu_6502c",
                             offset=0x200, entry_pc=0x200, paired_audio_id="atari5200.pokey")]
        a = self.guest(images)
        b = self.guest(images[::-1])
        self.assertEqual(a["audio"], b["audio"])
        self.assertEqual(a["audio"]["stems"]["genesis.psg_sn76489"]["peak"], 2400)
        for chip, owner in owners.items():
            with self.subTest(chip=chip):
                stem = a["audio"]["stems"][chip]
                cycles = a["masters"][owner]["cycles"]
                self.assertFalse(stem["clocked_by_68000"])
                self.assertEqual(stem["source_samples"], cycles * 44100 // self.clock[owner])
                self.assertEqual(stem["clock_cycles"], cycles)
                self.assertFalse(stem["truncated"])

    def test_invalid_direct_binding_and_aram_role(self):
        psg = "genesis.psg_sn76489"
        for images in ([self.main([psg, psg])], [self.main(["genesis.work_ram_64k"])],
                       [self.main("not-an-array")],
                       [self.image("snes.aram_64k", b"\xef", entry_pc=0, data_only=True)],
                       [dict(self.main([psg]), data_only=True)]):
            self.assertEqual(self.guest(images, expected=2)["error_code"], "image_load_error")

    def test_fast_gameboy_pulses_wrap_multiple_periods(self):
        apus = ["gameboy.apu_dmg", "gbc.apu_cgb"]
        a = Asm68k(0, 0x1000)
        a.reset_vectors(0x10FFFC, "start")
        a.label("start")
        for chip in apus:
            # Duty 50%, volume 8. At timer 2047 around 2.97 periods
            # elapse per output sample. The sampled signal aliases.
            for reg, val in [(0x26, 0x80), (0x11, 0x80), (0x12, 0x80), (0x13, 0xFF), (0x14, 0x87)]:
                a.move_b_imm_abs(val, self.base[chip] + reg)
        a.label("idle")
        a.bcc("bra", "idle")
        image = self.image("genesis.boot_rom_128k", a.link(), extra_audio_ids=apus)
        self.guest([image], ticks=20000)
        for chip in apus:
            with wave.open(str(self.root / "run-1" / ("stem_" + chip.replace(".", "_") + ".wav")), "rb") as wav:
                n = wav.getnframes()
                pcm = struct.unpack(f"<{n}h", wav.readframes(n))[10:]
            edges = sum((a > 0) != (b > 0) for a, b in zip(pcm, pcm[1:]))
            self.assertAlmostEqual(edges, 2 * len(pcm) * (3 - 131072 / 44100), delta=2)

    def test_gate_impact_and_music_share_spc_aram(self):
        dsp = "snes.dsp_sdsp"
        spc, impact = build_spc700_sluice(self.abi)
        aram = spc.link_aram("entry", brr_blocks=impact)
        segments = [
            self.image("snes.aram_64k", aram, entry_pc=self.abi["spc700_driver_entry"]),
            self.image("snes.aram_64k", SHARED_SPC_DIR, offset=SHARED_SPC_DIR_OFFSET, data_only=True),
            self.image("snes.aram_64k", SHARED_SPC_BRR, offset=SHARED_SPC_BRR_OFFSET, data_only=True),
        ]

        def run(music):
            a = Asm68k(0, 0x1000)
            a.reset_vectors(0x10FFFC, "start")
            a.label("start")
            for stage, delay in enumerate((5000, 10000, 10000)):
                a.move_l_imm_dn(delay, 0)
                a.label(f"wait{stage}")
                a.dbra(0, f"wait{stage}")
                if stage == 1:
                    a.move_b_imm_abs(0x5A, self.abi["m68k_spc_port_addrs"][0])
                    continue
                for reg, _, value in voice(dsp, 69 if stage == 0 else None, shared=True):
                    # Keep the control run cycle-identical by suppressing only
                    # the voice 1 key-on mask.
                    a.move_b_imm_abs(0 if not music and reg == 0x4C else value, self.base[dsp] + reg)
            a.label("idle")
            a.bcc("bra", "idle")
            main = self.image("genesis.boot_rom_128k", a.link(), extra_audio_ids=[dsp])
            result = self.guest([main, *segments], "--inspect-bank", "snes.aram_64k:0x400:8",
                                "--inspect-bank", f"snes.aram_64k:0x1000:{len(impact)}", ticks=90000)
            self.assertEqual(result["inspections"][0]["bytes"], (aram[0x400:0x404] + SHARED_SPC_DIR).hex())
            self.assertEqual(result["inspections"][1]["bytes"], impact.hex())
            self.assertEqual(result["masters"]["snes.cpu_spc700"]["spc_port_writes"], 1)
            self.assertEqual(result["devices"][dsp]["kon_events"], 1 + int(music))
            self.assertFalse(result["audio"]["stems"][dsp]["clocked_by_68000"])
            with wave.open(str(self.root / f"run-{self.seq}" / "stem_snes_dsp_sdsp.wav"), "rb") as wav:
                n = wav.getnframes()
                return struct.unpack(f"<{n}h", wav.readframes(n))

        gate = run(False)
        both = run(True)
        self.assertFalse(any(gate[400:750]))
        self.assertTrue(any(both[400:750]))
        self.assertTrue(any(gate[1000:1300]))
        self.assertNotEqual(both[1000:1300], gate[1000:1300])
        self.assertTrue(any(gate[1600:]))
        self.assertEqual(both[1600:], gate[1600:])

    def test_report_truncation_at_stem_limit(self):
        psg = "genesis.psg_sn76489"
        result = self.guest([self.main([psg], slow=True)], ticks=1800000)
        stem = result["audio"]["stems"][psg]
        due = result["masters"]["genesis.cpu_m68000"]["cycles"] * 44100 // self.clock["genesis.cpu_m68000"]
        self.assertGreater(due, 44100 * 15)
        self.assertTrue(result["audio"]["truncated"])
        self.assertTrue(stem["truncated"])
        self.assertEqual(stem["source_samples"], 44100 * 15)
        self.assertEqual(stem["dropped_samples"], due - 44100 * 15)
        extended = self.guest([self.main([psg], slow=True)], "--long-audio", ticks=1800000)
        self.assertEqual(extended["masters"], result["masters"])
        self.assertEqual(extended["audio"]["stem_limit_samples"], 44100 * 30)
        self.assertEqual(extended["audio"]["stems"][psg]["source_samples"], due)
        self.assertFalse(extended["audio"]["truncated"])
        self.guest([self.main([psg])], "--long-audio", "--long-audio", expected=2)
