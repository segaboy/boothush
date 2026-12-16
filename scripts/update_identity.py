"""Stamp each portable package with its source commit and desktop update sequence."""
import json
import os
from pathlib import Path
import re
import subprocess


REPO = "segaboy/boothush"
ROOT = Path(__file__).resolve().parents[1]


def update_identity(platform):
    if platform not in ("windows-x64", "linux-x86_64"):
        raise ValueError("Unknown desktop update platform")
    if (os.environ.get("GITHUB_REPOSITORY", "").lower() == REPO
            and os.environ.get("GITHUB_EVENT_NAME") == "push"
            and os.environ.get("GITHUB_REF") == "refs/heads/main"):
        revision = os.environ["GITHUB_SHA"]
        run, attempt = int(os.environ["GITHUB_RUN_NUMBER"]), int(os.environ["GITHUB_RUN_ATTEMPT"])
        if min(run, attempt) < 1 or not re.fullmatch("[0-9a-f]{40}", revision):
            raise ValueError("Invalid desktop release identity")
    else:
        # A local, PR or manual package can upgrade to the first published pair.
        run = attempt = 0
        try:
            revision = subprocess.check_output(
                ["git", "rev-parse", "--verify", "HEAD"], cwd=ROOT, timeout=10,
                stderr=subprocess.DEVNULL, encoding="ascii").strip()
        except (OSError, subprocess.SubprocessError):
            revision = ""
        if not re.fullmatch("[0-9a-f]{40}", revision):
            revision = "0" * 40
    identity = dict(schema=1, repo=REPO, platform=platform, revision=revision, run=run, attempt=attempt)
    return (json.dumps(identity, sort_keys=True, separators=(",", ":")) + "\n").encode("utf-8")
