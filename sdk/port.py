"""Prepare a private BootHush cartridge from trusted data and external media.

Port v1 copies bounded byte ranges into empty slots in precompiled guest
images. Recipes cannot specify host commands, callbacks or network operations.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import tempfile

if __package__:
    from . import cartridge as cart
    from ._bhc_archive import _check_members, extract_archive, safe_name, write_archive
    from .boothush import BoardError, BootHush
else:
    import cartridge as cart
    from _bhc_archive import _check_members, extract_archive, safe_name, write_archive
    from boothush import BoardError, BootHush


FORMAT = "boothush.port.v1"
MANIFEST = "port.json"
_IMAGE_LIMIT = 256 * 1024**2
_TOTAL_LIMIT = 512 * 1024**2
_CHUNK = 1024**2


def _fields(row, required, optional=()):
    if not isinstance(row, dict) or not set(required) <= row.keys() <= set(required).union(optional):
        raise ValueError("invalid port fields, expected " + ", ".join(sorted(required)))


def _number(n, label, minimum=0, maximum=2**32-1):
    if type(n) is not int or not minimum <= n <= maximum:
        raise ValueError(f"invalid {label}, expected {minimum}..{maximum}")


def _digest(value):
    if not isinstance(value, str) or not cart.HASH.fullmatch(value):
        raise ValueError("expected lowercase SHA-256 digest")
    return value


def _directory(path):
    status = path.lstat()
    if (not stat.S_ISDIR(status.st_mode)
            or getattr(status, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT):
        raise ValueError(f"expected an ordinary directory: {path}")
    return path


def _member(root, name):
    parts = safe_name(name).split("/")
    directory = root
    for part in parts[:-1]:
        if part.casefold() == ".git":
            raise ValueError("Git metadata is not a port input")
        directory = _directory(directory / part)
    path = cart._regular(directory / parts[-1])
    if path.stat().st_nlink > 1:
        raise ValueError("hard-linked port inputs are not supported")
    return path


def _outside_git(folder, project=None):
    """Check worktrees, .git files and bare repositories without invoking Git."""
    root = folder.resolve(strict=True)
    for current in (root, *root.parents):
        if current == project:
            raise ValueError("keep media and private builds outside the project folder")
        try:
            (current / ".git").lstat()
        except FileNotFoundError:
            if current.name.casefold() != ".git" and not (
                    (current / "HEAD").is_file() and (current / "objects").is_dir()
                    and (current / "refs").is_dir()):
                continue
        raise ValueError("choose a location outside all Git repositories")
    return _directory(root)


def _destination(path, suffix, project=None):
    path = Path(path).absolute()
    if path.suffix.lower() != suffix:
        raise ValueError(f"expected a new {suffix} file")
    safe_name(path.name)
    result = _outside_git(path.parent, project) / path.name
    if result.exists() or result.is_symlink():
        raise FileExistsError(result)
    return result


def _source(path):
    source = Path(path).absolute()
    if source.is_dir():
        if not (source / MANIFEST).is_file():
            raise ValueError("this folder needs a prepared port.json or a .bhp release")
        return _directory(source).resolve(), None
    cart._regular(source)
    if source.name == MANIFEST:
        return _directory(source.parent).resolve(), None
    if source.suffix.lower() == ".bhp":
        return None, source
    raise ValueError("choose a prepared project folder, port.json or .bhp")


def _spec(root):
    spec = cart._document(_member(root, MANIFEST), FORMAT)
    _fields(spec, {"schema_version", "title", "game_id", "version", "build",
                   "board_lock_sha256", "images", "media"}, {"extras", "channel"})
    cart._identifier(spec["game_id"], "game_id")
    cart._label(spec["title"], "title")
    if not isinstance(spec["version"], str) or not cart.VERSION.fullmatch(spec["version"]):
        raise ValueError("version must be major.minor.patch")
    _number(spec["build"], "build", 1, 2**63 - 1)
    if spec.get("channel", "dev") not in ("dev", "release"):
        raise ValueError("invalid port channel")
    _digest(spec["board_lock_sha256"])
    machine = cart._document(_member(root, cart.MACHINE), cart.MACHINE_SCHEMA)
    base = cart._document(_member(root, cart.BASE), cart.LOCK_SCHEMA)
    if (machine.get("base") != "base.lock.json"
            or _digest(machine.get("base_sha256")) != base.get("lock_sha256")):
        raise ValueError("machine must pin the enclosed base.lock.json")
    if "console" in machine:
        console = machine["console"]
        _fields(console, {"id", "name"})
        cart._identifier(console["id"], "console.id")
        cart._label(console["name"], "console.name")
    return spec, machine.get("console")


def _entries(root, spec, console):
    """An allowlist, never a recursive copy of a developer's checkout."""
    names = {MANIFEST, cart.MACHINE, cart.BASE}
    hashes = {}
    integer_fields = {"entry_pc", "offset", "min_bytes", "init_sp", "sh4_entry", "sh4_sp",
                      "poll_wait_cycles", "standby_cycles"}
    for name, row in cart._segments(spec):
        _fields(row, {"target_id", "sha256", "path"},
                integer_fields | {"cpu_id", "paired_audio_id", "extra_audio_ids", "auto_start", "data_only"})
        if not name.endswith(".bin"):
            raise ValueError("prebuilt guest images must use the .bin extension")
        for key in integer_fields.intersection(row):
            _number(row[key], key)
        for key in ("auto_start", "data_only"):
            if key in row and type(row[key]) is not bool:
                raise ValueError(f"invalid {key}")
        if hashes.setdefault(name, _digest(row["sha256"])) != row["sha256"]:
            raise ValueError(f"conflicting template hashes for {name}")
    cart._requirements(spec, False, ())
    extras = spec.get("extras", {})
    if not isinstance(extras, dict) or len(extras) > 4096:
        raise ValueError("expected a bounded extras hash table")
    for name, expected in extras.items():
        cart._extra(name, console)
        if not (name == "controls.json" or name in cart.CONSOLE_ART or name in cart.GAME_ART
                or name.startswith("licenses/") and name.endswith((".txt", ".md"))):
            raise ValueError(f"unsupported port extra: {name}")
        hashes[name] = _digest(expected)

    entries = {name: _member(root, name) for name in names.union(hashes)}
    _check_members((name, path.stat().st_size) for name, path in entries.items())
    sizes = {name[5:]: path.stat().st_size for name, path in entries.items() if name.startswith("game/")}
    if sum(sizes.values()) > _TOTAL_LIMIT or any(not 1 <= n <= _IMAGE_LIMIT for n in sizes.values()):
        raise ValueError("invalid guest template sizes")
    for name, expected in hashes.items():
        if cart._sha(entries[name]) != expected:
            raise ValueError(f"port file hash mismatch: {name}")
    if "controls.json" in entries:
        cart._document(entries["controls.json"])
    _validate_media(spec["media"], sizes, entries)
    return entries


