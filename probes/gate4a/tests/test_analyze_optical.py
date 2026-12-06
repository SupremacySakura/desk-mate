#!/usr/bin/env python3
"""Unit tests for the Gate 4A optical analyzer (ADR 0007 verdict + epsilon)."""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

PROBE_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PROBE_ROOT / "scripts"))

import analyze_optical as optical  # noqa: E402


class NearestRankTests(unittest.TestCase):
    def test_nearest_rank_never_interpolates(self):
        values = [float(index) for index in range(1, 101)]
        self.assertEqual(optical.nearest_rank(values, 0.50), 50.0)
        self.assertEqual(optical.nearest_rank(values, 0.95), 95.0)
        self.assertEqual(optical.nearest_rank(values, 0.99), 99.0)
        self.assertEqual(optical.nearest_rank([7.5], 0.99), 7.5)
        self.assertEqual(optical.nearest_rank([], 0.95), 0.0)

    def test_summarize_reports_count_and_extremes(self):
        summary = optical.summarize([3.0, 1.0, 2.0, 4.0])
        self.assertEqual(summary.count, 4)
        self.assertEqual(summary.min_ms, 1.0)
        self.assertEqual(summary.max_ms, 4.0)
        self.assertEqual(summary.p50_ms, 2.0)
        self.assertEqual(summary.p95_ms, 4.0)


class ErrorBoundTests(unittest.TestCase):
    def test_epsilon_is_more_than_the_camera_frame_interval(self):
        bound = optical.compute_error_bound(
            camera_fps=240.0,
            exposure_ms=2.0,
            host_refresh_hz=60.0,
            device_refresh_hz=120.0,
            device_response_ms=1.0,
        )
        camera_frame = 1000.0 / 240.0
        self.assertAlmostEqual(bound.camera_frame_ms, camera_frame, places=9)
        self.assertAlmostEqual(bound.host_refresh_ms, 1000.0 / 60.0, places=9)
        self.assertAlmostEqual(bound.device_refresh_ms, 1000.0 / 120.0 + 1.0, places=9)
        self.assertAlmostEqual(bound.subframe_ms, camera_frame / 2.0, places=9)
        self.assertAlmostEqual(
            bound.total_ms,
            camera_frame + 2.0 + 1000.0 / 60.0 + (1000.0 / 120.0 + 1.0)
            + camera_frame / 2.0,
            places=9,
        )
        # ADR 0007: 4.17 ms alone is NOT the error bound.
        self.assertGreater(bound.total_ms, camera_frame)

    def test_rejects_invalid_inputs(self):
        with self.assertRaises(ValueError):
            optical.compute_error_bound(0.0, 1.0, 60.0, 120.0)
        with self.assertRaises(ValueError):
            optical.compute_error_bound(240.0, 1.0, 0.0, 120.0)
        with self.assertRaises(ValueError):
            optical.compute_error_bound(240.0, -1.0, 60.0, 120.0)
        with self.assertRaises(ValueError):
            optical.compute_error_bound(240.0, 1.0, 60.0, 120.0, subframe_fraction=1.5)


class VerdictTests(unittest.TestCase):
    def test_insufficient_samples_wins_over_everything(self):
        self.assertEqual(
            optical.evaluate_verdict(10.0, 1.0, 99), optical.VERDICT_INSUFFICIENT
        )
        self.assertEqual(
            optical.evaluate_verdict(100.0, 1.0, 0), optical.VERDICT_INSUFFICIENT
        )

    def test_pass_boundary_is_inclusive(self):
        # L + epsilon == 40.0 ms exactly -> PASS (<=).
        self.assertEqual(
            optical.evaluate_verdict(30.0, 10.0, 100), optical.VERDICT_PASS
        )
        # L + epsilon just above the threshold -> not PASS.
        self.assertEqual(
            optical.evaluate_verdict(30.0, 10.001, 100),
            optical.VERDICT_INCONCLUSIVE,
        )

    def test_fail_boundary_is_strict(self):
        # L - epsilon == 40.0 ms -> NOT fail (needs strictly greater).
        self.assertEqual(
            optical.evaluate_verdict(50.0, 10.0, 100), optical.VERDICT_INCONCLUSIVE
        )
        self.assertEqual(
            optical.evaluate_verdict(50.001, 10.0, 100), optical.VERDICT_FAIL
        )

    def test_inconclusive_band(self):
        self.assertEqual(
            optical.evaluate_verdict(40.0, 5.0, 200), optical.VERDICT_INCONCLUSIVE
        )

    def test_sample_count_boundary(self):
        self.assertEqual(
            optical.evaluate_verdict(10.0, 1.0, 100), optical.VERDICT_PASS
        )
        self.assertEqual(
            optical.evaluate_verdict(10.0, 1.0, 99), optical.VERDICT_INSUFFICIENT
        )


