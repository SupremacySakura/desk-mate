#include "deskmate/windows/touchbar_coordinator.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <endpointvolume.h>
#include <imm.h>
#include <mmdeviceapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <winhttp.h>

#if defined(__has_include) && __has_include(<winrt/Windows.Media.Control.h>)
#define DESKMATE_HAVE_CPPWINRT 1
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#else
#define DESKMATE_HAVE_CPPWINRT 0
#endif
#endif

namespace deskmate::windows {
namespace {
#if defined(__GNUC__) || defined(__clang__)
#define DM_MAYBE_UNUSED [[maybe_unused]]
#else
#define DM_MAYBE_UNUSED
#endif

using deskmate::protocol::ControlOpcode;
using deskmate::protocol::ReceivedTouchBarMessage;
using deskmate::protocol::TouchBarActionKind;
using deskmate::protocol::TouchBarActionMessage;
using deskmate::protocol::TouchBarAppCategory;
using deskmate::protocol::TouchBarArtFormat;
using deskmate::protocol::TouchBarImeMode;
using deskmate::protocol::TouchBarLyricStateMessage;
using deskmate::protocol::TouchBarMediaArtMessage;
using deskmate::protocol::TouchBarMediaStateMessage;
using deskmate::protocol::TouchBarPlaybackState;
using deskmate::protocol::TouchBarSpectrumMessage;
using deskmate::protocol::TouchBarSubscribeMessage;
using deskmate::protocol::TouchBarSystemStateMessage;

constexpr double kPi = 3.14159265358979323846;

std::uint64_t steady_now_us() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

std::uint64_t epoch_now_ms() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count());
}

DM_MAYBE_UNUSED std::uint32_t fnv1a_32(std::string_view text) {
  std::uint32_t hash = 2166136261U;
  for (unsigned char c : text) {
    hash ^= static_cast<std::uint32_t>(c);
    hash *= 16777619U;
  }
  return hash == 0U ? 1U : hash;
}

std::string to_lower_ascii(std::string_view input) {
  std::string out(input);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  return out;
}

std::string trim_utf8(std::string_view input) {
  std::size_t start = 0;
  while (start < input.size() &&
         (input[start] == ' ' || input[start] == '\t' || input[start] == '\r' ||
          input[start] == '\n')) {
    ++start;
  }
  std::size_t end = input.size();
  while (end > start &&
         (input[end - 1] == ' ' || input[end - 1] == '\t' ||
          input[end - 1] == '\r' || input[end - 1] == '\n')) {
    --end;
  }
  return std::string(input.substr(start, end - start));
}

DM_MAYBE_UNUSED TouchBarAppCategory classify_app_exe(std::string_view exe_name) {
  const std::string lower = to_lower_ascii(exe_name);
  auto contains_any = [&](std::initializer_list<const char*> needles) {
    for (const char* n : needles) {
      if (lower.find(n) != std::string::npos) {
        return true;
      }
    }
    return false;
  };
  if (contains_any({"code", "cursor", "windsurf", "devenv", "clion", "idea",
                    "pycharm", "webstorm", "rider", "goland", "sublime_text",
                    "notepad++", "zed", "nvim", "gvim", "androidstudio",
                    "studio64"})) {
    return TouchBarAppCategory::Ide;
  }
  if (contains_any({"chrome", "msedge", "firefox", "brave", "arc", "opera",
                    "vivaldi", "zen", "360chrome", "qqbrowser"})) {
    return TouchBarAppCategory::Browser;
  }
  if (contains_any({"windowsterminal", "wt.exe", "powershell", "pwsh",
                    "cmd.exe", "wezterm", "alacritty", "mintty", "conemu",
                    "tabby", "warp"})) {
    return TouchBarAppCategory::Terminal;
  }
  if (contains_any({"kugou", "soda", "qishui", "cloudmusic", "qqmusic",
                    "kwmusic", "spotify", "applemusic", "itunes", "foobar2000",
                    "potplayer", "vlc", "mpv", "musicbee", "yesplaymusic",
                    "listen1", "lx-music", "aimp", "winamp", "groove",
                    "wmplayer", "tidal", "deezer"})) {
    return TouchBarAppCategory::Media;
  }
  if (contains_any({"photoshop", "illustrator", "figma", "blender", "afterfx",
                    "premiere", "davinci", "clipstudio", "krita", "gimp",
                    "inkscape", "xd"})) {
    return TouchBarAppCategory::Design;
  }
  if (contains_any({"winword", "excel", "powerpnt", "wps", "obsidian",
                    "notion", "onenote", "typora", "logseq", "acrobat",
                    "foxit"})) {
    return TouchBarAppCategory::Office;
  }
  if (contains_any({"wechat", "weixin", "qq.exe", "tim.exe", "dingtalk",
                    "feishu", "lark", "slack", "discord", "telegram", "teams",
                    "wxwork"})) {
    return TouchBarAppCategory::Chat;
  }
  return TouchBarAppCategory::General;
}

DM_MAYBE_UNUSED std::string friendly_media_source_name(std::string_view raw_app_id) {
  const std::string lower = to_lower_ascii(raw_app_id);
  if (lower.find("kugou") != std::string::npos) return "酷狗音乐";
  if (lower.find("soda") != std::string::npos ||
      lower.find("qishui") != std::string::npos) {
    return "汽水音乐";
  }
  if (lower.find("cloudmusic") != std::string::npos ||
      lower.find("netease") != std::string::npos) {
    return "网易云音乐";
  }
  if (lower.find("qqmusic") != std::string::npos) return "QQ音乐";
  if (lower.find("kwmusic") != std::string::npos ||
      lower.find("kuwo") != std::string::npos) {
    return "酷我音乐";
  }
  if (lower.find("spotify") != std::string::npos) return "Spotify";
  if (lower.find("applemusic") != std::string::npos ||
      lower.find("itunes") != std::string::npos) {
    return "Apple Music";
  }
  if (lower.find("foobar") != std::string::npos) return "foobar2000";
  if (lower.find("potplayer") != std::string::npos) return "PotPlayer";
  if (lower.find("vlc") != std::string::npos) return "VLC";
  if (lower.find("yesplay") != std::string::npos) return "YesPlayMusic";
  if (lower.find("lx-music") != std::string::npos) return "洛雪音乐";
  if (lower.find("msedge") != std::string::npos ||
      lower.find("edge") != std::string::npos) {
    return "Edge";
  }
  if (lower.find("chrome") != std::string::npos) return "Chrome";
  if (lower.find("firefox") != std::string::npos) return "Firefox";
  // Strip .exe or UWP package suffix if present.
  std::string out(raw_app_id);
  const std::size_t bang = out.find('!');
  if (bang != std::string::npos) {
    out = out.substr(0, bang);
  }
  const std::size_t slash = out.find_last_of("\\/");
  if (slash != std::string::npos) {
    out = out.substr(slash + 1);
  }
  if (out.size() > 4 && to_lower_ascii(out.substr(out.size() - 4)) == ".exe") {
    out.resize(out.size() - 4);
  }
  return out;
}

// ---------------------------------------------------------------------------
// Portable 512-point radix-2 FFT 16-band logarithmic audio spectrum analyzer
// ---------------------------------------------------------------------------
class AudioSpectrumAnalyzer {
 public:
  static constexpr std::size_t kFftSize = 512;
  static constexpr std::size_t kNumBands = 16;

  AudioSpectrumAnalyzer() {
    for (std::size_t i = 0; i < kFftSize; ++i) {
      hann_[i] = 0.5f *
                 (1.0f - std::cos(static_cast<float>(2.0 * kPi * i) /
                                  static_cast<float>(kFftSize - 1)));
    }
    // Logarithmic band edges from ~47Hz (bin 1) to ~16kHz (bin 170) at 48kHz.
    constexpr double kMinHz = 50.0;
    constexpr double kMaxHz = 16000.0;
    constexpr double kBinHz = 48000.0 / static_cast<double>(kFftSize);
    for (std::size_t b = 0; b <= kNumBands; ++b) {
      const double ratio =
          static_cast<double>(b) / static_cast<double>(kNumBands);
      const double freq = kMinHz * std::pow(kMaxHz / kMinHz, ratio);
      std::size_t bin = static_cast<std::size_t>(std::round(freq / kBinHz));
      bin = std::clamp<std::size_t>(bin, 1, kFftSize / 2 - 1);
      band_edges_[b] = bin;
    }
    for (std::size_t b = 1; b <= kNumBands; ++b) {
      if (band_edges_[b] <= band_edges_[b - 1]) {
        band_edges_[b] = std::min<std::size_t>(band_edges_[b - 1] + 1,
                                               kFftSize / 2 - 1);
      }
    }
  }

  void ingest_pcm_s16le(const std::uint8_t* data, std::size_t byte_count) {
    if (data == nullptr || byte_count < 4) {
      return;
    }
    const std::size_t frames = byte_count / 4;  // 2ch * 16-bit
    std::lock_guard lock(mutex_);
    for (std::size_t i = 0; i < frames; ++i) {
      const std::int16_t left = static_cast<std::int16_t>(
          static_cast<std::uint16_t>(data[i * 4]) |
          (static_cast<std::uint16_t>(data[i * 4 + 1]) << 8U));
      const std::int16_t right = static_cast<std::int16_t>(
          static_cast<std::uint16_t>(data[i * 4 + 2]) |
          (static_cast<std::uint16_t>(data[i * 4 + 3]) << 8U));
      const float mono =
          (static_cast<float>(left) + static_cast<float>(right)) *
          (0.5f / 32768.0f);
      ring_[write_pos_] = mono;
      write_pos_ = (write_pos_ + 1) % kFftSize;
    }
    last_ingest_us_ = steady_now_us();
    has_samples_ = true;
  }

