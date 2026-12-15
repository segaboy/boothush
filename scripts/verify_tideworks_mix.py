"""Replay the packaged Tideworks level, muting each source independently in BootHush."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import wave


def verify(folder, capture, jobs):
    manifest = json.loads((capture / "run_manifest.json").read_bytes())
    audio = manifest["audio"]
    if (len(audio["stems"]) != 36 or audio["truncated"] or audio["mix"]["clipped"] or
            any(not stem["nonzero_samples"] or stem["clipped"] for stem in audio["stems"].values())):
        raise ValueError("need a complete, nonclipping, 36-source walkthrough")
    if sha256((capture / "mix.wav").read_bytes()).hexdigest() != audio["mix"]["wav_sha256"]:
        raise ValueError("reference mix has changed")
    with wave.open(str(capture / "mix.wav")) as wav:
        count = wav.getnframes()
        original = sha256(wav.readframes(count)).hexdigest()
    exe = folder / "boothush.exe"
    if not exe.exists():
        exe = folder / "boothush"
    images = json.loads((folder / "tideworks.images.json").read_bytes())
    board = images["board_id"]
    if board not in ("idea0002-full-v8", "idea0002-full-v9", "idea0002-full-v10"):
        raise ValueError("expected a v8 to v10 play package")
    stop = manifest.get("requested_stop_us", 12_000_000)
    ticks = manifest.get("ticks_limit", 240_000_000)
    if (type(stop) is not int or not 0 < stop <= 30_000_000 or
            type(ticks) is not int or not 0 < ticks <= 1_500_000_000):
        raise ValueError("expected a bounded walkthrough of up to 30 seconds")
    command = [exe.resolve(), "--machine", "custom", "--board", board + ".lock.json",
               "--images", "tideworks.images.json", "--input", "walkthrough.json",
               "--ticks", str(ticks), "--until-us", str(stop), "--timeout-ms", "120000",
               "--check-stream"]
    for item in manifest["inspections"]:
        command.extend(["--inspect-bank", f'{item["bank_id"]}:{item["offset"]}:{item["length"]}'])

    def check(device):
        args = command + (["--mute-audio", device] if device else [])
        result = subprocess.run(args, cwd=folder, capture_output=True, timeout=130, check=True,
                                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        run = json.loads(result.stdout)
        for key in ("lock_sha256", "guest_image_hashes", "input_sha256", "masters", "inspections",
                    "ticks_completed", "input_accounting", "status"):
            if run[key] != manifest[key]:
                raise ValueError(f"{device}: changed {key}")
        play = run["play"]
        digest = play["pcm_sha256"]
        if run.get("muted_audio_sources", []) != ([device] if device else []):
            raise ValueError(f"{device}: unexpected mute set")
        if play["mixed_samples"] != count or (digest == original) != (device is None):
            raise ValueError(f"{device}: stream length or digest check failed")
        return digest

    print("reference", check(None), flush=True)
    devices = sorted(audio["stems"])
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        for device, digest in zip(devices, pool.map(check, devices)):
            print(device, digest, flush=True)
    print(f"Verified all {len(devices)} separate mute runs")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("capture", type=Path)
    parser.add_argument("--jobs", type=int, choices=(1, 2, 3, 4), default=1)
    args = parser.parse_args()
    verify(args.folder, args.capture, args.jobs)
