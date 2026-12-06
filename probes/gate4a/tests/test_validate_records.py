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


def optical_record(verdict: str = "PASS", samples: int = 120,
                   p95: float = 20.0, epsilon: Optional[float] = None,
                   camera_fps: float = 240.0) -> dict:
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
        "evidence_class": "real-optical-capture",
        "source": "evidence/run/capture.mp4",
        "camera_fps": camera_fps,
        "frame_count": 5000,
        "capture_duration_ms": 5000 * 1000.0 / camera_fps,
        "host_transitions": samples,
        "device_transitions": samples,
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
        "threshold_ms": 40.0,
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
        self.assertIn("240 fps", str(context.exception))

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
