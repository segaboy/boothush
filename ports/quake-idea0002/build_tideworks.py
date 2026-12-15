"""Build Tideworks for the v8, dual-ARM v9 or PS1 GPU v10 board."""
import argparse
from hashlib import sha256
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess

from build_classick_wad import build_wad, DEFAULT_ASSETS_REPO
from build_st018_pvs import llvm_tools
from play_assets import build_assets
from play_music import add_music
from tideworks_map import LEVEL, build_bsp
from tideworks_faces import build_world
from tideworks_rules import build_progs

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
BOARD = ROOT / "boards/idea0002-full-v8.lock.json"
BOARD9 = ROOT / "boards/idea0002-full-v9.lock.json"
BOARD10 = ROOT / "boards/idea0002-full-v10.lock.json"
ROUTE = [(1, 16), (64, 1), (129, 43), (32, 16), (1, 32), (64, 1)]
WALKTHROUGH = [(0, 15), (1, 16), (0, 6), (64, 1), (0, 14), (128, 7),
               (1, 43), (0, 3), (32, 16), (1, 32), (0, 7), (64, 1)]
TICK_US = 66667
START_3D = 150000
ROUTE_3D = ROUTE[:4] + [(1, 14), (513, 1), (1, 17), (64, 1)]
WALK_3D = WALKTHROUGH[:9] + [(1, 14), (0, 6), (513, 1), (1, 17), (0, 7), (64, 1)]


