"""Exercise the public example generator, SDK and .bhm files without a window."""
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
BOARDS = ROOT / "boards"
sys.path.insert(0, str(ROOT / "examples"))
import machine_guests as guests


class MachineExamples(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name)
        self.api = guests.BootHush(os.environ["BOOTHUSH_EXE"])

    def execute(self, name, seed=0x41):
        output = self.path / f"{name}-{seed}"
        report = guests.generate(self.api, name, output, run=True, seed=seed)
        self.assertEqual(report["run"]["status"], "tick_limit")
        return report["run"]

    def test_all_preserves_exact_reference_lock(self):
        board = BOARDS / "all-chips.bhm"
        base = BOARDS / "idea0002-full-v17.lock.json"
        lock = self.path / "resolved.lock.json"
        self.api.resolve(board, lock)
        expected = json.loads(base.read_text(encoding="utf-8"))
        self.assertEqual(self.api.validate(board)["lock_sha256"], expected["lock_sha256"])
        self.assertEqual(json.loads(lock.read_text(encoding="utf-8")), expected)

    def test_each_v17_donor_resolves_with_its_inventory(self):
        # Exercise the form workflow. A validated selection alone does not
        # mean every installed component participates in a given workload.
        base = BOARDS / "idea0002-full-v17.lock.json"
        catalog = self.api.catalog(base)
        donors = {d["donor_id"] for d in catalog["donors"]}
        self.assertEqual(len(donors), 26)
        for donor in sorted(donors):
            with self.subTest(donor=donor):
                devices = [i for i in catalog["instances"] if i.get("donor_id") == donor]
                boot = next(i["instance_id"] for i in devices if i["programmable"])
                report = self.api.write_machine(self.path / (donor + ".bhm"), base, [],
                                                donors=[donor], boot_cpu=boot,
                                                base_sha256=catalog["lock_sha256"])
                summary = report["summary"]
                self.assertEqual(summary["boot_cpu"], boot)
                installed = set(summary["supported_instance_ids"] + summary["unsupported_instance_ids"])
                self.assertLessEqual({i["instance_id"] for i in devices}, installed)

    def test_atari_accesses_last_byte_of_dreamcast_ram(self):
        result = self.execute("atari-dreamcast")
        self.assertEqual(set(result["masters"]), {"atari7800.cpu_6502c"})
        self.assertEqual([i["bytes"] for i in result["inspections"]], ["5a", "27", "5a"])

    def test_existing_output_is_untouched(self):
        previous = self.path / "dreamcast.main_ram_16m.bin"
        previous.write_bytes(b"keep")
        with self.assertRaises(FileExistsError):
            guests.generate(self.api, "atari-dreamcast", self.path)
        self.assertEqual(previous.read_bytes(), b"keep")
        self.assertFalse((self.path / "images.json").exists())

    def test_nes_drives_both_genesis_synths(self):
        result = self.execute("nes-genesis")
        self.assertEqual(set(result["masters"]), {"nes.cpu_2a03"})
        self.assertFalse(result["audio"]["truncated"])
        for chip in ("genesis.psg_sn76489", "genesis.fm_ym2612"):
            stem = result["audio"]["stems"][chip]
            self.assertEqual(stem["clock_master_id"], "nes.cpu_2a03")
            self.assertGreater(stem["nonzero_samples"], 100)
            self.assertEqual(stem["source_samples"], stem["expected_samples"])
        self.assertGreater(result["audio"]["mix"]["nonzero_samples"], 100)

    def test_six_cpu_relay(self):
        for seed in (0x41, 0x61):
            with self.subTest(seed=seed):
                result = self.execute("mips-16bit", seed)
                self.assertEqual(set(result["masters"]), {
                    "n64.cpu_vr4300", "snes.cpu_5a22", "genesis.cpu_m68000",
                    "segacd.cpu_m68000_sub", "neogeo.cpu_m68000", "sega32x.cpu_sh2_master",
                })
                expected = [bytes([n, n + 1]).hex() for n in range(seed, seed + 5)]
                expected.append(f"{seed + 5:02x}")
                self.assertEqual([i["bytes"] for i in result["inspections"]], expected)


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        os.environ["BOOTHUSH_EXE"] = str(Path(sys.argv.pop(1)).resolve())
    unittest.main()
