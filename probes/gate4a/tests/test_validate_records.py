#!/usr/bin/env python3
"""Unit tests for the Gate 4A record schema validator."""

import copy
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Optional

PROBE_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PROBE_ROOT / "scripts"))

import validate_records as validator  # noqa: E402


def distribution(samples: int = 360, p95: float = 0.2) -> dict:
    return {
        "samples": samples,
        "p50_ms": p95 / 2,
        "p95_ms": p95,
        "p99_ms": p95 * 1.5,
        "min_ms": p95 / 4,
        "max_ms": p95 * 2,
        "mean_ms": p95 / 2,
    }


def profile(name: str, refresh_hz: float, payload_bytes: int, fragments: int) -> dict:
    return {
        "name": name,
        "refresh_hz": refresh_hz,
        "frames": 360,
        "payload_bytes": payload_bytes,
        "wire_bytes_per_frame": payload_bytes + fragments * 32,
        "fragments_per_frame": fragments,
        "frames_encoded": 360,
        "frame_budget_ms": 1000.0 / refresh_hz,
        "dropped_frames": 0,
        "payload_verified": True,
        "p95_within_frame_budget": True,
        "throughput_mbps": 30000.0,
        "frames_per_second": 9000.0,
        "encode": distribution(),
        "schedule": distribution(),
        "end_to_end": distribution(),
    }


def session_profile(name: str, refresh_hz: float, payload_bytes: int,
                    fragments: int) -> dict:
    return {
        "name": name,
        "refresh_hz": refresh_hz,
        "frames": 360,
        "frames_delivered": 360,
        "payload_bytes": payload_bytes,
        "fragments_per_frame": fragments,
        "frame_budget_ms": 1000.0 / refresh_hz,
        "negotiated_profile": f"h264 1920x1200@{int(refresh_hz)}",
        "payload_verified": True,
        "p95_within_frame_budget": True,
        "throughput_mbps": 30000.0,
        "frames_per_second": 9000.0,
        "send": distribution(),
        "deliver": distribution(),
        "end_to_end": distribution(),
    }


def software_record() -> dict:
    return {
        "schema": validator.SOFTWARE_SCHEMA,
        "record_kind": "local-software-baseline",
        "evidence_class": "real-local-software-measurement",
        "generated_by": "probes/gate4a/bench/gate4a_bench",
        "host": "Darwin 27.3.0 arm64",
        "measurement_scope": {
            "measured": ["core protocol video fragmentation at 12 KiB"],
            "not_measured": [
                "USB AOA bulk throughput and real wire timing",
                "240 fps optical photon latency (PENDING_HARDWARE_CAPTURE)",
            ],
        },
        "fragment_policy": {
            "video_fragment_payload_bytes": 12 * 1024,
            "wire_header_bytes": 32,
            "max_fragments_per_frame": 64,
            "vbv_cap_bytes": 600000,
        },
        "pipeline_profiles": [
            profile("60hz-p-frame-40kib", 60.0, 40 * 1024, 4),
            profile("90hz-p-frame-40kib", 90.0, 40 * 1024, 4),
            profile("120hz-p-frame-40kib", 120.0, 40 * 1024, 4),
            profile("60hz-idr-vbv-cap-600kib", 60.0, 600000, 49),
            profile("90hz-idr-vbv-cap-600kib", 90.0, 600000, 49),
            profile("120hz-idr-vbv-cap-600kib", 120.0, 600000, 49),
        ],
        "session_profiles": [
            session_profile("60hz-session-p-frame-40kib", 60.0, 40 * 1024, 4),
            session_profile("90hz-session-p-frame-40kib", 90.0, 40 * 1024, 4),
            session_profile("120hz-session-p-frame-40kib", 120.0, 40 * 1024, 4),
            session_profile("60hz-session-idr-vbv-cap-600kib", 60.0, 600000, 49),
            session_profile("90hz-session-idr-vbv-cap-600kib", 90.0, 600000, 49),
            session_profile("120hz-session-idr-vbv-cap-600kib", 120.0, 600000, 49),
        ],
        "session_clock_exchanges": [
            {
                "direction": "host-initiated",
                "observed": True,
                "samples": 1,
                "offset_ns": 583,
                "rtt_ns": 2833,
                "error_bound_ns": 1416,
                "drift_ppb": 0,
            },
            {
                "direction": "device-initiated",
                "observed": True,
                "samples": 1,
                "offset_ns": 645,
                "rtt_ns": 2709,
                "error_bound_ns": 1354,
                "drift_ppb": 0,
            },
        ],
        "clock_sync_scenarios": [
            {
                "name": "symmetric-2ms-no-drift",
                "forward_one_way_ms": 2.0,
                "reverse_one_way_ms": 2.0,
                "device_drift_ppb": 0.0,
                "samples": 200,
                "reported_rtt_ms": 4.0,
                "reported_error_bound_ms": 2.0,
                "absolute_offset_error_p95_ms": 0.0,
                "bound_covers_error": True,
                "drift_error_ppb": 0.0,
            }
        ],
        "optical_capture": {
            "state": "PENDING_HARDWARE_CAPTURE",
            "reason": "No 240 fps camera footage was analysed.",
        },
        "soak": {
            "state": "NOT_EVALUATED",
            "reason": "No 1 h 120 Hz device soak log was collected.",
        },
        "gate_4a_conclusion": "not_evaluated",
    }