def schedule(steps, start_us=0):
    events = []
    ticks = 0
    for buttons, count in [*steps, (0, 1)]:
        # Apply between two 15 Hz input polls. The first follows frame zero.
        events.append(dict(device_id="board.play_controls", pin="buttons",
                           time_ns=(start_us + ticks * TICK_US + TICK_US // 2) * 1000, value=buttons))
        ticks += count
    return dict(schema_version="boothush.input_replay.v1", events=events)


def write_json(path, doc):
    with path.open("x", encoding="utf-8") as output:
        json.dump(doc, output, indent=2)
        output.write("\n")


def build(directory, wad=None, music=True, ensemble=False, *, three_d=False, gpu=False,
          campaign=False):
    clang, lld = llvm_tools()
    if campaign:
        if not music:
            raise ValueError("campaign requires the 68000 sound and gameplay bridge")
        gpu = ensemble = True
    three_d = three_d or gpu
    version = 10 if gpu else 9 if three_d else 8
    lock = BOARD10 if gpu else BOARD9 if three_d else BOARD
    board = json.loads(lock.read_bytes())
    contract = json.loads(lock.with_name(f"idea0002-full-v{version}.generated.json").read_bytes())
    if (board["lock_sha256"] != contract["board_lock_sha256"] or board["guest_abi"] != contract["guest_abi"]
            or board["guest_abi"]["version"] != version):
        raise ValueError(f"inconsistent v{version} contract")
    directory = directory.resolve()
    directory.mkdir(parents=True, exist_ok=False)
    if wad is None:
        wad = directory / "classick_quake.wad"
        build_wad(DEFAULT_ASSETS_REPO, wad)
    assets = build_assets(wad)
    if len(assets) != 41984:
        raise ValueError("unexpected texture layout")
    abi = contract["guest_abi"]
    defines = ["-D" + key.upper() + "=" + str(abi[key]) for key in
               ("arm60_vram_base", "arm60_play_controls", "arm60_timer_us",
                "arm60_frame_publish", "arm60_genesis_ram_base")]
    def tool(*args):
        subprocess.run(args, cwd=directory, check=True, timeout=30,
                       creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    modules = ["tideworks", "sluice_play_sim", "pvs_worker", "tideworks_bsp",
               "tideworks_entities", "tideworks_vm"]
    if three_d:
        modules.append("surface")
        defines.extend(["-DTIDEWORKS_3D", f"-DSTART_US={START_3D}"])
        defines.extend(f"-D{key.upper()}={abi[key]}" for key in
                       ("st018_dram_base", "st018_vram_base", "st018_scratch_base"))
    if gpu:
        modules.append("gpu_hud")
        defines.extend(["-DTIDEWORKS_GPU", f"-DPS1_GPU_BASE={abi['ps1_gpu_base']}"])
    if campaign:
        modules.append("relay")
        defines.append("-DTIDEWORKS_CAMPAIGN")
    cc = [clang, "--target=arm-none-eabi", "-march=armv4", "-marm", "-O2", "-ffreestanding",
          "-fno-builtin", "-fomit-frame-pointer", "-fno-unwind-tables", "-std=c11",
          "-Wall", "-Wextra", "-Werror", *defines, "-c"]
    tool(*cc, *(HERE / (m + ".c") for m in modules))
    tool(lld, "-m", "armelf", "-T", HERE / "tideworks.ld", "--oformat=binary",
         "-Map=tideworks.map", "-o", "play.bin", *(m + ".o" for m in modules))
    program = (directory / "play.bin").read_bytes()
    if len(program) > 0x20000:
        raise ValueError("guest code overlaps graphics")
    sine = [round(256 * math.sin(i * math.pi / 128)) for i in range(256)]
    # Fixed point reciprocals implement perspective division on the guest ARM.
    inv = [0] + [(1 << 20) // d for d in range(1, 8192)]
    image = program.ljust(0x20000, b"\0") + assets + struct.pack("<256i8192I", *sine, *inv)
    bsp = build_world() if three_d else build_bsp()
    progs = build_progs()
    if len(bsp)>65532 or len(image)>0x38000 or len(progs)>4096:
        raise ValueError("level data exceeds the guest layout")
    (directory / "tideworks.bsp").write_bytes(bsp)
    (directory / "progs.dat").write_bytes(progs)
    image = image.ljust(0x38000,b"\0") + "".join(LEVEL).encode("ascii")
    image = image.ljust(0x3fffc,b"\0") + struct.pack("<I",len(bsp)) + bsp
    image = image.ljust(0x4fffc,b"\0") + struct.pack("<I",len(progs)) + progs
    if campaign:
        from relay_map import RELAY, relay_bsp, RELAY_ROUTE, RELAY_WALK
        from relay_art import build_relay_assets, build_pads
        world = relay_bsp()
        if len(world) > 65536:
            raise ValueError("Relay exceeds the guest BSP limit")
        (directory / "relay.bsp").write_bytes(world)
        textures, pads = build_relay_assets(), build_pads()
        if len(textures) != 41984 or len(pads) != 32768:
            raise ValueError("invalid Relay page layout")
        image = image.ljust(0xa0000, b"\0") + textures
        image = image.ljust(0xb0000, b"\0") + pads + "".join(RELAY).encode("ascii")
        image = image.ljust(0xbfffc, b"\0") + struct.pack("<I", len(world)) + world
    (directory / "tideworks.arm").write_bytes(image)
    manifest = dict(schema_version="boothush.guest_images.v1", board_id=board["board_id"],
                    board_lock_sha256=board["lock_sha256"],
                    images=[dict(target_id="3do.dram_2m", cpu_id="3do.cpu_arm60", path="tideworks.arm",
                                 entry_pc=0, init_sp=0x1ffff0, sha256=sha256(image).hexdigest())])
    if three_d:
        worker = "st018_gpu" if gpu else "st018_render"
        tool(*cc, HERE / (worker + ".c"))
        tool(lld, "-m", "armelf", "-T", HERE / "st018_render.ld", "--oformat=binary",
             "-Map=lift.map", "-o", "lift.bin", worker + ".o")
        worker = (directory / "lift.bin").read_bytes()
        manifest["images"].append(dict(target_id="snes.st018_ram_16k", cpu_id="snes.addon_st018",
                                       path="lift.bin", entry_pc=0, init_sp=0x3ff0,
                                       sha256=sha256(worker).hexdigest()))
    if music:
        add_music(directory, manifest, contract, ensemble=ensemble, campaign=campaign)
    walk = WALK_3D if three_d else WALKTHROUGH
    if campaign:
        from relay_workers import add_workers
        add_workers(directory, manifest)
        write_json(directory / "relay.json", schedule(RELAY_ROUTE, START_3D))
        # Release, fresh Use and three reserved load polls.
        transition = [(0, 10), (64, 1), (0, 3)]
        write_json(directory / "campaign.json", schedule(ROUTE_3D + transition + RELAY_ROUTE, START_3D))
        walk = WALK_3D + [(0, 18), (64, 1), (0, 3)] + RELAY_WALK
    start = START_3D if three_d else 0
    write_json(directory / "route.json", schedule(ROUTE_3D if three_d else ROUTE, start))
    write_json(directory / "walkthrough.json", schedule(walk, start))
    path = directory / "tideworks.images.json"
    write_json(path, manifest)
    return path


def package(directory, boothush, wad=None, *, three_d=False, gpu=False, campaign=False):
    """Create a self-contained local Windows play folder in a new directory."""
    exe = boothush.resolve(strict=True)
    gpu = gpu or campaign
    three_d = three_d or gpu
    images = build(directory, wad, ensemble=True, three_d=three_d, gpu=gpu, campaign=campaign)
    lock = BOARD10 if gpu else BOARD9 if three_d else BOARD
    hint = "echo Press J while moving to jump the striped barrier.\n" if three_d else ""
    shutil.copyfile(exe, directory / "boothush.exe")
    shutil.copyfile(lock, directory / lock.name)
    launcher = directory / "Play-Tideworks.cmd"
    if campaign:
        hint += ("echo Clear The Sluice and press Space again to enter Relay.\n"
                 "echo Step on both gold pads. Avoid red grates or jump over them.\n")
        with (directory / "Play-Relay.cmd").open("x", encoding="ascii", newline="\r\n") as f:
            f.write('@echo off\ncall "%~dp0Play-Tideworks.cmd" relay\n')
    choice = ('set "stage="\nif /i "%~1"=="relay" set "stage=--overlay 3do.dram_2m:0x1013c:01000000"\n'
              if campaign else "")
    stage = "%stage% " if campaign else ""
    budget = 25000000000 if campaign else 15000000000
    with launcher.open("x", encoding="ascii", newline="\r\n") as output:
        output.write(f"""@echo off
setlocal
pushd "%~dp0" || exit /b 1
{choice}echo Tideworks  /  {"The Sluice and Relay" if campaign else "The Sluice"}
echo Click the game to focus. WASD to move, arrows to turn, F to pulse.
{hint}echo Space to use, R to restart, Escape to close. Gold marks your objective.
echo.
".\\boothush.exe" --machine custom --board "{lock.name}" --images "{images.name}" {stage}--ticks {budget} --until-us 1800000000 --timeout-ms 2100000 --play-window
set "result=%errorlevel%"
if not "%result%"=="0" pause
popd
exit /b %result%
""")
    return launcher


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--wad", type=Path)
    parser.add_argument("--campaign", action="store_true",
                        help="two levels, PS1 GPU, 12 processors and all 36 sound sources")
    parser.add_argument("--gpu", action="store_true",
                        help="use the v10 PS1 GPU at 320x240 with 30 Hz views")
    parser.add_argument("--3d", dest="three_d", action="store_true",
                        help="use the v9 polygon renderer, stairs and jump")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--silent", action="store_true")
    mode.add_argument("--ensemble", action="store_true")
    mode.add_argument("--package", type=Path, metavar="BOOTHUSH.EXE",
                      help="include the Windows emulator, ensemble and interactive launcher")
    args = parser.parse_args()
    if args.package:
        print(package(args.out_dir, args.package, args.wad, three_d=args.three_d,
                      gpu=args.gpu, campaign=args.campaign))
    else:
        print(build(args.out_dir, args.wad, not args.silent, args.ensemble, three_d=args.three_d,
                    gpu=args.gpu, campaign=args.campaign))
