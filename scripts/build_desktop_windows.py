"""Build a portable Windows desktop ZIP or the optional per-user installer.

Use a standard 64-bit Python.org CPython 3.12 build with Tcl/Tk on Windows.
Example: python -I -B scripts/build_desktop_windows.py --sdk out/package
         --sample out/ship.bhc --portable --output out/BootHush-Portable-Windows-x64.zip
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
from zipfile import ZipFile, ZIP_DEFLATED, ZipInfo

sys.path.insert(0, str(Path(__file__).resolve().parent))
from update_identity import update_identity

ROOT = Path(__file__).resolve().parents[1]
WINDOWS = ROOT / "desktop" / "windows"

# Exact distribution inputs. Do not include site packages, certificate stores,
# local startup overrides, pip, private Python configuration, debug symbols,
# demos, precompiled bytecode (which can embed absolute paths), or tests.
MODULES = """
    __future__ _collections_abc _compat_pickle _compression _markupbase _py_abc _pydatetime
    _pyio _sitebuiltins _strptime _weakrefset abc argparse ast base64 bisect bz2 calendar
    codecs contextlib contextvars copy copyreg dataclasses datetime decimal difflib dis
    enum errno fnmatch fractions functools genericpath gettext glob gzip hashlib heapq
    hmac inspect io ipaddress keyword linecache locale lzma mimetypes ntpath nturl2path
    numbers opcode operator optparse os pathlib pickle pickletools pkgutil platform
    plistlib posixpath pprint queue quopri random reprlib runpy secrets selectors shlex
    shutil signal site sre_compile sre_constants sre_parse stat string struct subprocess
    sysconfig tempfile textwrap threading token tokenize traceback types typing uuid
    warnings weakref webbrowser zipimport
""".split()
PACKAGES = ("collections", "ctypes", "encodings", "importlib", "json",
            "logging", "re", "tkinter", "zipfile")
EXTENSIONS = """
    _bz2.pyd _ctypes.pyd _decimal.pyd _lzma.pyd _queue.pyd _tkinter.pyd _uuid.pyd
    libffi-8.dll select.pyd tcl86t.dll tk86t.dll unicodedata.pyd