class TransitionDetectionTests(unittest.TestCase):
    @staticmethod
    def synthetic_series(camera_fps, host_edges_ms, device_edges_ms, duration_ms):
        frames = int(duration_ms * camera_fps / 1000.0) + 1
        host = []
        device = []
        for index in range(frames):
            time_ms = index * 1000.0 / camera_fps
            host_value = 0.0
            for edge in host_edges_ms:
                if time_ms >= edge:
                    host_value = 255.0 - host_value if False else host_value
            # Toggle polarity at each edge.
            host_level = sum(1 for edge in host_edges_ms if time_ms >= edge) % 2
            device_level = sum(1 for edge in device_edges_ms if time_ms >= edge) % 2
            host.append(255.0 * host_level)
            device.append(255.0 * device_level)
        return host, device

    def test_detects_rising_and_falling_edges(self):
        luminance = [0.0] * 10 + [255.0] * 10 + [0.0] * 10
        transitions = optical.detect_transitions(luminance, 240.0)
        self.assertEqual(len(transitions), 2)
        self.assertTrue(transitions[0].rising)
        self.assertFalse(transitions[1].rising)
        self.assertEqual(transitions[0].frame_index, 10)
        self.assertAlmostEqual(transitions[0].time_ms, 10 * 1000.0 / 240.0, places=6)

    def test_flat_series_has_no_transitions(self):
        self.assertEqual(optical.detect_transitions([128.0] * 50, 240.0), [])
        self.assertEqual(optical.detect_transitions([], 240.0), [])
        self.assertEqual(optical.detect_transitions([0.0], 240.0), [])

    def test_dwell_debounce_suppresses_adjacent_frames(self):
        luminance = [0.0, 255.0, 0.0, 255.0, 0.0]
        transitions = optical.detect_transitions(luminance, 240.0, min_dwell_frames=2)
        self.assertEqual(len(transitions), 2)

    def test_explicit_threshold_is_respected(self):
        luminance = [0.0, 10.0, 200.0]
        self.assertEqual(len(optical.detect_transitions(luminance, 240.0)), 1)
        self.assertEqual(
            len(optical.detect_transitions(luminance, 240.0, threshold=250.0)), 0
        )


class PairingTests(unittest.TestCase):
    def test_pairs_same_polarity_only(self):
        host = [
            optical.Transition(10, 10 * 1000 / 240, True),
            optical.Transition(40, 40 * 1000 / 240, False),
        ]
        device = [
            optical.Transition(12, 12 * 1000 / 240, True),
            optical.Transition(41, 41 * 1000 / 240, False),
        ]
        latencies = optical.pair_transitions(host, device, 240.0, 250.0)
        self.assertEqual(len(latencies), 2)
        self.assertAlmostEqual(latencies[0], 2 * 1000 / 240, places=6)
        self.assertAlmostEqual(latencies[1], 1 * 1000 / 240, places=6)

    def test_opposite_polarity_is_not_paired(self):
        host = [optical.Transition(10, 10 * 1000 / 240, True)]
        device = [optical.Transition(12, 12 * 1000 / 240, False)]
        self.assertEqual(optical.pair_transitions(host, device, 240.0, 250.0), [])

    def test_latency_window_drops_far_transitions(self):
        host = [optical.Transition(10, 10 * 1000 / 240, True)]
        device = [optical.Transition(200, 200 * 1000 / 240, True)]
        self.assertEqual(optical.pair_transitions(host, device, 240.0, 100.0), [])

    def test_device_transition_before_host_is_ignored(self):
        host = [optical.Transition(50, 50 * 1000 / 240, True)]
        device = [optical.Transition(10, 10 * 1000 / 240, True)]
        self.assertEqual(optical.pair_transitions(host, device, 240.0, 250.0), [])

    def test_device_transition_is_consumed_once(self):
        host = [
            optical.Transition(10, 10 * 1000 / 240, True),
            optical.Transition(11, 11 * 1000 / 240, True),
        ]
        device = [optical.Transition(12, 12 * 1000 / 240, True)]
        latencies = optical.pair_transitions(host, device, 240.0, 250.0)
        self.assertEqual(len(latencies), 1)


