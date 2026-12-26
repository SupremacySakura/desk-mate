#include "deskmate/platform/lan_host_service.hpp"
#include "deskmate/platform/utf8_path.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <sstream>
#include <thread>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <windows.h>
#include <aclapi.h>
#include <process.h>
#endif

namespace deskmate::platform {
namespace {

inline constexpr std::uint8_t kMsgTypePairHello = 0x01;
inline constexpr std::uint8_t kMsgTypeReconnectHello = 0x03;

std::int64_t current_epoch_seconds() noexcept {
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  return std::chrono::duration_cast<std::chrono::seconds>(now).count();
}

void write_le32(std::uint8_t* p, std::uint32_t v) noexcept {
  for (int i = 0; i < 4; ++i) {
    p[i] = static_cast<std::uint8_t>((v >> (i * 8)) & 0xffu);
  }
}

std::uint32_t read_le32(const std::uint8_t* p) noexcept {
  std::uint32_t v = 0;
  for (int i = 0; i < 4; ++i) {
    v |= static_cast<std::uint32_t>(p[i]) << (i * 8);
  }
  return v;
}

std::string json_escape(std::string_view input) {
  std::string out;
  out.reserve(input.size() + 8);
  for (const unsigned char ch : input) {
    switch (ch) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (ch < 0x20u) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(ch));
          out += buf;
        } else {
          out.push_back(static_cast<char>(ch));
        }
        break;
    }
  }
  return out;
}

// Minimal strict JSON string/number/object extractor for LanIdentityStore.
void skip_ws(std::string_view s, std::size_t& pos) noexcept {
  while (pos < s.size() &&
         (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' ||
          s[pos] == '\n')) {
    ++pos;
  }
}

bool parse_json_string(std::string_view s, std::size_t& pos, std::string& out) {
  skip_ws(s, pos);
  if (pos >= s.size() || s[pos] != '"') {
    return false;
  }
  ++pos;
  out.clear();
  while (pos < s.size()) {
    const char c = s[pos++];
    if (c == '"') {
      return true;
    }
    if (c == '\\') {
      if (pos >= s.size()) {
        return false;
      }
      const char esc = s[pos++];
      switch (esc) {
        case '"':
          out.push_back('"');
          break;
        case '\\':
          out.push_back('\\');
          break;
        case '/':
          out.push_back('/');
          break;
        case 'b':
          out.push_back('\b');
          break;
        case 'f':
          out.push_back('\f');
          break;
        case 'n':
          out.push_back('\n');
          break;
        case 'r':
          out.push_back('\r');
          break;
        case 't':
          out.push_back('\t');
          break;
        case 'u': {
          if (pos + 4 > s.size()) {
            return false;
          }
          unsigned int code = 0;
          for (int i = 0; i < 4; ++i) {
            const char h = s[pos++];
            code <<= 4;
            if (h >= '0' && h <= '9') {
              code |= static_cast<unsigned int>(h - '0');
            } else if (h >= 'a' && h <= 'f') {
              code |= static_cast<unsigned int>(h - 'a' + 10);
            } else if (h >= 'A' && h <= 'F') {
              code |= static_cast<unsigned int>(h - 'A' + 10);
            } else {
              return false;
            }
          }
          if (code < 0x80u) {
            out.push_back(static_cast<char>(code));
          } else if (code < 0x800u) {
            out.push_back(static_cast<char>(0xC0u | (code >> 6)));
            out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
          } else {
            out.push_back(static_cast<char>(0xE0u | (code >> 12)));
            out.push_back(static_cast<char>(0x80u | ((code >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
          }
          break;
        }
        default:
          return false;
      }
    } else {
      out.push_back(c);
    }
  }
  return false;
}

bool parse_json_int64(std::string_view s, std::size_t& pos, std::int64_t& out) {
  skip_ws(s, pos);
  if (pos >= s.size()) {
    return false;
  }
  bool neg = false;
  if (s[pos] == '-') {
    neg = true;
    ++pos;
  }
  if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') {
    return false;
  }
  constexpr std::uint64_t kMaxPos =
      static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
  const std::uint64_t limit = neg ? (kMaxPos + 1ULL) : kMaxPos;
  std::uint64_t val = 0;
  while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
    const std::uint64_t digit = static_cast<std::uint64_t>(s[pos] - '0');
    if (val > (limit - digit) / 10ULL) {
      return false;
    }
    val = val * 10ULL + digit;
    ++pos;
  }
  if (neg) {
    out = (val == kMaxPos + 1ULL) ? std::numeric_limits<std::int64_t>::min()
                                  : -static_cast<std::int64_t>(val);
  } else {
    out = static_cast<std::int64_t>(val);
  }
  return true;
}

inline constexpr int kMaxJsonDepth = 32;

bool skip_json_value(std::string_view s, std::size_t& pos, int depth = 0);

bool skip_json_object(std::string_view s, std::size_t& pos, int depth) {
  if (depth >= kMaxJsonDepth) {
    return false;
  }
  skip_ws(s, pos);
  if (pos >= s.size() || s[pos] != '{') {
    return false;
  }
  ++pos;
  skip_ws(s, pos);
  if (pos < s.size() && s[pos] == '}') {
    ++pos;
    return true;
  }
  while (pos < s.size()) {
    std::string key;
    if (!parse_json_string(s, pos, key)) {
      return false;
    }
    skip_ws(s, pos);
    if (pos >= s.size() || s[pos] != ':') {
      return false;
    }
    ++pos;
    if (!skip_json_value(s, pos, depth + 1)) {
      return false;
    }
    skip_ws(s, pos);
    if (pos < s.size() && s[pos] == ',') {
      ++pos;
      continue;
    }
    if (pos < s.size() && s[pos] == '}') {
      ++pos;
      return true;
    }
    return false;
  }
  return false;
}

bool skip_json_array(std::string_view s, std::size_t& pos, int depth) {
  if (depth >= kMaxJsonDepth) {
    return false;
  }
  skip_ws(s, pos);
  if (pos >= s.size() || s[pos] != '[') {
    return false;
  }
  ++pos;
  skip_ws(s, pos);
  if (pos < s.size() && s[pos] == ']') {
    ++pos;
    return true;
  }
  while (pos < s.size()) {
    if (!skip_json_value(s, pos, depth + 1)) {
      return false;
    }
    skip_ws(s, pos);
    if (pos < s.size() && s[pos] == ',') {
      ++pos;
      continue;
    }
    if (pos < s.size() && s[pos] == ']') {
      ++pos;
      return true;
    }
    return false;
  }
  return false;
}

bool skip_json_value(std::string_view s, std::size_t& pos, int depth) {
  if (depth >= kMaxJsonDepth) {
    return false;
  }
  skip_ws(s, pos);
  if (pos >= s.size()) {
    return false;
  }
  const char c = s[pos];
  if (c == '"') {
    std::string tmp;
    return parse_json_string(s, pos, tmp);
  }
  if (c == '{') {
    return skip_json_object(s, pos, depth);
  }
  if (c == '[') {
    return skip_json_array(s, pos, depth);
  }
  if (s.substr(pos, 4) == "true") {
    pos += 4;
    return true;
  }
  if (s.substr(pos, 5) == "false") {
    pos += 5;
    return true;
  }
  if (s.substr(pos, 4) == "null") {
    pos += 4;
    return true;
  }
  while (pos < s.size() &&
         (s[pos] == '-' || s[pos] == '+' || s[pos] == '.' || s[pos] == 'e' ||
          s[pos] == 'E' || (s[pos] >= '0' && s[pos] <= '9'))) {
    ++pos;
  }
  return true;
}

bool parse_trusted_device_object(std::string_view s, std::size_t& pos,
                                 TrustedLanDevice& out) {
  skip_ws(s, pos);
  if (pos >= s.size() || s[pos] != '{') {
    return false;
  }
  ++pos;
  TrustedLanDevice dev;
  bool has_pub = false;
  skip_ws(s, pos);
  if (pos < s.size() && s[pos] == '}') {
    ++pos;
    return false;
  }
  while (pos < s.size()) {
    std::string key;
    if (!parse_json_string(s, pos, key)) {
      return false;
    }
    skip_ws(s, pos);
    if (pos >= s.size() || s[pos] != ':') {
      return false;
    }
    ++pos;
    if (key == "fingerprint") {
      if (!parse_json_string(s, pos, dev.fingerprint)) {
        return false;
      }
    } else if (key == "ed25519_public") {
      std::string hex;
      if (!parse_json_string(s, pos, hex)) {
        return false;
      }
      std::vector<std::uint8_t> bytes;
      if (!deskmate::lan::hex_decode(hex, bytes) ||
          bytes.size() != deskmate::lan::kEd25519PublicKeySize) {
        return false;
      }
      std::memcpy(dev.ed25519_public.data(), bytes.data(), bytes.size());
      has_pub = true;
    } else if (key == "device_name") {
      if (!parse_json_string(s, pos, dev.device_name)) {
        return false;
      }
    } else if (key == "platform") {
      std::int64_t plat = 0;
      if (!parse_json_int64(s, pos, plat)) {
        return false;
      }
      dev.platform = deskmate::protocol::decode_client_platform(
          static_cast<std::uint32_t>(plat));
    } else if (key == "last_seen_epoch_s") {
      if (!parse_json_int64(s, pos, dev.last_seen_epoch_s)) {
        return false;
      }
    } else {
      if (!skip_json_value(s, pos)) {
        return false;
      }
    }
    skip_ws(s, pos);
    if (pos < s.size() && s[pos] == ',') {
      ++pos;
      continue;
    }
    if (pos < s.size() && s[pos] == '}') {
      ++pos;
      if (!has_pub) {
        return false;
      }
      dev.fingerprint =
          deskmate::lan::compute_device_fingerprint(dev.ed25519_public);
      out = std::move(dev);
      return true;
    }
    return false;
  }
  return false;
}

bool generate_6digit_pin(std::string& out_pin) {
  // Rejection sampling over 32-bit OS CSPRNG to avoid modulo bias and
  // avoid std::uniform_int_distribution.
  constexpr std::uint32_t kMod = 1'000'000U;
  constexpr std::uint32_t kLimit =
      (0xFFFFFFFFU / kMod) * kMod;  // 4294000000
  for (int attempt = 0; attempt < 32; ++attempt) {
    std::array<std::uint8_t, 4> buf{};
    if (!fill_os_random(buf)) {
      return false;
    }
    const std::uint32_t v = read_le32(buf.data());
    if (v < kLimit) {
      const std::uint32_t pin_val = v % kMod;
      char text[16];
      std::snprintf(text, sizeof(text), "%06u",
                    static_cast<unsigned int>(pin_val));
      out_pin.assign(text);
      return true;
    }
  }
  return false;
}

std::mutex& identity_file_io_mutex() {
  static std::mutex m;
  return m;
}

}  // namespace

// --- LanIdentityStore ---

LanIdentityStore::~LanIdentityStore() noexcept {
  deskmate::lan::secure_zero(host_seed_.data(), host_seed_.size());
}

bool LanIdentityStore::load_or_create(const std::string& path) {
  std::lock_guard<std::mutex> lock(mutex_);
  path_ = path;
  loaded_ = false;
  last_error_.clear();
  trusted_devices_.clear();

  if (!path_.empty()) {
    const std::filesystem::path file_path = utf8_to_fs_path(path_);
    std::string content;
    bool opened = false;
    {
      std::lock_guard<std::mutex> io_lock(identity_file_io_mutex());
      std::ifstream in(file_path, std::ios::binary);
      if (in.is_open()) {
        opened = true;
        std::ostringstream ss;
        ss << in.rdbuf();
        content = ss.str();
      }
    }
    if (opened) {
      std::size_t pos = 0;
      skip_ws(content, pos);
      bool parsed_seed = false;
      std::array<std::uint8_t, deskmate::lan::kEd25519SeedSize> seed{};
      std::vector<TrustedLanDevice> devices;

      if (pos < content.size() && content[pos] == '{') {
        ++pos;
        skip_ws(content, pos);
        bool ok = true;
        if (pos < content.size() && content[pos] != '}') {
          while (pos < content.size()) {
            std::string key;
            if (!parse_json_string(content, pos, key)) {
              ok = false;
              break;
            }
            skip_ws(content, pos);
            if (pos >= content.size() || content[pos] != ':') {
              ok = false;
              break;
            }
            ++pos;
            if (key == "host_ed25519_seed") {
              std::string hex;
              if (!parse_json_string(content, pos, hex)) {
                ok = false;
                break;
              }
              std::vector<std::uint8_t> bytes;
              if (!deskmate::lan::hex_decode(hex, bytes) ||
                  bytes.size() != deskmate::lan::kEd25519SeedSize) {
                ok = false;
                break;
              }
              std::memcpy(seed.data(), bytes.data(), bytes.size());
              deskmate::lan::secure_zero(bytes.data(), bytes.size());
              parsed_seed = true;
            } else if (key == "trusted_devices") {
              skip_ws(content, pos);
              if (pos >= content.size() || content[pos] != '[') {
                ok = false;
                break;
              }
              ++pos;
              skip_ws(content, pos);
              if (pos < content.size() && content[pos] == ']') {
                ++pos;
              } else {
                while (pos < content.size()) {
                  TrustedLanDevice dev;
                  if (!parse_trusted_device_object(content, pos, dev)) {
                    ok = false;
                    break;
                  }
                  devices.push_back(std::move(dev));
                  skip_ws(content, pos);
                  if (pos < content.size() && content[pos] == ',') {
                    ++pos;
                    continue;
                  }
                  if (pos < content.size() && content[pos] == ']') {
                    ++pos;
                    break;
                  }
                  ok = false;
                  break;
                }
              }
              if (!ok) {
                break;
              }
            } else {
              if (!skip_json_value(content, pos)) {
                ok = false;
                break;
              }
            }
            skip_ws(content, pos);
            if (pos < content.size() && content[pos] == ',') {
              ++pos;
              continue;
            }
            if (pos < content.size() && content[pos] == '}') {
              ++pos;
              break;
            }
            ok = false;
            break;
          }
        }
        if (ok && parsed_seed) {
          host_seed_ = seed;
          deskmate::lan::secure_zero(seed.data(), seed.size());
          deskmate::lan::ed25519_derive_public_key(host_seed_, host_public_);
          host_fingerprint_ =
              deskmate::lan::compute_device_fingerprint(host_public_);
          trusted_devices_ = std::move(devices);
          loaded_ = true;
          return true;
        }
        deskmate::lan::secure_zero(seed.data(), seed.size());
      }
    }
  }

  // Generate fresh Ed25519 identity.
  if (!fill_os_random(host_seed_)) {
    last_error_ = "fill_os_random failed";
    return false;
  }
  deskmate::lan::ed25519_derive_public_key(host_seed_, host_public_);
  host_fingerprint_ = deskmate::lan::compute_device_fingerprint(host_public_);
  loaded_ = true;
  if (!path_.empty()) {
    if (!save_locked()) {
      loaded_ = false;
      deskmate::lan::secure_zero(host_seed_.data(), host_seed_.size());
      host_public_.fill(0);
      host_fingerprint_.clear();
      return false;
    }
  }
  return true;
}

bool LanIdentityStore::save() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return save_locked();
}

