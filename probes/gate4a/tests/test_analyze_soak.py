#!/usr/bin/env python3
"""Unit tests for the Gate 4A soak / stage-timing log parser."""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

PROBE_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PROBE_ROOT / "scripts"))

import analyze_soak as soak  # noqa: E402

HOST_LOG = """
2026-12-06T10:00:00 [link 1] state=streaming rx=1024B tx=4096B sent=100/100 rej=0(idr=0 inv=0 oth=0) backlog=0 usbTimeout=0 pending=0B bulkErrors=0 profile=h264 1920x1200@120
2026-12-06T10:00:05 [link 1] state=streaming rx=2048B tx=8192B sent=200/202 rej=2(idr=1 inv=1 oth=0) backlog=3 usbTimeout=1 pending=12288B bulkErrors=0 profile=h264 1920x1200@120
2026-12-06T10:00:10 [link 1] state=streaming rx=3072B tx=12288B sent=300/300 rej=0(idr=0 inv=0 oth=0) backlog=0 usbTimeout=1 pending=0B bulkErrors=2 profile=h264 1920x1200@120
unrelated line that must be ignored
"""

DEVICE_LOG = [
    {
        "rxFps": 119,
        "fps": 118,
        "dropRatePct": 0.12,
        "bitrateMbps": 41.5,
        "linkRttMs": 3.4,
        "decodeAvgMs": 2.1,
        "batteryLevel": 88,
        "framesReceived": 1200,
        "decoderRendered": 1190,
        "framesDropped": 5,
        "decoderDropped": 5,
        "rxBytes": 6_000_000,
    },
    {
        "rxFps": 120,
        "fps": 120,
        "dropRatePct": 0.08,
        "bitrateMbps": 42.0,
        "linkRttMs": 3.1,
        "decodeAvgMs": 1.9,
        "batteryLevel": 87,
        "framesReceived": 2400,
        "decoderRendered": 2390,
        "framesDropped": 5,
        "decoderDropped": 5,
        "rxBytes": 12_000_000,
    },
]

CPU_LOG = """
2026-12-06T10:00:00 cpu=41.5% rss=512000KB
2026-12-06T10:00:05 cpu=43.0% rss=514000KB
2026-12-06T10:00:10 cpu=42.0% rss=513000KB
"""


class HostLogTests(unittest.TestCase):
    def test_parses_every_status_line(self):
        samples = soak.parse_host_log(HOST_LOG)
        self.assertEqual(len(samples), 3)
        self.assertEqual(samples[0].state, "streaming")
        self.assertEqual(samples[0].rx_bytes, 1024)
        self.assertEqual(samples[0].tx_bytes, 4096)
        self.assertEqual(samples[0].frames_sent, 100)
        self.assertEqual(samples[0].frames_submitted, 100)
        self.assertEqual(samples[1].frames_rejected, 2)
        self.assertEqual(samples[1].frames_dropped_backlog, 3)
        self.assertEqual(samples[1].write_timeouts, 1)
        self.assertEqual(samples[1].pending_video_bytes, 12288)
        self.assertEqual(samples[2].bulk_errors, 2)
        self.assertEqual(samples[0].profile, "h264 1920x1200@120")
        self.assertEqual(samples[0].timestamp, "2026-12-06T10:00:00")

    def test_ignores_non_status_lines(self):
        self.assertEqual(soak.parse_host_log("nothing here\n"), [])


class DeviceLogTests(unittest.TestCase):
    def test_json_lines(self):
        text = "\n".join(json.dumps(item) for item in DEVICE_LOG)
        samples = soak.parse_device_log(text)
        self.assertEqual(len(samples), 2)

    def test_json_array(self):
        samples = soak.parse_device_log(json.dumps(DEVICE_LOG))
        self.assertEqual(len(samples), 2)

    def test_single_object(self):
        samples = soak.parse_device_log(json.dumps(DEVICE_LOG[0]))
        self.assertEqual(len(samples), 1)

    def test_wrapped_samples_key(self):
        samples = soak.parse_device_log(json.dumps({"samples": DEVICE_LOG}))
        self.assertEqual(len(samples), 2)

    def test_empty_input(self):
        self.assertEqual(soak.parse_device_log("   "), [])


