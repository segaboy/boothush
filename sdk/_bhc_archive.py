"""BootHush cartridge container. Only regular files in a private scratch area."""

import io
from pathlib import Path
import re
import stat
import struct
from typing import Union
import unicodedata
import zipfile
import zlib


MAX_MEMBERS = 4096
MAX_MEMBER_SIZE = 4 * 1024**3
MAX_TOTAL_SIZE = 8 * 1024**3
MAX_DIRECTORY_SIZE = 8 * 1024**2
_CHUNK = 1024**2
_DEVICE = re.compile(r"(?:CON|PRN|AUX|NUL|CONIN\$|CONOUT\$|(?:COM|LPT)[0-9\u00b9\u00b2\u00b3])", re.I)
_FORBIDDEN = re.compile(r'[\x00-\x1f\x7f-\x9f\\:*?"<>|]')


def safe_name(name: str) -> str:
    """Accept portable NFC paths verbatim. Never silently clean a reference."""
    if (not isinstance(name, str) or not name or len(name.encode("utf-8")) > 240
            or name.count("/") >= 32 or _FORBIDDEN.search(name)
            or unicodedata.normalize("NFC", name) != name):
        raise ValueError(f"invalid cartridge path: {name!r}")
    for part in name.split("/"):
        # Windows treats device basenames specially even with a file extension.
        if not part or part.endswith((" ", ".")) or _DEVICE.fullmatch(part.partition(".")[0].rstrip()):
            raise ValueError(f"invalid cartridge path: {name!r}")
    return name


def _check_members(members):
    """Check both files and implied directory prefixes on case-sensitive hosts."""
    paths = {}
    total = 0
    count = 0
    for count, (name, size) in enumerate(members, 1):
        total += size
        if (count > MAX_MEMBERS or not 0 <= size <= MAX_MEMBER_SIZE
                or total > MAX_TOTAL_SIZE):
            raise ValueError("cartridge exceeds member count or size limit")
        parts = safe_name(name).split("/")
        for end in range(1, len(parts) + 1):
            prefix = "/".join(parts[:end])
            key = prefix.casefold().upper()
            directory = end < len(parts)
            if key in paths and (not directory or paths[key] != (prefix, True)):
                raise ValueError(f"duplicate or conflicting cartridge path: {prefix!r}")
            paths[key] = (prefix, directory)
    if not count:
        raise ValueError("empty cartridge")


