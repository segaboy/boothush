"""BootHush custom machine v1. Headless CLI adapter for forms and build scripts."""

import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile

if __package__:
    from .cartridge import CartridgeSDK
else:
    from cartridge import CartridgeSDK


class BoardError(RuntimeError):
    """A BootHush failure. The original JSON diagnostics are in report."""

    def __init__(self, returncode, report, stderr):
        self.returncode = returncode
        self.report = report
        self.stderr = stderr
        reason = report.get("error") or report.get("status") or stderr.strip()
        super().__init__(f"BootHush exited with {returncode}: {reason}")


def _relative(path, destination):
    path = Path(path).absolute()
    try:
        return Path(os.path.relpath(path, destination.parent)).as_posix()
    except ValueError:  # Windows paths on different drives
        return path.as_posix()


def _encode(document):
    return (json.dumps(document, ensure_ascii=False, allow_nan=False,
                       sort_keys=True, indent=2) + "\n").encode("utf-8")


def _digest(path):
    sha = hashlib.sha256()
    with Path(path).open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            sha.update(chunk)
    return sha.hexdigest()


def _snes_range_args(ranges):
    if isinstance(ranges, str):
        ranges = (ranges,)
    for spec in ranges:
        if not isinstance(spec, str):
            raise ValueError("expected NAME:PORT_FIRST:SNES_FIRST:COUNT[@DIR]")
        yield "--snes-range"
        yield spec


