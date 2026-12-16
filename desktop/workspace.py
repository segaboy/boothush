"""User-owned BootHush projects, separate builds and explicit repo acquisition."""
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

GITHUB = re.compile(r"(?:https://github\.com/)?([a-zA-Z0-9][a-zA-Z0-9-]{0,38})/"
                    r"([a-zA-Z0-9._-]{1,100})/?")
HIDDEN = getattr(subprocess, "CREATE_NO_WINDOW", 0)
MAX_RELEASE = 512 * 1024 * 1024
PORTABLE = "boothush.portable.v1"


def config_path():
    if os.name == "nt":
        return Path(os.environ["LOCALAPPDATA"]) / "BootHush" / "settings.json"
    base = Path(os.environ.get("XDG_CONFIG_HOME") or Path.home() / ".config")
    return base / "boothush" / "settings.json"


def configured_root():
    path = config_path()
    if not path.is_file():
        return None
    settings = json.loads(path.read_text(encoding="utf-8-sig"))
    if not isinstance(settings, dict) or not isinstance(settings.get("workspace"), str):
        raise ValueError("Choose a workspace folder.")
    return Path(settings["workspace"])


def portable_workspace(app):
    """Derive paths from this copy only. Never redirect a broken portable copy to user settings."""
    tag = app / "BootHush.portable"
    if not tag.is_file() and not tag.is_symlink():
        return None
    if (app.name != "App" or tag.is_symlink() or tag.stat().st_size > 80
            or tag.read_text(encoding="utf-8").strip() != PORTABLE):
        raise ValueError("Unrecognized BootHush portable folder. Extract a fresh copy of the entire archive.")
    try:
        return Workspace.prepare(app.parent, install=app)
    except (ValueError, OSError) as exc:
        raise ValueError("Move the whole BootHush folder to a writable location outside Git, "
                         "then run it again.\n\n" + str(exc)) from exc


def in_repo(path):
    return any((p / ".git").exists() or (p / ".git").is_symlink()
               or p.name.casefold() == ".git" or
               ((p / "HEAD").is_file() and (p / "objects").is_dir() and (p / "refs").is_dir())
               for p in (path, *path.parents))


def probe(path):
    """Check create, rename and delete in our own new subdirectory only."""
    with tempfile.TemporaryDirectory(dir=path, prefix=".bh-access-") as folder:
        source = Path(folder) / "check"
        source.write_bytes(b"ok")
        source.rename(source.with_suffix(".ok"))


