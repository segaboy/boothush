"""Build the checkout's native targets and run the shared Desktop source."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PYTHON = Path(sys.executable).resolve()


def build(*command, env=None):
    # Keep stdout available for the build-only and self-test JSON results.
    subprocess.run(command, cwd=ROOT, env=env, stdout=sys.stderr, check=True, timeout=1800)


def windows_targets():
    out = ROOT / "out/bhc-win64"
    cache = out / "CMakeCache.txt"
    env = os.environ.copy()
    cmake = "cmake"
    if cache.is_file():
        values = {}
        for line in cache.read_text(encoding="utf-8").splitlines():
            if "=" in line and not line.startswith(("#", "//")):
                key, value = line.split("=", 1)
                values[key.partition(":")[0]] = value
        if Path(values.get("CMAKE_HOME_DIRECTORY", "")).resolve() != ROOT:
            raise ValueError(f"{cache} does not belong to this checkout. Use a fresh build folder.")
        tool = Path(values.get("CMAKE_COMMAND", ""))
        if tool.is_file():
            cmake = str(tool)
        # LLVM-MinGW also needs its companion tools while compiling and linking.
        compiler = Path(values.get("CMAKE_C_COMPILER", ""))
        if compiler.is_file():
            env["PATH"] = str(compiler.parent) + os.pathsep + env.get("PATH", "")
    else:
        build(cmake, "-S", ROOT, "-B", out, "-G", "Ninja",
              "-DCMAKE_C_COMPILER=clang", "-DCMAKE_CXX_COMPILER=clang++",
              "-DCMAKE_BUILD_TYPE=Release", "-DBOOTHUSH_GUEST_ONLY=ON",
              f"-DPython3_EXECUTABLE={PYTHON}")
    build(cmake, "--build", out, "--config", "Release", "--parallel", "2",
          "--target", "boothush", "boothush_board_api", env=env)
    if not (out / "boothush.exe").is_file():
        out = out / "Release"
    return out / "boothush.exe", out / "boothush_board.dll"


def development_paths(workspace):
    if os.name == "nt":
        cli, library = windows_targets()
    elif sys.platform.startswith("linux"):
        build("make", "-f", "Makefile.linux", "-j2", "OUT=out/linux",
              "BOOTHUSH_GUEST_ONLY=ON", "all", "board-api")
        cli, library = ROOT / "out/linux/boothush", ROOT / "out/linux/libboothush_board.so"
    else:
        raise ValueError("BootHush development requires Windows or Linux.")
    return dict(BOOTHUSH_DEV_ROOT=str(ROOT), BOOTHUSH_SDK=str(ROOT / "sdk"),
                BOOTHUSH_EXE=str(cli.resolve(strict=True)),
                BOOTHUSH_BOARD_LIBRARY=str(library.resolve(strict=True)),
                BOOTHUSH_BUILDS=str(workspace / "Builds"))


def launch(paths, workspace, self_test):
    # Keep the synthetic media outside Git, and alive until the GUI closes.
    with tempfile.TemporaryDirectory(prefix="BootHush dev ") as folder:
        examples = Path(folder)
        env = dict(os.environ, **paths, BOOTHUSH_DEV_EXAMPLES=folder)
        env["BOOTHUSH_DEV_LIBRARY"] = paths["BOOTHUSH_BOARD_LIBRARY"]
        env.pop("BOOTHUSH_DEV_RUNTIME", None)
        demo_env = env.copy()
        if os.name == "nt":
            # Windows locks a loaded DLL. Keep the running pair independent
            # of the next link while the AI continues to use the build tree.
            runtime = examples / "runtime"
            runtime.mkdir()
            for key in ("BOOTHUSH_EXE", "BOOTHUSH_BOARD_LIBRARY"):
                source = Path(paths[key])
                demo_env[key] = str(shutil.copyfile(source, runtime / source.name))
            env["BOOTHUSH_DEV_RUNTIME"] = str(runtime)
        for script, dest in (("starboard.py", "ship"), ("port_demo.py", "port-demo")):
            subprocess.run([PYTHON, "-E", "-B", ROOT / "examples" / script,
                            demo_env["BOOTHUSH_EXE"], examples / dest],
                           cwd=ROOT, env=demo_env, stdout=subprocess.DEVNULL, check=True, timeout=60)
        (examples / "ship/ship.bhc").rename(examples / "Starship.bhc")
        command = [PYTHON, "-I", "-B", ROOT / "desktop/app.py", "--workspace", workspace]
        if self_test:
            command.append("--self-test")
        return subprocess.run(command, cwd=ROOT, env=env, timeout=90 if self_test else None).returncode


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--workspace", type=Path, default=ROOT.parent)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--self-test", action="store_true", help="run a bounded demo without opening the GUI")
    mode.add_argument("--build-only", action="store_true", help="build and print development paths as JSON")
    args = parser.parse_args()
    if sys.version_info < (3, 10):
        parser.error("Use Python 3.10 or newer.")
    if not args.self_test and not args.build_only:
        try:
            import tkinter
        except ImportError:
            parser.error("The desktop requires Tk. Use a Python with tkinter or install python3-tk on Linux.")
    workspace = args.workspace.expanduser().resolve()
    try:
        paths = development_paths(workspace)
        if args.build_only:
            print(json.dumps(paths))
            return 0
        return launch(paths, workspace, args.self_test)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    sys.exit(main())
