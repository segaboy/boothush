"""End-to-end workspace behavior with local files and an offline GitHub fixture."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from desktop import app, workspace
from desktop.workspace import Workspace
from examples.project_paths import discover


class WorkspaceTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="BootHush desktop ")
        self.addCleanup(temp.cleanup)
        self.tmp = Path(temp.name).resolve()
        self.ws = Workspace.prepare(self.tmp / "My workshop")
        self.bh = app.backend()

    def test_settings_prompt_and_projects(self):
        settings = self.tmp / "settings.json"
        with patch.object(workspace, "config_path", return_value=settings):
            ws = Workspace.prepare(self.ws.root, save=True)
            self.assertEqual(workspace.configured_root(), ws.root)
            self.assertEqual(json.loads(settings.read_text()), {"workspace": str(ws.root)})
        folder = ws.create_project("My new game")
        self.assertEqual(folder, ws.projects / "My new game")
        self.assertEqual(list(folder.iterdir()), [])
        (folder / ".git").mkdir()
        with self.assertRaises(FileExistsError):
            ws.create_project(folder.name)
        self.assertEqual(Workspace.prepare(ws.root), ws)
        with self.assertRaises(ValueError):
            Workspace.prepare(folder / "nested")
        message = workspace.handoff(ws, folder, ROOT, self.bh.executable)
        for required in ("project-layout.md", "boothush.project.v1", "game.json", "project.lock.json",
                         "project.py", " check "):
            self.assertIn(required, message)
        for path in (folder, ws.builds, ROOT / "sdk", self.bh.executable):
            self.assertIn(str(path), message)
        self.assertNotIn("Starfield.bin", message)
        for name in ("..", "../escape", "C:bad", "NUL.exe", ".git", "COM2", "bad."):
            with self.assertRaises(ValueError):
                ws.create_project(name)

    def test_projects_find_shared_installation_without_shell_setup(self):
        with patch.dict(os.environ, {"LOCALAPPDATA": str(self.tmp), "XDG_CONFIG_HOME": str(self.tmp)}):
            for key in ("BOOTHUSH_EXE", "BOOTHUSH_SDK", "BOOTHUSH_BUILDS"):
                os.environ.pop(key, None)
            Workspace.prepare(self.ws.root, install=ROOT, exe=self.bh.executable, save=True)
            for name in ("Game One", "Game Two"):
                folder = self.ws.create_project(name)
                (folder / ".git").mkdir()
                self.assertEqual(discover(), (self.bh.executable, ROOT / "sdk", self.ws.builds))
            os.environ["BOOTHUSH_BUILDS"] = str(folder)
            with self.assertRaisesRegex(ValueError, "outside Git"):
                discover()

    def test_portable_workspace_moves_with_projects_and_ignores_existing_settings(self):
        from examples import project_paths
        with patch.dict(os.environ, {"LOCALAPPDATA": str(self.tmp), "XDG_CONFIG_HOME": str(self.tmp)}):
            for key in ("BOOTHUSH_EXE", "BOOTHUSH_SDK", "BOOTHUSH_BUILDS"):
                os.environ.pop(key, None)
            settings = workspace.config_path()
            settings.parent.mkdir(parents=True)
            settings.write_bytes(b"the portable app must never load or replace these settings")
            home = self.tmp / "Portable"
            runtime = home / "App"
            (runtime / "bin").mkdir(parents=True)
            (runtime / "sdk").mkdir()
            (runtime / "sdk/boothush.py").touch()
            cli = "boothush.exe" if os.name == "nt" else "boothush"
            (runtime / "bin" / cli).touch()
            self.assertIsNone(workspace.portable_workspace(runtime))
            marker = runtime / "BootHush.portable"
            marker.write_text("boothush.portable.v2", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "Unrecognized"):
                workspace.portable_workspace(runtime)
            marker.write_text("boothush.portable.v1\n", encoding="utf-8")
            ws = workspace.portable_workspace(runtime)
            game = ws.create_project("Example")
            (game / ".git").mkdir()
            (ws.builds / "save").write_bytes(b"safe")
            moved = self.tmp / "Portable moved"
            self.assertEqual(home.resolve().parent, self.tmp)
            self.assertEqual(moved.resolve().parent, self.tmp)
            home.rename(moved)
            ws = workspace.portable_workspace(moved / "App")
            self.assertTrue((ws.projects / "Example" / ".git").is_dir())
            self.assertEqual((ws.builds / "save").read_bytes(), b"safe")
            new_helper = ws.projects / "Example/tools/project_paths.py"
            with patch.object(project_paths, "__file__", str(new_helper)):
                self.assertEqual(discover(), (moved / "App/bin" / cli, moved / "App/sdk", ws.builds))
            self.assertEqual(settings.read_bytes(), b"the portable app must never load or replace these settings")
            (ws.builds / ".git").mkdir()
            with self.assertRaisesRegex(ValueError, "writable location outside Git"):
                workspace.portable_workspace(moved / "App")

    def test_no_workspace_in_install_or_repository(self):
        for marker in (".git", "bare"):
            root = self.tmp / ("marker" + marker)
            root.mkdir()
            if marker == "bare":
                (root / "objects").mkdir()
                (root / "refs").mkdir()
                (root / "HEAD").touch()
            else:
                (root / marker).write_text("gitdir: elsewhere")
            with self.assertRaises(ValueError):
                Workspace.prepare(root / "nested")
        with self.assertRaises(ValueError):
            Workspace.prepare(self.tmp / "install/work", install=self.tmp / "install")
        with self.assertRaises(ValueError):
            Workspace.prepare("relative")
        (self.ws.builds / ".git").mkdir()
        with self.assertRaises(ValueError):
            self.ws.check_outputs()

    def test_project_clone_is_explicit_and_preserves_existing(self):
        with patch.object(workspace.shutil, "which", return_value="git"), \
             patch.object(workspace.subprocess, "run") as run:
            run.return_value.returncode = 0
            dest = self.ws.clone("https://github.com/example/demo.git")
            self.assertEqual(dest, self.ws.projects / "demo")
            self.assertEqual(run.call_args.args[0][-2:],
                             ["https://github.com/example/demo.git", str(dest)])
            self.assertEqual(run.call_args.kwargs["env"]["GIT_TERMINAL_PROMPT"], "0")
            for bad in ("example/..", "git@host:name", "example/.git", "example/CON",
                        "https://other.com/foo/bar", "example/escape?foo"):
                with self.assertRaises(ValueError):
                    self.ws.clone(bad)
            (dest / "work").touch()
            with self.assertRaises(FileExistsError):
                self.ws.clone("example/demo")
            self.assertTrue((dest / "work").exists())
            run.assert_called_once()

    def test_release_download_pins_size_and_digest(self):
        content = b"release stand-in"
        asset = dict(name="Star.bhp", size=len(content),
                     digest="sha256:" + hashlib.sha256(content).hexdigest(),
                     browser_download_url="https://github.com/demo/star/releases/download/v1/Star.bhp")
        assets = [asset]

        def download(url, dest, limit):
            data = (json.dumps(dict(assets=assets)).encode() if url.startswith("https://api.github.com/")
                    else content)
            self.assertLessEqual(len(data), limit)
            dest.write_bytes(data)

        with patch.object(workspace, "_get", side_effect=download):
            self.assertEqual(workspace.fetch_port("demo/star", self.tmp).read_bytes(), content)
            for failure in ("digest", "browser_download_url"):
                with patch.dict(asset, {failure: "wrong"}), self.assertRaises(ValueError):
                    workspace.fetch_port("demo/star", self.tmp)
            assets.append(dict(asset))
            with self.assertRaises(ValueError):
                workspace.fetch_port("demo/star", self.tmp)

    def test_both_port_inputs_build_the_same_playable_game(self):
        demo = self.tmp / "sample"
        subprocess.run([sys.executable, "-E", "-B", ROOT / "examples/port_demo.py",
                        self.bh.executable, demo], check=True, cwd=self.tmp, timeout=45)
        folder = self.ws.projects / "Starship"
        shutil.copytree(demo / "Starship", folder)
        (folder / ".git").mkdir()
        media = demo / "Starfield.bin"

        def snapshot():
            return {p.relative_to(folder): workspace.file_hash(p) for p in folder.rglob("*") if p.is_file()}

        before = snapshot()
        output, info = self.ws.assemble(self.bh, app.project_source(folder), media)
        other, archive_info = self.ws.assemble(self.bh, app.project_source(demo), media)
        self.assertEqual(output, other)
        self.assertEqual(info["sha256"], archive_info["sha256"])
        self.assertTrue(info["manifest"]["private_media"])
        self.assertIn("7 frames", app.test_game(self.bh, output))
        media.write_bytes(bytes(media.stat().st_size))
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            self.ws.assemble(self.bh, folder, media)
        self.assertEqual(snapshot(), before)
        self.assertEqual([p.name for p in self.ws.builds.iterdir()], [output.name])
        self.assertEqual(workspace.file_hash(output), info["sha256"])


if __name__ == "__main__":
    unittest.main()