def _chunks(stream, length):
    while length:
        chunk = stream.read(min(length, _CHUNK))
        if not chunk:
            raise ValueError("unexpected end of input")
        length -= len(chunk)
        yield chunk


def _validate_media(revisions, sizes, entries):
    if not isinstance(revisions, list) or not 1 <= len(revisions) <= 32:
        raise ValueError("expected 1 to 32 supported media revisions")
    known = set()
    spans = set()
    for media in revisions:
        _fields(media, {"label", "size", "sha256", "imports"})
        cart._label(media["label"], "media label")
        _number(media["size"], "media size", 1, 64 * 1024**3)
        digest = _digest(media["sha256"])
        if digest in known:
            raise ValueError("duplicate media revision")
        known.add(digest)
        imports = media["imports"]
        if not isinstance(imports, list) or not 1 <= len(imports) <= 1024:
            raise ValueError("expected 1 to 1024 byte ranges per revision")
        targets = []
        for row in imports:
            _fields(row, {"image", "source_offset", "target_offset", "length"})
            image = safe_name(row["image"])
            if image not in sizes:
                raise ValueError("media import must target a declared guest image")
            length = row["length"]
            _number(length, "import length", 1, _IMAGE_LIMIT)
            _number(row["source_offset"], "source offset", 0, media["size"] - length)
            _number(row["target_offset"], "target offset", 0, sizes[image] - length)
            targets.append((image, row["target_offset"], length))
        previous, end = None, 0
        for image, offset, length in sorted(targets):
            if previous == image and offset < end:
                raise ValueError("overlapping target ranges")
            previous, end = image, offset + length
        spans.update(targets)

    if sum(span[2] for span in spans) > _TOTAL_LIMIT:
        raise ValueError("too much declared import data")
    for image, offset, length in spans:
        with entries["game/" + image].open("rb") as template:
            template.seek(offset)
            if any(chunk.strip(b"\0") for chunk in _chunks(template, length)):
                raise ValueError("private media slots must be zero-filled in the public template")
    original_sizes = {m["size"] for m in revisions}
    for path in entries.values():
        if path.stat().st_size in original_sizes and cart._sha(path) in known:
            raise ValueError("a public input contains a complete supported media file")


def _read(root, *, closed=False):
    spec, console = _spec(root)
    entries = _entries(root, spec, console)
    if closed and {p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file()} != entries.keys():
        raise ValueError("undeclared port members")
    return spec, entries


