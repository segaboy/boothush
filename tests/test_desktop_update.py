"""Test both sides of the portable update hand-off with disposable files only."""
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from desktop import update, update_apply


class DesktopUpdateTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="BootHush update ")
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name).resolve()
        self.app = self.home / "App"
        self.local = dict(repo=update.REPO, platform=update.PLATFORM, schema=1,
                          run=2, attempt=1, revision="a"*40)
        self.next = dict(self.local, revision="b"*40, run=3)
        self.bundle(self.home, self.local)
        for name in ("Projects", "Builds"):
            (self.home / name).mkdir()
        self.game = self.home / "Projects/Space Game"
        (self.game / ".git").mkdir(parents=True)
        (self.game / "keep").write_bytes(b"project data")
        self.cart = self.home / "Builds/keep.bhc"
        self.cart.write_bytes(b"cartridge data")
        self.tag = "desktop-3.1-" + self.next["revision"]
        self.release = dict(tag_name=self.tag, draft=False, prerelease=True, assets=[
            dict(name=name, state="uploaded", size=6, digest="sha256:" + hashlib.sha256(b"tested").hexdigest(),
                 browser_download_url=f"https://github.com/{update.REPO}/releases/download/{self.tag}/{name}")
            for name in update.ASSETS.values()])

    def bundle(self, home, data):
        app = home / "App"
        (app / "desktop").mkdir(parents=True)
        (app / "python").mkdir()
        (app / "desktop/update_apply.py").write_bytes(b"fixture")
        (app / "BootHush.portable").write_bytes(b"boothush.portable.v1\n")
        (app / "update.json").write_text(json.dumps(data), encoding="utf-8")
        (home / update_apply.LAUNCHER).write_text(data["revision"], encoding="ascii")
        return home

    def download(self, url, path, limit):
        if url == update.FEED:
            path.write_bytes(json.dumps([self.release]).encode())
        else:
            self.assertTrue(url.endswith("/" + update.ASSETS[update.PLATFORM]))
            self.assertEqual(limit, 6)
            path.write_bytes(b"tested")

    def stage(self, data=None):
        with patch.object(update, "_download", side_effect=self.download), \
             patch.object(update, "extract_package",
                          side_effect=lambda _, path, platform: self.bundle(path / "BootHush", data or self.next)), \
             patch.object(update_apply, "check_launch") as check:
            work = update.prepare(self.app, lambda message: None)
            check.assert_called_once_with(work / "payload/BootHush")
            return work

    def check_home(self, expected):
        self.assertEqual(update.identity(self.app), expected)
        self.assertEqual((self.home / update_apply.LAUNCHER).read_text(), expected["revision"])
        self.assertEqual(self.cart.read_bytes(), b"cartridge data")
        self.assertTrue((self.game / ".git").is_dir())
        self.assertEqual((self.game / "keep").read_bytes(), b"project data")

    def test_latest_validated_pair_and_no_downgrade(self):
        data = [dict(self.release, draft=True), self.release, {"tag_name":"unrelated"}]
        self.assertEqual(update.latest(data, self.local)[0], self.next)
        self.assertIsNone(update.latest(data, self.next))
        self.assertIsNone(update.latest(data, dict(self.next, run=4)))
        for entry in [dict(self.release, draft=True), dict(self.release, assets=[]),
                      dict(self.release, prerelease=False), dict(self.release, tag_name="unknown")]:
            with self.assertRaises(ValueError):
                update.latest([entry], self.local)

    def test_bad_url_digest_or_size_is_refused_before_extraction(self):
        asset = next(item for item in self.release["assets"] if item["name"] == update.ASSETS[update.PLATFORM])
        for bad in ({"browser_download_url": "https://example.invalid/other"}, {"digest":None},
                    {"size": -1}, {"digest":"sha256:" + "0"*64}):
            with patch.dict(asset, bad), patch.object(update, "_download", side_effect=self.download), \
                 patch.object(update, "extract_package") as extract, self.assertRaises(ValueError):
                update.prepare(self.app, lambda _: None)
            extract.assert_not_called()
        self.assertFalse(list(self.home.glob(".bh-update-*")))
        self.check_home(self.local)

    def test_wrong_build_and_interrupted_download_preserve_live_version(self):
        with self.assertRaises(ValueError):
            self.stage(self.local)
        with patch.object(update, "_get", side_effect=OSError("offline")), self.assertRaises(RuntimeError):
            update.prepare(self.app, lambda _: None)
        self.assertFalse(list(self.home.glob(".bh-update-*")))
        self.check_home(self.local)

    def test_swap_restart_and_cleanup(self):
        work = self.stage()
        events = []
        with patch.object(update_apply, "check_launch") as check:
            update_apply.replace_app(work, lambda *args: events.append(args))
            check.assert_called_once_with(self.home)
        self.assertEqual(events, [(self.home, work, "updated")])
        self.check_home(self.next)
        with patch.dict(os.environ, BOOTHUSH_UPDATE_RESULT="updated/" + work.name):
            self.assertIn("successfully", update_apply.finish(self.home))
        self.assertFalse(work.exists())
        self.check_home(self.next)

    def test_interrupted_swap_rolls_back_both_targets(self):
        for failure in ("launcher", "smoke", "restart"):
            with self.subTest(failure=failure):
                work = self.stage()
                move = update_apply._rename

                def rename(src, dst):
                    if failure == "launcher" and src == work / "payload/BootHush" / update_apply.LAUNCHER:
                        raise OSError("locked")
                    move(src, dst)

                def check(home):
                    if failure == "smoke":
                        raise OSError("failed test")

                with patch.object(update_apply, "_rename", side_effect=rename), \
                     patch.object(update_apply, "check_launch", side_effect=check), self.assertRaises(OSError):
                    update_apply.replace_app(work, unittest.mock.Mock(side_effect=OSError("restart")))
                self.check_home(self.local)
                self.assertFalse((self.home / ".bh-updating").exists())

    def test_stale_update_and_unsafe_cleanup(self):
        work = self.stage()
        (work / "original.json").write_bytes(b"stale")
        with self.assertRaises(ValueError):
            update_apply.replace_app(work, None)
        for value in ("updated/Projects", "updated/../Builds", "updated/.", "restored/App"):
            with patch.dict(os.environ, BOOTHUSH_UPDATE_RESULT=value):
                self.assertEqual(update_apply.finish(self.home), "")
        self.check_home(self.local)


if __name__ == "__main__":
    unittest.main()
