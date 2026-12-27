#pragma once

#include "deskmate/platform/aoa_hid.hpp"

#include <array>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>

namespace deskmate::platform {

// Standard USB HID Boot Keyboard modifier bitmask constants.
inline constexpr std::uint8_t kHidModLeftCtrl = 0x01;
inline constexpr std::uint8_t kHidModLeftShift = 0x02;
inline constexpr std::uint8_t kHidModLeftAlt = 0x04;
inline constexpr std::uint8_t kHidModLeftGui = 0x08;
inline constexpr std::uint8_t kHidModRightCtrl = 0x10;
inline constexpr std::uint8_t kHidModRightShift = 0x20;
inline constexpr std::uint8_t kHidModRightAlt = 0x40;
inline constexpr std::uint8_t kHidModRightGui = 0x80;

inline constexpr std::uint8_t kHidModCtrlMask =
    kHidModLeftCtrl | kHidModRightCtrl;
inline constexpr std::uint8_t kHidModShiftMask =
    kHidModLeftShift | kHidModRightShift;
inline constexpr std::uint8_t kHidModAltMask = kHidModLeftAlt | kHidModRightAlt;
inline constexpr std::uint8_t kHidModGuiMask = kHidModLeftGui | kHidModRightGui;

// Common USB HID Keyboard/Keypad (Page 0x07) usage codes.
inline constexpr std::uint8_t kHidKeyA = 0x04;
inline constexpr std::uint8_t kHidKeyC = 0x06;
inline constexpr std::uint8_t kHidKeyF = 0x09;
inline constexpr std::uint8_t kHidKeyL = 0x0F;
inline constexpr std::uint8_t kHidKeyQ = 0x14;
inline constexpr std::uint8_t kHidKeyV = 0x19;
inline constexpr std::uint8_t kHidKeyX = 0x1B;
inline constexpr std::uint8_t kHidKeyZ = 0x1D;
inline constexpr std::uint8_t kHidKeyEscape = 0x29;
inline constexpr std::uint8_t kHidKeyDeleteForward = 0x4C;

enum class InputShareHostOs : std::uint8_t {
  MacOS = 0,
  Windows,
};

enum class InputShareShortcutMode : std::uint8_t {
  StandardEditTranslation = 0,
  RawKeyPassThrough,
};

enum class InputShareState : std::uint8_t {
  Idle = 0,
  AwaitingConsent,
  ReadyStandby,
  Controlling,
  RevokedOrStopped,
  ErrorRollback,
};

enum class InputShareGateReason : std::uint8_t {
  Ok = 0,
  UnverifiedPlatformCombination,
  ProtocolUnsupported,
  NotUsbAoaTransport,
  HotkeyReclaimUnavailable,
  ConsentRequired,
  ConsentDeniedOrTimedOut,
  WeakIdentityForAlways,
  ControlLeaseExpired,
  TransportDisconnected,
  HidRegisterFailed,
};

enum class ConsentChoice : std::uint8_t {
  Denied = 0,
  GrantOnce,
  GrantAlways,
};

enum class InputShareForwardStatus : std::uint8_t {
  Forwarded = 0,
  SuppressedPreexisting,
  SuppressedDuplicate,
  BlockedReservedShortcut,
  RejectedNotControlling,
  RejectedStaleGeneration,
  RejectedLeaseExpired,
  RejectedTransportDisconnected,
  SendFailed,
};

[[nodiscard]] const char* input_share_state_name(
    InputShareState state) noexcept;
[[nodiscard]] const char* input_share_gate_reason_name(
    InputShareGateReason reason) noexcept;

struct InputShareHotkey {
  std::uint8_t modifiers{};
  std::uint8_t key{};

  [[nodiscard]] bool operator==(const InputShareHotkey&) const noexcept =
      default;
};

struct InputShareEntryConfig {
  InputShareHostOs host_os{InputShareHostOs::MacOS};
  // Hardware verification gate (PRD Section 5.1 H0-H4). MUST default to false
  // so unverified host/client combinations can never enter InputShare mode.
  bool combination_verified{false};
  std::uint16_t aoa_protocol_version{0};
  bool is_usb_aoa_transport{false};
  bool hotkey_reclaim_available{false};
  bool identity_verified_stable{false};
  std::uint64_t lease_ttl_ms{3000};
  std::uint64_t consent_timeout_ms{30000};
  InputShareShortcutMode shortcut_mode{
      InputShareShortcutMode::StandardEditTranslation};
  InputShareHotkey reclaim_hotkey{
      static_cast<std::uint8_t>(kHidModLeftCtrl | kHidModLeftAlt |
                                kHidModLeftShift),
      kHidKeyEscape};
};

// Resource policy directive emitted on standby/controlling or rollback.
// Clipboard and microphone are intentionally never enabled by entering
// InputShare mode (PRD Section 5.2 step 4).
struct ResourceDirective {
  bool stop_video_pipeline{false};
  bool release_virtual_display{false};
  bool keep_control_heartbeat{false};
  bool preserve_independent_capabilities{false};
  bool restore_prior_mode_on_rollback{false};
  bool enable_clipboard{false};
  bool enable_microphone{false};

