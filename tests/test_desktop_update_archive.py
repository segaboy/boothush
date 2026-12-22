"""Offline update extraction fixtures. No downloaded code runs in these tests."""
import io
import os
from pathlib import Path
import stat
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from desktop import update_archive as updates


def files(windows):
    names = (["BootHush.exe", "App/bin/boothush.exe", "App/bin/boothush_board.dll",
              "App/python/python.exe", "App/python/pythonw.exe"] if windows else
             ["BootHush", "App/bin/boothush", "App/lib/libboothush_board.so"])
    payload = {"BootHush/Projects/": None, "BootHush/Builds/": None,
               "BootHush/App/BootHush.portable": b"boothush.portable.v1\n",
               "BootHush/App/update.json": b"{}", "BootHush/App/desktop/app.py": b"# app",
               "BootHush/App/desktop/update.py": b"# update"}
    payload.update({"BootHush/" + name: b"fixture" for name in names})
    return payload


class ArchiveTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="BootHush update ")
        self.addCleanup(tmp.cleanup)
        self.base = Path(tmp.name)
        self.stage = self.base / "new"
        self.stage.mkdir()

    def archive(self, data, *, windows=True, extra=None):
        path = self.base / ("app.zip" if windows else "app.tar.gz")
        if windows:
            with zipfile.ZipFile(path, "w") as archive:
                for name, content in data.items():
                    # Preserve even invalid raw backslashes on Windows.
                    info = zipfile.ZipInfo(name)
                    info.filename = name
                    archive.writestr(info, content or b"", compress_type=(
                        zipfile.ZIP_DEFLATED if content is not None else zipfile.ZIP_STORED))
                if extra:
                    archive.writestr(extra, b"linked")
        else:
            with tarfile.open(path, "w:gz") as archive:
                for name, content in data.items():
                    entry = tarfile.TarInfo(name)
                    if content is None:
                        entry.type = tarfile.DIRTYPE
                    entry.size = len(content or b"")
                    entry.mode = 0o4777
                    archive.addfile(entry, io.BytesIO(content or b""))
                if extra:
                    archive.addfile(extra)
        return path

    def reject(self, data, *, windows=True, extra=None):
        package = self.archive(data, windows=windows, extra=extra)
        with tempfile.TemporaryDirectory(dir=self.base) as stage:
            with self.assertRaises((ValueError, OSError)):
                updates.extract_package(package, Path(stage), "windows-x64" if windows else "linux-x86_64")

    def test_windows_and_linux_layout_and_modes(self):
        for windows in (True, False):
            data = files(windows)
            package = self.archive(data, windows=windows)
            with tempfile.TemporaryDirectory(dir=self.base) as stage:
                root = updates.extract_package(package, Path(stage),
                                               "windows-x64" if windows else "linux-x86_64")
                self.assertEqual(root, Path(stage) / "BootHush")
                self.assertEqual((root / "App/update.json").read_bytes(), b"{}")
                for name in ("Projects", "Builds"):
                    self.assertEqual(list((root / name).iterdir()), [])
                if os.name == "posix" and not windows:
                    for name in ("BootHush", "App/bin/boothush"):
                        self.assertEqual(stat.S_IMODE((root / name).stat().st_mode), 0o755)
                    self.assertFalse((root / "App/update.json").stat().st_mode & 0o7111)

    def test_unsafe_paths_private_files_and_collisions(self):
        for windows in (True, False):
            for name in ("BootHush/App/../../../outside", "/BootHush/App/path", "BootHush/App/./oops",
                         "BootHush/App//empty", "BootHush/App/NUL.exe", "BootHush/App/folder.",
                         "BootHush/App/a.txt:stream", "BootHush/App/file\\other", "BootHush/App/a~1",
                         "BootHush/Projects/game.py", "BootHush/Builds/game.bhc", "other/App/bin",
                         "BootHush/App/Desktop/mixed", "BootHush/App/desktop/APP.py",
                         "BootHush/App/update.json/child", "BootHush/App/desktop"):
                with self.subTest(windows=windows, name=name):
                    self.reject({**files(windows), name: b"unsafe"}, windows=windows)
        self.assertFalse((self.base / "outside").exists())

    def test_reject_links_and_special_entries(self):
        for kind in (stat.S_IFLNK << 16, stat.S_IFIFO << 16, 0x400):
            info = zipfile.ZipInfo("BootHush/App/link")
            info.external_attr = kind
            self.reject(files(True), extra=info)
        for kind in (tarfile.SYMTYPE, tarfile.LNKTYPE, tarfile.FIFOTYPE, tarfile.CHRTYPE):
            info = tarfile.TarInfo("BootHush/App/link")
            info.type = kind
            info.linkname = "../Projects" if kind in (tarfile.SYMTYPE, tarfile.LNKTYPE) else ""
            self.reject(files(False), windows=False, extra=info)

    def test_missing_runtime_wrong_portable_version_or_foreign_archive(self):
        for windows in (True, False):
            data = files(windows)
            del data["BootHush/App/desktop/update.py"]
            self.reject(data, windows=windows)
            self.reject({**files(windows), "BootHush/App/BootHush.portable": b"boothush.portable.v2\n"},
                        windows=windows)
            self.reject(files(not windows), windows=windows)
            self.reject({**files(windows), "BootHush/App/update.json": b" " * 65537}, windows=windows)

    def test_limits_and_malformed_archives(self):
        for windows in (True, False):
            for key, value in (("_MAX_FILES", 3), ("_MAX_TOTAL", 25),
                               ("_MAX_DOWNLOAD", 32), ("_MAX_FILE", 4)):
                with self.subTest(windows=windows, limit=key), patch.object(updates, key, value):
                    self.reject(files(windows), windows=windows)
            path = self.archive(files(windows), windows=windows)
            path.write_bytes(path.read_bytes()[:-20])
            with self.assertRaises((ValueError, OSError)):
                updates.extract_package(path, self.stage, "windows-x64" if windows else "linux-x86_64")

    def test_staging_must_be_empty(self):
        marker = self.stage / "keep"
        marker.write_bytes(b"existing")
        package = self.archive(files(True))
        with self.assertRaises(ValueError):
            updates.extract_package(package, self.stage, "windows-x64")
        self.assertEqual(marker.read_bytes(), b"existing")
        self.assertEqual([p.name for p in self.stage.iterdir()], [marker.name])


if __name__ == "__main__":
    unittest.main()
