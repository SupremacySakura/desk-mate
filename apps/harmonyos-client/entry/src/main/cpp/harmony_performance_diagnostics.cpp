#include "harmony_performance_diagnostics.hpp"

#include <cmath>
#include <iomanip>
#include <sstream>
#include <string_view>

namespace deskmate::device {
namespace {

std::string JsonEscape(std::string_view input)
{
    std::string out;
    out.reserve(input.size() + 8);
    for (const unsigned char ch : input) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out += kHex[(ch >> 4) & 0x0FU];
                    out += kHex[ch & 0x0FU];
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    return out;
}

const char *JsonBool(bool value)
{
    return value ? "true" : "false";
}

std::string JsonDouble(double value)
{
    if (!std::isfinite(value)) {
        return "0";
    }
    std::ostringstream out;
    out << std::setprecision(9) << value;
    return out.str();
}

double WindowBitrateKbps(
    const platform::CounterWindowSnapshot &snapshot) noexcept
{
    if (snapshot.window_delta == 0 || snapshot.window_elapsed_ns == 0) {
        return 0.0;
    }
    return static_cast<double>(snapshot.window_delta) * 8'000'000.0 /
           static_cast<double>(snapshot.window_elapsed_ns);
}

std::string StageJson(platform::PerformanceStage stage,
                      const platform::CounterWindowSnapshot &counter)
{
    const auto snapshot =
        platform::make_performance_stage_snapshot(stage, counter);
    std::ostringstream out;
    out << "{"
        << "\"stage\":\"" << JsonEscape(snapshot.stage_id) << "\","
        << "\"frames\":" << snapshot.frames << ","
        << "\"windowFrames\":" << snapshot.window_frames << ","
        << "\"windowElapsedNs\":" << snapshot.window_elapsed_ns << ","
        << "\"windowFps\":" << JsonDouble(snapshot.window_fps) << ","
        << "\"epoch\":" << snapshot.epoch << ","
        << "\"rollbackCount\":" << snapshot.rollback_count << ","
        << "\"rollbackDetected\":"
        << JsonBool(snapshot.rollback_detected) << "}";
    return out.str();
}

std::string CounterJson(const platform::CounterWindowSnapshot &counter)
{
    std::ostringstream out;
    out << "{"
        << "\"cumulative\":" << counter.cumulative << ","
        << "\"window\":" << counter.window_delta << ","
        << "\"lastCompletedWindow\":"
        << counter.last_completed_window_delta << ","
        << "\"epoch\":" << counter.epoch << ","
        << "\"rollbackCount\":" << counter.rollback_count << ","
        << "\"rollbackDetected\":" << JsonBool(counter.rollback_detected)
        << "}";
    return out.str();
}

}  // namespace

HarmonyPerformanceDiagnostics::HarmonyPerformanceDiagnostics(
    std::uint64_t window_ns) noexcept
    : receive_(window_ns),
      submit_(window_ns),
      render_(window_ns),
      keyframes_(window_ns),
      mft_congestion_(window_ns),
      idr_reject_(window_ns),
      unrecoverable_(window_ns),
      udp_bytes_(window_ns),
      udp_data_bytes_(window_ns),
      udp_fec_bytes_(window_ns),
      tcp_video_bytes_(window_ns),
      tcp_total_bytes_(window_ns),
      tcp_fallback_frames_(window_ns),
      measured_rx_bytes_(window_ns)
{
}

void HarmonyPerformanceDiagnostics::ObserveStream(
    std::uint64_t video_stream_id, std::uint64_t now_ns)
{
    now_ns_ = now_ns;
    if (video_stream_id == video_stream_id_) {
        return;
    }
    video_stream_id_ = video_stream_id;
    RebaseStreamWindows(now_ns);
}

void HarmonyPerformanceDiagnostics::ObserveGeneration(
    std::uint64_t generation, std::uint64_t now_ns)
{
    now_ns_ = now_ns;
    if (generation == generation_) {
        return;
    }
    generation_ = generation;
    video_stream_id_ = 0;
    ResetForNewGeneration(now_ns);
}

void HarmonyPerformanceDiagnostics::ObserveDecoderRebuild(
    std::uint64_t session_idr_rejects, std::uint64_t now_ns)
{
    now_ns_ = now_ns;
    submit_.rebase(0, now_ns);
    render_.rebase(0, now_ns);
    keyframes_.rebase(0, now_ns);
    idr_reject_.rebase(session_idr_rejects, now_ns);
    last_observed_[kSubmit] = 0;
    last_observed_[kRender] = 0;
    last_observed_[kKeyframes] = 0;
    last_observed_[kIdrReject] = session_idr_rejects;
    decoder_idr_wait_rejects_ = 0;
    decoder_queue_overflow_drops_ = 0;
    decoder_keyframe_superseded_drops_ = 0;
    decoder_jitter_ = DecoderJitterSnapshot{};
}

void HarmonyPerformanceDiagnostics::ResetForNewStream(std::uint64_t now_ns)
{
    now_ns_ = now_ns;
    RebaseStreamWindows(now_ns);
}

platform::CounterWindowSnapshot HarmonyPerformanceDiagnostics::ObserveWindow(
    std::size_t index, platform::CounterWindow &window,
    std::uint64_t cumulative, std::uint64_t now_ns) noexcept
{
    now_ns_ = now_ns;
    last_observed_[index] = cumulative;
    return window.observe(cumulative, now_ns);
}

void HarmonyPerformanceDiagnostics::RebaseStreamWindows(std::uint64_t now_ns)
{
    receive_.rebase(last_observed_[kReceive], now_ns);
    submit_.rebase(last_observed_[kSubmit], now_ns);
    render_.rebase(last_observed_[kRender], now_ns);
    keyframes_.rebase(last_observed_[kKeyframes], now_ns);
    mft_congestion_.rebase(last_observed_[kMftCongestion], now_ns);
    idr_reject_.rebase(last_observed_[kIdrReject], now_ns);
    unrecoverable_.rebase(last_observed_[kUnrecoverable], now_ns);
    udp_bytes_.rebase(last_observed_[kUdpBytes], now_ns);
    udp_data_bytes_.rebase(last_observed_[kUdpDataBytes], now_ns);
    udp_fec_bytes_.rebase(last_observed_[kUdpFecBytes], now_ns);
    tcp_video_bytes_.rebase(last_observed_[kTcpVideoBytes], now_ns);
    tcp_total_bytes_.rebase(last_observed_[kTcpTotalBytes], now_ns);
    tcp_fallback_frames_.rebase(last_observed_[kTcpFallbackFrames], now_ns);
    measured_rx_bytes_.rebase(last_observed_[kMeasuredRxBytes], now_ns);
    recovery_.reset(now_ns);
}

void HarmonyPerformanceDiagnostics::ResetForNewGeneration(std::uint64_t now_ns)
{
    receive_.rebase(0, now_ns);
    submit_.rebase(0, now_ns);
    render_.rebase(0, now_ns);
    keyframes_.rebase(0, now_ns);
    mft_congestion_.rebase(0, now_ns);
    idr_reject_.rebase(0, now_ns);
    unrecoverable_.rebase(0, now_ns);
    udp_bytes_.rebase(0, now_ns);
    udp_data_bytes_.rebase(0, now_ns);
    udp_fec_bytes_.rebase(0, now_ns);
    tcp_video_bytes_.rebase(0, now_ns);
    tcp_total_bytes_.rebase(0, now_ns);
    tcp_fallback_frames_.rebase(0, now_ns);
    measured_rx_bytes_.rebase(0, now_ns);
    last_observed_.fill(0);
    udp_bytes_total_ = 0;
    udp_data_bytes_total_ = 0;
    udp_fec_bytes_total_ = 0;
    udp_datagrams_received_ = 0;
    udp_datagrams_accepted_ = 0;
    tcp_video_bytes_total_ = 0;
    tcp_total_bytes_total_ = 0;
    tcp_fallback_frames_total_ = 0;
    configured_max_bitrate_kbps_ = 0;
    target_bitrate_kbps_ = 0;
    target_bitrate_source_ = "auto";
    lan_bitrate_kbps_ = 0;
    mft_congestion_applicable_ = false;
    decoder_idr_wait_rejects_ = 0;
    decoder_queue_overflow_drops_ = 0;
    decoder_keyframe_superseded_drops_ = 0;
    decoder_jitter_ = DecoderJitterSnapshot{};
    recovery_.reset(now_ns);
}

void HarmonyPerformanceDiagnostics::ObserveReceive(
    std::uint64_t frames, std::uint64_t now_ns)
{
    (void)ObserveWindow(kReceive, receive_, frames, now_ns);
}

void HarmonyPerformanceDiagnostics::ObserveSubmit(
    std::uint64_t frames, std::uint64_t now_ns)
{
    (void)ObserveWindow(kSubmit, submit_, frames, now_ns);
}

void HarmonyPerformanceDiagnostics::ObserveRender(
    std::uint64_t frames, std::uint64_t now_ns)
{
    (void)ObserveWindow(kRender, render_, frames, now_ns);
}

void HarmonyPerformanceDiagnostics::ObserveKeyframes(
    std::uint64_t count, std::uint64_t now_ns)
{
    (void)ObserveWindow(kKeyframes, keyframes_, count, now_ns);
}

void HarmonyPerformanceDiagnostics::ObserveMftCongestion(
    std::uint64_t count, std::uint64_t now_ns)
{
    (void)ObserveWindow(kMftCongestion, mft_congestion_, count, now_ns);
}

void HarmonyPerformanceDiagnostics::ObserveIdrReject(
    std::uint64_t count, std::uint64_t now_ns)
{
    (void)ObserveWindow(kIdrReject, idr_reject_, count, now_ns);
}

void HarmonyPerformanceDiagnostics::ObserveUnrecoverable(
    std::uint64_t count, std::uint64_t now_ns)
{
    (void)ObserveWindow(kUnrecoverable, unrecoverable_, count, now_ns);
}

void HarmonyPerformanceDiagnostics::ObserveUdpBytes(
    std::uint64_t total_bytes, std::uint64_t data_bytes,
    std::uint64_t fec_bytes, std::uint64_t now_ns)
{
    udp_bytes_total_ = total_bytes;
    udp_data_bytes_total_ = data_bytes;
    udp_fec_bytes_total_ = fec_bytes;
    (void)ObserveWindow(kUdpBytes, udp_bytes_, total_bytes, now_ns);
    (void)ObserveWindow(kUdpDataBytes, udp_data_bytes_, data_bytes, now_ns);
    (void)ObserveWindow(kUdpFecBytes, udp_fec_bytes_, fec_bytes, now_ns);
}

void HarmonyPerformanceDiagnostics::ObserveUdpDatagrams(
    std::uint64_t received, std::uint64_t accepted)
{
    udp_datagrams_received_ = received;
    udp_datagrams_accepted_ = accepted;
}

void HarmonyPerformanceDiagnostics::ObserveTcpBytes(
    std::uint64_t video_bytes, std::uint64_t total_bytes,
    std::uint64_t fallback_frames, std::uint64_t now_ns)
{
    tcp_video_bytes_total_ = video_bytes;
    tcp_total_bytes_total_ = total_bytes;
    tcp_fallback_frames_total_ = fallback_frames;
    (void)ObserveWindow(kTcpVideoBytes, tcp_video_bytes_, video_bytes, now_ns);
    (void)ObserveWindow(kTcpTotalBytes, tcp_total_bytes_, total_bytes, now_ns);
    (void)ObserveWindow(kTcpFallbackFrames, tcp_fallback_frames_,
                        fallback_frames, now_ns);
}

void HarmonyPerformanceDiagnostics::ObserveTargetBitrateKbps(
    std::uint32_t configured_max_kbps)
{
    configured_max_bitrate_kbps_ = configured_max_kbps;
    target_bitrate_kbps_ = configured_max_kbps;
    target_bitrate_source_ =
        configured_max_kbps > 0 ? "configured_max" : "auto";
}

void HarmonyPerformanceDiagnostics::ObserveMeasuredRxBytes(
    std::uint64_t bytes, std::uint64_t now_ns)
{
    (void)ObserveWindow(kMeasuredRxBytes, measured_rx_bytes_, bytes, now_ns);
}

void HarmonyPerformanceDiagnostics::ObserveLanBitrateKbps(
    std::uint32_t rx_kbps)
{
    lan_bitrate_kbps_ = rx_kbps;
}

void HarmonyPerformanceDiagnostics::ObserveDecoderObservationCounters(
    std::uint64_t idr_wait_rejects, std::uint64_t queue_overflow_drops,
    std::uint64_t keyframe_superseded_drops, std::uint64_t now_ns)
{
    now_ns_ = now_ns;
    decoder_idr_wait_rejects_ = idr_wait_rejects;
    decoder_queue_overflow_drops_ = queue_overflow_drops;
    decoder_keyframe_superseded_drops_ = keyframe_superseded_drops;
}

void HarmonyPerformanceDiagnostics::ObserveDecoderJitter(
    const DecoderJitterSnapshot &jitter)
{
    decoder_jitter_ = jitter;
}

void HarmonyPerformanceDiagnostics::ObserveRecoveryRequest(
    platform::RecoveryRequestSource source, std::uint32_t recovery_id,
    std::uint64_t now_ns)
{
    now_ns_ = now_ns;
    recovery_.observe_request(source, recovery_id, now_ns);
}

void HarmonyPerformanceDiagnostics::ObserveRecoveryCompletion(
    std::uint32_t recovery_id, std::uint64_t now_ns)
{
    now_ns_ = now_ns;
    recovery_.observe_completion(recovery_id, now_ns);
}

void HarmonyPerformanceDiagnostics::NoteDisconnect(
    std::string reason, std::uint64_t generation, std::uint64_t link_id,
    std::uint64_t at_unix_ms)
{
    last_disconnect_.valid = true;
    last_disconnect_.reason = std::move(reason);
    last_disconnect_.generation = generation;
    last_disconnect_.link_id = link_id;
    last_disconnect_.at_unix_ms = at_unix_ms;
}

void HarmonyPerformanceDiagnostics::NoteReconnectAttempt(
    std::string source, std::uint64_t now_ns)
{
    now_ns_ = now_ns;
    ++reconnect_.attempts;
    reconnect_.last_source = std::move(source);
    reconnect_started_ns_ = now_ns;
}

void HarmonyPerformanceDiagnostics::NoteReconnectCompleted(std::uint64_t now_ns)
{
    now_ns_ = now_ns;
    if (!reconnect_started_ns_.has_value()) {
        return;
    }
    const std::uint64_t duration_ms =
        now_ns >= *reconnect_started_ns_
            ? (now_ns - *reconnect_started_ns_) / 1'000'000ULL
            : 0;
    ++reconnect_.completed;
    reconnect_.last_duration_ms = duration_ms;
    reconnect_.max_duration_ms =
        std::max(reconnect_.max_duration_ms, duration_ms);
    reconnect_started_ns_.reset();
}

double HarmonyPerformanceDiagnostics::measured_rx_bitrate_kbps() const noexcept
{
    return WindowBitrateKbps(measured_rx_bytes_.sample(now_ns_));
}

std::string HarmonyPerformanceDiagnostics::ToJson(std::uint64_t now_ns) const
{
    now_ns_ = now_ns;
    const auto receive = receive_.sample(now_ns);
    const auto submit = submit_.sample(now_ns);
    const auto render = render_.sample(now_ns);
    const auto keyframes = keyframes_.sample(now_ns);
    const auto mft_congestion = mft_congestion_.sample(now_ns);
    const auto idr_reject = idr_reject_.sample(now_ns);
    const auto unrecoverable = unrecoverable_.sample(now_ns);
    const auto udp_bytes = udp_bytes_.sample(now_ns);
    const auto udp_data_bytes = udp_data_bytes_.sample(now_ns);
    const auto udp_fec_bytes = udp_fec_bytes_.sample(now_ns);
    const auto tcp_video_bytes = tcp_video_bytes_.sample(now_ns);
    const auto tcp_total_bytes = tcp_total_bytes_.sample(now_ns);
    const auto tcp_fallback_frames = tcp_fallback_frames_.sample(now_ns);
    const auto measured_rx_bytes = measured_rx_bytes_.sample(now_ns);
    const auto recovery = recovery_.snapshot();

    std::ostringstream json;
    json << "{"
         << "\"streamId\":" << video_stream_id_ << ","
         << "\"generation\":" << generation_ << ","
         << "\"clientReceive\":"
         << StageJson(platform::PerformanceStage::ClientReceive, receive) << ","
         << "\"clientSubmit\":"
         << StageJson(platform::PerformanceStage::ClientSubmit, submit) << ","
         << "\"clientRender\":"
         << StageJson(platform::PerformanceStage::ClientRender, render) << ","
         << "\"kf\":" << CounterJson(keyframes) << ","
         << "\"mftCong\":" << CounterJson(mft_congestion) << ","
         << "\"idrReject\":" << CounterJson(idr_reject) << ","
         << "\"unrec\":" << CounterJson(unrecoverable) << ","
         << "\"udpBytes\":" << udp_bytes.cumulative << ","
         << "\"udpDataBytes\":" << udp_data_bytes.cumulative << ","
         << "\"udpFecBytes\":" << udp_fec_bytes.cumulative << ","
         << "\"udpBytesWindow\":" << udp_bytes.window_delta << ","
         << "\"udpDataBytesWindow\":" << udp_data_bytes.window_delta << ","
         << "\"udpFecBytesWindow\":" << udp_fec_bytes.window_delta << ","
         << "\"udpDatagramsReceived\":" << udp_datagrams_received_ << ","
         << "\"udpDatagramsAccepted\":" << udp_datagrams_accepted_ << ","
         << "\"tcpVideoBytes\":" << tcp_video_bytes.cumulative << ","
         << "\"tcpVideoBytesWindow\":" << tcp_video_bytes.window_delta << ","
         << "\"tcpTotalBytes\":" << tcp_total_bytes.cumulative << ","
         << "\"tcpTotalBytesWindow\":" << tcp_total_bytes.window_delta << ","
         << "\"tcpFallbackFrames\":" << tcp_fallback_frames.cumulative << ","
         << "\"tcpFallbackFramesWindow\":"
         << tcp_fallback_frames.window_delta << ","
         << "\"configuredMaxBitrateKbps\":" << configured_max_bitrate_kbps_
         << ","
         << "\"targetBitrateKbps\":" << target_bitrate_kbps_ << ","
         << "\"targetBitrateSource\":\""
         << JsonEscape(target_bitrate_source_) << "\","
         << "\"measuredRxBitrateKbps\":"
         << JsonDouble(WindowBitrateKbps(measured_rx_bytes)) << ","
         << "\"lanBitrateKbps\":" << lan_bitrate_kbps_ << ","
         << "\"recovery\":{"
         << "\"requests\":" << recovery.requests << ","
         << "\"peerRequests\":" << recovery.peer_requests << ","
         << "\"congestionRequests\":" << recovery.congestion_requests << ","
         << "\"clientRequests\":" << recovery.client_requests << ","
         << "\"completed\":" << recovery.completed << ","
         << "\"superseded\":" << recovery.superseded << ","
         << "\"pending\":" << recovery.pending << ","
         << "\"lastWaitNs\":" << recovery.last_wait_ns << ","
         << "\"maxWaitNs\":" << recovery.max_wait_ns << ","
         << "\"epoch\":" << recovery.epoch << ","
         << "\"lastSource\":\"" << JsonEscape(recovery.last_source) << "\"},"
         << "\"lastDisconnect\":{"
         << "\"valid\":" << JsonBool(last_disconnect_.valid) << ","
         << "\"reason\":\"" << JsonEscape(last_disconnect_.reason) << "\","
         << "\"generation\":" << last_disconnect_.generation << ","
         << "\"linkId\":" << last_disconnect_.link_id << ","
         << "\"atUnixMs\":" << last_disconnect_.at_unix_ms << "},"
         << "\"reconnect\":{"
         << "\"attempts\":" << reconnect_.attempts << ","
         << "\"completed\":" << reconnect_.completed << ","
         << "\"lastDurationMs\":" << reconnect_.last_duration_ms << ","
         << "\"maxDurationMs\":" << reconnect_.max_duration_ms << ","
         << "\"lastSource\":\"" << JsonEscape(reconnect_.last_source)
         << "\"},"
         << "\"mftCongApplicable\":" << JsonBool(mft_congestion_applicable_)
         << ","
         << "\"decoderQueueOverflow\":" << decoder_queue_overflow_drops_ << ","
         << "\"decoderKeyframeSuperseded\":"
         << decoder_keyframe_superseded_drops_ << ","
         << "\"decoderIdrWaitRejects\":" << decoder_idr_wait_rejects_ << ","
         << "\"decoderJitter\":{"
         << "\"pushAvgGapMs\":" << JsonDouble(decoder_jitter_.push_avg_gap_ms) << ","
         << "\"pushMaxGapMs\":" << JsonDouble(decoder_jitter_.push_max_gap_ms) << ","
         << "\"outMinGapMs\":" << JsonDouble(decoder_jitter_.out_min_gap_ms) << ","
         << "\"outAvgGapMs\":" << JsonDouble(decoder_jitter_.out_avg_gap_ms) << ","
         << "\"outMaxGapMs\":" << JsonDouble(decoder_jitter_.out_max_gap_ms) << ","
         << "\"frames5s\":" << decoder_jitter_.frames_5s << ","
         << "\"pushJitter2x\":" << decoder_jitter_.push_jitter_2x_frames << ","
         << "\"pushJitter3x\":" << decoder_jitter_.push_jitter_3x_frames << ","
         << "\"outJitter2x\":" << decoder_jitter_.out_jitter_2x_frames << ","
         << "\"outJitter3x\":" << decoder_jitter_.out_jitter_3x_frames << ","
         << "\"queueWaitAvgMs\":" << JsonDouble(decoder_jitter_.queue_wait_avg_ms) << ","
         << "\"queueWaitMaxMs\":" << JsonDouble(decoder_jitter_.queue_wait_max_ms) << ","
         << "\"queueDepthMax\":" << decoder_jitter_.queue_depth_max << ","
         << "\"winPushMaxGapMs\":" << JsonDouble(decoder_jitter_.win_push_max_gap_ms) << ","
         << "\"winOutMinGapMs\":" << JsonDouble(decoder_jitter_.win_out_min_gap_ms) << ","
         << "\"winOutAvgGapMs\":" << JsonDouble(decoder_jitter_.win_out_avg_gap_ms) << ","
         << "\"winOutMaxGapMs\":" << JsonDouble(decoder_jitter_.win_out_max_gap_ms) << ","
         << "\"winFrames\":" << decoder_jitter_.win_frames << ","
         << "\"winPushJitter2x\":" << decoder_jitter_.win_push_jitter_2x_frames << ","
         << "\"winPushJitter3x\":" << decoder_jitter_.win_push_jitter_3x_frames << ","
         << "\"winOutJitter2x\":" << decoder_jitter_.win_out_jitter_2x_frames << ","
         << "\"winOutJitter3x\":" << decoder_jitter_.win_out_jitter_3x_frames << ","
         << "\"winQueueWaitMaxMs\":" << JsonDouble(decoder_jitter_.win_queue_wait_max_ms)
         << "}}";
    return json.str();
}

}  // namespace deskmate::device
