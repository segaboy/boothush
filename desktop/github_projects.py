"""Find project markers in repositories owned by the signed-in GitHub account."""
import base64
from dataclasses import dataclass
import json
import os
from pathlib import Path
from queue import Empty, Queue
import re
import shutil
import subprocess
import tempfile
from threading import Event, Thread

from sdk.project import MAX_BYTES, check, parse_marker
from . import project_git
from .workspace import HIDDEN, parse_repo


@dataclass(frozen=True)
class Game:
    repository: str
    private: bool
    archived: bool
    marker: dict


@dataclass(frozen=True)
class Catalog:
    owner: str
    games: tuple
    scanned: int
    skipped: int


class AccessError(RuntimeError):
    """Stop all workers if the account cannot be used or GitHub limits requests."""


def _credential(managed):
    # Use the same helper as HTTPS clone, outside any project configuration.
    # Never write the credential, echo Git diagnostics, or ask for input here.
    message = "Open Git and sign in to GitHub, then choose My GitHub projects again."
    with tempfile.TemporaryDirectory(prefix="BootHush account ") as directory:
        reply = project_git._git(
            directory, *project_git._auth("https://github.com/", managed),
            "-c", "credential.interactive=false", "credential", "fill",
            data=b"protocol=https\nhost=github.com\n\n", timeout=30, error=message)
    secret = next((line[9:] for line in reply.splitlines() if line.startswith("password=")), "")
    if not re.fullmatch(r"[A-Za-z0-9_.~-]{1,1024}", secret):
        raise AccessError(message)
    return secret


def _request(curl, secret, path, limit):
    # No redirects, no curlrc, no token in URLs, arguments or environment.
    # Path components are built locally from validated GitHub repository names.
    try:
        response = subprocess.run(
            [str(curl), "--disable", "--silent", "--proto", "=https",
             "--max-filesize", str(limit), "--max-time", "20", "--user-agent", "BootHush-Desktop",
             "--header", "Accept: application/vnd.github+json", "--config", "-",
             "--write-out", "\n%{http_code}", "https://api.github.com" + path],
            input=('header = "Authorization: Bearer ' + secret + '"\n').encode("ascii"),
            capture_output=True, creationflags=HIDDEN, timeout=25)
    except (OSError, subprocess.TimeoutExpired):
        raise RuntimeError("GitHub did not respond. Check curl and your connection.") from None
    body, _, status = response.stdout.rpartition(b"\n")
    if status == b"401":
        raise AccessError("GitHub declined the saved sign-in. Sign in again on the Git tab.")
    if status in (b"403", b"429"):
        raise AccessError("GitHub limited access. Check repository permissions or try again later.")
    if status == b"404":
        return None
    if response.returncode or status != b"200" or len(body) > limit:
        raise RuntimeError("Could not read projects from GitHub. Check permissions and connectivity.")
    try:
        return json.loads(body)
    except (ValueError, RecursionError):
        raise RuntimeError("GitHub returned an unreadable response.") from None


def _marker(get, name):
    # Omitting ref asks GitHub for the default branch, even when it isn't main.
    item = get(f"/repos/{name}/contents/game.json", MAX_BYTES * 2)
    if item is None or not isinstance(item, dict) or item.get("type") != "file":
        return None
    if (item.get("encoding") != "base64" or not isinstance(item.get("content"), str)
            or not isinstance(item.get("size"), int) or not 0 < item["size"] <= MAX_BYTES):
        return None
    try:
        data = base64.b64decode(item["content"].replace("\n", ""), validate=True)
        if len(data) == item["size"]:
            return parse_marker(data)
    except ValueError:
        pass  # An unrelated game's JSON is not a BootHush marker.
    return None