class BootHush(CartridgeSDK):
    """Use an explicit BootHush executable. File arguments are caller paths."""

    def __init__(self, executable):
        self.executable = Path(executable).resolve(strict=True)

    def _call(self, *args, timeout=30):
        result = subprocess.run(
            [str(self.executable), *map(str, args)],
            stdin=subprocess.DEVNULL, capture_output=True,
            encoding="utf-8", errors="replace", timeout=timeout,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        try:
            report = json.loads(result.stdout or result.stderr)
            if not isinstance(report, dict):
                raise ValueError("expected an object")
        except ValueError as exc:
            raise BoardError(result.returncode, {
                "error": "invalid BootHush JSON response", "stdout": result.stdout,
            }, result.stderr) from exc
        if result.returncode:
            raise BoardError(result.returncode, report, result.stderr)
        return report

    def catalog(self, lock):
        """Return the base lock's selectable donors, instances and capabilities."""
        catalog = self._call("--board-catalog", lock)
        if catalog.get("schema_version") != "boothush.catalog_view.v1":
            raise ValueError("unsupported BootHush catalog version")
        return catalog

    def validate(self, machine):
        """Validate a .bhm or locked board and return its effective identity."""
        return self._call("--board-validate", machine)

    def resolve(self, machine, destination):
        """Write a new, self-contained lock and return the resolver report."""
        return self._call("--board-resolve", machine, "--output", destination)

    def inspect_snes(self, directory, *, hash_streams=False, report=None, timeout=120):
        """Inspect a local frames.rgb dump and optional audio and trace streams."""
        args = ["--inspect-snes", directory]
        if hash_streams:
            args.append("--hash")
        if report is not None:
            args.extend(("--report", report))
        return self._call(*args, timeout=timeout)

    def compare_snes(self, directory, port_frames, *, port_width=256, port_height=224,
                     snes_ranges=(), port_wav=None, snes_audio_first=0, snes_audio_count=0,
                     report=None, timeout=120):
        """Compare raw RGB24 frames and optionally a 44.1 kHz WAV to a local dump."""
        args = ["--compare-snes", directory, "--port-frames", port_frames,
                "--port-width", port_width, "--port-height", port_height]
        args.extend(_snes_range_args(snes_ranges))
        if port_wav is not None:
            args.extend(("--port-wav", port_wav, "--snes-audio-first", snes_audio_first,
                         "--snes-audio-count", snes_audio_count))
        elif snes_audio_first or snes_audio_count:
            raise ValueError("audio bounds require port_wav")
        if report is not None:
            args.extend(("--report", report))
        return self._call(*args, timeout=timeout)

    def verify_suite(self, path, *, jobs=None, timeout=120):
        """Run trusted, bounded custom-board cases. Failed cases raise BoardError."""
        args = ["--verify-suite", path]
        if jobs is not None:
            args.extend(("--jobs", jobs))
        return self._call(*args, timeout=timeout)

    def write_machine(self, destination, base, hardware, **options):
        """Validate a pinned .bhm before saving a new file. Return the report."""
        path = Path(destination).absolute()
        if "schema_version" in options:
            raise ValueError("write_machine emits boothush.machine.v1")
        if "base_sha256" not in options:
            options["base_sha256"] = self.catalog(base)["lock_sha256"]
        encoded = _encode(dict(schema_version="boothush.machine.v1",
                               base=_relative(base, path), hardware=hardware, **options))
        # A sibling file exercises exactly the same base path as the final file.
        candidate = tempfile.NamedTemporaryFile(dir=path.parent, suffix=".bhm", delete=False)
        try:
            with candidate:
                candidate.write(encoded)
            report = self.validate(candidate.name)
        finally:
            Path(candidate.name).unlink()
        with path.open("xb") as output:
            output.write(encoded)
        return report

    def write_images(self, destination, machine, images, *, mix_q8=None):
        """Bind image descriptors to the resolved board and SHA-256 of each file."""
        path = Path(destination).absolute()
        bound = self.validate(machine)["lock_sha256"]
        segments = []
        for image in images:
            if len(segments) >= 1024:
                raise ValueError("at most 1024 image segments")
            item = dict(image)
            if not item.get("target_id"):
                raise ValueError("each image needs a target_id")
            source = Path(item["path"])
            digest = _digest(source)
            if "sha256" in item and item["sha256"] != digest:
                raise ValueError(f"image hash mismatch for {source}")
            item.update(path=_relative(source, path), sha256=digest)
            segments.append(item)
        manifest = dict(schema_version="boothush.guest_images.v1",
                        board_lock_sha256=bound, images=segments)
        if mix_q8 is not None:
            manifest["mix_q8"] = dict(mix_q8)
        encoded = _encode(manifest)
        with path.open("xb") as output:
            output.write(encoded)
        return manifest

    def run(self, machine, images, *, ticks, timeout_ms=10000, until_us=None,
            replay=None, evidence=None, video_fps=None, inspect=(), strict_full=False,
            warp_idle=False, idle_ranges=(), idle_labels=None, skip_audio=False,
            skip_video=False, skip_media=False, video_rgb=None, video_rgb_256=False,
            compare_snes=None, snes_ranges=(), snes_audio=False, snes_report=None):
        """Run headlessly with a required tick ceiling and a wall timeout."""
        if type(timeout_ms) is not int or not 1 <= timeout_ms <= 3600000:
            raise ValueError("timeout_ms must be an integer in 1..3600000")
        if type(ticks) is not int or not 1 <= ticks < 2 ** 63:
            raise ValueError("ticks must be an integer in 1..2**63-1")
        args = ["--machine", "custom", "--board", machine, "--images", images,
                "--ticks", ticks, "--timeout-ms", timeout_ms]
        for flag, value in (("--until-us", until_us), ("--input", replay),
                            ("--evidence", evidence), ("--video-fps", video_fps),
                            ("--idle-labels", idle_labels), ("--video-rgb", video_rgb),
                            ("--compare-snes", compare_snes), ("--snes-report", snes_report)):
            if value is not None:
                args.extend((flag, value))
        for flag, enabled in (("--strict-full", strict_full), ("--warp-idle", warp_idle),
                              ("--skip-audio", skip_audio), ("--skip-video", skip_video),
                              ("--skip-media", skip_media), ("--video-rgb-256", video_rgb_256),
                              ("--snes-audio", snes_audio)):
            if enabled:
                args.append(flag)
        for cpu, begin, end in idle_ranges:
            args.extend(("--idle-range", f"{cpu}:{begin}:{end}"))
        args.extend(_snes_range_args(snes_ranges))
        for index, (bank, offset, length) in enumerate(inspect):
            if index >= 128:
                raise ValueError("at most 128 bank inspections")
            args.extend(("--inspect-bank", f"{bank}:{offset}:{length}"))
        # Allow for guest loading and evidence serialization outside the run loop.
        return self._call(*args, timeout=timeout_ms / 1000 + 30)