def video_provenance(camera_fps: float = 240.0, frame_count: int = 5000,
                     width: int = 1920, height: int = 1080) -> dict:
    return {
        "path": "evidence/run/capture.mp4",
        "sha256": "a" * 64,
        "width": width,
        "height": height,
        "probed_camera_fps": camera_fps,
        "camera_fps": camera_fps,
        "frame_count": frame_count,
        "host_roi": {"x": 120, "y": 180, "width": 260, "height": 260},
        "device_roi": {"x": 1400, "y": 200, "width": 260, "height": 260},
    }


def optical_record(verdict: str = "PASS", samples: int = 120,
                   p95: float = 20.0, epsilon: Optional[float] = None,
                   camera_fps: float = 240.0,
                   source_kind: str = "video",
                   evidence_class: str = "real-optical-capture",
                   gate_4a_qualifies: bool = True,
                   include_video: bool = True) -> dict:
    terms = {
        "camera_frame_quantization_ms": 1000.0 / camera_fps,
        "exposure_and_rolling_shutter_ms": 2.0,
        "host_display_refresh_ms": 1000.0 / 60.0,
        "device_display_response_ms": 1000.0 / 120.0,
        "subframe_uncertainty_ms": 1000.0 / camera_fps / 2.0,
    }
    if epsilon is None:
        epsilon = sum(terms.values())
    return {
        "schema": validator.OPTICAL_SCHEMA,
        "source_kind": source_kind,
        "evidence_class": evidence_class,
        "gate_4a_qualifies": gate_4a_qualifies,
        "source": "evidence/run/capture.mp4",
        "video": video_provenance(camera_fps) if include_video else None,
        "camera_fps": camera_fps,
        "frame_count": 5000,
        "capture_duration_ms": 5000 * 1000.0 / camera_fps,
        "host_transitions": samples,
        "device_transitions": samples,
        "unpaired_host_transitions": 0,
        "unpaired_device_transitions": 0,
        "paired_samples": samples,
        "min_required_samples": 100,
        "latency": {
            "samples": samples,
            "p50_ms": p95 * 0.8,
            "p95_ms": p95,
            "p99_ms": p95 * 1.2,
            "min_ms": p95 * 0.5,
            "max_ms": p95 * 1.5,
            "mean_ms": p95 * 0.9,
        },
        "error_bound": {**terms, "epsilon_ms": epsilon},
        "epsilon_inputs": {
            "camera_fps": camera_fps,
            "exposure_ms": 2.0,
            "host_refresh_hz": 60.0,
            "device_refresh_hz": 120.0,
            "device_response_ms": 0.0,
        },
        "max_latency_ms": 250.0,
        "min_dwell_frames": 2,
        "threshold_mode": "auto",
        "threshold_value": None,
        "threshold_ms": 40.0,
        "schedule_check": None,
        "verdict": verdict,
        "verdict_rule": "N<100 -> INSUFFICIENT_SAMPLES; ...",
    }


