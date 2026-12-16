"""Git tools for a single trusted project. No tokens or Git configuration in BootHush."""
from dataclasses import dataclass
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from .workspace import HIDDEN, in_repo, parse_repo


@dataclass(frozen=True)
class Change:
    code: str
    path: str


@dataclass(frozen=True)
class Status:
    branch: str
    head: str
    changes: tuple
    destination: str


@dataclass(frozen=True)
class PushPlan:
    branch: str
    head: str
    destination: str
    previous: str
    count: int
    paths: tuple
    subjects: str


def _git(repo, *args, error="Git failed. Check the project and your Git configuration.",
         optional=False, login=False, data=None, timeout=60):
    git = shutil.which("git")
    if not git:
        raise ValueError("Install Git to use version control. Local build and play still work.")
    env = {k: v for k, v in os.environ.items()
           if not k.upper().startswith(("GIT_", "GCM_TRACE", "GCM_DEBUG"))
           or k.upper() in {"GIT_CONFIG_NOSYSTEM", "GIT_CONFIG_GLOBAL", "GIT_ALLOW_PROTOCOL"}}
    env.update(GIT_TERMINAL_PROMPT="0", GIT_LITERAL_PATHSPECS="1", GIT_OPTIONAL_LOCKS="0")
    if not login:
        env.update(GCM_INTERACTIVE="never", GIT_SSH_COMMAND="ssh -o BatchMode=yes")
    else:
        env.pop("GCM_INTERACTIVE", None)
    try:
        result = subprocess.run([git, *args], cwd=repo, env=env, input=data or b"",
                                capture_output=True, timeout=timeout, creationflags=HIDDEN)
    except subprocess.TimeoutExpired:
        raise RuntimeError("Git timed out. Refresh the project before trying again.") from None
    if result.returncode:
        if optional:
            return None
        # URLs and helper errors can include private credentials. Never echo them.
        raise RuntimeError(error)
    return result.stdout.decode("utf-8", errors="surrogateescape").rstrip("\n")


def sign_in():
    """Use GCM's own browser dialog. No credential material passes through the GUI."""
    with tempfile.TemporaryDirectory(prefix="BootHush GitHub ") as isolated:
        help_text = _git(isolated, "credential-manager", "github", "login", "--help", optional=True)
        if not help_text or "--browser" not in help_text:
            raise ValueError("Install Git Credential Manager with browser sign-in, or use an existing SSH remote.")
        _git(isolated, "credential-manager", "github", "login", "--browser",
             login=True, timeout=300, error="GitHub sign-in did not complete. Check your browser and Git Credential Manager.")
    return "GitHub sign-in completed through Git Credential Manager."


def _auth(url, managed):
    # Scope the browser's credential helper to this operation. Never change global configuration.
    return (("-c", "credential.helper=", "-c", "credential.helper=manager")
            if managed and url.startswith("https://github.com/") else ())


def _root(repo):
    top = _git(repo, "rev-parse", "--show-toplevel", optional=True)
    if not top or Path(top).resolve() != Path(repo).resolve():
        raise ValueError("Open the root of an initialized Git project.")


def initialize(repo):
    path = Path(repo).resolve(strict=True)
    if in_repo(path) or path == Path(path.anchor):
        raise ValueError("Choose an independent project folder outside other repositories.")
    _git(path, "init", "-b", "main", error="Could not initialize the project. Check permissions and Git version.")


def set_origin(repo, address):
    """Attach an existing GitHub repository only if the project has no origin."""
    _root(repo)
    owner, name = parse_repo(address)
    _git(repo, "remote", "add", "origin", f"https://github.com/{owner}/{name}.git",
         error="Could not add origin. BootHush never replaces an existing remote.")


