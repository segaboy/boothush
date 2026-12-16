"""Read a BootHush project's identity and verify its local layout without running it."""
import argparse
import json
import os
from pathlib import Path
import re
import stat
import sys

if __package__:
    from . import cartridge as cart
    from ._bhc_archive import safe_name
else:
    import cartridge as cart
    from _bhc_archive import safe_name


FORMAT = "boothush.project.v1"
LOCK_FORMAT = "boothush.project-lock.v1"
MAX_BYTES = 64 * 1024


def _document(data, name, schema):
    if not isinstance(data, bytes) or len(data) > MAX_BYTES:
        raise ValueError(f"{name} must contain at most 64 KiB of UTF-8 JSON")
    try:
        doc = json.loads(data.decode("utf-8"), object_pairs_hook=cart._unique)
        cart._encode(doc)  # Reject non-finite numbers and unpaired surrogates, including in extensions.
    except (ValueError, RecursionError):
        raise ValueError(f"Invalid UTF-8 JSON or duplicate key in {name}") from None
    if not isinstance(doc, dict) or doc.get("schema_version") != schema:
        raise ValueError(f"Expected {schema} in {name}")
    return doc


def _reference(value, field):
    try:
        parts = safe_name(value).split("/")
    except ValueError:
        raise ValueError(f"Expected a portable project-relative path in {field}") from None
    if any(p.casefold() == ".git" or re.fullmatch(r"git~[0-9]+", p, re.I) for p in parts):
        raise ValueError(f"Git metadata cannot be used as {field}")


def parse_marker(data: bytes) -> dict:
    """Validate game.json in memory. Discovery needs no checkout or other file."""
    doc = _document(data, "game.json", FORMAT)
    cart._identifier(doc.get("game_id"), "game_id")
    cart._label(doc.get("title"), "title")
    if not isinstance(doc.get("version"), str) or not cart.VERSION.fullmatch(doc["version"]):
        raise ValueError("version must be major.minor.patch")
    if type(doc.get("requires_original_media")) is not bool:
        raise ValueError("requires_original_media must be a boolean")
    machine = doc.get("machine")
    if not isinstance(machine, dict) or machine.get("kind") not in ("bhm", "generator", "inventory"):
        raise ValueError("Expected machine.kind to be bhm, generator or inventory")
    _reference(machine.get("path"), "machine.path")
    if machine["kind"] == "bhm" and not machine["path"].endswith(".bhm"):
        raise ValueError("Expected a .bhm path for this machine")
    _reference(doc.get("build"), "build")
    return doc


def _member(root, name):
    """Require exact spelling even on Windows and never traverse a linked component."""
    path = root
    for part in name.split("/"):
        status = path.lstat()
        if (not stat.S_ISDIR(status.st_mode)
                or getattr(status, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT):
            raise ValueError(f"Expected an ordinary directory for {name}")
        with os.scandir(path) as entries:
            matches = [entry.name for entry in entries if entry.name.casefold() == part.casefold()]
        if matches != [part]:
            raise ValueError(f"Missing or ambiguous project file. Check spelling and case of {name}")
        path = path / part
    if cart._regular(path).stat().st_nlink != 1:
        raise ValueError(f"Hard-linked project file {name}")
    return path


def _read(root, name):
    with _member(root, name).open("rb") as stream:
        return stream.read(MAX_BYTES + 1)


def check(root: Path) -> dict:
    """Verify the v1 checkout contract. Machine and build references are data only."""
    root = Path(root)
    try:
        doc = parse_marker(_read(root, "game.json"))
        lock = _document(_read(root, "project.lock.json"), "project.lock.json", LOCK_FORMAT)
        if lock.get("game_id") != doc["game_id"]:
            raise ValueError("project.lock.json and game.json must have the same game_id")
        revision = lock.get("minimum_boothush_revision", "")
        if revision is not None and not (isinstance(revision, str) and re.fullmatch("[0-9a-f]{40}", revision)):
            raise ValueError("minimum_boothush_revision must be a full lowercase commit ID or null")
        for name in ("README.md", "AGENTS.md", ".gitignore", doc["machine"]["path"], doc["build"]):
            _member(root, name)
    except OSError as exc:
        raise ValueError(f"Cannot read the project. {exc}") from exc
    return doc


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=["check"])
    parser.add_argument("project", type=Path)
    args = parser.parse_args()
    try:
        doc = check(args.project)
    except ValueError as exc:
        print(str(exc), file=sys.stderr)
        return 1
    print(json.dumps(dict(status="ok", game_id=doc["game_id"], title=doc["title"], version=doc["version"])))
    return 0


if __name__ == "__main__":
    sys.exit(main())