class CpuLogTests(unittest.TestCase):
    def test_text_lines(self):
        samples = soak.parse_cpu_log(CPU_LOG)
        self.assertEqual(len(samples), 3)
        self.assertEqual(samples[0]["rss_kb"], 512000.0)
        self.assertAlmostEqual(samples[1]["cpu_pct"], 43.0)

    def test_json_samples(self):
        payload = [
            {"ts": 0, "cpu_pct": 10.0, "rss_kb": 100.0},
            {"ts": 60, "cpu_pct": 12.0, "rss_kb": 200.0},
        ]
        samples = soak.parse_cpu_log(json.dumps(payload))
        self.assertEqual(len(samples), 2)
        self.assertEqual(samples[1]["rss_kb"], 200.0)

    def test_unparsable_lines_are_skipped(self):
        self.assertEqual(soak.parse_cpu_log("garbage\nmore garbage\n"), [])


class SummarizeTests(unittest.TestCase):
    def build_result(self):
        result = soak.SoakResult()
        result.host_samples = soak.parse_host_log(HOST_LOG)
        result.device_samples = soak.parse_device_log(json.dumps(DEVICE_LOG))
        result.cpu_samples = soak.parse_cpu_log(CPU_LOG)
        return result

    def test_stage_metrics_and_stability(self):
        summary = soak.summarize(self.build_result(), observed_seconds=3600.0)
        self.assertEqual(summary["state"], soak.STATE_EVALUATED)
        self.assertEqual(summary["host_samples"], 3)
        self.assertEqual(summary["device_samples"], 2)
        metrics = summary["metrics"]
        self.assertEqual(metrics["rx_fps"]["samples"], 2)
        self.assertEqual(metrics["render_fps"]["min"], 118.0)
        self.assertEqual(metrics["render_fps"]["max"], 120.0)
        self.assertEqual(metrics["render_fps"]["mean"], 119.0)
        self.assertEqual(metrics["link_rtt_ms"]["max"], 3.4)
        self.assertEqual(metrics["decode_avg_ms"]["min"], 1.9)
        self.assertEqual(metrics["battery_pct"]["max"], 88.0)
        # Raw cumulative counters must not be reported as a distribution.
        self.assertNotIn("host_bulk_errors", metrics)
        self.assertNotIn("host_write_timeouts", metrics)
        self.assertEqual(summary["fps_stability"]["host_state_streaming_ratio"], 1.0)
        self.assertEqual(
            summary["fps_stability"]["host_last_profile"], "h264 1920x1200@120"
        )
        self.assertEqual(
            summary["drop_rate"]["host_frames_rejected_total"], 2
        )
        self.assertEqual(
            summary["drop_rate"]["host_frames_dropped_backlog_total"], 3
        )
        self.assertIsNotNone(summary["drop_rate"]["from_counters_pct"])

    def test_memory_trend_reports_slope(self):
        summary = soak.summarize(self.build_result(), observed_seconds=3600.0)
        trend = summary["memory_trend"]
        self.assertEqual(trend["rss_first_kb"], 512000.0)
        self.assertEqual(trend["rss_last_kb"], 513000.0)
        self.assertEqual(trend["rss_peak_kb"], 514000.0)
        self.assertIsNotNone(trend["rss_slope_kb_per_min"])

    def test_short_duration_is_not_evaluated(self):
        summary = soak.summarize(
            self.build_result(), required_seconds=3600.0, observed_seconds=600.0
        )
        self.assertEqual(summary["state"], soak.STATE_NOT_EVALUATED)
        self.assertFalse(summary["duration_satisfied"])

    def test_full_duration_is_evaluated(self):
        summary = soak.summarize(
            self.build_result(), required_seconds=3600.0, observed_seconds=3600.0
        )
        self.assertEqual(summary["state"], soak.STATE_EVALUATED)
        self.assertTrue(summary["duration_satisfied"])

    def test_empty_input_is_not_evaluated(self):
        summary = soak.summarize(soak.SoakResult())
        self.assertEqual(summary["state"], soak.STATE_NOT_EVALUATED)
        self.assertEqual(summary["host_samples"], 0)

    def test_missing_fps_falls_back_to_counters(self):
        result = soak.SoakResult()
        result.device_samples = [
            {"decoderRendered": 100, "framesReceived": 100, "elapsed_ms": 1000},
            {"decoderRendered": 220, "framesReceived": 220, "elapsed_ms": 2000},
        ]
        summary = soak.summarize(result)
        self.assertGreater(summary["metrics"]["render_fps"]["samples"], 0)
        self.assertAlmostEqual(summary["metrics"]["render_fps"]["p50"], 120.0)

    def test_negative_rtt_and_decode_are_ignored(self):
        result = soak.SoakResult()
        result.device_samples = [
            {"linkRttMs": -1.0, "decodeAvgMs": -1.0, "rxFps": 60},
        ]
        summary = soak.summarize(result)
        self.assertEqual(summary["metrics"]["link_rtt_ms"]["samples"], 0)
        self.assertEqual(summary["metrics"]["decode_avg_ms"]["samples"], 0)
        self.assertEqual(summary["metrics"]["rx_fps"]["samples"], 1)


