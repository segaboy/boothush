#!/usr/bin/env python3
"""Verify a BootHush score preview by cold replay and isolated device mutes.

Keep baseline/ and summary.json. Each additional run uses a fresh process and
a temporary evidence directory. A single --only-device is a partial check.
"""
import argparse
from array import array
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_LOCK = ROOT / "boards" / "idea0002-full-v6.lock.json"
RATE = 44100


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def digest(path):
    h = sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def identities(args):
    lock = json.loads(args.lock.read_text(encoding="utf-8"))
    images = json.loads(args.images.read_text(encoding="utf-8"))
    require(images["board_lock_sha256"] == lock["lock_sha256"], "images target a different board")
    sources = sorted(i["instance_id"] for i in lock["instances"]
                     if not i.get("disabled") and i["role"] in ("audio", "audio_dsp"))
    require(len(sources) == 36 and set(sources) == set(lock["guest_abi"]["m68k_sound_ports"]),
            "expected 36 locked score sources")
    require(args.only_device is None or args.only_device in sources, "unknown --only-device")
    segments = []
    for image in images["images"]:
        path = args.images.parent / image["path"]
        fingerprint = digest(path)
        require(image.get("sha256", fingerprint) == fingerprint, f"image hash mismatch: {path}")
        segments.append({"target_id": image["target_id"], "offset": image.get("offset", 0),
                         "length": path.stat().st_size, "sha256": fingerprint})
    return {"board_id": lock["board_id"], "lock_sha256": lock["lock_sha256"],
            "lock_file_sha256": digest(args.lock), "boothush_sha256": digest(args.boothush),
            "images_sha256": digest(args.images), "guest_image_segments": segments, "sources": sources}


def verify_wav(path, stats, count, silent, measured):
    # Check all bytes on every run. A previously checked digest can reuse
    # the PCM metrics, but never the previous file's hash or declared stats.
    data = path.read_bytes()
    fingerprint = sha256(data).hexdigest()
    require(fingerprint == stats["wav_sha256"], f"WAV hash mismatch: {path.name}")
    require(stats["samples"] == count and len(data) == 44 + 2 * count, f"short WAV: {path.name}")
    if fingerprint not in measured:
        header = struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + count * 2, b"WAVE", b"fmt ",
                             16, 1, 1, RATE, RATE * 2, 2, 16, b"data", count * 2)
        require(data[:44] == header, f"expected 44.1 kHz mono PCM16: {path.name}")
        pcm = array("h")
        pcm.frombytes(data[44:])
        if sys.byteorder != "little":
            pcm.byteswap()
        # BootHush counts samples with absolute value > 8 as nonzero.
        # Muted silence additionally requires every raw sample to equal zero.
        measured[fingerprint] = (max(max(pcm), -min(pcm)), sum(x < -8 or x > 8 for x in pcm))
    peak, active = measured[fingerprint]
    require(stats["peak"] == peak and stats["nonzero_samples"] == active,
            f"PCM metrics disagree with manifest: {path.name}")
    require(peak < 32767 and stats["clipped"] == 0, f"clipping in {path.name}")
    if silent:
        require(peak == 0, f"muted stem contains nonzero PCM: {path.name}")
    else:
        require(active > 0, f"silent baseline or unmuted output: {path.name}")


