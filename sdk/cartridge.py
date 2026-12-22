"""BootHush Cartridge v1. Python SDK and command line for trusted game builds.

The container and manifest belong here. Hardware resolution, guest loading,
reset and execution remain in BootHush. Never import code from a cartridge.
"""
import argparse
from contextlib import contextmanager
import ctypes
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
import tempfile
import unicodedata

if __package__:
    from ._bhc_archive import extract_archive, safe_name, write_archive
else:
    from _bhc_archive import extract_archive, safe_name, write_archive


MANIFEST = "cartridge.json"
BASE = "board/base.lock.json"
MACHINE = "board/machine.bhm"
LOCK = "board/board.lock.json"
IMAGES = "game/images.json"
PATHS = {"machine": MACHINE, "lock": LOCK, "images": IMAGES}
FORMAT = "boothush.cartridge.v1"
LOCK_SCHEMA = "boothush.board_lock.v1"
IMAGE_SCHEMA = "boothush.guest_images.v1"
MACHINE_SCHEMA = "boothush.machine.v1"
PLAYER = "board.player_io.v1"
REQUIRED = {LOCK_SCHEMA, IMAGE_SCHEMA}
ID = re.compile(r"[a-z0-9][a-z0-9._-]{0,127}")
VERSION = re.compile(r"(?:0|[1-9][0-9]{0,8})(?:\.(?:0|[1-9][0-9]{0,8})){2}")
HASH = re.compile(r"[a-f0-9]{64}")
CONSOLE_ART = {"console/" + role + ".png" for role in
               ("cover", "icon", "logo", "banner", "background")}
GAME_ART = {"art/cover.png", "art/icon.png", "art/banner.png", "art/background.png"}
METADATA_LIMIT = 8 * 1024**2


def _fail(message):
    raise ValueError(message)


def _unique(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            _fail(f"duplicate JSON key: {key}")
        result[key] = value
    return result


def _encode(value):
    return (json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=False,
                       allow_nan=False) + "\n").encode("utf-8")


def _document(path, schema=None):
    if path.stat().st_size > METADATA_LIMIT:
        _fail(f"JSON file exceeds 8 MiB: {path.name}")
    try:
        data = json.loads(path.read_bytes().decode("utf-8"), object_pairs_hook=_unique,
                          parse_constant=lambda x: _fail(f"invalid JSON value: {x}"))
        if not isinstance(data, dict):
            _fail("expected a JSON object")
        if schema and data.get("schema_version") != schema:
            _fail(f"expected {schema}")
        # Detect non-finite values (including 1e999) and unpaired surrogates.
        _encode(data)
    except (ValueError, RecursionError) as exc:
        raise ValueError(f"{path.name}: {exc}") from exc
    return data