bool LanIdentityStore::save_locked() const {
  if (!loaded_ || path_.empty()) {
    last_error_ = !loaded_ ? "store not loaded" : "empty storage path";
    return false;
  }

  std::lock_guard<std::mutex> io_lock(identity_file_io_mutex());

  std::error_code ec;
  const std::filesystem::path file_path = utf8_to_fs_path(path_);
  if (file_path.empty()) {
    last_error_ = "invalid storage path";
    return false;
  }
  if (file_path.has_parent_path()) {
    std::filesystem::create_directories(file_path.parent_path(), ec);
    if (ec) {
      last_error_ = "create_directories failed: " + ec.message() +
                    " (code=" + std::to_string(ec.value()) + ")";
      return false;
    }
  }

  std::string seed_hex = deskmate::lan::hex_encode(host_seed_);
  std::string payload;
  struct SecretStringGuard {
    std::string& s1;
    std::string& s2;
    ~SecretStringGuard() {
      if (!s1.empty()) {
        deskmate::lan::secure_zero(s1.data(), s1.size());
      }
      if (!s2.empty()) {
        deskmate::lan::secure_zero(s2.data(), s2.size());
      }
    }
  } secret_guard{seed_hex, payload};

  {
    std::ostringstream out;
    out << "{\n";
    out << "  \"version\": 2,\n";
    out << "  \"host_ed25519_seed\": \"" << seed_hex << "\",\n";
    out << "  \"host_fingerprint\": \"" << host_fingerprint_ << "\",\n";
    out << "  \"trusted_devices\": [";
    for (std::size_t i = 0; i < trusted_devices_.size(); ++i) {
      const auto& dev = trusted_devices_[i];
      if (i > 0) {
        out << ",";
      }
      out << "\n    {\n";
      out << "      \"fingerprint\": \"" << json_escape(dev.fingerprint)
          << "\",\n";
      out << "      \"ed25519_public\": \""
          << deskmate::lan::hex_encode(dev.ed25519_public) << "\",\n";
      out << "      \"device_name\": \"" << json_escape(dev.device_name)
          << "\",\n";
      out << "      \"platform\": " << static_cast<int>(dev.platform) << ",\n";
      out << "      \"last_seen_epoch_s\": " << dev.last_seen_epoch_s << "\n";
      out << "    }";
    }
    if (!trusted_devices_.empty()) {
      out << "\n  ";
    }
    out << "]\n}\n";
    payload = out.str();
  }

  static std::atomic<std::uint64_t> tmp_seq{0};
  const std::uint64_t seq = tmp_seq.fetch_add(1ULL, std::memory_order_relaxed);
#if defined(_WIN32)
  const std::string suffix = ".tmp." +
                             std::to_string(static_cast<unsigned long>(_getpid())) +
                             "." + std::to_string(seq);
  const std::filesystem::path tmp_path = append_fs_suffix(file_path, suffix);
  HANDLE h = CreateFileW(tmp_path.c_str(), GENERIC_WRITE, 0, nullptr,
                         CREATE_NEW,
                         FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                         nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    last_error_ = "create temp file failed (err=" +
                  std::to_string(GetLastError()) + ")";
    return false;
  }
  bool ok = true;
  std::size_t offset = 0;
  while (offset < payload.size()) {
    const DWORD chunk = static_cast<DWORD>(
        std::min<std::size_t>(payload.size() - offset, 65536U));
    DWORD written = 0;
    if (!WriteFile(h, payload.data() + offset, chunk, &written, nullptr) ||
        written == 0) {
      ok = false;
      break;
    }
    offset += static_cast<std::size_t>(written);
  }
  if (ok && !FlushFileBuffers(h)) {
    ok = false;
  }
  const DWORD write_err = ok ? 0 : GetLastError();
  CloseHandle(h);
  if (!ok) {
    DeleteFileW(tmp_path.c_str());
    last_error_ = "write temp file failed (err=" +
                  std::to_string(write_err) + ")";
    return false;
  }
  // Best-effort restrict file DACL to the current user owner SID.
  HANDLE token = nullptr;
  if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    DWORD needed = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    if (needed > 0 && needed <= 4096U) {
      std::vector<std::uint8_t> tok_buf(needed, 0);
      if (GetTokenInformation(token, TokenUser, tok_buf.data(), needed,
                              &needed)) {
        auto* tu = reinterpret_cast<TOKEN_USER*>(tok_buf.data());
        EXPLICIT_ACCESSW ea{};
        ea.grfAccessPermissions = GENERIC_ALL;
        ea.grfAccessMode = SET_ACCESS;
        ea.grfInheritance = NO_INHERITANCE;
        ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        ea.Trustee.TrusteeType = TRUSTEE_IS_USER;
        ea.Trustee.ptstrName = reinterpret_cast<LPWSTR>(tu->User.Sid);
        PACL acl = nullptr;
        if (SetEntriesInAclW(1, &ea, nullptr, &acl) == ERROR_SUCCESS &&
            acl != nullptr) {
          std::wstring p = tmp_path.wstring();
          (void)SetNamedSecurityInfoW(
              p.data(), SE_FILE_OBJECT,
              DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
              nullptr, nullptr, acl, nullptr);
          LocalFree(acl);
        }
      }
    }
    CloseHandle(token);
  }
  if (!MoveFileExW(tmp_path.c_str(), file_path.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    const DWORD mv_err = GetLastError();
    DeleteFileW(tmp_path.c_str());
    last_error_ = "rename failed (err=" + std::to_string(mv_err) + ")";
    return false;
  }
#else
  const std::string suffix = ".tmp." +
                             std::to_string(static_cast<unsigned long>(::getpid())) +
                             "." + std::to_string(seq);
  const std::filesystem::path tmp_path = append_fs_suffix(file_path, suffix);
  errno = 0;
  const int fd =
      ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
             0600);
  if (fd < 0) {
    last_error_ =
        "open temp file failed (errno=" + std::to_string(errno) + ")";
    return false;
  }
  (void)::fchmod(fd, 0600);
  bool ok = true;
  int saved_errno = 0;
  std::size_t offset = 0;
  while (offset < payload.size()) {
    const ssize_t n =
        ::write(fd, payload.data() + offset, payload.size() - offset);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      saved_errno = errno;
      ok = false;
      break;
    }
    if (n == 0) {
      saved_errno = EIO;
      ok = false;
      break;
    }
    offset += static_cast<std::size_t>(n);
  }
  if (ok && ::fsync(fd) != 0) {
    saved_errno = errno;
    ok = false;
  }
  if (::close(fd) != 0 && ok) {
    saved_errno = errno;
    ok = false;
  }
  if (!ok) {
    (void)::unlink(tmp_path.c_str());
    last_error_ =
        "write temp file failed (errno=" + std::to_string(saved_errno) + ")";
    return false;
  }
  if (::rename(tmp_path.c_str(), file_path.c_str()) != 0) {
    saved_errno = errno;
    (void)::unlink(tmp_path.c_str());
    last_error_ =
        "rename failed (errno=" + std::to_string(saved_errno) + ")";
    return false;
  }
  (void)::chmod(file_path.c_str(), 0600);
