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
            optical.compute_error_bound(240.0, 0.0, 60.0, 120.0)
        with self.assertRaises(ValueError):
            optical.compute_error_bound(240.0, -1.0, 60.0, 120.0)
        with self.assertRaises(ValueError):
            optical.compute_error_bound(240.0, 1.0, 60.0, 120.0, subframe_fraction=1.5)

    def test_zero_exposure_is_rejected(self):
        """A real camera exposure is never 0 ms; charging 0 would shrink epsilon."""
        with self.assertRaises(ValueError) as context:
            optical.compute_error_bound(240.0, 0.0, 60.0, 120.0)
        self.assertIn("exposure_ms must be > 0", str(context.exception))

    def test_exposure_longer_than_one_frame_is_rejected(self):
        with self.assertRaises(ValueError) as context:
            optical.compute_error_bound(240.0, 5.0, 60.0, 120.0)
        self.assertIn("must not exceed one camera frame interval", str(context.exception))

    def test_unphysical_refresh_rates_are_rejected(self):
        for host_hz, device_hz in ((1000.0, 1000.0), (1000.0, 120.0), (60.0, 1000.0)):
            with self.assertRaises(ValueError) as context:
                optical.compute_error_bound(240.0, 1.0, host_hz, device_hz)
            self.assertIn("physical", str(context.exception))

    def test_sub_240fps_camera_is_rejected(self):
        with self.assertRaises(ValueError) as context:
            optical.compute_error_bound(120.0, 1.0, 60.0, 120.0)
        self.assertIn("240 fps", str(context.exception))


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
    def pair(self, host, device, max_latency_ms=250.0):
        return optical.pair_transitions(host, device, 240.0, max_latency_ms)

    def test_pairs_same_polarity_only(self):
        host = [
            optical.Transition(10, 10 * 1000 / 240, True),
            optical.Transition(40, 40 * 1000 / 240, False),
        ]
        device = [
            optical.Transition(12, 12 * 1000 / 240, True),
            optical.Transition(41, 41 * 1000 / 240, False),
        ]
        result = self.pair(host, device)
        self.assertEqual(len(result.latencies_ms), 2)
        self.assertAlmostEqual(result.latencies_ms[0], 2 * 1000 / 240, places=6)
        self.assertAlmostEqual(result.latencies_ms[1], 1 * 1000 / 240, places=6)
        self.assertEqual(result.unpaired_host_transitions, 0)
        self.assertEqual(result.unpaired_device_transitions, 0)

    def test_opposite_polarity_is_not_paired(self):
        host = [optical.Transition(10, 10 * 1000 / 240, True)]
        device = [optical.Transition(12, 12 * 1000 / 240, False)]
        result = self.pair(host, device)
        self.assertEqual(result.latencies_ms, [])
        self.assertEqual(result.unpaired_host_transitions, 1)
        self.assertEqual(result.unpaired_device_transitions, 1)

    def test_latency_window_drops_far_transitions(self):
        host = [optical.Transition(10, 10 * 1000 / 240, True)]
        device = [optical.Transition(200, 200 * 1000 / 240, True)]
        result = self.pair(host, device, max_latency_ms=100.0)
        self.assertEqual(result.latencies_ms, [])
        self.assertEqual(result.unpaired_host_transitions, 1)
        self.assertEqual(result.unpaired_device_transitions, 1)

    def test_device_transition_before_host_is_ignored(self):
        host = [optical.Transition(50, 50 * 1000 / 240, True)]
        device = [optical.Transition(10, 10 * 1000 / 240, True)]
        result = self.pair(host, device)
        self.assertEqual(result.latencies_ms, [])
        self.assertEqual(result.unpaired_host_transitions, 1)

    def test_device_transition_is_consumed_once(self):
        host = [
            optical.Transition(10, 10 * 1000 / 240, True),
            optical.Transition(11, 11 * 1000 / 240, True),
        ]
        device = [optical.Transition(12, 12 * 1000 / 240, True)]
        result = self.pair(host, device)
        self.assertEqual(len(result.latencies_ms), 1)
        self.assertEqual(result.unpaired_host_transitions, 1)

    def test_missed_device_edge_does_not_borrow_the_next_host_edge(self):
        """host#1@10, host#2@60, device@80 -> host#1 must stay unpaired.

        The device missed host#1's response, so the only device edge belongs to
        host#2. Without the "earlier than the next same-polarity host edge"
        bound, host#1 would silently borrow it and report a latency that never
        happened.
        """
        host = [
            optical.Transition(10, 10.0, True),
            optical.Transition(60, 60.0, True),
        ]
        device = [optical.Transition(80, 80.0, True)]
        result = optical.pair_transitions(host, device, 240.0, 250.0)
        self.assertEqual(result.latencies_ms, [20.0])
        self.assertEqual(result.unpaired_host_transitions, 1)
        self.assertEqual(result.unpaired_device_transitions, 0)

    def test_cross_edge_bound_ignores_opposite_polarity_host_edges(self):
        """Only the next *same-polarity* host edge bounds the search window."""
        host = [
            optical.Transition(10, 10.0, True),
            optical.Transition(20, 20.0, False),  # opposite polarity: no bound
            optical.Transition(90, 90.0, True),
        ]
        device = [optical.Transition(30, 30.0, True)]
        result = optical.pair_transitions(host, device, 240.0, 250.0)
        self.assertEqual(result.latencies_ms, [20.0])
        self.assertEqual(result.unpaired_host_transitions, 2)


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
            host=host,
            device=device,
            source="synthetic",
            camera_fps=240.0,
            source_kind=optical.SOURCE_KIND_VIDEO,
            video={
                "path": "capture.mp4",
                "sha256": "0" * 64,
                "width": 1920,
                "height": 1080,
                "probed_camera_fps": 240.0,
                "camera_fps": 240.0,
                "frame_count": len(host),
                "host_roi": {"x": 0, "y": 0, "width": 10, "height": 10},
                "device_roi": {"x": 100, "y": 100, "width": 10, "height": 10},
            },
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
        self.assertEqual(report["evidence_class"], optical.EVIDENCE_REAL)
        self.assertEqual(report["source_kind"], optical.SOURCE_KIND_VIDEO)
        self.assertTrue(report["gate_4a_qualifies"])
        self.assertGreater(report["error_bound"]["epsilon_ms"], 1000.0 / 240.0)

    def test_fail_path_with_large_latency(self):
        host, device = self.build(240.0, 90.0, 120, 14_000.0)
        series = optical.LuminanceSeries(
            host=host,
            device=device,
            source="synthetic",
            camera_fps=240.0,
            source_kind=optical.SOURCE_KIND_VIDEO,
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
            host=host,
            device=device,
            source="synthetic",
            camera_fps=240.0,
            source_kind=optical.SOURCE_KIND_VIDEO,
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
            host=[0.0, 255.0],
            device=[0.0, 255.0],
            source="x",
            camera_fps=240.0,
            source_kind=optical.SOURCE_KIND_VIDEO,
        )
        with self.assertRaises(ValueError):
            optical.analyze(
                series,
                camera_fps=480.0,
                exposure_ms=1.0,
                host_refresh_hz=60.0,
                device_refresh_hz=120.0,
            )

    def test_synthetic_series_never_reports_a_pass(self):
        host, device = self.build(240.0, 12.0, 120, 14_000.0)
        series = optical.LuminanceSeries(
            host=host,
            device=device,
            source="luma.csv",
            camera_fps=240.0,
            source_kind=optical.SOURCE_KIND_CSV,
        )
        report = optical.analyze(
            series,
            camera_fps=240.0,
            exposure_ms=0.5,
            host_refresh_hz=120.0,
            device_refresh_hz=120.0,
        )
        self.assertEqual(report["evidence_class"], optical.EVIDENCE_SYNTHETIC)
        self.assertEqual(report["source_kind"], optical.SOURCE_KIND_CSV)
        self.assertFalse(report["gate_4a_qualifies"])
        self.assertNotEqual(report["verdict"], optical.VERDICT_PASS)
        self.assertEqual(report["verdict"], optical.VERDICT_NON_AUTHORITATIVE)

    def test_max_latency_window_is_bounded(self):
        series = optical.LuminanceSeries(
            host=[0.0, 255.0],
            device=[0.0, 255.0],
            source="x",
            camera_fps=240.0,
            source_kind=optical.SOURCE_KIND_VIDEO,
        )
        for bad in (0.0, -1.0, 5000.0, 1000.5):
            with self.assertRaises(ValueError) as context:
                optical.analyze(
                    series,
                    camera_fps=240.0,
                    exposure_ms=1.0,
                    host_refresh_hz=60.0,
                    device_refresh_hz=120.0,
                    max_latency_ms=bad,
                )
            self.assertIn("max_latency_ms", str(context.exception))

    def test_threshold_mode_is_recorded(self):
        host, device = self.build(240.0, 12.0, 120, 14_000.0)
        series = optical.LuminanceSeries(
            host=host,
            device=device,
            source="x",
            camera_fps=240.0,
            source_kind=optical.SOURCE_KIND_VIDEO,
        )
        auto = optical.analyze(
            series,
            camera_fps=240.0,
            exposure_ms=1.0,
            host_refresh_hz=60.0,
            device_refresh_hz=120.0,
        )
        self.assertEqual(auto["threshold_mode"], "auto")
        self.assertIsNone(auto["threshold_value"])

        explicit = optical.analyze(
            series,
            camera_fps=240.0,
            exposure_ms=1.0,
            host_refresh_hz=60.0,
            device_refresh_hz=120.0,
            threshold=100.0,
        )
        self.assertEqual(explicit["threshold_mode"], "explicit")
        self.assertEqual(explicit["threshold_value"], 100.0)
        self.assertIn("threshold_mode", optical.render_markdown(explicit))
        self.assertIn("explicit", optical.render_markdown(explicit))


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
            self.assertEqual(report["source_kind"], optical.SOURCE_KIND_CSV)
            self.assertEqual(report["evidence_class"], optical.EVIDENCE_SYNTHETIC)
            self.assertFalse(report["gate_4a_qualifies"])
            self.assertNotEqual(report["verdict"], optical.VERDICT_PASS)
            self.assertIn("Verdict", markdown_out.read_text(encoding="utf-8"))


