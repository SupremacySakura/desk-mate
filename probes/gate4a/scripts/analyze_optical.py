#!/usr/bin/env python3
"""Gate 4A 240 fps+ optical latency analyzer with a conservative error bound.

ADR 0007 requires, for every latency load:

* at least 100 valid paired host->device transitions sampled with
  pseudorandom, non-synchronous intervals (so the camera and both displays
  cannot phase-lock on 60/120/240 Hz harmonics);
* P50 / P95 / P99, the sample count N, and a *conservative* error upper bound
  ``epsilon``;
* the 3-state verdict on the photon P95 point estimate ``L``:

  - ``N < 100``                      -> ``INSUFFICIENT_SAMPLES``
  - ``L + epsilon <= 40.0 ms``       -> ``PASS``
  - ``L - epsilon >  40.0 ms``       -> ``FAIL``
  - otherwise                        -> ``INCONCLUSIVE``

ADR 0007 explicitly forbids treating the 240 fps 4.17 ms frame interval as the
whole error bound: "240fps 的 4.17ms 帧间隔只是初始量化量级，不能在未分析曝光、
双屏响应和子帧插值误差时直接当作完整误差上界". ``epsilon`` is therefore the sum
of independent worst-case terms (see :func:`compute_error_bound`).

Inputs
------
* ``--video PATH`` with ``--host-roi`` / ``--device-roi`` -- decoded through an
  ``ffmpeg`` raw grayscale pipe when ``ffmpeg`` is available.
* ``--luminance-csv PATH`` / ``--luminance-json PATH`` -- pre-extracted
  per-frame ROI luminance, which makes the analysis 100% deterministic and
  unit-testable without ``ffmpeg``.

Nothing here invents measurements: with no camera footage or luminance series
the verdict is ``NOT_EVALUATED``.
"""

from __future__ import annotations

import argparse
import csv
import json
import math
import shutil
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable, Sequence

SCHEMA = "deskmate.gate4a.optical.v1"
THRESHOLD_MS = 40.0
MIN_SAMPLES = 100

VERDICT_PASS = "PASS"
VERDICT_FAIL = "FAIL"
VERDICT_INCONCLUSIVE = "INCONCLUSIVE"
VERDICT_INSUFFICIENT = "INSUFFICIENT_SAMPLES"
VERDICT_NOT_EVALUATED = "NOT_EVALUATED"


# --------------------------------------------------------------------- stats --


def nearest_rank(sorted_values: Sequence[float], quantile: float) -> float:
    """Nearest-rank percentile: always a value that was actually observed."""
    if not sorted_values:
        return 0.0
    if not 0.0 <= quantile <= 1.0:
        raise ValueError(f"quantile must be in [0, 1], got {quantile}")
    rank = max(1, math.ceil(quantile * len(sorted_values)))
    return sorted_values[min(rank - 1, len(sorted_values) - 1)]


@dataclass(frozen=True)
class Distribution:
    count: int
    p50_ms: float
    p95_ms: float
    p99_ms: float
    min_ms: float
    max_ms: float
    mean_ms: float

    def to_json(self) -> dict:
        return {
            "samples": self.count,
            "p50_ms": round(self.p50_ms, 6),
            "p95_ms": round(self.p95_ms, 6),
            "p99_ms": round(self.p99_ms, 6),
            "min_ms": round(self.min_ms, 6),
            "max_ms": round(self.max_ms, 6),
            "mean_ms": round(self.mean_ms, 6),
        }


def summarize(samples_ms: Iterable[float]) -> Distribution:
    values = sorted(float(value) for value in samples_ms)
    if not values:
        return Distribution(0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0)
    total = sum(values)
    return Distribution(
        count=len(values),
        p50_ms=nearest_rank(values, 0.50),
        p95_ms=nearest_rank(values, 0.95),
        p99_ms=nearest_rank(values, 0.99),
        min_ms=values[0],
        max_ms=values[-1],
        mean_ms=total / len(values),
    )


# ------------------------------------------------------------- error bound --