#endif
  last_error_.clear();
  return true;
}

bool LanIdentityStore::is_loaded() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return loaded_;
}

std::string LanIdentityStore::storage_path() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return path_;
}

std::string LanIdentityStore::last_error() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return last_error_;
}

std::array<std::uint8_t, deskmate::lan::kEd25519SeedSize>
LanIdentityStore::host_seed() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return host_seed_;
}

std::array<std::uint8_t, deskmate::lan::kEd25519PublicKeySize>
LanIdentityStore::host_public_key() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return host_public_;
}

std::string LanIdentityStore::host_fingerprint() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return host_fingerprint_;
}

bool LanIdentityStore::is_trusted(
    std::span<const std::uint8_t, deskmate::lan::kEd25519PublicKeySize>
        ed25519_pub) const {
  std::lock_guard<std::mutex> lock(mutex_);
  for (const auto& dev : trusted_devices_) {
    if (deskmate::lan::constant_time_equal(dev.ed25519_public, ed25519_pub)) {
      return true;
    }
  }
  return false;
}

std::vector<TrustedLanDevice> LanIdentityStore::trusted_devices() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return trusted_devices_;
}

std::size_t LanIdentityStore::trusted_count() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return trusted_devices_.size();
}

bool LanIdentityStore::trust_device(const deskmate::lan::LanPeerIdentity& peer,
                                    std::int64_t last_seen_epoch_s) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!loaded_) {
    return false;
  }
  const std::int64_t ts =
      last_seen_epoch_s > 0 ? last_seen_epoch_s : current_epoch_seconds();
  const std::string fp =
      deskmate::lan::compute_device_fingerprint(peer.ed25519_public);

  for (auto& dev : trusted_devices_) {
    if (deskmate::lan::constant_time_equal(dev.ed25519_public,
                                           peer.ed25519_public)) {
      dev.fingerprint = fp;
      if (!peer.device_name.empty()) {
        dev.device_name = peer.device_name;
      }
      if (peer.platform != deskmate::protocol::ClientPlatform::Unknown) {
        dev.platform = peer.platform;
      }
      dev.last_seen_epoch_s = ts;
      return path_.empty() ? true : save_locked();
    }
  }

  TrustedLanDevice entry;
  entry.fingerprint = fp;
  entry.ed25519_public = peer.ed25519_public;
  entry.device_name = peer.device_name;
  entry.platform = peer.platform;
  entry.last_seen_epoch_s = ts;
  trusted_devices_.push_back(std::move(entry));
  return path_.empty() ? true : save_locked();
}

bool LanIdentityStore::revoke_device(std::string_view fingerprint) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto prev_size = trusted_devices_.size();
  trusted_devices_.erase(
      std::remove_if(trusted_devices_.begin(), trusted_devices_.end(),
                     [fingerprint](const TrustedLanDevice& d) {
                       return d.fingerprint == fingerprint;
                     }),
      trusted_devices_.end());
  if (trusted_devices_.size() == prev_size) {
    return false;
  }
  return path_.empty() ? true : save_locked();
}

bool LanIdentityStore::clear_trusted_devices() {
  std::lock_guard<std::mutex> lock(mutex_);
  trusted_devices_.clear();
  return path_.empty() ? true : save_locked();
}

// --- LanPairingSessionManager ---

LanPairingSessionManager::LanPairingSessionManager(
    deskmate::protocol::MonotonicClock& clock, std::uint64_t qr_ttl_ns,
    std::uint32_t max_pin_failures, std::uint64_t pin_cooldown_ns)
    : clock_(clock),
      qr_ttl_ns_(qr_ttl_ns),
      pin_guard_(clock, max_pin_failures, pin_cooldown_ns) {}

LanPairingSessionManager::~LanPairingSessionManager() noexcept {
  if (!pin_.empty()) {
    deskmate::lan::secure_zero(pin_.data(), pin_.size());
  }
  deskmate::lan::secure_zero(qr_token_.data(), qr_token_.size());
}

bool LanPairingSessionManager::refresh_pairing() {
  std::lock_guard<std::mutex> lock(mutex_);
  std::string new_pin;
  std::array<std::uint8_t, 16> new_token{};
  if (!generate_6digit_pin(new_pin) || !fill_os_random(new_token)) {
    return false;
  }
  if (!pin_.empty()) {
    deskmate::lan::secure_zero(pin_.data(), pin_.size());
  }
  pin_ = std::move(new_pin);
  qr_token_ = new_token;
  deskmate::lan::secure_zero(new_token.data(), new_token.size());
  qr_created_ns_ = clock_.now_ns();
  ++pairing_generation_;
  qr_valid_ = true;
  qr_in_flight_ = false;
  pin_guard_.reset_for_new_pin();
  return true;
}

std::string LanPairingSessionManager::current_pin() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return pin_;
}

bool LanPairingSessionManager::current_pin_if_valid(
    std::string& out_pin, std::uint64_t& out_generation) const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (pin_.empty() || !pin_guard_.can_attempt()) {
    return false;
  }
  out_pin = pin_;
  out_generation = pairing_generation_;
  return true;
}

std::uint64_t LanPairingSessionManager::pairing_generation() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return pairing_generation_;
}

std::array<std::uint8_t, 16> LanPairingSessionManager::current_qr_token()
    const {
  std::lock_guard<std::mutex> lock(mutex_);
  return qr_token_;
}

std::string LanPairingSessionManager::current_qr_token_hex() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return deskmate::lan::hex_encode(qr_token_);
}

bool LanPairingSessionManager::is_pin_valid() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return !pin_.empty() && pin_guard_.can_attempt();
}

bool LanPairingSessionManager::is_pin_locked_out() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return pin_guard_.is_locked_out();
}

std::uint64_t LanPairingSessionManager::pin_cooldown_remaining_ns()
    const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return pin_guard_.cooldown_remaining_ns();
}

bool LanPairingSessionManager::is_qr_token_valid() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!qr_valid_) {
    return false;
  }
  const std::uint64_t now = clock_.now_ns();
  if (now < qr_created_ns_) {
    return false;
  }
  return (now - qr_created_ns_) <= qr_ttl_ns_;
}

std::uint64_t LanPairingSessionManager::qr_remaining_seconds() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!qr_valid_) {
    return 0;
  }
  const std::uint64_t now = clock_.now_ns();
  if (now < qr_created_ns_) {
    return 0;
  }
  const std::uint64_t elapsed = now - qr_created_ns_;
  if (elapsed >= qr_ttl_ns_) {
    return 0;
  }
  return (qr_ttl_ns_ - elapsed) / 1'000'000'000ULL;
}

bool LanPairingSessionManager::try_acquire_qr_token(
    std::array<std::uint8_t, 16>& out_token) noexcept {
  std::uint64_t ignored_generation = 0;
  return try_acquire_qr_token(out_token, ignored_generation);
}

bool LanPairingSessionManager::try_acquire_qr_token(
    std::array<std::uint8_t, 16>& out_token,
    std::uint64_t& out_generation) noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!qr_valid_ || qr_in_flight_) {
    return false;
  }
  const std::uint64_t now = clock_.now_ns();
  if (now < qr_created_ns_ || (now - qr_created_ns_) > qr_ttl_ns_) {
    return false;
  }
  qr_in_flight_ = true;
  out_token = qr_token_;
  out_generation = pairing_generation_;
  return true;
}

void LanPairingSessionManager::release_qr_token() noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  qr_in_flight_ = false;
}

void LanPairingSessionManager::release_qr_token(
    std::uint64_t generation) noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  if (generation != pairing_generation_) {
    return;
  }
  qr_in_flight_ = false;
}

void LanPairingSessionManager::consume_qr_token() noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  qr_valid_ = false;
  qr_in_flight_ = false;
  deskmate::lan::secure_zero(qr_token_.data(), qr_token_.size());
}

void LanPairingSessionManager::consume_qr_token(
    std::uint64_t generation) noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  if (generation != pairing_generation_) {
    return;
  }
  qr_valid_ = false;
  qr_in_flight_ = false;
  deskmate::lan::secure_zero(qr_token_.data(), qr_token_.size());
}

std::string LanPairingSessionManager::build_pairing_qr_uri(
    std::string_view local_ip, std::uint16_t tcp_port,
    std::string_view host_name, std::string_view host_fingerprint,
    bool allow_loopback) const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!qr_valid_ || local_ip.empty() || tcp_port == 0 ||
      host_fingerprint.size() != deskmate::lan::kDeviceFingerprintHexLen) {
    return {};
  }
  deskmate::lan::LanPairingEndpoint endpoint;
  endpoint.ip = std::string(local_ip);
  endpoint.port = tcp_port;
  endpoint.fingerprint_hex = std::string(host_fingerprint);
  endpoint.token = qr_token_;
  endpoint.name = std::string(host_name);
  return deskmate::lan::encode_pairing_uri(endpoint, allow_loopback);
}

// --- LanDiscoveryResponder ---

LanDiscoveryResponder::~LanDiscoveryResponder() noexcept { stop(); }

bool LanDiscoveryResponder::start(std::uint16_t udp_port, std::string host_name,
                                  std::string fingerprint, std::string os_tag,
                                  std::uint16_t tcp_port, bool allow_loopback,
                                  std::string_view bind_ip) {
  std::lock_guard<std::mutex> lock(mutex_);
  udp_.close();
  host_name_ = std::move(host_name);
  fingerprint_ = std::move(fingerprint);
  os_tag_ = std::move(os_tag);
  tcp_port_ = tcp_port;
  allow_loopback_ = allow_loopback;
  return udp_.bind(udp_port, /*allow_broadcast=*/true, bind_ip,
                   /*enlarge_buffers=*/false);
}

void LanDiscoveryResponder::stop() noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  udp_.close();
}

bool LanDiscoveryResponder::is_running() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return udp_.is_open();
}

std::uint16_t LanDiscoveryResponder::local_port() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return udp_.local_port();
}

void LanDiscoveryResponder::update_advertisement(std::string host_name,
                                                 std::string fingerprint,
                                                 std::uint16_t tcp_port) {
  std::lock_guard<std::mutex> lock(mutex_);
  host_name_ = std::move(host_name);
  fingerprint_ = std::move(fingerprint);
  tcp_port_ = tcp_port;
}

void LanDiscoveryResponder::set_usb_ips(std::vector<std::string> usb_ips) {
  std::lock_guard<std::mutex> lock(mutex_);
  usb_ips_.clear();
  for (auto& ip : usb_ips) {
    if (deskmate::lan::validate_lan_address(ip, allow_loopback_) !=
        deskmate::lan::LanPolicyError::Ok) {
      continue;
    }
    if (std::find(usb_ips_.begin(), usb_ips_.end(), ip) == usb_ips_.end()) {
      usb_ips_.push_back(std::move(ip));
    }
  }
}

