"""GitHub project discovery and checkout. Never contact GitHub or a real credential helper."""
import base64
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from desktop import github_projects as github
from desktop.workspace import Workspace


def marker(title="Echo"):
    return dict(schema_version="boothush.project.v1", game_id="org.example." + title.lower(),
                title=title, version="1.0.0", requires_original_media=False,
                machine=dict(kind="bhm", path="board/machine.bhm"), build="tools/game.py")


def contents(doc):
    data = json.dumps(doc).encode()
    return dict(type="file", size=len(data), encoding="base64",
                content=base64.encodebytes(data).decode("ascii"))


class DiscoveryTests(unittest.TestCase):
    def test_owned_repositories_across_pages_and_partial_failure(self):
        repos = [dict(full_name=f"User/repo{i}") for i in range(100)]
        repos[0]["private"] = True
        extra = [dict(full_name=name) for name in ("user/REPO0", "Other/repo", "User/../bad")]
        extra.append(dict(full_name="User/last", archived=True))
        replies = {"repo0": contents(marker("Zoo")), "last": contents(marker()),
                   "repo1": contents({"title": "Unrelated game"}),
                   "repo2": contents(dict(marker(), schema_version="boothush.project.v2")),
                   "repo3": dict(contents(marker()), size=github.MAX_BYTES + 1),
                   "repo4": dict(contents(marker()), content="!!"),
                   "repo5": contents(dict(marker(), build="../build.py"))}
        seen = []

        def get(path, limit):
            if path == "/user":
                return {"login": "User"}
            if path.startswith("/user/repos?"):
                self.assertIn("type=owner", path)
                return {"page=1": repos, "page=2": extra}[path.split("&")[-1]]
            self.assertRegex(path, r"^/repos/User/(repo[0-9]+|last)/contents/game\.json$")
            name = path.split("/")[3]
            seen.append(name)
            if name == "repo6":
                raise RuntimeError("Temporary server failure")
            return replies.get(name)  # Missing game.json is normal.

        catalog = github.scan(get, lambda _: None)
        self.assertEqual((catalog.owner, catalog.scanned, catalog.skipped), ("User", 101, 1))
        self.assertCountEqual(seen, [f"repo{i}" for i in range(100)] + ["last"])
        self.assertEqual([(g.repository, g.private, g.archived) for g in catalog.games],
                         [("User/last", False, True), ("User/repo0", True, False)])

    def test_access_denied_is_not_an_empty_catalog(self):
        def get(path, limit):
            if path == "/user":
                return {"login": "User"}
            if path.startswith("/user/repos?"):
                return [dict(full_name=f"User/game{i}") for i in range(10)]
            raise github.AccessError("Rate limit")

        with self.assertRaises(github.AccessError):
            github.scan(get, lambda _: None)

    def test_saved_login_is_noninteractive_and_curl_receives_secret_only_on_stdin(self):
        secret = "synthetic-only"
        login = b"username=User\npassword=synthetic-only\n"
        with patch.object(shutil, "which", return_value="git"), patch.object(subprocess, "run") as run:
            run.return_value = subprocess.CompletedProcess([], 0, login, b"")
            self.assertEqual(github._credential(True), secret)
            args, options = run.call_args.args[0], run.call_args.kwargs
            self.assertEqual(args[-2:], ["credential", "fill"])
            self.assertIn("credential.helper=manager", args)
            self.assertEqual(options["input"], b"protocol=https\nhost=github.com\n\n")
            self.assertEqual(options["env"]["GIT_TERMINAL_PROMPT"], "0")
            self.assertEqual(options["env"]["GCM_INTERACTIVE"], "never")
            self.assertNotEqual(Path(options["cwd"]).resolve(), Path.cwd())
            run.return_value = subprocess.CompletedProcess([], 1, login, login)
            with self.assertRaises(RuntimeError) as error:
                github._credential(False)
            self.assertNotIn(secret, str(error.exception))

            run.return_value = subprocess.CompletedProcess([], 0, b'{"login":"User"}\n200', b"")
            self.assertEqual(github._request("curl", secret, "/user", 128), {"login": "User"})
            args, options = run.call_args.args[0], run.call_args.kwargs.copy()
            self.assertIn(b"Authorization: Bearer synthetic-only", options.pop("input"))
            self.assertNotIn(secret, repr((args, options)))
            self.assertEqual(args[1], "--disable")
            self.assertNotIn("--location", args)
            self.assertEqual(args[-1], "https://api.github.com/user")
            for code in (b"401", b"403", b"429"):
                run.return_value = subprocess.CompletedProcess([], 0, login + code, login)
                with self.assertRaises(github.AccessError) as error:
                    github._request("curl", secret, "/user", 128)
                self.assertNotIn(secret, str(error.exception))
            run.return_value = subprocess.CompletedProcess([], 0, b"missing\n404", b"")
            self.assertIsNone(github._request("curl", secret, "/user", 128))