@dataclass(frozen=True)
class ErrorBoundTerms:
    """Every independent worst-case term that makes up ``epsilon``.

    All terms are *upper bounds* on a one-sided contribution to the measured
    host->device latency. They are added, never root-sum-squared, because ADR
    0007 asks for a conservative bound rather than a statistical estimate.
    """

    camera_frame_ms: float
    exposure_ms: float
    host_refresh_ms: float
    device_refresh_ms: float
    subframe_ms: float

    @property
    def total_ms(self) -> float:
        return (
            self.camera_frame_ms
            + self.exposure_ms
            + self.host_refresh_ms
            + self.device_refresh_ms
            + self.subframe_ms
        )

    def to_json(self) -> dict:
        return {
            "camera_frame_quantization_ms": round(self.camera_frame_ms, 6),
            "exposure_and_rolling_shutter_ms": round(self.exposure_ms, 6),
            "host_display_refresh_ms": round(self.host_refresh_ms, 6),
            "device_display_response_ms": round(self.device_refresh_ms, 6),
            "subframe_uncertainty_ms": round(self.subframe_ms, 6),
            "epsilon_ms": round(self.total_ms, 6),
        }


def compute_error_bound(
    camera_fps: float,
    exposure_ms: float,
    host_refresh_hz: float,
    device_refresh_hz: float,
    device_response_ms: float = 0.0,
    subframe_fraction: float = 0.5,
) -> ErrorBoundTerms:
    """Build the conservative ``epsilon`` for one optical capture setup.

    * ``camera_frame_ms`` -- one full camera frame interval ``1000 / fps``.
      Both the host transition and the device transition can only be localised
      to the frame in which they became visible, so a full frame interval is
      charged in each direction; the two are carried as a single ``1 / fps``
      quantization term plus the explicit sub-frame term below.
    * ``exposure_ms`` -- shutter / rolling-shutter allowance. A rolling-shutter
      sensor integrates each ROI row over the exposure window, and the ROI is
      not at the top of the frame, so the full exposure is charged.
    * ``host_refresh_ms`` -- the host display may hold the new frame for up to
      one refresh interval before it is scanned out.
    * ``device_refresh_ms`` -- the device panel may hold the decoded frame for
      up to one refresh interval, plus any measured panel response time.
    * ``subframe_ms`` -- sub-frame interpolation uncertainty between the
      camera frame grid and the two display grids.

    ``subframe_fraction`` must be in ``[0, 1]``; ``0.5`` charges half a camera
    frame, which is the largest residual after the frame quantization term.
    """
    if camera_fps <= 0:
        raise ValueError("camera_fps must be positive")
    if host_refresh_hz <= 0 or device_refresh_hz <= 0:
        raise ValueError("display refresh rates must be positive")
    if exposure_ms < 0 or device_response_ms < 0:
        raise ValueError("exposure and response allowances must be non-negative")
    if not 0.0 <= subframe_fraction <= 1.0:
        raise ValueError("subframe_fraction must be in [0, 1]")

    camera_frame_ms = 1000.0 / camera_fps
    return ErrorBoundTerms(
        camera_frame_ms=camera_frame_ms,
        exposure_ms=exposure_ms,
        host_refresh_ms=1000.0 / host_refresh_hz,
        device_refresh_ms=1000.0 / device_refresh_hz + device_response_ms,
        subframe_ms=camera_frame_ms * subframe_fraction,
    )


# ------------------------------------------------------------------ verdict --


def evaluate_verdict(
    latency_p95_ms: float,
    epsilon_ms: float,
    sample_count: int,
    threshold_ms: float = THRESHOLD_MS,
    min_samples: int = MIN_SAMPLES,
) -> str:
    """ADR 0007 3-state verdict plus the insufficient-sample short circuit."""
    if sample_count < min_samples:
        return VERDICT_INSUFFICIENT
    if latency_p95_ms + epsilon_ms <= threshold_ms:
        return VERDICT_PASS
    if latency_p95_ms - epsilon_ms > threshold_ms:
        return VERDICT_FAIL
    return VERDICT_INCONCLUSIVE


# ------------------------------------------------------- transition detection --


@dataclass(frozen=True)
class Transition:
    frame_index: int
    time_ms: float
    rising: bool


