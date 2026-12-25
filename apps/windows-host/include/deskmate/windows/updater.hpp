#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace deskmate::windows {

inline constexpr const char* kWindowsHostVersion = "2.2.0";
inline constexpr const char* kWindowsInstallerAppId =
    "{9C7A3E4F-5E1B-4D88-9F42-8B2E6E2B1190}";
inline constexpr const wchar_t* kStudioMainWindowClass =
    L"DeskMateStudioOinkMain";
inline constexpr const wchar_t* kLegacyStudioMainWindowClass =
    L"DeskMateStudioMainWindow";

struct ApplyUpdateArgs {
  std::filesystem::path src_dir;
  std::filesystem::path dst_dir;
  std::string version;
  std::uint32_t wait_pid{0};
  std::filesystem::path error_file;
};

struct SyncInstallerVersionArgs {
  std::filesystem::path dst_dir;
  std::string version;
  std::filesystem::path error_file;
};

struct StartupUpdateArgs {
  bool launched_by_updater{false};
  std::string cleanup_old_path;
  std::uint32_t cleanup_pid{0};
  std::uint32_t wait_for_pid{0};
};

struct LegacyUpdateArtifact {
  std::filesystem::path path;
  std::uint64_t size_bytes{0};
  bool is_directory{false};
};

struct LegacyCleanupSummary {
  std::size_t scanned_count{0};
  std::uint64_t scanned_bytes{0};
  std::size_t deleted_count{0};
  std::uint64_t freed_bytes{0};
  std::size_t failed_count{0};
  std::string message;
};

enum class UpdatePhase {
  Idle = 0,
  Checking = 1,
  UpToDate = 2,
  Available = 3,
  Downloading = 4,
  Verifying = 5,
  Installing = 6,
  Failed = 7,
};

struct UpdateUiState {
  std::string current_version{kWindowsHostVersion};
  UpdatePhase phase{UpdatePhase::Idle};
  std::string available_version;
  std::string release_notes;
  std::string release_url{"https://github.com/SupremacySakura/desk-mate/releases/latest"};
  double progress{0.0};
  std::uint64_t downloaded_bytes{0};
  std::uint64_t total_bytes{0};
  std::string status_text{"点击检查更新以获取最新版本"};
  std::string error_message;
  bool auto_check_updates{true};
  std::string mirror_prefix;
  bool restart_requested{false};
  std::size_t legacy_file_count{0};
  std::uint64_t legacy_total_bytes{0};
  std::string legacy_cleanup_message;
};

class UpdateManager {
 public:
  UpdateManager() = default;
  ~UpdateManager();

  UpdateManager(const UpdateManager&) = delete;
  UpdateManager& operator=(const UpdateManager&) = delete;

  void set_preferences(bool auto_check, std::string mirror_prefix);
  [[nodiscard]] UpdateUiState snapshot() const;

  void check_for_updates(bool manual);
  void download_and_install(std::function<void()> before_restart);
  void refresh_legacy_artifacts();
  LegacyCleanupSummary cleanup_legacy_artifacts();

 private:
  mutable std::mutex mutex_;
  UpdateUiState state_;
  std::string pending_url_;
  std::string pending_sha256_;
  std::uint64_t pending_size_{0};
  std::string pending_signature_;
};

enum class UpdateProcessState {
  Exited = 0,
  Alive = 1,
  Unknown = 2,
};

using ProcessStateQueryFn = std::function<UpdateProcessState(std::uint32_t pid)>;

[[nodiscard]] std::vector<LegacyUpdateArtifact> scan_legacy_update_files_in_dirs(
    const std::filesystem::path& app_dir,
    const std::filesystem::path& current_exe_path,
    const std::filesystem::path& temp_dir, std::uint32_t current_pid = 0,
    const ProcessStateQueryFn& process_state_query = {});

LegacyCleanupSummary cleanup_legacy_update_files_in_dirs(
    const std::filesystem::path& app_dir,
    const std::filesystem::path& current_exe_path,
    const std::filesystem::path& temp_dir, std::uint32_t current_pid = 0,
    const ProcessStateQueryFn& process_state_query = {});

void cleanup_old_executable_if_present(const std::string& explicit_old_path = {},
                                       std::uint32_t wait_pid = 0,
                                       std::function<void()> on_done = {});

[[nodiscard]] std::string normalize_install_path_for_match(
    std::string_view path);

[[nodiscard]] bool install_locations_match(std::string_view lhs,
                                           std::string_view rhs);

[[nodiscard]] std::vector<std::string> build_inno_uninstall_registry_subkeys(
    std::string_view app_id = kWindowsInstallerAppId);

[[nodiscard]] bool is_valid_update_version_string(std::string_view version);

[[nodiscard]] bool parse_major_minor_version(std::string_view version,
                                             std::uint32_t& major_out,
                                             std::uint32_t& minor_out);

[[nodiscard]] bool should_quit_for_restart(bool update_restart_requested,
                                           bool elevated_restart_requested,
                                           bool already_quitting);

[[nodiscard]] bool parse_apply_update_args(int argc, const char* const* argv,
                                           ApplyUpdateArgs& out,
                                           std::string& error_out);

[[nodiscard]] bool parse_sync_installer_version_args(
    int argc, const char* const* argv, SyncInstallerVersionArgs& out,
    std::string& error_out);

[[nodiscard]] StartupUpdateArgs parse_startup_update_args(
    int argc, const char* const* argv);

void wait_for_previous_instance_to_exit(std::uint32_t wait_pid,
                                        bool explicit_wait);

void ensure_installer_version_synced_on_startup(bool allow_elevation_fallback);

[[nodiscard]] bool is_directory_writable(const std::filesystem::path& dir);

[[nodiscard]] bool installer_registry_requires_elevation(
    const std::filesystem::path& install_dir,
    const std::string& target_version);

bool sync_installer_display_version(const std::filesystem::path& install_dir,
                                    const std::string& new_version);

int run_elevated_apply_update_cli(int argc, char** argv);

int run_elevated_sync_installer_version_cli(int argc, char** argv);

}  // namespace deskmate::windows
