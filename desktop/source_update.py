"""Update only the developer launcher's own clean, official BootHush checkout."""
from pathlib import Path
import re

from .project_git import _git

CHECKOUT = Path(__file__).resolve().parents[1]
UPSTREAM = "refs/remotes/origin/main"
OFFICIAL = re.compile(r"(?:https://github\.com/|git@github\.com:|ssh://git@github\.com/)"
                      r"segaboy/boothush(?:\.git)?/?", re.ASCII | re.IGNORECASE)
IN_PROGRESS = ("MERGE_HEAD", "CHERRY_PICK_HEAD", "REVERT_HEAD", "REBASE_HEAD",
               "rebase-apply", "rebase-merge", "sequencer", "BISECT_START", "index.lock")


def _ready(root):
    info = _git(root, "rev-parse", "--show-toplevel", "--absolute-git-dir", "--verify", "HEAD",
                error="Open a Git checkout using the BootHush development launcher.").splitlines()
    if len(info) != 3 or Path(info[0]).resolve() != root:
        raise ValueError("Update must run from the root of the BootHush checkout.")
    if any((Path(info[1]) / marker).exists() for marker in IN_PROGRESS):
        raise ValueError("Finish the current Git operation in BootHush before updating.")
    refs = _git(root, "rev-parse", "--symbolic-full-name", "HEAD", "@{upstream}", optional=True)
    if refs != "refs/heads/main\n" + UPSTREAM:
        raise ValueError("Switch BootHush to main tracking origin/main before updating.")
    origin = _git(root, "remote", "get-url", "--all", "origin", optional=True)
    if not origin or not OFFICIAL.fullmatch(origin):
        raise ValueError("Update requires the official segaboy/boothush GitHub origin.")
    if _git(root, "status", "--porcelain=v1", "-z", "--untracked-files=all", "--ignore-submodules=none"):
        raise ValueError("BootHush has local changes. Review and save them in Git before updating.")
    return info[2]


def update_checkout(root: Path) -> str:
    root = Path(root).resolve(strict=True)
    if root != CHECKOUT or not (root / "scripts/dev_launcher.py").is_file():
        raise ValueError("Only the BootHush checkout running Developer Mode can update itself.")
    before = _ready(root)
    # Use only the named branch. Ignore configured fetch refspecs and pruning.
    _git(root, "fetch", "--no-tags", "--no-recurse-submodules", "--no-prune",
         "--no-write-fetch-head", "--refmap=", "origin", "refs/heads/main:" + UPSTREAM,
         error="Could not fetch BootHush main. Check the connection and Git access.", timeout=120)
    target = _git(root, "rev-parse", "--verify", UPSTREAM + "^{commit}")
    if before != _ready(root):
        raise ValueError("The BootHush checkout changed while checking for updates. Try again.")
    if target == before:
        return f"BootHush is up to date on main ({before[:10]})."
    _git(root, "merge-base", "--is-ancestor", before, target,
         error="Local main has independent commits. Reconcile the BootHush checkout in Git first.")
    _git(root, "-c", "submodule.recurse=false", "-c", "branch.main.mergeOptions=",
         "merge", "--ff-only", "--no-autostash",
         "--no-overwrite-ignore", "--no-edit", "--no-stat", target,
         error="Git could not fast-forward BootHush. Check for conflicting files in the checkout.")
    if _git(root, "rev-parse", "--verify", "HEAD") != target:
        raise RuntimeError("BootHush did not reach the requested revision. Check the checkout in Git.")
    return f"BootHush updated to {target[:10]}. Relaunch BootHush-Dev to rebuild and use the new version."