  // Returns nullopt if already silent and silent frame was already emitted.
  std::optional<TouchBarSpectrumMessage> compute_frame(std::uint8_t band_count) {
    const std::size_t out_bands =
        std::clamp<std::size_t>(band_count == 0 ? kNumBands : band_count, 4,
                                deskmate::protocol::kTbMaxSpectrumBands);
    std::array<float, kFftSize> samples{};
    bool stale = false;
    {
      std::lock_guard lock(mutex_);
      const std::uint64_t now_us = steady_now_us();
      stale = !has_samples_ || (now_us > last_ingest_us_ &&
                                (now_us - last_ingest_us_) > 400'000ULL);
      if (!stale) {
        for (std::size_t i = 0; i < kFftSize; ++i) {
          samples[i] = ring_[(write_pos_ + i) % kFftSize];
        }
      }
    }

    TouchBarSpectrumMessage msg;
    msg.bands.assign(out_bands, 0);
    if (stale) {
      if (sent_silent_) {
        return std::nullopt;
      }
      sent_silent_ = true;
      smoothed_.fill(0.0f);
      msg.peak_level = 0;
      msg.flags = deskmate::protocol::kTbSpectrumFlagSilent;
      msg.frame_seq = ++frame_seq_;
      return msg;
    }

    float rms_acc = 0.0f;
    std::array<std::complex<float>, kFftSize> buf{};
    for (std::size_t i = 0; i < kFftSize; ++i) {
      rms_acc += samples[i] * samples[i];
      buf[i] = std::complex<float>(samples[i] * hann_[i], 0.0f);
    }
    const float rms = std::sqrt(rms_acc / static_cast<float>(kFftSize));
    if (rms < 0.0008f) {
      if (sent_silent_) {
        return std::nullopt;
      }
      sent_silent_ = true;
      smoothed_.fill(0.0f);
      msg.peak_level = 0;
      msg.flags = deskmate::protocol::kTbSpectrumFlagSilent;
      msg.frame_seq = ++frame_seq_;
      return msg;
    }
    sent_silent_ = false;

    fft_in_place(buf);

    std::uint8_t peak = 0;
    for (std::size_t b = 0; b < kNumBands; ++b) {
      const std::size_t start_bin = band_edges_[b];
      const std::size_t end_bin =
          std::max<std::size_t>(start_bin + 1, band_edges_[b + 1]);
      float sum_mag = 0.0f;
      for (std::size_t k = start_bin; k < end_bin; ++k) {
        sum_mag += std::abs(buf[k]);
      }
      const float avg_mag =
          sum_mag / static_cast<float>(end_bin - start_bin) /
          (static_cast<float>(kFftSize) * 0.25f);
      const float db = 20.0f * std::log10(std::max(avg_mag, 1e-6f));
      // Map [-58 dB, -4 dB] -> [0, 1] with slight high-frequency lift.
      const float tilt = 1.0f + 0.03f * static_cast<float>(b);
      const float norm = std::clamp((db + 58.0f) / 54.0f * tilt, 0.0f, 1.0f);
      // Fast attack, smooth decay.
      if (norm > smoothed_[b]) {
        smoothed_[b] = 0.65f * norm + 0.35f * smoothed_[b];
      } else {
        smoothed_[b] = 0.28f * norm + 0.72f * smoothed_[b];
      }
    }

    for (std::size_t i = 0; i < out_bands; ++i) {
      const std::size_t src =
          std::min<std::size_t>(kNumBands - 1, (i * kNumBands) / out_bands);
      const auto val = static_cast<std::uint8_t>(
          std::clamp(std::lround(smoothed_[src] * 255.0f), 0L, 255L));
      msg.bands[i] = val;
      peak = std::max(peak, val);
    }
    msg.peak_level = peak;
    msg.flags = 0;
    msg.frame_seq = ++frame_seq_;
    return msg;
  }

 private:
  static void fft_in_place(std::array<std::complex<float>, kFftSize>& x) {
    // Bit-reversal permutation.
    std::size_t j = 0;
    for (std::size_t i = 1; i < kFftSize; ++i) {
      std::size_t bit = kFftSize >> 1U;
      while ((j & bit) != 0U) {
        j ^= bit;
        bit >>= 1U;
      }
      j ^= bit;
      if (i < j) {
        std::swap(x[i], x[j]);
      }
    }
    for (std::size_t len = 2; len <= kFftSize; len <<= 1U) {
      const float ang = static_cast<float>(-2.0 * kPi / static_cast<double>(len));
      const std::complex<float> wlen(std::cos(ang), std::sin(ang));
      for (std::size_t i = 0; i < kFftSize; i += len) {
        std::complex<float> w(1.0f, 0.0f);
        for (std::size_t k = 0; k < len / 2; ++k) {
          const auto u = x[i + k];
          const auto v = x[i + k + len / 2] * w;
          x[i + k] = u + v;
          x[i + k + len / 2] = u - v;
          w *= wlen;
        }
      }
    }
  }

  std::mutex mutex_;
  std::array<float, kFftSize> hann_{};
  std::array<std::size_t, kNumBands + 1> band_edges_{};
  std::array<float, kFftSize> ring_{};
  std::array<float, kNumBands> smoothed_{};
  std::size_t write_pos_{0};
  std::uint64_t last_ingest_us_{0};
  bool has_samples_{false};
  bool sent_silent_{true};
  std::uint32_t frame_seq_{0};
};

// ---------------------------------------------------------------------------
// LRC Lyrics Parser & Bilingual Merger
// ---------------------------------------------------------------------------
struct LyricLine {
  std::uint32_t time_ms{};
  std::string text;
  std::string sub_text;
};

std::vector<LyricLine> parse_lrc(std::string_view raw_lrc) {
  std::vector<LyricLine> lines;
  std::int64_t offset_ms = 0;

  // Pre-scan for [offset:±ms]
  {
    const std::string lower = to_lower_ascii(raw_lrc);
    const std::size_t off_pos = lower.find("[offset:");
    if (off_pos != std::string::npos) {
      std::size_t num_start = off_pos + 8;
      while (num_start < lower.size() && lower[num_start] == ' ') {
        ++num_start;
      }
      const std::size_t close = lower.find(']', num_start);
      if (close != std::string::npos && close > num_start) {
        const std::string off_str = lower.substr(num_start, close - num_start);
        char* endp = nullptr;
        const long long parsed = std::strtoll(off_str.c_str(), &endp, 10);
        if (endp != off_str.c_str()) {
          offset_ms = parsed;
        }
      }
    }
  }

  std::size_t pos = 0;
  while (pos < raw_lrc.size()) {
    std::size_t nl = raw_lrc.find('\n', pos);
    if (nl == std::string_view::npos) {
      nl = raw_lrc.size();
    }
    std::string_view row = raw_lrc.substr(pos, nl - pos);
    pos = nl + 1;
    if (!row.empty() && row.back() == '\r') {
      row.remove_suffix(1);
    }

    std::vector<std::uint32_t> stamps;
    std::size_t cursor = 0;
    while (cursor < row.size() && row[cursor] == '[') {
      const std::size_t close = row.find(']', cursor + 1);
      if (close == std::string_view::npos) {
        break;
      }
      const std::string_view tag = row.substr(cursor + 1, close - cursor - 1);
      const std::size_t colon = tag.find(':');
      if (colon != std::string_view::npos && colon > 0 && colon + 1 < tag.size()) {
        int mm = 0;
        double ss = 0.0;
        const std::string m_str(tag.substr(0, colon));
        const std::string s_str(tag.substr(colon + 1));
        char* m_end = nullptr;
        char* s_end = nullptr;
        mm = static_cast<int>(std::strtol(m_str.c_str(), &m_end, 10));
        ss = std::strtod(s_str.c_str(), &s_end);
        if (m_end != m_str.c_str() && *m_end == '\0' && s_end != s_str.c_str() &&
            *s_end == '\0' && mm >= 0 && ss >= 0.0) {
          const std::int64_t raw_ms =
              std::llround(static_cast<double>(mm) * 60000.0 + ss * 1000.0);
          const std::int64_t adj_ms = std::max<std::int64_t>(0, raw_ms - offset_ms);
          stamps.push_back(static_cast<std::uint32_t>(adj_ms));
        }
      }
      cursor = close + 1;
    }
    if (stamps.empty()) {
      continue;
    }
    std::string text = trim_utf8(row.substr(cursor));
    if (text.empty()) {
      continue;
    }
    for (std::uint32_t ms : stamps) {
      lines.push_back(LyricLine{ms, text, {}});
    }
  }
  std::sort(lines.begin(), lines.end(),
            [](const LyricLine& a, const LyricLine& b) {
              return a.time_ms < b.time_ms;
            });
  return lines;
}

DM_MAYBE_UNUSED std::string sanitize_track_title(std::string_view raw_title) {
  std::string out(raw_title);
  auto strip_bracketed = [&](std::string_view open, std::string_view close) {
    static constexpr const char* kSuffixTags[] = {
        "live", "remaster", "remix", "dj", "cover", "feat.", "ft.",
        "explicit", "radio edit", "acoustic", "version", "ver.",
        "\xe4\xbc\xb4\xe5\xa5\x8f",             // 伴奏
        "\xe7\xba\xaf\xe9\x9f\xb3\xe4\xb9\x90", // 纯音乐
        "\xe5\xae\x8c\xe6\x95\xb4\xe7\x89\x88", // 完整版
        "\xe5\x8e\x9f\xe5\x94\xb1",             // 原唱
        "\xe7\xbf\xbb\xe5\x94\xb1",             // 翻唱
        "\xe5\x9b\xbd\xe8\xaf\xad",             // 国语
        "\xe7\xb2\xa4\xe8\xaf\xad",             // 粤语
        "\xe5\x9b\xbd",                         // 国
        "\xe7\xb2\xa4",                         // 粤
        "\xe5\x8f\xb0"                          // 台
    };
    std::size_t search_from = 0;
    while (true) {
      const std::size_t o = out.find(open, search_from);
      if (o == std::string::npos) {
        break;
      }
      const std::size_t c = out.find(close, o + open.size());
      if (c == std::string::npos) {
        break;
      }
      const std::string inner =
          to_lower_ascii(trim_utf8(std::string_view(out).substr(o + open.size(), c - o - open.size())));
      bool matched = false;
      for (const char* tag : kSuffixTags) {
        const std::string t(tag);
        if (inner == t || (t.size() > 3 && inner.find(t) != std::string::npos)) {
          matched = true;
          break;
        }
      }
      if (matched) {
        out.erase(o, c + close.size() - o);
      } else {
        search_from = c + close.size();
      }
    }
  };
  strip_bracketed("(", ")");
  strip_bracketed("[", "]");
  strip_bracketed("\xef\xbc\x88", "\xef\xbc\x89"); // （ ）
  strip_bracketed("\xe3\x80\x90", "\xe3\x80\x91"); // 【 】
  std::string trimmed = trim_utf8(out);
  return trimmed.empty() ? trim_utf8(raw_title) : trimmed;
}

DM_MAYBE_UNUSED std::string primary_artist(std::string_view artist) {
  std::string best = trim_utf8(artist);
  static constexpr const char* kSeps[] = {"/", "\xe3\x80\x81", ",", "&"};
  for (const char* sep : kSeps) {
    const std::size_t pos = best.find(sep);
    if (pos != std::string::npos && pos > 0) {
      best = trim_utf8(std::string_view(best).substr(0, pos));
    }
  }
  return best;
}

DM_MAYBE_UNUSED bool contains_cjk(std::string_view text) {
  for (std::size_t i = 0; i < text.size();) {
    const auto b0 = static_cast<unsigned char>(text[i]);
    if (b0 < 0x80U) {
      ++i;
      continue;
    }
    if ((b0 & 0xE0U) == 0xC0U && i + 1 < text.size()) {
      i += 2;
      continue;
    }
    if ((b0 & 0xF0U) == 0xE0U && i + 2 < text.size()) {
      const std::uint32_t cp =
          (static_cast<std::uint32_t>(b0 & 0x0FU) << 12U) |
          (static_cast<std::uint32_t>(
               static_cast<unsigned char>(text[i + 1]) & 0x3FU)
           << 6U) |
          static_cast<std::uint32_t>(
              static_cast<unsigned char>(text[i + 2]) & 0x3FU);
      if ((cp >= 0x4E00U && cp <= 0x9FFFU) ||
          (cp >= 0x3400U && cp <= 0x4DBFU) ||
          (cp >= 0x3040U && cp <= 0x30FFU) ||
          (cp >= 0xAC00U && cp <= 0xD7AFU)) {
        return true;
      }
      i += 3;
      continue;
    }
    i += ((b0 & 0xF8U) == 0xF0U) ? 4 : 1;
  }
  return false;
}

DM_MAYBE_UNUSED std::string unescape_html_entities(std::string text) {
  auto replace_all = [&](std::string_view from, std::string_view to) {
    std::size_t pos = 0;
    while ((pos = text.find(from, pos)) != std::string::npos) {
      text.replace(pos, from.size(), to);
      pos += to.size();
    }
  };
  if (text.find('&') != std::string::npos) {
    replace_all("&apos;", "'");
    replace_all("&#39;", "'");
    replace_all("&quot;", "\"");
    replace_all("&amp;", "&");
    replace_all("&lt;", "<");
    replace_all("&gt;", ">");
  }
  return text;
}

DM_MAYBE_UNUSED std::string base64_decode_utf8(std::string_view input) {
  static constexpr int kDec[256] = {
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
      52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
      -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
      15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
      -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
      41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
  };
  std::string out;
  int val = 0;
  int valb = -8;
  for (unsigned char c : input) {
    const int d = kDec[c];
    if (d == -1) {
      if (c == '=') break;
      continue;
    }
    val = (val << 6) + d;
    valb += 6;
    if (valb >= 0) {
      out.push_back(static_cast<char>((val >> valb) & 0xFF));
      valb -= 8;
    }
  }
  return out;
}

DM_MAYBE_UNUSED void merge_translated_lrc(std::vector<LyricLine>& main_lines,
                          std::string_view tlrc) {
  if (main_lines.empty() || tlrc.empty()) {
    return;
  }
  const auto trans = parse_lrc(tlrc);
  if (trans.empty()) {
    return;
  }
  for (auto& line : main_lines) {
    const LyricLine* best = nullptr;
    std::uint32_t best_diff = 600U;
    for (const auto& t : trans) {
      const std::uint32_t diff = (t.time_ms >= line.time_ms)
                                     ? (t.time_ms - line.time_ms)
                                     : (line.time_ms - t.time_ms);
      if (diff < best_diff) {
        best_diff = diff;
        best = &t;
      }
    }
    if (best != nullptr && best->text != line.text) {
      line.sub_text = best->text;
    }
  }
}

// Minimal JSON string field extractor (handles \" \\ \n \r \t \uXXXX).
DM_MAYBE_UNUSED std::optional<std::string> extract_json_string(std::string_view json,
                                               std::string_view key,
                                               std::size_t search_from = 0) {
  const std::string needle = "\"" + std::string(key) + "\"";
  std::size_t pos = json.find(needle, search_from);
  if (pos == std::string_view::npos) {
    return std::nullopt;
  }
  pos += needle.size();
  while (pos < json.size() &&
         (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' ||
          json[pos] == '\n' || json[pos] == ':')) {
    ++pos;
  }
  if (pos >= json.size() || json[pos] != '"') {
    return std::nullopt;
  }
  ++pos;
  std::string out;
  auto append_utf8 = [&](std::uint32_t cp) {
    if (cp <= 0x7FU) {
      out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFU) {
      out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
      out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0xFFFFU) {
      out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
      out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
      out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
      out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
      out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
      out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
      out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
  };
  while (pos < json.size()) {
    const char c = json[pos++];
    if (c == '"') {
      return out;
    }
    if (c == '\\' && pos < json.size()) {
      const char esc = json[pos++];
      switch (esc) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
          if (pos + 4 <= json.size()) {
            const std::string hex(json.substr(pos, 4));
            const auto code =
                static_cast<std::uint32_t>(std::strtoul(hex.c_str(), nullptr, 16));
            pos += 4;
            append_utf8(code);
          }
          break;
        }
        default:
          out.push_back(esc);
          break;
      }
    } else {
      out.push_back(c);
    }
  }
  return std::nullopt;
}

