#!/usr/bin/env python3
"""Validate DeskMate Gate 4A records without inventing hardware evidence.

The validator enforces the ADR 0007 evidence discipline:

* a software baseline record may only claim ``real-local-software-measurement``
  and must keep the optical capture ``PENDING_HARDWARE_CAPTURE`` and the soak
  ``NOT_EVALUATED`` unless a real run produced them;
* an optical record must use the 3-state verdict vocabulary
  (``PASS`` / ``FAIL`` / ``INCONCLUSIVE`` / ``INSUFFICIENT_SAMPLES`` /
  ``NOT_EVALUATED``) and may only claim ``PASS`` with ``N >= 100`` and
  ``L_p95 + epsilon <= 40.0 ms``;
* a soak record may only claim ``EVALUATED`` when it covers the requested
  duration.

It never rewrites a record: it only reports.
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

SOFTWARE_SCHEMA = "deskmate.gate4a.records.v1"
OPTICAL_SCHEMA = "deskmate.gate4a.optical.v1"
SOAK_SCHEMA = "deskmate.gate4a.soak.v1"

ALLOWED_VERDICTS = {
    "PASS",
    "FAIL",
    "INCONCLUSIVE",
    "INSUFFICIENT_SAMPLES",
    "NOT_EVALUATED",
    # A pre-extracted luminance series may never close Gate 4A, so the analyzer
    # downgrades a would-be PASS to this non-authoritative verdict.
    "NON_AUTHORITATIVE_SYNTHETIC",
}
ALLOWED_EVIDENCE_CLASSES = {
    "real-local-software-measurement",
    "real-optical-capture",
    "real-local-software-and-pending-hardware",
    "synthetic-luminance-series",
    "not-evaluated",
}
MIN_SAMPLES = 100
THRESHOLD_MS = 40.0
MIN_CAMERA_FPS = 240.0
MIN_REFRESH_HZ = 24.0
MAX_REFRESH_HZ = 500.0
MAX_LATENCY_MS_LIMIT = 1000.0

SOURCE_KIND_VIDEO = "video"
SYNTHETIC_SOURCE_KINDS = {"luminance-csv", "luminance-json"}
EVIDENCE_REAL = "real-optical-capture"
EVIDENCE_SYNTHETIC = "synthetic-luminance-series"


def require(condition: bool, message: str) -> None:
    if not condition:
        raise ValueError(message)


def require_number(value: object, where: str) -> float:
    require(
        isinstance(value, (int, float)) and not isinstance(value, bool),
        f"{where}: expected a number, got {value!r}",
    )
    return float(value)


def validate_distribution(value: object, where: str) -> None:
    require(isinstance(value, dict), f"{where}: must be an object")
    samples = value.get("samples")
    require(
        isinstance(samples, int) and not isinstance(samples, bool) and samples >= 0,
        f"{where}: samples must be a non-negative integer",
    )
    for key in ("p50_ms", "p95_ms", "p99_ms", "min_ms", "max_ms", "mean_ms"):
        require_number(value.get(key), f"{where}.{key}")


def validate_software_baseline(record: dict, path: Path) -> None:
    where = str(path)
    require(
        record.get("evidence_class") in ALLOWED_EVIDENCE_CLASSES,
        f"{where}: evidence_class must be one of {sorted(ALLOWED_EVIDENCE_CLASSES)}",
    )
    scope = record.get("measurement_scope")
    require(isinstance(scope, dict), f"{where}: measurement_scope is required")
    measured = scope.get("measured")
    not_measured = scope.get("not_measured")
    require(
        isinstance(measured, list) and measured,
        f"{where}: measurement_scope.measured must be a non-empty list",
    )
    require(
        isinstance(not_measured, list) and not_measured,
        f"{where}: measurement_scope.not_measured must be a non-empty list",
    )
    require(
        any("optical" in str(item).lower() for item in not_measured)
        or record.get("optical_capture", {}).get("state") == "PENDING_HARDWARE_CAPTURE",
        f"{where}: an optical capture must stay unmeasured or PENDING_HARDWARE_CAPTURE",
    )

    policy = record.get("fragment_policy")
    require(isinstance(policy, dict), f"{where}: fragment_policy is required")
    fragment_payload = require_number(
        policy.get("video_fragment_payload_bytes"),
        f"{where}: fragment_policy.video_fragment_payload_bytes",
    )
    require(
        fragment_payload == 12 * 1024,
        f"{where}: the product pins the video fragment payload to 12 KiB",
    )
    max_fragments = require_number(
        policy.get("max_fragments_per_frame"),
        f"{where}: fragment_policy.max_fragments_per_frame",
    )
    require(max_fragments == 64, f"{where}: max_fragments_per_frame must be 64")

    profiles = record.get("pipeline_profiles")
    require(
        isinstance(profiles, list) and profiles,
        f"{where}: pipeline_profiles must be a non-empty list",
    )
    names = set()
    for index, profile in enumerate(profiles):
        profile_where = f"{where}: pipeline_profiles[{index}]"
        require(isinstance(profile, dict), f"{profile_where}: must be an object")
        name = profile.get("name")
        require(isinstance(name, str) and name, f"{profile_where}: name is required")
        require(name not in names, f"{profile_where}: duplicate profile {name!r}")
        names.add(name)
        require_number(profile.get("refresh_hz"), f"{profile_where}.refresh_hz")
        frames = profile.get("frames")
        require(
            isinstance(frames, int) and not isinstance(frames, bool) and frames > 0,
            f"{profile_where}: frames must be a positive integer",
        )
        payload_bytes = require_number(
            profile.get("payload_bytes"), f"{profile_where}.payload_bytes"
        )
        fragments = require_number(
            profile.get("fragments_per_frame"), f"{profile_where}.fragments_per_frame"
        )
        require(
            1 <= fragments <= max_fragments,
            f"{profile_where}: fragments_per_frame {fragments} exceeds the wire budget",
        )
        require(
            payload_bytes > 0,
            f"{profile_where}: payload_bytes must be positive",
        )
        require(
            isinstance(profile.get("payload_verified"), bool),
            f"{profile_where}: payload_verified must be a boolean",
        )
        encoded = profile.get("frames_encoded")
        require(
            isinstance(encoded, int) and not isinstance(encoded, bool)
            and 0 < encoded <= frames,
            f"{profile_where}: frames_encoded must be within 1..frames "
            f"(the per-frame fragment average is divided by the attempted "
            f"frame count, not the delivered count)",
        )
        for key in ("encode", "schedule", "end_to_end"):
            validate_distribution(profile.get(key), f"{profile_where}.{key}")

    for required_name in (
        "60hz-p-frame-40kib",
        "90hz-p-frame-40kib",
        "120hz-p-frame-40kib",
        "60hz-idr-vbv-cap-600kib",
        "90hz-idr-vbv-cap-600kib",
        "120hz-idr-vbv-cap-600kib",
    ):
        require(
            required_name in names,
            f"{where}: required 60/90/120 Hz profile {required_name!r} is missing",
        )

    session_profiles = record.get("session_profiles")
    require(
        isinstance(session_profiles, list) and session_profiles,
        f"{where}: session_profiles must be a non-empty list",
    )
    session_names = set()
    for index, profile in enumerate(session_profiles):
        profile_where = f"{where}: session_profiles[{index}]"
        require(isinstance(profile, dict), f"{profile_where}: must be an object")
        name = profile.get("name")
        require(isinstance(name, str) and name, f"{profile_where}: name is required")
        require(
            name not in session_names,
            f"{profile_where}: duplicate session profile {name!r}",
        )
        session_names.add(name)
        require_number(profile.get("refresh_hz"), f"{profile_where}.refresh_hz")
        frames = profile.get("frames")
        require(
            isinstance(frames, int) and not isinstance(frames, bool) and frames > 0,
            f"{profile_where}: frames must be a positive integer",
        )
        delivered = profile.get("frames_delivered")
        require(
            isinstance(delivered, int) and not isinstance(delivered, bool)
            and 0 <= delivered <= frames,
            f"{profile_where}: frames_delivered must be within 0..frames",
        )
        fragments = require_number(
            profile.get("fragments_per_frame"), f"{profile_where}.fragments_per_frame"
        )
        require(
            1 <= fragments <= max_fragments,
            f"{profile_where}: fragments_per_frame {fragments} exceeds the wire budget",
        )
        negotiated = profile.get("negotiated_profile")
        require(
            isinstance(negotiated, str) and negotiated,
            f"{profile_where}: negotiated_profile is required",
        )
        require(
            isinstance(profile.get("payload_verified"), bool),
            f"{profile_where}: payload_verified must be a boolean",
        )
        for key in ("send", "deliver", "end_to_end"):
            validate_distribution(profile.get(key), f"{profile_where}.{key}")

    for required_name in (
        "60hz-session-p-frame-40kib",
        "90hz-session-p-frame-40kib",
        "120hz-session-p-frame-40kib",
        "60hz-session-idr-vbv-cap-600kib",
        "90hz-session-idr-vbv-cap-600kib",
        "120hz-session-idr-vbv-cap-600kib",
    ):
        require(
            required_name in session_names,
            f"{where}: required session profile {required_name!r} is missing",
        )

    exchanges = record.get("session_clock_exchanges")
    require(
        isinstance(exchanges, list) and exchanges,
        f"{where}: session_clock_exchanges must be a non-empty list",
    )
    directions = set()
    for index, exchange in enumerate(exchanges):
        exchange_where = f"{where}: session_clock_exchanges[{index}]"
        require(isinstance(exchange, dict), f"{exchange_where}: must be an object")
        direction = exchange.get("direction")
        require(
            isinstance(direction, str) and direction,
            f"{exchange_where}: direction is required",
        )
        directions.add(direction)
        require(
            exchange.get("observed") is True,
            f"{exchange_where}: the session 0x05 exchange must produce an estimate",
        )
        rtt_ns = require_number(exchange.get("rtt_ns"), f"{exchange_where}.rtt_ns")
        bound_ns = require_number(
            exchange.get("error_bound_ns"), f"{exchange_where}.error_bound_ns"
        )
        require(
            abs(bound_ns * 2.0 - rtt_ns) <= 1.0,
            f"{exchange_where}: error_bound_ns must be RTT/2 "
            f"(got bound={bound_ns}, rtt={rtt_ns})",
        )
        require_number(exchange.get("offset_ns"), f"{exchange_where}.offset_ns")
        require_number(exchange.get("drift_ppb"), f"{exchange_where}.drift_ppb")
        samples = exchange.get("samples")
        require(
            isinstance(samples, int) and not isinstance(samples, bool) and samples > 0,
            f"{exchange_where}: samples must be a positive integer",
        )
    for required_direction in ("host-initiated", "device-initiated"):
        require(
            required_direction in directions,
            f"{where}: the 0x05 exchange must be exercised in both directions "
            f"(missing {required_direction!r})",
        )

    scenarios = record.get("clock_sync_scenarios")
    require(
        isinstance(scenarios, list) and scenarios,
        f"{where}: clock_sync_scenarios must be a non-empty list",
    )
    for index, scenario in enumerate(scenarios):
        scenario_where = f"{where}: clock_sync_scenarios[{index}]"
        require(isinstance(scenario, dict), f"{scenario_where}: must be an object")
        require(
            isinstance(scenario.get("name"), str) and scenario["name"],
            f"{scenario_where}: name is required",
        )
        samples = scenario.get("samples")
        require(
            isinstance(samples, int) and not isinstance(samples, bool) and samples > 0,
            f"{scenario_where}: samples must be a positive integer",
        )
        bound = require_number(
            scenario.get("reported_error_bound_ms"),
            f"{scenario_where}.reported_error_bound_ms",
        )
        rtt = require_number(
            scenario.get("reported_rtt_ms"), f"{scenario_where}.reported_rtt_ms"
        )
        require(
            abs(bound - rtt / 2.0) < 1e-3,
            f"{scenario_where}: the 0x05 error bound must be RTT/2 "
            f"(got bound={bound}, rtt={rtt})",
        )
        error = require_number(
            scenario.get("absolute_offset_error_p95_ms"),
            f"{scenario_where}.absolute_offset_error_p95_ms",
        )
        covers = scenario.get("bound_covers_error")
        require(
            isinstance(covers, bool),
            f"{scenario_where}: bound_covers_error must be a boolean",
        )
        if covers:
            require(
                bound + 1e-6 >= error,
                f"{scenario_where}: bound_covers_error is true but bound {bound} "
                f"< observed error {error}",
            )

    optical = record.get("optical_capture")
    require(isinstance(optical, dict), f"{where}: optical_capture is required")
    require(
        optical.get("state") in {"PENDING_HARDWARE_CAPTURE", "NOT_EVALUATED"},
        f"{where}: a software baseline must not claim a hardware optical capture",
    )
    require(
        bool(optical.get("reason")),
        f"{where}: optical_capture needs a reason",
    )

    soak = record.get("soak")
    require(isinstance(soak, dict), f"{where}: soak is required")
    require(
        soak.get("state") in {"NOT_EVALUATED", "PENDING_HARDWARE_CAPTURE"},
        f"{where}: a software baseline must not claim a device soak",
    )
    require(bool(soak.get("reason")), f"{where}: soak needs a reason")

    conclusion = record.get("gate_4a_conclusion")
    require(
        conclusion in {"not_evaluated", "NOT_EVALUATED"},
        f"{where}: gate_4a_conclusion must stay not_evaluated without hardware runs",
    )


def _validate_roi(value: object, where: str, width: float, height: float) -> None:
    require(isinstance(value, dict), f"{where}: must be an object")
    x = require_number(value.get("x"), f"{where}.x")
    y = require_number(value.get("y"), f"{where}.y")
    roi_width = require_number(value.get("width"), f"{where}.width")
    roi_height = require_number(value.get("height"), f"{where}.height")
    require(
        x >= 0 and y >= 0 and roi_width > 0 and roi_height > 0,
        f"{where}: ROI must be a positive rectangle inside the frame",
    )
    require(
        x + roi_width <= width and y + roi_height <= height,
        f"{where}: ROI {x},{y},{roi_width},{roi_height} does not fit inside "
        f"the {width}x{height} frame",
    )


def _validate_video_provenance(record: dict, where: str) -> None:
    """A `real-optical-capture` claim must carry real camera provenance.

    Without this, a pre-extracted luminance series could be relabelled as a
    camera recording and pass validation with no footage behind it.
    """
    video = record.get("video")
    require(
        isinstance(video, dict),
        f"{where}: a real-optical-capture record needs a `video` provenance "
        f"object (path / sha256 / geometry / frame_count / ROI)",
    )
    path = video.get("path")
    require(
        isinstance(path, str) and path,
        f"{where}: video.path is required",
    )
    sha256 = video.get("sha256")
    require(
        isinstance(sha256, str) and len(sha256) == 64,
        f"{where}: video.sha256 must be a 64-character hex digest",
    )
    try:
        int(sha256, 16)
    except ValueError as error:
        raise ValueError(f"{where}: video.sha256 must be hex") from error
    width = require_number(video.get("width"), f"{where}.video.width")
    height = require_number(video.get("height"), f"{where}.video.height")
    require(
        width > 0 and height > 0,
        f"{where}: video.width/height must be positive",
    )
    frame_count = video.get("frame_count")
    require(
        isinstance(frame_count, int) and not isinstance(frame_count, bool)
        and frame_count > 0,
        f"{where}: video.frame_count must be a positive integer",
    )
    require(
        frame_count == record.get("frame_count"),
        f"{where}: video.frame_count must match the analysed frame_count",
    )
    probed_fps = require_number(
        video.get("probed_camera_fps"), f"{where}.video.probed_camera_fps"
    )
    require(
        probed_fps >= MIN_CAMERA_FPS,
        f"{where}: the probed camera frame rate must be >= {MIN_CAMERA_FPS} fps, "
        f"got {probed_fps}",
    )
    _validate_roi(video.get("host_roi"), f"{where}.video.host_roi", width, height)
    _validate_roi(
        video.get("device_roi"), f"{where}.video.device_roi", width, height
    )


def _validate_epsilon_inputs(record: dict, where: str) -> None:
    """Reject physically impossible epsilon inputs that would shrink epsilon."""
    inputs = record.get("epsilon_inputs")
    require(
        isinstance(inputs, dict),
        f"{where}: epsilon_inputs is required so the epsilon terms can be "
        f"re-derived from the declared physical setup",
    )
    camera_fps = require_number(inputs.get("camera_fps"), f"{where}.epsilon_inputs.camera_fps")
    require(
        abs(camera_fps - require_number(record.get("camera_fps"), f"{where}.camera_fps"))
        < 1e-6,
        f"{where}: epsilon_inputs.camera_fps must match camera_fps",
    )
    exposure_ms = require_number(
        inputs.get("exposure_ms"), f"{where}.epsilon_inputs.exposure_ms"
    )
    require(
        exposure_ms > 0,
        f"{where}: exposure_ms must be > 0 (a real camera exposure cannot be "
        f"zero), got {exposure_ms}",
    )
    require(
        exposure_ms <= 1000.0 / camera_fps + 1e-6,
        f"{where}: exposure_ms must not exceed one camera frame interval "
        f"({1000.0 / camera_fps:.6f} ms), got {exposure_ms}",
    )
    for key in ("host_refresh_hz", "device_refresh_hz"):
        refresh_hz = require_number(inputs.get(key), f"{where}.epsilon_inputs.{key}")
        require(
            MIN_REFRESH_HZ <= refresh_hz <= MAX_REFRESH_HZ,
            f"{where}: {key} must be within [{MIN_REFRESH_HZ}, {MAX_REFRESH_HZ}] Hz, "
            f"got {refresh_hz}",
        )
    require_number(
        inputs.get("device_response_ms"), f"{where}.epsilon_inputs.device_response_ms"
    )
    max_latency_ms = require_number(
        record.get("max_latency_ms"), f"{where}.max_latency_ms"
    )
    require(
        0.0 < max_latency_ms <= MAX_LATENCY_MS_LIMIT,
        f"{where}: max_latency_ms must satisfy 0 < value <= "
        f"{MAX_LATENCY_MS_LIMIT} ms, got {max_latency_ms}",
    )
    threshold_mode = record.get("threshold_mode")
    require(
        threshold_mode in {"auto", "explicit"},
        f"{where}: threshold_mode must be 'auto' or 'explicit', got "
        f"{threshold_mode!r}",
    )
    threshold_value = record.get("threshold_value")
    if threshold_mode == "explicit":
        require_number(threshold_value, f"{where}.threshold_value")
    else:
        require(
            threshold_value is None,
            f"{where}: threshold_value must be null when threshold_mode is 'auto'",
        )


def validate_optical(record: dict, path: Path) -> None:
    where = str(path)
    verdict = record.get("verdict")
    require(
        verdict in ALLOWED_VERDICTS,
        f"{where}: verdict must be one of {sorted(ALLOWED_VERDICTS)}, got {verdict!r}",
    )
    if verdict == "NOT_EVALUATED":
        require(
            bool(record.get("reason")),
            f"{where}: NOT_EVALUATED needs a reason",
        )
        require(
            record.get("paired_samples") in (0, None),
            f"{where}: NOT_EVALUATED cannot carry paired samples",
        )
        return

    source_kind = record.get("source_kind")
    evidence_class = record.get("evidence_class")
    require(
        source_kind
        in {SOURCE_KIND_VIDEO, "luminance-csv", "luminance-json", "none"},
        f"{where}: source_kind must be one of "
        f"['video', 'luminance-csv', 'luminance-json', 'none'], got {source_kind!r}",
    )
    require(
        evidence_class in {EVIDENCE_REAL, EVIDENCE_SYNTHETIC},
        f"{where}: an evaluated optical record must declare evidence_class "
        f"{EVIDENCE_REAL!r} or {EVIDENCE_SYNTHETIC!r}, got {evidence_class!r}",
    )

    real_capture = evidence_class == EVIDENCE_REAL
    if real_capture:
        require(
            source_kind == SOURCE_KIND_VIDEO,
            f"{where}: only a real camera recording (source_kind 'video') may "
            f"claim {EVIDENCE_REAL!r}, got {source_kind!r}",
        )
        _validate_video_provenance(record, where)
    else:
        require(
            source_kind in SYNTHETIC_SOURCE_KINDS,
            f"{where}: {EVIDENCE_SYNTHETIC!r} requires source_kind in "
            f"{sorted(SYNTHETIC_SOURCE_KINDS)}, got {source_kind!r}",
        )
        require(
            record.get("gate_4a_qualifies") is False,
            f"{where}: a synthetic luminance series must set "
            f"gate_4a_qualifies = false",
        )
        require(
            verdict != "PASS",
            f"{where}: a {EVIDENCE_SYNTHETIC!r} record must never claim an "
            f"authoritative Gate 4A PASS",
        )

    if verdict == "PASS":
        require(
            real_capture,
            f"{where}: an authoritative PASS requires evidence_class "
            f"{EVIDENCE_REAL!r} backed by a real camera recording",
        )

    _validate_epsilon_inputs(record, where)

    require(bool(record.get("source")), f"{where}: source is required")
    camera_fps = require_number(record.get("camera_fps"), f"{where}.camera_fps")
    require(
        camera_fps >= 240.0,
        f"{where}: ADR 0007 requires a 240 fps+ camera, got {camera_fps}",
    )
    require(
        record.get("min_required_samples") == MIN_SAMPLES,
        f"{where}: min_required_samples must be {MIN_SAMPLES}",
    )
    require(
        require_number(record.get("threshold_ms"), f"{where}.threshold_ms")
        == THRESHOLD_MS,
        f"{where}: threshold_ms must be {THRESHOLD_MS}",
    )

    samples = record.get("paired_samples")
    require(
        isinstance(samples, int) and not isinstance(samples, bool),
        f"{where}: paired_samples must be an integer",
    )
    latency = record.get("latency")
    validate_distribution(latency, f"{where}.latency")
    require(
        latency["samples"] == samples,
        f"{where}: latency.samples must match paired_samples",
    )
    bound = record.get("error_bound")
    require(isinstance(bound, dict), f"{where}: error_bound is required")
    epsilon = require_number(bound.get("epsilon_ms"), f"{where}.error_bound.epsilon_ms")
    terms = [
        require_number(bound.get(key), f"{where}.error_bound.{key}")
        for key in (
            "camera_frame_quantization_ms",
            "exposure_and_rolling_shutter_ms",
            "host_display_refresh_ms",
            "device_display_response_ms",
            "subframe_uncertainty_ms",
        )
    ]
    require(
        abs(sum(terms) - epsilon) < 1e-3,
        f"{where}: epsilon_ms must be the sum of the declared terms",
    )
    require(
        abs(terms[0] - 1000.0 / camera_fps) < 1e-3,
        f"{where}: camera_frame_quantization_ms must be 1000/camera_fps",
    )
    require(
        epsilon > 1000.0 / camera_fps,
        f"{where}: ADR 0007 forbids using the camera frame interval alone as epsilon",
    )

    p95 = float(latency["p95_ms"])
    if verdict == "INSUFFICIENT_SAMPLES":
        require(
            samples < MIN_SAMPLES,
            f"{where}: INSUFFICIENT_SAMPLES requires N < {MIN_SAMPLES}",
        )
    elif verdict == "NON_AUTHORITATIVE_SYNTHETIC":
        # A synthetic series keeps the raw 3-state outcome in the numbers, but
        # it can never be an authoritative Gate 4A verdict.
        require(
            samples >= MIN_SAMPLES and p95 + epsilon <= THRESHOLD_MS,
            f"{where}: NON_AUTHORITATIVE_SYNTHETIC only downgrades a record "
            f"that would otherwise have been PASS",
        )
    elif verdict == "PASS":
        require(samples >= MIN_SAMPLES, f"{where}: PASS requires N >= {MIN_SAMPLES}")
        require(
            p95 + epsilon <= THRESHOLD_MS,
            f"{where}: PASS requires L_p95 + epsilon <= {THRESHOLD_MS} ms",
        )
    elif verdict == "FAIL":
        require(samples >= MIN_SAMPLES, f"{where}: FAIL requires N >= {MIN_SAMPLES}")
        require(
            p95 - epsilon > THRESHOLD_MS,
            f"{where}: FAIL requires L_p95 - epsilon > {THRESHOLD_MS} ms",
        )
    else:  # INCONCLUSIVE
        require(
            samples >= MIN_SAMPLES,
            f"{where}: INCONCLUSIVE requires N >= {MIN_SAMPLES}",
        )
        require(
            p95 + epsilon > THRESHOLD_MS and p95 - epsilon <= THRESHOLD_MS,
            f"{where}: INCONCLUSIVE requires the threshold to sit inside [L-eps, L+eps]",
        )


def validate_soak(record: dict, path: Path) -> None:
    where = str(path)
    state = record.get("state")
    require(
        state in {"EVALUATED", "NOT_EVALUATED"},
        f"{where}: state must be EVALUATED or NOT_EVALUATED, got {state!r}",
    )
    if state == "NOT_EVALUATED":
        return
    require(
        record.get("duration_satisfied") is True,
        f"{where}: an EVALUATED soak must satisfy the requested duration",
    )
    metrics = record.get("metrics")
    require(isinstance(metrics, dict) and metrics, f"{where}: metrics is required")
    for name, metric in metrics.items():
        require(isinstance(metric, dict), f"{where}: metrics.{name} must be an object")
        samples = metric.get("samples")
        require(
            isinstance(samples, int) and not isinstance(samples, bool) and samples >= 0,
            f"{where}: metrics.{name}.samples must be a non-negative integer",
        )
    require(
        isinstance(record.get("fps_stability"), dict),
        f"{where}: fps_stability is required",
    )
    require(isinstance(record.get("drop_rate"), dict), f"{where}: drop_rate is required")
    require(
        isinstance(record.get("memory_trend"), dict),
        f"{where}: memory_trend is required",
    )


def validate_file(path: Path) -> None:
    record = json.loads(path.read_text(encoding="utf-8"))
    require(isinstance(record, dict), f"{path}: record must be a JSON object")
    schema = record.get("schema")
    require(
        schema in {SOFTWARE_SCHEMA, OPTICAL_SCHEMA, SOAK_SCHEMA},
        f"{path}: unknown schema {schema!r}",
    )
    if schema == SOFTWARE_SCHEMA:
        require(
            record.get("record_kind") == "local-software-baseline",
            f"{path}: record_kind must be local-software-baseline",
        )
        validate_software_baseline(record, path)
    elif schema == OPTICAL_SCHEMA:
        validate_optical(record, path)
    else:
        validate_soak(record, path)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("records", nargs="?", default="records")
    args = parser.parse_args(argv)
    root = Path(args.records)
    files = sorted(root.glob("*.json")) if root.is_dir() else [root]
    require(bool(files), f"{root}: no JSON records found")
    for path in files:
        validate_file(path)
        print(f"{path}: PASS")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, json.JSONDecodeError, ValueError) as error:
        print(f"record validation failed: {error}", file=sys.stderr)
        sys.exit(1)