def detect_transitions(
    luminance: Sequence[float],
    camera_fps: float,
    threshold: float | None = None,
    min_dwell_frames: int = 2,
) -> list[Transition]:
    """Detect high-contrast black<->white transitions in an ROI luminance series.

    A transition is a step whose absolute jump is at least half of the series'
    full swing (``(max - min) / 2``) unless an explicit ``threshold`` is given.
    ``min_dwell_frames`` debounces a transition that is still settling across
    consecutive frames (a rolling-shutter ROI can be half-lit for one frame).
    """
    if camera_fps <= 0:
        raise ValueError("camera_fps must be positive")
    if min_dwell_frames < 1:
        raise ValueError("min_dwell_frames must be >= 1")
    if len(luminance) < 2:
        return []

    values = [float(value) for value in luminance]
    if threshold is None:
        swing = max(values) - min(values)
        if swing <= 0:
            return []
        threshold = swing / 2.0

    transitions: list[Transition] = []
    last_transition_frame = -min_dwell_frames
    previous = values[0]
    for index in range(1, len(values)):
        current = values[index]
        delta = current - previous
        if abs(delta) >= threshold and index - last_transition_frame >= min_dwell_frames:
            transitions.append(
                Transition(
                    frame_index=index,
                    time_ms=index * 1000.0 / camera_fps,
                    rising=delta > 0,
                )
            )
            last_transition_frame = index
        previous = current
    return transitions


def pair_transitions(
    host: Sequence[Transition],
    device: Sequence[Transition],
    camera_fps: float,
    max_latency_ms: float,
) -> list[float]:
    """Pair each host transition with the next same-polarity device transition.

    Pairing is strictly forward in time and same-polarity: a host white->black
    step must be matched with the device's white->black step, never with the
    opposite edge. An unpaired host transition is dropped, which reduces N and
    can only move the verdict towards ``INSUFFICIENT_SAMPLES`` /
    ``INCONCLUSIVE`` -- never towards a false ``PASS``.
    """
    if camera_fps <= 0:
        raise ValueError("camera_fps must be positive")
    if max_latency_ms <= 0:
        raise ValueError("max_latency_ms must be positive")

    device_by_polarity: dict[bool, list[Transition]] = {True: [], False: []}
    for transition in device:
        device_by_polarity[transition.rising].append(transition)
    for bucket in device_by_polarity.values():
        bucket.sort(key=lambda item: item.frame_index)

    latencies: list[float] = []
    used: dict[bool, set[int]] = {True: set(), False: set()}
    for host_transition in sorted(host, key=lambda item: item.frame_index):
        bucket = device_by_polarity[host_transition.rising]
        consumed = used[host_transition.rising]
        for candidate in bucket:
            if candidate.frame_index <= host_transition.frame_index:
                continue
            if candidate.frame_index in consumed:
                continue
            latency_ms = candidate.time_ms - host_transition.time_ms
            if latency_ms > max_latency_ms:
                break
            consumed.add(candidate.frame_index)
            latencies.append(latency_ms)
            break
    return latencies


# ------------------------------------------------------------------- loading --


@dataclass
class LuminanceSeries:
    host: list[float] = field(default_factory=list)
    device: list[float] = field(default_factory=list)
    source: str = ""
    camera_fps: float | None = None


def load_luminance_csv(path: Path, camera_fps: float) -> LuminanceSeries:
    """Load ``frame,host,device`` (or ``frame,host`` / ``host,device``) rows."""
    series = LuminanceSeries(source=str(path), camera_fps=camera_fps)
    with path.open(newline="", encoding="utf-8") as handle:
        reader = csv.DictReader(handle)
        if reader.fieldnames is None:
            raise ValueError(f"{path}: empty CSV header")
        fields = {name.strip().lower(): name for name in reader.fieldnames}
        host_key = fields.get("host") or fields.get("host_luma") or fields.get("host_luminance")
        device_key = (
            fields.get("device")
            or fields.get("device_luma")
            or fields.get("device_luminance")
        )
        if host_key is None or device_key is None:
            raise ValueError(
                f"{path}: CSV needs host and device luminance columns, got {reader.fieldnames}"
            )
        for row in reader:
            series.host.append(float(row[host_key]))
            series.device.append(float(row[device_key]))
    if len(series.host) != len(series.device):
        raise ValueError(f"{path}: host/device column lengths differ")
    if not series.host:
        raise ValueError(f"{path}: no luminance rows")
    return series