class ScheduleCrossCheckTests(unittest.TestCase):
    @staticmethod
    def write_schedule(path, transitions=120, seed=7):
        schedule = []
        elapsed = 0.0
        for index in range(transitions):
            interval = 97.123 + index * 3.7
            elapsed += interval
            schedule.append(
                {
                    "index": index + 1,
                    "intervalMs": interval,
                    "atMs": elapsed,
                    "polarity": "white" if index % 2 == 0 else "black",
                    "attempts": 1,
                }
            )
        path.write_text(
            json.dumps(
                {
                    "schema": optical.SCHEDULE_SCHEMA,
                    "transitions": transitions,
                    "seed": seed,
                    "schedule": schedule,
                }
            ),
            encoding="utf-8",
        )

    def test_matching_count_is_reported(self):
        host, _ = Synthetic240FpsTests.build(240.0, 12.0, 120, 14_000.0)
        series = optical.LuminanceSeries(
            host=host,
            device=host,
            source="x",
            camera_fps=240.0,
            source_kind=optical.SOURCE_KIND_VIDEO,
        )
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "schedule.json"
            self.write_schedule(path, transitions=120)
            report = optical.analyze(
                series,
                camera_fps=240.0,
                exposure_ms=1.0,
                host_refresh_hz=60.0,
                device_refresh_hz=120.0,
                schedule_path=path,
            )
        check = report["schedule_check"]
        self.assertIsNotNone(check)
        self.assertEqual(check["declared_transitions"], 120)
        self.assertEqual(check["detected_host_transitions"], 120)
        self.assertTrue(check["count_matches"])
        self.assertEqual(check["notes"], [])
        self.assertIn("Target schedule cross-check", optical.render_markdown(report))

    def test_shortfall_is_flagged(self):
        host, _ = Synthetic240FpsTests.build(240.0, 12.0, 40, 5_000.0)
        series = optical.LuminanceSeries(
            host=host,
            device=host,
            source="x",
            camera_fps=240.0,
            source_kind=optical.SOURCE_KIND_VIDEO,
        )
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "schedule.json"
            self.write_schedule(path, transitions=120)
            report = optical.analyze(
                series,
                camera_fps=240.0,
                exposure_ms=1.0,
                host_refresh_hz=60.0,
                device_refresh_hz=120.0,
                schedule_path=path,
            )
        check = report["schedule_check"]
        self.assertFalse(check["count_matches"])
        self.assertTrue(any("frame drops" in note for note in check["notes"]))

    def test_unknown_schedule_schema_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "schedule.json"
            path.write_text(
                json.dumps({"schema": "nope", "schedule": [{"intervalMs": 1.0}]}),
                encoding="utf-8",
            )
            with self.assertRaises(ValueError) as context:
                optical.cross_check_schedule(path, [], 240.0)
            self.assertIn("schema", str(context.exception))


