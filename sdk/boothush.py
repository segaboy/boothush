"""BootHush custom machine v1. Headless CLI adapter for forms and build scripts."""

import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile
import threading
import time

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


def _read_report(result):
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
        return _read_report(result)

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
                     snes_ranges=(), snes_roi=None, snes_scenes=None, snes_baseline=None,
                     max_psnr_drop=None, max_channel_psnr_drop=None, max_channel_psnr_spread_increase=None, max_channel_mae_spread_increase=None, max_p01_psnr_drop=None, max_p05_psnr_drop=None, max_p10_psnr_drop=None, max_p25_psnr_drop=None, max_p50_psnr_drop=None, max_p75_psnr_drop=None, max_p90_psnr_drop=None, max_worst_psnr_drop=None, max_mae_increase=None, max_p25_mae_increase=None, max_p75_mae_increase=None, max_p90_mae_increase=None, max_p95_mae_increase=None, max_p50_luma_diff_increase=None, max_p95_luma_diff_increase=None, max_rmse_increase=None, max_exact_frac_drop=None, max_q3_frac_drop=None, max_luma_corr_drop=None, max_audio_corr_drop=None, max_rms_ratio_drift=None, max_rms_p50_ratio_drift=None, max_rms_p95_ratio_drift=None, max_rms_max_ratio_drift=None, max_active_rms_ratio_drift=None, max_peak_ratio_drift=None, max_audio_mean_rms_diff_increase=None, max_audio_p50_rms_diff_increase=None, max_audio_p95_rms_diff_increase=None,
                     snes_stride=None, port_wav=None, snes_audio_first=0,
                     snes_audio_count=0, snes_diff_dir=None, snes_top_diffs=None, snes_diff_scale=None, snes_csv=None, snes_audio_csv=None,
                     min_psnr=None, min_channel_psnr=None, max_channel_psnr_spread=None, min_p01_psnr=None, min_p05_psnr=None, min_p10_psnr=None, min_p25_psnr=None, min_p50_psnr=None, min_p75_psnr=None, min_p90_psnr=None, max_mae=None, max_channel_mae=None, max_channel_mae_spread=None, max_mean_rmse=None, max_p25_mae=None, max_p50_mae=None, max_p75_mae=None, max_p90_mae=None, max_p95_mae=None, max_p99_mae=None, min_worst_psnr=None, max_worst_mae=None, max_worst_bbox_frac=None,
                     min_exact_frac=None, min_exact_frame_frac=None, min_q3_frac=None, min_worst_q3_frac=None, max_channel_bias=None, max_luma_diff=None, max_p50_luma_diff=None, max_p95_luma_diff=None, max_frame_luma_diff=None, max_luma_std_diff=None, max_luma_step_delta=None, min_luma_corr=None, max_video_lag=None, min_audio_corr=None, min_rms_ratio=None, max_rms_ratio=None, min_rms_p10_ratio=None, max_rms_p10_ratio=None, min_rms_p25_ratio=None, max_rms_p25_ratio=None, min_rms_p50_ratio=None, max_rms_p50_ratio=None, min_rms_p95_ratio=None, max_rms_p95_ratio=None, min_rms_max_ratio=None, max_rms_max_ratio=None, min_peak_ratio=None, max_peak_ratio=None, min_active_rms_ratio=None, max_active_rms_ratio=None, min_active_audio_frac=None, max_audio_mean_rms_diff=None, max_audio_p50_rms_diff=None, max_audio_p95_rms_diff=None, max_audio_max_rms_diff=None,
                     max_audio_lag=None, max_audio_clip=None, min_audio_peak=None, max_audio_peak=None, max_audio_silent_frames=None, max_audio_silence_delta=None, max_diff_frames=None, min_exact_frames=None, min_nonblack_frames=None, max_black_frame_delta=None, max_channel_err=None, min_peak_levels=None,
                     report=None, snes_summary_md=None, timeout=120):
        """Compare raw RGB24 frames and optionally a 44.1 kHz WAV to a local dump."""
        args = ["--compare-snes", directory, "--port-frames", port_frames,
                "--port-width", port_width, "--port-height", port_height]
        args.extend(_snes_range_args(snes_ranges))
        if snes_roi is not None:
            args.extend(("--snes-roi", snes_roi if isinstance(snes_roi, str) else ":".join(map(str, snes_roi))))
        if snes_scenes is not None:
            args.extend(("--snes-scenes", snes_scenes))
        if snes_baseline is not None:
            args.extend(("--snes-baseline", snes_baseline))
        if max_psnr_drop is not None:
            args.extend(("--max-psnr-drop", max_psnr_drop))
        if max_channel_psnr_drop is not None:
            args.extend(("--max-channel-psnr-drop", max_channel_psnr_drop))
        if max_channel_psnr_spread_increase is not None:
            args.extend(("--max-channel-psnr-spread-increase", max_channel_psnr_spread_increase))
        if max_channel_mae_spread_increase is not None:
            args.extend(("--max-channel-mae-spread-increase", max_channel_mae_spread_increase))
        if max_p01_psnr_drop is not None:
            args.extend(("--max-p01-psnr-drop", max_p01_psnr_drop))
        if max_p05_psnr_drop is not None:
            args.extend(("--max-p05-psnr-drop", max_p05_psnr_drop))
        if max_p10_psnr_drop is not None:
            args.extend(("--max-p10-psnr-drop", max_p10_psnr_drop))
        if max_p25_psnr_drop is not None:
            args.extend(("--max-p25-psnr-drop", max_p25_psnr_drop))
        if max_p50_psnr_drop is not None:
            args.extend(("--max-p50-psnr-drop", max_p50_psnr_drop))
        if max_p75_psnr_drop is not None:
            args.extend(("--max-p75-psnr-drop", max_p75_psnr_drop))
        if max_p90_psnr_drop is not None:
            args.extend(("--max-p90-psnr-drop", max_p90_psnr_drop))
        if max_worst_psnr_drop is not None:
            args.extend(("--max-worst-psnr-drop", max_worst_psnr_drop))
        if max_mae_increase is not None:
            args.extend(("--max-mae-increase", max_mae_increase))
        if max_p25_mae_increase is not None:
            args.extend(("--max-p25-mae-increase", max_p25_mae_increase))
        if max_p75_mae_increase is not None:
            args.extend(("--max-p75-mae-increase", max_p75_mae_increase))
        if max_p90_mae_increase is not None:
            args.extend(("--max-p90-mae-increase", max_p90_mae_increase))
        if max_p95_mae_increase is not None:
            args.extend(("--max-p95-mae-increase", max_p95_mae_increase))
        if max_p50_luma_diff_increase is not None:
            args.extend(("--max-p50-luma-diff-increase", max_p50_luma_diff_increase))
        if max_p95_luma_diff_increase is not None:
            args.extend(("--max-p95-luma-diff-increase", max_p95_luma_diff_increase))
        if max_rmse_increase is not None:
            args.extend(("--max-rmse-increase", max_rmse_increase))
        if max_exact_frac_drop is not None:
            args.extend(("--max-exact-frac-drop", max_exact_frac_drop))
        if max_q3_frac_drop is not None:
            args.extend(("--max-q3-frac-drop", max_q3_frac_drop))
        if max_luma_corr_drop is not None:
            args.extend(("--max-luma-corr-drop", max_luma_corr_drop))
        if max_audio_corr_drop is not None:
            args.extend(("--max-audio-corr-drop", max_audio_corr_drop))
        if max_rms_ratio_drift is not None:
            args.extend(("--max-rms-ratio-drift", max_rms_ratio_drift))
        if max_rms_p50_ratio_drift is not None:
            args.extend(("--max-rms-p50-ratio-drift", max_rms_p50_ratio_drift))
        if max_rms_p95_ratio_drift is not None:
            args.extend(("--max-rms-p95-ratio-drift", max_rms_p95_ratio_drift))
        if max_rms_max_ratio_drift is not None:
            args.extend(("--max-rms-max-ratio-drift", max_rms_max_ratio_drift))
        if max_active_rms_ratio_drift is not None:
            args.extend(("--max-active-rms-ratio-drift", max_active_rms_ratio_drift))
        if max_peak_ratio_drift is not None:
            args.extend(("--max-peak-ratio-drift", max_peak_ratio_drift))
        if max_audio_mean_rms_diff_increase is not None:
            args.extend(("--max-audio-mean-rms-diff-increase", max_audio_mean_rms_diff_increase))
        if max_audio_p50_rms_diff_increase is not None:
            args.extend(("--max-audio-p50-rms-diff-increase", max_audio_p50_rms_diff_increase))
        if max_audio_p95_rms_diff_increase is not None:
            args.extend(("--max-audio-p95-rms-diff-increase", max_audio_p95_rms_diff_increase))
        if snes_stride is not None:
            args.extend(("--snes-stride", snes_stride))
        if port_wav is not None:
            args.extend(("--port-wav", port_wav, "--snes-audio-first", snes_audio_first,
                         "--snes-audio-count", snes_audio_count))
        elif snes_audio_first or snes_audio_count:
            raise ValueError("audio bounds require port_wav")
        if snes_diff_dir is not None:
            args.extend(("--snes-diff-dir", snes_diff_dir))
        if snes_top_diffs is not None:
            args.extend(("--snes-top-diffs", snes_top_diffs))
        if snes_diff_scale is not None:
            args.extend(("--snes-diff-scale", snes_diff_scale))
        if snes_csv is not None:
            args.extend(("--snes-csv", snes_csv))
        if snes_audio_csv is not None:
            args.extend(("--snes-audio-csv", snes_audio_csv))
        if min_psnr is not None:
            args.extend(("--min-psnr", min_psnr))
        if min_channel_psnr is not None:
            args.extend(("--min-channel-psnr", min_channel_psnr))
        if max_channel_psnr_spread is not None:
            args.extend(("--max-channel-psnr-spread", max_channel_psnr_spread))
        if min_p01_psnr is not None:
            args.extend(("--min-p01-psnr", min_p01_psnr))
        if min_p05_psnr is not None:
            args.extend(("--min-p05-psnr", min_p05_psnr))
        if min_p10_psnr is not None:
            args.extend(("--min-p10-psnr", min_p10_psnr))
        if min_p25_psnr is not None:
            args.extend(("--min-p25-psnr", min_p25_psnr))
        if min_p50_psnr is not None:
            args.extend(("--min-p50-psnr", min_p50_psnr))
        if min_p75_psnr is not None:
            args.extend(("--min-p75-psnr", min_p75_psnr))
        if min_p90_psnr is not None:
            args.extend(("--min-p90-psnr", min_p90_psnr))
        if max_mae is not None:
            args.extend(("--max-mae", max_mae))
        if max_channel_mae is not None:
            args.extend(("--max-channel-mae", max_channel_mae))
        if max_channel_mae_spread is not None:
            args.extend(("--max-channel-mae-spread", max_channel_mae_spread))
        if max_mean_rmse is not None:
            args.extend(("--max-mean-rmse", max_mean_rmse))
        if max_p25_mae is not None:
            args.extend(("--max-p25-mae", max_p25_mae))
        if max_p50_mae is not None:
            args.extend(("--max-p50-mae", max_p50_mae))
        if max_p75_mae is not None:
            args.extend(("--max-p75-mae", max_p75_mae))
        if max_p90_mae is not None:
            args.extend(("--max-p90-mae", max_p90_mae))
        if max_p95_mae is not None:
            args.extend(("--max-p95-mae", max_p95_mae))
        if max_p99_mae is not None:
            args.extend(("--max-p99-mae", max_p99_mae))
        if max_diff_frames is not None:
            args.extend(("--max-diff-frames", max_diff_frames))
        if min_exact_frames is not None:
            args.extend(("--min-exact-frames", min_exact_frames))
        if min_nonblack_frames is not None:
            args.extend(("--min-nonblack-frames", min_nonblack_frames))
        if max_black_frame_delta is not None:
            args.extend(("--max-black-frame-delta", max_black_frame_delta))
        if max_channel_err is not None:
            args.extend(("--max-channel-err", max_channel_err))
        if min_peak_levels is not None:
            args.extend(("--min-peak-levels", min_peak_levels))
        if min_worst_psnr is not None:
            args.extend(("--min-worst-psnr", min_worst_psnr))
        if max_worst_mae is not None:
            args.extend(("--max-worst-mae", max_worst_mae))
        if max_worst_bbox_frac is not None:
            args.extend(("--max-worst-bbox-frac", max_worst_bbox_frac))
        if min_exact_frac is not None:
            args.extend(("--min-exact-frac", min_exact_frac))
        if min_exact_frame_frac is not None:
            args.extend(("--min-exact-frame-frac", min_exact_frame_frac))
        if min_q3_frac is not None:
            args.extend(("--min-q3-frac", min_q3_frac))
        if min_worst_q3_frac is not None:
            args.extend(("--min-worst-q3-frac", min_worst_q3_frac))
        if max_channel_bias is not None:
            args.extend(("--max-channel-bias", max_channel_bias))
        if max_luma_diff is not None:
            args.extend(("--max-luma-diff", max_luma_diff))
        if max_p50_luma_diff is not None:
            args.extend(("--max-p50-luma-diff", max_p50_luma_diff))
        if max_p95_luma_diff is not None:
            args.extend(("--max-p95-luma-diff", max_p95_luma_diff))
        if max_frame_luma_diff is not None:
            args.extend(("--max-frame-luma-diff", max_frame_luma_diff))
        if max_luma_std_diff is not None:
            args.extend(("--max-luma-std-diff", max_luma_std_diff))
        if max_luma_step_delta is not None:
            args.extend(("--max-luma-step-delta", max_luma_step_delta))
        if min_luma_corr is not None:
            args.extend(("--min-luma-corr", min_luma_corr))
        if max_video_lag is not None:
            args.extend(("--max-video-lag", max_video_lag))
        if min_audio_corr is not None:
            args.extend(("--min-audio-corr", min_audio_corr))
        if min_rms_ratio is not None:
            args.extend(("--min-rms-ratio", min_rms_ratio))
        if max_rms_ratio is not None:
            args.extend(("--max-rms-ratio", max_rms_ratio))
        if min_rms_p10_ratio is not None:
            args.extend(("--min-rms-p10-ratio", min_rms_p10_ratio))
        if max_rms_p10_ratio is not None:
            args.extend(("--max-rms-p10-ratio", max_rms_p10_ratio))
        if min_rms_p25_ratio is not None:
            args.extend(("--min-rms-p25-ratio", min_rms_p25_ratio))
        if max_rms_p25_ratio is not None:
            args.extend(("--max-rms-p25-ratio", max_rms_p25_ratio))
        if min_rms_p50_ratio is not None:
            args.extend(("--min-rms-p50-ratio", min_rms_p50_ratio))
        if max_rms_p50_ratio is not None:
            args.extend(("--max-rms-p50-ratio", max_rms_p50_ratio))
        if min_rms_p95_ratio is not None:
            args.extend(("--min-rms-p95-ratio", min_rms_p95_ratio))
        if max_rms_p95_ratio is not None:
            args.extend(("--max-rms-p95-ratio", max_rms_p95_ratio))
        if min_rms_max_ratio is not None:
            args.extend(("--min-rms-max-ratio", min_rms_max_ratio))
        if max_rms_max_ratio is not None:
            args.extend(("--max-rms-max-ratio", max_rms_max_ratio))
        if min_peak_ratio is not None:
            args.extend(("--min-peak-ratio", min_peak_ratio))
        if max_peak_ratio is not None:
            args.extend(("--max-peak-ratio", max_peak_ratio))
        if min_active_rms_ratio is not None:
            args.extend(("--min-active-rms-ratio", min_active_rms_ratio))
        if max_active_rms_ratio is not None:
            args.extend(("--max-active-rms-ratio", max_active_rms_ratio))
        if min_active_audio_frac is not None:
            args.extend(("--min-active-audio-frac", min_active_audio_frac))
        if max_audio_mean_rms_diff is not None:
            args.extend(("--max-audio-mean-rms-diff", max_audio_mean_rms_diff))
        if max_audio_p50_rms_diff is not None:
            args.extend(("--max-audio-p50-rms-diff", max_audio_p50_rms_diff))
        if max_audio_p95_rms_diff is not None:
            args.extend(("--max-audio-p95-rms-diff", max_audio_p95_rms_diff))
        if max_audio_max_rms_diff is not None:
            args.extend(("--max-audio-max-rms-diff", max_audio_max_rms_diff))
        if max_audio_lag is not None:
            args.extend(("--max-audio-lag", max_audio_lag))
        if max_audio_clip is not None:
            args.extend(("--max-audio-clip", max_audio_clip))
        if min_audio_peak is not None:
            args.extend(("--min-audio-peak", min_audio_peak))
        if max_audio_peak is not None:
            args.extend(("--max-audio-peak", max_audio_peak))
        if max_audio_silent_frames is not None:
            args.extend(("--max-audio-silent-frames", max_audio_silent_frames))
        if max_audio_silence_delta is not None:
            args.extend(("--max-audio-silence-delta", max_audio_silence_delta))
        if report is not None:
            args.extend(("--report", report))
        if snes_summary_md is not None:
            args.extend(("--snes-summary-md", snes_summary_md))
        return self._call(*args, timeout=timeout)

    def dual_playthrough(self, source_argv, port_argv, *, timeout=120):
        """Pipe a trusted reference runner into one headless custom board.

        source_argv includes its executable. port_argv supplies only the
        custom board options. Both processes share one wall-clock deadline.
        """
        if not all(isinstance(args, (tuple, list)) and args for args in (source_argv, port_argv)):
            raise ValueError("expected nonempty source and port argument lists")
        if type(timeout) not in (float, int) or not math.isfinite(timeout) or timeout <= 0:
            raise ValueError("expected a positive finite timeout in seconds")
        port = list(map(str, port_argv))
        if {"--machine", "--compare-snes", "--play-window", "--gamepad", "--board-present"}.intersection(port):
            raise ValueError("pass only headless custom board options without --machine or --compare-snes")

        started = time.monotonic()

        def remaining():
            return max(0, timeout - (time.monotonic() - started))

        # Keep the frame stream entirely in the OS pipe. Drain diagnostics
        # concurrently so a noisy source cannot block before its next frame.
        diagnostics = bytearray()
        limit = 4096

        def drain(stream):
            for chunk in iter(lambda: stream.read(8192), b""):
                diagnostics.extend(chunk)
                del diagnostics[:-(limit + 1)]

        flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        with subprocess.Popen(list(map(str, source_argv)), stdin=subprocess.DEVNULL,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              creationflags=flags) as source:
            reader = threading.Thread(target=drain, args=(source.stderr,), daemon=True)
            try:
                reader.start()
                with source.stdout:
                    result = subprocess.run(
                        [str(self.executable), "--machine", "custom", *port, "--compare-snes", "-"],
                        stdin=source.stdout, capture_output=True, encoding="utf-8", errors="replace",
                        timeout=remaining(), creationflags=flags,
                    )
                if result.returncode and source.poll() is None:
                    source.kill()
                source.wait(timeout=remaining())
            except subprocess.TimeoutExpired:
                raise subprocess.TimeoutExpired("BootHush dual playthrough", timeout) from None
            finally:
                if source.poll() is None:
                    source.kill()
                source.wait()
                if reader.ident is not None:
                    reader.join()

        info = dict(wall_seconds=time.monotonic() - started, source_exit_code=source.returncode,
                    source_stderr=diagnostics[-limit:].decode("utf-8", errors="replace"),
                    source_stderr_truncated=len(diagnostics) > limit)
        try:
            report = _read_report(result)
        except BoardError as exc:
            exc.report["dual_playthrough"] = info
            raise
        report["dual_playthrough"] = info
        comparison = report.get("snes_comparison")
        if source.returncode:
            report["error"] = "reference runner failed"
            raise BoardError(source.returncode, report, info["source_stderr"])
        if (not isinstance(comparison, dict) or comparison.get("status") != "ok"
                or not comparison.get("segments")):
            report["error"] = "missing or incomplete SNES comparison"
            raise BoardError(1, report, result.stderr)
        return report

    def verify_suite(self, path, *, jobs=None, filter=None, name_glob=None, exclude=None, exclude_glob=None, tags=(), tags_any=(), exclude_tags=(),
                     only_failed=None, sort_cases=None, shuffle=None, shard=None, offset=None, limit=None, repeat=None, retries=None, fail_on_flaky=False, max_flaky=None, fail_fast=False, max_failures=None,
                     min_passed=None, min_executed=None, min_pass_rate=None, max_skipped=None, max_elapsed_ms=None, max_total_case_ms=None, max_case_p95_ms=None, max_mean_case_ms=None, max_case_median_ms=None, max_case_stddev_ms=None, max_case_iqr_ms=None, min_speedup=None, case_max_ms=None, slowest=None, list_only=False, baseline=None, max_slowdown=None, max_baseline_slowdowns=None, max_baseline_elapsed_ratio=None, max_baseline_elapsed_delta_ms=None, fail_on_regressions=False,
                     report=None, junit=None, junit_suite_name=None, summary_md=None, csv=None, timeout=120):
        """Run trusted, bounded custom-board cases. Failed cases raise BoardError."""
        args = ["--verify-suite", path]
        if jobs is not None:
            args.extend(("--jobs", jobs))
        if filter is not None:
            args.extend(("--filter", filter))
        if name_glob is not None:
            args.extend(("--name-glob", name_glob))
        if exclude is not None:
            args.extend(("--exclude", exclude))
        if exclude_glob is not None:
            args.extend(("--exclude-glob", exclude_glob))
        if isinstance(tags, str):
            tags = (tags,)
        for tag in tags:
            args.extend(("--tag", tag))
        if isinstance(tags_any, str):
            tags_any = (tags_any,)
        for tag in tags_any:
            args.extend(("--tag-any", tag))
        if isinstance(exclude_tags, str):
            exclude_tags = (exclude_tags,)
        for tag in exclude_tags:
            args.extend(("--exclude-tag", tag))
        if only_failed is not None:
            args.extend(("--only-failed", only_failed))
        if sort_cases is not None:
            args.extend(("--sort-cases", sort_cases))
        if shuffle is not None:
            args.extend(("--shuffle", shuffle))
        if shard is not None:
            args.extend(("--shard", shard if isinstance(shard, str) else f"{shard[0]}/{shard[1]}"))
        if offset is not None:
            args.extend(("--offset", offset))
        if limit is not None:
            args.extend(("--limit", limit))
        if repeat is not None:
            args.extend(("--repeat", repeat))
        if retries is not None:
            args.extend(("--retries", retries))
        if fail_on_flaky:
            args.append("--fail-on-flaky")
        if max_flaky is not None:
            args.extend(("--max-flaky", max_flaky))
        if fail_fast:
            args.append("--fail-fast")
        if max_failures is not None:
            args.extend(("--max-failures", max_failures))
        if min_passed is not None:
            args.extend(("--min-passed", min_passed))
        if min_executed is not None:
            args.extend(("--min-executed", min_executed))
        if min_pass_rate is not None:
            args.extend(("--min-pass-rate", min_pass_rate))
        if max_skipped is not None:
            args.extend(("--max-skipped", max_skipped))
        if max_elapsed_ms is not None:
            args.extend(("--max-elapsed-ms", max_elapsed_ms))
        if max_total_case_ms is not None:
            args.extend(("--max-total-case-ms", max_total_case_ms))
        if max_case_p95_ms is not None:
            args.extend(("--max-case-p95-ms", max_case_p95_ms))
        if max_mean_case_ms is not None:
            args.extend(("--max-mean-case-ms", max_mean_case_ms))
        if max_case_median_ms is not None:
            args.extend(("--max-case-median-ms", max_case_median_ms))
        if max_case_stddev_ms is not None:
            args.extend(("--max-case-stddev-ms", max_case_stddev_ms))
        if max_case_iqr_ms is not None:
            args.extend(("--max-case-iqr-ms", max_case_iqr_ms))
        if min_speedup is not None:
            args.extend(("--min-speedup", min_speedup))
        if case_max_ms is not None:
            args.extend(("--case-max-ms", case_max_ms))
        if slowest is not None:
            args.extend(("--slowest", slowest))
        if list_only:
            args.append("--list")
        if baseline is not None:
            args.extend(("--baseline", baseline))
        if max_slowdown is not None:
            args.extend(("--max-slowdown", max_slowdown))
        if max_baseline_slowdowns is not None:
            args.extend(("--max-baseline-slowdowns", max_baseline_slowdowns))
        if max_baseline_elapsed_ratio is not None:
            args.extend(("--max-baseline-elapsed-ratio", max_baseline_elapsed_ratio))
        if max_baseline_elapsed_delta_ms is not None:
            args.extend(("--max-baseline-elapsed-delta-ms", max_baseline_elapsed_delta_ms))
        if fail_on_regressions:
            args.append("--fail-on-regressions")
        if report is not None:
            args.extend(("--report", report))
        if junit is not None:
            args.extend(("--junit", junit))
        if junit_suite_name is not None:
            args.extend(("--junit-suite-name", junit_suite_name))
        if summary_md is not None:
            args.extend(("--summary-md", summary_md))
        if csv is not None:
            args.extend(("--csv", csv))
        return self._call(*args, timeout=timeout)

    def verify_cases(self, cases, *, jobs=None, filter=None, name_glob=None, exclude=None, exclude_glob=None, tags=(), tags_any=(), exclude_tags=(),
                     only_failed=None, sort_cases=None, shuffle=None, shard=None, offset=None, limit=None, repeat=None, retries=None, fail_on_flaky=False, max_flaky=None, fail_fast=False, max_failures=None,
                     min_passed=None, min_executed=None, min_pass_rate=None, max_skipped=None, max_elapsed_ms=None, max_total_case_ms=None, max_case_p95_ms=None, max_mean_case_ms=None, max_case_median_ms=None, max_case_stddev_ms=None, max_case_iqr_ms=None, min_speedup=None, case_max_ms=None, slowest=None, list_only=False, baseline=None, max_slowdown=None, max_baseline_slowdowns=None, max_baseline_elapsed_ratio=None, max_baseline_elapsed_delta_ms=None, fail_on_regressions=False,
                     report=None, junit=None, junit_suite_name=None, summary_md=None, csv=None, timeout=120):
        """Run an in-memory sequence of verify-suite case dictionaries."""
        doc = {"schema_version": "boothush.verify_suite.v1", "cases": list(cases)}
        if jobs is not None:
            doc["jobs"] = jobs
        with tempfile.TemporaryDirectory(prefix="boothush-suite-") as tmp:
            suite_path = Path(tmp) / "suite.json"
            suite_path.write_bytes(_encode(doc))
            return self.verify_suite(
                suite_path, jobs=jobs, filter=filter, name_glob=name_glob, exclude=exclude, exclude_glob=exclude_glob, tags=tags, tags_any=tags_any, exclude_tags=exclude_tags,
                only_failed=only_failed, sort_cases=sort_cases, shuffle=shuffle, shard=shard, offset=offset, limit=limit, repeat=repeat, retries=retries,
                fail_on_flaky=fail_on_flaky, max_flaky=max_flaky, fail_fast=fail_fast,
                max_failures=max_failures, min_passed=min_passed, min_executed=min_executed, min_pass_rate=min_pass_rate, max_skipped=max_skipped, max_elapsed_ms=max_elapsed_ms, max_total_case_ms=max_total_case_ms,
                max_case_p95_ms=max_case_p95_ms, max_mean_case_ms=max_mean_case_ms, max_case_median_ms=max_case_median_ms, max_case_stddev_ms=max_case_stddev_ms, max_case_iqr_ms=max_case_iqr_ms, min_speedup=min_speedup, case_max_ms=case_max_ms, slowest=slowest,
                list_only=list_only, baseline=baseline, max_slowdown=max_slowdown, max_baseline_slowdowns=max_baseline_slowdowns, max_baseline_elapsed_ratio=max_baseline_elapsed_ratio, max_baseline_elapsed_delta_ms=max_baseline_elapsed_delta_ms, fail_on_regressions=fail_on_regressions, report=report,
                junit=junit, junit_suite_name=junit_suite_name, summary_md=summary_md, csv=csv, timeout=timeout,
            )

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

    def write_images(self, destination, machine, images, *, mix_q8=None, media=None, save=None):
        """Bind image descriptors to the resolved board and SHA-256 of each file.

        media is the disc file for board.media_drive. save is a tuple of
        (memory id, offset, length) that persists when a host mounts a file.
        """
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
        if media is not None:
            manifest["media"] = dict(path=_relative(Path(media), path), sha256=_digest(Path(media)))
        if save is not None:
            bank, offset, length = save
            manifest["save"] = dict(target_id=bank, offset=offset, length=length)
        encoded = _encode(manifest)
        with path.open("xb") as output:
            output.write(encoded)
        return manifest

    def run(self, machine, images, *, ticks, timeout_ms=10000, until_us=None,
            replay=None, evidence=None, video_fps=None, inspect=(), overlays=(),
            capture_seconds=None, strict_full=False, coalesce_polls=False,
            warp_idle=False, idle_ranges=(), idle_labels=None, skip_audio=False,
            skip_video=False, skip_media=False, video_rgb=None, video_rgb_256=False,
            compare_snes=None, snes_ranges=(), snes_roi=None, snes_scenes=None, snes_baseline=None,
            max_psnr_drop=None, max_channel_psnr_drop=None, max_channel_psnr_spread_increase=None, max_channel_mae_spread_increase=None, max_p01_psnr_drop=None, max_p05_psnr_drop=None, max_p10_psnr_drop=None, max_p25_psnr_drop=None, max_p50_psnr_drop=None, max_p75_psnr_drop=None, max_p90_psnr_drop=None, max_worst_psnr_drop=None, max_mae_increase=None, max_p25_mae_increase=None, max_p75_mae_increase=None, max_p90_mae_increase=None, max_p95_mae_increase=None, max_p50_luma_diff_increase=None, max_p95_luma_diff_increase=None, max_rmse_increase=None, max_exact_frac_drop=None, max_q3_frac_drop=None, max_luma_corr_drop=None, max_audio_corr_drop=None, max_rms_ratio_drift=None, max_rms_p50_ratio_drift=None, max_rms_p95_ratio_drift=None, max_rms_max_ratio_drift=None, max_active_rms_ratio_drift=None, max_peak_ratio_drift=None, max_audio_mean_rms_diff_increase=None, max_audio_p50_rms_diff_increase=None, max_audio_p95_rms_diff_increase=None,
            snes_stride=None, snes_audio=False, snes_audio_first=None, snes_audio_count=None, snes_report=None, snes_summary_md=None,
            snes_diff_dir=None, snes_top_diffs=None, snes_diff_scale=None, snes_csv=None, snes_audio_csv=None, min_psnr=None, min_channel_psnr=None, max_channel_psnr_spread=None, min_p01_psnr=None, min_p05_psnr=None, min_p10_psnr=None, min_p25_psnr=None, min_p50_psnr=None, min_p75_psnr=None, min_p90_psnr=None, max_mae=None, max_channel_mae=None, max_channel_mae_spread=None, max_mean_rmse=None,
            max_p25_mae=None, max_p50_mae=None, max_p75_mae=None, max_p90_mae=None, max_p95_mae=None, max_p99_mae=None, min_worst_psnr=None, max_worst_mae=None, max_worst_bbox_frac=None, min_exact_frac=None, min_exact_frame_frac=None, min_q3_frac=None, min_worst_q3_frac=None, max_channel_bias=None, max_luma_diff=None, max_p50_luma_diff=None, max_p95_luma_diff=None, max_frame_luma_diff=None, max_luma_std_diff=None, max_luma_step_delta=None, min_luma_corr=None, max_video_lag=None, min_audio_corr=None,
            min_rms_ratio=None, max_rms_ratio=None, min_rms_p10_ratio=None, max_rms_p10_ratio=None, min_rms_p25_ratio=None, max_rms_p25_ratio=None, min_rms_p50_ratio=None, max_rms_p50_ratio=None, min_rms_p95_ratio=None, max_rms_p95_ratio=None, min_rms_max_ratio=None, max_rms_max_ratio=None, min_peak_ratio=None, max_peak_ratio=None, min_active_rms_ratio=None, max_active_rms_ratio=None, min_active_audio_frac=None, max_audio_mean_rms_diff=None, max_audio_p50_rms_diff=None, max_audio_p95_rms_diff=None, max_audio_max_rms_diff=None,
            max_audio_lag=None, max_audio_clip=None, min_audio_peak=None, max_audio_peak=None, max_audio_silent_frames=None, max_audio_silence_delta=None, max_diff_frames=None, min_exact_frames=None, min_nonblack_frames=None, max_black_frame_delta=None, max_channel_err=None, min_peak_levels=None, save_file=None, single_steps=False, video_from_us=None):
        """Run headlessly with a required tick ceiling and a wall timeout."""
        if type(timeout_ms) is not int or not 1 <= timeout_ms <= 3600000:
            raise ValueError("timeout_ms must be an integer in 1..3600000")
        if type(ticks) is not int or not 1 <= ticks < 2 ** 63:
            raise ValueError("ticks must be an integer in 1..2**63-1")
        args = ["--machine", "custom", "--board", machine, "--images", images,
                "--ticks", ticks, "--timeout-ms", timeout_ms]
        roi_val = None if snes_roi is None else (snes_roi if isinstance(snes_roi, str) else ":".join(map(str, snes_roi)))
        for flag, value in (("--until-us", until_us), ("--input", replay),
                            ("--evidence", evidence), ("--video-fps", video_fps), ("--video-from-us", video_from_us),
                            ("--capture-seconds", capture_seconds),
                            ("--idle-labels", idle_labels), ("--video-rgb", video_rgb),
                            ("--compare-snes", compare_snes), ("--snes-roi", roi_val),
                            ("--snes-scenes", snes_scenes),
                            ("--snes-baseline", snes_baseline), ("--max-psnr-drop", max_psnr_drop), ("--max-channel-psnr-drop", max_channel_psnr_drop), ("--max-channel-psnr-spread-increase", max_channel_psnr_spread_increase), ("--max-channel-mae-spread-increase", max_channel_mae_spread_increase), ("--max-p01-psnr-drop", max_p01_psnr_drop), ("--max-p05-psnr-drop", max_p05_psnr_drop), ("--max-p10-psnr-drop", max_p10_psnr_drop), ("--max-p25-psnr-drop", max_p25_psnr_drop), ("--max-p50-psnr-drop", max_p50_psnr_drop), ("--max-p75-psnr-drop", max_p75_psnr_drop), ("--max-p90-psnr-drop", max_p90_psnr_drop), ("--max-worst-psnr-drop", max_worst_psnr_drop),
                            ("--max-mae-increase", max_mae_increase), ("--max-p25-mae-increase", max_p25_mae_increase), ("--max-p75-mae-increase", max_p75_mae_increase), ("--max-p90-mae-increase", max_p90_mae_increase), ("--max-p95-mae-increase", max_p95_mae_increase), ("--max-p50-luma-diff-increase", max_p50_luma_diff_increase), ("--max-p95-luma-diff-increase", max_p95_luma_diff_increase), ("--max-rmse-increase", max_rmse_increase), ("--max-exact-frac-drop", max_exact_frac_drop), ("--max-q3-frac-drop", max_q3_frac_drop), ("--max-luma-corr-drop", max_luma_corr_drop), ("--max-audio-corr-drop", max_audio_corr_drop), ("--max-rms-ratio-drift", max_rms_ratio_drift), ("--max-rms-p50-ratio-drift", max_rms_p50_ratio_drift), ("--max-rms-p95-ratio-drift", max_rms_p95_ratio_drift), ("--max-rms-max-ratio-drift", max_rms_max_ratio_drift), ("--max-active-rms-ratio-drift", max_active_rms_ratio_drift), ("--max-peak-ratio-drift", max_peak_ratio_drift), ("--max-audio-mean-rms-diff-increase", max_audio_mean_rms_diff_increase), ("--max-audio-p50-rms-diff-increase", max_audio_p50_rms_diff_increase), ("--max-audio-p95-rms-diff-increase", max_audio_p95_rms_diff_increase),
                            ("--snes-stride", snes_stride),
                            ("--snes-audio-first", snes_audio_first), ("--snes-audio-count", snes_audio_count),
                            ("--snes-report", snes_report), ("--snes-summary-md", snes_summary_md),
                            ("--snes-diff-dir", snes_diff_dir), ("--snes-top-diffs", snes_top_diffs),
                            ("--snes-diff-scale", snes_diff_scale),
                            ("--snes-csv", snes_csv), ("--snes-audio-csv", snes_audio_csv),
                            ("--min-psnr", min_psnr), ("--min-channel-psnr", min_channel_psnr), ("--max-channel-psnr-spread", max_channel_psnr_spread), ("--min-p01-psnr", min_p01_psnr), ("--min-p05-psnr", min_p05_psnr), ("--min-p10-psnr", min_p10_psnr), ("--min-p25-psnr", min_p25_psnr), ("--min-p50-psnr", min_p50_psnr), ("--min-p75-psnr", min_p75_psnr), ("--min-p90-psnr", min_p90_psnr), ("--max-mae", max_mae), ("--max-channel-mae", max_channel_mae), ("--max-channel-mae-spread", max_channel_mae_spread), ("--max-mean-rmse", max_mean_rmse),
                            ("--max-p25-mae", max_p25_mae), ("--max-p50-mae", max_p50_mae), ("--max-p75-mae", max_p75_mae), ("--max-p90-mae", max_p90_mae), ("--max-p95-mae", max_p95_mae), ("--max-p99-mae", max_p99_mae),
                            ("--max-diff-frames", max_diff_frames), ("--min-exact-frames", min_exact_frames), ("--min-nonblack-frames", min_nonblack_frames),
                            ("--max-black-frame-delta", max_black_frame_delta), ("--max-channel-err", max_channel_err), ("--min-peak-levels", min_peak_levels),
                            ("--min-worst-psnr", min_worst_psnr), ("--max-worst-mae", max_worst_mae), ("--max-worst-bbox-frac", max_worst_bbox_frac),
                            ("--min-exact-frac", min_exact_frac), ("--min-exact-frame-frac", min_exact_frame_frac), ("--min-q3-frac", min_q3_frac), ("--min-worst-q3-frac", min_worst_q3_frac),
                            ("--max-channel-bias", max_channel_bias),
                            ("--max-luma-diff", max_luma_diff), ("--max-p50-luma-diff", max_p50_luma_diff), ("--max-p95-luma-diff", max_p95_luma_diff), ("--max-frame-luma-diff", max_frame_luma_diff), ("--max-luma-std-diff", max_luma_std_diff), ("--max-luma-step-delta", max_luma_step_delta),
                            ("--min-luma-corr", min_luma_corr), ("--max-video-lag", max_video_lag),
                            ("--min-audio-corr", min_audio_corr),
                            ("--min-rms-ratio", min_rms_ratio), ("--max-rms-ratio", max_rms_ratio),
                            ("--min-rms-p10-ratio", min_rms_p10_ratio), ("--max-rms-p10-ratio", max_rms_p10_ratio),
                            ("--min-rms-p25-ratio", min_rms_p25_ratio), ("--max-rms-p25-ratio", max_rms_p25_ratio),
                            ("--min-rms-p50-ratio", min_rms_p50_ratio), ("--max-rms-p50-ratio", max_rms_p50_ratio),
                            ("--min-rms-p95-ratio", min_rms_p95_ratio), ("--max-rms-p95-ratio", max_rms_p95_ratio),
                            ("--min-rms-max-ratio", min_rms_max_ratio), ("--max-rms-max-ratio", max_rms_max_ratio),
                            ("--min-peak-ratio", min_peak_ratio), ("--max-peak-ratio", max_peak_ratio),
                            ("--min-active-rms-ratio", min_active_rms_ratio), ("--max-active-rms-ratio", max_active_rms_ratio), ("--min-active-audio-frac", min_active_audio_frac),
                            ("--max-audio-mean-rms-diff", max_audio_mean_rms_diff),
                            ("--max-audio-p50-rms-diff", max_audio_p50_rms_diff),
                            ("--max-audio-p95-rms-diff", max_audio_p95_rms_diff),
                            ("--max-audio-max-rms-diff", max_audio_max_rms_diff),
                            ("--max-audio-lag", max_audio_lag),
                            ("--max-audio-clip", max_audio_clip),
                            ("--min-audio-peak", min_audio_peak),
                            ("--max-audio-peak", max_audio_peak),
                            ("--max-audio-silent-frames", max_audio_silent_frames),
                            ("--max-audio-silence-delta", max_audio_silence_delta),
                            ("--save-file", save_file)):
            if value is not None:
                args.extend((flag, value))
        for flag, enabled in (("--strict-full", strict_full), ("--coalesce-polls", coalesce_polls),
                              ("--warp-idle", warp_idle),
                              ("--skip-audio", skip_audio), ("--skip-video", skip_video),
                              ("--skip-media", skip_media), ("--video-rgb-256", video_rgb_256),
                              ("--snes-audio", snes_audio), ("--single-steps", single_steps)):
            if enabled:
                args.append(flag)
        for cpu, begin, end in idle_ranges:
            args.extend(("--idle-range", f"{cpu}:{begin}:{end}"))
        args.extend(_snes_range_args(snes_ranges))
        for index, spec in enumerate(overlays):
            if index >= 128:
                raise ValueError("at most 128 memory overlays")
            if isinstance(spec, str):
                args.extend(("--overlay", spec))
            else:
                bank, offset, data = spec
                hex_data = data.hex() if isinstance(data, (bytes, bytearray)) else str(data)
                args.extend(("--overlay", f"{bank}:{offset}:{hex_data}"))
        for index, (bank, offset, length) in enumerate(inspect):
            if index >= 128:
                raise ValueError("at most 128 bank inspections")
            args.extend(("--inspect-bank", f"{bank}:{offset}:{length}"))
        # Allow for guest loading and evidence serialization outside the run loop.
        return self._call(*args, timeout=timeout_ms / 1000 + 30)