def capture(args, identity, directory, measured, muted=None):
    cmd = [str(args.boothush), "--machine", "custom", "--board", str(args.lock),
           "--images", str(args.images), "--evidence", str(directory), "--until-us", str(args.until_us),
           "--ticks", str(args.ticks), "--timeout-ms", str(args.timeout_ms)]
    if muted:
        cmd.extend(["--mute-audio", muted])
    result = subprocess.run(cmd, capture_output=True, timeout=args.timeout_ms / 1000 + 30,
                            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    if result.returncode:
        try:
            failure = json.loads(result.stdout)
            detail = {k: failure[k] for k in ("status", "error_code", "error", "fault", "ticks_completed")
                      if k in failure}
        except ValueError:
            detail = (result.stdout + result.stderr)[:1024].decode("utf-8", errors="replace")
        raise ValueError(f"BootHush returned {result.returncode}: {detail}")
    run = json.loads(result.stdout)
    require(json.loads((directory / "run_manifest.json").read_bytes()) == run, "manifest and CLI disagree")
    require(run["status"] == "guest_time_limit" and run["exit_code"] == 0 and "fault" not in run,
            "guest stopped before time limit")
    require(run["requested_stop_us"] == args.until_us and run["stop_boundary_ns"] >= args.until_us * 1000
            and 0 < run["ticks_completed"] <= args.ticks, "incorrect stop boundary")
    require(run["board_id"] == identity["board_id"] and run["lock_sha256"] == identity["lock_sha256"],
            "wrong board identity")
    segments = [{k: row[k] for k in ("target_id", "offset", "length", "sha256")}
                for row in run["guest_image_segments"]]
    require(segments == identity["guest_image_segments"], "guest image identity changed")
    require(not run["applied_overlays"] and run["masters"]["genesis.cpu_m68000"]["instructions"] > 0,
            "expected unmodified 68000 guest execution")
    require(run.get("muted_audio_sources", []) == ([muted] if muted else []), "mute selection mismatch")
    require(run["trace"]["dropped"] == 0 and digest(directory / "trace.jsonl") == run["artifacts"]["trace_sha256"],
            "incomplete trace or trace hash mismatch")

    audio = run["audio"]
    require(audio["sample_rate_hz"] == RATE and not audio["truncated"], "unexpected rate or truncated audio")
    require(sorted(audio["stems"]) == identity["sources"], "missing or unexpected stems")
    mix = audio["mix"]
    n = mix["samples"]
    require(n > 0 and abs(n - args.until_us * RATE // 1000000) <= 1, "mix length disagrees with guest time")
    require(mix["overrange_samples"] == 0 and mix["peak_before_clamp"] == mix["peak"], "mix overrange")
    verify_wav(directory / "mix.wav", mix, n, False, measured)
    for device, stem in audio["stems"].items():
        due = stem["clock_cycles"] * RATE // stem["clock_hz"]
        require(not stem["truncated"] and stem["dropped_samples"] == 0
                and stem["source_samples"] == stem["expected_samples"] == due
                and 0 <= stem["padded_samples"] == n - due <= 1, f"incomplete stem: {device}")
        name = "stem_" + device.replace(".", "_").replace("-", "_") + ".wav"
        verify_wav(directory / name, stem, n, device == muted, measured)
    return run


def verify(args, report):
    identity = report["identity"] = identities(args)
    measured = {}
    report["stage"] = "baseline"
    baseline = capture(args, identity, args.output / "baseline", measured)
    audio = baseline["audio"]
    report["baseline"] = {
        "run_manifest_sha256": digest(args.output / "baseline" / "run_manifest.json"),
        "ticks_completed": baseline["ticks_completed"], "stop_boundary_ns": baseline["stop_boundary_ns"],
        "trace_sha256": baseline["artifacts"]["trace_sha256"], "mix": audio["mix"],
        "stems": {device: {k: stem[k] for k in ("wav_sha256", "peak", "nonzero_samples", "padded_samples")}
                  for device, stem in audio["stems"].items()},
    }

    def temporary_run(muted=None):
        with tempfile.TemporaryDirectory(dir=args.output) as tmp:
            return capture(args, identity, Path(tmp) / "run", measured, muted)

    report["stage"] = "cold_replay"
    replay = temporary_run()
    require(replay == baseline, "cold replay differs from baseline")
    report["cold_replay"] = {"identical_manifest": True, "mix_sha256": replay["audio"]["mix"]["wav_sha256"]}
    mutes = report["mutes"] = {}
    targets = [args.only_device] if args.only_device else identity["sources"]
    def check_device(pair):
        index, device = pair
        print(f"[{index}/{len(targets)}] {device}", file=sys.stderr, flush=True)
        try:
            trial = temporary_run(device)
        except (ValueError, OSError, subprocess.SubprocessError) as exc:
            raise ValueError(f"mute {device}: {exc}") from exc
        for key in ("masters", "ticks_completed", "stop_boundary_ns", "trace", "artifacts"):
            require(trial[key] == baseline[key], f"guest execution changed: {key}")
        stems = trial["audio"]["stems"]
        for other, stem in stems.items():
            if other != device:
                require(stem == audio["stems"][other], f"unexpected change to {other}")
        mix = trial["audio"]["mix"]
        require(mix["wav_sha256"] != audio["mix"]["wav_sha256"], "mute had no effect on mix")
        for key in ("samples", "extra_stem_divisor", "master_divisor", "master_gain_q8"):
            require(mix[key] == audio["mix"][key], f"mix length or gain changed: {key}")
        return device, {"silent_stem_sha256": stems[device]["wav_sha256"],
                         "unchanged_other_stems": len(stems) - 1, "mix_sha256": mix["wav_sha256"],
                         "mix_peak": mix["peak"], "mix_nonzero_samples": mix["nonzero_samples"],
                         "mix_overrange_samples": mix["overrange_samples"], "mix_clipped": mix["clipped"]}
    report["stage"] = "individual_mutes"
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for device, result in pool.map(check_device, enumerate(targets, 1)):
            mutes[device] = result
    report["stage"] = "input_recheck"
    require(identities(args) == identity, "input files changed during verification")
    report.update(status="pass", stage="complete", all_devices_checked=len(mutes) == len(identity["sources"]))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--boothush", type=Path, required=True)
    ap.add_argument("--images", type=Path, required=True)
    ap.add_argument("--output", type=Path, required=True, help="new directory")
    ap.add_argument("--lock", type=Path, default=DEFAULT_LOCK)
    ap.add_argument("--until-us", type=int, default=14062500)
    ap.add_argument("--ticks", type=int, default=120000000)
    ap.add_argument("--jobs", type=int, choices=range(1, 5), default=1)
    ap.add_argument("--timeout-ms", type=int, default=60000)
    ap.add_argument("--only-device", help="perform one mute instead of the full sweep")
    args = ap.parse_args()
    if not (0 < args.until_us <= 15000000 and 0 < args.ticks < 2**63 and 0 < args.timeout_ms <= 3600000):
        ap.error("positive limits required, at most 15 seconds of audio and one hour per run")
    args.boothush = args.boothush.resolve()
    try:
        args.output.mkdir(parents=True, exist_ok=False)
    except OSError as exc:
        ap.error(str(exc))
    report = {"schema_version": "boothush.score_verification.v1", "status": "fail", "stage": "identity",
              "parameters": {k: str(v) if isinstance(v, Path) else v for k, v in vars(args).items()},
              "all_devices_checked": False}
    try:
        verify(args, report)
    except (OSError, KeyError, TypeError, ValueError, ZeroDivisionError, subprocess.SubprocessError) as exc:
        report["error"] = str(exc)
        print(f"{report['stage']} failed: {exc}", file=sys.stderr)
    path = args.output / "summary.json"
    with path.open("x", encoding="utf-8") as output:
        json.dump(report, output, indent=2, sort_keys=True)
        output.write("\n")
    print(json.dumps({"status": report["status"], "summary": str(path),
                      "verified_mutes": len(report.get("mutes", {})),
                      "all_devices_checked": report["all_devices_checked"]}))
    return int(report["status"] != "pass")


if __name__ == "__main__":
    sys.exit(main())