def load_luminance_json(path: Path, camera_fps: float | None) -> LuminanceSeries:
    """Load ``{"camera_fps": ..., "host": [...], "device": [...]}``."""
    payload = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(payload, dict):
        raise ValueError(f"{path}: JSON root must be an object")
    fps = payload.get("camera_fps", camera_fps)
    if fps is None:
        raise ValueError(f"{path}: camera_fps missing and not supplied on the CLI")
    series = LuminanceSeries(source=str(path), camera_fps=float(fps))
    for key, target in (("host", series.host), ("device", series.device)):
        values = payload.get(key)
        if not isinstance(values, list):
            raise ValueError(f"{path}: '{key}' must be a list of luminance values")
        target.extend(float(value) for value in values)
    if len(series.host) != len(series.device):
        raise ValueError(f"{path}: host/device series lengths differ")
    if not series.host:
        raise ValueError(f"{path}: no luminance values")
    return series


def _parse_roi(text: str) -> tuple[int, int, int, int]:
    parts = [part.strip() for part in text.split(",")]
    if len(parts) != 4:
        raise ValueError(f"ROI must be 'x,y,w,h', got {text!r}")
    x, y, width, height = (int(part) for part in parts)
    if width <= 0 or height <= 0:
        raise ValueError(f"ROI width/height must be positive, got {text!r}")
    return x, y, width, height


