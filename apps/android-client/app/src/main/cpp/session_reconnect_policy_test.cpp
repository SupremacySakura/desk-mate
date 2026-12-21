// Host-side unit test for Android session_reconnect_policy.hpp and
// DecoderJitterTracker in video_decoder.hpp.

#include "session_reconnect_policy.hpp"
#include "video_decoder.hpp"

#include <cstdio>

namespace {

int failures = 0;

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,    \
                   #condition);                                                \
      ++failures;                                                              \
      return;                                                                  \
    }                                                                          \
  } while (false)

void test_render_stall_backoff_cap_and_reset() {
  using deskmate::android::kMaxConsecutiveRenderStallRecoveries;
  using deskmate::android::RenderStallDecision;
  using deskmate::android::RenderStallRecoveryPolicy;
  using deskmate::android::RenderStallTimeoutMsForAttempt;

  CHECK(RenderStallTimeoutMsForAttempt(0) == 1500);
  CHECK(RenderStallTimeoutMsForAttempt(1) == 3000);
  CHECK(RenderStallTimeoutMsForAttempt(2) == 5000);
  CHECK(RenderStallTimeoutMsForAttempt(9) == 5000);

  RenderStallRecoveryPolicy policy;
  policy.Reset(1000, 10, 10, /*reset_consecutive=*/true);

  // Static desktop (no new frames received) must never trigger recovery.
  CHECK(policy.Evaluate(10000, 10, 10) == RenderStallDecision::None);

  // Attempt 1: 1500ms backoff.
  CHECK(policy.Evaluate(10100, 11, 10) == RenderStallDecision::None);
  CHECK(policy.Evaluate(11499, 12, 10) == RenderStallDecision::None);
  CHECK(policy.Evaluate(11500, 13, 10) == RenderStallDecision::RecoverDecoder);
  policy.NoteRecoveryTriggered(11500, 13, 10);
  CHECK(policy.consecutive_recoveries() == 1);

  // Rendering fewer than 5 frames must NOT reset consecutive_recoveries.
  CHECK(policy.Evaluate(11600, 14, 14) == RenderStallDecision::None);
  CHECK(policy.consecutive_recoveries() == 1);
  CHECK(policy.rendered_progress_since_recovery() == 4);

  // Attempt 2: 3000ms backoff.
  CHECK(policy.Evaluate(14599, 20, 14) == RenderStallDecision::None);
  CHECK(policy.Evaluate(14600, 21, 14) == RenderStallDecision::RecoverDecoder);
  policy.NoteRecoveryTriggered(14600, 21, 14);
  CHECK(policy.consecutive_recoveries() == 2);

  // Attempt 3: 5000ms backoff.
  CHECK(policy.Evaluate(19599, 30, 14) == RenderStallDecision::None);
  CHECK(policy.Evaluate(19600, 31, 14) == RenderStallDecision::RecoverDecoder);
  policy.NoteRecoveryTriggered(19600, 31, 14);
  CHECK(policy.consecutive_recoveries() == kMaxConsecutiveRenderStallRecoveries);

  // Cap hit: emits LimitReached exactly once.
  CHECK(policy.Evaluate(19700, 32, 14) == RenderStallDecision::LimitReached);
  CHECK(policy.Evaluate(25000, 40, 14) == RenderStallDecision::None);

  // Rendering >= 5 frames clears consecutive_recoveries and limit_logged.
  CHECK(policy.Evaluate(25100, 41, 18) == RenderStallDecision::None);
  CHECK(policy.consecutive_recoveries() == kMaxConsecutiveRenderStallRecoveries);
  CHECK(policy.Evaluate(25200, 42, 19) == RenderStallDecision::None);
  CHECK(policy.consecutive_recoveries() == 0);
  CHECK(!policy.limit_logged());

  // Stale rx outside 1500ms window must not trigger recovery.
  CHECK(policy.Evaluate(25300, 43, 19) == RenderStallDecision::None);
  CHECK(policy.Evaluate(26801, 43, 19) == RenderStallDecision::None);
}