@dataclass(frozen=True)
class Workspace:
    root: Path
    projects: Path
    builds: Path

    @classmethod
    def prepare(cls, path, *, save=False, install=None, exe=None):
        path = Path(path).expanduser()
        if not path.is_absolute():
            raise ValueError("Choose a full path to a writable workspace.")
        root = path.resolve()
        if in_repo(root) or root == Path(root.anchor):
            raise ValueError("Choose a folder outside Git repositories and below the drive root.")
        if install and (root == install or install in root.parents):
            raise ValueError("Keep your workspace outside the BootHush installation.")
        ws = cls(root, root / "Projects", root / "Builds")
        for folder in (root, ws.projects, ws.builds):
            if folder.resolve() != folder or in_repo(folder):
                raise ValueError(f"Choose a workspace with separate, ordinary folders for {folder.name}.")
            folder.mkdir(parents=True, exist_ok=True)
            probe(folder)
        if save:
            settings = config_path()
            settings.parent.mkdir(parents=True, exist_ok=True)
            config = {"workspace": str(root)}
            if install and exe:
                config.update(BOOTHUSH_EXE=str(exe), BOOTHUSH_SDK=str(install / "sdk"),
                              BOOTHUSH_BUILDS=str(ws.builds))
            with tempfile.TemporaryDirectory(dir=settings.parent) as staging:
                scratch = Path(staging) / "settings.json"
                scratch.write_text(json.dumps(config), encoding="utf-8")
                os.replace(scratch, settings)
        return ws

    def check_outputs(self):
        if self.builds.resolve() != self.builds or in_repo(self.builds):
            raise ValueError("Builds must remain outside every Git repository.")

    def new_folder(self, name):
        if (not re.fullmatch(r"[A-Za-z0-9_-][A-Za-z0-9_ .-]{0,99}", name)
                or name.endswith((".", " ")) or ".." in name or reserved(name)):
            raise ValueError("Use a short project name with letters, numbers, spaces, dots, - or _.")
        dest = self.projects / name
        if self.projects.resolve() != self.projects or in_repo(self.projects):
            raise ValueError("Projects must be a workspace directory outside Git.")
        if dest.exists() or dest.is_symlink():
            raise FileExistsError(f"{dest} already exists. Open the project instead.")
        return dest

    def create_project(self, name):
        dest = self.new_folder(name)
        dest.mkdir()
        probe(dest)
        return dest

    def clone(self, repo, managed=False):
        """Clone an explicit GitHub project, leaving existing folders alone."""
        owner, name = parse_repo(repo)
        dest = self.new_folder(name)
        git = shutil.which("git")
        if not git:
            raise FileNotFoundError("Install Git to clone a project, or open an existing folder.")
        # Use a new, empty destination. Never update, reset or replace a checkout.
        dest.mkdir()
        env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
        env.update(GIT_TERMINAL_PROMPT="0", GCM_INTERACTIVE="never")
        try:
            proc = subprocess.run(
                [git, *(("-c", "credential.helper=", "-c", "credential.helper=manager") if managed else ()),
                 "-c", "credential.interactive=false", "clone", "--quiet", "--",
                 f"https://github.com/{owner}/{name}.git", str(dest)],
                cwd=self.projects, stdin=subprocess.DEVNULL, capture_output=True,
                timeout=300, env=env, creationflags=HIDDEN)
            if proc.returncode:
                raise ValueError("Git could not clone the project. Check the URL and connection. "
                                 "For a private project, sign in on the Git tab first.")
        except Exception:
            # Git usually cleans up on failure. Never recursively delete a partial checkout.
            try:
                dest.rmdir()
            except OSError:
                pass
            raise
        probe(dest)
        return dest

    def assemble(self, bh, source, media):
        """Use a fresh attempt folder and expose only a verified cartridge."""
        from port import build_port
        self.check_outputs()
        with tempfile.TemporaryDirectory(prefix=".assemble-", dir=self.builds) as stage:
            temp = Path(stage) / "game.bhc"
            info = build_port(bh, source, media, temp)
            manifest = info["manifest"]
            if manifest.get("private_media") is not True:
                raise ValueError("Missing private media declaration.")
            name = f'{manifest["game_id"]}-{manifest["version"]}-{manifest["build"]}'
            output = self.builds / f"{name}-private-{info['sha256'][:12]}.bhc"
            if output.exists():
                if output.is_symlink() or not output.is_file() or file_hash(output) != info["sha256"]:
                    raise FileExistsError(f"Conflicting output. Move the existing file first: {output}")
            elif os.name == "nt":
                temp.rename(output)
            else:
                os.link(temp, output)
            return output, info


def file_hash(path):
    digest = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024**2), b""):
            digest.update(chunk)
    return digest.hexdigest()


def reserved(name):
    return re.fullmatch(r"CON|PRN|AUX|NUL|LPT\d|COM\d", name.split(".")[0].rstrip(), re.I)


def parse_repo(url):
    match = GITHUB.fullmatch(url.strip())
    if not match:
        raise ValueError("Enter a GitHub HTTPS URL or owner/repository.")
    owner, name = match.groups()
    name = name.removesuffix(".git")
    if (not name or name.startswith(".") or name.endswith(".") or ".." in name
            or reserved(name)):
        raise ValueError("Choose a repository with a portable directory name.")
    return owner, name


