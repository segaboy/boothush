#!/usr/bin/env python3
"""Reconstruct an IDEA-0002 ensemble from its 36 recorded, pre-trim WAVs.

Pass --summary from a full verify_idea0002_score.py sweep to also check each
isolated mute. The archived NES stem already includes the board's APU scaling.
On a stereo board the mix has two channels, and a mono stem is in both of them.
No emulator or guest image payloads are needed.
"""
import argparse
from array import array
from hashlib import sha256
import json
from pathlib import Path
import re
import struct
import sys


BASE = {"atari2600.tia_audio", "snes.dsp_sdsp", "genesis.fm_ym2612",
        "genesis.psg_sn76489", "nes.apu_2a03"}
RATE = 44100


def require(condition, detail):
    if not condition:
        raise ValueError(detail)


def digest(data):
    return sha256(data).hexdigest()


def wav_header(n, channels=1):
    block = 2 * channels
    return struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + block*n, b"WAVE", b"fmt ",
                       16, 1, channels, RATE, RATE*block, block, 16, b"data", block*n)


def read_pcm(path, n, stats, channels=1):
    raw = path.read_bytes()
    require(len(raw) == 44 + n*2*channels and raw[:44] == wav_header(n, channels), f"invalid WAV: {path.name}")
    require(stats["samples"] == n and digest(raw) == stats["wav_sha256"], f"WAV mismatch: {path.name}")
    pcm = array("h")
    pcm.frombytes(raw[44:])
    if sys.byteorder != "little":
        pcm.byteswap()
    return pcm


def scale(x, gain, divisor):
    # Signed integer division truncates toward zero at each of the two stages.
    q = abs(x) * gain // (256 * divisor)
    return -q if x < 0 else q