class SoftwareBaselineTests(unittest.TestCase):
    def test_valid_record_passes(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "record.json"
            path.write_text(json.dumps(software_record()), encoding="utf-8")
            validator.validate_file(path)

    def test_wrong_fragment_policy_is_rejected(self):
        record = software_record()
        record["fragment_policy"]["video_fragment_payload_bytes"] = 32 * 1024
        with self.assertRaises(ValueError) as context:
            validator.validate_software_baseline(record, Path("record.json"))
        self.assertIn("12 KiB", str(context.exception))

    def test_missing_required_profile_is_rejected(self):
        record = software_record()
        record["pipeline_profiles"] = record["pipeline_profiles"][:1]
        with self.assertRaises(ValueError) as context:
            validator.validate_software_baseline(record, Path("record.json"))
        self.assertIn("required 60/90/120 Hz profile", str(context.exception))

    def test_duplicate_profile_name_is_rejected(self):
        record = software_record()
        record["pipeline_profiles"][1]["name"] = record["pipeline_profiles"][0]["name"]
        with self.assertRaises(ValueError):
            validator.validate_software_baseline(record, Path("record.json"))

    def test_fragment_budget_overflow_is_rejected(self):
        record = software_record()
        record["pipeline_profiles"][0]["fragments_per_frame"] = 65
        with self.assertRaises(ValueError):
            validator.validate_software_baseline(record, Path("record.json"))

    def test_clock_bound_must_be_rtt_half(self):
        record = software_record()
        record["clock_sync_scenarios"][0]["reported_error_bound_ms"] = 4.0
        with self.assertRaises(ValueError) as context:
            validator.validate_software_baseline(record, Path("record.json"))
        self.assertIn("RTT/2", str(context.exception))

    def test_false_bound_coverage_is_rejected(self):
        record = software_record()
        record["clock_sync_scenarios"][0]["absolute_offset_error_p95_ms"] = 9.0
        record["clock_sync_scenarios"][0]["bound_covers_error"] = True
        with self.assertRaises(ValueError):
            validator.validate_software_baseline(record, Path("record.json"))

    def test_claiming_optical_capture_is_rejected(self):
        record = software_record()
        record["optical_capture"]["state"] = "PASS"
        with self.assertRaises(ValueError):
            validator.validate_software_baseline(record, Path("record.json"))

    def test_claiming_a_device_soak_is_rejected(self):
        record = software_record()
        record["soak"]["state"] = "EVALUATED"
        with self.assertRaises(ValueError):
            validator.validate_software_baseline(record, Path("record.json"))

    def test_gate_conclusion_must_stay_not_evaluated(self):
        record = software_record()
        record["gate_4a_conclusion"] = "passed"
        with self.assertRaises(ValueError):
            validator.validate_software_baseline(record, Path("record.json"))

    def test_missing_measurement_scope_is_rejected(self):
        record = software_record()
        del record["measurement_scope"]
        with self.assertRaises(ValueError):
            validator.validate_software_baseline(record, Path("record.json"))

    def test_missing_session_profile_is_rejected(self):
        record = software_record()
        record["session_profiles"] = record["session_profiles"][:1]
        with self.assertRaises(ValueError) as context:
            validator.validate_software_baseline(record, Path("record.json"))
        self.assertIn("required session profile", str(context.exception))

    def test_session_frames_delivered_out_of_range_is_rejected(self):
        record = software_record()
        record["session_profiles"][0]["frames_delivered"] = 999
        with self.assertRaises(ValueError):
            validator.validate_software_baseline(record, Path("record.json"))

    def test_session_clock_must_cover_both_directions(self):
        record = software_record()
        record["session_clock_exchanges"] = record["session_clock_exchanges"][:1]
        with self.assertRaises(ValueError) as context:
            validator.validate_software_baseline(record, Path("record.json"))
        self.assertIn("both directions", str(context.exception))

    def test_session_clock_bound_must_be_rtt_half(self):
        record = software_record()
        record["session_clock_exchanges"][0]["error_bound_ns"] = 2833
        with self.assertRaises(ValueError) as context:
            validator.validate_software_baseline(record, Path("record.json"))
        self.assertIn("RTT/2", str(context.exception))

    def test_unobserved_session_clock_is_rejected(self):
        record = software_record()
        record["session_clock_exchanges"][0]["observed"] = False
        with self.assertRaises(ValueError):
            validator.validate_software_baseline(record, Path("record.json"))

    def test_unknown_schema_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "record.json"
            path.write_text(json.dumps({"schema": "nope"}), encoding="utf-8")
            with self.assertRaises(ValueError):
                validator.validate_file(path)

    def test_missing_frames_encoded_is_rejected(self):
        record = software_record()
        del record["pipeline_profiles"][0]["frames_encoded"]
        with self.assertRaises(ValueError) as context:
            validator.validate_software_baseline(record, Path("record.json"))
        self.assertIn("frames_encoded", str(context.exception))

    def test_frames_encoded_above_attempted_is_rejected(self):
        record = software_record()
        record["pipeline_profiles"][0]["frames_encoded"] = 999
        with self.assertRaises(ValueError):
            validator.validate_software_baseline(record, Path("record.json"))


class OpticalRecordTests(unittest.TestCase):
    # The default terms sum to 31.75 ms, so the PASS band is L_p95 <= 8.25 ms
    # and the FAIL band is L_p95 > 71.75 ms.
    def test_pass_record_is_accepted(self):
        validator.validate_optical(optical_record("PASS", 120, 5.0), Path("r"))

    def test_fail_record_is_accepted(self):
        validator.validate_optical(optical_record("FAIL", 120, 80.0), Path("r"))

    def test_inconclusive_record_is_accepted(self):
        validator.validate_optical(
            optical_record("INCONCLUSIVE", 120, 40.0), Path("r")
        )

    def test_insufficient_record_is_accepted(self):
        validator.validate_optical(
            optical_record("INSUFFICIENT_SAMPLES", 40, 20.0), Path("r")
        )

    def test_not_evaluated_record_is_accepted(self):
        record = {
            "schema": validator.OPTICAL_SCHEMA,
            "evidence_class": "not-evaluated",
            "verdict": "NOT_EVALUATED",
            "reason": "no camera",
            "paired_samples": 0,
        }
        validator.validate_optical(record, Path("r"))

    def test_not_evaluated_without_reason_is_rejected(self):
        record = {
            "schema": validator.OPTICAL_SCHEMA,
            "verdict": "NOT_EVALUATED",
            "paired_samples": 0,
        }
        with self.assertRaises(ValueError):
            validator.validate_optical(record, Path("r"))

    def test_pass_with_too_few_samples_is_rejected(self):
        record = optical_record("PASS", 99, 5.0)
        with self.assertRaises(ValueError):
            validator.validate_optical(record, Path("r"))

    def test_pass_violating_the_threshold_is_rejected(self):
        record = optical_record("PASS", 120, 20.0)
        with self.assertRaises(ValueError):
            validator.validate_optical(record, Path("r"))

    def test_fail_violating_the_threshold_is_rejected(self):
        record = optical_record("FAIL", 120, 60.0)
        with self.assertRaises(ValueError):
            validator.validate_optical(record, Path("r"))

    def test_sub_240fps_camera_is_rejected(self):
        record = optical_record("PASS", 120, 5.0, camera_fps=120.0)
        with self.assertRaises(ValueError) as context:
            validator.validate_optical(record, Path("r"))
        self.assertIn("240.0 fps", str(context.exception))

    def test_sub_240fps_declared_camera_fps_is_rejected(self):
        """The record's own camera_fps is checked even with a 240 fps probe."""
        record = optical_record("PASS", 120, 5.0, camera_fps=120.0)
        record["video"]["probed_camera_fps"] = 240.0
        with self.assertRaises(ValueError) as context:
            validator.validate_optical(record, Path("r"))
        self.assertIn("240 fps+ camera", str(context.exception))

    def test_epsilon_equal_to_camera_frame_is_rejected(self):
        record = optical_record("PASS", 120, 20.0)
        camera_frame = 1000.0 / 240.0
        record["error_bound"] = {
            "camera_frame_quantization_ms": camera_frame,
            "exposure_and_rolling_shutter_ms": 0.0,
            "host_display_refresh_ms": 0.0,
            "device_display_response_ms": 0.0,
            "subframe_uncertainty_ms": 0.0,
            "epsilon_ms": camera_frame,
        }
        with self.assertRaises(ValueError) as context:
            validator.validate_optical(record, Path("r"))
        self.assertIn("camera frame interval alone", str(context.exception))

    def test_epsilon_must_equal_the_sum_of_terms(self):
        record = optical_record("PASS", 120, 20.0)
        record["error_bound"]["epsilon_ms"] = 99.0
        with self.assertRaises(ValueError):
            validator.validate_optical(record, Path("r"))

    def test_latency_sample_count_must_match(self):
        record = optical_record("PASS", 120, 20.0)
        record["latency"]["samples"] = 100
        with self.assertRaises(ValueError):
            validator.validate_optical(record, Path("r"))

    def test_unknown_verdict_is_rejected(self):
        record = optical_record("PASS", 120, 20.0)
        record["verdict"] = "MAYBE"
        with self.assertRaises(ValueError):
            validator.validate_optical(record, Path("r"))

    def test_synthetic_series_record_is_accepted_as_non_authoritative(self):
        record = optical_record(
            "NON_AUTHORITATIVE_SYNTHETIC",
            120,
            5.0,
            source_kind="luminance-csv",
            evidence_class="synthetic-luminance-series",
            gate_4a_qualifies=False,
            include_video=False,
        )
        validator.validate_optical(record, Path("r"))

    def test_synthetic_series_claiming_pass_is_rejected(self):
        record = optical_record(
            "PASS",
            120,
            5.0,
            source_kind="luminance-csv",
            evidence_class="synthetic-luminance-series",
            gate_4a_qualifies=False,
            include_video=False,
        )
        with self.assertRaises(ValueError) as context:
            validator.validate_optical(record, Path("r"))
        self.assertIn("never claim an authoritative Gate 4A PASS", str(context.exception))

    def test_synthetic_series_must_not_claim_gate_qualification(self):
        record = optical_record(
            "NON_AUTHORITATIVE_SYNTHETIC",
            120,
            5.0,
            source_kind="luminance-json",
            evidence_class="synthetic-luminance-series",
            gate_4a_qualifies=True,
            include_video=False,
        )
        with self.assertRaises(ValueError) as context:
            validator.validate_optical(record, Path("r"))
        self.assertIn("gate_4a_qualifies", str(context.exception))

    def test_csv_relabelled_as_a_real_capture_is_rejected(self):
        record = optical_record(
            "PASS",
            120,
            5.0,
            source_kind="luminance-csv",
            evidence_class="real-optical-capture",
            include_video=False,
        )
        with self.assertRaises(ValueError) as context:
            validator.validate_optical(record, Path("r"))
        self.assertIn("source_kind 'video'", str(context.exception))

    def test_real_capture_without_video_provenance_is_rejected(self):
        record = optical_record("PASS", 120, 5.0, include_video=False)
        with self.assertRaises(ValueError) as context:
            validator.validate_optical(record, Path("r"))
        self.assertIn("video", str(context.exception))

    def test_real_capture_without_sha256_is_rejected(self):
        record = optical_record("PASS", 120, 5.0)
        del record["video"]["sha256"]
        with self.assertRaises(ValueError) as context:
            validator.validate_optical(record, Path("r"))
        self.assertIn("sha256", str(context.exception))

    def test_real_capture_with_short_sha256_is_rejected(self):
        record = optical_record("PASS", 120, 5.0)
        record["video"]["sha256"] = "abc"
        with self.assertRaises(ValueError):
            validator.validate_optical(record, Path("r"))

    def test_real_capture_with_roi_outside_the_frame_is_rejected(self):
        record = optical_record("PASS", 120, 5.0)
        record["video"]["device_roi"] = {
            "x": 1900, "y": 1000, "width": 260, "height": 260,
        }
        with self.assertRaises(ValueError) as context:
            validator.validate_optical(record, Path("r"))
        self.assertIn("does not fit", str(context.exception))

    def test_real_capture_with_sub_240fps_probe_is_rejected(self):
        record = optical_record("PASS", 120, 5.0)
        record["video"]["probed_camera_fps"] = 120.0
        with self.assertRaises(ValueError) as context:
            validator.validate_optical(record, Path("r"))
        self.assertIn("probed camera frame rate", str(context.exception))

    def test_video_frame_count_must_match_the_analysis(self):
        record = optical_record("PASS", 120, 5.0)
        record["video"]["frame_count"] = 1234
        with self.assertRaises(ValueError) as context:
            validator.validate_optical(record, Path("r"))
        self.assertIn("frame_count", str(context.exception))

    def test_zero_exposure_is_rejected(self):
        record = optical_record("PASS", 120, 5.0)
        record["epsilon_inputs"]["exposure_ms"] = 0.0
        with self.assertRaises(ValueError) as context:
            validator.validate_optical(record, Path("r"))
        self.assertIn("exposure_ms must be > 0", str(context.exception))

    def test_unphysical_refresh_rate_is_rejected(self):
        for key in ("host_refresh_hz", "device_refresh_hz"):
            record = optical_record("PASS", 120, 5.0)
            record["epsilon_inputs"][key] = 1000.0
            with self.assertRaises(ValueError) as context:
                validator.validate_optical(record, Path("r"))
            self.assertIn(key, str(context.exception))

    def test_missing_epsilon_inputs_is_rejected(self):
        record = optical_record("PASS", 120, 5.0)
        del record["epsilon_inputs"]
        with self.assertRaises(ValueError) as context:
            validator.validate_optical(record, Path("r"))
        self.assertIn("epsilon_inputs", str(context.exception))

    def test_oversized_latency_window_is_rejected(self):
        record = optical_record("PASS", 120, 5.0)
        record["max_latency_ms"] = 5000.0
        with self.assertRaises(ValueError) as context:
            validator.validate_optical(record, Path("r"))
        self.assertIn("max_latency_ms", str(context.exception))

    def test_threshold_mode_must_be_declared(self):
        record = optical_record("PASS", 120, 5.0)
        record["threshold_mode"] = "guess"
        with self.assertRaises(ValueError) as context:
            validator.validate_optical(record, Path("r"))
        self.assertIn("threshold_mode", str(context.exception))

    def test_auto_threshold_must_not_carry_a_value(self):
        record = optical_record("PASS", 120, 5.0)
        record["threshold_value"] = 10.0
        with self.assertRaises(ValueError):
            validator.validate_optical(record, Path("r"))

    def test_explicit_threshold_must_carry_a_value(self):
        record = optical_record("PASS", 120, 5.0)
        record["threshold_mode"] = "explicit"
        with self.assertRaises(ValueError):
            validator.validate_optical(record, Path("r"))

    def test_unknown_source_kind_is_rejected(self):
        record = optical_record("PASS", 120, 5.0)
        record["source_kind"] = "telepathy"
        with self.assertRaises(ValueError) as context:
            validator.validate_optical(record, Path("r"))
        self.assertIn("source_kind", str(context.exception))


class SyntheticLuminanceAttackTests(unittest.TestCase):
    """Regression for the PR #10 blocker.

    The analyzer used to label a `--luminance-csv` run as
    `real-optical-capture` with `verdict: PASS` and `epsilon: 8.25 ms`, and the
    validator waved it through. Both halves must now be blocked.
    """

    def test_validator_blocks_the_attack_record(self):
        record = optical_record(
            "PASS",
            120,
            5.0,
            source_kind="luminance-csv",
            evidence_class="real-optical-capture",
            gate_4a_qualifies=True,
            include_video=False,
        )
        with self.assertRaises(ValueError):
            validator.validate_optical(record, Path("r"))

    def test_validator_cli_blocks_the_attack_record(self):
        record = optical_record(
            "PASS",
            120,
            5.0,
            source_kind="luminance-csv",
            evidence_class="real-optical-capture",
            gate_4a_qualifies=True,
            include_video=False,
        )
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "attack.json"
            path.write_text(json.dumps(record), encoding="utf-8")
            result = subprocess.run(
                [
                    sys.executable,
                    str(PROBE_ROOT / "scripts" / "validate_records.py"),
                    str(path),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
        self.assertEqual(result.returncode, 1)
        self.assertIn("record validation failed", result.stderr)

    def test_end_to_end_analyzer_then_validator_is_blocked(self):
        """The full attack chain: analyzer CLI output fed into the validator."""
        analyzer = PROBE_ROOT / "scripts" / "analyze_optical.py"
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            csv_path = root / "luma.csv"
            rows = ["frame,host,device"]
            host = []
            device = []
            frames = int(14_000.0 * 240.0 / 1000.0) + 1
            for frame in range(frames):
                time_ms = frame * 1000.0 / 240.0
                host_level = int(time_ms // 150.0) % 2
                device_level = int((time_ms - 12.0) // 150.0) % 2
                host.append(255.0 * host_level)
                device.append(255.0 * device_level)
            for index, (host_value, device_value) in enumerate(zip(host, device)):
                rows.append(f"{index},{host_value},{device_value}")
            csv_path.write_text("\n".join(rows) + "\n", encoding="utf-8")
            json_out = root / "optical.json"
            analysis = subprocess.run(
                [
                    sys.executable,
                    str(analyzer),
                    "--luminance-csv",
                    str(csv_path),
                    "--camera-fps",
                    "240",
                    "--exposure-ms",
                    "0",
                    "--host-refresh-hz",
                    "1000",
                    "--device-refresh-hz",
                    "1000",
                    "--max-latency-ms",
                    "40",
                    "--json-out",
                    str(json_out),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(analysis.returncode, 1, analysis.stdout)
            self.assertFalse(json_out.exists())


class SoakRecordTests(unittest.TestCase):
    def test_not_evaluated_is_accepted(self):
        validator.validate_soak({"state": "NOT_EVALUATED"}, Path("r"))

    def test_evaluated_requires_duration(self):
        with self.assertRaises(ValueError):
            validator.validate_soak(
                {"state": "EVALUATED", "duration_satisfied": False}, Path("r")
            )

    def test_evaluated_record_is_accepted(self):
        record = {
            "state": "EVALUATED",
            "duration_satisfied": True,
            "metrics": {"rx_fps": {"samples": 10}},
            "fps_stability": {},
            "drop_rate": {},
            "memory_trend": {},
        }
        validator.validate_soak(record, Path("r"))

    def test_bad_state_is_rejected(self):
        with self.assertRaises(ValueError):
            validator.validate_soak({"state": "MAYBE"}, Path("r"))


class CliTests(unittest.TestCase):
    def test_cli_reports_pass(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "record.json"
            path.write_text(json.dumps(software_record()), encoding="utf-8")
            result = subprocess.run(
                [
                    sys.executable,
                    str(PROBE_ROOT / "scripts" / "validate_records.py"),
                    str(path),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("PASS", result.stdout)

    def test_cli_reports_failure(self):
        record = copy.deepcopy(software_record())
        record["gate_4a_conclusion"] = "passed"
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "record.json"
            path.write_text(json.dumps(record), encoding="utf-8")
            result = subprocess.run(
                [
                    sys.executable,
                    str(PROBE_ROOT / "scripts" / "validate_records.py"),
                    str(path),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(result.returncode, 1)
            self.assertIn("record validation failed", result.stderr)

    def test_cli_rejects_missing_records(self):
        result = subprocess.run(
            [
                sys.executable,
                str(PROBE_ROOT / "scripts" / "validate_records.py"),
                "/nonexistent/path.json",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(result.returncode, 1)


if __name__ == "__main__":
    unittest.main()