void test_evaluate_session_rebuild_caps_all_auto_rebuilds() {
  using deskmate::android::EvaluateSessionRebuild;
  using deskmate::android::kMaxSessionRebuilds;

  // Hung up / stop requested always disables rebuild and hold.
  auto stop_dec = EvaluateSessionRebuild(true, true, true, false, false, true, 0);
  CHECK(!stop_dec.rebuild && !stop_dec.enter_disconnected_hold);
  auto hup_dec = EvaluateSessionRebuild(true, true, true, false, true, false, 0);
  CHECK(!hup_dec.rebuild && !hup_dec.enter_disconnected_hold);

  // User-initiated reconnect bypasses auto rebuild counter.
  auto user_dec = EvaluateSessionRebuild(true, false, false, true, false, false,
                                         kMaxSessionRebuilds);
  CHECK(user_dec.rebuild && !user_dec.hit_limit && user_dec.sleep_ms == 0);
  CHECK(user_dec.next_rebuilds == kMaxSessionRebuilds);

  // Non-I/O handshake failure increments rebuilds and hits cap at 5.
  int rebuilds = 0;
  for (int i = 0; i < kMaxSessionRebuilds; ++i) {
    auto d = EvaluateSessionRebuild(true, false, /*is_io_failure=*/false,
                                    /*user_initiated_reconnect=*/false,
                                    /*hung_up=*/false, /*stop_requested=*/false,
                                    rebuilds);
    CHECK(d.rebuild && !d.hit_limit && !d.enter_disconnected_hold);
    CHECK(d.sleep_ms == 400);
    CHECK(d.next_rebuilds == i + 1);
    rebuilds = d.next_rebuilds;
  }
  auto capped = EvaluateSessionRebuild(true, false, false, false, false, false,
                                       rebuilds);
  CHECK(!capped.rebuild && capped.hit_limit && capped.enter_disconnected_hold);
  CHECK(capped.next_rebuilds == kMaxSessionRebuilds);
}

void test_decoder_jitter_tracker_5s_and_active_windows() {
  deskmate::android::DecoderJitterTracker tracker;
  tracker.Reset(60.0);  // ideal interval ~16.67ms

  constexpr std::int64_t kMs = 1'000'000LL;
  tracker.OnPush(0);
  tracker.OnPush(20 * kMs);
  tracker.OnPush(60 * kMs);   // 40ms gap -> 2x push jitter
  tracker.OnPush(120 * kMs);  // 60ms gap -> 3x push jitter (+ 2x)

  CHECK(!tracker.OnOutput(0));
  CHECK(!tracker.OnOutput(17 * kMs));
  CHECK(!tracker.OnOutput(55 * kMs));   // 38ms gap -> 2x out jitter
  CHECK(!tracker.OnOutput(120 * kMs));  // 65ms gap -> 3x out jitter (+ 2x)

  auto active = tracker.snapshot();
  CHECK(active.push_jitter_3x_frames == 0);
  CHECK(active.out_jitter_3x_frames == 0);
  CHECK(active.win_push_jitter_2x_frames == 2);
  CHECK(active.win_push_jitter_3x_frames == 1);
  CHECK(active.win_out_jitter_2x_frames == 2);
  CHECK(active.win_out_jitter_3x_frames == 1);

  // Rolling past 5s promotes active window to completed snapshot.
  CHECK(tracker.OnOutput(5100 * kMs));  // 4980ms gap -> another 3x out jitter
  auto rolled = tracker.snapshot();
  CHECK(rolled.push_jitter_2x_frames == 2);
  CHECK(rolled.push_jitter_3x_frames == 1);
  CHECK(rolled.out_jitter_2x_frames == 3);
  CHECK(rolled.out_jitter_3x_frames == 2);
  CHECK(rolled.win_frames == 0);
  CHECK(rolled.win_out_jitter_3x_frames == 0);
  CHECK(rolled.win_push_jitter_3x_frames == 0);
}

}  // namespace

int main() {
  test_render_stall_backoff_cap_and_reset();
  test_evaluate_session_rebuild_caps_all_auto_rebuilds();
  test_decoder_jitter_tracker_5s_and_active_windows();
  if (failures != 0) {
    std::fprintf(stderr, "%d Android session reconnect policy test(s) failed\n",
                 failures);
    return 1;
  }
  std::puts("all Android session reconnect policy tests passed");
  return 0;
}
