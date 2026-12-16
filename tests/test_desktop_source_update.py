"""Developer-mode update tests. Network fetch is replaced with a local ref update."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from desktop import source_update as updates

GIT = shutil.which("git")


@unittest.skipUnless(GIT, "Source updates require Git")
class DeveloperUpdateTests(unittest.TestCase):
    def git(self, *args):
        return subprocess.check_output([GIT, *args], cwd=self.repo, timeout=15,
                                       stderr=subprocess.PIPE).decode().strip()

    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="BootHush update ")
        self.addCleanup(temp.cleanup)
        self.repo = Path(temp.name).resolve() / "Source clone"
        self.repo.mkdir()
        env = patch.dict(os.environ, HOME=temp.name, USERPROFILE=temp.name, XDG_CONFIG_HOME=temp.name,
                         GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull, GIT_ALLOW_PROTOCOL="file")
        env.start()
        self.addCleanup(env.stop)
        self.git("init", "-b", "main")
        self.git("config", "user.name", "BootHush Test")
        self.git("config", "user.email", "test@example.invalid")
        self.git("remote", "add", "origin", "https://github.com/segaboy/boothush.git")
        (self.repo / "scripts").mkdir()
        (self.repo / "scripts/dev_launcher.py").write_bytes(b"# fixture\n")
        (self.repo / ".gitignore").write_bytes(b"/out/\n")
        self.git("add", "scripts", ".gitignore")
        self.git("commit", "-m", "base")
        self.start = self.target = self.git("rev-parse", "HEAD")
        self.git("update-ref", updates.UPSTREAM, self.start)
        self.git("branch", "--set-upstream-to=origin/main", "main")
        self.fetch_count = 0
        original = updates._git

        def offline(repo, *args, **kwargs):
            self.assertEqual(repo, self.repo)
            if "fetch" in args:
                self.assertEqual(args[-2:], ("origin", "refs/heads/main:" + updates.UPSTREAM))
                self.assertIn("--no-tags", args)
                self.assertIn("--no-recurse-submodules", args)
                self.assertIn("--refmap=", args)
                self.git("update-ref", updates.UPSTREAM, self.target)
                self.fetch_count += 1
                return ""
            return original(repo, *args, **kwargs)

        isolated = patch.multiple(updates, CHECKOUT=self.repo, _git=offline)
        isolated.start()
        self.addCleanup(isolated.stop)

    def upstream_change(self, filename="new.txt"):
        self.git("switch", "-c", "upstream_fixture")
        dest = self.repo / filename
        dest.parent.mkdir(exist_ok=True)
        dest.write_bytes(b"upstream\n")
        self.git("add", "-f", filename)
        self.git("commit", "-m", "remote change")
        self.target = self.git("rev-parse", "HEAD")
        self.git("switch", "main")

    def test_fast_forward_and_no_op(self):
        self.upstream_change()
        self.git("config", "branch.main.mergeOptions", "--squash")
        self.git("remote", "set-url", "origin", "git@github.com:segaboy/boothush.git")
        output = updates.update_checkout(self.repo)
        self.assertIn("Relaunch", output)
        self.assertEqual(self.git("rev-parse", "HEAD"), self.target)
        self.assertEqual((self.repo / "new.txt").read_text(), "upstream\n")
        self.assertIn("up to date", updates.update_checkout(self.repo))
        self.assertEqual(self.fetch_count, 2)

    def test_wrong_checkout_wrong_branch_wrong_origin(self):
        with self.assertRaises(ValueError):
            updates.update_checkout(self.repo.parent)
        self.git("switch", "-c", "game")
        with self.assertRaisesRegex(ValueError, "main"):
            updates.update_checkout(self.repo)
        self.git("switch", "main")
        self.git("remote", "set-url", "origin", "https://private:fake@github.com/segaboy/boothush.git")
        with self.assertRaisesRegex(ValueError, "official") as exc:
            updates.update_checkout(self.repo)
        self.assertNotIn("private", str(exc.exception))
        self.assertEqual(self.fetch_count, 0)

    def test_in_progress_and_local_edits_prevent_fetch(self):
        marker = self.repo / ".git/rebase-merge"
        marker.mkdir()
        with self.assertRaisesRegex(ValueError, "operation"):
            updates.update_checkout(self.repo)
        marker.rmdir()
        draft = self.repo / "draft"
        draft.write_bytes(b"mine")
        with self.assertRaisesRegex(ValueError, "local changes"):
            updates.update_checkout(self.repo)
        self.git("add", "draft")
        with self.assertRaisesRegex(ValueError, "local changes"):
            updates.update_checkout(self.repo)
        self.assertEqual(self.fetch_count, 0)
        self.assertEqual(self.git("show", ":draft"), "mine")

    def test_divergence_is_left_alone(self):
        self.upstream_change()
        self.git("commit", "--allow-empty", "-m", "unpublished")
        local = self.git("rev-parse", "HEAD")
        with self.assertRaisesRegex(RuntimeError, "independent"):
            updates.update_checkout(self.repo)
        self.assertEqual(self.git("rev-parse", "HEAD"), local)

    def test_new_edits_during_fetch_cancel_fast_forward(self):
        self.upstream_change()
        real_git = updates._git
        draft = self.repo / "scripts/dev_launcher.py"

        def concurrent(repo, *args, **kwargs):
            result = real_git(repo, *args, **kwargs)
            if "fetch" in args:
                draft.write_bytes(b"local work")
            return result

        with patch.object(updates, "_git", side_effect=concurrent), self.assertRaisesRegex(ValueError, "local changes"):
            updates.update_checkout(self.repo)
        self.assertEqual(draft.read_bytes(), b"local work")
        self.assertEqual(self.git("rev-parse", "HEAD"), self.start)

    def test_ignored_file_is_never_overwritten(self):
        self.upstream_change("out/example")
        ignored = self.repo / "out/example"
        ignored.parent.mkdir(exist_ok=True)
        ignored.write_bytes(b"private")
        with self.assertRaises(RuntimeError):
            updates.update_checkout(self.repo)
        self.assertEqual(ignored.read_bytes(), b"private")
        self.assertEqual(self.git("rev-parse", "HEAD"), self.start)


if __name__ == "__main__":
    unittest.main()