DM_MAYBE_UNUSED std::optional<std::uint64_t> extract_json_uint(std::string_view json,
                                               std::string_view key,
                                               std::size_t search_from = 0) {
  const std::string needle = "\"" + std::string(key) + "\"";
  std::size_t pos = json.find(needle, search_from);
  if (pos == std::string_view::npos) {
    return std::nullopt;
  }
  pos += needle.size();
  while (pos < json.size() &&
         (json[pos] == ' ' || json[pos] == '\t' || json[pos] == ':')) {
    ++pos;
  }
  if (pos >= json.size() || json[pos] < '0' || json[pos] > '9') {
    return std::nullopt;
  }
  std::uint64_t val = 0;
  while (pos < json.size() && json[pos] >= '0' && json[pos] <= '9') {
    val = val * 10ULL + static_cast<std::uint64_t>(json[pos] - '0');
    ++pos;
  }
  return val;
}

DM_MAYBE_UNUSED std::string url_encode(std::string_view text) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(text.size() * 2);
  for (unsigned char c : text) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
        c == '~') {
      out.push_back(static_cast<char>(c));
    } else if (c == ' ') {
      out += "%20";
    } else {
      out.push_back('%');
      out.push_back(kHex[c >> 4U]);
      out.push_back(kHex[c & 0x0FU]);
    }
  }
  return out;
}

#ifdef _WIN32

template <typename T>
class ComRef {
 public:
  ComRef() = default;
  ~ComRef() { reset(); }
  ComRef(const ComRef&) = delete;
  ComRef& operator=(const ComRef&) = delete;

  void reset() {
    if (ptr_ != nullptr) {
      ptr_->Release();
      ptr_ = nullptr;
    }
  }
  T** put() {
    reset();
    return &ptr_;
  }
  T* get() const { return ptr_; }
  T* operator->() const { return ptr_; }
  explicit operator bool() const { return ptr_ != nullptr; }

 private:
  T* ptr_{nullptr};
};

std::string wide_to_utf8(std::wstring_view w) {
  if (w.empty()) {
    return {};
  }
  const int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(),
                                         static_cast<int>(w.size()), nullptr, 0,
                                         nullptr, nullptr);
  if (needed <= 0) {
    return {};
  }
  std::string out(static_cast<std::size_t>(needed), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                      out.data(), needed, nullptr, nullptr);
  return out;
}

std::wstring utf8_to_wide(std::string_view s) {
  if (s.empty()) {
    return {};
  }
  const int needed = MultiByteToWideChar(
      CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  if (needed <= 0) {
    return {};
  }
  std::wstring out(static_cast<std::size_t>(needed), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                      out.data(), needed);
  return out;
}

#ifndef LCMAP_SIMPLIFIED_CHINESE
#define LCMAP_SIMPLIFIED_CHINESE 0x02000000
#endif
#ifndef LOCALE_NAME_MAX_LENGTH
#define LOCALE_NAME_MAX_LENGTH 85
#endif

bool prefers_simplified_chinese_locale() {
  wchar_t loc[LOCALE_NAME_MAX_LENGTH]{};
  if (GetUserDefaultLocaleName(loc, LOCALE_NAME_MAX_LENGTH) > 0) {
    const std::string lower = to_lower_ascii(wide_to_utf8(loc));
    if (lower.rfind("zh-tw", 0) == 0 || lower.rfind("zh-hk", 0) == 0 ||
        lower.rfind("zh-mo", 0) == 0 ||
        lower.find("hant") != std::string::npos) {
      return false;
    }
  }
  return true;
}

std::string normalize_lyrics_script_utf8(const std::string& text) {
  if (text.empty()) {
    return text;
  }
  static const bool prefer_simplified = prefers_simplified_chinese_locale();
  if (!prefer_simplified) {
    return text;
  }
  const std::wstring wsrc = utf8_to_wide(text);
  if (wsrc.empty()) {
    return text;
  }
  const int needed =
      LCMapStringEx(L"zh-CN", LCMAP_SIMPLIFIED_CHINESE, wsrc.data(),
                    static_cast<int>(wsrc.size()), nullptr, 0, nullptr, nullptr, 0);
  if (needed <= 0) {
    return text;
  }
  std::wstring wdst(static_cast<std::size_t>(needed), L'\0');
  const int written =
      LCMapStringEx(L"zh-CN", LCMAP_SIMPLIFIED_CHINESE, wsrc.data(),
                    static_cast<int>(wsrc.size()), wdst.data(), needed, nullptr,
                    nullptr, 0);
  if (written <= 0) {
    return text;
  }
  wdst.resize(static_cast<std::size_t>(written));
  return wide_to_utf8(wdst);
}

std::filesystem::path lyrics_cache_dir() {
  PWSTR local_app_data = nullptr;
  std::filesystem::path dir;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr,
                                     &local_app_data)) &&
      local_app_data != nullptr) {
    dir = std::filesystem::path(local_app_data) / L"DeskMate" / L"lyrics";
    CoTaskMemFree(local_app_data);
  } else {
    dir = std::filesystem::temp_directory_path() / L"DeskMateLyrics";
  }
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  return dir;
}

std::string http_get_utf8(const std::wstring& host, const std::wstring& path,
                          const std::wstring& extra_headers = {}) {
  std::string response;
  HINTERNET session = WinHttpOpen(
      L"DeskMate-TouchBar/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (session == nullptr) {
    return response;
  }
  WinHttpSetTimeouts(session, 4000, 4000, 4000, 5000);
  HINTERNET connect =
      WinHttpConnect(session, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
  if (connect != nullptr) {
    HINTERNET request = WinHttpOpenRequest(
        connect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (request != nullptr) {
      if (!extra_headers.empty()) {
        WinHttpAddRequestHeaders(request, extra_headers.c_str(),
                                 static_cast<DWORD>(-1),
                                 WINHTTP_ADDREQ_FLAG_ADD);
      }
      if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                             WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
          WinHttpReceiveResponse(request, nullptr)) {
        DWORD status_code = 0;
        DWORD status_size = sizeof(status_code);
        WinHttpQueryHeaders(
            request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_size,
            WINHTTP_NO_HEADER_INDEX);
        if (status_code == 200) {
          DWORD avail = 0;
          while (WinHttpQueryDataAvailable(request, &avail) && avail > 0) {
            if (response.size() + avail > 512 * 1024) {
              break;
            }
            const std::size_t old_size = response.size();
            response.resize(old_size + avail);
            DWORD read = 0;
            if (!WinHttpReadData(request, response.data() + old_size, avail,
                                 &read) ||
                read == 0) {
              response.resize(old_size);
              break;
            }
            response.resize(old_size + read);
          }
        }
      }
      WinHttpCloseHandle(request);
    }
    WinHttpCloseHandle(connect);
  }
  WinHttpCloseHandle(session);
  return response;
}

bool compress_thumbnail_to_64px_jpeg(const std::vector<std::uint8_t>& raw_bytes,
                                     std::uint16_t max_px,
                                     TouchBarMediaArtMessage& out) {
  if (raw_bytes.empty()) {
    return false;
  }
  const UINT target_px = std::clamp<UINT>(max_px == 0 ? 64U : max_px, 32U, 96U);
  ComRef<IWICImagingFactory> factory;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                              CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(factory.put())))) {
    return false;
  }
  ComRef<IWICStream> in_stream;
  if (FAILED(factory->CreateStream(in_stream.put())) ||
      FAILED(in_stream->InitializeFromMemory(
          const_cast<BYTE*>(raw_bytes.data()),
          static_cast<DWORD>(raw_bytes.size())))) {
    return false;
  }
  ComRef<IWICBitmapDecoder> decoder;
  if (FAILED(factory->CreateDecoderFromStream(
          in_stream.get(), nullptr, WICDecodeMetadataCacheOnDemand,
          decoder.put()))) {
    return false;
  }
  ComRef<IWICBitmapFrameDecode> frame;
  if (FAILED(decoder->GetFrame(0, frame.put()))) {
    return false;
  }
  ComRef<IWICBitmapScaler> scaler;
  if (FAILED(factory->CreateBitmapScaler(scaler.put())) ||
      FAILED(scaler->Initialize(frame.get(), target_px, target_px,
                                WICBitmapInterpolationModeFant))) {
    return false;
  }
  ComRef<IWICFormatConverter> conv;
  if (FAILED(factory->CreateFormatConverter(conv.put())) ||
      FAILED(conv->Initialize(scaler.get(), GUID_WICPixelFormat24bppRGB,
                              WICBitmapDitherTypeNone, nullptr, 0.0,
                              WICBitmapPaletteTypeCustom))) {
    return false;
  }

  // Extract average accent color from the scaled RGB buffer.
  const UINT stride = target_px * 3U;
  std::vector<std::uint8_t> rgb(stride * target_px, 0);
  if (SUCCEEDED(conv->CopyPixels(nullptr, stride,
                                 static_cast<UINT>(rgb.size()), rgb.data()))) {
    std::uint64_t r_sum = 0, g_sum = 0, b_sum = 0, count = 0;
    for (std::size_t i = 0; i + 2 < rgb.size(); i += 3) {
      const std::uint8_t r = rgb[i];
      const std::uint8_t g = rgb[i + 1];
      const std::uint8_t b = rgb[i + 2];
      // Favor moderately saturated mid-bright pixels for nicer accent glow.
      const int maxc = std::max({r, g, b});
      const int minc = std::min({r, g, b});
      if (maxc > 40 && (maxc - minc) > 20) {
        r_sum += r;
        g_sum += g;
        b_sum += b;
        ++count;
      }
    }
    if (count == 0) {
      for (std::size_t i = 0; i + 2 < rgb.size(); i += 3) {
        r_sum += rgb[i];
        g_sum += rgb[i + 1];
        b_sum += rgb[i + 2];
        ++count;
      }
    }
    if (count > 0) {
      out.accent_r = static_cast<std::uint8_t>(r_sum / count);
      out.accent_g = static_cast<std::uint8_t>(g_sum / count);
      out.accent_b = static_cast<std::uint8_t>(b_sum / count);
    }
  }

  // Encode JPEG with quality stepping to stay safely under kTbMaxMediaArtBytes.
  for (float quality : {0.72f, 0.55f, 0.38f}) {
    ComRef<IStream> mem_stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, mem_stream.put()))) {
      return false;
    }
    ComRef<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr,
                                      encoder.put())) ||
        FAILED(encoder->Initialize(mem_stream.get(),
                                   WICBitmapEncoderNoCache))) {
      return false;
    }
    ComRef<IWICBitmapFrameEncode> enc_frame;
    ComRef<IPropertyBag2> props;
    if (FAILED(encoder->CreateNewFrame(enc_frame.put(), props.put()))) {
      return false;
    }
    PROPBAG2 option{};
    option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
    VARIANT var{};
    VariantInit(&var);
    var.vt = VT_R4;
    var.fltVal = quality;
    (void)props->Write(1, &option, &var);
    if (FAILED(enc_frame->Initialize(props.get())) ||
        FAILED(enc_frame->SetSize(target_px, target_px))) {
      return false;
    }
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppRGB;
    (void)enc_frame->SetPixelFormat(&fmt);
    if (FAILED(enc_frame->WriteSource(conv.get(), nullptr)) ||
        FAILED(enc_frame->Commit()) || FAILED(encoder->Commit())) {
      return false;
    }
    STATSTG stat{};
    if (SUCCEEDED(mem_stream->Stat(&stat, STATFLAG_NONAME)) &&
        stat.cbSize.QuadPart > 0 &&
        stat.cbSize.QuadPart <= deskmate::protocol::kTbMaxMediaArtBytes) {
      LARGE_INTEGER zero{};
      (void)mem_stream->Seek(zero, STREAM_SEEK_SET, nullptr);
      out.image_bytes.resize(static_cast<std::size_t>(stat.cbSize.QuadPart));
      ULONG read = 0;
      if (SUCCEEDED(mem_stream->Read(
              out.image_bytes.data(),
              static_cast<ULONG>(out.image_bytes.size()), &read)) &&
          read > 0) {
        out.image_bytes.resize(read);
        out.image_format = TouchBarArtFormat::Jpeg;
        out.width = static_cast<std::uint16_t>(target_px);
        out.height = static_cast<std::uint16_t>(target_px);
        return true;
      }
    }
  }
  return false;
}

