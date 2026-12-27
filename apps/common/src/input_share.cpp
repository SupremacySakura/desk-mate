#include "deskmate/platform/input_share.hpp"

#include "deskmate/platform/aoa.hpp"

#include <algorithm>

namespace deskmate::platform {
namespace {

bool report_contains_key(const KeyboardHidReport& report,
                         std::uint8_t key) noexcept {
  if (key == 0) {
    return false;
  }
  return std::find(report.keys.begin(), report.keys.end(), key) !=
         report.keys.end();
}

bool modifiers_match_groups(std::uint8_t actual,
                            std::uint8_t required) noexcept {
  if ((required & kHidModCtrlMask) != 0 && (actual & kHidModCtrlMask) == 0) {
    return false;
  }
  if ((required & kHidModShiftMask) != 0 && (actual & kHidModShiftMask) == 0) {
    return false;
  }
  if ((required & kHidModAltMask) != 0 && (actual & kHidModAltMask) == 0) {
    return false;
  }
  if ((required & kHidModGuiMask) != 0 && (actual & kHidModGuiMask) == 0) {
    return false;
  }
  return true;
}

bool has_any_nonzero_key(const KeyboardHidReport& report) noexcept {
  return std::any_of(report.keys.begin(), report.keys.end(),
                     [](std::uint8_t k) { return k != 0; });
}

}  // namespace

const char* input_share_state_name(InputShareState state) noexcept {
  switch (state) {
    case InputShareState::Idle:
      return "idle";
    case InputShareState::AwaitingConsent:
      return "awaiting_consent";
    case InputShareState::ReadyStandby:
      return "ready_standby";
    case InputShareState::Controlling:
      return "controlling";
    case InputShareState::RevokedOrStopped:
      return "revoked_or_stopped";
    case InputShareState::ErrorRollback:
      return "error_rollback";
  }
  return "unknown";
}

const char* input_share_gate_reason_name(InputShareGateReason reason) noexcept {
  switch (reason) {
    case InputShareGateReason::Ok:
      return "ok";
    case InputShareGateReason::UnverifiedPlatformCombination:
      return "unverified_platform_combination";
    case InputShareGateReason::ProtocolUnsupported:
      return "protocol_unsupported";
    case InputShareGateReason::NotUsbAoaTransport:
      return "not_usb_aoa_transport";
    case InputShareGateReason::HotkeyReclaimUnavailable:
      return "hotkey_reclaim_unavailable";
    case InputShareGateReason::ConsentRequired:
      return "consent_required";
    case InputShareGateReason::ConsentDeniedOrTimedOut:
      return "consent_denied_or_timed_out";
    case InputShareGateReason::WeakIdentityForAlways:
      return "weak_identity_for_always";
    case InputShareGateReason::ControlLeaseExpired:
      return "control_lease_expired";
    case InputShareGateReason::TransportDisconnected:
      return "transport_disconnected";
    case InputShareGateReason::HidRegisterFailed:
      return "hid_register_failed";
  }
  return "unknown";
}

InputShareGateReason evaluate_input_share_entry_gates(
    const InputShareEntryConfig& config) noexcept {
  if (!config.combination_verified) {
    return InputShareGateReason::UnverifiedPlatformCombination;
  }
  if (!config.is_usb_aoa_transport) {
    return InputShareGateReason::NotUsbAoaTransport;
  }
  if (!is_aoa_hid_protocol_supported(config.aoa_protocol_version)) {
    return InputShareGateReason::ProtocolUnsupported;
  }
  if (!config.hotkey_reclaim_available) {
    return InputShareGateReason::HotkeyReclaimUnavailable;
  }
  return InputShareGateReason::Ok;
}

bool is_macos_edit_shortcut_key(std::uint8_t key) noexcept {
  switch (key) {
    case kHidKeyA:
    case kHidKeyC:
    case kHidKeyF:
    case kHidKeyV:
    case kHidKeyX:
    case kHidKeyZ:
      return true;
    default:
      return false;
  }
}

bool is_local_reserved_shortcut(InputShareHostOs host_os,
                                const InputShareHotkey& reclaim_hotkey,
                                const KeyboardHidReport& report) noexcept {
  const std::uint8_t mods = report.modifiers;
  const bool has_ctrl = (mods & kHidModCtrlMask) != 0;
  const bool has_alt = (mods & kHidModAltMask) != 0;
  const bool has_gui = (mods & kHidModGuiMask) != 0;

  if (host_os == InputShareHostOs::MacOS) {
    // macOS Lock Screen: Cmd+Ctrl+Q
    if (has_gui && has_ctrl && report_contains_key(report, kHidKeyQ)) {
      return true;
    }
    // macOS Force Quit: Cmd+Option+Esc
    if (has_gui && has_alt && report_contains_key(report, kHidKeyEscape)) {
      return true;
    }
  } else {
    // Windows Lock: Win+L
    if (has_gui && report_contains_key(report, kHidKeyL)) {
      return true;
    }
    // Windows Security Attention: Ctrl+Alt+Del
    if (has_ctrl && has_alt &&
        report_contains_key(report, kHidKeyDeleteForward)) {
      return true;
    }
  }

  // Configured emergency reclaim shortcut is always reserved locally.
  if (reclaim_hotkey.modifiers != 0 || reclaim_hotkey.key != 0) {
    const bool mods_ok =
        reclaim_hotkey.modifiers == 0 ||
        modifiers_match_groups(mods, reclaim_hotkey.modifiers);
    const bool key_ok =
        reclaim_hotkey.key == 0 ||
        report_contains_key(report, reclaim_hotkey.key);
    if (mods_ok && key_ok) {
      return true;
    }
  }

  return false;
}

InputShareEngine::InputShareEngine(AoaHidController& hid) noexcept
    : hid_(hid) {}

void InputShareEngine::clear_active_input_tracking_locked(
    bool clear_preexisting) noexcept {
  last_forwarded_kb_ = {};
  translated_edit_active_ = false;
  if (clear_preexisting) {
    preexisting_modifiers_ = 0;
    preexisting_keys_ = {};
  }
}

bool InputShareEngine::is_lease_expired_locked(
    std::uint64_t now_ms) const noexcept {
  if (config_.lease_ttl_ms == 0) {
    return true;
  }
  return now_ms >= last_heartbeat_ms_ &&
         (now_ms - last_heartbeat_ms_) >= config_.lease_ttl_ms;
}

bool InputShareEngine::is_consent_timed_out_locked(
    std::uint64_t now_ms) const noexcept {
  if (config_.consent_timeout_ms == 0) {
    return false;
  }
  return now_ms >= request_started_ms_ &&
         (now_ms - request_started_ms_) >= config_.consent_timeout_ms;
}

ResourceDirective InputShareEngine::standby_directive() const noexcept {
  return ResourceDirective{
      .stop_video_pipeline = true,
      .release_virtual_display = true,
      .keep_control_heartbeat = true,
      .preserve_independent_capabilities = true,
      .restore_prior_mode_on_rollback = false,
      .enable_clipboard = false,
      .enable_microphone = false,
  };
}

ResourceDirective InputShareEngine::rollback_directive() const noexcept {
  return ResourceDirective{
      .stop_video_pipeline = false,
      .release_virtual_display = false,
      .keep_control_heartbeat = false,
      .preserve_independent_capabilities = true,
      .restore_prior_mode_on_rollback = true,
      .enable_clipboard = false,
      .enable_microphone = false,
  };
}

InputShareEngine::PendingTeardown
InputShareEngine::transition_to_revoked_locked(InputShareGateReason reason,
                                               bool clear_grant,
                                               bool disconnected) noexcept {
  const bool was_controlling = (state_ == InputShareState::Controlling);
  const bool had_active_session =
      (state_ == InputShareState::ReadyStandby ||
       state_ == InputShareState::Controlling);

  if (was_controlling) {
    ++reclaim_count_;
  }
  if (consent_granted_ || had_active_session ||
      state_ == InputShareState::AwaitingConsent) {
    ++auth_generation_;
  }
  if (clear_grant) {
    consent_granted_ = false;
    granted_choice_ = ConsentChoice::Denied;
  }

  state_ = InputShareState::RevokedOrStopped;
  gate_reason_ = reason;
  directive_ = {};
  clear_active_input_tracking_locked(true);

  PendingTeardown plan{};
  if (disconnected) {
    plan.mark_disconnected = true;
  } else {
    plan.release_all = had_active_session;
    plan.unregister_all = true;
  }
  return plan;
}

void InputShareEngine::execute_teardown(const PendingTeardown& plan) noexcept {
  if (plan.mark_disconnected) {
    hid_.on_transport_disconnected();
    return;
  }
  if (plan.release_all && hid_.is_registered()) {
    const AoaHidError rel_err = hid_.release_all();
    if (rel_err == AoaHidError::DeviceDisconnected) {
      hid_.on_transport_disconnected();
      return;
    }
  }
  if (plan.unregister_all) {
    (void)hid_.unregister_all();
  }
}

InputShareGateReason InputShareEngine::begin_request(
    const InputShareEntryConfig& config, std::uint64_t now_ms) {
  const InputShareGateReason gate = evaluate_input_share_entry_gates(config);

  std::lock_guard lock(mutex_);
  if (gate != InputShareGateReason::Ok) {
    gate_reason_ = gate;
    return gate;
  }
  if (state_ != InputShareState::Idle) {
    return InputShareGateReason::ConsentRequired;
  }

  config_ = config;
  request_started_ms_ = now_ms;
  last_heartbeat_ms_ = now_ms;
  consent_granted_ = false;
  granted_choice_ = ConsentChoice::Denied;
  state_ = InputShareState::AwaitingConsent;
  gate_reason_ = InputShareGateReason::ConsentRequired;
  directive_ = {};
  clear_active_input_tracking_locked(false);
  return InputShareGateReason::Ok;
}

InputShareGateReason InputShareEngine::apply_consent_decision(
    ConsentChoice choice, std::uint64_t now_ms) {
  std::uint16_t protocol_version = 0;
  {
    std::lock_guard lock(mutex_);
    if (state_ != InputShareState::AwaitingConsent) {
      return gate_reason_ != InputShareGateReason::Ok
                 ? gate_reason_
                 : InputShareGateReason::ConsentRequired;
    }

    if (is_consent_timed_out_locked(now_ms)) {
      (void)transition_to_revoked_locked(
          InputShareGateReason::ConsentDeniedOrTimedOut, true, false);
      return InputShareGateReason::ConsentDeniedOrTimedOut;
    }

    if (choice == ConsentChoice::Denied) {
      (void)transition_to_revoked_locked(
          InputShareGateReason::ConsentDeniedOrTimedOut, true, false);
      return InputShareGateReason::ConsentDeniedOrTimedOut;
    }

    if (choice == ConsentChoice::GrantAlways &&
        !config_.identity_verified_stable) {
      gate_reason_ = InputShareGateReason::WeakIdentityForAlways;
      return InputShareGateReason::WeakIdentityForAlways;
    }

    protocol_version = config_.aoa_protocol_version;
    consent_granted_ = true;
    granted_choice_ = choice;
    gate_reason_ = InputShareGateReason::Ok;
  }

  // Register HID devices outside mutex so transport I/O never blocks readers
  // or emergency reclaim.
  const AoaHidError reg_err = hid_.register_devices(protocol_version);
  if (reg_err != AoaHidError::Ok) {
    const bool disconnected = (reg_err == AoaHidError::DeviceDisconnected);
    const InputShareGateReason reason =
        disconnected ? InputShareGateReason::TransportDisconnected
                     : InputShareGateReason::HidRegisterFailed;
    {
      std::lock_guard lock(mutex_);
      consent_granted_ = false;
      granted_choice_ = ConsentChoice::Denied;
      state_ = InputShareState::ErrorRollback;
      gate_reason_ = reason;
      directive_ = rollback_directive();
      clear_active_input_tracking_locked(true);
    }
    if (disconnected) {
      hid_.on_transport_disconnected();
    } else {
      (void)hid_.unregister_all();
    }
    return reason;
  }

  bool race_revoked = false;
  InputShareGateReason result = InputShareGateReason::Ok;
  {
    std::lock_guard lock(mutex_);
    if (state_ != InputShareState::AwaitingConsent || !consent_granted_) {
      // Cancelled or revoked concurrently while register_devices() was in
      // flight; tear down the newly registered HID devices immediately.
      race_revoked = true;
      result = gate_reason_ != InputShareGateReason::Ok
                   ? gate_reason_
                   : InputShareGateReason::ConsentDeniedOrTimedOut;
    } else {
      ++auth_generation_;
      last_heartbeat_ms_ = now_ms;
      state_ = InputShareState::ReadyStandby;
      gate_reason_ = InputShareGateReason::Ok;
      directive_ = standby_directive();
      clear_active_input_tracking_locked(false);
    }
  }
  if (race_revoked) {
    (void)hid_.unregister_all();
  }
  return result;
}

void InputShareEngine::cancel_request() {
  PendingTeardown plan{};
  {
    std::lock_guard lock(mutex_);
    if (state_ == InputShareState::Idle ||
        state_ == InputShareState::RevokedOrStopped ||
        state_ == InputShareState::ErrorRollback) {
      return;
    }
    plan = transition_to_revoked_locked(
        InputShareGateReason::ConsentDeniedOrTimedOut, true, false);
  }
  execute_teardown(plan);
}

InputShareGateReason InputShareEngine::commit_standby(std::uint64_t now_ms) {
  PendingTeardown plan{};
  InputShareGateReason fail_reason = InputShareGateReason::Ok;
  {
    std::lock_guard lock(mutex_);
    if (!consent_granted_) {
      return state_ == InputShareState::Idle ||
                     state_ == InputShareState::AwaitingConsent
                 ? InputShareGateReason::ConsentRequired
                 : gate_reason_;
    }
    if (state_ != InputShareState::ReadyStandby &&
        state_ != InputShareState::Controlling) {
      return gate_reason_ != InputShareGateReason::Ok
                 ? gate_reason_
                 : InputShareGateReason::ConsentRequired;
    }
    if (is_lease_expired_locked(now_ms)) {
      plan = transition_to_revoked_locked(
          InputShareGateReason::ControlLeaseExpired, true, false);
      fail_reason = InputShareGateReason::ControlLeaseExpired;
    } else {
      if (hid_.is_disconnected() || !hid_.is_registered()) {
        plan = transition_to_revoked_locked(
            InputShareGateReason::TransportDisconnected, true, true);
        fail_reason = InputShareGateReason::TransportDisconnected;
      } else {
        state_ = InputShareState::ReadyStandby;
        gate_reason_ = InputShareGateReason::Ok;
        directive_ = standby_directive();
        clear_active_input_tracking_locked(false);
        return InputShareGateReason::Ok;
      }
    }
  }
  execute_teardown(plan);
  return fail_reason;
}

InputShareGateReason InputShareEngine::enter_controlling(
    std::uint64_t now_ms,
    std::optional<std::uint64_t> expected_auth_generation) {
  PendingTeardown plan{};
  InputShareGateReason fail_reason = InputShareGateReason::Ok;
  {
    std::lock_guard lock(mutex_);
    if (state_ != InputShareState::ReadyStandby &&
        state_ != InputShareState::Controlling) {
      return gate_reason_ != InputShareGateReason::Ok
                 ? gate_reason_
                 : InputShareGateReason::ConsentRequired;
    }
    if (expected_auth_generation.has_value() &&
        *expected_auth_generation != auth_generation_) {
      return InputShareGateReason::ConsentRequired;
    }
    if (!config_.hotkey_reclaim_available) {
      return InputShareGateReason::HotkeyReclaimUnavailable;
    }
    if (is_lease_expired_locked(now_ms)) {
      plan = transition_to_revoked_locked(
          InputShareGateReason::ControlLeaseExpired, true, false);
      fail_reason = InputShareGateReason::ControlLeaseExpired;
    } else if (hid_.is_disconnected() || !hid_.is_registered()) {
      plan = transition_to_revoked_locked(
          InputShareGateReason::TransportDisconnected, true, true);
      fail_reason = InputShareGateReason::TransportDisconnected;
    } else {
      if (state_ != InputShareState::Controlling) {
        clear_active_input_tracking_locked(false);
      }
      state_ = InputShareState::Controlling;
      gate_reason_ = InputShareGateReason::Ok;
      directive_ = standby_directive();
      return InputShareGateReason::Ok;
    }
  }
  execute_teardown(plan);
  return fail_reason;
}

bool InputShareEngine::on_control_heartbeat(
    std::uint64_t now_ms,
    std::optional<std::uint64_t> expected_auth_generation) {
  PendingTeardown plan{};
  bool accepted = false;
  {
    std::lock_guard lock(mutex_);
    if (!consent_granted_ ||
        (state_ != InputShareState::ReadyStandby &&
         state_ != InputShareState::Controlling)) {
      return false;
    }
    if (expected_auth_generation.has_value() &&
        *expected_auth_generation != auth_generation_) {
      return false;
    }
    if (is_lease_expired_locked(now_ms)) {
      plan = transition_to_revoked_locked(
          InputShareGateReason::ControlLeaseExpired, true, false);
    } else {
      if (now_ms > last_heartbeat_ms_) {
        last_heartbeat_ms_ = now_ms;
      }
      accepted = true;
    }
  }
  if (!accepted) {
    execute_teardown(plan);
  }
  return accepted;
}

InputShareState InputShareEngine::tick(std::uint64_t now_ms) {
  PendingTeardown plan{};
  InputShareState result = InputShareState::Idle;
  {
    std::lock_guard lock(mutex_);
    if (state_ == InputShareState::AwaitingConsent) {
      if (is_consent_timed_out_locked(now_ms)) {
        plan = transition_to_revoked_locked(
            InputShareGateReason::ConsentDeniedOrTimedOut, true, false);
      }
      result = state_;
    } else if (state_ == InputShareState::ReadyStandby ||
               state_ == InputShareState::Controlling) {
      if (is_lease_expired_locked(now_ms)) {
        plan = transition_to_revoked_locked(
            InputShareGateReason::ControlLeaseExpired, true, false);
      }
      result = state_;
    } else {
      result = state_;
    }
  }
  execute_teardown(plan);
  return result;
}

InputShareState InputShareEngine::emergency_reclaim_local(
    InputShareGateReason reason) {
  PendingTeardown plan{};
  InputShareState new_state = InputShareState::RevokedOrStopped;
  {
    std::lock_guard lock(mutex_);
    const bool keep_standby =
        (reason == InputShareGateReason::Ok) && consent_granted_ &&
        (state_ == InputShareState::Controlling ||
         state_ == InputShareState::ReadyStandby) &&
        hid_.is_registered() && !hid_.is_disconnected();

    if (keep_standby) {
      ++reclaim_count_;
      state_ = InputShareState::ReadyStandby;
      gate_reason_ = InputShareGateReason::Ok;
      directive_ = standby_directive();
      clear_active_input_tracking_locked(false);
      plan.release_all = true;
      new_state = InputShareState::ReadyStandby;
    } else {
      const bool already_revoked =
          (state_ == InputShareState::RevokedOrStopped);
      const bool disconnected =
          (reason == InputShareGateReason::TransportDisconnected) ||
          hid_.is_disconnected();
      if (!already_revoked && state_ != InputShareState::Controlling) {
        ++reclaim_count_;
      }
      plan = transition_to_revoked_locked(reason, true, disconnected);
      new_state = InputShareState::RevokedOrStopped;
    }
  }

  // Best-effort release/unregister: failure or timeout never reverts local
  // reclaim state.
  if (plan.mark_disconnected) {
    hid_.on_transport_disconnected();
  } else {
    if (plan.release_all && hid_.is_registered()) {
      const AoaHidError rel_err = hid_.release_all();
      if (rel_err == AoaHidError::DeviceDisconnected) {
        {
          std::lock_guard lock(mutex_);
          (void)transition_to_revoked_locked(
              InputShareGateReason::TransportDisconnected, true, true);
          new_state = InputShareState::RevokedOrStopped;
        }
        hid_.on_transport_disconnected();
        return new_state;
      }
    }
    if (plan.unregister_all) {
      (void)hid_.unregister_all();
    }
  }
  return new_state;
}

void InputShareEngine::on_remote_stop_or_revoke() {
  PendingTeardown plan{};
  {
    std::lock_guard lock(mutex_);
    plan = transition_to_revoked_locked(
        InputShareGateReason::ConsentDeniedOrTimedOut, true, false);
  }
  execute_teardown(plan);
}

void InputShareEngine::on_host_lock_or_sleep() {
  PendingTeardown plan{};
  {
    std::lock_guard lock(mutex_);
    plan = transition_to_revoked_locked(
        InputShareGateReason::ConsentDeniedOrTimedOut, true, false);
  }
  execute_teardown(plan);
}

void InputShareEngine::on_transport_disconnected() {
  PendingTeardown plan{};
  {
    std::lock_guard lock(mutex_);
    plan = transition_to_revoked_locked(
        InputShareGateReason::TransportDisconnected, true, true);
  }
  execute_teardown(plan);
}

void InputShareEngine::seed_preexisting_host_keys(
    std::uint8_t modifiers, std::span<const std::uint8_t> keys) {
  std::lock_guard lock(mutex_);
  preexisting_modifiers_ = modifiers;
  preexisting_keys_ = {};
  std::size_t idx = 0;
  for (std::uint8_t key : keys) {
    if (key == 0) {
      continue;
    }
    if (std::find(preexisting_keys_.begin(), preexisting_keys_.begin() + idx,
                  key) != preexisting_keys_.begin() + idx) {
      continue;
    }
    if (idx < preexisting_keys_.size()) {
      preexisting_keys_[idx++] = key;
    }
  }
}

void InputShareEngine::prune_and_suppress_preexisting_locked(
    const KeyboardHidReport& input, KeyboardHidReport& output,
    bool& suppressed_any) noexcept {
  suppressed_any = false;
  output = {};

  // Modifiers: drop still-held preexisting bits; clear released bits so future
  // presses forward normally.
  for (int bit = 0; bit < 8; ++bit) {
    const auto mask = static_cast<std::uint8_t>(1U << bit);
    const bool in_input = (input.modifiers & mask) != 0;
    const bool was_preexisting = (preexisting_modifiers_ & mask) != 0;
    if (was_preexisting) {
      if (in_input) {
        suppressed_any = true;
      } else {
        preexisting_modifiers_ =
            static_cast<std::uint8_t>(preexisting_modifiers_ & ~mask);
        suppressed_any = true;
      }
    } else if (in_input) {
      output.modifiers = static_cast<std::uint8_t>(output.modifiers | mask);
    }
  }

  // Keys: clear any preexisting key absent from `input`.
  for (std::uint8_t& pk : preexisting_keys_) {
    if (pk != 0 && !report_contains_key(input, pk)) {
      pk = 0;
      suppressed_any = true;
    }
  }

  // Copy non-preexisting keys into output.
  std::size_t out_idx = 0;
  for (std::uint8_t key : input.keys) {
    if (key == 0) {
      continue;
    }
    if (std::find(preexisting_keys_.begin(), preexisting_keys_.end(), key) !=
        preexisting_keys_.end()) {
      suppressed_any = true;
      continue;
    }
    if (out_idx < output.keys.size()) {
      output.keys[out_idx++] = key;
    }
  }
}

void InputShareEngine::apply_shortcut_translation_locked(
    KeyboardHidReport& report, bool& translated_event) noexcept {
  translated_event = false;
  if (config_.host_os != InputShareHostOs::MacOS ||
      config_.shortcut_mode !=
          InputShareShortcutMode::StandardEditTranslation) {
    return;
  }

  const bool has_gui = (report.modifiers & kHidModGuiMask) != 0;
  const bool has_ctrl = (report.modifiers & kHidModCtrlMask) != 0;
  const bool has_alt = (report.modifiers & kHidModAltMask) != 0;

  if (!has_gui || has_ctrl || has_alt) {
    translated_edit_active_ = false;
    return;
  }

  bool has_edit_key = false;
  bool has_non_edit_key = false;
  for (std::uint8_t key : report.keys) {
    if (key == 0) {
      continue;
    }
    if (is_macos_edit_shortcut_key(key)) {
      has_edit_key = true;
    } else {
      has_non_edit_key = true;
    }
  }

  if (has_non_edit_key) {
    translated_edit_active_ = false;
    return;
  }

  if (has_edit_key || (translated_edit_active_ && !has_any_nonzero_key(report))) {
    report.modifiers = static_cast<std::uint8_t>(
        (report.modifiers & ~kHidModGuiMask) | kHidModLeftCtrl);
    translated_edit_active_ = true;
    translated_event = true;
  }
}

InputShareForwardStatus InputShareEngine::forward_keyboard_event(
    const KeyboardHidReport& report, std::uint64_t auth_generation,
    std::uint64_t now_ms) {
  PendingTeardown plan{};
  KeyboardHidReport to_send{};
  bool should_teardown = false;
  bool prev_translated_active = false;
  bool translated_event = false;
  InputShareForwardStatus reject_status = InputShareForwardStatus::Forwarded;

  {
    std::lock_guard lock(mutex_);
    if (state_ == InputShareState::ReadyStandby ||
        state_ == InputShareState::Controlling) {
      if (is_lease_expired_locked(now_ms)) {
        plan = transition_to_revoked_locked(
            InputShareGateReason::ControlLeaseExpired, true, false);
        should_teardown = true;
        reject_status = InputShareForwardStatus::RejectedLeaseExpired;
      }
    }
    if (!should_teardown) {
      if (state_ != InputShareState::Controlling) {
        return InputShareForwardStatus::RejectedNotControlling;
      }
      if (auth_generation != auth_generation_) {
        return InputShareForwardStatus::RejectedStaleGeneration;
      }
      if (hid_.is_disconnected() || !hid_.is_registered()) {
        plan = transition_to_revoked_locked(
            InputShareGateReason::TransportDisconnected, true, true);
        should_teardown = true;
        reject_status = InputShareForwardStatus::RejectedTransportDisconnected;
      } else {
        if (is_local_reserved_shortcut(config_.host_os, config_.reclaim_hotkey,
                                       report)) {
          return InputShareForwardStatus::BlockedReservedShortcut;
        }

        bool suppressed_preexisting = false;
        prune_and_suppress_preexisting_locked(report, to_send,
                                              suppressed_preexisting);

        if (is_local_reserved_shortcut(config_.host_os, config_.reclaim_hotkey,
                                       to_send)) {
          return InputShareForwardStatus::BlockedReservedShortcut;
        }

        if (suppressed_preexisting && to_send == last_forwarded_kb_) {
          return InputShareForwardStatus::SuppressedPreexisting;
        }

        prev_translated_active = translated_edit_active_;
        apply_shortcut_translation_locked(to_send, translated_event);

        if (translated_event && to_send == last_forwarded_kb_) {
          return InputShareForwardStatus::SuppressedDuplicate;
        }
        if (suppressed_preexisting && to_send == last_forwarded_kb_) {
          translated_edit_active_ = prev_translated_active;
          return InputShareForwardStatus::SuppressedPreexisting;
        }
      }
    }
  }

  if (should_teardown) {
    execute_teardown(plan);
    return reject_status;
  }

  const AoaHidError err = hid_.send_keyboard_report(to_send);
  if (err == AoaHidError::DeviceDisconnected) {
    PendingTeardown dc_plan{};
    {
      std::lock_guard lock(mutex_);
      dc_plan = transition_to_revoked_locked(
          InputShareGateReason::TransportDisconnected, true, true);
    }
    execute_teardown(dc_plan);
    return InputShareForwardStatus::RejectedTransportDisconnected;
  }
  if (err != AoaHidError::Ok) {
    std::lock_guard lock(mutex_);
    if (state_ == InputShareState::Controlling &&
        auth_generation_ == auth_generation) {
      translated_edit_active_ = prev_translated_active;
    }
    return InputShareForwardStatus::SendFailed;
  }

  std::lock_guard lock(mutex_);
  if (state_ == InputShareState::Controlling &&
      auth_generation_ == auth_generation) {
    last_forwarded_kb_ = to_send;
    ++forwarded_key_events_count_;
  }
  return InputShareForwardStatus::Forwarded;
}

InputShareForwardStatus InputShareEngine::forward_mouse_event(
    const MouseHidReport& report, std::uint64_t auth_generation,
    std::uint64_t now_ms) {
  PendingTeardown plan{};
  bool should_teardown = false;
  InputShareForwardStatus reject_status = InputShareForwardStatus::Forwarded;

  {
    std::lock_guard lock(mutex_);
    if (state_ == InputShareState::ReadyStandby ||
        state_ == InputShareState::Controlling) {
      if (is_lease_expired_locked(now_ms)) {
        plan = transition_to_revoked_locked(
            InputShareGateReason::ControlLeaseExpired, true, false);
        should_teardown = true;
        reject_status = InputShareForwardStatus::RejectedLeaseExpired;
      }
    }
    if (!should_teardown) {
      if (state_ != InputShareState::Controlling) {
        return InputShareForwardStatus::RejectedNotControlling;
      }
      if (auth_generation != auth_generation_) {
        return InputShareForwardStatus::RejectedStaleGeneration;
      }
      if (hid_.is_disconnected() || !hid_.is_registered()) {
        plan = transition_to_revoked_locked(
            InputShareGateReason::TransportDisconnected, true, true);
        should_teardown = true;
        reject_status = InputShareForwardStatus::RejectedTransportDisconnected;
      }
    }
  }

  if (should_teardown) {
    execute_teardown(plan);
    return reject_status;
  }

  const AoaHidError err = hid_.send_mouse_report(report);
  if (err == AoaHidError::DeviceDisconnected) {
    PendingTeardown dc_plan{};
    {
      std::lock_guard lock(mutex_);
      dc_plan = transition_to_revoked_locked(
          InputShareGateReason::TransportDisconnected, true, true);
    }
    execute_teardown(dc_plan);
    return InputShareForwardStatus::RejectedTransportDisconnected;
  }
  if (err != AoaHidError::Ok) {
    return InputShareForwardStatus::SendFailed;
  }

  std::lock_guard lock(mutex_);
  if (state_ == InputShareState::Controlling &&
      auth_generation_ == auth_generation) {
    ++forwarded_mouse_events_count_;
  }
  return InputShareForwardStatus::Forwarded;
}

InputShareState InputShareEngine::state() const noexcept {
  std::lock_guard lock(mutex_);
  return state_;
}

InputShareGateReason InputShareEngine::gate_reason() const noexcept {
  std::lock_guard lock(mutex_);
  return gate_reason_;
}

std::uint64_t InputShareEngine::auth_generation() const noexcept {
  std::lock_guard lock(mutex_);
  return auth_generation_;
}

ResourceDirective InputShareEngine::resource_directive() const noexcept {
  std::lock_guard lock(mutex_);
  return directive_;
}

DiagnosticSnapshot InputShareEngine::diagnostic_snapshot() const noexcept {
  std::lock_guard lock(mutex_);
  return DiagnosticSnapshot{
      .state = state_,
      .gate_reason = gate_reason_,
      .auth_generation = auth_generation_,
      .forwarded_key_events_count = forwarded_key_events_count_,
      .forwarded_mouse_events_count = forwarded_mouse_events_count_,
      .reclaim_count = reclaim_count_,
  };
}

bool InputShareEngine::is_forwarding_allowed() const noexcept {
  std::lock_guard lock(mutex_);
  return state_ == InputShareState::Controlling && consent_granted_;
}

bool InputShareEngine::has_permanent_grant() const noexcept {
  std::lock_guard lock(mutex_);
  return consent_granted_ && granted_choice_ == ConsentChoice::GrantAlways;
}

}  // namespace deskmate::platform
