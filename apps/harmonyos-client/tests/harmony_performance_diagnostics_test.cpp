#include "harmony_performance_diagnostics.hpp"

#include <cmath>
#include <cstdio>
#include <string>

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

using deskmate::device::HarmonyPerformanceDiagnostics;
using deskmate::platform::RecoveryRequestSource;

void test_synthetic_windows_and_idle_zero() {
  HarmonyPerformanceDiagnostics diagnostics(1000);
  diagnostics.ObserveGeneration(1, 100);
  diagnostics.ObserveStream(7, 100);
  diagnostics.ObserveReceive(2, 100);
  diagnostics.ObserveSubmit(1, 100);
  diagnostics.ObserveRender(0, 100);
  diagnostics.ObserveKeyframes(1, 100);
  diagnostics.ObserveMftCongestion(0, 100);
  diagnostics.ObserveIdrReject(0, 100);
  diagnostics.ObserveUnrecoverable(0, 100);

  const auto receive = diagnostics.receive();
  CHECK(receive.cumulative == 2);
  CHECK(receive.window_delta == 2);
  CHECK(receive.window_elapsed_ns == 0);

  diagnostics.ObserveReceive(2, 1100);
  const auto boundary = diagnostics.receive();
  CHECK(boundary.window_delta == 0);
  CHECK(boundary.last_completed_window_delta == 2);
  CHECK(boundary.window_started_ns == 1100);
  CHECK(boundary.window_elapsed_ns == 0);

  diagnostics.ObserveReceive(3, 1600);
  diagnostics.ObserveReceive(3, 2600);
  const auto crossed = diagnostics.receive();
  CHECK(crossed.window_delta == 0);
  CHECK(crossed.last_completed_window_delta == 1);
  CHECK(crossed.window_started_ns == 2100);

  diagnostics.ObserveReceive(3, 3600);
  const auto idle = diagnostics.receive();
  CHECK(idle.window_delta == 0);
  CHECK(idle.last_completed_window_delta == 0);
  CHECK(std::fabs(deskmate::platform::compute_window_fps(
                      diagnostics.render().window_delta,
                      diagnostics.render().window_elapsed_ns)) < 0.0001);
}

void test_rollback_and_stream_reset() {
  HarmonyPerformanceDiagnostics diagnostics(1000);
  diagnostics.ObserveGeneration(1, 100);
  diagnostics.ObserveStream(3, 100);
  diagnostics.ObserveReceive(10, 100);
  diagnostics.ObserveUdpBytes(1000, 800, 200, 100);

  diagnostics.ObserveReceive(8, 500);
  const auto rollback = diagnostics.receive();
  CHECK(rollback.cumulative == 8);
  CHECK(rollback.window_delta == 0);
  CHECK(rollback.rollback_detected);
  CHECK(rollback.rollback_count == 1);
  CHECK(rollback.epoch == 3);

  diagnostics.ObserveReceive(12, 700);
  diagnostics.ObserveStream(4, 800);
  const auto stream = diagnostics.receive();
  CHECK(stream.cumulative == 12);
  CHECK(stream.window_delta == 0);
  CHECK(stream.window_started_ns == 800);
  CHECK(stream.epoch == 4);
  const auto udp = diagnostics.udp_bytes();
  CHECK(udp.cumulative == 1000);
  CHECK(udp.window_delta == 0);

  diagnostics.ObserveGeneration(2, 900);
  const auto generation = diagnostics.receive();
  CHECK(generation.cumulative == 0);
  CHECK(generation.window_delta == 0);
  CHECK(diagnostics.udp_bytes_total() == 0);
}

