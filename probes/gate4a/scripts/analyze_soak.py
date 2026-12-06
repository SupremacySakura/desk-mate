#!/usr/bin/env python3
"""Gate 4A software stage timing and 1 h 120 Hz soak log collector/parser.

The parser is intentionally log-format driven, not product-code driven: it
reads what the Host bridge and the device HUD already emit, so a soak run needs
no new instrumentation in unrelated host paths.

Supported inputs
----------------
* Host bridge status lines (``apps/macos-host/Sources/BridgeSession.cpp``):
  ``[link 1] state=streaming rx=123B tx=456B sent=10/12 rej=0(idr=0 inv=0
  oth=0) backlog=0 usbTimeout=0 pending=0B bulkErrors=0 profile=h264
  1920x1200@120``
* Device diagnostic JSON snapshots (HarmonyOS ``device_engine.cpp`` /
  Android ``jni_bridge.cpp``): ``rxFps``, ``renderFps`` / ``rdFps`` /
  ``decoderRendered``, ``dropRate`` / ``dropRatePct``, ``bitrate`` /
  ``bitrateMbps``, ``linkRttMs``, ``decodeAvgMs``, ``battery`` /
  ``batteryLevel``, plus the raw counter fields (``framesReceived``,
  ``decoderRendered``, ``framesDropped``, ``decoderDropped``, ``rxBytes``).
* Host CPU/RSS samples (``ps -o %cpu=,rss= -p <pid>`` style lines or a
  ``{"ts": ..., "cpu_pct": ..., "rss_kb": ...}`` JSON list).

Output
------
A structured stability summary with P50/P95/P99 for every stage metric, FPS
stability, drop rate and the memory trend (first/last/peak RSS plus the linear
slope in KiB/min). A soak that did not cover the requested duration is reported
as ``NOT_EVALUATED`` rather than silently shortened.
"""

from __future__ import annotations

import argparse
import json
import math
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable, Sequence

SCHEMA = "deskmate.gate4a.soak.v1"
STATE_NOT_EVALUATED = "NOT_EVALUATED"
STATE_EVALUATED = "EVALUATED"

HOST_LINE = re.compile(
    r"state=(?P<state>\S+)\s+"
    r"rx=(?P<rx>\d+)B\s+"
    r"tx=(?P<tx>\d+)B\s+"
    r"sent=(?P<sent>\d+)/(?P<submitted>\d+)\s+"
    r"rej=(?P<rejected>\d+)\("
    r"idr=(?P<idr>\d+)\s+inv=(?P<inv>\d+)\s+oth=(?P<oth>\d+)\)\s+"
    r"backlog=(?P<backlog>\d+)\s+"
    r"usbTimeout=(?P<usb_timeout>\d+)\s+"
    r"pending=(?P<pending>\d+)B\s+"
    r"bulkErrors=(?P<bulk_errors>\d+)"
)
HOST_PROFILE = re.compile(r"profile=(?P<profile>\S+(?:\s+\S+)?)")
TIMESTAMP = re.compile(r"^(?P<ts>\d{4}-\d{2}-\d{2}[T ]\d{2}:\d{2}:\d{2}(?:[.,]\d+)?)")
CPU_LINE = re.compile(
    r"^(?:(?P<ts>\S+)\s+)?cpu=(?P<cpu>[-0-9.]+)%?\s+rss=(?P<rss>\d+)(?:KB|kb|kB)?"
)


def nearest_rank(sorted_values: Sequence[float], quantile: float) -> float:
    if not sorted_values:
        return 0.0
    if not 0.0 <= quantile <= 1.0:
        raise ValueError(f"quantile must be in [0, 1], got {quantile}")
    rank = max(1, math.ceil(quantile * len(sorted_values)))
    return sorted_values[min(rank - 1, len(sorted_values) - 1)]


@dataclass
class MetricSummary:
    samples: list[float] = field(default_factory=list)

    def add(self, value: float) -> None:
        self.samples.append(float(value))

    def to_json(self) -> dict:
        values = sorted(self.samples)
        if not values:
            return {"samples": 0, "p50": None, "p95": None, "p99": None,
                    "min": None, "max": None, "mean": None}
        return {
            "samples": len(values),
            "p50": round(nearest_rank(values, 0.50), 6),
            "p95": round(nearest_rank(values, 0.95), 6),
            "p99": round(nearest_rank(values, 0.99), 6),
            "min": round(values[0], 6),
            "max": round(values[-1], 6),
            "mean": round(sum(values) / len(values), 6),
        }


@dataclass
class HostSample:
    state: str
    rx_bytes: int
    tx_bytes: int
    frames_sent: int
    frames_submitted: int
    frames_rejected: int
    frames_dropped_backlog: int
    write_timeouts: int
    pending_video_bytes: int
    bulk_errors: int
    profile: str = ""
    timestamp: str = ""


