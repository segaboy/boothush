"""Small standalone portable updater, run from a private directory after Desktop exits."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

LAUNCHER = "BootHush.exe" if os.name == "nt" else "BootHush"
HIDDEN = getattr(subprocess, "CREATE_NO_WINDOW", 0)
TRANSACTION = re.compile(r"\.bh-update-[0-9a-f]{16}")
MARKER = "boothush.portable.v1"


def _check(work):
    if (not TRANSACTION.fullmatch(work.name) or work.resolve(strict=True) != work
            or work.is_symlink() or not work.is_dir()):
        raise ValueError("Invalid update directory.")


def _normal(path):
    return not path.is_symlink() and path.resolve(strict=True) == path


def _environment():
    return {k: v for k, v in os.environ.items()
            if not k.upper().startswith(("BOOTHUSH_", "TCL", "TK_", "PYTHON"))}


def check_launch(home):
    """Exercise the actual launcher and the bundled guest, with no window or audio."""
    subprocess.run([home / LAUNCHER, "--self-test"], cwd=home, env=_environment(),
                   stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                   creationflags=HIDDEN, timeout=100, check=True)


def _rename(source, target):
    if target.exists() or target.is_symlink():
        raise FileExistsError(target)
    # Windows may still be releasing handles from the old process.
    for attempt in range(41):
        try:
            source.rename(target)
            return
        except PermissionError:
            if attempt == 40:
                raise
            time.sleep(.2)


def replace_app(work, restart):
    """Move only the launcher and App. Undo completed moves in reverse on failure."""
    _check(work)
    home = work.parent
    payload = work / "payload" / "BootHush"
    previous = work / "previous"
    previous.mkdir()
    lock = home / ".bh-updating"
    with lock.open("xb"):
        pass
    try:
        for base in (home, payload):
            if (not all(_normal(base / name) for name in ("App", LAUNCHER)) or
                    (base / "App/BootHush.portable").read_text(encoding="utf-8").strip() != MARKER):
                raise ValueError("Invalid portable folder.")
        if (home / "App/update.json").read_bytes() != (work / "original.json").read_bytes():
            raise ValueError("Another update has already changed this copy.")
        moves = []
        try:
            for name in ("App", LAUNCHER):
                for src, dst in ((home / name, previous / name), (payload / name, home / name)):
                    _rename(src, dst)
                    moves.append((src, dst))
            check_launch(home)
            restart(home, work, "updated")
        except Exception:
            for src, dst in reversed(moves):
                _rename(dst, src)
            raise
    finally:
        lock.unlink(missing_ok=True)


def _restart(home, work, outcome):
    env = _environment()
    env["BOOTHUSH_UPDATE_RESULT"] = outcome + "/" + work.name
    subprocess.Popen([home / LAUNCHER], cwd=home, env=env, stdin=subprocess.DEVNULL,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, creationflags=HIDDEN)


def finish(home):
    """Only the successfully relaunched desktop removes the verified update's temporary files."""
    status, _, name = os.environ.pop("BOOTHUSH_UPDATE_RESULT", "").partition("/")
    if status not in ("updated", "restored") or not TRANSACTION.fullmatch(name):
        return ""
    work = home / name
    try:
        _check(work)
        if (work / "owner").read_text(encoding="ascii") != name:
            return ""
        # On rollback the previous folder must be empty before any cleanup.
        if status == "restored" and (work / "previous").exists() and any((work / "previous").iterdir()):
            return f"Update interrupted. Check the earlier version in {work / 'previous'}."
        shutil.rmtree(work)
    except (OSError, ValueError):
        return f"Check the update folder after closing BootHush. {work}"
    if status == "restored":
        return "Update failed. Your previous BootHush is still in place. Close other copies and try again."
    return "BootHush updated successfully."


def main():
    work = Path(__file__).resolve().parent
    _check(work)
    # An aborted download or a Desktop crash before handing off must never install anything.
    if sys.stdin.buffer.read() != b"install":
        return 2
    try:
        replace_app(work, _restart)
    except Exception:
        _restart(work.parent, work, "restored")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