std::string LanDiscoveryResponder::build_response_payload() const {
  std::ostringstream ss;
  ss << kLanDiscoveryResponsePrefix << "{\"v\":2,\"id\":\""
     << json_escape(fingerprint_) << "\",\"os\":\"" << json_escape(os_tag_)
     << "\",\"name\":\"" << json_escape(host_name_) << "\",\"fp\":\""
     << json_escape(fingerprint_) << "\",\"port\":" << tcp_port_;
  if (!usb_ips_.empty()) {
    ss << ",\"usbIps\":[";
    for (std::size_t i = 0; i < usb_ips_.size(); ++i) {
      if (i > 0) {
        ss << ",";
      }
      ss << "\"" << json_escape(usb_ips_[i]) << "\"";
    }
    ss << "]";
  }
  ss << "}";
  return ss.str();
}

std::size_t LanDiscoveryResponder::pump() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!udp_.is_open()) {
    return 0;
  }
  std::size_t responded = 0;
  std::array<std::uint8_t, 512> buf{};
  for (int i = 0; i < 32; ++i) {
    std::string peer_ip;
    std::uint16_t peer_port = 0;
    const auto res = udp_.recv_from(buf, peer_ip, peer_port, allow_loopback_);
    if (res.status != deskmate::protocol::IoStatus::Ok || res.bytes == 0) {
      break;
    }
    const std::string_view payload(
        reinterpret_cast<const char*>(buf.data()), res.bytes);
    if (payload.size() < kLanDiscoveryRequestPrefix.size() ||
        payload.substr(0, kLanDiscoveryRequestPrefix.size()) !=
            kLanDiscoveryRequestPrefix) {
      continue;
    }
    const std::string reply = build_response_payload();
    const auto sent = udp_.send_to(
        std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(reply.data()), reply.size()),
        peer_ip, peer_port, allow_loopback_);
    if (sent.status == deskmate::protocol::IoStatus::Ok) {
      ++responded;
    }
  }
  return responded;
}

// --- UDP bind packet helpers ---

std::array<std::uint8_t, kLanUdpBindPacketSize> build_udp_bind_packet(
    std::span<const std::uint8_t, deskmate::lan::kAeadKeySize> udp_video_key,
    std::uint32_t session_nonce) noexcept {
  std::array<std::uint8_t, kLanUdpBindPacketSize> pkt{};
  pkt[0] = 'D';
  pkt[1] = 'M';
  pkt[2] = 'B';
  pkt[3] = 'D';
  write_le32(pkt.data() + 4, session_nonce);
  const auto mac = deskmate::lan::hmac_sha256(
      udp_video_key, std::span<const std::uint8_t>(pkt.data(), 8));
  std::memcpy(pkt.data() + 8, mac.data(), 16);
  return pkt;
}

bool verify_udp_bind_packet(
    std::span<const std::uint8_t, deskmate::lan::kAeadKeySize> udp_video_key,
    std::uint32_t session_nonce,
    std::span<const std::uint8_t> datagram) noexcept {
  if (datagram.size() != kLanUdpBindPacketSize) {
    return false;
  }
  if (datagram[0] != 'D' || datagram[1] != 'M' || datagram[2] != 'B' ||
      datagram[3] != 'D') {
    return false;
  }
  if (read_le32(datagram.data() + 4) != session_nonce) {
    return false;
  }
  const auto expected = deskmate::lan::hmac_sha256(
      udp_video_key, datagram.subspan(0, 8));
  return deskmate::lan::constant_time_equal(
      datagram.subspan(8, 16),
      std::span<const std::uint8_t>(expected.data(), 16));
}

// --- LanUdpVideoSender shard accounting helpers ---

namespace {

bool record_lan_udp_shard_result_impl(
    LanUdpFrameSendAccounting& acc, std::size_t shard_index,
    bool is_parity, std::size_t datagram_size,
    deskmate::protocol::IoResult result) noexcept {
  if (result.status != deskmate::protocol::IoStatus::Ok ||
      result.bytes != datagram_size) {
    acc.partial_bytes =
        result.status == deskmate::protocol::IoStatus::Ok
            ? std::min<std::uint64_t>(result.bytes, datagram_size)
            : 0U;
    acc.failed_shard_index = shard_index;
    acc.failed = true;
    acc.has_failed_is_parity = true;
    acc.failed_is_parity = is_parity;
    return false;
  }
  acc.sent_bytes += result.bytes;
  ++acc.sent_datagrams;
  if (is_parity) {
    acc.sent_fec_bytes += result.bytes;
  } else {
    acc.sent_data_bytes += result.bytes;
  }
  return true;
}

}  // namespace

bool record_lan_udp_shard_result(
    LanUdpFrameSendAccounting& acc, std::size_t shard_index,
    std::size_t data_shards, std::size_t datagram_size,
    deskmate::protocol::IoResult result) noexcept {
  return record_lan_udp_shard_result_impl(
      acc, shard_index, shard_index >= data_shards, datagram_size, result);
}

bool record_lan_udp_shard_result(
    LanUdpFrameSendAccounting& acc, std::size_t shard_index,
    std::size_t data_shards, std::span<const std::uint8_t> datagram,
    deskmate::protocol::IoResult result) noexcept {
  const auto header_parity = lan_udp_datagram_is_parity(datagram);
  const bool is_parity =
      header_parity.has_value() ? *header_parity : (shard_index >= data_shards);
  return record_lan_udp_shard_result_impl(acc, shard_index, is_parity,
                                          datagram.size(), result);
}

LanVideoSendOutcome finalize_lan_udp_frame_send_accounting(
    LanLinkMetrics& metrics, const LanUdpFrameSendAccounting& acc,
    std::size_t data_shards) noexcept {
  if (acc.failed) {
    // A partially written frame is reported separately and is not promoted
    // to a successful UDP frame. Keep its real on-wire bytes visible without
    // conflating them with a complete frame or with TCP fallback bytes.
    metrics.udp_partial_bytes_sent += acc.partial_bytes;
    metrics.udp_bytes_sent += acc.sent_bytes + acc.partial_bytes;
    metrics.udp_datagrams_sent += acc.sent_datagrams;
    metrics.udp_data_bytes_sent += acc.sent_data_bytes;
    metrics.udp_fec_bytes_sent += acc.sent_fec_bytes;
    if (acc.partial_bytes != 0) {
      const bool failed_parity =
          acc.has_failed_is_parity ? acc.failed_is_parity
                                   : (acc.failed_shard_index >= data_shards);
      if (failed_parity) {
        metrics.udp_fec_bytes_sent += acc.partial_bytes;
      } else {
        metrics.udp_data_bytes_sent += acc.partial_bytes;
      }
    }
    ++metrics.udp_frames_failed;
    ++metrics.fallback_attempts;
    ++metrics.fallback_send_error_frames;
    return LanVideoSendOutcome::FallbackToTcp;
  }
  metrics.udp_bytes_sent += acc.sent_bytes;
  metrics.udp_datagrams_sent += acc.sent_datagrams;
  metrics.udp_data_bytes_sent += acc.sent_data_bytes;
  metrics.udp_fec_bytes_sent += acc.sent_fec_bytes;
  ++metrics.udp_frames_sent;
  return LanVideoSendOutcome::UdpSent;
}

LanUdpPacingPlan compute_lan_udp_pacing_plan(
    std::size_t total_shards, std::uint32_t pacing_interval_us) noexcept {
  if (total_shards <= deskmate::lan::kLanPacingShardThreshold ||
      pacing_interval_us == 0U) {
    return {};
  }
  LanUdpPacingPlan plan;
  plan.enabled = true;
  plan.interval_us =
      std::min<std::uint32_t>(pacing_interval_us, kLanPacingMaxIntervalUs);
  return plan;
}

LanPacingTimePoint compute_lan_udp_shard_deadline(
    LanPacingTimePoint anchor, std::size_t shard_index,
    const LanUdpPacingPlan& plan) noexcept {
  if (!plan.enabled || shard_index == 0U || plan.interval_us == 0U) {
    return anchor;
  }
  const std::uint64_t interval = plan.interval_us;
  const std::uint64_t max_offset = deskmate::lan::kLanPacingMaxSpreadUs;
  const std::uint64_t offset_us =
      shard_index > max_offset / interval
          ? max_offset
          : std::min<std::uint64_t>(
                static_cast<std::uint64_t>(shard_index) * interval, max_offset);
  return anchor + std::chrono::microseconds(offset_us);
}

const char* lan_udp_fallback_reason_name(LanUdpFallbackReason reason) noexcept {
  switch (reason) {
    case LanUdpFallbackReason::None:
      return "none";
    case LanUdpFallbackReason::LocalUdpOpenFailed:
      return "local_udp_open_failed";
    case LanUdpFallbackReason::ClientFallbackTcpFlag:
      return "client_fallback_tcp_flag";
    case LanUdpFallbackReason::HostBindTimeout:
      return "host_bind_timeout";
  }
  return "unknown";
}

const char* lan_udp_bind_timeout_path_name(
    LanUdpBindTimeoutPath path) noexcept {
  switch (path) {
    case LanUdpBindTimeoutPath::None:
      return "none";
    case LanUdpBindTimeoutPath::PumpBindPackets:
      return "pump_bind_packets";
    case LanUdpBindTimeoutPath::SendVideoFrame:
      return "send_video_frame";
  }
  return "unknown";
}

const char* lan_udp_state_name(LanUdpState state) noexcept {
  switch (state) {
    case LanUdpState::Idle:
      return "idle";
    case LanUdpState::UdpOpenFailed:
      return "udp_open_failed";
    case LanUdpState::AwaitingBind:
      return "awaiting_bind";
    case LanUdpState::UdpBound:
      return "udp_bound";
    case LanUdpState::UdpActive:
      return "udp_active";
    case LanUdpState::FallbackClientFlag:
      return "fallback_client_flag";
    case LanUdpState::FallbackHostBindTimeout:
      return "fallback_host_bind_timeout";
    case LanUdpState::LateBindAfterFallback:
      return "late_bind_after_fallback";
  }
  return "unknown";
}

namespace {

std::string fmt_lan_rel_ms(const LanLinkMetrics& m, bool valid,
                           std::uint64_t ts_ns, bool has_external_origin_ns,
                           std::uint64_t external_origin_ns) {
  if (!valid) {
    return "none";
  }
  const bool use_external = has_external_origin_ns;
  if (!use_external && !m.has_diag_origin_ns) {
    return "none";
  }
  const std::uint64_t origin =
      use_external ? external_origin_ns : m.diag_origin_ns;
  const std::uint64_t rel = ts_ns >= origin ? (ts_ns - origin) : 0U;
  char buf[32]{};
  std::snprintf(buf, sizeof(buf), "%.1f",
                static_cast<double>(rel) / 1'000'000.0);
  return std::string(buf);
}

}  // namespace