def scan(get, progress):
    account = get("/user", 256 * 1024)
    owner = account.get("login") if isinstance(account, dict) else None
    if not isinstance(owner, str) or not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9-]{0,38}", owner):
        raise AccessError("GitHub did not identify the account. Sign in again on the Git tab.")
    pending, results, seen = Queue(), Queue(), set()
    page = 1
    while True:
        items = get(f"/user/repos?type=owner&sort=full_name&direction=asc&per_page=100&page={page}",
                    4 * 1024 * 1024)
        if not isinstance(items, list) or len(items) > 100:
            raise RuntimeError("Could not read the list of repositories from GitHub.")
        previous = len(seen)
        for item in items:
            name = item.get("full_name") if isinstance(item, dict) else None
            if not isinstance(name, str) or name.casefold() in seen:
                continue
            try:
                user, repo = parse_repo(name)
            except ValueError:
                continue
            if user.casefold() != owner.casefold() or name != f"{user}/{repo}":
                continue
            seen.add(name.casefold())
            pending.put((name, bool(item.get("private")), bool(item.get("archived"))))
        if len(items) < 100:
            break
        if len(seen) == previous:
            raise RuntimeError("GitHub returned a repeated or unreadable page. Try again.")
        page += 1

    stopped = Event()

    def worker():
        while not stopped.is_set():
            try:
                name, private, archived = pending.get_nowait()
            except Empty:
                return
            try:
                marker = _marker(get, name)
                results.put(Game(name, private, archived, marker) if marker else None)
            except Exception as error:
                if isinstance(error, AccessError) or not isinstance(error, RuntimeError):
                    stopped.set()
                results.put(error)

    count = len(seen)
    progress(f"Checking {count} repositories owned by {owner} for game.json.")
    workers = [Thread(target=worker) for _ in range(min(4, count))]
    for thread in workers:
        thread.start()
    games, skipped = [], 0
    try:
        for i in range(count):
            result = results.get()
            if isinstance(result, Exception):
                if isinstance(result, AccessError) or not isinstance(result, RuntimeError):
                    raise result
                skipped += 1
            elif result:
                games.append(result)
            if (i + 1) % 10 == 0:
                progress(f"Checked {i + 1} of {count} repositories. Found {len(games)} games.")
    finally:
        stopped.set()
        for thread in workers:
            thread.join()
    games.sort(key=lambda g: (g.marker["title"].casefold(), g.repository.casefold()))
    return Catalog(owner, tuple(games), count, skipped)


def discover(managed, progress):
    curl = (Path(os.environ["SystemRoot"]) / "System32/curl.exe"
            if os.name == "nt" else shutil.which("curl"))
    if not curl or not Path(curl).is_file():
        raise FileNotFoundError("Install curl to find GitHub projects or open a local folder.")
    secret = _credential(managed)
    return scan(lambda path, limit: _request(curl, secret, path, limit), progress)


def local_folder(workspace, game, development):
    _, name = parse_repo(game.repository)
    candidates = [workspace.projects / name]
    if development:
        candidates.append(workspace.root / name)
    for folder in candidates:
        if folder.exists() or folder.is_symlink():
            return folder
    return None


def _matches_origin(folder, name):
    project_git._root(folder)
    for url in (project_git._git(folder, "remote", "get-url", "--all", "origin"),
                project_git._destination(folder)):
        for prefix in ("https://github.com/", "git@github.com:", "ssh://git@github.com/"):
            if url.startswith(prefix) and url[len(prefix):].rstrip("/").removesuffix(".git").casefold() == name.casefold():
                break
        else:
            return False
    return True


def acquire(workspace, game, development, managed, expected_local):
    """Resolve the user's explicit Open or Clone action without switching between the two."""
    folder = local_folder(workspace, game, development)
    if folder != expected_local:
        raise ValueError("The project folder changed. Select the project again.")
    if folder is None:
        folder = workspace.clone(game.repository, managed)
    if folder.resolve() != folder or folder.is_symlink() or not (folder / ".git").exists():
        raise ValueError("This name is already in use. Choose Open folder to inspect it manually.")
    if not _matches_origin(folder, game.repository):
        raise ValueError("This folder has a different Git origin. No changes made. Check the project folder.")
    if check(folder)["game_id"] != game.marker["game_id"]:
        raise ValueError("The local game ID differs from GitHub. Check the folder and refresh the list.")
    return folder