def _probe_video_geometry(binary: str, path: Path) -> tuple[int, int, float | None]:
    """Read the real coded width/height (and frame rate) with ``ffprobe``.

    The ROI cannot be used to infer the frame size: any pixel outside the ROI
    bounding box would be mis-read as the start of the next frame and silently
    shift every later transition.
    """
    ffprobe = shutil.which("ffprobe")
    if ffprobe is None:
        raise RuntimeError(
            "ffprobe is required to read the real frame geometry; install "
            "ffmpeg/ffprobe or supply --luminance-csv / --luminance-json"
        )
    result = subprocess.run(
        [
            ffprobe,
            "-hide_banner",
            "-loglevel",
            "error",
            "-select_streams",
            "v:0",
            "-show_entries",
            "stream=width,height,avg_frame_rate",
            "-of",
            "json",
            str(path),
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        raise RuntimeError(f"{path}: ffprobe could not read the stream geometry")
    payload = json.loads(result.stdout or "{}")
    streams = payload.get("streams") or []
    if not streams:
        raise ValueError(f"{path}: no video stream found")
    stream = streams[0]
    width = int(stream["width"])
    height = int(stream["height"])
    fps: float | None = None
    rate = stream.get("avg_frame_rate")
    if isinstance(rate, str) and "/" in rate:
        numerator, denominator = rate.split("/", 1)
        try:
            denominator_value = float(denominator)
            if denominator_value > 0:
                fps = float(numerator) / denominator_value
        except ValueError:
            fps = None
    return width, height, fps


def load_video_luminance(
    path: Path,
    host_roi: tuple[int, int, int, int],
    device_roi: tuple[int, int, int, int],
    camera_fps: float | None,
    ffmpeg: str | None = None,
) -> LuminanceSeries:
    """Decode a 240 fps+ recording into two ROI mean-luminance series.

    Uses ``ffmpeg`` to emit raw gray frames and averages each ROI in pure
    Python. The ROI must be a flat patch; the mean of a high-contrast patch is
    a stable transition signal.
    """
    binary = ffmpeg or shutil.which("ffmpeg")
    if binary is None:
        raise RuntimeError(
            "ffmpeg is required to decode a camera recording; install it or "
            "supply --luminance-csv / --luminance-json"
        )
    if not path.exists():
        raise FileNotFoundError(f"{path}: camera recording not found")

    width, height, probed_fps = _probe_video_geometry(binary, path)
    fps = camera_fps if camera_fps is not None else probed_fps
    if fps is None or fps <= 0:
        raise ValueError(
 f"{path}: could not determine the camera frame rate; pass --camera-fps"
        )

    for label, roi in (("host", host_roi), ("device", device_roi)):
        x, y, roi_width, roi_height = roi
        if x < 0 or y < 0 or x + roi_width > width or y + roi_height > height:
            raise ValueError(
                f"{path}: {label} ROI {roi} does not fit inside the decoded "
                f"{width}x{height} frame"
            )

    # Decode at the *probed* geometry so the raw pipe is exactly width*height
    # bytes per frame; scaling or cropping here would desynchronise the stream.
    command = [
        binary,
        "-hide_banner",
        "-loglevel",
        "error",
        "-i",
        str(path),
        "-vf",
        f"scale={width}:{height}",
        "-f",
        "rawvideo",
        "-pix_fmt",
        "gray",
        "-",
    ]
    process = subprocess.Popen(command, stdout=subprocess.PIPE)
    assert process.stdout is not None

    series = LuminanceSeries(source=str(path), camera_fps=fps)
    frame_bytes = width * height
    try:
        while True:
            buffer = process.stdout.read(frame_bytes)
            if len(buffer) < frame_bytes:
                break
            series.host.append(_roi_mean(buffer, width, host_roi))
            series.device.append(_roi_mean(buffer, width, device_roi))
    finally:
        process.stdout.close()
        process.wait()
    if not series.host:
        raise ValueError(f"{path}: no frames decoded")
    return series


def _roi_mean(frame: bytes, stride: int, roi: tuple[int, int, int, int]) -> float:
    x, y, width, height = roi
    total = 0
    count = 0
    for row in range(y, y + height):
        base = row * stride + x
        chunk = frame[base : base + width]
        total += sum(chunk)
        count += width
    return total / count if count else 0.0


# ------------------------------------------------------------------ analysis --


def analyze(
    series: LuminanceSeries,
    camera_fps: float,
    exposure_ms: float,
    host_refresh_hz: float,
    device_refresh_hz: float,
    device_response_ms: float = 0.0,
    max_latency_ms: float = 250.0,
    threshold: float | None = None,
    min_dwell_frames: int = 2,
) -> dict:
    """Full optical analysis: transitions -> pairing -> percentiles -> verdict."""
    if series.camera_fps is not None and abs(series.camera_fps - camera_fps) > 1e-6:
        raise ValueError(
            f"camera_fps mismatch: series says {series.camera_fps}, CLI says {camera_fps}"
        )

    host_transitions = detect_transitions(
        series.host, camera_fps, threshold=threshold, min_dwell_frames=min_dwell_frames
    )
    device_transitions = detect_transitions(
        series.device, camera_fps, threshold=threshold, min_dwell_frames=min_dwell_frames
    )
    latencies = pair_transitions(
        host_transitions, device_transitions, camera_fps, max_latency_ms
    )
    distribution = summarize(latencies)
    error_bound = compute_error_bound(
        camera_fps=camera_fps,
        exposure_ms=exposure_ms,
        host_refresh_hz=host_refresh_hz,
        device_refresh_hz=device_refresh_hz,
        device_response_ms=device_response_ms,
    )
    verdict = evaluate_verdict(
        latency_p95_ms=distribution.p95_ms,
        epsilon_ms=error_bound.total_ms,
        sample_count=distribution.count,
    )
    return {
        "schema": SCHEMA,
        "evidence_class": "real-optical-capture"
        if series.source
        else "unavailable",
        "source": series.source,
        "camera_fps": camera_fps,
        "frame_count": len(series.host),
        "capture_duration_ms": round(len(series.host) * 1000.0 / camera_fps, 3),
        "host_transitions": len(host_transitions),
        "device_transitions": len(device_transitions),
        "paired_samples": distribution.count,
        "min_required_samples": MIN_SAMPLES,
        "latency": distribution.to_json(),
        "error_bound": error_bound.to_json(),
        "threshold_ms": THRESHOLD_MS,
        "verdict": verdict,
        "verdict_rule": (
            "N<100 -> INSUFFICIENT_SAMPLES; L_p95+epsilon<=40ms -> PASS; "
            "L_p95-epsilon>40ms -> FAIL; otherwise INCONCLUSIVE"
        ),
    }


def render_markdown(report: dict) -> str:
    latency = report["latency"]
    bound = report["error_bound"]
    lines = [
        "# Gate 4A optical latency report",
        "",
        f"- Source: `{report['source']}`",
        f"- Evidence class: `{report['evidence_class']}`",
        f"- Camera frame rate: `{report['camera_fps']} fps`",
        f"- Frames analysed: `{report['frame_count']}` "
        f"(`{report['capture_duration_ms']} ms`)",
        f"- Host transitions: `{report['host_transitions']}`",
        f"- Device transitions: `{report['device_transitions']}`",
        f"- Paired samples N: `{report['paired_samples']}` "
        f"(required `>= {report['min_required_samples']}`)",
        "",
        "## Photon latency",
        "",
        "| Metric | Value (ms) |",
        "| --- | ---: |",
        f"| P50 | {latency['p50_ms']:.3f} |",
        f"| P95 (L) | {latency['p95_ms']:.3f} |",
        f"| P99 | {latency['p99_ms']:.3f} |",
        f"| min | {latency['min_ms']:.3f} |",
        f"| max | {latency['max_ms']:.3f} |",
        "",
        "## Conservative error bound (epsilon)",
        "",
        "| Term | Value (ms) |",
        "| --- | ---: |",
        f"| camera frame quantization (1/fps) | {bound['camera_frame_quantization_ms']:.3f} |",
        f"| exposure / rolling shutter | {bound['exposure_and_rolling_shutter_ms']:.3f} |",
        f"| host display refresh | {bound['host_display_refresh_ms']:.3f} |",
        f"| device display response | {bound['device_display_response_ms']:.3f} |",
        f"| sub-frame uncertainty | {bound['subframe_uncertainty_ms']:.3f} |",
        f"| **epsilon** | **{bound['epsilon_ms']:.3f}** |",
        "",
        "## Verdict",
        "",
        f"- Threshold: `{report['threshold_ms']} ms`",
        f"- Rule: {report['verdict_rule']}",
        f"- **Verdict: `{report['verdict']}`**",
        "",
    ]
    return "\n".join(lines)


def build_not_evaluated(reason: str) -> dict:
    return {
        "schema": SCHEMA,
        "evidence_class": "not-evaluated",
        "source": "",
        "verdict": VERDICT_NOT_EVALUATED,
        "reason": reason,
        "paired_samples": 0,
        "min_required_samples": MIN_SAMPLES,
        "threshold_ms": THRESHOLD_MS,
    }


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--video", type=Path, help="240 fps+ camera recording")
    parser.add_argument("--luminance-csv", type=Path)
    parser.add_argument("--luminance-json", type=Path)
    parser.add_argument("--host-roi", help="'x,y,w,h' ROI on the host display")
    parser.add_argument("--device-roi", help="'x,y,w,h' ROI on the device panel")
    parser.add_argument("--camera-fps", type=float, default=None)
    parser.add_argument("--exposure-ms", type=float, default=2.0)
    parser.add_argument("--host-refresh-hz", type=float, default=60.0)
    parser.add_argument("--device-refresh-hz", type=float, default=120.0)
    parser.add_argument("--device-response-ms", type=float, default=0.0)
    parser.add_argument("--max-latency-ms", type=float, default=250.0)
    parser.add_argument("--threshold", type=float, default=None)
    parser.add_argument("--min-dwell-frames", type=int, default=2)
    parser.add_argument("--json-out", type=Path)
    parser.add_argument("--markdown-out", type=Path)
    args = parser.parse_args(argv)

    sources = [args.video, args.luminance_csv, args.luminance_json]
    if sum(1 for source in sources if source is not None) != 1:
        parser.error("exactly one of --video / --luminance-csv / --luminance-json")

    try:
        if args.luminance_csv is not None:
            if args.camera_fps is None:
                parser.error("--camera-fps is required with --luminance-csv")
            series = load_luminance_csv(args.luminance_csv, args.camera_fps)
            camera_fps = args.camera_fps
        elif args.luminance_json is not None:
            series = load_luminance_json(args.luminance_json, args.camera_fps)
            assert series.camera_fps is not None
            camera_fps = series.camera_fps
        else:
            if args.host_roi is None or args.device_roi is None:
                parser.error("--host-roi and --device-roi are required with --video")
            series = load_video_luminance(
                args.video,
                _parse_roi(args.host_roi),
                _parse_roi(args.device_roi),
                args.camera_fps,
            )
            assert series.camera_fps is not None
            camera_fps = series.camera_fps

        report = analyze(
            series,
            camera_fps=camera_fps,
            exposure_ms=args.exposure_ms,
            host_refresh_hz=args.host_refresh_hz,
            device_refresh_hz=args.device_refresh_hz,
            device_response_ms=args.device_response_ms,
            max_latency_ms=args.max_latency_ms,
            threshold=args.threshold,
            min_dwell_frames=args.min_dwell_frames,
        )
    except (OSError, ValueError, RuntimeError, json.JSONDecodeError) as error:
        print(f"optical analysis failed: {error}", file=sys.stderr)
        return 1

    markdown = render_markdown(report)
    print(markdown)
    if args.json_out is not None:
        args.json_out.write_text(
            json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
        )
    if args.markdown_out is not None:
        args.markdown_out.write_text(markdown + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