std::string format_lan_udp_diagnostics(const LanLinkMetrics& metrics,
                                       bool has_external_origin_ns,
                                       std::uint64_t external_origin_ns) {
  auto fmt = [&](bool valid, std::uint64_t ts_ns) {
    return fmt_lan_rel_ms(metrics, valid, ts_ns, has_external_origin_ns,
                          external_origin_ns);
  };
  std::ostringstream ss;
  ss << "lanUdpDiag[state=" << lan_udp_state_name(metrics.udp_state)
     << " udpOpen=" << (metrics.udp_open ? "true" : "false")
     << " streamId=" << metrics.diag_video_stream_id
     << " epoch=" << static_cast<unsigned>(metrics.diag_key_epoch)
     << " firstFb=" << lan_udp_fallback_reason_name(metrics.first_fallback_reason)
     << " activeFb="
     << lan_udp_fallback_reason_name(metrics.active_fallback_reason)
     << " latestFb="
     << lan_udp_fallback_reason_name(metrics.latest_fallback_reason)
     << " timeoutPath="
     << lan_udp_bind_timeout_path_name(metrics.host_bind_timeout_path)
     << " openFail=" << metrics.udp_open_failed_events
     << " clientFlag=" << metrics.client_fallback_flag_events
     << " clientFlagAfterFb=" << metrics.client_fallback_flag_after_fallback_events
     << " hostTimeout=" << metrics.host_bind_timeout_events
     << " lateBind=" << metrics.late_bind_events
     << " cfgRx=" << metrics.config_received_events
     << " cfgAck=" << metrics.config_ack_events
     << " cfgAckFail=" << metrics.config_ack_send_failed_events
     << " bindOk=" << metrics.bind_verified_events
     << " fbFrames[openFail=" << metrics.fallback_udp_open_failed_frames
     << " clientFlag=" << metrics.fallback_client_flag_frames
     << " hostTimeout=" << metrics.fallback_host_bind_timeout_frames << "]"
     << " firstCfgMs="
     << fmt(metrics.has_first_config_received_ns,
            metrics.first_config_received_ns)
     << " cfgMs="
     << fmt(metrics.has_config_received_ns, metrics.last_config_received_ns)
     << " firstAckGenMs="
     << fmt(metrics.has_first_config_ack_generated_ns,
            metrics.first_config_ack_generated_ns)
     << " ackGenMs="
     << fmt(metrics.has_config_ack_ns, metrics.last_config_ack_ns)
     << " bindMs="
     << fmt(metrics.has_bind_verified_ns, metrics.bind_verified_ns)
     << " firstUdpMs="
     << fmt(metrics.has_first_udp_sent_ns, metrics.first_udp_sent_ns)
     << " firstFbMs="
     << fmt(metrics.has_first_fallback_ns, metrics.first_fallback_ns)
     << " latestFbMs="
     << fmt(metrics.has_latest_fallback_ns, metrics.latest_fallback_ns)
     << " timeoutMs="
     << fmt(metrics.has_host_bind_timeout_ns, metrics.host_bind_timeout_ns)
     << " lateBindMs="
     << fmt(metrics.has_late_bind_ns, metrics.late_bind_ns) << "]";
  return ss.str();
}

// --- LanUdpVideoSender ---

LanUdpVideoSender::LanUdpVideoSender(
    std::array<std::uint8_t, deskmate::lan::kAeadKeySize> udp_video_key,
    std::uint32_t session_nonce, std::uint32_t initial_bitrate_kbps,
    std::uint32_t max_bitrate_kbps, std::uint32_t min_bitrate_kbps) noexcept
    : udp_key_(udp_video_key),
      session_nonce_(session_nonce),
      fragmenter_(udp_video_key, session_nonce, /*video_stream_id=*/1,
                  /*key_epoch=*/0, deskmate::lan::kDefaultLanShardPayload),
      abr_(initial_bitrate_kbps, max_bitrate_kbps, min_bitrate_kbps),
      configured_max_bitrate_kbps_(abr_.max_bitrate_kbps()) {
  metrics_.target_bitrate_kbps = abr_.target_bitrate_kbps();
}

LanUdpVideoSender::~LanUdpVideoSender() noexcept {
  stop();
  deskmate::lan::secure_zero(udp_key_.data(), udp_key_.size());
}

void LanUdpVideoSender::anchor_diag_origin_locked(
    std::uint64_t now_ns) noexcept {
  if (!metrics_.has_diag_origin_ns) {
    metrics_.has_diag_origin_ns = true;
    metrics_.diag_origin_ns = now_ns;
  }
}

void LanUdpVideoSender::record_fallback_locked(LanUdpFallbackReason reason,
                                               std::uint64_t now_ns) noexcept {
  anchor_diag_origin_locked(now_ns);
  if (metrics_.first_fallback_reason == LanUdpFallbackReason::None) {
    metrics_.first_fallback_reason = reason;
  }
  if (!metrics_.has_first_fallback_ns) {
    metrics_.has_first_fallback_ns = true;
    metrics_.first_fallback_ns = now_ns;
  }
  if (current_fallback_reason_ == LanUdpFallbackReason::None) {
    current_fallback_reason_ = reason;
  }
  metrics_.active_fallback_reason = current_fallback_reason_;
  metrics_.latest_fallback_reason = reason;
  metrics_.has_latest_fallback_ns = true;
  metrics_.latest_fallback_ns = now_ns;
}

void LanUdpVideoSender::refresh_udp_state_locked() noexcept {
  metrics_.udp_open = udp_.is_open();
  metrics_.udp_bound = udp_bound_;
  metrics_.fallback_tcp = fallback_tcp_;
  metrics_.udp_audio_active =
      !stopping_ && udp_.is_open() && udp_bound_ && !fallback_tcp_ &&
      udp_audio_negotiated_;
  metrics_.active_fallback_reason = current_fallback_reason_;
  metrics_.diag_video_stream_id = video_stream_id_;
  metrics_.diag_key_epoch = key_epoch_;
  if (!udp_.is_open()) {
    metrics_.udp_state =
        (local_udp_open_failed_ || metrics_.udp_open_failed_events > 0U ||
         metrics_.config_received_events > 0U)
            ? LanUdpState::UdpOpenFailed
            : LanUdpState::Idle;
    return;
  }
  if (fallback_tcp_) {
    if (late_bind_recorded_) {
      metrics_.udp_state = LanUdpState::LateBindAfterFallback;
      return;
    }
    switch (current_fallback_reason_) {
      case LanUdpFallbackReason::LocalUdpOpenFailed:
        metrics_.udp_state = LanUdpState::UdpOpenFailed;
        return;
      case LanUdpFallbackReason::HostBindTimeout:
        metrics_.udp_state = LanUdpState::FallbackHostBindTimeout;
        return;
      case LanUdpFallbackReason::ClientFallbackTcpFlag:
      case LanUdpFallbackReason::None:
        metrics_.udp_state = LanUdpState::FallbackClientFlag;
        return;
    }
  }
  if (udp_bound_) {
    metrics_.udp_state = metrics_.has_first_udp_sent_ns ? LanUdpState::UdpActive
                                                        : LanUdpState::UdpBound;
    return;
  }
  if (config_ack_ns_.has_value()) {
    metrics_.udp_state = LanUdpState::AwaitingBind;
    return;
  }
  metrics_.udp_state = LanUdpState::Idle;
}

void LanUdpVideoSender::check_bind_timeout_locked(
    std::uint64_t now_ns, LanUdpBindTimeoutPath path) noexcept {
  const bool was_fallback_tcp = fallback_tcp_;
  if (!udp_bound_ && config_ack_ns_.has_value() && now_ns >= *config_ack_ns_ &&
      (now_ns - *config_ack_ns_) >= kLanUdpBindTimeoutNs) {
    fallback_tcp_ = true;
    metrics_.fallback_tcp = true;
    if (!was_fallback_tcp && !host_bind_timeout_latched_) {
      host_bind_timeout_latched_ = true;
      ++metrics_.host_bind_timeout_events;
      metrics_.host_bind_timeout_path = path;
      metrics_.has_host_bind_timeout_ns = true;
      metrics_.host_bind_timeout_ns = now_ns;
      record_fallback_locked(LanUdpFallbackReason::HostBindTimeout, now_ns);
    }
    refresh_udp_state_locked();
  }
}

bool LanUdpVideoSender::start(std::uint16_t preferred_udp_port,
                              bool allow_loopback,
                              std::string_view bind_ip) {
  std::unique_lock<std::mutex> lock(mutex_);
  stopping_ = true;
  stopping_flag_.store(true, std::memory_order_release);
  udp_.shutdown_for_interrupt();
  send_done_cv_.wait(lock, [this]() { return in_flight_sends_ == 0; });
  stopping_ = false;
  stopping_flag_.store(false, std::memory_order_release);
  allow_loopback_ = allow_loopback;
  udp_.close();
  bool opened = udp_.bind(preferred_udp_port, /*allow_broadcast=*/false, bind_ip,
                          /*enlarge_buffers=*/true);
  if (!opened && preferred_udp_port != 0) {
    opened = udp_.bind(0, /*allow_broadcast=*/false, bind_ip,
                       /*enlarge_buffers=*/true);
  }
  if (opened) {
    local_udp_open_failed_ = false;
    if (current_fallback_reason_ == LanUdpFallbackReason::LocalUdpOpenFailed) {
      current_fallback_reason_ = LanUdpFallbackReason::None;
    }
  } else {
    local_udp_open_failed_ = true;
    current_fallback_reason_ = LanUdpFallbackReason::LocalUdpOpenFailed;
    ++metrics_.udp_open_failed_events;
    if (metrics_.first_fallback_reason == LanUdpFallbackReason::None) {
      metrics_.first_fallback_reason = LanUdpFallbackReason::LocalUdpOpenFailed;
    }
    metrics_.latest_fallback_reason =
        LanUdpFallbackReason::LocalUdpOpenFailed;
  }
  refresh_udp_state_locked();
  return opened;
}

void LanUdpVideoSender::stop() noexcept {
  std::unique_lock<std::mutex> lock(mutex_);
  stopping_ = true;
  stopping_flag_.store(true, std::memory_order_release);
  udp_.shutdown_for_interrupt();
  send_done_cv_.wait(lock, [this]() { return in_flight_sends_ == 0; });
  udp_.close();
  udp_bound_ = false;
  bound_peer_ip_.clear();
  bound_peer_port_ = 0;
  refresh_udp_state_locked();
}

bool LanUdpVideoSender::is_open() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return udp_.is_open();
}

std::uint16_t LanUdpVideoSender::local_port() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return udp_.local_port();
}

void LanUdpVideoSender::set_expected_peer_ip(std::string peer_ip) {
  std::lock_guard<std::mutex> lock(mutex_);
  expected_peer_ip_ = std::move(peer_ip);
}

void LanUdpVideoSender::reset_binding() noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  udp_bound_ = false;
  bound_peer_ip_.clear();
  bound_peer_port_ = 0;
  metrics_.udp_bound = false;
  refresh_udp_state_locked();
}