@dataclass
class SoakResult:
    host_samples: list[HostSample] = field(default_factory=list)
    device_samples: list[dict] = field(default_factory=list)
    cpu_samples: list[dict] = field(default_factory=list)
    notes: list[str] = field(default_factory=list)


def parse_host_log(text: str) -> list[HostSample]:
    samples: list[HostSample] = []
    for line in text.splitlines():
        match = HOST_LINE.search(line)
        if match is None:
            continue
        profile_match = HOST_PROFILE.search(line)
        timestamp_match = TIMESTAMP.match(line.strip())
        samples.append(
            HostSample(
                state=match.group("state"),
                rx_bytes=int(match.group("rx")),
                tx_bytes=int(match.group("tx")),
                frames_sent=int(match.group("sent")),
                frames_submitted=int(match.group("submitted")),
                frames_rejected=int(match.group("rejected")),
                frames_dropped_backlog=int(match.group("backlog")),
                write_timeouts=int(match.group("usb_timeout")),
                pending_video_bytes=int(match.group("pending")),
                bulk_errors=int(match.group("bulk_errors")),
                profile=profile_match.group("profile").strip() if profile_match else "",
                timestamp=timestamp_match.group("ts") if timestamp_match else "",
            )
        )
    return samples


def _pick(payload: dict, *names: str):
    for name in names:
        if name in payload and payload[name] is not None:
            return payload[name]
    return None


def parse_device_log(text: str) -> list[dict]:
    """Accept JSON lines, a JSON array, or a single JSON snapshot object."""
    stripped = text.strip()
    if not stripped:
        return []
    samples: list[dict] = []
    try:
        payload = json.loads(stripped)
    except json.JSONDecodeError:
        for line in stripped.splitlines():
            line = line.strip()
            if not line:
                continue
            try:
                item = json.loads(line)
            except json.JSONDecodeError:
                continue
            if isinstance(item, dict):
                samples.append(item)
        return samples
    if isinstance(payload, list):
        return [item for item in payload if isinstance(item, dict)]
    if isinstance(payload, dict):
        inner = payload.get("samples") or payload.get("snapshots")
        if isinstance(inner, list):
            return [item for item in inner if isinstance(item, dict)]
        return [payload]
    raise ValueError("device log must be JSON objects, a JSON array, or JSON lines")


def parse_cpu_log(text: str) -> list[dict]:
    samples: list[dict] = []
    stripped = text.strip()
    if stripped.startswith("[") or stripped.startswith("{"):
        try:
            payload = json.loads(stripped)
        except json.JSONDecodeError:
            payload = None
        if payload is not None:
            items = payload if isinstance(payload, list) else payload.get("samples", [])
            for item in items:
                if isinstance(item, dict) and "rss_kb" in item:
                    samples.append(
                        {
                            "ts": item.get("ts"),
                            "cpu_pct": float(item.get("cpu_pct", 0.0)),
                            "rss_kb": float(item["rss_kb"]),
                        }
                    )
            if samples:
                return samples
    for line in stripped.splitlines():
        match = CPU_LINE.match(line.strip())
        if match is None:
            continue
        samples.append(
            {
                "ts": match.group("ts"),
                "cpu_pct": float(match.group("cpu")),
                "rss_kb": float(match.group("rss")),
            }
        )
    return samples


def _rate_from_counters(samples: Sequence[dict], counter: str, elapsed_key: str = "elapsed_ms"):
    """Derive a per-second rate from monotonic counters when FPS is absent."""
    rates: list[float] = []
    previous = None
    previous_elapsed = None
    for sample in samples:
        value = _pick(sample, counter)
        elapsed = _pick(sample, elapsed_key, "ts_ms", "timestamp_ms")
        if value is None:
            continue
        value = float(value)
        if previous is not None and elapsed is not None and previous_elapsed is not None:
            delta = value - previous
            span = float(elapsed) - float(previous_elapsed)
            if delta >= 0 and span > 0:
                rates.append(delta * 1000.0 / span)
        previous = value
        previous_elapsed = float(elapsed) if elapsed is not None else None
    return rates


def _linear_slope_per_minute(points: Sequence[tuple[float, float]]) -> float | None:
    if len(points) < 2:
        return None
    mean_x = sum(x for x, _ in points) / len(points)
    mean_y = sum(y for _, y in points) / len(points)
    numerator = sum((x - mean_x) * (y - mean_y) for x, y in points)
    denominator = sum((x - mean_x) ** 2 for x, _ in points)
    if denominator == 0:
        return None
    return numerator / denominator * 60.0