class SyntheticLuminanceAttackTests(unittest.TestCase):
    """Regression for the PR #10 blocker.

    A pre-extracted luminance CSV combined with `--exposure-ms 0` and
    `--host-refresh-hz 1000 --device-refresh-hz 1000` used to be reported as
    `evidence_class: real-optical-capture`, `verdict: PASS`,
    `epsilon: 8.25 ms` -- a fabricated Gate 4A pass with no camera behind it.
    """

    @staticmethod
    def write_luma_csv(path):
        host, device = Synthetic240FpsTests.build(240.0, 12.0, 120, 14_000.0)
        rows = ["frame,host,device"]
        for index, (host_value, device_value) in enumerate(zip(host, device)):
            rows.append(f"{index},{host_value},{device_value}")
        path.write_text("\n".join(rows) + "\n", encoding="utf-8")
        return len(host)

    def test_analyzer_blocks_the_attack(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            csv_path = root / "luma.csv"
            self.write_luma_csv(csv_path)
            json_out = root / "optical.json"
            result = subprocess.run(
                [
                    sys.executable,
                    str(PROBE_ROOT / "scripts" / "analyze_optical.py"),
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
            self.assertEqual(result.returncode, 1, result.stdout)
            self.assertIn("optical analysis failed", result.stderr)
            self.assertFalse(json_out.exists())

    def test_analyzer_never_labels_a_csv_as_a_real_capture(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            csv_path = root / "luma.csv"
            self.write_luma_csv(csv_path)
            json_out = root / "optical.json"
            result = subprocess.run(
                [
                    sys.executable,
                    str(PROBE_ROOT / "scripts" / "analyze_optical.py"),
                    "--luminance-csv",
                    str(csv_path),
                    "--camera-fps",
                    "240",
                    "--exposure-ms",
                    "0.5",
                    "--host-refresh-hz",
                    "120",
                    "--device-refresh-hz",
                    "120",
                    "--json-out",
                    str(json_out),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            report = json.loads(json_out.read_text(encoding="utf-8"))
        self.assertEqual(report["source_kind"], "luminance-csv")
        self.assertEqual(report["evidence_class"], "synthetic-luminance-series")
        self.assertNotEqual(report["evidence_class"], "real-optical-capture")
        self.assertFalse(report["gate_4a_qualifies"])
        self.assertNotEqual(report["verdict"], "PASS")
        self.assertEqual(report["verdict"], "NON_AUTHORITATIVE_SYNTHETIC")
        self.assertIsNone(report["video"])


if __name__ == "__main__":
    unittest.main()
