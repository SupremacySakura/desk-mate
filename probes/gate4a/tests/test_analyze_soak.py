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
        self.assertEqual(metrics["host_bulk_errors"]["max"], 2.0)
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


if __name__ == "__main__":
    unittest.main()