def summarize(result: SoakResult, required_seconds: float | None = None,
              observed_seconds: float | None = None) -> dict:
    host = result.host_samples
    device = result.device_samples

    metrics: dict[str, MetricSummary] = {
        name: MetricSummary()
        for name in (
            "rx_fps",
            "render_fps",
            "drop_rate_pct",
            "bitrate_mbps",
            "link_rtt_ms",
            "decode_avg_ms",
            "battery_pct",
            "host_cpu_pct",
            "host_rss_kb",
            "host_pending_video_bytes",
            "host_write_timeouts",
            "host_bulk_errors",
        )
    }

    for sample in device:
        rx_fps = _pick(sample, "rxFps", "rx_fps")
        if rx_fps is not None:
            metrics["rx_fps"].add(float(rx_fps))
        render_fps = _pick(sample, "renderFps", "rdFps", "render_fps", "fps")
        if render_fps is not None:
            metrics["render_fps"].add(float(render_fps))
        drop_rate = _pick(sample, "dropRate", "dropRatePct", "drop_rate_pct")
        if drop_rate is not None:
            metrics["drop_rate_pct"].add(float(drop_rate))
        bitrate = _pick(sample, "bitrate", "bitrateMbps", "bitrate_mbps")
        if bitrate is not None:
            metrics["bitrate_mbps"].add(float(bitrate))
        rtt = _pick(sample, "linkRttMs", "link_rtt_ms")
        if rtt is not None and float(rtt) >= 0:
            metrics["link_rtt_ms"].add(float(rtt))
        decode = _pick(sample, "decodeAvgMs", "decode_avg_ms")
        if decode is not None and float(decode) >= 0:
            metrics["decode_avg_ms"].add(float(decode))
        battery = _pick(sample, "battery", "batteryLevel", "battery_pct")
        if battery is not None:
            metrics["battery_pct"].add(float(battery))

    if not metrics["render_fps"].samples:
        metrics["render_fps"].samples.extend(
            _rate_from_counters(device, "decoderRendered")
        )
    if not metrics["rx_fps"].samples:
        metrics["rx_fps"].samples.extend(_rate_from_counters(device, "framesReceived"))

    for sample in result.cpu_samples:
        metrics["host_cpu_pct"].add(float(sample.get("cpu_pct", 0.0)))
        metrics["host_rss_kb"].add(float(sample.get("rss_kb", 0.0)))
    for sample in host:
        metrics["host_pending_video_bytes"].add(float(sample.pending_video_bytes))
        metrics["host_write_timeouts"].add(float(sample.write_timeouts))
        metrics["host_bulk_errors"].add(float(sample.bulk_errors))

    states = [sample.state for sample in host]
    streaming = sum(1 for state in states if state == "streaming")
    state_stability = (streaming / len(states)) if states else None

    drop_rate_from_counters = None
    if device:
        received = sum(
            float(_pick(sample, "framesReceived", "frames_received") or 0)
            for sample in device
        )
        dropped = sum(
            float(_pick(sample, "framesDropped", "decoderDropped") or 0)
            for sample in device
        )
        if received > 0:
            drop_rate_from_counters = round(dropped * 100.0 / received, 6)

    rss_points: list[tuple[float, float]] = []
    for index, sample in enumerate(result.cpu_samples):
        ts = sample.get("ts")
        minutes = index / 60.0
        if isinstance(ts, (int, float)):
            minutes = float(ts) / 60.0
        rss_points.append((minutes, float(sample.get("rss_kb", 0.0))))
    rss_slope = _linear_slope_per_minute(rss_points)

    duration_ok = True
    if required_seconds is not None:
        if observed_seconds is None or observed_seconds + 1e-6 < required_seconds:
            duration_ok = False

    evaluated = bool(host or device) and duration_ok
    summary = {
        "schema": SCHEMA,
        "state": STATE_EVALUATED if evaluated else STATE_NOT_EVALUATED,
        "host_samples": len(host),
        "device_samples": len(device),
        "cpu_samples": len(result.cpu_samples),
        "required_seconds": required_seconds,
        "observed_seconds": observed_seconds,
        "duration_satisfied": duration_ok,
        "metrics": {name: metric.to_json() for name, metric in metrics.items()},
        "fps_stability": {
            "host_state_streaming_ratio": state_stability,
            "host_states": sorted(set(states)),
            "host_last_profile": host[-1].profile if host else "",
            "render_fps": metrics["render_fps"].to_json(),
            "rx_fps": metrics["rx_fps"].to_json(),
        },
        "drop_rate": {
            "reported_p95_pct": metrics["drop_rate_pct"].to_json().get("p95"),
            "from_counters_pct": drop_rate_from_counters,
            "host_frames_rejected_total": sum(
                sample.frames_rejected for sample in host
            ),
            "host_frames_dropped_backlog_total": sum(
                sample.frames_dropped_backlog for sample in host
            ),
        },
        "memory_trend": {
            "rss_first_kb": rss_points[0][1] if rss_points else None,
            "rss_last_kb": rss_points[-1][1] if rss_points else None,
            "rss_peak_kb": max((point[1] for point in rss_points), default=None),
            "rss_slope_kb_per_min": round(rss_slope, 6) if rss_slope is not None else None,
        },
        "notes": result.notes,
    }
    return summary