""".split()


def runtime(root):
    if not (root / "python312.dll").is_file():
        raise ValueError("Use 64-bit Windows CPython 3.12 with the Tcl/Tk option")
    for name in ("python.exe", "pythonw.exe", "python312.dll", "LICENSE.txt",
                 "vcruntime140.dll", "vcruntime140_1.dll"):
        yield "python/" + name, root / name
    yield "python/python312._pth", b"Lib\nDLLs\n.\n../sdk\n..\n"
    for name in EXTENSIONS:
        yield "python/DLLs/" + name, root / "DLLs" / name
    # Python.org's Tcl/Tk distribution can link against a separate zlib
    # (CPython PCbuild/tcltk.props). Other distributions link it statically.
    for zlib in (root / "DLLs/zlib1.dll", root / "zlib1.dll"):
        if zlib.is_file():
            yield "python/DLLs/zlib1.dll", zlib
            break
    for name in MODULES:
        path = root / "Lib" / (name + ".py")
        if path.is_file():
            yield "python/Lib/" + path.name, path
    yield "python/Lib/urllib/__init__.py", root / "Lib/urllib/__init__.py"
    yield "python/Lib/urllib/parse.py", root / "Lib/urllib/parse.py"
    for package in PACKAGES:
        for file in (root / "Lib" / package).rglob("*.py"):
            if any(p in file.parts for p in ("test", "tests", "macholib")) or file.name == "tix.py":
                continue
            yield "python/" + file.relative_to(root).as_posix(), file
    for name in ("tcl8", "tcl8.6", "tk8.6"):
        for file in (root / "tcl" / name).rglob("*"):
            if file.is_file() and "demos" not in file.parts and (
                    file.suffix in (".tcl", ".enc", ".msg", ".tm", ".gif", ".png", ".terms", ".xbm")
                    or file.name == "tclIndex" or "tzdata" in file.parts):
                yield "python/" + file.relative_to(root).as_posix(), file
    yield "third_party/libffi/LICENSE.txt", WINDOWS / "libffi-LICENSE.txt"


def application(sdk, sample, launcher, demo):
    yield "BootHush.exe", launcher
    for name in ("bin/boothush.exe", "bin/boothush_board.dll"):
        yield name, sdk / name
    for folder in ("desktop", "sdk"):
        for file in (ROOT / folder).glob("*.py"):
            yield folder + "/" + file.name, file
    for name in ("game-development.md", "project-layout.md", "project.schema.json",
                 "cartridges.md", "ports.md", "desktop.md", "machine-player.md",
                 "machines.md", "machine-sdk.md", "board-api.md", "cartridge-proposal.md"):
        source = ROOT / "docs" / name
        if source.is_file():
            yield "docs/" + name, source
    for name in ("boards/idea0002-full-v17.lock.json", "docs/boothush.machine.v1.schema.json",
                 "third_party/moira/LICENSE", "third_party/moira/UPSTREAM.md",
                 "third_party/mame-i286/LICENSE", "third_party/mame-i286/README.md"):
        yield name, ROOT / name
    yield "examples/Starship.bhc", sample
    yield "examples/project_paths.py", ROOT / "examples/project_paths.py"
    for name in ("README.txt", "Starship.bhp", "Starfield.bin", "Starship/port.json",
                 "Starship/board/base.lock.json", "Starship/board/machine.bhm", "Starship/game/ship.bin"):
        yield "examples/port-demo/" + name, demo / name


def compile_exe(output, component, payload=None, *, portable=False):
    framework = Path(os.environ["WINDIR"]) / "Microsoft.NET/Framework64/v4.0.30319"
    args = [str(framework / "csc.exe"), "/nologo", "/target:winexe", "/platform:x64",
            "/optimize+", "/debug-", "/utf8output", "/win32manifest:app.manifest",
            "/reference:System.Windows.Forms.dll", "/reference:System.Drawing.dll",
            "/out:" + str(output)]
    if payload:
        args.extend(["/reference:System.Web.Extensions.dll", "/reference:System.IO.Compression.dll",
                     "/resource:" + str(payload) + ",BootHush.zip"])
    args.append("/define:PORTABLE" if portable else "Product.cs")
    subprocess.run([*args, component + ".cs"], cwd=WINDOWS, check=True)


def add(archive, name, data):
    info = ZipInfo(name, date_time=(2000, 1, 1, 0, 0, 0))
    if name.endswith("/"):
        info.external_attr = (0o40755 << 16) | 0x10
        archive.writestr(info, b"")
    else:
        archive.writestr(info, data, compress_type=ZIP_DEFLATED, compresslevel=6)


def check_portable(zip_path, work, env):
    """Exercise both launches and discover the SDK from an independent project after relocation."""
    work = work.resolve(strict=True)
    with ZipFile(zip_path) as archive:
        archive.extractall(work)
    home = work / "BootHush"
    if {p.name for p in home.iterdir()} != {"BootHush.exe", "App", "Projects", "Builds"}:
        raise ValueError("Unexpected layout in the portable ZIP")
    profile = work / "unused-profile"
    env["LOCALAPPDATA"] = str(profile)
    env["APPDATA"] = str(profile)
    launcher = home / "BootHush.exe"
    subprocess.run([launcher, "--self-test"], cwd=work, env=env, timeout=90, check=True)
    tools = home / "Projects" / "Game One" / "tools"
    tools.mkdir(parents=True)
    helper = tools / "project_paths.py"
    helper.write_bytes((home / "App/examples/project_paths.py").read_bytes())
    (tools.parent / ".git").mkdir()
    (home / "Builds" / "keep.txt").write_bytes(b"existing build")
    moved = work / "Moved BootHush"
    if home.resolve(strict=True).parent != work or moved.resolve().parent != work:
        raise ValueError("Expected a private test directory")
    home.rename(moved)
    subprocess.run([moved / "BootHush.exe", "--self-test"], cwd=work, env=env,
                   timeout=90, check=True)
    app = moved / "App"
    result = subprocess.check_output(
        [app / "python/python.exe", "-I", "-B", "-X", "utf8", moved / helper.relative_to(home)],
        env=env, cwd=work, timeout=30, encoding="utf-8")
    if list(map(Path, result.splitlines())) != [app / "bin/boothush.exe", app / "sdk", moved / "Builds"]:
        raise RuntimeError("Moved project could not locate its own SDK")
    if (profile / "BootHush").exists() or (moved / "Builds/keep.txt").read_bytes() != b"existing build":
        raise RuntimeError("Portable launch touched user settings or changed existing files")
    return app


def build(args):
    if args.output.exists():
        raise FileExistsError(args.output)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="BootHush build ", dir=args.output.parent) as folder, \
            tempfile.TemporaryDirectory(prefix="BootHush test ") as work:
        stage = Path(folder)
        launcher, setup, payload = stage / "BootHush.exe", stage / "BootHush-Setup.exe", stage / "package.zip"
        compile_exe(launcher, "Launcher", portable=args.portable)
        demo = Path(work) / "port-demo"
        subprocess.run([sys.executable, "-E", "-B", ROOT / "examples/port_demo.py",
                        args.sdk.resolve() / "bin/boothush.exe", demo], cwd=work, check=True, timeout=45)
        staged = args.sdk / "examples/port-demo/Starship.bhp"
        if staged.exists() and staged.read_bytes() != (demo / "Starship.bhp").read_bytes():
            raise RuntimeError("Desktop port differs from staged SDK")
        entries = dict(application(args.sdk, args.sample, launcher, demo))
        entries.update(runtime(args.python_root))
        manifest = ["BootHush Desktop 1"]
        with ZipFile(payload, "x") as archive:
            if args.portable:
                add(archive, "BootHush/Projects/", b"")
                add(archive, "BootHush/Builds/", b"")
                add(archive, "BootHush/App/BootHush.portable", b"boothush.portable.v1\n")
                add(archive, "BootHush/App/update.json", update_identity("windows-x64"))
            for name, source in sorted(entries.items()):
                data = source if isinstance(source, bytes) else source.read_bytes()
                if name.startswith("python/Lib/") and any(
                        term in data.lower() for term in (b"codex-", b"codex_", b"openai.")):
                    raise ValueError("Unexpected customized runtime file " + name)
                if args.portable:
                    name = ("BootHush/" if name == "BootHush.exe" else "BootHush/App/") + name
                else:
                    manifest.append(hashlib.sha256(data).hexdigest() + "  " + name)
                add(archive, name, data)
            if not args.portable:
                add(archive, "BootHush.install", ("\n".join(manifest) + "\n").encode())

        # A clean, isolated unpack validates the shipped Python and native SDK
        # from outside the source checkout. No Start menu or install registry.
        env = {k: v for k, v in os.environ.items()
               if not k.upper().startswith(("BOOTHUSH_", "PYTHON", "TCL", "TK_"))}
        env["PATH"] = str(Path(os.environ["WINDIR"]) / "System32")
        if args.portable:
            target = check_portable(payload, Path(work), env)
        else:
            compile_exe(setup, "Setup", payload)
            target = Path(work) / "extracted"
            subprocess.run([setup, "/test-extract", target], check=True, timeout=100)
        python = target / "python/python.exe"
        subprocess.run([python, "-I", "-B", "-c",
                        "import tkinter, tkinter.ttk, tkinter.filedialog, tkinter.messagebox, ctypes;"
                        "import desktop.app, desktop.player, desktop.sound, port;"
                        "assert tkinter.Tcl().eval('info patchlevel').startswith('8.6')"],
                       cwd=work, env=env, check=True, timeout=30)
        bundled = target / "examples/port-demo"
        assembled = subprocess.check_output(
            [python, "-I", "-B", target / "sdk/port.py", "build", bundled / "Starship.bhp",
             bundled / "Starfield.bin", "assembled.bhc", "--boothush", target / "bin/boothush.exe"],
            cwd=work, env=env, timeout=45)
        if json.loads(assembled)["manifest"].get("private_media") is not True:
            raise RuntimeError("Bundled port did not produce a private cartridge")
        check = subprocess.check_output([python, "-I", "-B", target / "desktop/app.py", "--self-test"],
                                        cwd=work, env=env, timeout=90)
        report = json.loads(check)
        if report["status"] != "ok" or report["sha256"] != hashlib.sha256(args.sample.read_bytes()).hexdigest():
            raise RuntimeError("Bundled Starship self-test failed")
        (payload if args.portable else setup).rename(args.output)
        print(json.dumps(dict(output=str(args.output), files=len(entries),
                              sha256=hashlib.sha256(args.output.read_bytes()).hexdigest(), test=report)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, required=True)
    parser.add_argument("--sample", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--portable", action="store_true", help="produce a relocatable folder in a ZIP")
    parser.add_argument("--python-root", type=Path, default=Path(sys.base_prefix))
    args = parser.parse_args()
    if os.name != "nt" or struct.calcsize("P") != 8:
        parser.error("Use 64-bit Windows Python to build the Windows desktop")
    if args.output.suffix.lower() != (".zip" if args.portable else ".exe"):
        parser.error("Use a .zip for --portable or .exe for the installer")
    args.output = args.output.absolute()
    build(args)


if __name__ == "__main__":
    main()
