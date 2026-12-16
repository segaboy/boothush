"""Portable discovery for a game's tools directory. This module runs no project code."""
import json
import os
from pathlib import Path


def _local_paths():
    # Locate by the helper's own directory. A caller's working directory can be anywhere.
    here = Path(__file__).resolve().parent
    app = None
    if here.name == "tools" and here.parent.parent.name == "Projects":
        app = here.parents[2] / "App"
    elif here.name == "examples" and here.parent.name == "App":
        app = here.parent
    if app:
        marker = app / "BootHush.portable"
        if marker.is_file():
            if (app.is_symlink() or marker.is_symlink() or marker.stat().st_size > 80
                    or marker.read_text(encoding="utf-8").strip() != "boothush.portable.v1"):
                raise ValueError("Unsupported BootHush portable folder.")
            name = "boothush.exe" if os.name == "nt" else "boothush"
            return {"BOOTHUSH_EXE": str(app / "bin" / name), "BOOTHUSH_SDK": str(app / "sdk"),
                    "BOOTHUSH_BUILDS": str(app.parent / "Builds")}
    if os.name == "nt":
        path = Path(os.environ["LOCALAPPDATA"]) / "BootHush" / "settings.json"
    else:
        path = Path(os.environ.get("XDG_CONFIG_HOME") or Path.home() / ".config") / "boothush/settings.json"
    return json.loads(path.read_text(encoding="utf-8-sig")) if path.is_file() else {}


def discover():
    """Return executable, SDK and build root. Check project pins before using them."""
    keys = ("BOOTHUSH_EXE", "BOOTHUSH_SDK", "BOOTHUSH_BUILDS")
    settings = {} if all(os.environ.get(k) for k in keys) else _local_paths()
    paths = []
    for key in keys:
        value = os.environ.get(key) or settings.get(key)
        if not isinstance(value, str) or not Path(value).is_absolute():
            raise ValueError(f"Open BootHush Desktop once or supply an absolute {key}.")
        paths.append(Path(value).resolve(strict=True))
    exe, sdk, builds = paths
    if not exe.is_file() or not (sdk / "boothush.py").is_file() or not builds.is_dir():
        raise ValueError("Check the BootHush application and workspace folders.")
    if any((p / ".git").exists() for p in (builds, *builds.parents)):
        raise ValueError("Choose BOOTHUSH_BUILDS outside Git.")
    return exe, sdk, builds


if __name__ == "__main__":
    for location in discover():
        print(location)