class Synthetic240FpsTests(unittest.TestCase):
    """End-to-end analysis on a deterministic synthetic 240 fps sequence."""

    @staticmethod
    def build(camera_fps, latency_ms, transitions, duration_ms):
        frames = int(duration_ms * camera_fps / 1000.0) + 1
        host_edges = []
        device_edges = []
        # Pseudorandom, non-harmonic intervals (deterministic).
        cursor = 40.0
        step = 73.0
        for index in range(transitions):
            host_edges.append(cursor)
            device_edges.append(cursor + latency_ms)
            cursor += step + (index % 5) * 11.0
        host = []
        device = []
        for frame in range(frames):
            time_ms = frame * 1000.0 / camera_fps
            host.append(255.0 * (sum(1 for e in host_edges if time_ms >= e) % 2))
            device.append(255.0 * (sum(1 for e in device_edges if time_ms >= e) % 2))
        return host, device

    def test_pass_path_with_120_transitions(self):
        host, device = self.build(240.0, 12.0, 120, 14_000.0)
        series = optical.LuminanceSeries(
            host=host, device=device, source="synthetic", camera_fps=240.0
        )
        report = optical.analyze(
            series,
            camera_fps=240.0,
            exposure_ms=0.5,
            host_refresh_hz=120.0,
            device_refresh_hz=120.0,
            device_response_ms=0.0,
        )
        self.assertGreaterEqual(report["paired_samples"], 100)
        self.assertEqual(report["verdict"], optical.VERDICT_PASS)
        self.assertGreater(report["error_bound"]["epsilon_ms"], 1000.0 / 240.0)

    def test_fail_path_with_large_latency(self):
        host, device = self.build(240.0, 90.0, 120, 14_000.0)
        series = optical.LuminanceSeries(
            host=host, device=device, source="synthetic", camera_fps=240.0
        )
        report = optical.analyze(
            series,
            camera_fps=240.0,
            exposure_ms=1.0,
            host_refresh_hz=60.0,
            device_refresh_hz=120.0,
        )
        self.assertEqual(report["verdict"], optical.VERDICT_FAIL)

    def test_insufficient_samples_path(self):
        host, device = self.build(240.0, 12.0, 20, 2_000.0)
        series = optical.LuminanceSeries(
            host=host, device=device, source="synthetic", camera_fps=240.0
        )
        report = optical.analyze(
            series,
            camera_fps=240.0,
            exposure_ms=1.0,
            host_refresh_hz=60.0,
            device_refresh_hz=120.0,
        )
        self.assertEqual(report["verdict"], optical.VERDICT_INSUFFICIENT)
        self.assertLess(report["paired_samples"], 100)

    def test_camera_fps_mismatch_is_rejected(self):
        series = optical.LuminanceSeries(
            host=[0.0, 255.0], device=[0.0, 255.0], source="x", camera_fps=240.0
        )
        with self.assertRaises(ValueError):
            optical.analyze(
                series,
                camera_fps=480.0,
                exposure_ms=1.0,
                host_refresh_hz=60.0,
                device_refresh_hz=120.0,
            )


