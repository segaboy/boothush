"""On-demand updates from the official, paired main-branch portable releases."""
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import subprocess
import sys

from . import update_apply
from .update_archive import extract_package
from .workspace import _get, file_hash, portable_workspace

REPO = "segaboy/boothush"
FEED = f"https://api.github.com/repos/{REPO}/releases?per_page=50"
PLATFORM = "windows-x64" if os.name == "nt" else "linux-x86_64"
ASSETS = {"windows-x64": "BootHush-Portable-Windows-x64.zip",
          "linux-x86_64": "BootHush-Portable-Linux-x86_64.tar.gz"}
TAG = re.compile(r"desktop-([1-9][0-9]{0,12})\.([1-9][0-9]{0,8})-([0-9a-f]{40})")


def identity(app):
    path = app / "update.json"
    if path.is_symlink() or not path.is_file() or path.stat().st_size > 2048:
        raise ValueError("Missing BootHush update information. Extract a fresh portable copy.")
    data = json.loads(path.read_bytes())
    if (not isinstance(data, dict) or data.get("schema") != 1 or data.get("repo") != REPO
            or data.get("platform") != PLATFORM
            or not re.fullmatch("[0-9a-f]{40}", str(data.get("revision", "")))
            or any(type(data.get(k)) is not int or data[k] < 0 for k in ("run", "attempt"))):
        raise ValueError("Invalid BootHush update information for this platform.")
    return data


def latest(releases, local):
    """Choose the highest complete official pair. Ignore unrelated project releases."""
    if not isinstance(releases, list):
        raise ValueError("GitHub did not return a release list.")
    candidates = {}
    for release in releases:
        tag = release.get("tag_name", "")
        match = TAG.fullmatch(tag)
        if not match or release.get("draft") is not False or release.get("prerelease") is not True:
            continue
        run, attempt, revision = match.groups()
        assets = release.get("assets", [])
        if len(assets) != 2 or {a.get("name") for a in assets} != set(ASSETS.values()):
            continue
        current = next(a for a in assets if a["name"] == ASSETS[PLATFORM])
        candidates[int(run), int(attempt)] = (tag, revision, current)
    if not candidates:
        raise ValueError("No tested BootHush desktop update has been published yet.")
    version = max(candidates)
    if version <= (local["run"], local["attempt"]):
        return None
    tag, revision, asset = candidates[version]
    url = f"https://github.com/{REPO}/releases/download/{tag}/{ASSETS[PLATFORM]}"
    size = asset.get("size")
    digest = asset.get("digest") or ""
    if (asset.get("browser_download_url") != url or asset.get("state") != "uploaded"
            or type(size) is not int or not 0 < size <= 256 * 1024**2
            or not re.fullmatch("sha256:[0-9a-f]{64}", digest)):
        raise ValueError("BootHush could not verify the published download information.")
    expected = dict(schema=1, repo=REPO, platform=PLATFORM, revision=revision,
                    run=version[0], attempt=version[1])
    return expected, url, size, digest[7:]


def _download(url, path, limit):
    try:
        _get(url, path, limit)
    except (OSError, ValueError, subprocess.TimeoutExpired) as exc:
        raise RuntimeError("Could not reach GitHub for updates. Check the connection and system curl, then retry.") from exc


def prepare(app, report):
    """Verify and test a candidate before closing Desktop or changing the live application."""
    ws = portable_workspace(app)
    if not ws or ws.root != app.parent:
        raise ValueError("Update requires a portable desktop or the BootHush development launcher.")
    local = identity(app)
    work = ws.root / (".bh-update-" + secrets.token_hex(8))
    work.mkdir(mode=0o700)
    keep = False
    try:
        (work / "owner").write_text(work.name, encoding="ascii")
        (work / "original.json").write_bytes((app / "update.json").read_bytes())
        index = work / "releases.json"
        _download(FEED, index, 8 * 1024**2)
        selected = latest(json.loads(index.read_bytes()), local)
        if not selected:
            return None
        expected, url, size, digest = selected
        report(f"Downloading BootHush {expected['run']}.{expected['attempt']} from GitHub…")
        archive = work / ASSETS[PLATFORM]
        _download(url, archive, size)
        if archive.stat().st_size != size or file_hash(archive) != digest:
            raise ValueError("The update failed its SHA-256 or size check. BootHush is unchanged.")
        report("Checking the update and running its built-in game test…")
        stage = work / "payload"
        stage.mkdir()
        candidate = extract_package(archive, stage, PLATFORM)
        archive.unlink()
        if identity(candidate / "App") != expected:
            raise ValueError("Downloaded BootHush build does not match the published revision.")
        try:
            update_apply.check_launch(candidate)
        except (OSError, subprocess.SubprocessError) as exc:
            raise RuntimeError("The new BootHush failed its game test. Your current version is unchanged.") from exc
        # Keep the updater itself outside both directories being exchanged.
        shutil.copyfile(app / "desktop/update_apply.py", work / "apply.py")
        if os.name == "nt":
            shutil.copytree(app / "python", work / "python", ignore=shutil.ignore_patterns("tcl", "__pycache__"))
        keep = True
        return work
    finally:
        if not keep:
            update_apply._check(work)
            shutil.rmtree(work)


def handoff(work):
    """Start the updater in its own runtime. It waits until the desktop authorizes the swap."""
    update_apply._check(work)
    python = work / "python/python.exe" if os.name == "nt" else Path(sys.executable)
    command = [python, "-I", "-B", work / "apply.py"]
    options = dict(cwd=work.parent, env=update_apply._environment(), creationflags=update_apply.HIDDEN,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    # Exercise the detached runtime without making any changes.
    if subprocess.run(command, input=b"", timeout=15, **options).returncode != 2:
        raise RuntimeError("The update helper could not start. BootHush is unchanged.")
    return subprocess.Popen(command, stdin=subprocess.PIPE, **options)