def _get(url, dest, limit):
    executable = (Path(os.environ["SystemRoot"]) / "System32/curl.exe"
                  if os.name == "nt" else shutil.which("curl"))
    if not executable or not Path(executable).is_file():
        raise FileNotFoundError("Open a downloaded .bhp instead, or install curl for public releases.")
    run = subprocess.run([str(executable), "--disable", "--fail", "--silent", "--show-error",
                          "--proto", "=https", "--proto-redir", "=https", "--location",
                          "--max-redirs", "5", "--max-filesize", str(limit), "--max-time", "120",
                          "--user-agent", "BootHush-Desktop", "--output", str(dest), url],
                         stdin=subprocess.DEVNULL, capture_output=True, creationflags=HIDDEN, timeout=130)
    if run.returncode or not dest.is_file() or dest.stat().st_size > limit:
        raise ValueError("Could not download a public port release. Check the connection or open a local .bhp.")


def fetch_port(repo, directory):
    """Read a public project's prepared release without cloning or running scripts."""
    owner, name = parse_repo(repo)
    target = Path(directory)
    api = target / "release.json"
    _get(f"https://api.github.com/repos/{owner}/{name}/releases/latest", api, 4 * 1024**2)
    release = json.loads(api.read_bytes())
    assets = [a for a in release.get("assets", []) if a.get("name", "").lower().endswith(".bhp")]
    if len(assets) != 1:
        raise ValueError("The latest release needs exactly one .bhp. Open a specific .bhp or port folder.")
    asset = assets[0]
    url = asset["browser_download_url"]
    if (not 0 < asset["size"] <= MAX_RELEASE or
            not url.lower().startswith(f"https://github.com/{owner}/{name}/releases/download/".lower())):
        raise ValueError("Unexpected release URL or size. Choose a local .bhp instead.")
    port = target / "release.bhp"
    _get(url, port, asset["size"])
    if port.stat().st_size != asset["size"] or (
            asset.get("digest") and asset["digest"] != "sha256:" + file_hash(port)):
        raise ValueError("Incomplete or mismatched release download.")
    return port


def handoff(ws, repo, root, exe, *, development=False):
    """No media filenames or data in the prompt."""
    engine = ""
    if development:
        command = ".\\BootHush-Dev.ps1 -SelfTest" if os.name == "nt" else "sh ./BootHush-Dev.sh --self-test"
        engine = (
            f"Developer mode. The shared BootHush source is {root}. Read {root / 'AGENTS.md'} "
            f"and {root.parent / 'AGENTS.md'} if present. Check access and pending work in both repos. "
            "Extend BootHush as needed for the requested port. Keep game logic in the game repo. "
            f"After engine edits run {command} in that checkout, then the relevant regressions. "
            f"Use BOOTHUSH_BOARD_LIBRARY={os.environ.get('BOOTHUSH_DEV_LIBRARY') or os.environ.get('BOOTHUSH_BOARD_LIBRARY', '')} with this build. "
            "Record minimum_boothush_revision in project.lock.json for the tested commit. "
            "Flag dependencies on uncommitted code separately. Report both repos independently.\n")
    return (
        f"Open the trusted BootHush project at {repo}.\n"
        f"{engine}"
        f"Use this copy of BootHush for this session. Set BOOTHUSH_SDK={root / 'sdk'} "
        f"and BOOTHUSH_EXE={exe}. Do not commit machine paths or clone the emulator.\n"
        f"Set BOOTHUSH_BUILDS={ws.builds} for output outside every repository. "
        f"For a new project, copy {root / 'examples' / 'project_paths.py'} to tools/project_paths.py. "
        "Use discover() in project tools so moving the whole folder keeps working.\n"
        "Confirm your own write access in the project and Builds by creating, renaming and deleting "
        "a new temporary file in each. Report any sandbox restrictions without changing permissions.\n"
        "Read the project's README.md and AGENTS.md if present and the BootHush game development guide "
        f"at {root / 'docs' / 'game-development.md'}. For a new empty project, initialize Git on main "
        f"and follow {root / 'docs' / 'project-layout.md'}. Keep a boothush.project.v1 game.json "
        "and matching project.lock.json at the root. Check project.lock.json for compatibility before building. "
        f"Validate the checkout with python -B \"{root / 'sdk' / 'project.py'}\" check \"{repo}\". "
        "Preserve hardware pins and existing work. "
        "Keep original media and derived assets outside Git. Use synthetic fixtures in source control. "
        "Verify the cartridge and run a bounded headless test. Report the cartridge path and guest result. "
        "Do not push or publish without an explicit request.")
