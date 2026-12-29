#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace deskmate::windows {

/// Returns true if a Windows audio render endpoint friendly name corresponds
/// to VB-Audio Virtual Cable's playback input ("CABLE Input").
bool is_vbcable_input_name(std::string_view friendly_name) noexcept;

/// Returns true if a Windows audio capture endpoint friendly name corresponds
/// to VB-Audio Virtual Cable's recording output ("CABLE Output").
bool is_vbcable_output_name(std::string_view friendly_name) noexcept;

/// Tracks temporary default recording device changes independently by role.
class DefaultInputAutoSwitchGuard {
 public:
  enum class Role { Console, Communications };
  using QueryDefault = std::function<std::string(Role)>;
  using SetDefault = std::function<bool(Role, const std::string&)>;

  /// Returns true if at least one role was switched or restored.
  bool sync(bool should_switch, const std::string& virtual_mic_id,
            const QueryDefault& query_default, const SetDefault& set_default);
  [[nodiscard]] bool has_saved_default() const noexcept;

 private:
  struct SavedDefault {
    std::string original_id;
    std::string virtual_id;
  };
  struct RoleState {
    std::optional<SavedDefault> saved;
    bool switch_attempted{false};
  };
  static bool sync_role(Role role, RoleState& state, bool should_switch,
                        const std::string& current_id,
                        const std::string& virtual_id,
                        const SetDefault& set_default);

  RoleState console_;
  RoleState communications_;
};

/// Thread-safe bounded ring buffer storing 48 kHz mono float32 uplink mic
/// samples for low-latency WASAPI playback into VB-Cable.
class VirtualMicRingBuffer {
 public:
  static constexpr std::uint32_t kSampleRateHz = 48000;
  static constexpr std::size_t kCapacityFrames = 16384;   // ~341 ms
  static constexpr std::size_t kMaxBufferedFrames = 5760;  // ~120 ms cap

  VirtualMicRingBuffer();

  /// Converts S16LE PCM (1 or 2 channels) to mono float32 and appends to the
  /// ring. Returns the frame RMS level in [0.0, 1.0] (0.0 when muted).
  float push_pcm_s16(const std::uint8_t* pcm_bytes, std::size_t byte_count,
                     std::uint8_t channels, bool muted) noexcept;

  /// Pops `frame_count` frames and writes interleaved float32 across
  /// `out_channels`. Pads with silence (0.0f) on underrun.
  std::size_t pop_frames(float* out, std::size_t frame_count,
                         std::uint16_t out_channels) noexcept;

  /// Clears all buffered audio immediately (next pop produces silence).
  void clear() noexcept;

  /// Number of mono frames currently buffered.
  std::size_t available_frames() const noexcept;

 private:
  mutable std::mutex mutex_;
  std::vector<float> buffer_;
  std::size_t read_pos_{0};
  std::size_t write_pos_{0};
  std::size_t count_{0};
};

struct VirtualMicStatus {
  bool installed{false};
  std::string device_name;
  std::string detail;
};

/// WASAPI shared-mode render bridge feeding mobile uplink microphone PCM into
/// VB-Cable ("CABLE Input") so Windows apps see it as "CABLE Output" mic.
class VirtualMicOutput {
 public:
  VirtualMicOutput();
  ~VirtualMicOutput();

  VirtualMicOutput(const VirtualMicOutput&) = delete;
  VirtualMicOutput& operator=(const VirtualMicOutput&) = delete;

  static VirtualMicStatus probe_vbcable();

  bool start(std::string* error_out = nullptr);
  void stop();
  bool running() const noexcept {
    return running_.load(std::memory_order_acquire);
  }

  float write_pcm_s16(const std::uint8_t* pcm_bytes, std::size_t byte_count,
                      std::uint8_t channels, bool muted) noexcept;
  void set_owner_and_clear(std::uint64_t link_id,
                           std::uint64_t generation) noexcept;
  void clear_owner_and_silence() noexcept;
  bool clear_owner_if_matches(std::uint64_t link_id,
                              std::uint64_t generation) noexcept;
  bool set_owner_muted(std::uint64_t link_id, std::uint64_t generation,
                       bool muted, bool clear_ring = false) noexcept;
  /// Atomically validates `(link_id, generation)` against the active owner
  /// under `owner_mutex_` before writing PCM into the ring buffer. Returns
  /// false without modifying the ring buffer or `*rms_out` if ownership changed.
  bool write_pcm_s16_if_owner(std::uint64_t link_id, std::uint64_t generation,
                              const std::uint8_t* pcm_bytes,
                              std::size_t byte_count, std::uint8_t channels,
                              bool muted, float* rms_out = nullptr) noexcept;
  void silence() noexcept;
  std::string active_device_name() const;
  /// Test/diagnostic helper to inspect buffered frames safely.
  std::size_t pop_frames_for_test(float* out, std::size_t frame_count,
                                  std::uint16_t out_channels) noexcept {
    return ring_.pop_frames(out, frame_count, out_channels);
  }
  std::size_t available_frames() const noexcept {
    return ring_.available_frames();
  }

  /// Synchronizes the Windows default recording device with the virtual mic
  /// lifecycle when `auto_switch_enabled` is true. Safe no-op on non-Windows
  /// or if VB-Cable Output / IPolicyConfig is unavailable.
  void sync_default_input(bool active, bool auto_switch_enabled,
                          std::string* log_out = nullptr);

  /// Restores each saved default recording device if the role still uses the
  /// endpoint DeskMate selected. Failed restorations remain eligible to retry.
  void force_restore_default_input(std::string* log_out = nullptr);

 private:
  void worker_loop();

  mutable std::mutex lifecycle_mutex_;
  std::atomic<bool> running_{false};
  std::atomic<bool> stop_requested_{false};
  std::thread worker_;
#ifdef _WIN32
  void* stop_event_{nullptr};  // HANDLE on Windows
#endif
  // Lock ordering: lifecycle_mutex_ -> owner_mutex_ -> ring_.mutex_.
  // Never acquire lifecycle_mutex_ or owner_mutex_ from worker_loop/pop_frames.
  mutable std::mutex owner_mutex_;
  std::uint64_t owner_link_id_{0};
  std::uint64_t owner_gen_{0};
  bool owner_muted_{false};
  VirtualMicRingBuffer ring_;

  mutable std::mutex info_mutex_;
  std::string active_device_name_;

  std::mutex default_input_mutex_;
  DefaultInputAutoSwitchGuard default_input_guard_;
};

}  // namespace deskmate::windows
