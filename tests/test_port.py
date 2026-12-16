"""Assemble synthetic private media into a guest without running project scripts."""
from hashlib import sha256
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import tempfile
import unittest
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "sdk"))
from boothush import BoardError, BootHush
from port import build_port, inspect_port, pack_port

CPU = "atari7800.cpu_6502c"
RAM = "dreamcast.main_ram_16m"
# Code loaded at $0200 reads a byte from the reserved area at $0210.
# LDA $0210 / STA $0321 / JMP $0206
TEMPLATE = bytes.fromhex("ad 10 02 8d 21 03 4c 06 02").ljust(20, b"\0")
MEDIA = (b"demo-A\xdb\xce\xa5\xff", b"demo-B\x18\xae\x97\xf1")
ERRORS = (ValueError, OSError, BoardError)


def revision(label, payload):
    return dict(label=label, size=len(payload), sha256=sha256(payload).hexdigest(),
                imports=[dict(image="guest.bin", source_offset=6, target_offset=16, length=4)])


def write_json(path, document):
    path.write_bytes(json.dumps(document, sort_keys=True).encode("utf-8"))


class PortTests(unittest.TestCase):
    def setUp(self):
        # BOOTHUSH_TEST_TMP can point at an in-repository build tree. Media must not.
        temp = tempfile.TemporaryDirectory(prefix="port test ")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.api = BootHush(os.environ["BOOTHUSH_EXE"])
        self.repo = self.root / "project"
        (self.repo / ".git").mkdir(parents=True)
        (self.repo / "game").mkdir()
        board = self.repo / "board"
        board.mkdir()
        self.machine = board / "machine.bhm"
        base = board / "base.lock.json"
        shutil.copyfile(ROOT / "boards" / "idea0002-full-v17.lock.json", base)
        resolved = self.api.write_machine(self.machine, base, [CPU, RAM])
        self.template = self.repo / "game/guest.bin"
        self.template.write_bytes(TEMPLATE)
        self.recipe = self.repo / "port.json"
        self.spec = dict(
            schema_version="boothush.port.v1", game_id="org.example.echo", title="Echo",
            version="1.0.0", build=2, board_lock_sha256=resolved["lock_sha256"],
            images=[dict(path="guest.bin", sha256=sha256(TEMPLATE).hexdigest(),
                         cpu_id=CPU, target_id=RAM, offset=512, entry_pc=512)],
            media=[revision("Revision A", MEDIA[0]), revision("Revision B", MEDIA[1])])
        write_json(self.recipe, self.spec)
        self.media = self.root / "external image.dat"
        self.media.write_bytes(MEDIA[0])
        self.package = self.root / "Echo.bhp"
        self.cart = self.root / "private result.bhc"

    def test_folder_and_port_build_same_private_guest(self):
        # A source checkout can contain arbitrary files. None should execute or ship.
        (self.repo / "tools").mkdir()
        (self.repo / "tools/game.py").write_text('raise RuntimeError("unexpected build script")')
        (self.repo / "game/unlisted.bin").write_bytes(b"accidental cache")
        snapshot = {p: p.read_bytes() for p in self.repo.rglob("*") if p.is_file()}
        pack_port(self.repo, self.package)
        for source in (self.repo, self.recipe, self.package):
            self.assertEqual(inspect_port(source)["media"], self.spec["media"])
        with ZipFile(self.package) as z:
            self.assertEqual(set(z.namelist()), {"port.json", "board/machine.bhm",
                                                 "board/base.lock.json", "game/guest.bin"})
            self.assertEqual(z.read("game/guest.bin"), TEMPLATE)
            for path in z.namelist():
                self.assertNotIn(MEDIA[0], z.read(path))
        other = self.root / "from package.bhc"
        self.media.chmod(stat.S_IREAD)
        try:
            info = build_port(self.api, self.repo, self.media, self.cart)
            build_port(self.api, self.package, self.media, other)
        finally:
            self.media.chmod(stat.S_IREAD | stat.S_IWRITE)
        self.assertEqual(self.media.read_bytes(), MEDIA[0])
        self.assertEqual(self.cart.read_bytes(), other.read_bytes())
        self.assertEqual(info, self.api.verify_cartridge(other))
        self.assertIs(info["manifest"]["private_media"], True)
        self.assertEqual(snapshot, {p: p.read_bytes() for p in self.repo.rglob("*") if p.is_file()})
        with ZipFile(other) as z:
            for path in z.namelist():
                self.assertNotIn(self.media.name.encode(), z.read(path))
                self.assertNotIn(MEDIA[0], z.read(path))
        # Run the closed package with the original and project no longer available.
        self.media.unlink()
        self.repo.rename(self.root / "moved")
        self.check_guest(other, MEDIA[0])

    def check_guest(self, cart, payload):
        result = self.api.run_cartridge(cart, ticks=100, timeout_ms=5000, inspect=[(RAM, 0x321, 1)])
        self.assertEqual(result["status"], "tick_limit")
        self.assertEqual(result["inspections"][0]["bytes"], payload[6:7].hex())

    def test_matching_size_selects_revision_by_digest(self):
        self.media.write_bytes(MEDIA[1])
        build_port(self.api, self.recipe, self.media, self.cart)
        self.check_guest(self.cart, MEDIA[1])

    def test_bad_media_and_prior_outputs(self):
        for invalid in (MEDIA[0][:-1], b"?" * len(MEDIA[0])):
            self.media.write_bytes(invalid)
            with self.subTest(data=invalid), self.assertRaises(ERRORS):
                build_port(self.api, self.repo, self.media, self.cart)
            self.assertFalse(self.cart.exists())
            self.assertEqual(self.media.read_bytes(), invalid)
        self.media.write_bytes(MEDIA[0])
        for existing in (self.cart, self.package):
            existing.write_bytes(b"previous")
        with self.assertRaises(ERRORS):
            build_port(self.api, self.repo, self.media, self.cart)
        with self.assertRaises(ERRORS):
            pack_port(self.repo, self.package)
        for existing in (self.cart, self.package):
            self.assertEqual(existing.read_bytes(), b"previous")

    def test_media_and_output_must_be_outside_every_checkout(self):
        for mode in ("directory", "file"):
            other = self.root / mode
            nested = other / "some" / "subdirectory"
            nested.mkdir(parents=True)
            marker = other / ".git"
            if mode == "file":
                marker.write_text("gitdir: ../other")
            else:
                marker.mkdir()
            internal = nested / "input.dat"
            internal.write_bytes(MEDIA[0])
            for media, output in [(internal, self.cart), (self.media, nested / "private.bhc")]:
                with self.subTest(mode=mode, media=media), self.assertRaises(ERRORS):
                    build_port(self.api, self.repo, media, output)
                self.assertFalse(output.exists())

    def test_invalid_range_or_reference(self):
        entry = self.spec["media"][0]["imports"][0]
        for change in [dict(target_offset=18), dict(source_offset=7), dict(length=0),
                       dict(source_offset=-1), dict(target_offset=True), dict(length=2**40),
                       dict(image="../escape.bin"), dict(image="missing.bin")]:
            with self.subTest(change=change):
                self.spec["media"][0]["imports"] = [{**entry, **change}]
                write_json(self.recipe, self.spec)
                with self.assertRaises(ERRORS):
                    build_port(self.api, self.repo, self.media, self.cart)
                self.assertFalse(self.cart.exists())
        self.spec["media"][0]["imports"] = [entry, {**entry, "target_offset": 17, "length": 1}]
        write_json(self.recipe, self.spec)
        with self.assertRaises(ERRORS):
            pack_port(self.repo, self.package)
        self.assertFalse(self.package.exists())

    def test_nonempty_media_slot_rejected_even_if_rehashed(self):
        payload = TEMPLATE[:16] + MEDIA[0][6:]
        self.template.write_bytes(payload)
        with self.assertRaises(ERRORS):
            inspect_port(self.repo)
        self.spec["images"][0]["sha256"] = sha256(payload).hexdigest()
        write_json(self.recipe, self.spec)
        with self.assertRaises(ERRORS):
            pack_port(self.repo, self.package)
        self.assertFalse(self.package.exists())

    def test_reject_commands_and_outside_template_paths(self):
        # The escaped source exists with a valid digest. Reject it for its path.
        (self.repo / "guest.bin").write_bytes(TEMPLATE)
        for spec in [{**self.spec, "command": "build"},
                     {**self.spec, "images": [{**self.spec["images"][0], "path": "../guest.bin"}]}]:
            write_json(self.recipe, spec)
            with self.assertRaises(ERRORS):
                inspect_port(self.repo)

    def test_wrong_resolved_pin_or_external_inventory(self):
        write_json(self.recipe, {**self.spec, "board_lock_sha256": "0" * 64})
        with self.assertRaises(ERRORS):
            build_port(self.api, self.repo, self.media, self.cart)
        self.assertFalse(self.cart.exists())
        write_json(self.recipe, self.spec)
        design = json.loads(self.machine.read_bytes())
        design["base"] = str(ROOT / "boards/idea0002-full-v17.lock.json")
        write_json(self.machine, design)
        with self.assertRaises(ERRORS):
            build_port(self.api, self.repo, self.media, self.cart)
        self.assertFalse(self.cart.exists())

    def test_archive_with_unlisted_member(self):
        pack_port(self.repo, self.package)
        with ZipFile(self.package, "a") as z:
            z.writestr("game/unlisted.bin", b"extra")
        with self.assertRaises(ERRORS):
            inspect_port(self.package)

    def test_known_original_cannot_ship_as_an_extra(self):
        path = self.repo / "licenses" / "notice.txt"
        path.parent.mkdir()
        path.write_bytes(MEDIA[0])
        self.spec["extras"] = {"licenses/notice.txt": sha256(MEDIA[0]).hexdigest()}
        write_json(self.recipe, self.spec)
        with self.assertRaisesRegex(ValueError, "complete supported media"):
            pack_port(self.repo, self.package)
        self.assertFalse(self.package.exists())

    def test_cli_from_separate_working_directory(self):
        def invoke(*args):
            command = [sys.executable, "-B", "-E", ROOT / "sdk/port.py", *args]
            return json.loads(subprocess.check_output(command, cwd=self.root, timeout=45))

        self.assertEqual(invoke("pack", self.repo, self.package), self.spec)
        self.assertEqual(invoke("inspect", self.package), self.spec)
        output = invoke("build", self.package, self.media, self.cart,
                        "--boothush", self.api.executable)
        self.assertTrue(output["manifest"]["private_media"])
        self.check_guest(self.cart, MEDIA[0])


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        os.environ["BOOTHUSH_EXE"] = str(Path(sys.argv.pop(1)).resolve())
    unittest.main()
