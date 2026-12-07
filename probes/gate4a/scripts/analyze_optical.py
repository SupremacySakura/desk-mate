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
import hashlib
import json
import math
import shutil
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable, Optional, Sequence

SCHEMA = "deskmate.gate4a.optical.v1"
THRESHOLD_MS = 40.0
MIN_SAMPLES = 100
MIN_CAMERA_FPS = 240.0

# Physical plausibility windows. They exist so that a caller cannot shrink
# `epsilon` (and therefore manufacture a `PASS`) by feeding the analyzer a
# physically impossible capture setup such as `--exposure-ms 0` or
# `--host-refresh-hz 1000`.
MIN_REFRESH_HZ = 24.0
MAX_REFRESH_HZ = 500.0
MAX_LATENCY_MS_LIMIT = 1000.0

SOURCE_KIND_VIDEO = "video"
SOURCE_KIND_CSV = "luminance-csv"
SOURCE_KIND_JSON = "luminance-json"
SOURCE_KIND_NONE = "none"

EVIDENCE_REAL = "real-optical-capture"
EVIDENCE_SYNTHETIC = "synthetic-luminance-series"
EVIDENCE_UNAVAILABLE = "unavailable"

VERDICT_PASS = "PASS"
VERDICT_FAIL = "FAIL"
VERDICT_INCONCLUSIVE = "INCONCLUSIVE"
VERDICT_INSUFFICIENT = "INSUFFICIENT_SAMPLES"
VERDICT_NOT_EVALUATED = "NOT_EVALUATED"
# A pre-extracted luminance series can never close Gate 4A, so a would-be PASS
# is downgraded to this non-authoritative verdict instead of `PASS`.
VERDICT_NON_AUTHORITATIVE = "NON_AUTHORITATIVE_SYNTHETIC"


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

    The physical windows are enforced here rather than only in the CLI so that
    no caller -- library, CLI or test -- can shrink ``epsilon`` with an
    impossible setup. A real camera exposure is strictly positive and can never
    exceed one frame interval (``1000 / fps``); a display refresh rate outside
    ``[24, 500]`` Hz does not describe a panel.
    """
    if camera_fps <= 0:
        raise ValueError("camera_fps must be positive")
    if camera_fps < MIN_CAMERA_FPS:
        raise ValueError(
            f"ADR 0007 requires a {MIN_CAMERA_FPS:.0f} fps+ camera, got {camera_fps}"
        )
    for label, refresh_hz in (
        ("host_refresh_hz", host_refresh_hz),
        ("device_refresh_hz", device_refresh_hz),
    ):
        if not MIN_REFRESH_HZ <= refresh_hz <= MAX_REFRESH_HZ:
            raise ValueError(
                f"{label} must be within the physical "
                f"[{MIN_REFRESH_HZ:.0f}, {MAX_REFRESH_HZ:.0f}] Hz window, "
                f"got {refresh_hz}"
            )
    if exposure_ms <= 0:
        raise ValueError(
            "exposure_ms must be > 0: a real camera exposure cannot be zero, "
            "and charging 0 ms would understate epsilon"
        )
    max_exposure_ms = 1000.0 / camera_fps
    if exposure_ms > max_exposure_ms + 1e-9:
        raise ValueError(
            f"exposure_ms must not exceed one camera frame interval "
            f"({max_exposure_ms:.6f} ms at {camera_fps} fps), got {exposure_ms}"
        )
    if device_response_ms < 0:
        raise ValueError("device_response_ms must be non-negative")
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


@dataclass(frozen=True)
class PairingResult:
    """Paired latencies plus the counts that did **not** pair.

    ``unpaired_host_transitions`` / ``unpaired_device_transitions`` are reported
    because a silently dropped transition is exactly how a missed device edge
    turns into a wrong latency sample.
    """

    latencies_ms: list[float]
    unpaired_host_transitions: int
    unpaired_device_transitions: int

    @property
    def paired(self) -> int:
        return len(self.latencies_ms)


def pair_transitions(
    host: Sequence[Transition],
    device: Sequence[Transition],
    camera_fps: float,
    max_latency_ms: float,
) -> PairingResult:
    """Pair each host transition with the next same-polarity device transition.

    Pairing is strictly forward in time and same-polarity: a host white->black
    step must be matched with the device's white->black step, never with the
    opposite edge.

    A host transition may only claim a device transition that happens *before
    the next same-polarity host transition*. Without that bound a missed device
    edge lets host edge #1 borrow host edge #2's device response and silently
    report a latency that never happened.

    An unpaired host transition is dropped, which reduces N and can only move
    the verdict towards ``INSUFFICIENT_SAMPLES`` / ``INCONCLUSIVE`` -- never
    towards a false ``PASS``.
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

    ordered_host = sorted(host, key=lambda item: item.frame_index)
    # Upper bound per host transition: the next same-polarity host edge. A
    # device edge at or after it belongs to that later host transition.
    next_same_polarity: list[Optional[int]] = []
    for index in range(len(ordered_host)):
        limit: Optional[int] = None
        for follower in ordered_host[index + 1 :]:
            if follower.rising == ordered_host[index].rising:
                limit = follower.frame_index
                break
        next_same_polarity.append(limit)

    latencies: list[float] = []
    used: dict[bool, set[int]] = {True: set(), False: set()}
    for position, host_transition in enumerate(ordered_host):
        limit_frame = next_same_polarity[position]
        bucket = device_by_polarity[host_transition.rising]
        consumed = used[host_transition.rising]
        for candidate in bucket:
            if candidate.frame_index <= host_transition.frame_index:
                continue
            if candidate.frame_index in consumed:
                continue
            if limit_frame is not None and candidate.frame_index >= limit_frame:
                # Would borrow the next host transition's device response.
                break
            latency_ms = candidate.time_ms - host_transition.time_ms
            if latency_ms > max_latency_ms:
                break
            consumed.add(candidate.frame_index)
            latencies.append(latency_ms)
            break

    paired_device = len(used[True]) + len(used[False])
    return PairingResult(
        latencies_ms=latencies,
        unpaired_host_transitions=len(ordered_host) - len(latencies),
        unpaired_device_transitions=len(device) - paired_device,
    )


