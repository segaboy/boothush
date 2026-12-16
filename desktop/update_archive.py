"""Extract verified portable releases into a new, private staging directory."""
import io
from pathlib import Path
import re
import stat
import struct
import zipfile
import zlib

from sdk import _bhc_archive as container

_MAX_FILES = 8192
_MAX_DOWNLOAD = 256 * 1024**2
_MAX_FILE = 128 * 1024**2
_MAX_TOTAL = 512 * 1024**2
_MARKER = b"boothush.portable.v1\n"
_TARGETS = {
    "windows-x64": ("BootHush.exe", "App/bin/boothush.exe", "App/bin/boothush_board.dll",
                    "App/python/python.exe", "App/python/pythonw.exe"),
    "linux-x86_64": ("BootHush", "App/bin/boothush", "App/lib/libboothush_board.so"),
}


class _Layout:
    def __init__(self, stage, platform):
        self.stage = stage
        self.platform = platform
        self.launcher = _TARGETS[platform][0]
        self.paths = {}
        self.members = set()
        self.total = 0

    def write(self, name, size, directory, stream):
        """Apply the same name, type and size rules to both archive formats."""
        self.total += size
        if (len(self.members) >= _MAX_FILES or not 0 <= size <= _MAX_FILE
                or self.total > _MAX_TOTAL or (directory and size)):
            raise ValueError("Update exceeds package limits.")
        if directory:
            name = name.removesuffix("/")
        if not re.fullmatch(r"[A-Za-z0-9_+./-]+", name):
            raise ValueError("Invalid update path.")
        parts = container.safe_name(name).split("/")
        if (parts[0] != "BootHush" or not (
                (directory and name in ("BootHush", "BootHush/Builds", "BootHush/Projects"))
                or (not directory and name == "BootHush/" + self.launcher)
                or (len(parts) > 1 and parts[1] == "App" and (len(parts) > 2 or directory)))):
            raise ValueError("Unexpected files outside the application folder.")
        if name in self.members:
            raise ValueError("Duplicate update member.")
        self.members.add(name)
        for end in range(1, len(parts) + 1):
            prefix = "/".join(parts[:end])
            entry = (prefix, directory or end < len(parts))
            if self.paths.setdefault(prefix.lower(), entry) != entry:
                raise ValueError("Conflicting update paths.")
        path = self.stage / name
        if directory:
            path.mkdir(parents=True, exist_ok=True)
            return
        if name == "BootHush/App/BootHush.portable" and size != len(_MARKER):
            raise ValueError("Invalid portable marker.")
        if name == "BootHush/App/update.json" and size > 65536:
            raise ValueError("Update metadata too large.")
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open("xb") as out:
            while size:
                block = stream.read(min(size, 1024**2))
                if not block:
                    raise ValueError("Truncated update.")
                out.write(block)
                size -= len(block)
        if self.platform == "linux-x86_64" and name in ("BootHush/BootHush", "BootHush/App/bin/boothush"):
            path.chmod(0o755)

    def finish(self):
        root = self.stage / "BootHush"
        required = (*_TARGETS[self.platform], "App/BootHush.portable", "App/update.json",
                    "App/desktop/app.py", "App/desktop/update.py")
        for name in required:
            path = root / name
            if "BootHush/" + name not in self.members or not path.is_file() or not path.stat().st_size:
                raise ValueError(f"Missing update component {name}.")
        if (root / "App/BootHush.portable").read_bytes() != _MARKER:
            raise ValueError("Unsupported portable release.")
        return root


def _zip(path, layout):
    # Reuse the SDK's bounded central directory reader and local header checks.
    with container._Reader(io.FileIO(path, "rb")) as stream, zipfile.ZipFile(stream) as archive:
        entries = archive.infolist()
        if len(entries) > _MAX_FILES:
            raise ValueError("Too many update files.")
        boundary = archive.start_dir
        for item in sorted(entries, key=lambda i: i.header_offset, reverse=True):
            if item.is_dir():
                if (item.orig_filename != item.filename or item.flag_bits & ~0x800
                        or item.external_attr & 0x408 or item.file_size or item.compress_size
                        or stat.S_IFMT(item.external_attr >> 16) not in (0, stat.S_IFDIR)):
                    raise ValueError("Unexpected ZIP directory entry.")
            else:
                container._check_header(stream, item, boundary)
            boundary = item.header_offset
        if boundary:
            raise ValueError("Unexpected data preceding ZIP.")
        for item in entries:
            with archive.open(item) as source:
                layout.write(item.filename, item.file_size, item.is_dir(), source)
                if source.read(1):
                    raise ValueError("Invalid ZIP member length.")


def _tar(path, layout):
    # The Linux packager writes short ASCII names. Read one header at a time
    # and reject links, devices, sparse files and unbounded extension records.
    import gzip
    import tarfile
    with gzip.open(path, "rb") as source:
        while True:
            header = source.read(512)
            if header == bytes(512):
                tail = source.read(10241)
                if len(tail) < 512 or len(tail) % 512 or any(tail):
                    raise ValueError("Invalid update archive trailer.")
                return
            try:
                item = tarfile.TarInfo.frombuf(header, "ascii", "strict")
            except tarfile.TarError as exc:
                raise ValueError("Invalid update archive header.") from exc
            if item.type not in (tarfile.REGTYPE, tarfile.AREGTYPE, tarfile.DIRTYPE) or item.linkname:
                raise ValueError("Update archives may only contain files and directories.")
            layout.write(item.name, item.size, item.isdir(), source)
            padding = (-item.size) % 512
            if source.read(padding) != bytes(padding):
                raise ValueError("Invalid update archive padding.")


def extract_package(archive: Path, staging: Path, platform: str) -> Path:
    """Return staged BootHush. Caller discards the private staging tree on failure."""
    archive, staging = Path(archive), Path(staging)
    if platform not in _TARGETS:
        raise ValueError("Unsupported update platform.")
    status = staging.lstat()
    if (not stat.S_ISDIR(status.st_mode)
            or getattr(status, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT
            or any(staging.iterdir())):
        raise ValueError("A new, empty update staging directory is required.")
    if not 0 < container._regular_size(archive) <= _MAX_DOWNLOAD:
        raise ValueError("Unexpected update package size.")
    layout = _Layout(staging, platform)
    try:
        (_zip if platform == "windows-x64" else _tar)(archive, layout)
    except (zipfile.BadZipFile, zipfile.LargeZipFile, RuntimeError, NotImplementedError,
            OverflowError, EOFError, struct.error, zlib.error) as exc:
        raise ValueError("Invalid portable update archive.") from exc
    return layout.finish()
