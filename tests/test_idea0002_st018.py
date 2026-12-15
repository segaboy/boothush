"""Run the cross-compiled Quake PVS C worker only as a guest in BootHush."""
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
from build_st018_pvs import build_st018_pvs, llvm_tools
from build_sluice_v5_addons import build_all_v5
from build_classick_wad import TYP_PALETTE, TYP_QPIC, TYP_MIPTEX, make_qpic_lump, write_wad2
from guest_asm import Asm68k


LOCK = ROOT / "boards" / "idea0002-full-v5.lock.json"
CONTRACT = ROOT / "boards" / "idea0002-full-v5.generated.json"
BANK = "snes.st018_ram_16k"
ARM = "snes.addon_st018"
M68K = "genesis.cpu_m68000"
MAILBOX = "board.bridge_m68k_to_st018"


def coordinator(command):
    doorbell = json.loads(CONTRACT.read_text(encoding="utf-8"))["guest_abi"]["m68k_addon_st018_mbox"]
    a = Asm68k(0, 0x1000)
    a.reset_vectors(0x10fffc, "start")
    a.label("start")
    a.move_b_imm_abs(command, doorbell)
    a.label("poll")
    a.move_b_abs_dn(doorbell, 0)
    a.move_b_dn_abs(0, 0x100488)
    a.bcc("bra", "poll")
    return a.link()