  [[nodiscard]] bool operator==(const ResourceDirective&) const noexcept =
      default;
};

// Privacy-safe diagnostic snapshot: exposes ONLY aggregate state and counts.
// Contains ZERO keycodes, modifier bitmasks, or typed characters.
struct DiagnosticSnapshot {
  InputShareState state{InputShareState::Idle};
  InputShareGateReason gate_reason{InputShareGateReason::Ok};
  std::uint64_t auth_generation{0};
  std::uint64_t forwarded_key_events_count{0};
  std::uint64_t forwarded_mouse_events_count{0};
  std::uint64_t reclaim_count{0};

  [[nodiscard]] bool operator==(const DiagnosticSnapshot&) const noexcept =
      default;
};

// Non-mutating gate evaluation matching DeskMate v2.5.0 PRD Sections 5.1-5.2.
[[nodiscard]] InputShareGateReason evaluate_input_share_entry_gates(
    const InputShareEntryConfig& config) noexcept;

// Returns true for macOS 6 edit shortcuts: C, V, X, A, Z, F.
[[nodiscard]] bool is_macos_edit_shortcut_key(std::uint8_t key) noexcept;

// Returns true if the report matches a local reserved security shortcut or the
// configured emergency reclaim shortcut.
[[nodiscard]] bool is_local_reserved_shortcut(
    InputShareHostOs host_os, const InputShareHotkey& reclaim_hotkey,
    const KeyboardHidReport& report) noexcept;

// Stateful host engine for Mode 5 ("键鼠共享" / InputShare):
//   - Strict entry gates & independent consent (T07 / H02)
//   - Control-channel lease watchdog & immediate local reclaim (T07 / H03-H04)
//   - Pre-entry held key suppression, reserved shortcut blocking, and macOS
//     6-shortcut edit translation (T12 / H06)
//   - Zero keystroke logging / persistence
//
// Lifetime: `hid` is non-owning and must outlive this engine instance.
class InputShareEngine {
 public:
  explicit InputShareEngine(AoaHidController& hid) noexcept;
  ~InputShareEngine() = default;

  InputShareEngine(const InputShareEngine&) = delete;
  InputShareEngine& operator=(const InputShareEngine&) = delete;
  InputShareEngine(InputShareEngine&&) = delete;
  InputShareEngine& operator=(InputShareEngine&&) = delete;

  // Step 1: Validates all entry gates BEFORE altering display or HID state.
  // Returns Ok when transitioning to AwaitingConsent; otherwise returns the
  // blocking InputShareGateReason and leaves state/HID untouched.
  [[nodiscard]] InputShareGateReason begin_request(
      const InputShareEntryConfig& config, std::uint64_t now_ms);

  // Step 2: Resolves user consent decision. Rejects GrantAlways with
  // WeakIdentityForAlways when !identity_verified_stable. On granted consent,
  // registers HID devices via AoaHidController::register_devices(); on failure
  // rolls back into ErrorRollback with restore_prior_mode_on_rollback = true.
  // On success transitions to ReadyStandby with video/virtual-display release
  // directives and a fresh auth_generation.
  [[nodiscard]] InputShareGateReason apply_consent_decision(
      ConsentChoice choice, std::uint64_t now_ms);

  // Cancels a pending consent request (resolving to Denied with zero
  // forwarding) or revokes an active standby/controlling session.
  void cancel_request();

  // Step 3: Confirms standby mode (idempotent when already ReadyStandby after
  // consent grant) and ensures video/display resource directives are emitted.
  [[nodiscard]] InputShareGateReason commit_standby(std::uint64_t now_ms);

  // Step 4: Enters active Controlling state if standby, HID registered, lease
  // valid, and optional expected_auth_generation matches current generation.
  [[nodiscard]] InputShareGateReason enter_controlling(
      std::uint64_t now_ms,
      std::optional<std::uint64_t> expected_auth_generation = std::nullopt);

