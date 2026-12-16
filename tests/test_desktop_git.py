"""Offline GUI Git regressions. Only disposable local bare repositories receive pushes."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from desktop import project_git as projects

GIT = shutil.which("git")
REFUSED = (ValueError, RuntimeError)


class SignInTests(unittest.TestCase):
    def test_browser_login_is_explicit_and_outside_the_checkout(self):
        with patch.object(projects, "_git", side_effect=["--browser", ""]) as git:
            projects.sign_in()
        self.assertEqual(git.call_count, 2)
        call = git.call_args
        self.assertEqual(call.args[1:], ("credential-manager", "github", "login", "--browser"))
        self.assertTrue(call.kwargs["login"])
        self.assertNotEqual(Path(call.args[0]).resolve(), Path.cwd())

    def test_missing_browser_helper_never_attempts_login(self):
        with patch.object(projects, "_git", return_value=None) as git:
            with self.assertRaises(REFUSED):
                projects.sign_in()
        git.assert_called_once()
        self.assertIn("--help", git.call_args.args)


@unittest.skipUnless(GIT, "Desktop Git tests need Git")
class ProjectGitTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="BootHush Git ")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        home = str(self.root)
        # Do not use the developer's signing settings, hooks, credentials or global identity.
        env = patch.dict(os.environ, HOME=home, USERPROFILE=home, XDG_CONFIG_HOME=home,
                         GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull,
                         GIT_TERMINAL_PROMPT="0", GIT_ALLOW_PROTOCOL="file")
        env.start()
        self.addCleanup(env.stop)
        self.repo = self.root / "Game One"
        self.repo.mkdir()
        self.remote = self.root / "Origin One.git"
        projects.initialize(self.repo)
        self.git("config", "user.name", "BootHush Test")
        self.git("config", "user.email", "fixture@example.invalid")
        self.git("config", "protocol.https.allow", "never")

    def git(self, *args, cwd=None):
        result = subprocess.run([GIT, *args], cwd=cwd or self.repo, stdin=subprocess.DEVNULL,
                                capture_output=True, timeout=20, check=True)
        return result.stdout.decode("utf-8").rstrip("\r\n")

    def origin(self):
        self.git("init", "--bare", "-b", "main", self.remote)
        self.git("remote", "add", "origin", self.remote)

    def mock_transport(self):
        # Exercise the actual Git status, ref, config and history code even on
        # Windows sandboxes where MSYS cannot launch the file transport.
        git = projects._git
        self.pushed = []
        self.advertisement = ""

        def dispatch(repo, *args, **kwargs):
            if "ls-remote" in args:
                return self.advertisement
            if "push" in args:
                self.pushed.append(args)
                return ""
            return git(repo, *args, **kwargs)

        transport = patch.object(projects, "_git", side_effect=dispatch)
        transport.start()
        self.addCleanup(transport.stop)

    def record(self, path="game.py", content="initial"):
        (self.repo / path).write_text(content, encoding="utf-8")
        self.git("add", "-f", "--", path)
        self.git("commit", "-m", "fixture")

    def test_init_and_commit_exact_selection(self):
        empty = projects.inspect(self.repo)
        self.assertEqual((empty.branch, empty.head), ("main", ""))
        for path in ("game notes.txt", "remove.txt", "unstaged.txt"):
            (self.repo / path).write_text("original", encoding="utf-8")
        state = projects.inspect(self.repo)
        self.assertIn("game notes.txt", {c.path for c in state.changes})
        projects.commit(self.repo, state, ["game notes.txt", "remove.txt"], "First version")
        self.assertEqual(self.git("ls-tree", "--name-only", "HEAD").splitlines(),
                         ["game notes.txt", "remove.txt"])
        (self.repo / "game notes.txt").write_text("changed", encoding="utf-8")
        (self.repo / "remove.txt").unlink()
        (self.repo / "staged.txt").write_text("separate", encoding="utf-8")
        self.git("add", "staged.txt")
        state = projects.inspect(self.repo)
        self.assertEqual(state.head, self.git("rev-parse", "HEAD"))
        changes = {c.path: c.code for c in state.changes}
        self.assertIn("M", changes["game notes.txt"])
        self.assertIn("D", changes["remove.txt"])
        projects.commit(self.repo, state, ["game notes.txt", "remove.txt"], "Clean up")
        self.assertEqual(self.git("show", "HEAD:game notes.txt"), "changed")
        self.assertEqual(self.git("ls-tree", "--name-only", "HEAD"), "game notes.txt")
        self.assertEqual(self.git("diff", "--cached", "--name-only"), "staged.txt")
        self.assertEqual(self.git("ls-files", "--others", "--exclude-standard"), "unstaged.txt")

    def test_revision_check_and_branch_named_like_a_tag(self):
        import json
        self.record()
        self.git("tag", "main")
        self.assertEqual(projects.inspect(self.repo).branch, "main")
        game = self.root / "Game Two"
        game.mkdir()
        first = self.git("rev-parse", "HEAD")
        self.record("v2.txt")
        lock = game / "project.lock.json"
        lock.write_text(json.dumps({"minimum_boothush_revision": first}), encoding="utf-8")
        self.assertIn(first[:10], projects.engine_status(self.repo, game))
        for bad in ("f" * 40, "--all"):
            lock.write_text(json.dumps({"minimum_boothush_revision": bad}), encoding="utf-8")
            with self.assertRaises(ValueError):
                projects.engine_status(self.repo, game)

    def test_partial_staging_cannot_be_overwritten_by_commit(self):
        self.record()
        path = self.repo / "game.py"
        path.write_text("index", encoding="utf-8")
        self.git("add", "game.py")
        path.write_text("working", encoding="utf-8")
        head = self.git("rev-parse", "HEAD")
        with self.assertRaises(REFUSED):
            projects.commit(self.repo, projects.inspect(self.repo), ["game.py"], "Bad commit")
        self.assertEqual(self.git("rev-parse", "HEAD"), head)
        self.assertEqual(self.git("show", ":game.py"), "index")
        self.assertEqual(path.read_text(encoding="utf-8"), "working")

    def test_push_only_reviewed_branch_and_no_empty_second_push(self):
        self.origin()
        probe = subprocess.run([GIT, "ls-remote", str(self.remote)], cwd=self.repo,
                               stdin=subprocess.DEVNULL, capture_output=True, timeout=20)
        if (os.name == "nt" and b"NtCreateDirectoryObject" in probe.stderr
                and b"0xC0000022" in probe.stderr):
            self.local_http_transport()
        else:
            probe.check_returncode()
        self.record()
        self.git("branch", "other")
        self.git("tag", "do-not-publish")
        self.record("notes.txt")
        plan = projects.review_push(self.repo)
        self.assertEqual((plan.branch, plan.head, plan.count),
                         ("main", self.git("rev-parse", "HEAD"), 2))
        self.assertEqual(set(plan.paths), {"game.py", "notes.txt"})
        self.assertFalse(self.git("for-each-ref", cwd=self.remote))
        projects.push(self.repo, plan)
        self.assertEqual(self.git("for-each-ref", "--format=%(refname)", cwd=self.remote),
                         "refs/heads/main")
        self.assertEqual(self.git("rev-parse", "main", cwd=self.remote), plan.head)
        with self.assertRaises(REFUSED):
            projects.review_push(self.repo)

    def local_http_transport(self):
        """Git for Windows may lack an executable MSYS shell for local file URLs.

        Serve only this empty test repository on loopback. Real git receive-pack
        and upload-pack handle the two operations without credentials or a shell.
        """
        from http.server import BaseHTTPRequestHandler, HTTPServer
        import secrets
        import threading
        directory = self.remote
        route = "/" + secrets.token_hex(24)

        class Fixture(BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def respond(self, command, payload=None):
                advertising = payload is None
                result = subprocess.run(
                    [GIT, command, "--stateless-rpc", *(["--advertise-refs"] if advertising else []),
                     str(directory)], input=payload or b"", capture_output=True, cwd=directory,
                    timeout=15, check=True)
                response = result.stdout
                if advertising:
                    service = f"# service=git-{command}\n".encode()
                    response = b"%04x" % (len(service) + 4) + service + b"0000" + response
                kind = "advertisement" if advertising else "result"
                self.send_response(200)
                self.send_header("Content-Type", f"application/x-git-{command}-{kind}")
                self.send_header("Content-Length", str(len(response)))
                self.end_headers()
                self.wfile.write(response)

            def do_GET(self):
                for command in ("upload-pack", "receive-pack"):
                    if self.path == f"{route}/info/refs?service=git-{command}":
                        return self.respond(command)
                self.send_error(404)

            def do_POST(self):
                length = int(self.headers.get("Content-Length", "0"))
                for command in ("upload-pack", "receive-pack"):
                    if self.path == f"{route}/git-{command}" and 0 < length < 65536:
                        return self.respond(command, self.rfile.read(length))
                self.send_error(404)

        server = HTTPServer(("127.0.0.1", 0), Fixture)
        self.addCleanup(server.server_close)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.shutdown)
        url = f"http://127.0.0.1:{server.server_port}{route}"
        os.environ.update(GIT_ALLOW_PROTOCOL="http", NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
        self.git("remote", "set-url", "origin", url)
        fixture = patch.object(projects, "_destination", return_value=url)
        fixture.start()
        self.addCleanup(fixture.stop)

    def test_exact_push_refspec_and_recheck_remote_head(self):
        self.origin()
        self.record()
        previous = self.git("rev-parse", "HEAD")
        self.record("notes.txt")
        self.mock_transport()
        plan = projects.review_push(self.repo)
        self.assertEqual(set(plan.paths), {"game.py", "notes.txt"})
        self.advertisement = previous + "\trefs/heads/main"
        with self.assertRaises(REFUSED):
            projects.push(self.repo, plan)
        self.assertFalse(self.pushed)
        current = projects.review_push(self.repo)
        self.assertEqual((current.count, current.paths), (1, ("notes.txt",)))
        projects.push(self.repo, current)
        self.assertEqual(len(self.pushed), 1)
        args = self.pushed[0]
        self.assertEqual(args[-2:], ("origin", current.head + ":refs/heads/main"))
        self.assertIn("--no-follow-tags", args)
        self.assertFalse(any(a == "-f" or a.startswith("--force") for a in args))
        self.advertisement = current.head + "\trefs/heads/main"
        with self.assertRaises(REFUSED):
            projects.review_push(self.repo)

    def test_push_rechecks_tip_and_destination(self):
        self.origin()
        self.record()
        self.mock_transport()
        plan = projects.review_push(self.repo)
        self.record("second.txt")
        with self.assertRaises(REFUSED):
            projects.push(self.repo, plan)
        plan = projects.review_push(self.repo)
        other = self.root / "Other.git"
        self.git("init", "--bare", "-b", "main", other)
        self.git("remote", "set-url", "--push", "origin", other)
        with self.assertRaises(REFUSED):
            projects.push(self.repo, plan)
        for remote in (self.remote, other):
            self.assertFalse(self.git("for-each-ref", cwd=remote))
        self.assertFalse(self.pushed)

    def test_private_files_deleted_later_still_block_publication(self):
        self.origin()
        self.record()
        self.mock_transport()
        for i, filename in enumerate(("private.bhc", "original.sfc", ".env")):
            with self.subTest(filename=filename):
                self.git("switch", "-c", f"sample-{i}", "main")
                self.record(filename, "synthetic")
                self.git("rm", "--", filename)
                self.git("commit", "-m", "Remove fixture")
                with self.assertRaisesRegex(ValueError, "private files"):
                    projects.review_push(self.repo)
        self.assertFalse(self.git("for-each-ref", cwd=self.remote))

    def test_subfolder_and_detached_head_do_not_publish(self):
        self.origin()
        self.record()
        subdir = self.repo / "src"
        subdir.mkdir()
        with self.assertRaises(REFUSED):
            projects.inspect(subdir)
        self.git("checkout", "--detach", "HEAD")
        with self.assertRaises(REFUSED):
            projects.review_push(self.repo)
        self.assertFalse(self.git("for-each-ref", cwd=self.remote))

    def test_github_origin_validation_is_local_and_redacts_userinfo(self):
        # Only inspect the URL. This disposable repo forbids the HTTPS transport.
        projects.set_origin(self.repo, "example/demo")
        with self.assertRaises(REFUSED):
            projects.set_origin(self.repo, "example/other")
        self.assertEqual(self.git("remote", "get-url", "origin"), "https://github.com/example/demo.git")
        self.record()
        fake = "https://example:fixture-invalid@github.com/example/demo.git"
        self.git("remote", "set-url", "--push", "origin", fake)
        with self.assertRaises(REFUSED) as rejection:
            projects.review_push(self.repo)
        self.assertNotIn("fixture-invalid", str(rejection.exception))


if __name__ == "__main__":
    unittest.main()