deskmate::protocol::LanVideoConfigMessage
LanUdpVideoSender::handle_video_config(
    const deskmate::protocol::LanVideoConfigMessage& request,
    std::uint64_t now_ns) {
  std::lock_guard<std::mutex> lock(mutex_);

  const std::uint16_t shard_payload = std::clamp<std::uint16_t>(
      request.max_shard_payload == 0
          ? static_cast<std::uint16_t>(deskmate::lan::kDefaultLanShardPayload)
          : request.max_shard_payload,
      deskmate::protocol::kLanMinShardPayload,
      deskmate::protocol::kLanMaxShardPayload);

  bool stream_changed = false;
  if (request.video_stream_id != 0) {
    if (video_stream_id_ != 0 &&
        (video_stream_id_ != request.video_stream_id ||
         key_epoch_ != request.key_epoch)) {
      stream_changed = true;
      reset_stream_metrics_locked(/*stream_changed=*/true);
    }
    video_stream_id_ = request.video_stream_id;
  }
  fec_mode_ = request.fec_mode;
  key_epoch_ = request.key_epoch;
  fragmenter_.set_max_shard_payload(shard_payload);
  fragmenter_.update_stream(video_stream_id_, key_epoch_);

  anchor_diag_origin_locked(now_ns);
  ++metrics_.config_received_events;
  if (!metrics_.has_first_config_received_ns) {
    metrics_.has_first_config_received_ns = true;
    metrics_.first_config_received_ns = now_ns;
  }
  metrics_.has_config_received_ns = true;
  metrics_.last_config_received_ns = now_ns;

  const bool client_requested_tcp =
      (request.flags & deskmate::protocol::kLanVideoConfigFlagFallbackTcp) != 0;
  const bool client_multi_block =
      (request.flags & deskmate::protocol::kLanVideoConfigFlagMultiBlockUdp) !=
      0;
  const bool client_udp_audio =
      (request.flags & deskmate::protocol::kLanVideoConfigFlagUdpAudio) != 0;
  if (stream_changed) {
    has_prev_audio_ = false;
  }
  const bool had_prior_fallback =
      !stream_changed &&
      (fallback_tcp_ || current_fallback_reason_ != LanUdpFallbackReason::None);
  fallback_tcp_ = client_requested_tcp;
  metrics_.fallback_tcp = fallback_tcp_;
  const bool enable_multi_block =
      client_multi_block && !fallback_tcp_ && udp_.is_open();
  const bool enable_udp_audio =
      client_udp_audio && !fallback_tcp_ && udp_.is_open();
  udp_audio_negotiated_ = enable_udp_audio;
  fragmenter_.set_multi_block_enabled(enable_multi_block);
  if (client_requested_tcp) {
    ++metrics_.client_fallback_flag_events;
    if (had_prior_fallback) {
      ++metrics_.client_fallback_flag_after_fallback_events;
    }
    record_fallback_locked(LanUdpFallbackReason::ClientFallbackTcpFlag, now_ns);
  } else if (!udp_.is_open()) {
    record_fallback_locked(LanUdpFallbackReason::LocalUdpOpenFailed, now_ns);
  } else {
    // Same-stream re-negotiation back to UDP ends the previous continuous
    // fallback episode and unlocks the per-episode timeout latch so a future
    // timeout on the new UDP attempt is recorded once without double-counting
    // pump_bind_packets and send_video_frame.
    current_fallback_reason_ = LanUdpFallbackReason::None;
    host_bind_timeout_latched_ = false;
    late_bind_recorded_ = false;
  }
  if (!fallback_tcp_ && !udp_bound_) {
    config_ack_ns_ = now_ns;
  }

  deskmate::protocol::LanVideoConfigMessage ack;
  ack.version = deskmate::protocol::kLanVideoConfigEncodingVersion;
  ack.flags = deskmate::protocol::kLanVideoConfigFlagAck;
  if (fallback_tcp_ || !udp_.is_open()) {
    ack.flags |= deskmate::protocol::kLanVideoConfigFlagFallbackTcp;
  } else {
    if (enable_multi_block) {
      ack.flags |= deskmate::protocol::kLanVideoConfigFlagMultiBlockUdp;
    }
    if (enable_udp_audio) {
      ack.flags |= deskmate::protocol::kLanVideoConfigFlagUdpAudio;
    }
  }
  ack.udp_port = udp_.is_open() ? udp_.local_port() : 0;
  ack.max_shard_payload = shard_payload;
  ack.fec_mode = fec_mode_;
  ack.key_epoch = key_epoch_;
  ack.video_stream_id = video_stream_id_;
  ++metrics_.config_ack_events;
  if (!metrics_.has_first_config_ack_generated_ns) {
    metrics_.has_first_config_ack_generated_ns = true;
    metrics_.first_config_ack_generated_ns = now_ns;
  }
  metrics_.has_config_ack_ns = true;
  metrics_.last_config_ack_ns = now_ns;
  refresh_udp_state_locked();
  return ack;
}

bool LanUdpVideoSender::pump_bind_packets(std::uint64_t now_ns) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!udp_.is_open()) {
    return false;
  }
  bool newly_bound = false;
  std::array<std::uint8_t, 256> buf{};
  for (int i = 0; i < 32; ++i) {
    std::string peer_ip;
    std::uint16_t peer_port = 0;
    const auto res = udp_.recv_from(buf, peer_ip, peer_port, allow_loopback_);
    if (res.status != deskmate::protocol::IoStatus::Ok || res.bytes == 0) {
      break;
    }
    if (!expected_peer_ip_.empty() && peer_ip != expected_peer_ip_) {
      continue;
    }
    if (udp_bound_ &&
        (peer_ip != bound_peer_ip_ || peer_port != bound_peer_port_)) {
      continue;
    }
    if (verify_udp_bind_packet(
            udp_key_, session_nonce_,
            std::span<const std::uint8_t>(buf.data(), res.bytes))) {
      udp_bound_ = true;
      bound_peer_ip_ = std::move(peer_ip);
      bound_peer_port_ = peer_port;
      metrics_.udp_bound = true;
      newly_bound = true;
      anchor_diag_origin_locked(now_ns);
      ++metrics_.bind_verified_events;
      if (!metrics_.has_bind_verified_ns) {
        metrics_.has_bind_verified_ns = true;
        metrics_.bind_verified_ns = now_ns;
      }
      if (fallback_tcp_) {
        ++metrics_.late_bind_events;
        late_bind_recorded_ = true;
        if (!metrics_.has_late_bind_ns) {
          metrics_.has_late_bind_ns = true;
          metrics_.late_bind_ns = now_ns;
        }
      }
      refresh_udp_state_locked();
    }
  }
  check_bind_timeout_locked(now_ns, LanUdpBindTimeoutPath::PumpBindPackets);
  return newly_bound;
}

std::uint32_t LanUdpVideoSender::on_transport_feedback(
    const deskmate::protocol::LanTransportFeedbackMessage& feedback) noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  const std::uint32_t target = abr_.update(feedback);
  metrics_.rtt_us = feedback.rtt_us;
  metrics_.jitter_us = feedback.jitter_us;
  metrics_.loss_ppm = feedback.loss_ppm;
  metrics_.fec_recovered_frames += feedback.fec_recovered_frames;
  metrics_.unrecoverable_frames += feedback.unrecoverable_frames;
  metrics_.rx_bitrate_kbps = feedback.rx_bitrate_kbps;
  metrics_.target_bitrate_kbps = target;
  return target;
}

void LanUdpVideoSender::set_max_bitrate_kbps(
    std::uint32_t max_bitrate_kbps) noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  if (abr_.max_bitrate_kbps() == max_bitrate_kbps) {
    return;
  }
  abr_.set_max_bitrate_kbps(max_bitrate_kbps);
  metrics_.target_bitrate_kbps = abr_.target_bitrate_kbps();
}

void LanUdpVideoSender::set_stream_bitrate_limit_mbps(
    std::uint16_t max_mbps) noexcept {
  set_max_bitrate_kbps(max_mbps == 0
                           ? configured_max_bitrate_kbps_
                           : std::min(configured_max_bitrate_kbps_,
                                      static_cast<std::uint32_t>(max_mbps) * 1000U));
}

LanVideoSendOutcome LanUdpVideoSender::try_send_session_frame(
    const deskmate::protocol::HostSession& session,
    std::span<const std::uint8_t> annex_b_frame, std::uint64_t timestamp_us,
    bool is_keyframe, std::uint64_t now_ns) {
  const auto& stream = session.active_video_stream();
  const bool not_streaming =
      (session.state() != deskmate::protocol::SessionState::Streaming) ||
      !stream;
  const bool pending_idr = session.pending_idr_request().has_value();
  const bool pending_tcp_bytes = (session.pending_video_bytes() != 0);
  if (not_streaming || pending_idr || pending_tcp_bytes) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      ++metrics_.fallback_session_gate_frames;
      if (not_streaming) {
        ++metrics_.fallback_session_not_streaming;
      }
      if (pending_idr) {
        ++metrics_.fallback_session_pending_idr;
      }
      if (pending_tcp_bytes) {
        ++metrics_.fallback_session_pending_tcp_bytes;
      }
      ++metrics_.fallback_attempts;
    }
    return LanVideoSendOutcome::FallbackToTcp;
  }
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stream->video_stream_id != video_stream_id_) {
      ++metrics_.fallback_stream_mismatch_frames;
      ++metrics_.fallback_attempts;
      return LanVideoSendOutcome::FallbackToTcp;
    }
  }
  return send_video_frame(annex_b_frame, timestamp_us, is_keyframe, false, now_ns);
}

LanVideoSendOutcome LanUdpVideoSender::send_video_frame(
    std::span<const std::uint8_t> annex_b_frame, std::uint64_t timestamp_us,
    bool is_keyframe, bool is_recovery_idr, std::uint64_t now_ns) {
  std::vector<std::vector<std::uint8_t>> datagrams;
  std::uint32_t pacing_us = 0;
  std::string peer_ip;
  std::uint16_t peer_port = 0;
  bool allow_loopback = false;
  std::size_t data_shards = 0;

  {
    std::lock_guard<std::mutex> lock(mutex_);
    check_bind_timeout_locked(now_ns, LanUdpBindTimeoutPath::SendVideoFrame);

    if (stopping_ || !udp_.is_open() || !udp_bound_ || fallback_tcp_) {
      if (fallback_tcp_) {
        ++metrics_.fallback_config_frames;
        switch (current_fallback_reason_) {
          case LanUdpFallbackReason::LocalUdpOpenFailed:
            ++metrics_.fallback_udp_open_failed_frames;
            break;
          case LanUdpFallbackReason::ClientFallbackTcpFlag:
            ++metrics_.fallback_client_flag_frames;
            break;
          case LanUdpFallbackReason::HostBindTimeout:
            ++metrics_.fallback_host_bind_timeout_frames;
            break;
          case LanUdpFallbackReason::None:
            break;
        }
      } else {
        ++metrics_.fallback_no_bind_frames;
        if (!udp_.is_open()) {
          ++metrics_.fallback_udp_open_failed_frames;
          if (local_udp_open_failed_ && !metrics_.has_first_fallback_ns) {
            record_fallback_locked(LanUdpFallbackReason::LocalUdpOpenFailed,
                                   now_ns);
          }
        }
      }
      ++metrics_.fallback_attempts;
      refresh_udp_state_locked();
      return LanVideoSendOutcome::FallbackToTcp;
    }
    if (annex_b_frame.size() > fragmenter_.max_udp_frame_bytes()) {
      ++metrics_.fallback_attempts;
      ++metrics_.fallback_frame_too_large_frames;
      return LanVideoSendOutcome::FallbackToTcp;
    }

    const auto frag = fragmenter_.fragment_and_encrypt(
        annex_b_frame, ++frame_seq_, timestamp_us, is_keyframe, is_recovery_idr,
        metrics_.loss_ppm, fec_mode_);
    if (frag.status != deskmate::lan::LanFragmentStatus::Ok) {
      ++metrics_.fallback_attempts;
      ++metrics_.fallback_send_error_frames;
      return LanVideoSendOutcome::Error;
    }

    datagrams = std::move(frag.datagrams);
    pacing_us = frag.pacing_interval_us;
    data_shards = frag.total_data_shards != 0
                      ? frag.total_data_shards
                      : frag.data_shards;
    peer_ip = bound_peer_ip_;
    peer_port = bound_peer_port_;
    allow_loopback = allow_loopback_;
    ++in_flight_sends_;
  }

  struct InFlightSendGuard {
    LanUdpVideoSender& self;
    ~InFlightSendGuard() noexcept {
      std::lock_guard<std::mutex> lock(self.mutex_);
      if (self.in_flight_sends_ > 0) {
        --self.in_flight_sends_;
      }
      if (self.in_flight_sends_ == 0) {
        self.send_done_cv_.notify_all();
      }
    }
  } in_flight_guard{*this};

  const LanUdpFrameSendAccounting acc = send_lan_udp_burst_paced_shards(
      datagrams, data_shards, pacing_us, deskmate::lan::kLanPacingBurstSize,
      [&](std::size_t /*shard_index*/,
          std::span<const std::uint8_t> datagram) {
        if (stopping_flag_.load(std::memory_order_acquire)) {
          return deskmate::protocol::IoResult{
              deskmate::protocol::IoStatus::Closed, 0};
        }
        return udp_.send_to(datagram, peer_ip, peer_port, allow_loopback);
      },
      []() noexcept { return std::chrono::steady_clock::now(); },
      [](LanPacingTimePoint deadline) {
        std::this_thread::sleep_until(deadline);
      });

  std::lock_guard<std::mutex> lock(mutex_);
  const auto outcome =
      finalize_lan_udp_frame_send_accounting(metrics_, acc, data_shards);
  if (outcome == LanVideoSendOutcome::UdpSent &&
      !metrics_.has_first_udp_sent_ns) {
    anchor_diag_origin_locked(now_ns);
    metrics_.has_first_udp_sent_ns = true;
    metrics_.first_udp_sent_ns = now_ns;
    refresh_udp_state_locked();
  }
  return outcome;
}