class LoaderTests(unittest.TestCase):
    def test_csv_round_trip(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "luma.csv"
            path.write_text(
                "frame,host,device\n0,0,0\n1,255,0\n2,255,255\n", encoding="utf-8"
            )
            series = optical.load_luminance_csv(path, 240.0)
            self.assertEqual(series.host, [0.0, 255.0, 255.0])
            self.assertEqual(series.device, [0.0, 0.0, 255.0])

    def test_csv_missing_columns_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "bad.csv"
            path.write_text("frame,host\n0,0\n", encoding="utf-8")
            with self.assertRaises(ValueError):
                optical.load_luminance_csv(path, 240.0)

    def test_json_round_trip_and_fps_override(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "luma.json"
            path.write_text(
                json.dumps({"camera_fps": 480.0, "host": [0, 255], "device": [0, 0]}),
                encoding="utf-8",
            )
            series = optical.load_luminance_json(path, None)
            self.assertEqual(series.camera_fps, 480.0)
            self.assertEqual(series.host, [0.0, 255.0])

    def test_json_length_mismatch_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "bad.json"
            path.write_text(
                json.dumps({"camera_fps": 240.0, "host": [0, 1], "device": [0]}),
                encoding="utf-8",
            )
            with self.assertRaises(ValueError):
                optical.load_luminance_json(path, None)


class VideoGeometryTests(unittest.TestCase):
    """The raw gray pipe must be read at the real coded frame geometry.

    Deriving the stride from the ROI bounding box silently drops every pixel
    outside it, desynchronises the stream and loses transitions.
    """

    def test_missing_recording_is_reported(self):
        with self.assertRaises(FileNotFoundError) as context:
            optical.load_video_luminance(
                Path("/nonexistent/capture.mp4"),
                (0, 0, 10, 10),
                (0, 0, 10, 10),
                240.0,
                ffmpeg="/nonexistent/ffmpeg",
            )
        self.assertIn("camera recording not found", str(context.exception))

    def test_roi_bounds_are_validated_against_the_probed_frame(self):
        original = optical._probe_video_geometry
        original_exists = optical.Path.exists
        try:
            optical._probe_video_geometry = lambda binary, path: (320, 120, 240.0)
            optical.Path.exists = lambda self: True
            with self.assertRaises(ValueError) as context:
                optical.load_video_luminance(
                    Path("capture.mp4"),
                    (0, 0, 10, 10),
                    (300, 100, 40, 40),  # 340 x 140 does not fit 320 x 120
                    240.0,
                    ffmpeg="ffmpeg",
                )
            self.assertIn("does not fit", str(context.exception))
        finally:
            optical._probe_video_geometry = original
            optical.Path.exists = original_exists

    def test_probe_parses_a_rational_frame_rate(self):
        original_run = optical.subprocess.run
        original_which = optical.shutil.which
        try:
            optical.shutil.which = lambda name: "/usr/bin/ffprobe"

            class Result:
                returncode = 0
                stdout = json.dumps(
                    {"streams": [{"width": 640, "height": 360,
                                  "avg_frame_rate": "240/1"}]}
                )

            optical.subprocess.run = lambda *args, **kwargs: Result()
            width, height, fps = optical._probe_video_geometry(
                "ffmpeg", Path("capture.mp4")
            )
            self.assertEqual((width, height), (640, 360))
            self.assertEqual(fps, 240.0)
        finally:
            optical.subprocess.run = original_run
            optical.shutil.which = original_which


class CliTests(unittest.TestCase):
    def test_cli_requires_exactly_one_source(self):
        result = subprocess.run(
            [sys.executable, str(PROBE_ROOT / "scripts" / "analyze_optical.py")],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(result.returncode, 2)
        self.assertIn("exactly one of", result.stderr)

    def test_cli_emits_json_and_markdown(self):
        host, device = Synthetic240FpsTests.build(240.0, 12.0, 120, 14_000.0)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            csv_path = root / "luma.csv"
            rows = ["frame,host,device"]
            for index, (host_value, device_value) in enumerate(zip(host, device)):
                rows.append(f"{index},{host_value},{device_value}")
            csv_path.write_text("\n".join(rows) + "\n", encoding="utf-8")
            json_out = root / "report.json"
            markdown_out = root / "report.md"
            result = subprocess.run(
                [
                    sys.executable,
                    str(PROBE_ROOT / "scripts" / "analyze_optical.py"),
                    "--luminance-csv",
                    str(csv_path),
                    "--camera-fps",
                    "240",
                    "--json-out",
                    str(json_out),
                    "--markdown-out",
                    str(markdown_out),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            report = json.loads(json_out.read_text(encoding="utf-8"))
            self.assertEqual(report["schema"], optical.SCHEMA)
            self.assertIn("Verdict", markdown_out.read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