def fixture_wad(path):
    # Directly indexed color swatches exercise the Sluice renderer without external art.
    lumps = [("palette", TYP_PALETTE, bytes(c for i in range(256) for c in (i, 255 - i, i // 2)))]
    for i in range(1, 6):
        lumps.append((f"face{i}", TYP_QPIC, make_qpic_lump(24, 24, bytes([i * 30]) * 576)))
    for i, name in enumerate(("w_sluice_wall", "w_sluice_gate", "w_curt", "w_dot", "w_logo"), start=1):
        width, height = (128, 32) if name == "w_logo" else (64, 64)
        header = struct.pack("<16s6I", name.encode(), width, height, 40, 4136, 5160, 5416)
        lumps.append((name, TYP_MIPTEX, header + bytes([i * 48]) * 5440))
    # Sluice's 68000 reads the directory in the WAD's second 64 KiB bank.
    lumps.append(("padding", 0, bytes(0x9000)))
    write_wad2(lumps, path)


class St018PvsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            llvm_tools()
        except FileNotFoundError as err:
            if os.environ.get("BOOTHUSH_ARM_LLVM_BIN"):
                raise
            raise unittest.SkipTest(str(err)) from err
        cls.image = build_st018_pvs()

    def run_guest(self, overlay=None, command=2):
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as td:
            path = Path(td)
            (path / "arm.bin").write_bytes(self.image)
            (path / "coordinator.rom").write_bytes(coordinator(command))
            (path / "images.json").write_text(json.dumps({
                "schema_version": "boothush.guest_images.v1",
                "board_lock_sha256": json.loads(LOCK.read_text(encoding="utf-8"))["lock_sha256"],
                "images": [
                    {"target_id": BANK, "path": "arm.bin", "offset": 0, "cpu_id": ARM,
                     "entry_pc": 0, "init_sp": 0x3ff0},
                    {"target_id": "genesis.boot_rom_128k", "path": "coordinator.rom", "offset": 0},
                ]}), encoding="utf-8")
            cmd = [os.environ["BOOTHUSH_EXE"], "--machine", "custom", "--board", str(LOCK),
                   "--images", str(path / "images.json"), "--ticks", "15000", "--timeout-ms", "5000",
                   "--inspect-bank", f"{BANK}:0x800:32", "--inspect-bank", "genesis.work_ram_64k:0x488:1",
                   "--inspect-bank", f"{BANK}:0x1800:432"]
            if overlay:
                cmd += ["--overlay", f"{BANK}:{overlay}"]
            proc = subprocess.run(cmd, capture_output=True, text=True, timeout=10,
                                  creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            result = json.loads(proc.stdout)
            self.assertEqual(proc.returncode, 0, result.get("fault", proc.stderr))
            self.assertEqual(result["status"], "tick_limit")
            self.assertEqual(set(result["masters"]), {M68K, ARM})
            self.assertEqual(result["devices"][MAILBOX]["host_writes"], 1)
            self.assertEqual(result["devices"][MAILBOX]["dev_writes"], int(command == 2))
            self.assertEqual((path / "arm.bin").read_bytes(), self.image)
            return result

    def check(self, result, row, ack, status=0, marked=0, viewleaf=-1, nodes=(), ready=True):
        header, observed, tree = [bytes.fromhex(i["bytes"]) for i in result["inspections"]]
        self.assertEqual(struct.unpack("<4siIIiI4sI", header),
                         (b"ST18" if ready else bytes(4), status, marked, int(viewleaf >= 0),
                          viewleaf, 0xaaaaaaaa, bytes.fromhex(row), 0x55555555))
        self.assertEqual(observed, bytes([ack]))
        self.assertEqual([struct.unpack_from("<I", tree, n * 12)[0] for n in range(36)],
                         [int(n in nodes) for n in range(36)])

    def test_gate_replay_and_intervention(self):
        self.assertEqual(self.image, build_st018_pvs())
        self.check(self.run_guest(command=1), "cccccccc", 0, ready=False)
        baseline = self.run_guest()
        self.assertEqual(baseline, self.run_guest())
        self.check(baseline, "05000080", 0x93, marked=3, viewleaf=1, nodes=(1, 3, 32, 33, 34))
        self.check(self.run_guest("0x1010:01"), "01000080", 0x91, marked=2, viewleaf=1,
                   nodes=(1, 32, 33, 34))
        self.check(self.run_guest("0x1010:04"), "04000080", 0x92, marked=2, viewleaf=1,
                   nodes=(3, 32, 33, 34))
        area_b = struct.pack("<iIiI3B", 2, 3, -1, 4, 2, 0, 3)
        self.check(self.run_guest("0x1000:" + area_b.hex()), "02000000", 0x90, marked=1,
                   viewleaf=2, nodes=(2, 33, 35))
        self.check(self.run_guest("0x1000:00"), "ffffffff", 0x93, marked=32, viewleaf=0, nodes=range(1, 36))

    def test_invalid_input_and_parent_cycle(self):
        for overlay, status in (("0x100c:03", -2), ("0x1004:02", -3),
                                ("0x1010:0000", -4), ("0x1010:0005", -5),
                                ("0x1000:21", -7)):
            with self.subTest(status=status):
                self.check(self.run_guest(overlay), "cccccccc", 0xe0 - status, status=status)
        # Decompression commits first. A self-loop at root 33 prevents frame and tree publication.
        self.check(self.run_guest("0x1008:21000000"), "05000080", 0xe6, status=-6)

    def test_v6_sluice_visibility_controls_sh4_gate(self):
        contract = json.loads((ROOT / "boards" / "idea0002-full-v6.generated.json").read_text(encoding="utf-8"))
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as td:
            path = Path(td)
            fixture_wad(path / "scene.wad")
            images = build_all_v5(path, path / "scene.wad", contract_v6=contract, music=None)
            cmd = [os.environ["BOOTHUSH_EXE"], "--machine", "custom",
                   "--board", str(ROOT / "boards" / "idea0002-full-v6.lock.json"),
                   "--images", str(images), "--input", str(path / "input_area_b.json"),
                   "--ticks", "19000000", "--timeout-ms", "45000",
                   "--inspect-bank", f"{BANK}:0x818:4", "--inspect-bank", "genesis.work_ram_64k:0x488:4",
                   "--inspect-bank", "genesis.work_ram_64k:0x18:4",
                   "--inspect-bank", "dreamcast.main_ram_16m:0x2000:20"]
            layer_hashes = []
            for visible in (1, 0):
                args = [] if visible else ["--overlay", f"{BANK}:0x1010:01"]
                proc = subprocess.run(cmd + args + ["--evidence", str(path / f"run_{visible}")],
                                      capture_output=True, text=True, timeout=55,
                                      creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
                self.assertEqual(proc.returncode, 0, (proc.stdout + proc.stderr)[:800])
                result = json.loads(proc.stdout)
                self.assertEqual(result["status"], "tick_limit")
                self.assertEqual(result["trace"]["dropped"], 0)
                self.assertEqual(len(result["masters"]), 33)
                self.assertEqual(result["devices"][MAILBOX]["dev_writes"], 1)
                row, ack, gate, sh4 = [bytes.fromhex(i["bytes"]) for i in result["inspections"]]
                self.assertEqual(row, bytes.fromhex("05000080" if visible else "01000080"))
                self.assertEqual(int.from_bytes(ack, "big"), 0x93 if visible else 0x91)
                self.assertEqual(int.from_bytes(gate, "big"), visible)
                self.assertEqual(sh4[3], visible)
                self.assertEqual(struct.unpack_from("<I", sh4, 4)[0], visible + 1)
                self.assertEqual(struct.unpack_from("<II", sh4, 12), (24 * visible, 52 * visible))
                layer_hashes.append(result["video"]["sh4_3d_layer_ppm_sha256"])
            self.assertNotEqual(*layer_hashes)
