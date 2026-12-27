#pragma once

#include "deskmate/session.hpp"

#include <cstddef>
#include <cstdint>

namespace deskmate::platform {

inline constexpr std::size_t kVideoFragmentPayload = 12U * 1024U;
inline constexpr std::uint64_t kAoaHandshakeTimeoutNs = 20000000000ULL;
inline constexpr std::uint64_t kAoaInitialIdrTimeoutNs = 10000000000ULL;

[[nodiscard]] inline deskmate::protocol::CapabilitySet make_host_capabilities(
    std::uint16_t width, std::uint16_t height, std::uint16_t refresh_hz,
    bool allow_hevc) {
  deskmate::protocol::CapabilitySet out{};
  auto cb = [](void* ctx, DmCapabilitySetView v) {
    deskmate::protocol::detail::copy_caps_from_view(
        v, *static_cast<deskmate::protocol::CapabilitySet*>(ctx));
  };
  dm_platform_make_host_capabilities(width, height, refresh_hz, allow_hevc,
                                     &out, cb);
  return out;
}

[[nodiscard]] inline deskmate::protocol::CapabilitySet make_device_capabilities(
    std::uint16_t width, std::uint16_t height, std::uint16_t refresh_hz,
    bool prefer_hevc) {
  deskmate::protocol::CapabilitySet out{};
  auto cb = [](void* ctx, DmCapabilitySetView v) {
    deskmate::protocol::detail::copy_caps_from_view(
        v, *static_cast<deskmate::protocol::CapabilitySet*>(ctx));
  };
  dm_platform_make_device_capabilities(width, height, refresh_hz, prefer_hevc,
                                       &out, cb);
  return out;
}

[[nodiscard]] inline deskmate::protocol::HostSessionConfig
make_host_session_config(std::uint32_t video_stream_id, std::uint32_t config_id,
                         std::uint16_t width, std::uint16_t height,
                         std::uint16_t refresh_hz, bool allow_hevc,
                         bool accept_device_resolution) {
  deskmate::protocol::HostSessionConfig cfg{};
  DmHostSessionConfigOut out{};
  auto cb = [](void* ctx, DmCapabilitySetView v) {
    deskmate::protocol::detail::copy_caps_from_view(
        v, *static_cast<deskmate::protocol::CapabilitySet*>(ctx));
  };
  (void)dm_platform_make_host_session_config(
      video_stream_id, config_id, width, height, refresh_hz, allow_hevc,
      accept_device_resolution, &out, &cfg.capabilities, cb);
  cfg.video_stream_id = out.video_stream_id;
  cfg.initial_config_id = out.initial_config_id;
  cfg.protocol_revision = out.protocol_revision;
  cfg.limits = deskmate::protocol::SessionLimits{
      out.limits.stage_timeout_ns, out.limits.initial_idr_timeout_ns,
      out.limits.pause_grace_timeout_ns, out.limits.video_fragment_payload};
  cfg.scheduler = deskmate::protocol::SendSchedulerConfig{
      out.scheduler.max_video_urbs, out.scheduler.max_pending_video_bytes,
      out.scheduler.max_pending_audio_packets,
      out.scheduler.max_oldest_unsent_frame_age_ns,
      out.scheduler.recovery_retry_ns,
      out.scheduler.max_pending_low_priority_packets};
  cfg.accept_device_resolution = out.accept_device_resolution;
  cfg.host_capabilities =
      deskmate::protocol::detail::from_c_host_caps(out.host_capabilities);
  return cfg;
}

[[nodiscard]] inline deskmate::protocol::DeviceSessionConfig
make_device_session_config(
    std::uint32_t session_nonce, std::uint16_t width, std::uint16_t height,
    std::uint16_t refresh_hz, bool prefer_hevc,
    deskmate::protocol::ClientPlatform client_platform =
        deskmate::protocol::ClientPlatform::Unknown) {
  deskmate::protocol::DeviceSessionConfig cfg{};
  DmDeviceSessionConfigOut out{};
  auto cb = [](void* ctx, DmCapabilitySetView v) {
    deskmate::protocol::detail::copy_caps_from_view(
        v, *static_cast<deskmate::protocol::CapabilitySet*>(ctx));
  };
  (void)dm_platform_make_device_session_config(
      session_nonce, width, height, refresh_hz, prefer_hevc,
      static_cast<std::uint8_t>(client_platform), &out, &cfg.capabilities, cb);
  cfg.session_nonce = out.session_nonce;
  cfg.protocol_revision = out.protocol_revision;
  cfg.client_platform =
      static_cast<deskmate::protocol::ClientPlatform>(out.client_platform);
  cfg.limits = deskmate::protocol::SessionLimits{
      out.limits.stage_timeout_ns, out.limits.initial_idr_timeout_ns,
      out.limits.pause_grace_timeout_ns, out.limits.video_fragment_payload};
  cfg.recovery = deskmate::protocol::DeviceRecoveryConfig{out.recovery_retry_ns};
  cfg.supports_clipboard_sync = out.supports_clipboard_sync;
  cfg.supports_readiness_feedback = out.supports_readiness_feedback;
  cfg.supports_input_share = out.supports_input_share;
  return cfg;
}

}  // namespace deskmate::platform