def _regular(path):
    status = path.lstat()
    if (not stat.S_ISREG(status.st_mode) or
            getattr(status, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT):
        _fail(f"expected regular file: {path}")
    return path


def _sha(source):
    if isinstance(source, bytes):
        return hashlib.sha256(source).hexdigest()
    digest = hashlib.sha256()
    with _regular(source).open("rb") as stream:
        for block in iter(lambda: stream.read(1024**2), b""):
            digest.update(block)
    return digest.hexdigest()


def _label(value, field):
    if (not isinstance(value, str) or not value.strip() or len(value) > 128 or
            any(unicodedata.category(ch) in ("Cc", "Cs") for ch in value)):
        _fail(f"invalid {field}")


def _identifier(value, field):
    if not isinstance(value, str) or not ID.fullmatch(value) or ".." in value or value.endswith("."):
        _fail(f"invalid {field}")


def _metadata(doc):
    if doc.get("schema_version") != FORMAT or any(doc.get(k) != v for k, v in PATHS.items()):
        _fail("invalid cartridge schema or launch paths")
    _identifier(doc.get("game_id"), "game_id")
    _label(doc.get("title"), "title")
    if not isinstance(doc.get("version"), str) or not VERSION.fullmatch(doc["version"]):
        _fail("version must be major.minor.patch")
    if type(doc.get("build")) is not int or not 1 <= doc["build"] < 2**63:
        _fail("build must be a positive integer")
    if doc.get("channel") not in ("dev", "release"):
        _fail("channel must be dev or release")
    if "private_media" in doc and type(doc["private_media"]) is not bool:
        _fail("private_media must be a boolean")
    if "console" in doc:
        console = doc["console"]
        if not isinstance(console, dict) or set(console) != {"id", "name"}:
            _fail("console requires id and name")
        _identifier(console["id"], "console.id")
        _label(console["name"], "console.name")
    needs = doc.get("requires")
    if (not isinstance(needs, list) or not all(isinstance(v, str) for v in needs)
            or len(needs) != len(set(needs)) or not REQUIRED.issubset(needs)):
        _fail("missing or invalid cartridge requirements")
    if not isinstance(doc.get("sha256"), dict):
        _fail("expected a file hash table")


def _extra(name, console):
    safe_name(name)
    if name in CONSOLE_ART and console is None:
        _fail("console artwork requires console identity")
    valid = (name in CONSOLE_ART or name in GAME_ART or name == "controls.json" or
             name.startswith(("game/assets/", "licenses/")) or
             (name.startswith("tests/") and name.endswith(".json")))
    if not valid:
        _fail(f"unsupported cartridge extra: {name}")


def _segments(images):
    rows = images.get("images")
    if not isinstance(rows, list) or not 1 <= len(rows) <= 1024:
        _fail("expected 1 to 1024 guest image segments")
    for row in rows:
        if not isinstance(row, dict) or not isinstance(row.get("target_id"), str):
            _fail("invalid guest segment")
        relative = safe_name(row.get("path"))
        if relative == "images.json":
            _fail("image cannot reference its own manifest")
        yield safe_name("game/" + relative), row


def _media(images):
    """Yield the optional disc as an archive member and its manifest row."""
    row = images.get("media")
    if row is None:
        return
    if not isinstance(row, dict):
        _fail("invalid media")
    yield safe_name("game/" + safe_name(row.get("path"))), row


def _requirements(images, player, requested):
    if not isinstance(requested, (tuple, list, set)) or not all(
            isinstance(item, str) for item in requested):
        _fail("requires must be a collection of capability names")
    result = REQUIRED.union(requested)
    if player:
        result.add(PLAYER)
    if images.get("media") is not None:
        result.add("device:board.media_drive")
    for _, row in _segments(images):
        audio = row.get("extra_audio_ids", [])
        if not isinstance(audio, list):
            _fail("invalid extra_audio_ids")
        devices = [row[k] for k in ("cpu_id", "target_id", "paired_audio_id") if k in row]
        for device in devices + audio:
            if not isinstance(device, str) or not device:
                _fail("invalid image device")
            result.add("device:" + device)
    return result


def _check_requirements(manifest, images, summary, player):
    supported = REQUIRED.union("device:" + name for name in summary["supported_instance_ids"])
    if player:
        supported.add(PLAYER)
    needed = _requirements(images, player, manifest["requires"])
    missing = sorted(needed - supported)
    if missing:
        _fail("unsupported cartridge requirements: " + ", ".join(missing))


def _load_guest(executable, board, images):
    """Use the C API's actual image loader through reset. No guest dispatch."""
    override = os.environ.get("BOOTHUSH_BOARD_LIBRARY")
    filename = "boothush_board.dll" if os.name == "nt" else "libboothush_board.so"
    folder = executable.parent
    choices = [Path(override)] if override else [folder / filename, folder.parent / "lib" / filename]
    library = next((p for p in choices if p.is_file()), None)
    if library is None:
        raise FileNotFoundError(f"missing {filename} for {executable}, set BOOTHUSH_BOARD_LIBRARY")
    lib = ctypes.CDLL(str(library.resolve()))
    if lib.bh_board_api_version() != 1:
        _fail("BootHush board API v1 required")
    handle = ctypes.c_void_p()
    error = ctypes.create_string_buffer(2048)
    lib.bh_board_open.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.POINTER(ctypes.c_void_p),
                                  ctypes.c_char_p, ctypes.c_size_t]
    lib.bh_board_close.argtypes = [ctypes.c_void_p]
    lib.bh_board_close.restype = None
    status = lib.bh_board_open(str(board).encode("utf-8"), str(images).encode("utf-8"),
                               ctypes.byref(handle), error, len(error))
    if handle:
        lib.bh_board_close(handle)
    if status:
        _fail("BootHush guest load failed: " + error.value.decode("utf-8", "replace"))


