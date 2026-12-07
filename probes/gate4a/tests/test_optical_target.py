#!/usr/bin/env python3
"""Contract tests for the Gate 4A optical target's pseudorandom schedule.

The schedule generator lives in ``target/optical-target.html``. These tests
extract and evaluate the real page script with ``node`` when it is available,
so the ADR 0007 non-synchronicity guarantee cannot silently drift away from
what the page actually renders. When ``node`` is missing the tests skip rather
than assert against a re-implementation.
"""

from __future__ import annotations

import json
import shutil
import subprocess
import unittest
from pathlib import Path

PROBE_ROOT = Path(__file__).resolve().parents[1]
TARGET = PROBE_ROOT / "target" / "optical-target.html"

HARNESS = r"""
const fs = require('fs');
// With `node -e`, process.argv[1] is the first user argument.
const html = fs.readFileSync(process.argv[1], 'utf8');
const script = html.match(/<script>([\s\S]*?)<\/script>/)[1];
const pure = script.slice(
  script.indexOf('const DEFAULTS'),
  script.indexOf('const canvas =')
);
const api = new Function(
  pure + '; return { buildSchedule, isHarmonic, DEFAULTS, HARMONIC_GRID_MS,' +
          ' HARMONIC_TOLERANCE_MS };'
)();
const seeds = JSON.parse(process.argv[2]);
const out = { defaults: api.DEFAULTS, grid: api.HARMONIC_GRID_MS,
              tolerance: api.HARMONIC_TOLERANCE_MS, runs: [] };
for (const seed of seeds) {
  const schedule = api.buildSchedule(api.DEFAULTS.transitions, seed);
  out.runs.push({
    seed,
    count: schedule.length,
    harmonic: schedule.filter((item) => api.isHarmonic(item.intervalMs)).length,
    maxAttempts: Math.max(...schedule.map((item) => item.attempts)),
    minInterval: Math.min(...schedule.map((item) => item.intervalMs)),
    maxInterval: Math.max(...schedule.map((item) => item.intervalMs)),
    monotonic: schedule.every((item, index) =>
      index === 0 || item.atMs > schedule[index - 1].atMs),
    polarityAlternates: schedule.every((item, index) =>
      item.polarity === (index % 2 === 0 ? 'white' : 'black')),
    span: schedule[schedule.length - 1].atMs,
    digest: JSON.stringify(schedule),
  });
}
console.log(JSON.stringify(out));
"""


@unittest.skipUnless(shutil.which("node"), "node is required to evaluate the page script")
class OpticalTargetScheduleTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        seeds = [20261130, 1, 7, 42, 2026, 99991, 123456789, 31415926]
        result = subprocess.run(
            ["node", "-e", HARNESS, str(TARGET), json.dumps(seeds)],
            capture_output=True,
            text=True,
            check=False,
        )
        if result.returncode != 0:
            raise AssertionError(f"target script failed: {result.stderr}")
        cls.payload = json.loads(result.stdout)
        cls.seeds = seeds

    def test_default_transition_count_meets_adr_0007(self):
        self.assertGreaterEqual(self.payload["defaults"]["transitions"], 100)
        self.assertEqual(self.payload["defaults"]["transitions"], 120)

    def test_harmonic_grid_covers_60_120_240_hz(self):
        grid = self.payload["grid"]
        self.assertEqual(len(grid), 3)
        self.assertAlmostEqual(grid[0], 1000.0 / 60.0, places=6)
        self.assertAlmostEqual(grid[1], 1000.0 / 120.0, places=6)
        self.assertAlmostEqual(grid[2], 1000.0 / 240.0, places=6)

    def test_no_interval_phase_locks_to_the_display_grid(self):
        for run in self.payload["runs"]:
            self.assertEqual(
                run["harmonic"],
                0,
                f"seed {run['seed']} emitted a phase-locked interval",
            )

    def test_schedule_is_monotonic_and_alternates_polarity(self):
        for run in self.payload["runs"]:
            self.assertTrue(run["monotonic"], f"seed {run['seed']} atMs not monotonic")
            self.assertTrue(
                run["polarityAlternates"],
                f"seed {run['seed']} polarity does not alternate",
            )

    def test_intervals_stay_inside_the_configured_range(self):
        low, high = self.payload["defaults"]["minIntervalMs"], self.payload["defaults"][
            "maxIntervalMs"
        ]
        for run in self.payload["runs"]:
            self.assertGreaterEqual(run["minInterval"], low)
            self.assertLessEqual(run["maxInterval"], high)

    def test_schedule_is_deterministic_per_seed(self):
        result = subprocess.run(
            ["node", "-e", HARNESS, str(TARGET), json.dumps([20261130, 20261130])],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        runs = json.loads(result.stdout)["runs"]
        self.assertEqual(runs[0]["digest"], runs[1]["digest"])

    def test_different_seeds_produce_different_schedules(self):
        digests = {run["digest"] for run in self.payload["runs"]}
        self.assertEqual(len(digests), len(self.seeds))

    def test_every_seed_produces_the_full_transition_count(self):
        for run in self.payload["runs"]:
            self.assertEqual(run["count"], self.payload["defaults"]["transitions"])

    def test_capture_span_is_long_enough_for_a_240fps_run(self):
        # 120 transitions must span well beyond a 10 s capture so a single
        # recording can cover every transition.
        for run in self.payload["runs"]:
            self.assertGreater(run["span"], 10_000.0)


class OpticalTargetStaticTests(unittest.TestCase):
    """Checks that do not need ``node``."""

    def setUp(self):
        self.html = TARGET.read_text(encoding="utf-8")

    def test_target_is_zero_dependency(self):
        for forbidden in ("http://", "https://", "<link", "src="):
            self.assertNotIn(forbidden, self.html)

    def test_target_exposes_the_schedule_for_cross_checking(self):
        self.assertIn("buildSchedule", self.html)
        self.assertIn("export schedule", self.html)
        self.assertIn("deskmate.gate4a.optical-schedule.v1", self.html)

    def test_target_clamps_transitions_to_at_least_100(self):
        self.assertIn("Math.max(100", self.html)

    def test_target_refuses_to_emit_a_phase_locked_schedule(self):
        self.assertIn("no non-harmonic interval found", self.html)


if __name__ == "__main__":
    unittest.main()