void send_virtual_key_combo(std::initializer_list<WORD> vks) {
  std::vector<INPUT> inputs;
  inputs.reserve(vks.size() * 2);
  for (WORD vk : vks) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    inputs.push_back(in);
  }
  for (auto it = std::rbegin(vks); it != std::rend(vks); ++it) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = *it;
    in.ki.dwFlags = KEYEVENTF_KEYUP;
    inputs.push_back(in);
  }
  if (!inputs.empty()) {
    (void)SendInput(static_cast<UINT>(inputs.size()), inputs.data(),
                    sizeof(INPUT));
  }
}

void copy_utf8_to_clipboard(std::string_view text) {
  const std::wstring wide = utf8_to_wide(text);
  if (!OpenClipboard(nullptr)) {
    return;
  }
  EmptyClipboard();
  const std::size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
  HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (mem != nullptr) {
    void* dst = GlobalLock(mem);
    if (dst != nullptr) {
      std::memcpy(dst, wide.c_str(), bytes);
      GlobalUnlock(mem);
      if (SetClipboardData(CF_UNICODETEXT, mem) == nullptr) {
        GlobalFree(mem);
      }
    } else {
      GlobalFree(mem);
    }
  }
  CloseClipboard();
}

bool read_master_volume(std::uint8_t& volume_pct, bool& muted) {
  ComRef<IMMDeviceEnumerator> enumerator;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                              CLSCTX_ALL, IID_PPV_ARGS(enumerator.put())))) {
    return false;
  }
  ComRef<IMMDevice> device;
  if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole,
                                                 device.put()))) {
    return false;
  }
  ComRef<IAudioEndpointVolume> ep;
  if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL,
                              nullptr, reinterpret_cast<void**>(ep.put())))) {
    return false;
  }
  float scalar = 0.0f;
  BOOL is_muted = FALSE;
  if (FAILED(ep->GetMasterVolumeLevelScalar(&scalar)) ||
      FAILED(ep->GetMute(&is_muted))) {
    return false;
  }
  volume_pct = static_cast<std::uint8_t>(
      std::clamp(std::lround(scalar * 100.0f), 0L, 100L));
  muted = (is_muted != FALSE);
  return true;
}

void set_master_volume_pct(std::int32_t pct) {
  const float scalar = std::clamp(static_cast<float>(pct) / 100.0f, 0.0f, 1.0f);
  ComRef<IMMDeviceEnumerator> enumerator;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                              CLSCTX_ALL, IID_PPV_ARGS(enumerator.put())))) {
    return;
  }
  ComRef<IMMDevice> device;
  if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole,
                                                 device.put()))) {
    return;
  }
  ComRef<IAudioEndpointVolume> ep;
  if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL,
                              nullptr, reinterpret_cast<void**>(ep.put())))) {
    return;
  }
  (void)ep->SetMasterVolumeLevelScalar(scalar, nullptr);
  if (pct > 0) {
    (void)ep->SetMute(FALSE, nullptr);
  }
}

void toggle_master_mute() {
  ComRef<IMMDeviceEnumerator> enumerator;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                              CLSCTX_ALL, IID_PPV_ARGS(enumerator.put())))) {
    return;
  }
  ComRef<IMMDevice> device;
  if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole,
                                                 device.put()))) {
    return;
  }
  ComRef<IAudioEndpointVolume> ep;
  if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL,
                              nullptr, reinterpret_cast<void**>(ep.put())))) {
    return;
  }
  BOOL is_muted = FALSE;
  if (SUCCEEDED(ep->GetMute(&is_muted))) {
    (void)ep->SetMute(is_muted ? FALSE : TRUE, nullptr);
  }
}

#endif  // _WIN32

}  // namespace

struct TouchBarCoordinator::Impl {
  struct LinkSub {
    TouchBarSubscribeMessage config{};
    bool active{false};
    std::uint64_t last_sys_send_us{0};
    std::uint64_t last_media_send_us{0};
    std::uint64_t last_spectrum_send_us{0};
    std::uint32_t last_art_track_id{0};
    std::uint32_t last_lyric_track_id{0};
    std::uint32_t last_lyric_line_index{0xFFFFFFFFU};
    std::string last_app_id;
    std::uint8_t last_volume_pct{0xFF};
    std::uint16_t last_sys_flags{0};
    TouchBarImeMode last_ime_mode{TouchBarImeMode::Unknown};
  };

  struct SmtcAction {
    TouchBarActionKind kind{TouchBarActionKind::MediaPlayPause};
    std::int32_t param_i32{0};
  };

  struct LyricsResult {
    std::uint32_t track_id{0};
    std::vector<LyricLine> lines;
    std::uint32_t matched_duration_ms{0};
    bool is_plain_fallback{false};
    bool fetched{false};
  };

  Impl() = default;
  ~Impl() { stop(); }

  void stop() {
    stop_flag_.store(true, std::memory_order_release);
    if (smtc_thread_.joinable()) {
      smtc_thread_.join();
    }
    if (lyrics_thread_.joinable()) {
      lyrics_thread_.join();
    }
  }

  void ensure_workers_started() {
#ifdef _WIN32
    std::lock_guard lock(worker_mutex_);
    if (!workers_started_) {
      stop_flag_.store(false, std::memory_order_release);
      workers_started_ = true;
      smtc_thread_ = std::thread([this] { smtc_worker_loop(); });
      lyrics_thread_ = std::thread([this] { lyrics_worker_loop(); });
    }
#endif
  }