def render_markdown(summary: dict) -> str:
    lines = [
        "# Gate 4A soak / stage-timing summary",
        "",
        f"- State: `{summary['state']}`",
        f"- Host log samples: `{summary['host_samples']}`",
        f"- Device snapshots: `{summary['device_samples']}`",
        f"- Host CPU/RSS samples: `{summary['cpu_samples']}`",
        f"- Required duration: `{summary['required_seconds']}` s",
        f"- Observed duration: `{summary['observed_seconds']}` s",
        "",
        "## Stage metrics",
        "",
        "| Metric | N | P50 | P95 | P99 | max |",
        "| --- | ---: | ---: | ---: | ---: | ---: |",
    ]
    for name, metric in summary["metrics"].items():
        if metric["samples"] == 0:
            continue
        lines.append(
            f"| {name} | {metric['samples']} | {metric['p50']} | {metric['p95']} | "
            f"{metric['p99']} | {metric['max']} |"
        )
    lines += [
        "",
        "## Stability",
        "",
        f"- Host streaming ratio: `{summary['fps_stability']['host_state_streaming_ratio']}`",
        f"- Host states seen: `{', '.join(summary['fps_stability']['host_states'])}`",
        f"- Last negotiated profile: `{summary['fps_stability']['host_last_profile']}`",
        f"- Drop rate from counters: `{summary['drop_rate']['from_counters_pct']}` %",
        f"- Host frames rejected total: `{summary['drop_rate']['host_frames_rejected_total']}`",
        "",
        "## Memory trend",
        "",
        f"- RSS first/last/peak (KiB): `{summary['memory_trend']['rss_first_kb']}` / "
        f"`{summary['memory_trend']['rss_last_kb']}` / "
        f"`{summary['memory_trend']['rss_peak_kb']}`",
        f"- RSS slope: `{summary['memory_trend']['rss_slope_kb_per_min']}` KiB/min",
        "",
    ]
    for note in summary["notes"]:
        lines.append(f"- Note: {note}")
    if summary["notes"]:
        lines.append("")
    return "\n".join(lines)


def load_inputs(
    host_log: Path | None,
    device_log: Path | None,
    cpu_log: Path | None,
) -> SoakResult:
    result = SoakResult()
    if host_log is not None:
        result.host_samples = parse_host_log(host_log.read_text(encoding="utf-8"))
        if not result.host_samples:
            result.notes.append(
                f"{host_log}: no 'state=... rx=... tx=...' bridge status line parsed"
            )
    if device_log is not None:
        result.device_samples = parse_device_log(device_log.read_text(encoding="utf-8"))
        if not result.device_samples:
            result.notes.append(f"{device_log}: no device JSON snapshot parsed")
    if cpu_log is not None:
        result.cpu_samples = parse_cpu_log(cpu_log.read_text(encoding="utf-8"))
        if not result.cpu_samples:
            result.notes.append(f"{cpu_log}: no cpu=/rss= sample parsed")
    return result


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--host-log", type=Path)
    parser.add_argument("--device-log", type=Path)
    parser.add_argument("--cpu-log", type=Path)
    parser.add_argument("--required-seconds", type=float, default=None)
    parser.add_argument("--observed-seconds", type=float, default=None)
    parser.add_argument("--json-out", type=Path)
    parser.add_argument("--markdown-out", type=Path)
    args = parser.parse_args(argv)

    if not any((args.host_log, args.device_log, args.cpu_log)):
        parser.error("at least one of --host-log / --device-log / --cpu-log is required")

    try:
        result = load_inputs(args.host_log, args.device_log, args.cpu_log)
        summary = summarize(
            result,
            required_seconds=args.required_seconds,
            observed_seconds=args.observed_seconds,
        )
    except (OSError, ValueError, json.JSONDecodeError) as error:
        print(f"soak analysis failed: {error}", file=sys.stderr)
        return 1

    markdown = render_markdown(summary)
    print(markdown)
    if args.json_out is not None:
        args.json_out.write_text(
            json.dumps(summary, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
        )
    if args.markdown_out is not None:
        args.markdown_out.write_text(markdown + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