def _destination(repo):
    if "origin" not in _git(repo, "remote").splitlines():
        return ""
    urls = _git(repo, "remote", "get-url", "--push", "--all", "origin").splitlines()
    if len(urls) != 1:
        raise ValueError("Configure a single push destination for origin.")
    url = urls[0]
    for prefix in ("https://github.com/", "git@github.com:", "ssh://git@github.com/"):
        if url.startswith(prefix) and url == url.strip():
            parse_repo(url[len(prefix):])
            return url
    # Allow local bare repositories for offline teams and offline verification.
    path = Path(url)
    if (path.is_absolute() and not url.startswith(("\\", "//")) and path.is_dir()
            and (path / "HEAD").is_file() and (path / "objects").is_dir()
            and _git(path, "rev-parse", "--is-bare-repository", optional=True) == "true"):
        return url
    raise ValueError("Use one GitHub HTTPS or SSH origin without embedded credentials, or a local bare repository.")


def _head(repo):
    _root(repo)
    ref = _git(repo, "symbolic-ref", "--quiet", "HEAD", optional=True)
    if not ref or not ref.startswith("refs/heads/"):
        raise ValueError("Check out a local branch before committing or pushing.")
    head = _git(repo, "rev-parse", "--verify", "HEAD", optional=True) or ""
    return ref.removeprefix("refs/heads/"), head


def engine_status(engine, project):
    """Compare a game's minimum pin to the checkout without guessing its uncommitted state."""
    lock = project / "project.lock.json"
    if not lock.is_file():
        return "No minimum engine revision recorded."
    if lock.is_symlink() or lock.stat().st_size > 2 * 1024**2:
        raise ValueError("Check the project lock file before building.")
    data = json.loads(lock.read_text(encoding="utf-8-sig"))
    pin = data.get("minimum_boothush_revision") if isinstance(data, dict) else None
    if pin is None:
        return "No minimum engine revision recorded."
    if not isinstance(pin, str) or not re.fullmatch("[0-9a-f]{40}", pin):
        raise ValueError("Invalid minimum_boothush_revision. Use a full lowercase Git commit ID.")
    head = _git(engine, "rev-parse", "--verify", "HEAD", optional=True)
    if not head or _git(engine, "merge-base", "--is-ancestor", pin, head, optional=True) is None:
        raise ValueError(f"Cannot verify minimum engine {pin[:10]}. Check the branch and available history.")
    return f"Checkout {head[:10]} includes minimum engine {pin[:10]}."


def inspect(repo):
    branch, head = _head(repo)
    changes = []
    output = _git(repo, "status", "--porcelain=v1", "-z", "--no-renames", "--untracked-files=all")
    for row in output.split("\0"):
        if row:
            changes.append(Change(row[:2], row[3:]))
    return Status(branch, head, tuple(changes), _destination(repo))


def restricted(name):
    """Catch common private artifacts. File names cannot prove a file is redistributable."""
    parts = name.lower().split("/")
    leaf = parts[-1]
    return (any(not ch.isprintable() for ch in name)
            or any(p in {"private", "builds", ".ssh", ".aws", "original-media"} for p in parts)
            or leaf in {".env", ".netrc", "id_rsa", "id_ed25519", "credentials.json"}
            or (leaf.startswith(".env.") and leaf not in {".env.example", ".env.sample"})
            or leaf.endswith((".bhc", ".nes", ".sfc", ".smc", ".gba", ".gb", ".gbc", ".n64",
                              ".z64", ".v64", ".iso", ".chd", ".rom", ".img", ".wad", ".dsk",
                              ".dc42", ".vhd", ".vdi", ".pfx", ".pem", ".key")))


