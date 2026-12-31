#pragma once

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <grp.h>
#include <optional>
#include <string>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <vector>

namespace deskmate::macos_mic {

// Least-privilege macOS App <-> coreaudiod HAL shared memory layout:
// - Dedicated parent directory `/Library/Preferences/Audio/DeskMateVirtualMic`
//   and shared file `mic_ring_v2.shm` are pre-created and verified during
//   privileged HAL installation with owner `<installing_uid>:_coreaudiod`,
//   directory mode `0550` (r-xr-x---, read+traverse only so neither side can
//   replace/unlink entries after installation), and file mode `0660` (rw-rw----).
// - Placed under `/Library/Preferences/Audio` because macOS sandboxes
//   `coreaudiod` and `Core-Audio-Driver-Service.helper` with
//   `com.apple.audio.coreaudiod.sb`, which denies `/Library/Application Support`
//   but explicitly grants `file-read-metadata`, `file-read*`, and `file-write*`
//   on `(subpath "/Library/Preferences/Audio")`.
// - Dual-identity authorization invariant:
//   * App runs as `<installing_uid>:<staff>` and authorizes via POSIX owner bits
//     (`caller_euid == st_uid`) while verifying group == `_coreaudiod`.
//   * HAL runs inside `coreaudiod` as `_coreaudiod:_coreaudiod` and authorizes via
//     POSIX group bits (`caller_egid == st_gid == _coreaudiod`) while verifying
//     owner == parent directory's non-root `<installing_uid>`.
//   * Neither side broadly accepts root-owned `0660` files or world-accessible
//     bits (`S_IRWXO`), and production callers open with `create_if_missing=false`.
// - First-time sizing/header initialization of a verified pre-created file is
//   serialized with `flock(LOCK_EX)` so App and HAL cannot race or corrupt the ring.
// - Legacy `/tmp/deskmate_virtual_mic_v1.shm` is never opened for IPC and is only
//   unlinked if `lstat` confirms it is a regular file with `st_nlink == 1` owned
//   by the current user/root.
inline constexpr const char* kMicShmDir =
    "/Library/Preferences/Audio/DeskMateVirtualMic";
inline constexpr const char* kMicShmPath =
    "/Library/Preferences/Audio/DeskMateVirtualMic/mic_ring_v2.shm";
inline constexpr const char* kLegacyMicShmPath =
    "/tmp/deskmate_virtual_mic_v1.shm";
inline constexpr std::uint32_t kMicShmMagic = 0x444D4D43U;  // "DMMC"
inline constexpr std::uint32_t kMicShmVersion = 1U;
inline constexpr std::uint32_t kMicDefaultSampleRate = 48000U;
inline constexpr std::uint32_t kMicRingCapacityFrames = 16384U;  // power of 2 (~341ms @ 48kHz)
inline constexpr std::uint32_t kMicMaxQueuedFrames = 4800U;      // cap backlog at 100ms
inline constexpr std::uint64_t kMicStaleTimeoutNs = 200'000'000ULL;  // 200ms

enum class ShmOpenError : std::uint8_t {
  Ok = 0,
  InvalidPath = 1,
  ParentDirInvalid = 2,
  ParentDirWorldAccessible = 3,
  ParentDirOwnerMismatch = 4,
  ParentDirGroupMismatch = 5,
  SymlinkOrOpenFailed = 6,
  NotRegularFile = 7,
  UnexpectedHardLinks = 8,
  WorldAccessiblePermissions = 9,
  FileOwnerMismatch = 10,
  FileGroupMismatch = 11,
  CoreAudioGroupNotFound = 12,
  LockFailed = 13,
  TruncateOrChmodFailed = 14,
  MmapFailed = 15,
};

inline const char* shm_open_error_name(ShmOpenError err) noexcept {
  switch (err) {
    case ShmOpenError::Ok:
      return "ok";
    case ShmOpenError::InvalidPath:
      return "invalid_path";
    case ShmOpenError::ParentDirInvalid:
      return "parent_dir_invalid";
    case ShmOpenError::ParentDirWorldAccessible:
      return "parent_dir_world_accessible";
    case ShmOpenError::ParentDirOwnerMismatch:
      return "parent_dir_owner_mismatch";
    case ShmOpenError::ParentDirGroupMismatch:
      return "parent_dir_group_mismatch";
    case ShmOpenError::SymlinkOrOpenFailed:
      return "shm_missing_or_open_failed";
    case ShmOpenError::NotRegularFile:
      return "not_regular_file";
    case ShmOpenError::UnexpectedHardLinks:
      return "unexpected_hard_links";
    case ShmOpenError::WorldAccessiblePermissions:
      return "world_accessible_permissions";
    case ShmOpenError::FileOwnerMismatch:
      return "file_owner_mismatch";
    case ShmOpenError::FileGroupMismatch:
      return "file_group_mismatch";
    case ShmOpenError::CoreAudioGroupNotFound:
      return "coreaudiod_group_not_found";
    case ShmOpenError::LockFailed:
      return "lock_failed";
    case ShmOpenError::TruncateOrChmodFailed:
      return "truncate_or_chmod_failed";
    case ShmOpenError::MmapFailed:
      return "mmap_failed";
  }
  return "unknown";
}

// Dynamically resolves the `_coreaudiod` group GID without hardcoding IDs
// using thread-safe `getgrnam_r`.
inline std::optional<gid_t> resolve_coreaudiod_gid() noexcept {
  long buf_len = ::sysconf(_SC_GETGR_R_SIZE_MAX);
  if (buf_len <= 0 || buf_len > 65536) {
    buf_len = 16384;
  }
  std::vector<char> buf(static_cast<std::size_t>(buf_len));
  struct group grp {};
  struct group* result = nullptr;
  for (;;) {
    const int rc =
        ::getgrnam_r("_coreaudiod", &grp, buf.data(), buf.size(), &result);
    if (rc == 0) {
      if (result == nullptr) {
        return std::nullopt;
      }
      return result->gr_gid;
    }
    if (rc == ERANGE && buf.size() < 262144U) {
      buf.resize(buf.size() * 2U);
      continue;
    }
    return std::nullopt;
  }
}

// Unified dual-identity authorization check for the parent IPC directory.
// Accepts both the installing console user (matched via `caller_euid == parent_st.st_uid`)
// and `_coreaudiod` HAL (matched via `caller_egid == parent_st.st_gid`), while
// rejecting root-owned directories, world-accessible bits, and group mismatches.
inline ShmOpenError validate_shm_parent_dir(
    const struct stat& parent_st,
    std::optional<gid_t> expected_group_gid,
    uid_t caller_euid,
    gid_t caller_egid) noexcept {
  if (!S_ISDIR(parent_st.st_mode)) {
    return ShmOpenError::ParentDirInvalid;
  }
  if ((parent_st.st_mode & S_IRWXO) != 0) {
    return ShmOpenError::ParentDirWorldAccessible;
  }
  if (parent_st.st_uid == 0) {
    return ShmOpenError::ParentDirOwnerMismatch;
  }
  if (expected_group_gid.has_value() &&
      parent_st.st_gid != *expected_group_gid) {
    return ShmOpenError::ParentDirGroupMismatch;
  }
  const bool caller_is_owner = (caller_euid == parent_st.st_uid);
  const bool caller_is_group = (caller_egid == parent_st.st_gid);
  if (!caller_is_owner && !caller_is_group) {
    return ShmOpenError::ParentDirOwnerMismatch;
  }
  return ShmOpenError::Ok;
}

// Unified dual-identity authorization check for the opened SHM regular file.
// Requires the file owner and group to match the validated parent directory
// (`<installing_uid>:<_coreaudiod>`), rejects root-owned files, symlinks/non-regular
// files, hard links (`st_nlink != 1`), and any `other` permission bits.
inline ShmOpenError validate_shm_file(
    const struct stat& parent_st,
    const struct stat& file_st,
    std::optional<gid_t> expected_group_gid,
    uid_t caller_euid,
    gid_t caller_egid) noexcept {
  if (!S_ISREG(file_st.st_mode)) {
    return ShmOpenError::NotRegularFile;
  }
  if (file_st.st_nlink != 1) {
    return ShmOpenError::UnexpectedHardLinks;
  }
  if ((file_st.st_mode & S_IRWXO) != 0) {
    return ShmOpenError::WorldAccessiblePermissions;
  }
  if (file_st.st_uid == 0 || file_st.st_uid != parent_st.st_uid) {
    return ShmOpenError::FileOwnerMismatch;
  }
  if (file_st.st_gid != parent_st.st_gid ||
      (expected_group_gid.has_value() &&
       file_st.st_gid != *expected_group_gid)) {
    return ShmOpenError::FileGroupMismatch;
  }
  const bool caller_is_owner = (caller_euid == file_st.st_uid);
  const bool caller_is_group = (caller_egid == file_st.st_gid);
  if (!caller_is_owner && !caller_is_group) {
    return ShmOpenError::FileOwnerMismatch;
  }
  return ShmOpenError::Ok;
}

struct LegacyCleanupResult {
  bool ok{true};       // true if file did not exist or was safely removed
  bool existed{false}; // true if lstat observed an entry at legacy_path
  bool removed{false}; // true if unlink succeeded on a verified regular file
  int err_no{0};       // non-zero errno / EPERM / EACCES when ok == false
};

struct alignas(64) DeskMateMicShmLayout {
  std::uint32_t magic;
  std::uint32_t version;
  std::uint32_t sample_rate;
  std::uint32_t channels;
  std::atomic<std::uint32_t> active;
  std::atomic<std::uint32_t> muted;
  std::atomic<std::uint64_t> write_frames;
  std::atomic<std::uint64_t> read_frames;
  std::atomic<std::uint64_t> last_write_ns;
  float samples[kMicRingCapacityFrames];
};

inline std::uint64_t monotonic_now_ns() noexcept {
#if defined(__APPLE__)
  return clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
#else
  struct timespec ts {};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<std::uint64_t>(ts.tv_sec) * 1'000'000'000ULL +
         static_cast<std::uint64_t>(ts.tv_nsec);
#endif
}

// Safely removes legacy `/tmp/deskmate_virtual_mic_v1.shm` without following
// symlinks or touching non-regular files / hardlinks / files owned by other users.
// Returns detailed status so callers can log/surface failures instead of silently
// assuming cleanup succeeded.
inline LegacyCleanupResult cleanup_legacy_shm_file_detailed(
    const char* legacy_path = kLegacyMicShmPath) noexcept {
  LegacyCleanupResult res{};
  if (legacy_path == nullptr || legacy_path[0] == '\0') {
    res.ok = false;
    res.err_no = EINVAL;
    return res;
  }
  struct stat st {};
  if (::lstat(legacy_path, &st) != 0) {
    if (errno == ENOENT) {
      res.ok = true;
      res.existed = false;
      res.removed = false;
      res.err_no = 0;
      return res;
    }
    res.ok = false;
    res.err_no = errno;
    return res;
  }
  res.existed = true;
  if (!S_ISREG(st.st_mode) || st.st_nlink != 1) {
    res.ok = false;
    res.err_no = EPERM;
    return res;
  }
  const uid_t euid = ::geteuid();
  if (euid != 0 && st.st_uid != euid) {
    res.ok = false;
    res.err_no = EACCES;
    return res;
  }
  if (::unlink(legacy_path) == 0) {
    res.ok = true;
    res.removed = true;
    res.err_no = 0;
    return res;
  }
  if (errno == ENOENT) {
    res.ok = true;
    res.removed = false;
    res.err_no = 0;
    return res;
  }
  res.ok = false;
  res.err_no = errno;
  return res;
}

inline bool cleanup_legacy_shm_file(
    const char* legacy_path = kLegacyMicShmPath) noexcept {
  return cleanup_legacy_shm_file_detailed(legacy_path).ok;
}

class SharedMicRing {
 public:
  SharedMicRing() = default;
  ~SharedMicRing() { close(); }