  void recompute_subscription_flags() {
    bool any_active = false;
    bool any_spectrum = false;
    {
      std::lock_guard lock(sub_mutex_);
      for (const auto& [id, sub] : subs_) {
        (void)id;
        if (sub.active && sub.config.feature_mask != 0) {
          any_active = true;
          if ((sub.config.feature_mask & deskmate::protocol::kTbFeatSpectrum) !=
              0) {
            any_spectrum = true;
          }
        }
      }
    }
    any_subscribed_.store(any_active, std::memory_order_release);
    const bool prev_spectrum =
        wants_spectrum_.exchange(any_spectrum, std::memory_order_acq_rel);
    if (any_active) {
      ensure_workers_started();
    }
    if (prev_spectrum != any_spectrum) {
      SpectrumInterestCallback cb;
      {
        std::lock_guard lock(cb_mutex_);
        cb = spectrum_cb_;
      }
      if (cb) {
        cb();
      }
    }
  }

#ifdef _WIN32
  void smtc_worker_loop() {
#if DESKMATE_HAVE_CPPWINRT
    try {
      winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (...) {
    }
    (void)CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionManager
        manager{nullptr};
    std::uint32_t last_thumb_track_id = 0;

    while (!stop_flag_.load(std::memory_order_acquire)) {
      if (!any_subscribed_.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        continue;
      }

      if (manager == nullptr) {
        try {
          manager =
              winrt::Windows::Media::Control::
                  GlobalSystemMediaTransportControlsSessionManager::
                      RequestAsync()
                          .get();
        } catch (...) {
          std::this_thread::sleep_for(std::chrono::milliseconds(800));
          continue;
        }
      }

      // Execute any queued SMTC media actions first.
      std::deque<SmtcAction> actions;
      {
        std::lock_guard lock(action_mutex_);
        actions.swap(pending_smtc_actions_);
      }

      try {
        auto session = manager.GetCurrentSession();
        if (session == nullptr) {
          // Fallback to media keys if user pressed a media action with no SMTC
          // session active.
          for (const auto& act : actions) {
            execute_media_key_fallback(act.kind);
          }
          std::lock_guard lock(media_mutex_);
          if (media_state_.playback_state != TouchBarPlaybackState::Stopped) {
            media_state_ = TouchBarMediaStateMessage{};
            media_state_.playback_state = TouchBarPlaybackState::Stopped;
            media_version_++;
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(350));
          continue;
        }

        for (const auto& act : actions) {
          bool handled = false;
          try {
            switch (act.kind) {
              case TouchBarActionKind::MediaPlayPause:
                handled = session.TryTogglePlayPauseAsync().get();
                break;
              case TouchBarActionKind::MediaNext:
                handled = session.TrySkipNextAsync().get();
                break;
              case TouchBarActionKind::MediaPrev:
                handled = session.TrySkipPreviousAsync().get();
                break;
              case TouchBarActionKind::MediaSeekMs: {
                const std::int64_t ticks =
                    static_cast<std::int64_t>(std::max(0, act.param_i32)) *
                    10000LL;
                handled = session.TryChangePlaybackPositionAsync(ticks).get();
                break;
              }
              default:
                break;
            }
          } catch (...) {
            handled = false;
          }
          if (!handled) {
            execute_media_key_fallback(act.kind);
          }
        }

        auto props = session.TryGetMediaPropertiesAsync().get();
        auto pb = session.GetPlaybackInfo();
        auto tl = session.GetTimelineProperties();

        TouchBarMediaStateMessage next{};
        const std::string title =
            trim_utf8(wide_to_utf8(props.Title().c_str()));
        const std::string artist =
            trim_utf8(wide_to_utf8(props.Artist().c_str()));
        const std::string album =
            trim_utf8(wide_to_utf8(props.AlbumTitle().c_str()));
        const std::string raw_src =
            wide_to_utf8(session.SourceAppUserModelId().c_str());
        next.title = title;
        next.artist = artist;
        next.album = album;
        next.source_app = friendly_media_source_name(raw_src);

        using SmtcStatus =
            winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackStatus;
        const auto status = pb.PlaybackStatus();
        if (status == SmtcStatus::Playing) {
          next.playback_state = TouchBarPlaybackState::Playing;
        } else if (status == SmtcStatus::Paused) {
          next.playback_state = TouchBarPlaybackState::Paused;
        } else if (status == SmtcStatus::Changing) {
          next.playback_state = TouchBarPlaybackState::Buffering;
        } else {
          next.playback_state = TouchBarPlaybackState::Stopped;
        }

        double rate = 1.0;
        if (auto opt_rate = pb.PlaybackRate()) {
          rate = opt_rate.Value();
        }
        next.playback_rate_x1000 =
            (next.playback_state == TouchBarPlaybackState::Playing)
                ? static_cast<std::uint16_t>(
                      std::clamp(std::lround(rate * 1000.0), 0L, 4000L))
                : 0U;

        auto controls = pb.Controls();
        if (controls.IsNextEnabled()) {
          next.media_flags |= deskmate::protocol::kTbMediaFlagCanNext;
        }
        if (controls.IsPreviousEnabled()) {
          next.media_flags |= deskmate::protocol::kTbMediaFlagCanPrev;
        }
        if (controls.IsPlaybackPositionEnabled()) {
          next.media_flags |= deskmate::protocol::kTbMediaFlagCanSeek;
        }

        const auto end_ticks = tl.EndTime().count();
        const auto pos_ticks = tl.Position().count();
        const std::uint32_t duration_ms =
            end_ticks > 0 ? static_cast<std::uint32_t>(end_ticks / 10000LL) : 0U;
        std::uint32_t pos_ms =
            pos_ticks > 0 ? static_cast<std::uint32_t>(pos_ticks / 10000LL) : 0U;

        // Extrapolate from SMTC LastUpdatedTime (Windows FILETIME 100ns ticks).
        if (next.playback_state == TouchBarPlaybackState::Playing) {
          const auto last_upd = tl.LastUpdatedTime();
          const auto now_winrt = winrt::clock::now();
          if (now_winrt > last_upd) {
            const auto elapsed_ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    now_winrt - last_upd)
                    .count();
            if (elapsed_ms > 0 && elapsed_ms < 3'600'000) {
              pos_ms = static_cast<std::uint32_t>(
                  pos_ms +
                  static_cast<std::int64_t>(
                      std::llround(static_cast<double>(elapsed_ms) * rate)));
            }
          }
        }
        if (duration_ms > 0 && pos_ms > duration_ms) {
          pos_ms = duration_ms;
        }
        next.duration_ms = duration_ms;
        next.position_ms = pos_ms;
        next.anchor_host_us = steady_now_us();

        const std::string track_key =
            title + "|" + artist + "|" + std::to_string(duration_ms / 1000U);
        next.track_id = title.empty() ? 0U : fnv1a_32(track_key);

        // Fetch thumbnail once per track_id.
        if (next.track_id != 0U && next.track_id != last_thumb_track_id) {
          last_thumb_track_id = next.track_id;
          try {
            auto thumb_ref = props.Thumbnail();
            if (thumb_ref != nullptr) {
              auto stream = thumb_ref.OpenReadAsync().get();
              const auto sz = stream.Size();
              if (sz > 0 && sz < 8 * 1024 * 1024) {
                winrt::Windows::Storage::Streams::Buffer buf(
                    static_cast<std::uint32_t>(sz));
                stream
                    .ReadAsync(
                        buf, static_cast<std::uint32_t>(sz),
                        winrt::Windows::Storage::Streams::InputStreamOptions::
                            None)
                    .get();
                std::vector<std::uint8_t> raw(buf.Length());
                std::memcpy(raw.data(), buf.data(), buf.Length());
                TouchBarMediaArtMessage art{};
                art.track_id = next.track_id;
                if (compress_thumbnail_to_64px_jpeg(raw, 64, art)) {
                  std::lock_guard lock(media_mutex_);
                  media_art_ = std::move(art);
                }
              }
            }
          } catch (...) {
          }
        }

        // Trigger async lyrics lookup when track changes.
        bool request_lyrics = false;
        {
          std::lock_guard lock(media_mutex_);
          if (media_art_.has_value() && media_art_->track_id == next.track_id) {
            next.media_flags |= deskmate::protocol::kTbMediaFlagHasArt;
          }
          if (lyrics_.track_id == next.track_id && !lyrics_.lines.empty()) {
            next.media_flags |= deskmate::protocol::kTbMediaFlagHasLyrics;
          }
          const bool changed =
              media_state_.track_id != next.track_id ||
              media_state_.playback_state != next.playback_state ||
              media_state_.media_flags != next.media_flags ||
              media_state_.title != next.title ||
              media_state_.artist != next.artist ||
              std::abs(static_cast<std::int64_t>(media_state_.position_ms) -
                       static_cast<std::int64_t>(next.position_ms)) > 600;
          if (next.track_id != 0U && next.track_id != pending_lyrics_track_id_ &&
              next.track_id != lyrics_.track_id) {
            pending_lyrics_track_id_ = next.track_id;
            pending_lyrics_title_ = next.title;
            pending_lyrics_artist_ = next.artist;
            pending_lyrics_duration_ms_ = next.duration_ms;
            request_lyrics = true;
          }
          media_state_ = std::move(next);
          if (changed) {
            media_version_++;
          }
        }
        (void)request_lyrics;
      } catch (...) {
        manager = nullptr;
      }

      std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }

    CoUninitialize();
#else
    (void)CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    struct PlayerProbe {
      std::string exe_name;
      std::string window_title;
    };

    while (!stop_flag_.load(std::memory_order_acquire)) {
      if (!any_subscribed_.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        continue;
      }

      std::deque<SmtcAction> actions;
      {
        std::lock_guard lock(action_mutex_);
        actions.swap(pending_smtc_actions_);
      }
      for (const auto& act : actions) {
        execute_media_key_fallback(act.kind);
      }

      std::vector<PlayerProbe> probes;
      EnumWindows(
          [](HWND hwnd, LPARAM lparam) -> BOOL {
            if (!IsWindowVisible(hwnd)) {
              return TRUE;
            }
            wchar_t title_buf[512] = {};
            const int title_len = GetWindowTextW(hwnd, title_buf, 512);
            if (title_len <= 0) {
              return TRUE;
            }
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == 0) {
              return TRUE;
            }
            HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (proc == nullptr) {
              return TRUE;
            }
            wchar_t exe_buf[MAX_PATH] = {};
            DWORD exe_len = MAX_PATH;
            const BOOL ok = QueryFullProcessImageNameW(proc, 0, exe_buf, &exe_len);
            CloseHandle(proc);
            if (!ok || exe_len == 0) {
              return TRUE;
            }
            std::filesystem::path p(exe_buf);
            std::string exe = to_lower_ascii(wide_to_utf8(p.filename().c_str()));
            static constexpr const char* kKnownExes[] = {
                "sodamusic.exe", "cloudmusic.exe", "qqmusic.exe", "kugou.exe",
                "kwmusic.exe", "spotify.exe", "applemusic.exe", "foobar2000.exe",
                "vlc.exe", "lx-music-desktop.exe", "yesplaymusic.exe"
            };
            bool is_player = false;
            for (const char* known : kKnownExes) {
              if (exe == known) {
                is_player = true;
                break;
              }
            }
            if (!is_player) {
              return TRUE;
            }
            auto* out = reinterpret_cast<std::vector<PlayerProbe>*>(lparam);
            out->push_back(PlayerProbe{std::move(exe), trim_utf8(wide_to_utf8(title_buf))});
            return TRUE;
          },
          reinterpret_cast<LPARAM>(&probes));

      TouchBarMediaStateMessage next{};
      next.playback_state = TouchBarPlaybackState::Stopped;
      for (const auto& probe : probes) {
        std::string cleaned = probe.window_title;
        const std::string friendly = friendly_media_source_name(probe.exe_name);
        for (const char* sep : {" - ", " \xe2\x80\x94 ", " | "}) {
          const std::string suffix = std::string(sep) + friendly;
          if (cleaned.size() > suffix.size() &&
              cleaned.compare(cleaned.size() - suffix.size(), suffix.size(), suffix) == 0) {
            cleaned.resize(cleaned.size() - suffix.size());
            cleaned = trim_utf8(cleaned);
          }
        }
        if (cleaned.empty() || cleaned == friendly) {
          continue;
        }
        std::string title = cleaned;
        std::string artist;
        for (const char* sep : {" - ", " \xe2\x80\x94 ", " \xc2\xb7 "}) {
          const std::size_t pos = cleaned.find(sep);
          if (pos != std::string::npos && pos > 0) {
            title = trim_utf8(std::string_view(cleaned).substr(0, pos));
            artist = trim_utf8(std::string_view(cleaned).substr(pos + std::strlen(sep)));
            break;
          }
        }
        if (!title.empty()) {
          next.playback_state = TouchBarPlaybackState::Playing;
          next.playback_rate_x1000 = 1000U;
          next.title = std::move(title);
          next.artist = std::move(artist);
          next.source_app = friendly;
          next.anchor_host_us = steady_now_us();
          next.track_id = fnv1a_32(next.title + "|" + next.artist + "|0");
          break;
        }
      }

      {
        std::lock_guard lock(media_mutex_);
        const bool track_changed = (media_state_.track_id != next.track_id);
        if (track_changed) {
          media_art_.reset();
        } else if (next.track_id != 0U) {
          if (media_state_.playback_state == TouchBarPlaybackState::Playing &&
              media_state_.anchor_host_us > 0U &&
              next.anchor_host_us >= media_state_.anchor_host_us) {
            const std::uint64_t elapsed_ms =
                (next.anchor_host_us - media_state_.anchor_host_us) / 1000ULL;
            const std::uint64_t est_pos =
                static_cast<std::uint64_t>(media_state_.position_ms) + elapsed_ms;
            next.position_ms = media_state_.duration_ms > 0U
                                   ? static_cast<std::uint32_t>(std::min<std::uint64_t>(
                                         media_state_.duration_ms, est_pos))
                                   : static_cast<std::uint32_t>(est_pos);
          } else {
            next.position_ms = media_state_.position_ms;
          }
          next.duration_ms = media_state_.duration_ms;
        }
        if (lyrics_.track_id == next.track_id) {
          if (!lyrics_.lines.empty()) {
            next.media_flags |= deskmate::protocol::kTbMediaFlagHasLyrics;
          }
          if (next.duration_ms == 0U && lyrics_.matched_duration_ms > 0U) {
            next.duration_ms = lyrics_.matched_duration_ms;
          }
        }
        if (media_art_.has_value() && media_art_->track_id == next.track_id) {
          next.media_flags |= deskmate::protocol::kTbMediaFlagHasArt;
        }
        const bool changed =
            track_changed ||
            media_state_.playback_state != next.playback_state ||
            media_state_.media_flags != next.media_flags ||
            media_state_.duration_ms != next.duration_ms ||
            media_state_.title != next.title ||
            media_state_.artist != next.artist;
        if (next.track_id != 0U && next.track_id != pending_lyrics_track_id_ &&
            next.track_id != lyrics_.track_id) {
          pending_lyrics_track_id_ = next.track_id;
          pending_lyrics_title_ = next.title;
          pending_lyrics_artist_ = next.artist;
          pending_lyrics_duration_ms_ = 0;
        }
        media_state_ = std::move(next);
        if (changed) {
          media_version_++;
        }
      }

      std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }

    CoUninitialize();
#endif
  }

  void lyrics_worker_loop() {
    while (!stop_flag_.load(std::memory_order_acquire)) {
      std::uint32_t target_id = 0;
      std::string title;
      std::string artist;
      std::uint32_t duration_ms = 0;
      {
        std::lock_guard lock(media_mutex_);
        if (pending_lyrics_track_id_ != 0 &&
            pending_lyrics_track_id_ != last_fetched_lyrics_id_) {
          target_id = pending_lyrics_track_id_;
          title = pending_lyrics_title_;
          artist = pending_lyrics_artist_;
          duration_ms = pending_lyrics_duration_ms_;
          last_fetched_lyrics_id_ = target_id;
        }
      }
      if (target_id == 0 || title.empty()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        continue;
      }

      LyricsResult result = fetch_lyrics_multi_source(target_id, title, artist,
                                                      duration_ms);
      {
        std::lock_guard lock(media_mutex_);
        if (media_state_.track_id == target_id) {
          if (media_state_.duration_ms == 0U && result.matched_duration_ms > 0U) {
            media_state_.duration_ms = result.matched_duration_ms;
            media_version_++;
          }
          lyrics_ = std::move(result);
          if (!lyrics_.lines.empty()) {
            media_state_.media_flags |= deskmate::protocol::kTbMediaFlagHasLyrics;
            media_version_++;
          }
        }
      }
    }
  }

  LyricsResult fetch_lyrics_multi_source(std::uint32_t track_id,
                                         const std::string& title,
                                         const std::string& artist,
                                         std::uint32_t duration_ms) {
    LyricsResult res;
    res.track_id = track_id;
    res.fetched = true;

    auto normalize_lines = [](std::vector<LyricLine>& lines) {
      for (auto& line : lines) {
        line.text = normalize_lyrics_script_utf8(line.text);
        if (!line.sub_text.empty()) {
          line.sub_text = normalize_lyrics_script_utf8(line.sub_text);
        }
      }
    };

    const auto cache_file =
        lyrics_cache_dir() / (L"v3_" + std::to_wstring(track_id) + L".lrc");
    // 1. Local disk cache
    {
      std::ifstream in(cache_file, std::ios::binary);
      if (in.is_open()) {
        std::ostringstream ss;
        ss << in.rdbuf();
        const std::string content = ss.str();
        const std::string sep = "\n===TLRC===\n";
        const std::size_t sep_pos = content.find(sep);
        const std::string lrc =
            sep_pos == std::string::npos ? content : content.substr(0, sep_pos);
        const std::string tlrc = sep_pos == std::string::npos
                                     ? std::string{}
                                     : content.substr(sep_pos + sep.size());
        res.lines = parse_lrc(lrc);
        if (!tlrc.empty()) {
          merge_translated_lrc(res.lines, tlrc);
        }
        normalize_lines(res.lines);
        if (res.lines.size() >= 2) {
          res.matched_duration_ms = res.lines.back().time_ms + 6000U;
          return res;
        }
        res.lines.clear();
      }
    }

    const std::string clean_title = sanitize_track_title(title);
    const std::string main_artist = primary_artist(artist);
    const bool prefer_chinese_sources =
        contains_cjk(clean_title) || contains_cjk(main_artist);
    std::string found_lrc;
    std::string found_tlrc;

    auto score_candidate = [&](const std::string& cand_title,
                               const std::string& cand_artist,
                               std::uint64_t cand_dur_ms) -> int {
      int score = 0;
      const std::string ct = to_lower_ascii(cand_title);
      const std::string tt = to_lower_ascii(clean_title);
      if (ct == tt) score += 50;
      else if (ct.find(tt) != std::string::npos || tt.find(ct) != std::string::npos) score += 25;
      const std::string ca = to_lower_ascii(cand_artist);
      const std::string ta = to_lower_ascii(main_artist);
      if (!ta.empty()) {
        if (ca == ta) score += 45;
        else if (ca.find(ta) != std::string::npos || ta.find(ca) != std::string::npos) score += 25;
      }
      if (duration_ms > 0 && cand_dur_ms > 0) {
        const std::int64_t diff_s =
            std::llabs(static_cast<std::int64_t>(cand_dur_ms) - static_cast<std::int64_t>(duration_ms)) / 1000LL;
        if (diff_s <= 2) score += 40;
        else if (diff_s <= 5) score += 20;
        else if (diff_s <= 12) score += 5;
        else score -= static_cast<int>(std::min<std::int64_t>(60, diff_s));
      }
      return score;
    };

    auto try_lrclib = [&]() {
      std::string q = "/api/get?track_name=" + url_encode(clean_title);
      if (!main_artist.empty()) {
        q += "&artist_name=" + url_encode(main_artist);
      }
      if (duration_ms >= 1000U) {
        q += "&duration=" + std::to_string(duration_ms / 1000U);
      }
      const std::string body = http_get_utf8(L"lrclib.net", utf8_to_wide(q));
      if (!body.empty()) {
        if (auto synced = extract_json_string(body, "syncedLyrics");
            synced.has_value() && parse_lrc(*synced).size() >= 2) {
          found_lrc = *synced;
        }
      }
      if (found_lrc.empty()) {
        std::string sq = "/api/search?track_name=" + url_encode(clean_title);
        if (!main_artist.empty()) {
          sq += "&artist_name=" + url_encode(main_artist);
        }
        const std::string sbody = http_get_utf8(L"lrclib.net", utf8_to_wide(sq));
        std::size_t cursor = 0;
        int best_score = -10000;
        for (int i = 0; i < 8; ++i) {
          const std::size_t key_pos = sbody.find("\"syncedLyrics\"", cursor);
          if (key_pos == std::string::npos) break;
          const std::size_t obj_start = sbody.rfind('{', key_pos);
          if (obj_start != std::string::npos) {
            if (auto synced = extract_json_string(sbody, "syncedLyrics", obj_start);
                synced.has_value() && parse_lrc(*synced).size() >= 2) {
              const std::string ct = extract_json_string(sbody, "trackName", obj_start).value_or("");
              const std::string ca = extract_json_string(sbody, "artistName", obj_start).value_or("");
              const std::uint64_t dur_s = extract_json_uint(sbody, "duration", obj_start).value_or(0);
              const int sc = score_candidate(ct, ca, dur_s * 1000ULL);
              if (sc > best_score) {
                best_score = sc;
                found_lrc = *synced;
              }
            }
          }
          cursor = key_pos + 14;
        }
      }
    };

    // 2a. Non-CJK tracks query LRCLIB first; CJK tracks prioritize native Simplified Chinese sources first.
    if (!prefer_chinese_sources) {
      try_lrclib();
    }

    // 3. NetEase Cloud Music (duration-scored + bilingual translation)
    if (found_lrc.empty()) {
      const std::string query_str =
          main_artist.empty() ? clean_title : (clean_title + " " + main_artist);
      const std::wstring headers =
          L"Referer: https://music.163.com/\r\nUser-Agent: Mozilla/5.0\r\n";
      std::string search_body = http_get_utf8(
          L"music.163.com",
          utf8_to_wide("/api/cloudsearch/pc?s=" + url_encode(query_str) + "&type=1&limit=8"),
          headers);
      if (search_body.find("\"songs\"") == std::string::npos) {
        search_body = http_get_utf8(
            L"music.163.com",
            utf8_to_wide("/api/search/get?s=" + url_encode(query_str) + "&type=1&limit=8"),
            headers);
      }

      struct NetEaseCand { std::uint64_t id; int score; std::uint32_t dur_ms; };
      std::vector<NetEaseCand> cands;
      std::size_t pos = search_body.find("\"songs\"");
      while (pos != std::string::npos && cands.size() < 8) {
        const std::size_t id_key = search_body.find("\"id\"", pos);
        if (id_key == std::string::npos) break;
        const auto song_id = extract_json_uint(search_body, "id", id_key);
        const std::string ct = extract_json_string(search_body, "name", id_key).value_or("");
        auto dt_ms = extract_json_uint(search_body, "dt", id_key);
        if (!dt_ms.has_value()) dt_ms = extract_json_uint(search_body, "duration", id_key);
        if (song_id.has_value() && *song_id > 0) {
          cands.push_back(NetEaseCand{*song_id, score_candidate(ct, "", dt_ms.value_or(0)),
                                      static_cast<std::uint32_t>(dt_ms.value_or(0))});
        }
        pos = id_key + 4;
      }
      std::sort(cands.begin(), cands.end(), [](const NetEaseCand& a, const NetEaseCand& b) {
        return a.score > b.score;
      });
      for (std::size_t i = 0; i < std::min<std::size_t>(4, cands.size()); ++i) {
        const std::string lyric_path =
            "/api/song/lyric?id=" + std::to_string(cands[i].id) + "&lv=1&tv=1";
        const std::string lyric_body =
            http_get_utf8(L"music.163.com", utf8_to_wide(lyric_path), headers);
        const std::size_t lrc_pos = lyric_body.find("\"lrc\"");
        if (lrc_pos != std::string::npos) {
          if (auto lrc = extract_json_string(lyric_body, "lyric", lrc_pos);
              lrc.has_value() && parse_lrc(*lrc).size() >= 2) {
            found_lrc = *lrc;
            res.matched_duration_ms = cands[i].dur_ms;
            const std::size_t tlrc_pos = lyric_body.find("\"tlyric\"");
            if (tlrc_pos != std::string::npos) {
              if (auto tlrc = extract_json_string(lyric_body, "lyric", tlrc_pos);
                  tlrc.has_value() && !tlrc->empty()) {
                found_tlrc = *tlrc;
              }
            }
            break;
          }
        }
      }
    }

    // 4. QQ Music fallback (duration-scored + translation)
    if (found_lrc.empty()) {
      const std::string query_str =
          main_artist.empty() ? clean_title : (clean_title + " " + main_artist);
      const std::wstring headers =
          L"Referer: https://y.qq.com/\r\nUser-Agent: Mozilla/5.0\r\n";
      const std::string sbody = http_get_utf8(
          L"c.y.qq.com",
          utf8_to_wide("/soso/fcgi-bin/client_search_cp?w=" + url_encode(query_str) + "&format=json&n=6"),
          headers);
      struct QQCand { std::string mid; int score; };
      std::vector<QQCand> cands;
      std::size_t cursor = sbody.find("\"list\"");
      while (cursor != std::string::npos && cands.size() < 6) {
        const std::size_t mid_key = sbody.find("\"songmid\"", cursor);
        if (mid_key == std::string::npos) break;
        const auto mid = extract_json_string(sbody, "songmid", mid_key);
        const std::string ct = extract_json_string(sbody, "songname", cursor).value_or("");
        const std::uint64_t interval_s = extract_json_uint(sbody, "interval", cursor).value_or(0);
        if (mid.has_value() && !mid->empty()) {
          cands.push_back(QQCand{*mid, score_candidate(ct, "", interval_s * 1000ULL)});
        }
        cursor = mid_key + 9;
      }
      std::sort(cands.begin(), cands.end(), [](const QQCand& a, const QQCand& b) {
        return a.score > b.score;
      });
      for (std::size_t i = 0; i < std::min<std::size_t>(3, cands.size()); ++i) {
        const std::string lbody = http_get_utf8(
            L"c.y.qq.com",
            utf8_to_wide("/lyric/fcgi-bin/fcg_query_lyric_new.fcg?songmid=" +
                         url_encode(cands[i].mid) + "&format=json&nobase64=1"),
            headers);
        if (auto lrc = extract_json_string(lbody, "lyric");
            lrc.has_value() && !lrc->empty()) {
          std::string unescaped = unescape_html_entities(*lrc);
          if (parse_lrc(unescaped).size() >= 2) {
            found_lrc = std::move(unescaped);
            if (auto tlrc = extract_json_string(lbody, "trans");
                tlrc.has_value() && !tlrc->empty()) {
              found_tlrc = unescape_html_entities(*tlrc);
            }
            break;
          }
        }
      }
    }

    // 5. KuGou fallback
    if (found_lrc.empty()) {
      const std::string query_str =
          main_artist.empty() ? clean_title : (clean_title + " " + main_artist);
      std::string spath = "/search?ver=1&man=yes&client=pc&keyword=" + url_encode(query_str);
      if (duration_ms > 0) {
        spath += "&duration=" + std::to_string(duration_ms);
      }
      const std::string sbody = http_get_utf8(L"lyrics.kugou.com", utf8_to_wide(spath));
      const std::size_t cand_pos = sbody.find("\"candidates\"");
      if (cand_pos != std::string::npos) {
        const auto kid = extract_json_string(sbody, "id", cand_pos);
        const auto akey = extract_json_string(sbody, "accesskey", cand_pos);
        if (kid.has_value() && akey.has_value() && !kid->empty() && !akey->empty()) {
          const std::string dpath = "/download?ver=1&client=pc&id=" + url_encode(*kid) +
                                    "&accesskey=" + url_encode(*akey) + "&fmt=lrc&charset=utf8";
          const std::string dbody = http_get_utf8(L"lyrics.kugou.com", utf8_to_wide(dpath));
          if (auto b64 = extract_json_string(dbody, "content");
              b64.has_value() && !b64->empty()) {
            std::string decoded = base64_decode_utf8(*b64);
            if (parse_lrc(decoded).size() >= 2) {
              found_lrc = std::move(decoded);
            }
          }
        }
      }
    }

    // 6. LRCLIB fallback for CJK tracks (normalized to Simplified Chinese below)
    if (prefer_chinese_sources && found_lrc.empty()) {
      try_lrclib();
    }

    if (!found_lrc.empty()) {
      res.lines = parse_lrc(found_lrc);
      if (!found_tlrc.empty()) {
        merge_translated_lrc(res.lines, found_tlrc);
      }
      normalize_lines(res.lines);
      if (res.matched_duration_ms == 0U && !res.lines.empty()) {
        res.matched_duration_ms = res.lines.back().time_ms + 6000U;
      }
      if (res.lines.size() >= 2) {
        std::ofstream out(cache_file, std::ios::binary | std::ios::trunc);
        if (out.is_open()) {
          out << found_lrc;
          if (!found_tlrc.empty()) {
            out << "\n===TLRC===\n" << found_tlrc;
          }
        }
      }
    }
    return res;
  }

  static void execute_media_key_fallback(TouchBarActionKind kind) {
    switch (kind) {
      case TouchBarActionKind::MediaPlayPause:
        send_virtual_key_combo({VK_MEDIA_PLAY_PAUSE});
        break;
      case TouchBarActionKind::MediaNext:
        send_virtual_key_combo({VK_MEDIA_NEXT_TRACK});
        break;
      case TouchBarActionKind::MediaPrev:
        send_virtual_key_combo({VK_MEDIA_PREV_TRACK});
        break;
      default:
        break;
    }
  }

  TouchBarSystemStateMessage collect_system_state() {
    TouchBarSystemStateMessage msg{};
    msg.host_epoch_ms = epoch_now_ms();

    // Foreground window & process name
    HWND fg = GetForegroundWindow();
    if (fg != nullptr) {
      DWORD pid = 0;
      const DWORD tid = GetWindowThreadProcessId(fg, &pid);
      if (pid != 0) {
        HANDLE proc =
            OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (proc != nullptr) {
          wchar_t path_buf[MAX_PATH]{};
          DWORD len = MAX_PATH;
          if (QueryFullProcessImageNameW(proc, 0, path_buf, &len) && len > 0) {
            const std::filesystem::path p(path_buf);
            const std::string exe = wide_to_utf8(p.filename().wstring());
            msg.app_id = exe;
            msg.app_name = wide_to_utf8(p.stem().wstring());
            msg.app_category = classify_app_exe(exe);
          }
          CloseHandle(proc);
        }
      }
      // IME state
      const HKL hkl = GetKeyboardLayout(tid);
      const WORD lang_id = LOWORD(reinterpret_cast<std::uintptr_t>(hkl));
      const WORD primary_lang = PRIMARYLANGID(lang_id);
      if (primary_lang == LANG_CHINESE) {
        bool native_mode = true;
        HWND ime_wnd = ImmGetDefaultIMEWnd(fg);
        if (ime_wnd != nullptr) {
          const LRESULT open =
              SendMessageW(ime_wnd, WM_IME_CONTROL, 0x0005 /* IMC_GETOPENSTATUS */, 0);
          const LRESULT conv =
              SendMessageW(ime_wnd, WM_IME_CONTROL, 0x0001 /* IMC_GETCONVERSIONMODE */, 0);
          native_mode = (open != 0) && ((conv & IME_CMODE_NATIVE) != 0);
        }
        msg.ime_mode =
            native_mode ? TouchBarImeMode::Zh : TouchBarImeMode::Ascii;
        msg.ime_label = native_mode ? "中" : "英";
      } else if (primary_lang == LANG_JAPANESE) {
        msg.ime_mode = TouchBarImeMode::Ja;
        msg.ime_label = "あ";
      } else if (primary_lang == LANG_KOREAN) {
        msg.ime_mode = TouchBarImeMode::Ko;
        msg.ime_label = "한";
      } else {
        msg.ime_mode = TouchBarImeMode::Ascii;
        msg.ime_label = "EN";
      }
    }

    if ((GetKeyState(VK_CAPITAL) & 0x0001) != 0) {
      msg.state_flags |= deskmate::protocol::kTbSysFlagCapsLock;
    }

    // CoreAudio master volume & mute
    std::uint8_t vol = 0;
    bool muted = false;
    if (read_master_volume(vol, muted)) {
      msg.volume_pct = vol;
      msg.state_flags |= deskmate::protocol::kTbSysFlagVolumeValid;
      if (muted) {
        msg.state_flags |= deskmate::protocol::kTbSysFlagMuted;
      }
    }

    // CPU usage delta
    FILETIME idle_ft{}, kernel_ft{}, user_ft{};
    if (GetSystemTimes(&idle_ft, &kernel_ft, &user_ft)) {
      auto to_u64 = [](const FILETIME& ft) -> std::uint64_t {
        return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32U) |
               static_cast<std::uint64_t>(ft.dwLowDateTime);
      };
      const std::uint64_t idle = to_u64(idle_ft);
      const std::uint64_t total = to_u64(kernel_ft) + to_u64(user_ft);
      if (prev_cpu_total_ > 0 && total > prev_cpu_total_) {
        const std::uint64_t d_total = total - prev_cpu_total_;
        const std::uint64_t d_idle =
            idle >= prev_cpu_idle_ ? (idle - prev_cpu_idle_) : 0ULL;
        const double busy =
            100.0 * static_cast<double>(d_total - std::min(d_total, d_idle)) /
            static_cast<double>(d_total);
        cached_cpu_pct_ = static_cast<std::uint8_t>(
            std::clamp(std::lround(busy), 0L, 100L));
      }
      prev_cpu_idle_ = idle;
      prev_cpu_total_ = total;
    }
    msg.cpu_pct = cached_cpu_pct_;

    // RAM usage
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
      msg.mem_pct = static_cast<std::uint8_t>(
          std::min<DWORD>(100U, mem.dwMemoryLoad));
    }

    // Battery status
    SYSTEM_POWER_STATUS pwr{};
    if (GetSystemPowerStatus(&pwr) && pwr.BatteryLifePercent <= 100 &&
        (pwr.BatteryFlag & 128) == 0) {
      msg.battery_pct = pwr.BatteryLifePercent;
      msg.state_flags |= deskmate::protocol::kTbSysFlagBatteryValid;
      if (pwr.ACLineStatus == 1) {
        msg.state_flags |= deskmate::protocol::kTbSysFlagCharging;
      }
    }

    return msg;
  }

  void execute_action(const TouchBarActionMessage& act) {
    switch (act.action_kind) {
      case TouchBarActionKind::SetVolumeAbsolute:
        set_master_volume_pct(act.param_i32);
        break;
      case TouchBarActionKind::ToggleMute:
        toggle_master_mute();
        break;
      case TouchBarActionKind::MediaPlayPause:
      case TouchBarActionKind::MediaNext:
      case TouchBarActionKind::MediaPrev:
      case TouchBarActionKind::MediaSeekMs: {
        std::lock_guard lock(action_mutex_);
        pending_smtc_actions_.push_back(SmtcAction{act.action_kind,
                                                   act.param_i32});
        break;
      }
      case TouchBarActionKind::CopyTextToClipboard:
        if (!act.payload.empty()) {
          copy_utf8_to_clipboard(act.payload);
        }
        break;
      case TouchBarActionKind::SwitchInputMethod:
        send_virtual_key_combo({VK_LWIN, VK_SPACE});
        break;
      case TouchBarActionKind::LockScreen:
        (void)LockWorkStation();
        break;
      case TouchBarActionKind::TriggerScreenshot:
        send_virtual_key_combo({VK_LWIN, VK_LSHIFT, 'S'});
        break;
      case TouchBarActionKind::SetBrightnessAbsolute:
      case TouchBarActionKind::ActivateApp:
      default:
        break;
    }
  }