@dataclass(frozen=True)
class Cartridge:
    """Temporary files for a native host. Keep the context open for the session."""
    root: Path
    board: Path
    images: Path
    manifest: dict
    sha256: str
    lock_sha256: str


def _verify_files(root):
    doc = _document(root / MANIFEST, FORMAT)
    _metadata(doc)
    hashes = doc["sha256"]
    files = {p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file()}
    if (MANIFEST in hashes or set(hashes) != files - {MANIFEST}
            or not {MACHINE, BASE, LOCK, IMAGES}.issubset(hashes)):
        _fail("missing or undeclared cartridge members")
    for name, expected in hashes.items():
        if not isinstance(expected, str) or not HASH.fullmatch(expected) or _sha(root / name) != expected:
            _fail(f"cartridge hash mismatch: {name}")
    # Establish exact schemas and all nested paths before invoking a native parser.
    machine = _document(root / MACHINE, MACHINE_SCHEMA)
    base = _document(root / BASE, LOCK_SCHEMA)
    lock = _document(root / LOCK, LOCK_SCHEMA)
    images = _document(root / IMAGES, IMAGE_SCHEMA)
    if machine.get("base") != "base.lock.json" or not machine.get("base_sha256"):
        _fail("machine must pin the enclosed base.lock.json")
    if "console" in machine and machine["console"] != doc.get("console"):
        _fail("machine and cartridge console identities differ")
    if base.get("lock_sha256") != machine["base_sha256"]:
        _fail("base lock hash mismatch")
    if not lock.get("lock_sha256") or images.get("board_lock_sha256") != lock["lock_sha256"]:
        _fail("image board_lock_sha256 mismatch")
    names = {MACHINE, BASE, LOCK, IMAGES}
    for name, row in (*_segments(images), *_media(images)):
        if name not in hashes or row.get("sha256") != hashes[name]:
            _fail(f"missing guest image or hash mismatch: {name}")
        names.add(name)
    for name in set(hashes) - names:
        _extra(name, doc.get("console"))
        if name == "controls.json" or name.startswith("tests/"):
            _document(root / name)
    return doc, machine, images, lock


def _source(directory, relative):
    # Input image paths must also be portable. Do not follow links to files
    # outside the staging root on the developer's machine.
    source = directory / relative
    try:
        source.resolve(strict=True).relative_to(directory.resolve(strict=True))
    except ValueError as exc:
        raise ValueError(f"guest image escapes its staging directory: {relative}") from exc
    return _regular(source)