void test_transport_accounting_and_json() {
  HarmonyPerformanceDiagnostics diagnostics(1000);
  diagnostics.ObserveGeneration(4, 100);
  diagnostics.ObserveStream(9, 100);
  diagnostics.ObserveUdpBytes(1500, 1200, 300, 100);
  diagnostics.ObserveUdpDatagrams(8, 7);
  diagnostics.ObserveTcpBytes(2400, 3200, 3, 100);
  diagnostics.ObserveTargetBitrateKbps(25000);
  diagnostics.ObserveMeasuredRxBytes(4700, 100);
  diagnostics.ObserveMeasuredRxBytes(4700, 600);
  diagnostics.ObserveLanBitrateKbps(18800);
  diagnostics.ObserveKeyframes(2, 600);
  diagnostics.ObserveIdrReject(4, 600);
  diagnostics.ObserveUnrecoverable(1, 600);

  const auto udp = diagnostics.udp_bytes();
  const auto data = diagnostics.udp_data_bytes();
  const auto fec = diagnostics.udp_fec_bytes();
  CHECK(udp.cumulative == data.cumulative + fec.cumulative);
  CHECK(udp.cumulative == 1500);
  CHECK(diagnostics.tcp_video_bytes_total() == 2400);
  CHECK(diagnostics.tcp_total_bytes_total() == 3200);
  CHECK(diagnostics.tcp_fallback_frames_total() == 3);
  CHECK(diagnostics.target_bitrate_kbps() == 25000);
  CHECK(diagnostics.target_bitrate_source() == "configured_max");
  CHECK(diagnostics.measured_rx_bitrate_kbps() > 0.0);

  diagnostics.ObserveRecoveryRequest(RecoveryRequestSource::PeerRequest, 11,
                                     200);
  diagnostics.ObserveRecoveryCompletion(11, 250);
  diagnostics.ObserveRecoveryRequest(RecoveryRequestSource::Congestion, 12,
                                     300);
  diagnostics.ObserveRecoveryRequest(RecoveryRequestSource::QueueOverflow, 13,
                                     400);
  diagnostics.ObserveRecoveryCompletion(13, 550);
  diagnostics.NoteDisconnect("lan_poll_error", 4, 4, 123456789);
  diagnostics.NoteReconnectAttempt("lan_user", 600'000'000);
  diagnostics.NoteReconnectCompleted(1'100'000'000);

  const std::string json = diagnostics.ToJson(1100);
  CHECK(json.find("\"streamId\":9") != std::string::npos);
  CHECK(json.find("\"generation\":4") != std::string::npos);
  CHECK(json.find("\"udpBytes\":1500") != std::string::npos);
  CHECK(json.find("\"udpDataBytes\":1200") != std::string::npos);
  CHECK(json.find("\"udpFecBytes\":300") != std::string::npos);
  CHECK(json.find("\"tcpVideoBytes\":2400") != std::string::npos);
  CHECK(json.find("\"tcpTotalBytes\":3200") != std::string::npos);
  CHECK(json.find("\"tcpFallbackFrames\":3") != std::string::npos);
  CHECK(json.find("\"targetBitrateKbps\":25000") != std::string::npos);
  CHECK(json.find("\"targetBitrateSource\":\"configured_max\"") !=
        std::string::npos);
  CHECK(json.find("\"kf\":{\"cumulative\":2,\"window\":0,"
                  "\"lastCompletedWindow\":2") != std::string::npos);
  CHECK(json.find("\"idrReject\":{\"cumulative\":4") != std::string::npos);
  CHECK(json.find("\"unrec\":{\"cumulative\":1") != std::string::npos);
  CHECK(json.find("\"requests\":3") != std::string::npos);
  CHECK(json.find("\"peerRequests\":1") != std::string::npos);
  CHECK(json.find("\"congestionRequests\":1") != std::string::npos);
  CHECK(json.find("\"clientRequests\":1") != std::string::npos);
  CHECK(json.find("\"completed\":2") != std::string::npos);
  CHECK(json.find("\"superseded\":1") != std::string::npos);
  CHECK(json.find("\"lastWaitNs\":150") != std::string::npos);
  CHECK(json.find("\"reason\":\"lan_poll_error\"") != std::string::npos);
  CHECK(json.find("\"generation\":4,\"linkId\":4") != std::string::npos);
  CHECK(json.find("\"attempts\":1,\"completed\":1,"
                  "\"lastDurationMs\":500") != std::string::npos);
  CHECK(json.find("\"lastSource\":\"lan_user\"") != std::string::npos);
}

void test_known_decoder_rebuild_vs_genuine_rollback() {
  HarmonyPerformanceDiagnostics diagnostics(1000);
  diagnostics.ObserveGeneration(1, 100);
  diagnostics.ObserveStream(7, 100);
  diagnostics.ObserveSubmit(300, 200);
  diagnostics.ObserveRender(298, 200);
  diagnostics.ObserveKeyframes(5, 200);
  diagnostics.ObserveIdrReject(2, 200);

  // Known new-instance rebuild rebases decoder-owned counters without
  // fabricating a rollback.
  diagnostics.ObserveDecoderRebuild(2, 500);
  diagnostics.ObserveSubmit(0, 500);
  diagnostics.ObserveRender(0, 500);
  diagnostics.ObserveKeyframes(0, 500);
  diagnostics.ObserveIdrReject(2, 500);
  diagnostics.ObserveSubmit(1, 600);
  diagnostics.ObserveRender(1, 600);
  diagnostics.ObserveKeyframes(1, 600);
  CHECK(!diagnostics.submit().rollback_detected);
  CHECK(diagnostics.submit().rollback_count == 0);
  CHECK(diagnostics.submit().window_delta == 1);
  CHECK(!diagnostics.render().rollback_detected);
  CHECK(diagnostics.render().rollback_count == 0);
  CHECK(diagnostics.render().window_delta == 1);
  CHECK(!diagnostics.keyframes().rollback_detected);
  CHECK(diagnostics.keyframes().rollback_count == 0);
  CHECK(!diagnostics.idr_reject().rollback_detected);
  CHECK(diagnostics.idr_reject().rollback_count == 0);

  // Genuine unexpected decrease without ObserveDecoderRebuild still triggers
  // CounterWindow rollback detection.
  diagnostics.ObserveSubmit(10, 700);
  diagnostics.ObserveSubmit(3, 800);
  CHECK(diagnostics.submit().rollback_detected);
  CHECK(diagnostics.submit().rollback_count == 1);
}

}  // namespace

int main() {
  test_synthetic_windows_and_idle_zero();
  test_rollback_and_stream_reset();
  test_transport_accounting_and_json();
  test_known_decoder_rebuild_vs_genuine_rollback();
  if (failures != 0) {
    std::fprintf(stderr, "%d Harmony performance diagnostic test(s) failed\n",
                 failures);
    return 1;
  }
  std::puts("all Harmony performance diagnostic tests passed");
  return 0;
}