def inspect_port(source):
    """Validate a prepared project or .bhp and return its data-only port.json."""
    project, archive = _source(source)
    if project is not None:
        return _read(project)[0]
    temp = _outside_git(Path(tempfile.gettempdir()))
    with tempfile.TemporaryDirectory(prefix="BootHush-port-", dir=temp) as stage:
        root = Path(stage)
        extract_archive(archive, root)
        return _read(root, closed=True)[0]


def pack_port(folder, destination):
    """Package only the public inputs declared by port.json. Never opens media."""
    project, archive = _source(folder)
    if archive is not None:
        raise ValueError("expected a prepared project folder")
    destination = _destination(destination, ".bhp")
    spec, entries = _read(project)
    with tempfile.TemporaryDirectory(prefix=".bhp-", dir=destination.parent) as tmp:
        output = Path(tmp) / "public.bhp"
        write_archive(output, entries)
        # Verify a closed snapshot before publication.
        fresh = Path(tmp) / "verify"
        fresh.mkdir()
        extract_archive(output, fresh)
        if _read(fresh, closed=True)[0] != spec:
            raise ValueError("port changed during assembly")
        if os.name == "nt":
            os.rename(output, destination)
        else:
            os.link(output, destination)
    return spec


def _import_media(root, spec, media):
    """Read from a single open input. Only bounded ranges enter the staged game."""
    with media.open("rb") as original:
        before = os.fstat(original.fileno())
        choices = {item["sha256"]: item for item in spec["media"] if item["size"] == before.st_size}
        if not choices:
            raise ValueError("original media size does not match any supported revision")
        digest = hashlib.sha256()
        for chunk in _chunks(original, before.st_size):
            digest.update(chunk)
        selected = choices.get(digest.hexdigest())
        if selected is None:
            raise ValueError("original media SHA-256 does not match a supported revision")
        for row in selected["imports"]:
            original.seek(row["source_offset"])
            with (root / "game" / row["image"]).open("r+b") as output:
                output.seek(row["target_offset"])
                for chunk in _chunks(original, row["length"]):
                    output.write(chunk)
        after = os.fstat(original.fileno())
        if before.st_size != after.st_size or before.st_mtime_ns != after.st_mtime_ns:
            raise ValueError("original media changed during import")


def build_port(bh, source, media, destination):
    """Build a verified, private .bhc. All writes stay outside the source and Git."""
    project, archive = _source(source)
    destination = _destination(destination, ".bhc", project)
    media = cart._regular(Path(media).absolute())
    _outside_git(media.parent, project)
    if media.stat().st_nlink > 1 or (archive and media.samefile(archive)):
        raise ValueError("select an independent original media file")
    with tempfile.TemporaryDirectory(prefix="BootHush-port-", dir=destination.parent) as tmp:
        root = Path(tmp)
        if archive:
            extract_archive(archive, root)
        else:
            _, entries = _read(project)
            for name, path in entries.items():
                output = root / name
                output.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(path, output)
        spec, entries = _read(root, closed=True)
        machine = root / cart.MACHINE
        if bh.validate(machine)["lock_sha256"] != spec["board_lock_sha256"]:
            raise ValueError("resolved board differs from port pin")
        _import_media(root, spec, media)
        segments = []
        for row in spec["images"]:
            item = dict(row)
            del item["sha256"]  # Rebind to the locally assembled bytes.
            item["path"] = root / "game" / row["path"]
            segments.append(item)
        bh.write_images(root / cart.IMAGES, machine, segments)
        return bh.pack_cartridge(
            destination, machine, root / cart.IMAGES, game_id=spec["game_id"],
            title=spec["title"], version=spec["version"], build=spec["build"],
            channel=spec.get("channel", "dev"), expected_lock_sha256=spec["board_lock_sha256"],
            base=root / cart.BASE, private_media=True,
            extras={name: entries[name] for name in spec.get("extras", {})})


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    commands = cli.add_subparsers(dest="command", required=True)
    commands.add_parser("inspect").add_argument("source")
    pack = commands.add_parser("pack")
    pack.add_argument("folder")
    pack.add_argument("destination")
    build = commands.add_parser("build")
    build.add_argument("source")
    build.add_argument("media")
    build.add_argument("destination")
    build.add_argument("--boothush", default=os.environ.get("BOOTHUSH_EXE"))
    args = cli.parse_args()
    try:
        if args.command == "inspect":
            result = inspect_port(args.source)
        elif args.command == "pack":
            result = pack_port(args.folder, args.destination)
        else:
            if not args.boothush:
                cli.error("provide --boothush or BOOTHUSH_EXE")
            result = build_port(BootHush(args.boothush), args.source, args.media, args.destination)
    except (BoardError, OSError, ValueError, subprocess.TimeoutExpired) as exc:
        print(json.dumps(dict(status="error", error=str(exc))), file=sys.stderr)
        return 2
    print(json.dumps(result, sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