#else
  TouchBarSystemStateMessage collect_system_state() {
    TouchBarSystemStateMessage msg{};
    msg.host_epoch_ms = epoch_now_ms();
    return msg;
  }
  void execute_action(const TouchBarActionMessage&) {}
#endif

  std::mutex sub_mutex_;
  std::unordered_map<std::uint64_t, LinkSub> subs_;
  std::atomic<bool> any_subscribed_{false};
  std::atomic<bool> wants_spectrum_{false};

  std::mutex cb_mutex_;
  SpectrumInterestCallback spectrum_cb_;

  std::mutex worker_mutex_;
  bool workers_started_{false};
  std::atomic<bool> stop_flag_{false};
  std::thread smtc_thread_;
  std::thread lyrics_thread_;

  std::mutex action_mutex_;
  std::deque<SmtcAction> pending_smtc_actions_;

  std::mutex media_mutex_;
  TouchBarMediaStateMessage media_state_{};
  std::uint64_t media_version_{0};
  std::unordered_map<std::uint64_t, std::uint64_t> link_media_version_;
  std::optional<TouchBarMediaArtMessage> media_art_;
  LyricsResult lyrics_{};
  std::uint32_t pending_lyrics_track_id_{0};
  std::uint32_t last_fetched_lyrics_id_{0};
  std::string pending_lyrics_title_;
  std::string pending_lyrics_artist_;
  std::uint32_t pending_lyrics_duration_ms_{0};

  AudioSpectrumAnalyzer spectrum_;
  std::uint64_t prev_cpu_idle_{0};
  std::uint64_t prev_cpu_total_{0};
  std::uint8_t cached_cpu_pct_{0};
};

TouchBarCoordinator::TouchBarCoordinator() : impl_(std::make_unique<Impl>()) {}