def commit(repo, state, paths, message):
    """Commit only the reviewed file paths. Preserve unrelated staged and unstaged changes."""
    if not paths or not message.strip() or "\0" in message or len(message) > 500:
        raise ValueError("Select changes and enter a commit message up to 500 characters.")
    current = inspect(repo)
    if state != current:
        raise ValueError("The branch or change list changed. Refresh and review the files again.")
    codes = {c.path: c.code for c in state.changes}
    if any("U" in c or c in ("AA", "DD") for c in codes.values()):
        raise ValueError("Resolve Git conflicts before committing.")
    if any(p not in codes or restricted(p) for p in paths):
        raise ValueError("Remove private media, credentials and unsupported paths from the selection.")
    if any(codes[p] not in ("??", " M", " D", " A", "M ", "A ", "D ", " T", "T ") for p in paths):
        raise ValueError("Commit partially staged files in Git, or finish staging them before retrying.")
    if any((Path(repo) / p).is_dir() for p in paths):
        raise ValueError("Handle nested repositories separately in Git.")
    if not _git(repo, "var", "GIT_AUTHOR_IDENT", optional=True):
        raise ValueError("Configure your Git author name and email before making a commit.")

    def names(items):
        return b"".join(p.encode("utf-8") + b"\0" for p in items)

    # Mark only new paths as known so commit --only can include them.
    new = [p for p in paths if codes[p] == "??"]
    via_stdin = ("--pathspec-from-file=-", "--pathspec-file-nul")
    if new:
        _git(repo, "add", "--intent-to-add", *via_stdin, data=names(new),
             error="Git could not register the selected new files. Refresh to inspect changes.")
    _git(repo, "commit", "--only", "-m", message.strip(), *via_stdin, data=names(paths),
         error="Commit failed. Check your Git identity, signing and hooks. Refresh before retrying.")
    return _head(repo)[1]


def _target(repo, managed):
    branch, head = _head(repo)
    destination = _destination(repo)
    if not destination or not head:
        raise ValueError("Add origin and make a local commit before pushing.")
    ref = "refs/heads/" + branch
    remote = _git(repo, *_auth(destination, managed), "ls-remote", "--refs", "--heads", destination, ref,
                  error="Could not reach origin. Check the repository, connection and GitHub access.", timeout=120)
    previous = ""
    if remote:
        previous, sep, name = remote.partition("\t")
        if not sep or name != ref or not re.fullmatch(r"[0-9a-f]{40}|[0-9a-f]{64}", previous):
            raise ValueError("Git returned an unexpected remote branch.")
    return branch, head, destination, previous


def review_push(repo, managed=False):
    branch, head, destination, previous = _target(repo, managed)
    if previous == head:
        raise ValueError("This branch is already up to date.")
    if previous:
        _git(repo, "merge-base", "--is-ancestor", previous, head,
             error="The remote branch has changes. Fetch and reconcile them in Git before pushing.")
    revision = f"{previous}..{head}" if previous else head
    count = int(_git(repo, "rev-list", "--count", revision))
    names = _git(repo, "log", "--format=", "--name-only", "-z", "-m", "--no-renames", revision, "--")
    paths = tuple(sorted({p for p in names.split("\0") if p}))
    flagged = [p for p in paths if restricted(p)]
    if flagged:
        raise ValueError("Push stopped. Outgoing history includes possible private files. Review the commits in Git. "
                         + ", ".join(repr(p) for p in flagged[:3]))
    subjects = _git(repo, "log", "-n", "25", "--format=%h  %s", revision, "--")
    return PushPlan(branch, head, destination, previous, count, paths, subjects)


def push(repo, plan, managed=False):
    """Push the exact reviewed object to one branch. No force, tags, or submodule pushes."""
    if _target(repo, managed) != (plan.branch, plan.head, plan.destination, plan.previous):
        raise ValueError("The branch or destination changed. Review the push again.")
    _git(repo, *_auth(plan.destination, managed), "-c", "remote.origin.mirror=false", "push",
         "--no-follow-tags", "--recurse-submodules=no", "origin", f"{plan.head}:refs/heads/{plan.branch}",
         error="Push failed. Check write access and branch rules, then refresh and review again.", timeout=300)
    return f"Pushed {plan.head[:10]} to {plan.destination} on {plan.branch}."