# ------------------------------------------------------------------- loading --


@dataclass
class LuminanceSeries:
    """Two ROI mean-luminance series plus how they were obtained.

    ``source_kind`` is the security-relevant field: only ``"video"`` may ever
    be reported as ``real-optical-capture``. A CSV / JSON series is a
    pre-extracted -- and therefore synthetic or unverified -- input.
    """

    host: list[float] = field(default_factory=list)
    device: list[float] = field(default_factory=list)
    source: str = ""
    camera_fps: Optional[float] = None
    source_kind: str = SOURCE_KIND_NONE
    video: Optional[dict] = None


def load_luminance_csv(path: Path, camera_fps: float) -> LuminanceSeries:
    """Load ``frame,host,device`` (or ``frame,host`` / ``host,device``) rows."""
    series = LuminanceSeries(
        source=str(path), camera_fps=camera_fps, source_kind=SOURCE_KIND_CSV
    )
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


def load_luminance_json(path: Path, camera_fps: Optional[float]) -> LuminanceSeries:
    """Load ``{"camera_fps": ..., "host": [...], "device": [...]}``."""
    payload = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(payload, dict):
        raise ValueError(f"{path}: JSON root must be an object")
    fps = payload.get("camera_fps", camera_fps)
    if fps is None:
        raise ValueError(f"{path}: camera_fps missing and not supplied on the CLI")
    series = LuminanceSeries(
        source=str(path), camera_fps=float(fps), source_kind=SOURCE_KIND_JSON
    )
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