  // Refreshes the control-channel lease watchdog. Returns false if rejected
  // (inactive state, stale generation, or already expired).
  [[nodiscard]] bool on_control_heartbeat(
      std::uint64_t now_ms,
      std::optional<std::uint64_t> expected_auth_generation = std::nullopt);

  // Advances consent timeout and control-channel lease watchdog. Even when the
  // underlying USB HID transport remains writable, an expired lease releases
  // all inputs, unregisters HID, invalidates auth_generation, and transitions
  // to RevokedOrStopped (ControlLeaseExpired).
  InputShareState tick(std::uint64_t now_ms);

  // Immediately reclaims local host control FIRST (zero dependency on remote or
  // network ACK), then emits best-effort release_all() (and unregister_all()
  // when revoking).
  //   - reason == Ok (while consented & registered): ReadyStandby
  //   - any other reason (or unconsented / disconnected): RevokedOrStopped
  InputShareState emergency_reclaim_local(
      InputShareGateReason reason = InputShareGateReason::Ok);

  // Immediate teardown handlers for remote revoke, host lock/sleep, and USB
  // disconnect. All invalidate auth_generation so late/replayed events cannot
  // be forwarded.
  void on_remote_stop_or_revoke();
  void on_host_lock_or_sleep();
  void on_transport_disconnected();

  // Records keys/modifiers already held on the local host before entering
  // Controlling so their subsequent releases never emit orphan HID reports.
  void seed_preexisting_host_keys(std::uint8_t modifiers,
                                  std::span<const std::uint8_t> keys);

  // Filters and forwards a Boot Keyboard report while Controlling.
  [[nodiscard]] InputShareForwardStatus forward_keyboard_event(
      const KeyboardHidReport& report, std::uint64_t auth_generation,
      std::uint64_t now_ms);

  // Forwards a Relative Mouse + Wheel report while Controlling.
  [[nodiscard]] InputShareForwardStatus forward_mouse_event(
      const MouseHidReport& report, std::uint64_t auth_generation,
      std::uint64_t now_ms);

  [[nodiscard]] InputShareState state() const noexcept;
  [[nodiscard]] InputShareGateReason gate_reason() const noexcept;
  [[nodiscard]] std::uint64_t auth_generation() const noexcept;
  [[nodiscard]] ResourceDirective resource_directive() const noexcept;
  [[nodiscard]] DiagnosticSnapshot diagnostic_snapshot() const noexcept;
  [[nodiscard]] bool is_forwarding_allowed() const noexcept;
  [[nodiscard]] bool has_permanent_grant() const noexcept;

 private:
  struct PendingTeardown {
    bool release_all{false};
    bool unregister_all{false};
    bool mark_disconnected{false};
  };

  void clear_active_input_tracking_locked(bool clear_preexisting) noexcept;
  [[nodiscard]] bool is_lease_expired_locked(
      std::uint64_t now_ms) const noexcept;
  [[nodiscard]] bool is_consent_timed_out_locked(
      std::uint64_t now_ms) const noexcept;
  [[nodiscard]] PendingTeardown transition_to_revoked_locked(
      InputShareGateReason reason, bool clear_grant,
      bool disconnected) noexcept;
  void execute_teardown(const PendingTeardown& plan) noexcept;
  [[nodiscard]] ResourceDirective standby_directive() const noexcept;
  [[nodiscard]] ResourceDirective rollback_directive() const noexcept;
  void prune_and_suppress_preexisting_locked(
      const KeyboardHidReport& input, KeyboardHidReport& output,
      bool& suppressed_any) noexcept;
  void apply_shortcut_translation_locked(
      KeyboardHidReport& report, bool& translated_event) noexcept;

  mutable std::mutex mutex_;
  AoaHidController& hid_;
  InputShareEntryConfig config_{};
  InputShareState state_{InputShareState::Idle};
  InputShareGateReason gate_reason_{InputShareGateReason::Ok};
  ResourceDirective directive_{};
  std::uint64_t auth_generation_{0};
  std::uint64_t request_started_ms_{0};
  std::uint64_t last_heartbeat_ms_{0};
  bool consent_granted_{false};
  ConsentChoice granted_choice_{ConsentChoice::Denied};

  std::uint64_t forwarded_key_events_count_{0};
  std::uint64_t forwarded_mouse_events_count_{0};
  std::uint64_t reclaim_count_{0};

  // Ephemeral in-memory suppression/translation tracking (never logged).
  std::uint8_t preexisting_modifiers_{0};
  std::array<std::uint8_t, 6> preexisting_keys_{};
  KeyboardHidReport last_forwarded_kb_{};
  bool translated_edit_active_{false};
};

}  // namespace deskmate::platform