  SharedMicRing(const SharedMicRing&) = delete;
  SharedMicRing& operator=(const SharedMicRing&) = delete;

  [[nodiscard]] ShmOpenError last_error() const noexcept { return last_error_; }
  [[nodiscard]] int last_errno() const noexcept { return last_errno_; }

  bool open(bool create_if_missing = false,
            const char* path_override = nullptr,
            std::optional<gid_t> expected_group_gid_override = std::nullopt,
            bool allow_initialize_existing = true,
            bool non_blocking_lock = false) noexcept {
    if (layout_.load(std::memory_order_acquire) != nullptr) {
      last_error_ = ShmOpenError::Ok;
      last_errno_ = 0;
      return true;
    }
    last_errno_ = 0;
    const bool using_default_path =
        (path_override == nullptr || path_override[0] == '\0');
    const char* target_path = using_default_path ? kMicShmPath : path_override;
    const std::string path_str(target_path);
    const std::size_t slash = path_str.find_last_of('/');
    if (slash == std::string::npos || slash == 0 ||
        slash + 1 >= path_str.size()) {
      last_error_ = ShmOpenError::InvalidPath;
      return false;
    }
    const std::string parent_dir = path_str.substr(0, slash);

    std::optional<gid_t> expected_group_gid = expected_group_gid_override;
    if (!expected_group_gid.has_value() && using_default_path) {
      expected_group_gid = resolve_coreaudiod_gid();
      if (!expected_group_gid.has_value()) {
        last_error_ = ShmOpenError::CoreAudioGroupNotFound;
        return false;
      }
    }

    const uid_t euid = ::geteuid();
    const gid_t egid = ::getegid();

    // 1. Validate parent directory: real directory (not symlink), zero `other`
    // permissions, non-root installing owner, expected `_coreaudiod` group,
    // and caller authorized via either owner (App) or group (HAL).
    struct stat parent_st {};
    if (::lstat(parent_dir.c_str(), &parent_st) != 0) {
      last_errno_ = errno;
      last_error_ = ShmOpenError::ParentDirInvalid;
      return false;
    }
    const ShmOpenError parent_err =
        validate_shm_parent_dir(parent_st, expected_group_gid, euid, egid);
    if (parent_err != ShmOpenError::Ok) {
      last_error_ = parent_err;
      return false;
    }

    // 2. Open without following symlinks and without blocking on FIFOs.
    // Production callers pass create_if_missing=false and rely on the
    // privileged installer to pre-create `<installing_uid>:_coreaudiod` 0660.
    bool created_now = false;
    int fd = ::open(target_path, O_RDWR | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0 && errno == ENOENT && create_if_missing) {
      fd = ::open(target_path,
                  O_CREAT | O_EXCL | O_RDWR | O_NOFOLLOW | O_NONBLOCK |
                      O_CLOEXEC,
                  0660);
      if (fd >= 0) {
        created_now = true;
      } else if (errno == EEXIST) {
        fd = ::open(target_path, O_RDWR | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
      }
    }
    if (fd < 0) {
      last_errno_ = errno;
      last_error_ = ShmOpenError::SymlinkOrOpenFailed;
      return false;
    }

    // 3. Validate opened descriptor metadata before locking, sizing, or mapping.
    struct stat st {};
    if (::fstat(fd, &st) != 0) {
      last_errno_ = errno;
      ::close(fd);
      last_error_ = ShmOpenError::NotRegularFile;
      return false;
    }
    const ShmOpenError file_err =
        validate_shm_file(parent_st, st, expected_group_gid, euid, egid);
    if (file_err != ShmOpenError::Ok) {
      ::close(fd);
      last_error_ = file_err;
      return false;
    }

    // 4. Serialize first-time sizing and header initialization with flock
    // so App and coreaudiod HAL cannot race on a newly pre-created file.
    // HAL passes non_blocking_lock=true so an unprivileged holder cannot block
    // coreaudiod indefinitely.
    const int lock_flags = non_blocking_lock ? (LOCK_EX | LOCK_NB) : LOCK_EX;
    while (::flock(fd, lock_flags) != 0) {
      if (errno == EINTR) {
        continue;
      }
      last_errno_ = errno;
      ::close(fd);
      last_error_ = ShmOpenError::LockFailed;
      return false;
    }

    if (::fstat(fd, &st) != 0) {
      last_errno_ = errno;
      (void)::flock(fd, LOCK_UN);
      ::close(fd);
      last_error_ = ShmOpenError::NotRegularFile;
      return false;
    }

    const off_t target_size = static_cast<off_t>(sizeof(DeskMateMicShmLayout));
    if (created_now) {
      if (::fchmod(fd, 0660) != 0 || ::ftruncate(fd, target_size) != 0) {
        last_errno_ = errno;
        (void)::flock(fd, LOCK_UN);
        ::close(fd);
        last_error_ = ShmOpenError::TruncateOrChmodFailed;
        return false;
      }
      if (::fstat(fd, &st) != 0 || (st.st_mode & S_IRWXO) != 0 ||
          st.st_size < target_size) {
        last_errno_ = errno;
        (void)::flock(fd, LOCK_UN);
        ::close(fd);
        last_error_ = ShmOpenError::TruncateOrChmodFailed;
        return false;
      }
    } else if (st.st_size < target_size) {
      if (!allow_initialize_existing || ::ftruncate(fd, target_size) != 0) {
        last_errno_ = errno;
        (void)::flock(fd, LOCK_UN);
        ::close(fd);
        last_error_ = ShmOpenError::TruncateOrChmodFailed;
        return false;
      }
    }

    void* mem = ::mmap(nullptr, sizeof(DeskMateMicShmLayout),
                       PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) {
      last_errno_ = errno;
      (void)::flock(fd, LOCK_UN);
      ::close(fd);
      last_error_ = ShmOpenError::MmapFailed;
      return false;
    }
    auto* mapped = static_cast<DeskMateMicShmLayout*>(mem);
    if (mapped->magic != kMicShmMagic || mapped->version != kMicShmVersion) {
      mapped->magic = kMicShmMagic;
      mapped->version = kMicShmVersion;
      mapped->sample_rate = kMicDefaultSampleRate;
      mapped->channels = 1U;
      mapped->active.store(0U, std::memory_order_relaxed);
      mapped->muted.store(0U, std::memory_order_relaxed);
      mapped->write_frames.store(0ULL, std::memory_order_relaxed);
      mapped->read_frames.store(0ULL, std::memory_order_relaxed);
      mapped->last_write_ns.store(0ULL, std::memory_order_relaxed);
      std::memset(mapped->samples, 0, sizeof(mapped->samples));
    }
    (void)::flock(fd, LOCK_UN);
    ::close(fd);
    opened_dev_ = st.st_dev;
    opened_ino_ = st.st_ino;
    has_opened_id_ = true;
    opened_path_ = path_str;
    last_error_ = ShmOpenError::Ok;
    last_errno_ = 0;
    // Publish the mapped header only after initialization and metadata setup
    // so lock-free real-time readers never observe a half-initialized mapping.
    layout_.store(mapped, std::memory_order_release);
    return true;
  }

  void close() noexcept {
    DeskMateMicShmLayout* mapped =
        layout_.exchange(nullptr, std::memory_order_acq_rel);
    if (mapped != nullptr) {
      ::munmap(mapped, sizeof(DeskMateMicShmLayout));
    }
    opened_dev_ = 0;
    opened_ino_ = 0;
    has_opened_id_ = false;
    opened_path_.clear();
  }

  [[nodiscard]] bool is_open() const noexcept {
    return layout_.load(std::memory_order_acquire) != nullptr;
  }

  // Verifies that the currently mapped SHM inode still matches the regular file
  // at `path_override` (or the originally opened path / `kMicShmPath`), so a
  // same-process uninstall + reinstall never keeps writing to a deleted inode.
  [[nodiscard]] bool matches_path_inode(
      const char* path_override = nullptr) const noexcept {
    if (layout_.load(std::memory_order_acquire) == nullptr || !has_opened_id_) {
      return false;
    }
    const char* target_path =
        (path_override != nullptr && path_override[0] != '\0')
            ? path_override
            : (!opened_path_.empty() ? opened_path_.c_str() : kMicShmPath);
    struct stat st {};
    if (::lstat(target_path, &st) != 0) {
      return false;
    }
    return S_ISREG(st.st_mode) && st.st_dev == opened_dev_ &&
           st.st_ino == opened_ino_;
  }

  void set_active(bool active) noexcept {
    DeskMateMicShmLayout* layout = layout_.load(std::memory_order_acquire);
    if (layout == nullptr) {
      return;
    }
    layout->active.store(active ? 1U : 0U, std::memory_order_release);
    if (!active) {
      reset_silence();
    }
  }

  void set_muted(bool muted) noexcept {
    DeskMateMicShmLayout* layout = layout_.load(std::memory_order_acquire);
    if (layout == nullptr) {
      return;
    }
    layout->muted.store(muted ? 1U : 0U, std::memory_order_release);
  }

  void reset_silence() noexcept {
    DeskMateMicShmLayout* layout = layout_.load(std::memory_order_acquire);
    if (layout == nullptr) {
      return;
    }
    layout->active.store(0U, std::memory_order_release);
    layout->last_write_ns.store(0ULL, std::memory_order_release);
    const std::uint64_t w = layout->write_frames.load(std::memory_order_acquire);
    layout->read_frames.store(w, std::memory_order_release);
    std::memset(layout->samples, 0, sizeof(layout->samples));
  }

  // Writes S16LE PCM (1 or 2 channels) and returns normalized RMS level [0, 1].
  float write_pcm_s16le(const std::uint8_t* pcm_bytes, std::size_t byte_count,
                        std::uint32_t sample_rate_hz,
                        std::uint8_t channels) noexcept {
    DeskMateMicShmLayout* layout = layout_.load(std::memory_order_acquire);
    if (layout == nullptr || pcm_bytes == nullptr || byte_count < 2U) {
      return 0.0F;
    }
    const std::size_t ch = (channels == 2U) ? 2U : 1U;
    const std::size_t frame_bytes = ch * sizeof(std::int16_t);
    const std::size_t frame_count = byte_count / frame_bytes;
    if (frame_count == 0U) {
      return 0.0F;
    }
    if (sample_rate_hz > 0U) {
      layout->sample_rate = sample_rate_hz;
    }

    std::uint64_t w = layout->write_frames.load(std::memory_order_relaxed);
    const std::uint64_t r = layout->read_frames.load(std::memory_order_acquire);
    if (w >= r && (w - r) > kMicMaxQueuedFrames) {
      // Keep audio latency tight by advancing consumer cursor when backed up.
      layout->read_frames.store(w - (kMicMaxQueuedFrames / 2U),
                                std::memory_order_release);
    }

    double sum_sq = 0.0;
    const std::uint32_t mask = kMicRingCapacityFrames - 1U;
    for (std::size_t i = 0; i < frame_count; ++i) {
      float sample = 0.0F;
      if (ch == 1U) {
        std::int16_t s = 0;
        std::memcpy(&s, pcm_bytes + i * 2U, sizeof(s));
        sample = static_cast<float>(s) / 32768.0F;
      } else {
        std::int16_t l = 0;
        std::int16_t r_ch = 0;
        std::memcpy(&l, pcm_bytes + i * 4U, sizeof(l));
        std::memcpy(&r_ch, pcm_bytes + i * 4U + 2U, sizeof(r_ch));
        sample = (static_cast<float>(l) + static_cast<float>(r_ch)) / 65536.0F;
      }
      sample = std::clamp(sample, -1.0F, 1.0F);
      sum_sq += static_cast<double>(sample) * static_cast<double>(sample);
      layout->samples[static_cast<std::size_t>((w + i) & mask)] = sample;
    }

    layout->write_frames.store(w + frame_count, std::memory_order_release);
    layout->last_write_ns.store(monotonic_now_ns(), std::memory_order_release);
    layout->active.store(1U, std::memory_order_release);

    const float rms = static_cast<float>(
        std::sqrt(sum_sq / static_cast<double>(frame_count)));
    return std::clamp(rms, 0.0F, 1.0F);
  }

  void read_float_frames(float* out_interleaved, std::uint32_t frame_count,
                         std::uint32_t out_channels) noexcept {
    if (out_interleaved == nullptr || frame_count == 0U || out_channels == 0U) {
      return;
    }
    const std::size_t total_samples =
        static_cast<std::size_t>(frame_count) * out_channels;
    DeskMateMicShmLayout* layout = layout_.load(std::memory_order_acquire);
    if (layout == nullptr || layout->magic != kMicShmMagic) {
      std::memset(out_interleaved, 0, total_samples * sizeof(float));
      return;
    }
    const bool active = layout->active.load(std::memory_order_acquire) != 0U;
    const bool muted = layout->muted.load(std::memory_order_acquire) != 0U;
    const std::uint64_t last_ns =
        layout->last_write_ns.load(std::memory_order_acquire);
    const std::uint64_t now_ns = monotonic_now_ns();
    if (!active || muted || last_ns == 0ULL ||
        (now_ns > last_ns && (now_ns - last_ns) > kMicStaleTimeoutNs)) {
      std::memset(out_interleaved, 0, total_samples * sizeof(float));
      return;
    }

    std::uint64_t r = layout->read_frames.load(std::memory_order_relaxed);
    const std::uint64_t w = layout->write_frames.load(std::memory_order_acquire);
    if (w <= r) {
      std::memset(out_interleaved, 0, total_samples * sizeof(float));
      return;
    }
    std::uint64_t avail = w - r;
    if (avail > kMicRingCapacityFrames) {
      r = w - kMicMaxQueuedFrames;
      avail = kMicMaxQueuedFrames;
    }
    const std::uint32_t to_read = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(avail, frame_count));
    const std::uint32_t mask = kMicRingCapacityFrames - 1U;
    for (std::uint32_t i = 0; i < to_read; ++i) {
      const float s = layout->samples[static_cast<std::size_t>((r + i) & mask)];
      for (std::uint32_t c = 0; c < out_channels; ++c) {
        out_interleaved[static_cast<std::size_t>(i) * out_channels + c] = s;
      }
    }
    if (to_read < frame_count) {
      std::memset(
          out_interleaved + static_cast<std::size_t>(to_read) * out_channels,
          0,
          static_cast<std::size_t>(frame_count - to_read) * out_channels *
              sizeof(float));
    }
    layout->read_frames.store(r + to_read, std::memory_order_release);
  }

 private:
  std::atomic<DeskMateMicShmLayout*> layout_{nullptr};
  ShmOpenError last_error_{ShmOpenError::Ok};
  int last_errno_{0};
  dev_t opened_dev_{0};
  ino_t opened_ino_{0};
  bool has_opened_id_{false};
  std::string opened_path_;
};

}  // namespace deskmate::macos_mic