@unittest.skipUnless(shutil.which("git"), "Desktop checkout tests need Git")
class CheckoutTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="BootHush discovery ")
        self.addCleanup(temp.cleanup)
        root = Path(temp.name).resolve()
        env = patch.dict(os.environ, HOME=str(root), USERPROFILE=str(root), XDG_CONFIG_HOME=str(root),
                         GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull, GIT_ALLOW_PROTOCOL="file")
        env.start()
        self.addCleanup(env.stop)
        self.ws = Workspace.prepare(root)
        self.game = github.Game("User/Echo", True, False, marker())
        clone = patch.object(Workspace, "clone", autospec=True)
        self.clone = clone.start()
        self.addCleanup(clone.stop)

    def checkout(self, parent, title="Echo"):
        folder = parent / "Echo"
        folder.mkdir()
        github.project_git.initialize(folder)
        github.project_git.set_origin(folder, self.game.repository)
        doc = marker(title)
        lock = dict(schema_version="boothush.project-lock.v1", game_id=doc["game_id"],
                    minimum_boothush_revision=None)
        for name, content in {"game.json": json.dumps(doc), "project.lock.json": json.dumps(lock),
                              "README.md": "Uncommitted", "AGENTS.md": "", ".gitignore": "",
                              "board/machine.bhm": "{}", "tools/game.py": "raise AssertionError()"}.items():
            file = folder / name
            file.parent.mkdir(exist_ok=True)
            file.write_text(content, encoding="utf-8")
        return folder

    def test_clone_only_on_request_and_validate_before_open(self):
        self.clone.side_effect = lambda *args: self.checkout(self.ws.projects)
        self.assertIsNone(github.local_folder(self.ws, self.game, False))
        self.clone.assert_not_called()
        folder = github.acquire(self.ws, self.game, False, True, None)
        self.assertEqual(folder, self.ws.projects / "Echo")
        (folder / "project.lock.json").unlink()
        with self.assertRaises(ValueError):
            github.acquire(self.ws, self.game, False, True, folder)
        self.clone.assert_called_once_with(self.ws, "User/Echo", True)

    def test_developer_opens_existing_sibling_and_checks_push_destination(self):
        folder = self.checkout(self.ws.root)
        self.assertIsNone(github.local_folder(self.ws, self.game, False))
        self.assertEqual(github.local_folder(self.ws, self.game, True), folder)
        self.assertEqual(github.acquire(self.ws, self.game, True, False, folder), folder)
        github.project_git._git(folder, "remote", "set-url", "--push", "origin",
                                "https://github.com/Other/Echo.git")
        with self.assertRaises(ValueError):
            github.acquire(self.ws, self.game, True, False, folder)
        self.assertEqual((folder / "README.md").read_text(encoding="utf-8"), "Uncommitted")
        self.clone.assert_not_called()

    def test_new_collision_or_different_identity_never_replaces_a_project(self):
        folder = self.checkout(self.ws.projects, "Other")
        for expected in (None, folder):
            with self.assertRaises(ValueError):
                github.acquire(self.ws, self.game, False, True, expected)
        self.assertEqual(github.check(folder)["game_id"], "org.example.other")
        self.clone.assert_not_called()


if __name__ == "__main__":
    unittest.main()