void LanUdpVideoSender::record_config_ack_send_failed() noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  ++metrics_.config_ack_send_failed_events;
}

void LanUdpVideoSender::record_tcp_fallback_queued(bool queued) noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  if (queued) {
    ++metrics_.fallback_tcp_queued_frames;
  } else {
    ++metrics_.fallback_tcp_rejected_frames;
  }
  if (metrics_.fallback_attempts > metrics_.fallback_resolved_attempts) {
    ++metrics_.fallback_resolved_attempts;
  }
  metrics_.fallback_tcp_sent_frames = metrics_.fallback_tcp_queued_frames;
  metrics_.tcp_fallback_frames = metrics_.fallback_tcp_queued_frames;
}

void LanUdpVideoSender::record_tcp_fallback_sent(bool sent) noexcept {
  record_tcp_fallback_queued(sent);
}

void LanUdpVideoSender::reset_stream_metrics() noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  reset_stream_metrics_locked(/*stream_changed=*/false);
}

void LanUdpVideoSender::reset_stream_metrics_locked(
    bool stream_changed) noexcept {
  const std::uint32_t rtt_us = metrics_.rtt_us;
  const std::uint32_t jitter_us = metrics_.jitter_us;
  const std::uint32_t loss_ppm = metrics_.loss_ppm;
  const std::uint32_t rx_bitrate_kbps = metrics_.rx_bitrate_kbps;
  const bool has_origin = metrics_.has_diag_origin_ns;
  const std::uint64_t origin_ns = metrics_.diag_origin_ns;
  const std::uint64_t udp_audio_sent = metrics_.udp_audio_sent;
  PrevStreamLanSummary next_prev = metrics_.prev_stream;
  if (stream_changed) {
    const bool has_activity =
        video_stream_id_ != 0 || metrics_.udp_frames_sent > 0 ||
        metrics_.udp_bytes_sent > 0 || metrics_.fallback_attempts > 0 ||
        metrics_.config_received_events > 0 ||
        metrics_.bind_verified_events > 0;
    if (has_activity) {
      next_prev.valid = true;
      next_prev.stream_id = video_stream_id_;
      next_prev.udp_sent_frames = metrics_.udp_frames_sent;
      next_prev.udp_bytes = metrics_.udp_bytes_sent;
      next_prev.fallback_tcp_queued = metrics_.fallback_tcp_queued_frames;
      next_prev.fallback_frame_too_large =
          metrics_.fallback_frame_too_large_frames;
      next_prev.fallback_no_bind = metrics_.fallback_no_bind_frames;
      next_prev.fallback_session_gate = metrics_.fallback_session_gate_frames;
      next_prev.fallback_session_pending_tcp_bytes =
          metrics_.fallback_session_pending_tcp_bytes;
      next_prev.cfg_rx = metrics_.config_received_events;
      next_prev.bind_ok = metrics_.bind_verified_events;
      next_prev.first_cfg_ms =
          (has_origin && metrics_.has_first_config_received_ns)
              ? static_cast<std::int64_t>(
                    (metrics_.first_config_received_ns >= origin_ns
                         ? metrics_.first_config_received_ns - origin_ns
                         : 0U) /
                    1'000'000U)
              : -1;
      next_prev.bind_ms =
          (has_origin && metrics_.has_bind_verified_ns)
              ? static_cast<std::int64_t>(
                    (metrics_.bind_verified_ns >= origin_ns
                         ? metrics_.bind_verified_ns - origin_ns
                         : 0U) /
                    1'000'000U)
              : -1;
    }
  }
  const bool keep_active_fallback =
      !stream_changed &&
      (fallback_tcp_ || (local_udp_open_failed_ && !udp_.is_open()));
  if (!keep_active_fallback) {
    current_fallback_reason_ = LanUdpFallbackReason::None;
    host_bind_timeout_latched_ = false;
    late_bind_recorded_ = false;
  }
  metrics_ = LanLinkMetrics{};
  metrics_.rtt_us = rtt_us;
  metrics_.jitter_us = jitter_us;
  metrics_.loss_ppm = loss_ppm;
  metrics_.rx_bitrate_kbps = rx_bitrate_kbps;
  metrics_.target_bitrate_kbps = abr_.target_bitrate_kbps();
  metrics_.udp_bound = udp_bound_;
  metrics_.fallback_tcp = fallback_tcp_;
  metrics_.has_diag_origin_ns = has_origin;
  metrics_.diag_origin_ns = origin_ns;
  metrics_.prev_stream = next_prev;
  metrics_.udp_audio_sent = udp_audio_sent;
  refresh_udp_state_locked();
}

bool LanUdpVideoSender::udp_audio_active() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return !stopping_ && udp_.is_open() && udp_bound_ && !fallback_tcp_ &&
         udp_audio_negotiated_;
}

bool LanUdpVideoSender::send_audio_frame(
    const deskmate::protocol::AudioFrame& frame, std::uint64_t timestamp_us,
    std::uint64_t now_ns) {
  std::optional<std::vector<std::uint8_t>> primary_dgram;
  std::optional<std::vector<std::uint8_t>> redundant_dgram;
  std::string peer_ip;
  std::uint16_t peer_port = 0;
  bool allow_loopback = false;

  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_ || !udp_.is_open() || !udp_bound_ || fallback_tcp_ ||
        !udp_audio_negotiated_) {
      return false;
    }

    const std::uint32_t seq = audio_seq_ + 1U;
    primary_dgram = deskmate::lan::encrypt_lan_udp_audio_datagram(
        udp_key_, session_nonce_, key_epoch_, seq, /*is_redundant=*/false,
        timestamp_us, frame);
    if (!primary_dgram.has_value()) {
      return false;
    }

    const bool send_redundant =
        has_prev_audio_ && prev_audio_key_epoch_ == key_epoch_ &&
        prev_audio_seq_ + 1U == seq && now_ns >= prev_audio_sent_ns_ &&
        (now_ns - prev_audio_sent_ns_) <=
            deskmate::lan::kLanUdpAudioRedundancyMaxGapNs;
    if (send_redundant) {
      redundant_dgram = deskmate::lan::encrypt_lan_udp_audio_datagram(
          udp_key_, session_nonce_, key_epoch_, prev_audio_seq_,
          /*is_redundant=*/true, prev_audio_ts_us_, prev_audio_frame_);
    }

    audio_seq_ = seq;
    has_prev_audio_ = true;
    prev_audio_key_epoch_ = key_epoch_;
    prev_audio_seq_ = seq;
    prev_audio_ts_us_ = timestamp_us;
    prev_audio_sent_ns_ = now_ns;
    prev_audio_frame_ = frame;

    peer_ip = bound_peer_ip_;
    peer_port = bound_peer_port_;
    allow_loopback = allow_loopback_;
    ++in_flight_sends_;
  }

  struct InFlightSendGuard {
    LanUdpVideoSender& self;
    ~InFlightSendGuard() noexcept {
      std::lock_guard<std::mutex> lock(self.mutex_);
      if (self.in_flight_sends_ > 0) {
        --self.in_flight_sends_;
      }
      if (self.in_flight_sends_ == 0) {
        self.send_done_cv_.notify_all();
      }
    }
  } in_flight_guard{*this};

  if (stopping_flag_.load(std::memory_order_acquire)) {
    return false;
  }
  const auto primary_res =
      udp_.send_to(*primary_dgram, peer_ip, peer_port, allow_loopback);
  if (primary_res.status != deskmate::protocol::IoStatus::Ok ||
      primary_res.bytes != primary_dgram->size()) {
    return false;
  }
  if (redundant_dgram.has_value() &&
      !stopping_flag_.load(std::memory_order_acquire)) {
    (void)udp_.send_to(*redundant_dgram, peer_ip, peer_port, allow_loopback);
  }

  std::lock_guard<std::mutex> lock(mutex_);
  ++metrics_.udp_audio_sent;
  return true;
}

bool LanUdpVideoSender::is_udp_bound() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return udp_bound_;
}

bool LanUdpVideoSender::is_fallback_tcp() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return fallback_tcp_;
}

LanLinkMetrics LanUdpVideoSender::metrics() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return metrics_;
}

// --- LanHostServer ---

class LanHostServer::PrefixedByteIo final : public deskmate::protocol::ByteIo {
 public:
  PrefixedByteIo(TcpByteIo& inner, std::vector<std::uint8_t> prefix)
      : inner_(inner), prefix_(std::move(prefix)) {}

  [[nodiscard]] deskmate::protocol::IoResult read(
      std::span<std::uint8_t> destination) override {
    if (offset_ < prefix_.size()) {
      const std::size_t avail = prefix_.size() - offset_;
      const std::size_t take = std::min(avail, destination.size());
      std::memcpy(destination.data(), prefix_.data() + offset_, take);
      offset_ += take;
      if (offset_ == prefix_.size()) {
        prefix_.clear();
        offset_ = 0;
      }
      return {deskmate::protocol::IoStatus::Ok, take};
    }
    return inner_.read(destination);
  }