TouchBarCoordinator::~TouchBarCoordinator() = default;

void TouchBarCoordinator::set_spectrum_interest_callback(
    SpectrumInterestCallback cb) {
  std::lock_guard lock(impl_->cb_mutex_);
  impl_->spectrum_cb_ = std::move(cb);
}

void TouchBarCoordinator::handle_incoming(std::uint64_t link_id,
                                          const ReceivedTouchBarMessage& msg,
                                          const SendFn& send) {
  if (msg.opcode == ControlOpcode::TouchBarSubscribe) {
    const auto decoded = deskmate::protocol::decode_touch_bar_subscribe(msg.body);
    if (!decoded) {
      return;
    }
    const auto& sub_msg = decoded.value();
    {
      std::lock_guard lock(impl_->sub_mutex_);
      auto& entry = impl_->subs_[link_id];
      entry.config = sub_msg;
      entry.active = (sub_msg.feature_mask != 0U);
      entry.last_sys_send_us = 0;
      entry.last_media_send_us = 0;
      entry.last_art_track_id = 0;
      entry.last_lyric_track_id = 0;
      entry.last_lyric_line_index = 0xFFFFFFFFU;
    }
    {
      std::lock_guard lock(impl_->media_mutex_);
      impl_->link_media_version_[link_id] = 0;
    }
    impl_->recompute_subscription_flags();

    if (send) {
      TouchBarSubscribeMessage ack = sub_msg;
      ack.flags |= deskmate::protocol::kTouchBarFlagAck;
      if (auto encoded = deskmate::protocol::encode_touch_bar_subscribe(ack)) {
        send(ControlOpcode::TouchBarSubscribe, std::move(encoded.value()));
      }
    }
    return;
  }

  if (msg.opcode == ControlOpcode::TouchBarAction) {
    const auto decoded = deskmate::protocol::decode_touch_bar_action(msg.body);
    if (!decoded) {
      return;
    }
    impl_->execute_action(decoded.value());
  }
}

void TouchBarCoordinator::tick(std::uint64_t link_id, const SendFn& send) {
  if (!send || !impl_->any_subscribed_.load(std::memory_order_acquire)) {
    return;
  }

  Impl::LinkSub sub_copy;
  {
    std::lock_guard lock(impl_->sub_mutex_);
    const auto it = impl_->subs_.find(link_id);
    if (it == impl_->subs_.end() || !it->second.active) {
      return;
    }
    sub_copy = it->second;
  }

  const std::uint64_t now_us = steady_now_us();

  // 1. System State (0x11)
  if ((sub_copy.config.feature_mask & deskmate::protocol::kTbFeatSystemState) !=
      0U) {
    const std::uint64_t interval_us =
        1'000'000ULL /
        std::max<std::uint64_t>(1ULL, sub_copy.config.system_stats_hz);
    const bool due = sub_copy.last_sys_send_us == 0 ||
                     (now_us >= sub_copy.last_sys_send_us &&
                      (now_us - sub_copy.last_sys_send_us) >= interval_us);
    if (due) {
      const auto sys = impl_->collect_system_state();
      if (auto encoded = deskmate::protocol::encode_touch_bar_system_state(sys)) {
        send(ControlOpcode::TouchBarSystemState, std::move(encoded.value()));
      }
      std::lock_guard lock(impl_->sub_mutex_);
      if (auto it = impl_->subs_.find(link_id); it != impl_->subs_.end()) {
        it->second.last_sys_send_us = now_us;
        it->second.last_app_id = sys.app_id;
        it->second.last_volume_pct = sys.volume_pct;
        it->second.last_sys_flags = sys.state_flags;
        it->second.last_ime_mode = sys.ime_mode;
      }
    }
  }

  // 2. Media State (0x12), Media Art (0x14), and Synced Lyrics (0x13)
  const bool want_media =
      (sub_copy.config.feature_mask & deskmate::protocol::kTbFeatMediaState) !=
      0U;
  const bool want_art =
      (sub_copy.config.feature_mask & deskmate::protocol::kTbFeatMediaArt) !=
      0U;
  const bool want_lyrics =
      (sub_copy.config.feature_mask & deskmate::protocol::kTbFeatLyrics) != 0U;

  if (want_media || want_art || want_lyrics) {
    TouchBarMediaStateMessage media_snap{};
    std::optional<TouchBarMediaArtMessage> art_snap;
    std::optional<TouchBarLyricStateMessage> lyric_snap;
    bool send_media = false;

    {
      std::lock_guard lock(impl_->media_mutex_);
      media_snap = impl_->media_state_;
      const std::uint64_t ver = impl_->media_version_;
      const auto ver_it = impl_->link_media_version_.find(link_id);
      const bool ver_changed =
          (ver_it == impl_->link_media_version_.end() || ver_it->second != ver);
      if (want_media &&
          (ver_changed || sub_copy.last_media_send_us == 0 ||
           (media_snap.playback_state == TouchBarPlaybackState::Playing &&
            now_us > sub_copy.last_media_send_us &&
            (now_us - sub_copy.last_media_send_us) >= 3'000'000ULL))) {
        send_media = true;
        impl_->link_media_version_[link_id] = ver;
      }

      if (want_art && impl_->media_art_.has_value() &&
          impl_->media_art_->track_id != 0U &&
          impl_->media_art_->track_id == media_snap.track_id &&
          sub_copy.last_art_track_id != impl_->media_art_->track_id) {
        art_snap = impl_->media_art_;
      }

      if (want_lyrics && media_snap.track_id != 0U &&
          impl_->lyrics_.track_id == media_snap.track_id &&
          !impl_->lyrics_.lines.empty()) {
        // Compute current extrapolated playback position in ms.
        std::uint32_t cur_pos_ms = media_snap.position_ms;
        if (media_snap.playback_state == TouchBarPlaybackState::Playing &&
            now_us > media_snap.anchor_host_us) {
          const double dt_ms =
              static_cast<double>(now_us - media_snap.anchor_host_us) / 1000.0;
          const double rate =
              static_cast<double>(media_snap.playback_rate_x1000) / 1000.0;
          cur_pos_ms += static_cast<std::uint32_t>(std::llround(dt_ms * rate));
        }

        const std::uint32_t eval_pos_ms =
            (media_snap.playback_state == TouchBarPlaybackState::Playing)
                ? (cur_pos_ms + 120U)
                : cur_pos_ms;

        const auto& lines = impl_->lyrics_.lines;
        auto it = std::upper_bound(
            lines.begin(), lines.end(), eval_pos_ms,
            [](std::uint32_t t, const LyricLine& line) {
              return t < line.time_ms;
            });
        if (it == lines.begin()) {
          // Intro before first lyric line: send clearing/preview packet.
          constexpr std::uint32_t kIntroIdx = 0xFFFFFFFEU;
          if (sub_copy.last_lyric_track_id != media_snap.track_id ||
              sub_copy.last_lyric_line_index != kIntroIdx) {
            TouchBarLyricStateMessage lm{};
            lm.track_id = media_snap.track_id;
            lm.line_index = kIntroIdx;
            lm.line_start_ms = 0U;
            lm.line_end_ms = lines.front().time_ms;
            lm.next_text = lines.front().text;
            lyric_snap = std::move(lm);
          }
        } else {
          const std::size_t idx = static_cast<std::size_t>((it - lines.begin()) - 1);
          if (sub_copy.last_lyric_track_id != media_snap.track_id ||
              sub_copy.last_lyric_line_index != static_cast<std::uint32_t>(idx)) {
            TouchBarLyricStateMessage lm{};
            lm.track_id = media_snap.track_id;
            lm.line_index = static_cast<std::uint32_t>(idx);
            lm.line_start_ms = lines[idx].time_ms;
            lm.line_end_ms =
                (idx + 1 < lines.size())
                    ? lines[idx + 1].time_ms
                    : std::max(media_snap.duration_ms, lines[idx].time_ms + 5000U);
            lm.text = lines[idx].text;
            if ((sub_copy.config.flags & deskmate::protocol::kTouchBarFlagPreferSub) !=
                0U) {
              lm.sub_text = lines[idx].sub_text;
            }
            if (idx + 1 < lines.size()) {
              lm.next_text = lines[idx + 1].text;
            }
            lyric_snap = std::move(lm);
          }
        }
      }
    }

    if (send_media) {
      if (auto encoded =
              deskmate::protocol::encode_touch_bar_media_state(media_snap)) {
        send(ControlOpcode::TouchBarMediaState, std::move(encoded.value()));
      }
      std::lock_guard lock(impl_->sub_mutex_);
      if (auto it = impl_->subs_.find(link_id); it != impl_->subs_.end()) {
        it->second.last_media_send_us = now_us;
      }
    }

    if (art_snap.has_value()) {
      if (auto encoded =
              deskmate::protocol::encode_touch_bar_media_art(*art_snap)) {
        send(ControlOpcode::TouchBarMediaArt, std::move(encoded.value()));
      }
      std::lock_guard lock(impl_->sub_mutex_);
      if (auto it = impl_->subs_.find(link_id); it != impl_->subs_.end()) {
        it->second.last_art_track_id = art_snap->track_id;
      }
    }

    if (lyric_snap.has_value()) {
      if (auto encoded =
              deskmate::protocol::encode_touch_bar_lyric_state(*lyric_snap)) {
        send(ControlOpcode::TouchBarLyricState, std::move(encoded.value()));
      }
      std::lock_guard lock(impl_->sub_mutex_);
      if (auto it = impl_->subs_.find(link_id); it != impl_->subs_.end()) {
        it->second.last_lyric_track_id = lyric_snap->track_id;
        it->second.last_lyric_line_index = lyric_snap->line_index;
      }
    }
  }

  // 3. Real-time 16-band Audio Spectrum (0x15)
  if ((sub_copy.config.feature_mask & deskmate::protocol::kTbFeatSpectrum) !=
      0U) {
    const std::uint64_t hz =
        std::clamp<std::uint64_t>(sub_copy.config.spectrum_hz, 5ULL, 30ULL);
    const std::uint64_t interval_us = 1'000'000ULL / hz;
    if (sub_copy.last_spectrum_send_us == 0 ||
        (now_us >= sub_copy.last_spectrum_send_us &&
         (now_us - sub_copy.last_spectrum_send_us) >= interval_us)) {
      if (auto spec = impl_->spectrum_.compute_frame(
              sub_copy.config.spectrum_bands)) {
        if (auto encoded =
                deskmate::protocol::encode_touch_bar_spectrum(*spec)) {
          send(ControlOpcode::TouchBarSpectrum, std::move(encoded.value()));
        }
      }
      std::lock_guard lock(impl_->sub_mutex_);
      if (auto it = impl_->subs_.find(link_id); it != impl_->subs_.end()) {
        it->second.last_spectrum_send_us = now_us;
      }
    }
  }
}

void TouchBarCoordinator::on_link_disconnected(std::uint64_t link_id) {
  {
    std::lock_guard lock(impl_->sub_mutex_);
    impl_->subs_.erase(link_id);
  }
  {
    std::lock_guard lock(impl_->media_mutex_);
    impl_->link_media_version_.erase(link_id);
  }
  impl_->recompute_subscription_flags();
}

void TouchBarCoordinator::stop() { impl_->stop(); }

bool TouchBarCoordinator::wants_audio_spectrum() const {
  return impl_->wants_spectrum_.load(std::memory_order_acquire);
}

void TouchBarCoordinator::ingest_audio_pcm(const std::uint8_t* pcm_s16le,
                                           std::size_t byte_count) {
  if (!wants_audio_spectrum()) {
    return;
  }
  impl_->spectrum_.ingest_pcm_s16le(pcm_s16le, byte_count);
}

}  // namespace deskmate::windows