class CartridgeSDK:
    """Cartridge methods of boothush.BootHush, sharing that instance's runtime."""

    def pack_cartridge(self, destination, machine, images, *, game_id, title, version, build,
                       channel="dev", console=None, extras=None, requires=(), base=None,
                       expected_lock_sha256=None, private_media=False):
        """Package trusted local build inputs. Verify before publishing a fresh file."""
        destination = Path(destination).absolute()
        if type(private_media) is not bool:
            _fail("private_media must be a boolean")
        if private_media and any((p / ".git").exists() for p in destination.resolve().parents):
            _fail("choose a private media output outside all Git repositories")
        if destination.suffix.lower() != ".bhc":
            _fail("expected a .bhc destination")
        if destination.exists() or destination.is_symlink():
            raise FileExistsError(destination)
        machine, images = Path(machine).absolute(), Path(images).absolute()
        design = _document(_regular(machine), MACHINE_SCHEMA)
        program = _document(_regular(images), IMAGE_SCHEMA)
        if not isinstance(design.get("base"), str) or not design["base"]:
            _fail("machine requires a base file")
        # Local .bhm inputs are trusted developer files. A Workshop download
        # can use an explicit local inventory instead of following its base.
        origin = Path(base) if base is not None else machine.parent / design["base"]
        inventory = _document(_regular(origin), LOCK_SCHEMA)
        if not isinstance(inventory.get("lock_sha256"), str) or not HASH.fullmatch(inventory["lock_sha256"]):
            _fail("invalid reference inventory digest")
        if "console" in design:
            if console is not None and design["console"] != console:
                _fail("console identity conflicts with the machine")
            console = design["console"]
        design["base"] = "base.lock.json"
        design.setdefault("base_sha256", inventory["lock_sha256"])
        if design["base_sha256"] != inventory["lock_sha256"]:
            _fail("base_sha256 disagrees with inventory")
        with tempfile.TemporaryDirectory(prefix=".bhc-", dir=destination.parent) as scratch:
            stage = Path(scratch)
            (stage / "board").mkdir()
            (stage / BASE).write_bytes(_encode(inventory))
            (stage / MACHINE).write_bytes(_encode(design))
            resolved = self.resolve(stage / MACHINE, stage / LOCK)
            bound = resolved["lock_sha256"]
            if expected_lock_sha256 is not None and bound != expected_lock_sha256:
                _fail("resolved board changed from project pin")
            if bound != program.get("board_lock_sha256"):
                _fail("image board_lock_sha256 mismatch")
            lock = _document(stage / LOCK, LOCK_SCHEMA)
            player = bool(lock.get("guest_abi", {}).get("player_io"))
            needed = _requirements(program, player, requires)
            entries = {BASE: stage / BASE, MACHINE: stage / MACHINE,
                       LOCK: _encode(lock), IMAGES: _encode(program)}
            for name, row in (*_segments(program), *_media(program)):
                entries[name] = _source(images.parent, row["path"])
            for name, path in (extras or {}).items():
                _extra(name, console)
                if name in entries:
                    _fail(f"duplicate extra: {name}")
                entries[name] = _regular(Path(path))
            manifest = dict(schema_version=FORMAT, game_id=game_id, title=title, version=version,
                            build=build, channel=channel, requires=sorted(needed), **PATHS,
                            sha256={k: _sha(v) for k, v in entries.items()})
            if console is not None:
                manifest["console"] = console
            if private_media:
                manifest["private_media"] = True
            _metadata(manifest)
            entries[MANIFEST] = _encode(manifest)
            temp = stage / "build.bhc"
            write_archive(temp, entries)
            info = self.verify_cartridge(temp, scratch_parent=stage if private_media else None)
            # Both operations publish atomically and refuse to replace a file.
            # POSIX rename replaces existing files, unlike Windows rename.
            if os.name == "nt":
                os.rename(temp, destination)
            else:
                os.link(temp, destination)
            return info

    @contextmanager
    def open_cartridge(self, path, *, check_design=False, scratch_parent=None):
        """Validate and expose a private, short-lived copy. Launch from the lock."""
        path = Path(path).absolute()
        with tempfile.TemporaryDirectory(prefix="BootHush-", dir=scratch_parent) as scratch:
            root = Path(scratch)
            extract_archive(path, root)
            manifest, design, program, lock = _verify_files(root)
            board, images = root / LOCK, root / IMAGES
            result = self.validate(board)
            digest = result["lock_sha256"]
            if digest != lock["lock_sha256"]:
                _fail("resolved board hash mismatch")
            player = bool(lock.get("guest_abi", {}).get("player_io"))
            _check_requirements(manifest, program, result["summary"], player)
            if check_design:
                if self.catalog(root / BASE)["lock_sha256"] != design["base_sha256"]:
                    _fail("reference inventory hash mismatch")
                proposed = self.validate(root / MACHINE)
                if proposed["lock_sha256"] != digest:
                    _fail("editable machine differs from the resolved board")
                if bool(proposed["summary"].get("player_io")) != player:
                    _fail("player port differs from the resolved board")
            _load_guest(self.executable, board, images)
            yield Cartridge(root, board, images, manifest, _sha(path), digest)

    def verify_cartridge(self, path, *, scratch_parent=None):
        """Verify build inputs, archive, wiring and actual guest loading without stepping."""
        with self.open_cartridge(path, check_design=True, scratch_parent=scratch_parent) as cart:
            return dict(sha256=cart.sha256, lock_sha256=cart.lock_sha256, manifest=cart.manifest)

    def run_cartridge(self, path, **options):
        """Run a trusted cartridge headlessly with the same bounds/options as run()."""
        with self.open_cartridge(path) as cart:
            return self.run(cart.board, cart.images, **options)

    def play_cartridge(self, path, *, ticks=2**63-1, timeout_ms=3600000, gamepad=False, save_file=None):
        """Explicit opt-in to the native player. Only available on supporting hosts."""
        if type(ticks) is not int or not 0 < ticks < 2**63:
            _fail("invalid play tick limit")
        if type(timeout_ms) is not int or not 1 <= timeout_ms <= 3600000:
            _fail("invalid play timeout")
        with self.open_cartridge(path) as cart:
            args = ["--machine", "custom", "--board", cart.board, "--images", cart.images,
                    "--ticks", ticks, "--timeout-ms", timeout_ms, "--play-window"]
            if gamepad:
                args.append("--gamepad")
            if save_file is not None:
                args.extend(("--save-file", Path(save_file).absolute()))
            return self._call(*args, timeout=timeout_ms / 1000 + 30)