  [[nodiscard]] deskmate::protocol::IoResult write(
      std::span<const std::uint8_t> source) override {
    return inner_.write(source);
  }

  [[nodiscard]] deskmate::protocol::IoResult write_with_completion(
      std::span<const std::uint8_t> source,
      std::function<void(deskmate::protocol::WriteCompletion)> on_complete)
      override {
    return inner_.write_with_completion(source, std::move(on_complete));
  }

  void cancel() override { inner_.cancel(); }

 private:
  TcpByteIo& inner_;
  std::vector<std::uint8_t> prefix_;
  std::size_t offset_{0};
};

struct LanHostServer::PendingConnection {
  std::unique_ptr<TcpByteIo> tcp_io;
  std::vector<std::uint8_t> peek_buf;
  std::unique_ptr<PrefixedByteIo> prefixed_io;
  std::unique_ptr<deskmate::lan::LanHandshake> handshake;
  deskmate::lan::LanHandshakeMode mode{
      deskmate::lan::LanHandshakeMode::FirstPairPin};
  std::uint64_t accepted_ns{0};
  LanPairingSessionManager* qr_owner{nullptr};
  std::uint64_t qr_generation{0};
  std::uint64_t pin_generation{0};
  bool holds_qr_token{false};
  bool holds_pin_slot{false};
  bool done{false};

  ~PendingConnection() noexcept {
    if (holds_qr_token && qr_owner != nullptr) {
      qr_owner->release_qr_token(qr_generation);
    }
  }
};

LanHostServer::LanHostServer(LanIdentityStore& identity_store,
                             LanPairingSessionManager& pairing_manager,
                             deskmate::protocol::MonotonicClock& clock)
    : identity_store_(identity_store),
      pairing_manager_(pairing_manager),
      clock_(clock) {}

LanHostServer::~LanHostServer() noexcept { stop(); }

bool LanHostServer::start(const LanHostServerConfig& config) {
  stop();
  config_ = config;
  return listener_.listen(config_.tcp_port, config_.bind_ip);
}

void LanHostServer::stop() noexcept {
  listener_.close();
  for (auto& conn : pending_) {
    if (conn && conn->handshake && conn->holds_pin_slot) {
      conn->handshake->cancel_pin_session();
    }
  }
  pending_.clear();
  accepted_.clear();
}

void LanHostServer::set_host_name(std::string host_name) {
  config_.host_name = std::move(host_name);
}

std::size_t LanHostServer::pending_handshake_count() const noexcept {
  return pending_.size();
}

std::vector<AcceptedLanPeer> LanHostServer::take_accepted_peers() {
  std::vector<AcceptedLanPeer> out;
  out.swap(accepted_);
  return out;
}

bool LanHostServer::try_initialize_handshake(PendingConnection& conn) {
  if (conn.handshake) {
    return true;
  }
  // Peek up to 5 bytes: [u16_le len][u8 msg_type][u8 version][u8 submode]
  while (conn.peek_buf.size() < 5) {
    std::array<std::uint8_t, 5> tmp{};
    const std::size_t want = 5 - conn.peek_buf.size();
    const auto res =
        conn.tcp_io->read(std::span<std::uint8_t>(tmp.data(), want));
    if (res.status == deskmate::protocol::IoStatus::WouldBlock) {
      break;
    }
    if (res.status != deskmate::protocol::IoStatus::Ok || res.bytes == 0) {
      conn.done = true;
      return false;
    }
    conn.peek_buf.insert(conn.peek_buf.end(), tmp.data(),
                         tmp.data() + res.bytes);
  }

  if (conn.peek_buf.size() < 3) {
    return false;
  }
  const std::uint8_t msg_type = conn.peek_buf[2];
  if (msg_type == kMsgTypePairHello && conn.peek_buf.size() < 5) {
    return false;
  }

  deskmate::lan::LanHandshakeConfig hs_cfg;
  hs_cfg.role = deskmate::lan::LanHandshakeRole::Host;
  hs_cfg.ed25519_seed = identity_store_.host_seed();
  hs_cfg.ed25519_public = identity_store_.host_public_key();
  if (!fill_os_random(hs_cfg.ephemeral_x25519_private) ||
      !fill_os_random(hs_cfg.random_nonce)) {
    conn.done = true;
    return false;
  }
  hs_cfg.device_name = config_.host_name;
  hs_cfg.platform = config_.host_platform;

  if (msg_type == kMsgTypePairHello) {
    const std::uint8_t submode = conn.peek_buf[4];
    if (submode ==
        static_cast<std::uint8_t>(
            deskmate::lan::LanHandshakeMode::FirstPairPin)) {
      const bool pin_slot_busy = std::any_of(
          pending_.begin(), pending_.end(),
          [&conn](const std::unique_ptr<PendingConnection>& other) {
            return other && other.get() != &conn && !other->done &&
                   other->holds_pin_slot;
          });
      if (pin_slot_busy) {
        conn.done = true;
        return false;
      }
      std::string current_pin;
      std::uint64_t current_gen = 0;
      if (!pairing_manager_.current_pin_if_valid(current_pin, current_gen)) {
        conn.done = true;
        return false;
      }
      conn.pin_generation = current_gen;
      conn.holds_pin_slot = true;
      hs_cfg.mode = deskmate::lan::LanHandshakeMode::FirstPairPin;
      hs_cfg.pin = std::move(current_pin);
      hs_cfg.pbkdf2_iterations = config_.pbkdf2_iterations;
      hs_cfg.pin_guard = &pairing_manager_.pin_guard();
    } else if (submode ==
               static_cast<std::uint8_t>(
                   deskmate::lan::LanHandshakeMode::FirstPairQr)) {
      std::array<std::uint8_t, 16> acquired_token{};
      if (!pairing_manager_.try_acquire_qr_token(acquired_token,
                                                 conn.qr_generation)) {
        conn.done = true;
        return false;
      }
      conn.qr_owner = &pairing_manager_;
      conn.holds_qr_token = true;
      hs_cfg.mode = deskmate::lan::LanHandshakeMode::FirstPairQr;
      hs_cfg.qr_token = acquired_token;
      deskmate::lan::secure_zero(acquired_token.data(), acquired_token.size());
    } else {
      conn.done = true;
      return false;
    }
  } else if (msg_type == kMsgTypeReconnectHello) {
    hs_cfg.mode = deskmate::lan::LanHandshakeMode::TrustedReconnect;
    hs_cfg.trust_verifier =
        [this](std::span<const std::uint8_t,
                         deskmate::lan::kEd25519PublicKeySize>
                   peer_pub) { return identity_store_.is_trusted(peer_pub); };
  } else {
    conn.done = true;
    return false;
  }

  conn.mode = hs_cfg.mode;
  conn.prefixed_io = std::make_unique<PrefixedByteIo>(
      *conn.tcp_io, std::move(conn.peek_buf));
  conn.handshake = std::make_unique<deskmate::lan::LanHandshake>(
      *conn.prefixed_io, std::move(hs_cfg));
  conn.handshake->start();
  return true;
}

void LanHostServer::pump_pending(PendingConnection& conn,
                                 std::uint64_t now_ns) {
  if (conn.holds_pin_slot &&
      conn.pin_generation != pairing_manager_.pairing_generation()) {
    if (conn.handshake) {
      conn.handshake->cancel_pin_session();
    }
    conn.done = true;
    return;
  }
  if (now_ns >= conn.accepted_ns &&
      (now_ns - conn.accepted_ns) >= kLanHandshakeTimeoutNs) {
    if (conn.handshake) {
      conn.handshake->abort(deskmate::lan::LanHandshakeError::Timeout);
    }
    conn.done = true;
    return;
  }

  if (!try_initialize_handshake(conn)) {
    return;
  }

  conn.handshake->pump();
  const auto st = conn.handshake->state();
  if (st == deskmate::lan::LanHandshakeState::Failed) {
    conn.done = true;
    return;
  }
  if (st != deskmate::lan::LanHandshakeState::Completed) {
    return;
  }

  const auto& maybe_keys = conn.handshake->session_keys();
  if (!maybe_keys.has_value()) {
    conn.done = true;
    return;
  }

  const auto& keys = *maybe_keys;
  if (conn.mode == deskmate::lan::LanHandshakeMode::FirstPairQr) {
    pairing_manager_.consume_qr_token(conn.qr_generation);
    conn.holds_qr_token = false;
  }
  (void)identity_store_.trust_device(keys.peer);

  AcceptedLanPeer accepted;
  accepted.peer = keys.peer;
  accepted.peer_ip = conn.tcp_io->peer_ip();
  accepted.session_nonce = keys.session_nonce;
  accepted.handshake_mode = conn.mode;
  accepted.tcp_io = std::move(conn.tcp_io);
  accepted.encrypted_io = std::make_unique<deskmate::lan::EncryptedByteIo>(
      *accepted.tcp_io, keys.k_tcp_h2c, keys.k_tcp_c2h, keys.session_nonce);
  accepted.udp_video = std::make_unique<LanUdpVideoSender>(
      keys.k_udp_video, keys.session_nonce, config_.initial_bitrate_kbps,
      config_.max_bitrate_kbps, config_.min_bitrate_kbps);
  accepted.udp_video->set_expected_peer_ip(accepted.peer_ip);
  (void)accepted.udp_video->start(config_.udp_video_port,
                                  config_.allow_loopback, config_.bind_ip);

  accepted_.push_back(std::move(accepted));
  conn.done = true;
}

void LanHostServer::pump() {
  if (!listener_.is_open()) {
    return;
  }
  const std::uint64_t now_ns = clock_.now_ns();

  // Accept incoming connections up to a bounded cap per pump and reject
  // excess connections immediately when pending_ reaches kMaxPendingLanHandshakes.
  for (int i = 0; i < 16; ++i) {
    TcpByteIo client;
    if (!listener_.accept(client, config_.allow_loopback)) {
      break;
    }
    if (pending_.size() >= kMaxPendingLanHandshakes) {
      client.close();
      continue;
    }
    auto conn = std::make_unique<PendingConnection>();
    conn->tcp_io = std::make_unique<TcpByteIo>(std::move(client));
    conn->accepted_ns = now_ns;
    pending_.push_back(std::move(conn));
  }

  // Cancel any in-flight FirstPairPin handshakes holding a stale PIN
  // generation before processing pending connections so a refreshed PIN can
  // immediately accept a new connection on the same pump tick.
  const std::uint64_t active_gen = pairing_manager_.pairing_generation();
  for (auto& conn : pending_) {
    if (conn && !conn->done && conn->holds_pin_slot &&
        conn->pin_generation != active_gen) {
      if (conn->handshake) {
        conn->handshake->cancel_pin_session();
      }
      conn->done = true;
    }
  }

  for (auto& conn : pending_) {
    if (!conn || conn->done) {
      continue;
    }
    pump_pending(*conn, now_ns);
  }

  pending_.erase(
      std::remove_if(pending_.begin(), pending_.end(),
                     [](const std::unique_ptr<PendingConnection>& c) {
                       return !c || c->done;
                     }),
      pending_.end());
}

}  // namespace deskmate::platform