def _regular_size(path: Path) -> int:
    status = path.lstat()
    if (not stat.S_ISREG(status.st_mode)
            or getattr(status, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT):
        raise ValueError(f"expected a regular file: {path}")
    return status.st_size


def _copy(source, destination, size):
    while size:
        block = source.read(min(size, _CHUNK))
        if not block:
            raise ValueError("truncated cartridge data")
        size -= len(block)
        destination.write(block)
    if source.read(1):
        raise ValueError("cartridge data exceeds declared size")


def write_archive(destination: Path, entries: dict[str, Union[Path, bytes]]) -> None:
    """Write a reproducible stored ZIP, with the manifest first when present."""
    destination = Path(destination)
    sizes = {}
    for name, source in entries.items():
        if isinstance(source, bytes):
            sizes[name] = len(source)
        elif isinstance(source, Path):
            sizes[name] = _regular_size(source)
        else:
            raise ValueError("cartridge payload must be bytes or a Path")
    _check_members(sizes.items())

    stream = destination.open("xb")
    try:
        with stream, zipfile.ZipFile(stream, "w", allowZip64=True) as archive:
            for name in sorted(entries, key=lambda n: (n != "cartridge.json", n)):
                info = zipfile.ZipInfo(name, (2000, 1, 1, 0, 0, 0))
                info.create_system = 3
                info.external_attr = (stat.S_IFREG | 0o644) << 16
                info.compress_type = zipfile.ZIP_STORED
                info.file_size = sizes[name]
                source = entries[name]
                if isinstance(source, bytes):
                    archive.writestr(info, source)
                else:
                    with source.open("rb") as src, archive.open(info, "w") as dst:
                        _copy(src, dst, sizes[name])
    except BaseException:
        destination.unlink(missing_ok=True)
        raise


class _Reader(io.BufferedReader):
    # ZipFile reads the entire central directory before callers can check
    # infolist(). Bound that allocation as well as the streamed file reads.
    def read(self, size=-1):
        if size < 0:
            # Earlier Python versions call read() after seeking near EOF.
            data = super().read(MAX_DIRECTORY_SIZE + 1)
            if len(data) > MAX_DIRECTORY_SIZE:
                raise ValueError("cartridge ZIP directory too large")
            return data
        if size > MAX_DIRECTORY_SIZE:
            raise ValueError("cartridge ZIP directory too large")
        return super().read(size)


def _check_header(stream, info, boundary):
    if info.orig_filename != info.filename:
        raise ValueError("ambiguous ZIP member name")
    mode = stat.S_IFMT(info.external_attr >> 16)
    # DOS volume labels, directories and reparse points are not game files.
    if mode not in (0, stat.S_IFREG) or info.external_attr & 0x418:
        raise ValueError(f"non-regular ZIP member: {info.filename}")
    # Allow DEFLATE level bits, data descriptors and UTF-8. Reject encryption.
    if (info.flag_bits & ~0x80e or info.volume
            or info.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED)):
        raise ValueError(f"unsupported ZIP feature: {info.filename}")
    if info.compress_type == zipfile.ZIP_STORED and info.compress_size != info.file_size:
        raise ValueError(f"stored ZIP size mismatch: {info.filename}")

    # ZipFile trusts some central fields without comparing their local values.
    # Also check compressed data extents on Python versions lacking overlap checks.
    stream.seek(info.header_offset)
    sig, flags, method, crc, packed, size, name, extra = struct.unpack(
        "<4s2xHH4xIIIHH", stream.read(30))
    if (sig != b"PK\x03\x04" or flags != info.flag_bits or method != info.compress_type
            or stream.tell() + name + extra + info.compress_size > boundary):
        raise ValueError(f"inconsistent or overlapping ZIP entry: {info.filename}")
    if not flags & 8 and (crc != info.CRC or size not in (info.file_size, 0xffffffff)
                          or packed not in (info.compress_size, 0xffffffff)):
        raise ValueError(f"inconsistent ZIP entry metadata: {info.filename}")


def extract_archive(archive: Path, directory: Path) -> None:
    """Extract into an existing, empty private directory owned by the caller.

    Discard that directory on failure. No archive-supplied modes are applied.
    """
    directory = Path(directory)
    status = directory.lstat()
    if (not stat.S_ISDIR(status.st_mode)
            or getattr(status, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT
            or any(directory.iterdir())):
        raise ValueError("expected an empty, non-link directory")
    if _regular_size(Path(archive)) > MAX_TOTAL_SIZE + 64 * 1024**2:
        raise ValueError("cartridge ZIP exceeds size limit")
    try:
        with _Reader(io.FileIO(archive, "rb")) as stream, zipfile.ZipFile(stream) as source:
            members = source.infolist()
            _check_members((info.filename, info.file_size) for info in members)
            boundary = source.start_dir
            for info in sorted(members, key=lambda item: item.header_offset, reverse=True):
                _check_header(stream, info, boundary)
                boundary = info.header_offset
            if boundary != 0:
                raise ValueError("unexpected prefix before ZIP members")
            for info in members:
                target = directory / info.filename
                target.parent.mkdir(parents=True, exist_ok=True)
                with source.open(info) as src, target.open("xb") as dst:
                    _copy(src, dst, info.file_size)
    except (zipfile.BadZipFile, zipfile.LargeZipFile, NotImplementedError,
            OverflowError, struct.error, zlib.error) as error:
        raise ValueError(f"invalid cartridge ZIP: {error}") from error