def render(total, master, removed=None, channels=1):
    # All 36-device ensembles have a 2:1 master divisor. Build output from
    # unsaturated accumulators, never by subtracting from the captured mix.
    values = total if removed is None else (a - b for a, b in zip(total, removed))
    out = array("h")
    append = out.append
    peak = overs = 0
    for x in values:
        v = scale(x, master, 2)
        if abs(v) > peak:
            peak = abs(v)
        if v < -32768 or v > 32767:
            overs += 1
            v = min(32767, max(-32768, v))
        append(v)
    if sys.byteorder != "little":
        out.byteswap()
    pcm = out.tobytes()
    return digest(pcm), digest(wav_header(len(out) // channels, channels) + pcm), peak, overs


def check_mix(images, evidence, summary=None):
    image_bytes = images.read_bytes()
    image = json.loads(image_bytes)
    manifest_bytes = (evidence / "run_manifest.json").read_bytes()
    run = json.loads(manifest_bytes)
    require(run["exit_code"] == 0 and not run.get("muted_audio_sources") and "fault" not in run,
            "expected a successful, unmuted baseline")
    require(run["lock_sha256"] == image["board_lock_sha256"], "wrong board lock")
    require(len(image["images"]) == len(run["guest_image_segments"]), "wrong segment count")
    for spec, segment in zip(image["images"], run["guest_image_segments"]):
        require(spec["target_id"] == segment["target_id"] and spec.get("offset", 0) == segment["offset"]
                and spec["sha256"] == segment["sha256"], "guest image identity mismatch")
    audio = run["audio"]
    stems, mix = audio["stems"], audio["mix"]
    require(len(stems) == 36 and BASE <= stems.keys(), "expected all 36 ensemble stems")
    n = mix["samples"]
    limit = audio.get("stem_limit_samples", RATE * 15)
    require(type(limit) is int and limit in (RATE * 15, RATE * 30, RATE * 60), "invalid stem limit")
    require(audio["sample_rate_hz"] == RATE and not audio["truncated"] and type(n) is int and 0 < n <= limit,
            "invalid or truncated capture")
    channels = audio.get("channels", 1)
    require(channels in (1, 2), "invalid channel count")
    gains = image.get("mix_q8", {})
    require(isinstance(gains, dict) and gains.keys() <= (stems.keys() | {"master"}), "unknown channel")
    for name, gain in gains.items():
        require(type(gain) is int and 0 <= gain <= (4096 if name == "master" else 1024),
                f"invalid gain: {name}")
    master = gains.get("master", 256)
    require(type(mix["master_gain_q8"]) is int
            and (mix["master_gain_q8"], mix["master_divisor"], mix["extra_stem_divisor"]) == (master, 2, 3),
            "master gain or divisor mismatch")

    if summary is not None:
        report = json.loads(summary.read_bytes())
        require(report["schema_version"] == "boothush.score_verification.v1" and report["status"] == "pass"
                and report["all_devices_checked"] and report["mutes"].keys() == stems.keys(),
                "expected a passing full mute sweep")
        require(report["identity"]["images_sha256"] == digest(image_bytes)
                and report["baseline"]["run_manifest_sha256"] == digest(manifest_bytes)
                and report["baseline"]["mix"] == mix, "summary identity mismatch")

    total = [0] * (n * channels)
    parts = {}
    for name, stats in stems.items():
        require(re.fullmatch(r"[A-Za-z0-9_.-]+", name), "invalid device name")
        gain = gains.get(name, 256)
        require(type(stats["gain_q8"]) is int and stats["gain_q8"] == gain, f"channel gain mismatch: {name}")
        due = stats["clock_cycles"] * RATE // stats["clock_hz"]
        require(not stats["truncated"] and stats["dropped_samples"] == 0
                and stats["source_samples"] == stats["expected_samples"] == due
                and 0 <= n - due == stats["padded_samples"], f"incomplete stem: {name}")
        filename = "stem_" + name.replace(".", "_").replace("-", "_") + ".wav"
        sides = stats.get("channels", 1)
        require(sides in (1, channels), f"unexpected channels: {name}")
        pcm = read_pcm(evidence / filename, n, stats, sides)
        require(not any(pcm[due * sides:]), f"nonzero padding: {name}")
        if sides < channels:
            pcm = array("h", (x for x in pcm for _ in range(channels)))
        divisor = 1 if name in BASE else 3
        # Retain compact signed contributions only when the mute sweep needs them.
        part = array("i", (scale(x, gain, divisor) if x else 0 for x in pcm))
        total = [a + b for a, b in zip(total, part)]
        if summary is not None:
            require(report["baseline"]["stems"][name]["wav_sha256"] == stats["wav_sha256"],
                    f"summary stem mismatch: {name}")
            parts[name] = part

    captured = read_pcm(evidence / "mix.wav", n, mix, channels)
    if sys.byteorder != "little":
        captured.byteswap()
    pcm_hash, wav_hash, peak, overs = render(total, master, channels=channels)
    require(pcm_hash == digest(captured.tobytes()) and wav_hash == mix["wav_sha256"],
            "reconstructed mix differs from captured WAV")
    require((peak, overs) == (mix["peak_before_clamp"], mix["overrange_samples"]), "mix headroom mismatch")
    mutes = {}
    if summary is not None:
        for name, part in parts.items():
            expected = report["mutes"][name]
            sides = stems[name].get("channels", 1)
            silence = digest(wav_header(n, sides) + bytes(n * 2 * sides))
            raw, wav, _, over = render(total, master, part, channels)
            require(wav == expected["mix_sha256"] and over == expected["mix_overrange_samples"]
                    and expected["silent_stem_sha256"] == silence and expected["unchanged_other_stems"] == 35,
                    f"reconstructed mute differs: {name}")
            mutes[name] = {"pcm_sha256": raw, "wav_sha256": wav}
    return {"status": "pass", "samples": n, "stems": len(stems), "pcm_sha256": pcm_hash,
            "wav_sha256": wav_hash, "verified_mutes": len(mutes), "mutes": mutes}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--images", type=Path, required=True)
    parser.add_argument("--evidence", type=Path, required=True)
    parser.add_argument("--summary", type=Path)
    args = parser.parse_args()
    try:
        result = check_mix(args.images, args.evidence, args.summary)
    except (ValueError, OSError, TypeError, KeyError, ZeroDivisionError, OverflowError) as exc:
        print(json.dumps({"status": "fail", "error": str(exc)}))
        return 1
    print(json.dumps(result, sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