def _probe_video_geometry(binary: str, path: Path) -> tuple[int, int, Optional[float]]:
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
    fps: Optional[float] = None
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


def _sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _roi_json(roi: tuple[int, int, int, int]) -> dict:
    x, y, width, height = roi
    return {"x": x, "y": y, "width": width, "height": height}


def load_video_luminance(
    path: Path,
    host_roi: tuple[int, int, int, int],
    device_roi: tuple[int, int, int, int],
    camera_fps: Optional[float],
    ffmpeg: Optional[str] = None,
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
    if fps < MIN_CAMERA_FPS:
        raise ValueError(
            f"{path}: ADR 0007 requires a {MIN_CAMERA_FPS:.0f} fps+ recording, "
            f"got {fps} fps"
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

    series = LuminanceSeries(
        source=str(path), camera_fps=fps, source_kind=SOURCE_KIND_VIDEO
    )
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
    series.video = {
        "path": str(path),
        "sha256": _sha256_file(path),
        "width": width,
        "height": height,
        "probed_camera_fps": probed_fps,
        "camera_fps": fps,
        "frame_count": len(series.host),
        "host_roi": _roi_json(host_roi),
        "device_roi": _roi_json(device_roi),
    }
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


SCHEDULE_SCHEMA = "deskmate.gate4a.optical-schedule.v1"


def cross_check_schedule(path: Path, host_transitions: Sequence[Transition],
                         camera_fps: float) -> dict:
    """Compare the detected host transitions with the exported target schedule.

    The schedule is produced by ``target/optical-target.html``. A large shortfall
    in the detected count usually means the ROI clipped the HUD or the camera
    dropped frames, and the report must say so instead of quietly reporting a
    smaller N.
    """
    payload = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(payload, dict):
        raise ValueError(f"{path}: schedule root must be an object")
    schema = payload.get("schema")
    if schema != SCHEDULE_SCHEMA:
        raise ValueError(
            f"{path}: schedule schema must be {SCHEDULE_SCHEMA!r}, got {schema!r}"
        )
    schedule = payload.get("schedule")
    if not isinstance(schedule, list) or not schedule:
        raise ValueError(f"{path}: schedule must be a non-empty list")

    intervals = []
    for index, entry in enumerate(schedule):
        if not isinstance(entry, dict):
            raise ValueError(f"{path}: schedule[{index}] must be an object")
        value = entry.get("intervalMs")
        if not isinstance(value, (int, float)) or isinstance(value, bool):
            raise ValueError(f"{path}: schedule[{index}].intervalMs must be a number")
        intervals.append(float(value))

    declared = payload.get("transitions")
    expected_count = int(declared) if isinstance(declared, int) else len(schedule)
    detected = len(host_transitions)

    detected_intervals = [
        later.time_ms - earlier.time_ms
        for earlier, later in zip(host_transitions, host_transitions[1:])
    ]
    camera_frame_ms = 1000.0 / camera_fps
    notes = []
    if detected < expected_count:
        notes.append(
            f"detected {detected} host transitions but the schedule declares "
            f"{expected_count}; check the ROI for HUD/text overlap or camera "
            "frame drops"
        )
    if detected > expected_count:
        notes.append(
            f"detected {detected} host transitions, more than the {expected_count} "
            "declared by the schedule; check the ROI for reflections or "
            "rolling-shutter double edges"
        )
    return {
        "path": str(path),
        "schema": schema,
        "seed": payload.get("seed"),
        "declared_transitions": expected_count,
        "schedule_entries": len(schedule),
        "detected_host_transitions": detected,
        "count_matches": detected == expected_count,
        "schedule_interval_ms": summarize(intervals).to_json()
        if intervals
        else None,
        "detected_interval_ms": summarize(detected_intervals).to_json()
        if detected_intervals
        else None,
        "camera_frame_ms": round(camera_frame_ms, 6),
        "notes": notes,
    }


def analyze(
    series: LuminanceSeries,
    camera_fps: float,
    exposure_ms: float,
    host_refresh_hz: float,
    device_refresh_hz: float,
    device_response_ms: float = 0.0,
    max_latency_ms: float = 250.0,
    threshold: Optional[float] = None,
    min_dwell_frames: int = 2,
    schedule_path: Optional[Path] = None,
) -> dict:
    """Full optical analysis: transitions -> pairing -> percentiles -> verdict."""
    if not 0.0 < max_latency_ms <= MAX_LATENCY_MS_LIMIT:
        raise ValueError(
            f"max_latency_ms must satisfy 0 < value <= {MAX_LATENCY_MS_LIMIT} ms "
            f"(a wider window would let a transition pair across an unrelated "
            f"frame), got {max_latency_ms}"
        )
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
    pairing = pair_transitions(
        host_transitions, device_transitions, camera_fps, max_latency_ms
    )
    distribution = summarize(pairing.latencies_ms)
    error_bound = compute_error_bound(
        camera_fps=camera_fps,
        exposure_ms=exposure_ms,
        host_refresh_hz=host_refresh_hz,
        device_refresh_hz=device_refresh_hz,
        device_response_ms=device_response_ms,
    )
    threshold_mode = "explicit" if threshold is not None else "auto"
    threshold_value = float(threshold) if threshold is not None else None
    verdict = evaluate_verdict(
        latency_p95_ms=distribution.p95_ms,
        epsilon_ms=error_bound.total_ms,
        sample_count=distribution.count,
    )

    source_kind = series.source_kind or SOURCE_KIND_NONE
    real_capture = source_kind == SOURCE_KIND_VIDEO
    evidence_class = EVIDENCE_REAL if real_capture else EVIDENCE_SYNTHETIC
    # A pre-extracted luminance series can never close Gate 4A: it has no
    # camera provenance, no frame geometry and no checksum. Never emit `PASS`.
    gate_4a_qualifies = real_capture
    if not gate_4a_qualifies and verdict == VERDICT_PASS:
        verdict = VERDICT_NON_AUTHORITATIVE

    schedule_check = (
        cross_check_schedule(schedule_path, host_transitions, camera_fps)
        if schedule_path is not None
        else None
    )

    return {
        "schema": SCHEMA,
        "source_kind": source_kind,
        "evidence_class": evidence_class,
        "gate_4a_qualifies": gate_4a_qualifies,
        "source": series.source,
        "video": series.video,
        "camera_fps": camera_fps,
        "frame_count": len(series.host),
        "capture_duration_ms": round(len(series.host) * 1000.0 / camera_fps, 3),
        "host_transitions": len(host_transitions),
        "device_transitions": len(device_transitions),
        "unpaired_host_transitions": pairing.unpaired_host_transitions,
        "unpaired_device_transitions": pairing.unpaired_device_transitions,
        "paired_samples": distribution.count,
        "min_required_samples": MIN_SAMPLES,
        "latency": distribution.to_json(),
        "error_bound": error_bound.to_json(),
        "epsilon_inputs": {
            "camera_fps": camera_fps,
            "exposure_ms": exposure_ms,
            "host_refresh_hz": host_refresh_hz,
            "device_refresh_hz": device_refresh_hz,
            "device_response_ms": device_response_ms,
        },
        "max_latency_ms": max_latency_ms,
        "min_dwell_frames": min_dwell_frames,
        "threshold_mode": threshold_mode,
        "threshold_value": threshold_value,
        "threshold_ms": THRESHOLD_MS,
        "schedule_check": schedule_check,
        "verdict": verdict,
        "verdict_rule": (
            "N<100 -> INSUFFICIENT_SAMPLES; L_p95+epsilon<=40ms -> PASS; "
            "L_p95-epsilon>40ms -> FAIL; otherwise INCONCLUSIVE; a non-video "
            "source never yields an authoritative PASS"
        ),
    }


def render_markdown(report: dict) -> str:
    latency = report["latency"]
    bound = report["error_bound"]
    lines = [
        "# Gate 4A optical latency report",
        "",
        f"- Source: `{report['source']}`",
        f"- Source kind: `{report['source_kind']}`",
        f"- Evidence class: `{report['evidence_class']}`",
        f"- Gate 4A qualifies: `{report['gate_4a_qualifies']}`",
        f"- Camera frame rate: `{report['camera_fps']} fps`",
        f"- Frames analysed: `{report['frame_count']}` "
        f"(`{report['capture_duration_ms']} ms`)",
        f"- Host transitions: `{report['host_transitions']}`",
        f"- Device transitions: `{report['device_transitions']}`",
        f"- Unpaired host transitions: `{report['unpaired_host_transitions']}`",
        f"- Unpaired device transitions: `{report['unpaired_device_transitions']}`",
        f"- Paired samples N: `{report['paired_samples']}` "
        f"(required `>= {report['min_required_samples']}`)",
        f"- Pairing window: `{report['max_latency_ms']} ms`",
        f"- threshold_mode: `{report['threshold_mode']}`",
        f"- threshold_value: `{report['threshold_value']}`",
        f"- min_dwell_frames: `{report['min_dwell_frames']}`",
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
    ]
    video = report.get("video")
    if video:
        lines += [
            "## Camera recording provenance",
            "",
            f"- Path: `{video['path']}`",
            f"- SHA-256: `{video['sha256']}`",
            f"- Frame geometry: `{video['width']}x{video['height']}`",
            f"- Probed camera fps: `{video['probed_camera_fps']}`",
            f"- Frames decoded: `{video['frame_count']}`",
            f"- Host ROI: `{video['host_roi']}`",
            f"- Device ROI: `{video['device_roi']}`",
            "",
        ]
    schedule = report.get("schedule_check")
    if schedule:
        lines += [
            "## Target schedule cross-check",
            "",
            f"- Schedule: `{schedule['path']}` (seed `{schedule['seed']}`)",
            f"- Declared transitions: `{schedule['declared_transitions']}`",
            f"- Detected host transitions: `{schedule['detected_host_transitions']}`",
            f"- Count matches: `{schedule['count_matches']}`",
        ]
        for note in schedule["notes"]:
            lines.append(f"- Note: {note}")
        lines.append("")
    lines += [
        "## Verdict",
        "",
        f"- Threshold: `{report['threshold_ms']} ms`",
        f"- Rule: {report['verdict_rule']}",
        f"- **Verdict: `{report['verdict']}`**",
        "",
    ]
    if not report["gate_4a_qualifies"]:
        lines += [
            "> This report came from a pre-extracted luminance series, not a "
            "camera recording. It is a synthetic / unverified trial run and "
            "cannot produce an authoritative Gate 4A `PASS`.",
            "",
        ]
    return "\n".join(lines)


def build_not_evaluated(reason: str) -> dict:
    return {
        "schema": SCHEMA,
        "source_kind": SOURCE_KIND_NONE,
        "evidence_class": "not-evaluated",
        "gate_4a_qualifies": False,
        "source": "",
        "video": None,
        "verdict": VERDICT_NOT_EVALUATED,
        "reason": reason,
        "paired_samples": 0,
        "min_required_samples": MIN_SAMPLES,
        "threshold_mode": "auto",
        "threshold_value": None,
        "threshold_ms": THRESHOLD_MS,
    }


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--video", type=Path, help="240 fps+ camera recording")
    parser.add_argument("--luminance-csv", type=Path)
    parser.add_argument("--luminance-json", type=Path)
    parser.add_argument(
        "--schedule-json",
        type=Path,
        help="schedule exported by target/optical-target.html for cross-checking",
    )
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
            schedule_path=args.schedule_json,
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