class CliTests(unittest.TestCase):
    def test_cli_requires_an_input(self):
        result = subprocess.run(
            [sys.executable, str(PROBE_ROOT / "scripts" / "analyze_soak.py")],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(result.returncode, 2)
        self.assertIn("at least one of", result.stderr)

    def test_cli_writes_json_and_markdown(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            host_path = root / "host.log"
            host_path.write_text(HOST_LOG, encoding="utf-8")
            device_path = root / "device.json"
            device_path.write_text(json.dumps(DEVICE_LOG), encoding="utf-8")
            cpu_path = root / "cpu.log"
            cpu_path.write_text(CPU_LOG, encoding="utf-8")
            json_out = root / "soak.json"
            markdown_out = root / "soak.md"
            result = subprocess.run(
                [
                    sys.executable,
                    str(PROBE_ROOT / "scripts" / "analyze_soak.py"),
                    "--host-log",
                    str(host_path),
                    "--device-log",
                    str(device_path),
                    "--cpu-log",
                    str(cpu_path),
                    "--observed-seconds",
                    "3600",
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
            summary = json.loads(json_out.read_text(encoding="utf-8"))
            self.assertEqual(summary["schema"], soak.SCHEMA)
            self.assertIn("Gate 4A soak", markdown_out.read_text(encoding="utf-8"))


class CumulativeCounterTests(unittest.TestCase):
    """`rej=` / `backlog=` / `usbTimeout=` / `bulkErrors=` are session counters.

    `BridgeSession.cpp` prints them accumulated since the session started, so
    summing the raw values reports 5 + 10 + 15 = 30 for a session that only
    ever rejected 15 frames.
    """

    @staticmethod
    def host_line(rejected, backlog, timeouts=0, bulk_errors=0):
        return (
            f"[link 1] state=streaming rx=1024B tx=4096B sent=100/100 "
            f"rej={rejected}(idr=0 inv=0 oth=0) backlog={backlog} "
            f"usbTimeout={timeouts} pending=0B bulkErrors={bulk_errors} "
            f"profile=h264 1920x1200@120"
        )

    def test_increasing_counters_are_delta_summed(self):
        self.assertEqual(soak.cumulative_counter_total([5, 10, 15]), 15.0)
        self.assertEqual(soak.cumulative_counter_total([7, 14, 21]), 21.0)

    def test_raw_sum_would_have_been_wrong(self):
        self.assertNotEqual(soak.cumulative_counter_total([5, 10, 15]), 30.0)
        self.assertNotEqual(soak.cumulative_counter_total([7, 14, 21]), 42.0)

    def test_reconnect_reset_counts_the_new_session(self):
        # 0 -> 5 -> 10, then a reconnect restarts at 2 -> 3.
        self.assertEqual(soak.cumulative_counter_total([0, 5, 10, 2, 3]), 13.0)

    def test_single_sample_is_its_own_total(self):
        self.assertEqual(soak.cumulative_counter_total([15]), 15.0)
        self.assertEqual(soak.cumulative_counter_total([]), 0.0)

    def test_summary_totals_from_three_increasing_log_lines(self):
        text = "\n".join(
            self.host_line(rejected, backlog)
            for rejected, backlog in ((5, 7), (10, 14), (15, 21))
        )
        result = soak.SoakResult()
        result.host_samples = soak.parse_host_log(text)
        self.assertEqual(len(result.host_samples), 3)
        summary = soak.summarize(result)
        self.assertEqual(summary["drop_rate"]["host_frames_rejected_total"], 15.0)
        self.assertEqual(
            summary["drop_rate"]["host_frames_dropped_backlog_total"], 21.0
        )
        self.assertIn("cumulative", summary["drop_rate"]["counter_semantics"])


class RssSlopeTimestampTests(unittest.TestCase):
    """The RSS slope must use real elapsed time, never "1 sample per second"."""

    @staticmethod
    def cpu_result(samples):
        result = soak.SoakResult()
        result.cpu_samples = samples
        return result

    def test_iso8601_timestamps_span_four_minutes(self):
        samples = [
            {"ts": "2026-12-06T12:00:00Z", "cpu_pct": 10.0, "rss_kb": 100.0},
            {"ts": "2026-12-06T12:01:00Z", "cpu_pct": 10.0, "rss_kb": 200.0},
            {"ts": "2026-12-06T12:02:00Z", "cpu_pct": 10.0, "rss_kb": 300.0},
            {"ts": "2026-12-06T12:03:00Z", "cpu_pct": 10.0, "rss_kb": 400.0},
            {"ts": "2026-12-06T12:04:00Z", "cpu_pct": 10.0, "rss_kb": 500.0},
        ]
        summary = soak.summarize(self.cpu_result(samples))
        self.assertAlmostEqual(
            summary["memory_trend"]["rss_slope_kb_per_min"], 100.0, places=6
        )

    def test_iso8601_with_offset_is_normalised(self):
        samples = [
            {"ts": "2026-12-06T20:00:00+08:00", "cpu_pct": 1.0, "rss_kb": 100.0},
            {"ts": "2026-12-06T20:02:00+08:00", "cpu_pct": 1.0, "rss_kb": 300.0},
        ]
        summary = soak.summarize(self.cpu_result(samples))
        self.assertAlmostEqual(
            summary["memory_trend"]["rss_slope_kb_per_min"], 100.0, places=6
        )

    def test_numeric_seconds_timestamps(self):
        samples = [
            {"ts": 0.0, "cpu_pct": 1.0, "rss_kb": 1000.0},
            {"ts": 60.0, "cpu_pct": 1.0, "rss_kb": 1100.0},
            {"ts": 120.0, "cpu_pct": 1.0, "rss_kb": 1200.0},
        ]
        summary = soak.summarize(self.cpu_result(samples))
        self.assertAlmostEqual(
            summary["memory_trend"]["rss_slope_kb_per_min"], 100.0, places=6
        )

    def test_numeric_seconds_are_not_treated_as_minutes(self):
        """100 KiB over 60 s must be 100 KiB/min, not 360000 KiB/min."""
        samples = [
            {"ts": 0.0, "cpu_pct": 1.0, "rss_kb": 500.0},
            {"ts": 60.0, "cpu_pct": 1.0, "rss_kb": 600.0},
        ]
        summary = soak.summarize(self.cpu_result(samples))
        slope = summary["memory_trend"]["rss_slope_kb_per_min"]
        self.assertAlmostEqual(slope, 100.0, places=6)
        self.assertNotAlmostEqual(slope, 360000.0, places=3)

    def test_unparseable_timestamps_yield_null_and_a_note(self):
        samples = [
            {"ts": "not-a-timestamp", "cpu_pct": 1.0, "rss_kb": 100.0},
            {"ts": "also-not", "cpu_pct": 1.0, "rss_kb": 200.0},
        ]
        summary = soak.summarize(self.cpu_result(samples))
        self.assertIsNone(summary["memory_trend"]["rss_slope_kb_per_min"])
        self.assertTrue(
            any("unparseable" in note for note in summary["notes"]), summary["notes"]
        )

    def test_missing_timestamps_yield_null_and_a_note(self):
        samples = [
            {"ts": None, "cpu_pct": 1.0, "rss_kb": 100.0},
            {"ts": None, "cpu_pct": 1.0, "rss_kb": 200.0},
        ]
        summary = soak.summarize(self.cpu_result(samples))
        self.assertIsNone(summary["memory_trend"]["rss_slope_kb_per_min"])
        self.assertTrue(any("rss slope" in note for note in summary["notes"]))

    def test_mixed_timestamp_formats_yield_null_and_a_note(self):
        samples = [
            {"ts": "2026-12-06T12:00:00Z", "cpu_pct": 1.0, "rss_kb": 100.0},
            {"ts": 60.0, "cpu_pct": 1.0, "rss_kb": 200.0},
        ]
        summary = soak.summarize(self.cpu_result(samples))
        self.assertIsNone(summary["memory_trend"]["rss_slope_kb_per_min"])
        self.assertTrue(any("mix" in note for note in summary["notes"]))

    def test_zero_span_yields_null_and_a_note(self):
        samples = [
            {"ts": 100.0, "cpu_pct": 1.0, "rss_kb": 100.0},
            {"ts": 100.0, "cpu_pct": 1.0, "rss_kb": 200.0},
        ]
        summary = soak.summarize(self.cpu_result(samples))
        self.assertIsNone(summary["memory_trend"]["rss_slope_kb_per_min"])
        self.assertTrue(any("zero-second" in note for note in summary["notes"]))

    def test_single_sample_yields_null_and_a_note(self):
        samples = [{"ts": 0.0, "cpu_pct": 1.0, "rss_kb": 100.0}]
        summary = soak.summarize(self.cpu_result(samples))
        self.assertIsNone(summary["memory_trend"]["rss_slope_kb_per_min"])
        self.assertTrue(any("at least 2" in note for note in summary["notes"]))


if __name__ == "__main__":
    unittest.main()