def main():
    if __package__:
        from .boothush import BootHush, BoardError
    else:
        from boothush import BootHush, BoardError
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--boothush", default=os.environ.get("BOOTHUSH_EXE"), type=Path,
                     help="path to the BootHush executable (or set BOOTHUSH_EXE)")
    commands = cli.add_subparsers(dest="command", required=True)
    pack = commands.add_parser("pack", help="build and verify a new cartridge")
    pack.add_argument("output", type=Path)
    for arg in ("machine", "images", "game"):
        pack.add_argument("--" + arg, type=Path, required=True)
    pack.add_argument("--build", type=int, required=True)
    pack.add_argument("--channel", choices=("dev", "release"), default="dev")
    pack.add_argument("--base", type=Path)
    pack.add_argument("--console", type=Path, help="JSON file with id and name")
    pack.add_argument("--expect-lock", help="expected canonical board digest")
    pack.add_argument("--extra", action="append", default=[], metavar="MEMBER=FILE")
    pack.add_argument("--require", action="append", default=[])
    verify = commands.add_parser("verify", help="check a closed file through guest reset")
    run = commands.add_parser("run", help="bounded headless execution")
    play = commands.add_parser("play", help="open the interactive player explicitly")
    for parser in (verify, run, play):
        parser.add_argument("path", type=Path)
    run.add_argument("--ticks", type=int, required=True)
    run.add_argument("--timeout-ms", type=int, default=10000)
    run.add_argument("--until-us", type=int)
    run.add_argument("--input", type=Path)
    run.add_argument("--evidence", type=Path)
    run.add_argument("--video-fps", type=int)
    run.add_argument("--strict-full", action="store_true")
    run.add_argument("--inspect-bank", action="append", default=[], metavar="BANK:OFFSET:LENGTH")
    play.add_argument("--gamepad", action="store_true")
    for parser in (run, play):
        parser.add_argument("--save-file", type=Path, help="keep the game's declared save memory here")
    play.add_argument("--timeout-ms", type=int, default=3600000)
    args = cli.parse_args()
    if not args.boothush:
        cli.error("provide --boothush or BOOTHUSH_EXE")
    try:
        bh = BootHush(args.boothush)
        if args.command == "pack":
            game = _document(args.game)
            extras = {}
            for item in args.extra:
                member, sep, source = item.partition("=")
                if not sep or not source or member in extras:
                    _fail("expected a unique --extra MEMBER=FILE")
                extras[member] = Path(source)
            report = bh.pack_cartridge(
                args.output, args.machine, args.images, game_id=game.get("game_id"),
                title=game.get("title"), version=game.get("version"), build=args.build,
                channel=args.channel, base=args.base, expected_lock_sha256=args.expect_lock,
                console=_document(args.console) if args.console else None,
                extras=extras, requires=args.require)
        elif args.command == "verify":
            report = bh.verify_cartridge(args.path)
        elif args.command == "run":
            inspections = []
            for value in args.inspect_bank:
                bank, offset, length = value.rsplit(":", 2)
                inspections.append((bank, int(offset, 0), int(length, 0)))
            report = bh.run_cartridge(args.path, ticks=args.ticks, timeout_ms=args.timeout_ms,
                                      until_us=args.until_us, replay=args.input,
                                      evidence=args.evidence, video_fps=args.video_fps,
                                      strict_full=args.strict_full, inspect=inspections,
                                      save_file=args.save_file)
        else:
            report = bh.play_cartridge(args.path, timeout_ms=args.timeout_ms, gamepad=args.gamepad,
                                       save_file=args.save_file)
    except (BoardError, ValueError, OSError, subprocess.TimeoutExpired) as error:
        print(json.dumps(dict(status="error", error=str(error))), file=sys.stderr)
        return 2
    print(json.dumps(report, sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
