#include "deskmate/windows/touchbar_coordinator.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <initializer_list>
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
#include <oleauto.h>
#include <shlobj.h>
#include <wbemidl.h>
#include <wincodec.h>
#include <winhttp.h>

#include "winrt_smtc_abi.hpp"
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
  std::optional<TouchBarSpectrumMessage> compute_frame(std::uint8_t band_count,
                                                       std::uint32_t track_id,
                                                       bool is_playing) {
    const std::size_t out_bands =
        std::clamp<std::size_t>(band_count == 0 ? kNumBands : band_count, 4,
                                deskmate::protocol::kTbMaxSpectrumBands);
    const std::uint64_t now_us = steady_now_us();
    std::array<float, kFftSize> samples{};
    bool stale = false;
    {
      std::lock_guard lock(mutex_);
      stale = !has_samples_ || (now_us > last_ingest_us_ &&
                                (now_us - last_ingest_us_) > 400'000ULL);
      if (!stale) {
        for (std::size_t i = 0; i < kFftSize; ++i) {
          samples[i] = ring_[(write_pos_ + i) % kFftSize];
        }
      }
    }

    auto emit_silent_or_fallback = [&]() -> std::optional<TouchBarSpectrumMessage> {
      const bool no_recent_real_audio =
          last_non_silent_us_ == 0ULL ||
          (now_us > last_non_silent_us_ &&
           (now_us - last_non_silent_us_) > 450'000ULL);
      if (is_playing && no_recent_real_audio) {
        return synthesize_fallback(now_us, out_bands, track_id);
      }
      if (sent_silent_) {
        return std::nullopt;
      }
      sent_silent_ = true;
      smoothed_.fill(0.0f);
      TouchBarSpectrumMessage msg;
      msg.bands.assign(out_bands, 0);
      msg.peak_level = 0;
      msg.flags = deskmate::protocol::kTbSpectrumFlagSilent;
      msg.frame_seq = ++frame_seq_;
      return msg;
    };

    if (stale) {
      return emit_silent_or_fallback();
    }

    float rms_acc = 0.0f;
    std::array<std::complex<float>, kFftSize> buf{};
    for (std::size_t i = 0; i < kFftSize; ++i) {
      rms_acc += samples[i] * samples[i];
      buf[i] = std::complex<float>(samples[i] * hann_[i], 0.0f);
    }
    const float rms = std::sqrt(rms_acc / static_cast<float>(kFftSize));
    if (rms < 0.0003f) {
      return emit_silent_or_fallback();
    }
    sent_silent_ = false;
    last_non_silent_us_ = now_us;

    fft_in_place(buf);

    TouchBarSpectrumMessage msg;
    msg.bands.assign(out_bands, 0);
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

  // Graceful multi-band musical groove used ONLY when WASAPI loopback returns
  // silence/unavailable while SMTC confirms active music playback.
  TouchBarSpectrumMessage synthesize_fallback(std::uint64_t now_us,
                                              std::size_t out_bands,
                                              std::uint32_t track_id) {
    sent_silent_ = false;
    const double now_sec = static_cast<double>(now_us) / 1'000'000.0;
    const double seed_phase = static_cast<double>(track_id % 997U) * 0.013;
    const double t = now_sec + seed_phase;
    const double beat_raw = 0.5 + 0.5 * std::sin(t * 7.8);
    const double kick = std::pow(beat_raw, 2.4);
    const double snare = std::pow(0.5 + 0.5 * std::sin(t * 3.9 + 1.57), 3.0);

    for (std::size_t b = 0; b < kNumBands; ++b) {
      const double bf =
          static_cast<double>(b) / static_cast<double>(kNumBands - 1);
      const double wave1 =
          0.5 + 0.5 * std::sin(t * (5.2 + bf * 6.4) + static_cast<double>(b) * 0.72);
      const double wave2 =
          0.5 + 0.5 * std::cos(t * (8.9 - bf * 3.1) + static_cast<double>(b) * 1.19);
      const double bass_w = std::max(0.0, 1.0 - bf * 1.8);
      const double mid_w = std::max(0.0, 1.0 - std::abs(bf - 0.45) * 2.2);
      const double high_w = std::max(0.0, (bf - 0.4) * 1.4);
      const double raw_level = 0.14 + 0.46 * kick * bass_w +
                               0.34 * wave1 * (0.45 + 0.55 * mid_w) +
                               0.24 * snare * mid_w +
                               0.26 * wave2 * (0.35 + 0.65 * high_w);
      const float target = static_cast<float>(std::clamp(raw_level, 0.08, 0.94));
      const float prev = smoothed_[b];
      smoothed_[b] = target > prev ? (prev + (target - prev) * 0.62f)
                                   : (prev + (target - prev) * 0.30f);
    }

    TouchBarSpectrumMessage msg;
    msg.bands.assign(out_bands, 0);
    std::uint8_t peak = 0;
    for (std::size_t i = 0; i < out_bands; ++i) {
      const std::size_t src =
          std::min<std::size_t>(kNumBands - 1, (i * kNumBands) / out_bands);
      const auto val = static_cast<std::uint8_t>(
          std::clamp(std::lround(smoothed_[src] * 255.0f), 12L, 245L));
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
  std::uint64_t last_non_silent_us_{0};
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

bool http_get_url_bytes(const std::string& url,
                        std::vector<std::uint8_t>& out_bytes) {
  out_bytes.clear();
  const std::wstring wurl = utf8_to_wide(url);
  if (wurl.empty()) {
    return false;
  }
  URL_COMPONENTS uc{};
  uc.dwStructSize = sizeof(uc);
  wchar_t host_buf[256]{};
  wchar_t path_buf[2048]{};
  uc.lpszHostName = host_buf;
  uc.dwHostNameLength = static_cast<DWORD>(std::size(host_buf));
  uc.lpszUrlPath = path_buf;
  uc.dwUrlPathLength = static_cast<DWORD>(std::size(path_buf));
  if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc) ||
      uc.dwHostNameLength == 0) {
    return false;
  }
  const bool is_https = (uc.nScheme == INTERNET_SCHEME_HTTPS);
  HINTERNET session = WinHttpOpen(
      L"DeskMate-TouchBar/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (session == nullptr) {
    return false;
  }
  WinHttpSetTimeouts(session, 3000, 3000, 3000, 4000);
  HINTERNET connect = WinHttpConnect(session, host_buf, uc.nPort, 0);
  if (connect != nullptr) {
    HINTERNET request = WinHttpOpenRequest(
        connect, L"GET", uc.dwUrlPathLength > 0 ? path_buf : L"/", nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        is_https ? WINHTTP_FLAG_SECURE : 0);
    if (request != nullptr) {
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
            if (out_bytes.size() + avail > 2 * 1024 * 1024) {
              break;
            }
            const std::size_t old_size = out_bytes.size();
            out_bytes.resize(old_size + avail);
            DWORD read = 0;
            if (!WinHttpReadData(request, out_bytes.data() + old_size, avail,
                                 &read) ||
                read == 0) {
              out_bytes.resize(old_size);
              break;
            }
            out_bytes.resize(old_size + read);
          }
        }
      }
      WinHttpCloseHandle(request);
    }
    WinHttpCloseHandle(connect);
  }
  WinHttpCloseHandle(session);
  return !out_bytes.empty();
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

// Local WMI GUID copies so llvm-mingw portable builds do not require -lwbemuuid.
constexpr GUID kClsidWbemLocator = {
    0x4590f811, 0x1d3a, 0x11d0, {0x89, 0x1f, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24}};
constexpr GUID kIidWbemLocator = {
    0xdc12a687, 0x737f, 0x11cf, {0x88, 0x4d, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24}};

// Dynamic dxva2.dll DDC/CI brightness controller + WMI internal-panel controller.
// Runs exclusively on the background brightness thread so slow I2C/WMI calls
// never stall the USB link worker.
class WindowsBrightnessBackend {
 public:
  WindowsBrightnessBackend() = default;
  ~WindowsBrightnessBackend() { shutdown(); }

  void shutdown() {
    wmi_services_.reset();
    if (dxva2_ != nullptr) {
      FreeLibrary(dxva2_);
      dxva2_ = nullptr;
    }
    get_num_pm_ = nullptr;
    get_pm_ = nullptr;
    get_bright_ = nullptr;
    set_bright_ = nullptr;
    destroy_pm_ = nullptr;
  }

  bool read(std::uint8_t& out_pct) {
    if (read_wmi(out_pct)) {
      has_wmi_ = true;
      if (!probed_ddcci_) {
        probed_ddcci_ = true;
        std::uint8_t dummy = 0;
        has_ddcci_ = read_ddcci(dummy);
      }
      return true;
    }
    probed_ddcci_ = true;
    if (read_ddcci(out_pct)) {
      has_ddcci_ = true;
      return true;
    }
    return false;
  }

  bool set(std::uint8_t pct) {
    const std::uint8_t clamped = std::min<std::uint8_t>(100U, pct);
    bool any_ok = false;
    if (set_wmi(clamped)) {
      has_wmi_ = true;
      any_ok = true;
    }
    if (!has_wmi_ || has_ddcci_) {
      if (set_ddcci(clamped)) {
        has_ddcci_ = true;
        any_ok = true;
      }
    }
    return any_ok;
  }

 private:
  struct LocalPhysicalMonitor {
    HANDLE hPhysicalMonitor;
    WCHAR szPhysicalMonitorDescription[128];
  };

  using GetNumPmFn = BOOL(WINAPI*)(HMONITOR, LPDWORD);
  using GetPmFn = BOOL(WINAPI*)(HMONITOR, DWORD, LocalPhysicalMonitor*);
  using GetBrightFn = BOOL(WINAPI*)(HANDLE, LPDWORD, LPDWORD, LPDWORD);
  using SetBrightFn = BOOL(WINAPI*)(HANDLE, DWORD);
  using DestroyPmFn = BOOL(WINAPI*)(DWORD, LocalPhysicalMonitor*);

  struct BstrGuard {
    BSTR value{nullptr};
    explicit BstrGuard(const wchar_t* s) : value(s ? SysAllocString(s) : nullptr) {}
    ~BstrGuard() {
      if (value != nullptr) {
        SysFreeString(value);
      }
    }
    BstrGuard(const BstrGuard&) = delete;
    BstrGuard& operator=(const BstrGuard&) = delete;
  };

  bool ensure_wmi() {
    if (wmi_services_) {
      return true;
    }
    ComRef<IWbemLocator> locator;
    if (FAILED(CoCreateInstance(kClsidWbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                                kIidWbemLocator,
                                reinterpret_cast<void**>(locator.put()))) ||
        !locator) {
      return false;
    }
    BstrGuard ns(L"ROOT\\WMI");
    if (ns.value == nullptr) {
      return false;
    }
    if (FAILED(locator->ConnectServer(ns.value, nullptr, nullptr, nullptr, 0,
                                      nullptr, nullptr, wmi_services_.put())) ||
        !wmi_services_) {
      return false;
    }
    (void)CoSetProxyBlanket(wmi_services_.get(), RPC_C_AUTHN_WINNT,
                            RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                            RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    return true;
  }

  bool read_wmi(std::uint8_t& out_pct) {
    if (!ensure_wmi()) {
      return false;
    }
    BstrGuard lang(L"WQL");
    BstrGuard query(
        L"SELECT CurrentBrightness FROM WmiMonitorBrightness WHERE Active=TRUE");
    ComRef<IEnumWbemClassObject> enumerator;
    const HRESULT hr = wmi_services_->ExecQuery(
        lang.value, query.value,
        WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr,
        enumerator.put());
    if (FAILED(hr) || !enumerator) {
      if (hr == static_cast<HRESULT>(WBEM_E_TRANSPORT_FAILURE)) {
        wmi_services_.reset();
      }
      return false;
    }
    ComRef<IWbemClassObject> obj;
    ULONG returned = 0;
    if (enumerator->Next(1500, 1, obj.put(), &returned) == S_OK && returned > 0 &&
        obj) {
      VARIANT val;
      VariantInit(&val);
      if (SUCCEEDED(obj->Get(L"CurrentBrightness", 0, &val, nullptr, nullptr))) {
        int pct = -1;
        switch (val.vt) {
          case VT_UI1: pct = static_cast<int>(val.bVal); break;
          case VT_I2: pct = static_cast<int>(val.iVal); break;
          case VT_UI2: pct = static_cast<int>(val.uiVal); break;
          case VT_I4: pct = static_cast<int>(val.lVal); break;
          case VT_UI4: pct = static_cast<int>(val.ulVal); break;
          default: break;
        }
        VariantClear(&val);
        if (pct >= 0) {
          out_pct = static_cast<std::uint8_t>(std::clamp(pct, 0, 100));
          return true;
        }
      } else {
        VariantClear(&val);
      }
    }
    return false;
  }

  bool set_wmi(std::uint8_t pct) {
    if (!ensure_wmi()) {
      return false;
    }
    BstrGuard cls_name(L"WmiMonitorBrightnessMethods");
    BstrGuard method_name(L"WmiSetBrightness");
    ComRef<IWbemClassObject> cls;
    const HRESULT obj_hr = wmi_services_->GetObject(cls_name.value, 0, nullptr,
                                                    cls.put(), nullptr);
    if (FAILED(obj_hr) || !cls) {
      if (obj_hr == static_cast<HRESULT>(WBEM_E_TRANSPORT_FAILURE)) {
        wmi_services_.reset();
      }
      return false;
    }
    ComRef<IWbemClassObject> in_sig;
    if (FAILED(cls->GetMethod(method_name.value, 0, in_sig.put(), nullptr)) ||
        !in_sig) {
      return false;
    }
    ComRef<IWbemClassObject> in_params;
    if (FAILED(in_sig->SpawnInstance(0, in_params.put())) || !in_params) {
      return false;
    }
    VARIANT v_timeout;
    VariantInit(&v_timeout);
    v_timeout.vt = VT_I4;
    v_timeout.lVal = 0;
    (void)in_params->Put(L"Timeout", 0, &v_timeout, CIM_UINT32);
    VariantClear(&v_timeout);

    VARIANT v_bright;
    VariantInit(&v_bright);
    v_bright.vt = VT_UI1;
    v_bright.bVal = pct;
    (void)in_params->Put(L"Brightness", 0, &v_bright, CIM_UINT8);
    VariantClear(&v_bright);

    BstrGuard lang(L"WQL");
    BstrGuard query(
        L"SELECT __RELPATH FROM WmiMonitorBrightnessMethods WHERE Active=TRUE");
    ComRef<IEnumWbemClassObject> enumerator;
    if (FAILED(wmi_services_->ExecQuery(
            lang.value, query.value,
            WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr,
            enumerator.put())) ||
        !enumerator) {
      return false;
    }
    bool ok = false;
    while (true) {
      ComRef<IWbemClassObject> inst;
      ULONG returned = 0;
      if (enumerator->Next(1500, 1, inst.put(), &returned) != S_OK ||
          returned == 0 || !inst) {
        break;
      }
      VARIANT v_path;
      VariantInit(&v_path);
      if (SUCCEEDED(inst->Get(L"__RELPATH", 0, &v_path, nullptr, nullptr)) &&
          v_path.vt == VT_BSTR && v_path.bstrVal != nullptr) {
        if (SUCCEEDED(wmi_services_->ExecMethod(
                v_path.bstrVal, method_name.value, 0, nullptr, in_params.get(),
                nullptr, nullptr))) {
          ok = true;
        }
      }
      VariantClear(&v_path);
    }
    return ok;
  }

  bool ensure_dxva2() {
    if (get_bright_ != nullptr && set_bright_ != nullptr) {
      return true;
    }
    if (dxva2_attempted_) {
      return false;
    }
    dxva2_attempted_ = true;
    dxva2_ = LoadLibraryW(L"dxva2.dll");
    if (dxva2_ == nullptr) {
      return false;
    }
    get_num_pm_ = reinterpret_cast<GetNumPmFn>(
        GetProcAddress(dxva2_, "GetNumberOfPhysicalMonitorsFromHMONITOR"));
    get_pm_ = reinterpret_cast<GetPmFn>(
        GetProcAddress(dxva2_, "GetPhysicalMonitorsFromHMONITOR"));
    get_bright_ = reinterpret_cast<GetBrightFn>(
        GetProcAddress(dxva2_, "GetMonitorBrightness"));
    set_bright_ = reinterpret_cast<SetBrightFn>(
        GetProcAddress(dxva2_, "SetMonitorBrightness"));
    destroy_pm_ = reinterpret_cast<DestroyPmFn>(
        GetProcAddress(dxva2_, "DestroyPhysicalMonitors"));
    return get_num_pm_ != nullptr && get_pm_ != nullptr &&
           get_bright_ != nullptr && set_bright_ != nullptr &&
           destroy_pm_ != nullptr;
  }

  static std::vector<HMONITOR> enumerate_monitors_primary_first() {
    struct Entry {
      HMONITOR hmon;
      bool primary;
    };
    std::vector<Entry> entries;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR hmon, HDC, LPRECT, LPARAM lparam) -> BOOL {
          MONITORINFO info{};
          info.cbSize = sizeof(info);
          bool is_primary = false;
          if (GetMonitorInfoW(hmon, &info)) {
            is_primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
          }
          auto* out = reinterpret_cast<std::vector<Entry>*>(lparam);
          out->push_back(Entry{hmon, is_primary});
          return TRUE;
        },
        reinterpret_cast<LPARAM>(&entries));
    std::stable_sort(entries.begin(), entries.end(),
                     [](const Entry& a, const Entry& b) {
                       return a.primary && !b.primary;
                     });
    std::vector<HMONITOR> result;
    result.reserve(entries.size());
    for (const auto& e : entries) {
      result.push_back(e.hmon);
    }
    return result;
  }

  bool read_ddcci(std::uint8_t& out_pct) {
    if (!ensure_dxva2()) {
      return false;
    }
    for (HMONITOR hmon : enumerate_monitors_primary_first()) {
      DWORD count = 0;
      if (!get_num_pm_(hmon, &count) || count == 0 || count > 16) {
        continue;
      }
      std::vector<LocalPhysicalMonitor> pms(count);
      if (!get_pm_(hmon, count, pms.data())) {
        continue;
      }
      bool found = false;
      for (DWORD i = 0; i < count; ++i) {
        DWORD min_b = 0, cur_b = 0, max_b = 0;
        if (get_bright_(pms[i].hPhysicalMonitor, &min_b, &cur_b, &max_b) &&
            max_b > min_b) {
          const double ratio = static_cast<double>(cur_b - min_b) /
                               static_cast<double>(max_b - min_b);
          out_pct = static_cast<std::uint8_t>(
              std::clamp(std::lround(ratio * 100.0), 0L, 100L));
          found = true;
          break;
        }
      }
      destroy_pm_(count, pms.data());
      if (found) {
        return true;
      }
    }
    return false;
  }

  bool set_ddcci(std::uint8_t pct) {
    if (!ensure_dxva2()) {
      return false;
    }
    bool any_ok = false;
    for (HMONITOR hmon : enumerate_monitors_primary_first()) {
      DWORD count = 0;
      if (!get_num_pm_(hmon, &count) || count == 0 || count > 16) {
        continue;
      }
      std::vector<LocalPhysicalMonitor> pms(count);
      if (!get_pm_(hmon, count, pms.data())) {
        continue;
      }
      for (DWORD i = 0; i < count; ++i) {
        DWORD min_b = 0, cur_b = 0, max_b = 0;
        if (get_bright_(pms[i].hPhysicalMonitor, &min_b, &cur_b, &max_b) &&
            max_b > min_b) {
          const DWORD target = static_cast<DWORD>(
              min_b + std::lround(static_cast<double>(max_b - min_b) *
                                  static_cast<double>(pct) / 100.0));
          if (set_bright_(pms[i].hPhysicalMonitor, target)) {
            any_ok = true;
          }
        }
      }
      destroy_pm_(count, pms.data());
    }
    return any_ok;
  }

  ComRef<IWbemServices> wmi_services_;
  HMODULE dxva2_{nullptr};
  bool dxva2_attempted_{false};
  bool probed_ddcci_{false};
  bool has_wmi_{false};
  bool has_ddcci_{false};
  GetNumPmFn get_num_pm_{nullptr};
  GetPmFn get_pm_{nullptr};
  GetBrightFn get_bright_{nullptr};
  SetBrightFn set_bright_{nullptr};
  DestroyPmFn destroy_pm_{nullptr};
};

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
    std::string cover_url;
    bool is_plain_fallback{false};
    bool fetched{false};
  };

  Impl() = default;
  ~Impl() { stop(); }

  void stop() {
    stop_flag_.store(true, std::memory_order_release);
    brightness_cv_.notify_all();
    if (smtc_thread_.joinable()) {
      smtc_thread_.join();
    }
    if (lyrics_thread_.joinable()) {
      lyrics_thread_.join();
    }
    if (brightness_thread_.joinable()) {
      brightness_thread_.join();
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
      brightness_thread_ = std::thread([this] { brightness_worker_loop(); });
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
  static bool probe_window_title_fallback(TouchBarMediaStateMessage& out_next) {
    struct PlayerProbe {
      std::string exe_name;
      std::string window_title;
    };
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
          HANDLE proc =
              OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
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
              "vlc.exe", "lx-music-desktop.exe", "yesplaymusic.exe"};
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
          out->push_back(
              PlayerProbe{std::move(exe), trim_utf8(wide_to_utf8(title_buf))});
          return TRUE;
        },
        reinterpret_cast<LPARAM>(&probes));

    for (const auto& probe : probes) {
      std::string cleaned = probe.window_title;
      const std::string friendly = friendly_media_source_name(probe.exe_name);
      for (const char* sep : {" - ", " \xe2\x80\x94 ", " | "}) {
        const std::string suffix = std::string(sep) + friendly;
        if (cleaned.size() > suffix.size() &&
            cleaned.compare(cleaned.size() - suffix.size(), suffix.size(),
                            suffix) == 0) {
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
          artist = trim_utf8(
              std::string_view(cleaned).substr(pos + std::strlen(sep)));
          break;
        }
      }
      if (!title.empty()) {
        out_next = TouchBarMediaStateMessage{};
        out_next.playback_state = TouchBarPlaybackState::Playing;
        out_next.playback_rate_x1000 = 1000U;
        out_next.title = std::move(title);
        out_next.artist = std::move(artist);
        out_next.source_app = friendly;
        out_next.anchor_host_us = steady_now_us();
        out_next.track_id = fnv1a_32(out_next.title + "|" + out_next.artist + "|0");
        return true;
      }
    }
    return false;
  }

  void smtc_worker_loop() {
    (void)CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    smtc_abi::WinRtRuntime rt;
    const bool winrt_ready = rt.load();
    smtc_abi::DmSessionManager* manager = nullptr;
    std::uint32_t last_thumb_track_id = 0;

    while (!stop_flag_.load(std::memory_order_acquire)) {
      if (!any_subscribed_.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        continue;
      }

      if (winrt_ready && manager == nullptr) {
        manager = smtc_abi::request_session_manager(rt, stop_flag_);
      }

      // Execute any queued SMTC media actions first.
      std::deque<SmtcAction> actions;
      {
        std::lock_guard lock(action_mutex_);
        actions.swap(pending_smtc_actions_);
      }

      smtc_abi::DmSession* session = nullptr;
      if (manager != nullptr) {
        if (FAILED(manager->GetCurrentSession(&session))) {
          session = nullptr;
          manager->Release();
          manager = nullptr;
        }
      }

      if (session != nullptr) {
        for (const auto& act : actions) {
          bool handled = false;
          smtc_abi::DmIAsyncOperation<unsigned char>* op = nullptr;
          HRESULT ahr = E_FAIL;
          switch (act.kind) {
            case TouchBarActionKind::MediaPlayPause:
              ahr = session->TryTogglePlayPauseAsync(&op);
              break;
            case TouchBarActionKind::MediaNext:
              ahr = session->TrySkipNextAsync(&op);
              break;
            case TouchBarActionKind::MediaPrev:
              ahr = session->TrySkipPreviousAsync(&op);
              break;
            case TouchBarActionKind::MediaSeekMs: {
              const std::int64_t ticks =
                  static_cast<std::int64_t>(std::max(0, act.param_i32)) *
                  10000LL;
              ahr = session->TryChangePlaybackPositionAsync(ticks, &op);
              break;
            }
            default:
              break;
          }
          if (SUCCEEDED(ahr) && op != nullptr) {
            unsigned char res_bool = 0;
            if (smtc_abi::await_async_operation(op, res_bool, stop_flag_,
                                                1200)) {
              handled = (res_bool != 0);
            }
            op->Release();
          }
          if (!handled) {
            execute_media_key_fallback(act.kind);
          }
        }

        TouchBarMediaStateMessage next{};
        std::string raw_src;
        {
          smtc_abi::DmHString hs = nullptr;
          if (SUCCEEDED(session->get_SourceAppUserModelId(&hs)) &&
              hs != nullptr) {
            raw_src = wide_to_utf8(rt.hstring_to_wstring_and_delete(hs));
          }
        }
        next.source_app = friendly_media_source_name(raw_src);

        // Media properties (Title, Artist, AlbumTitle, Thumbnail)
        smtc_abi::DmIRandomAccessStreamReference* thumb_ref = nullptr;
        {
          smtc_abi::DmIAsyncOperation<smtc_abi::DmSessionMediaProperties*>*
              props_op = nullptr;
          if (SUCCEEDED(session->TryGetMediaPropertiesAsync(&props_op)) &&
              props_op != nullptr) {
            smtc_abi::DmSessionMediaProperties* props = nullptr;
            if (smtc_abi::await_async_operation(props_op, props, stop_flag_,
                                                1200) &&
                props != nullptr) {
              auto read_hstr =
                  [&](HRESULT (STDMETHODCALLTYPE smtc_abi::DmSessionMediaProperties::*fn)(
                      smtc_abi::DmHString*)) -> std::string {
                smtc_abi::DmHString hs = nullptr;
                if (SUCCEEDED((props->*fn)(&hs)) && hs != nullptr) {
                  return trim_utf8(
                      wide_to_utf8(rt.hstring_to_wstring_and_delete(hs)));
                }
                return {};
              };
              next.title =
                  read_hstr(&smtc_abi::DmSessionMediaProperties::get_Title);
              next.artist =
                  read_hstr(&smtc_abi::DmSessionMediaProperties::get_Artist);
              next.album = read_hstr(
                  &smtc_abi::DmSessionMediaProperties::get_AlbumTitle);
              if (next.artist.empty()) {
                next.artist = read_hstr(
                    &smtc_abi::DmSessionMediaProperties::get_AlbumArtist);
              }
              (void)props->get_Thumbnail(&thumb_ref);
              props->Release();
            }
            props_op->Release();
          }
        }

        // Playback info (status, rate, controls)
        double rate = 1.0;
        {
          smtc_abi::DmSessionPlaybackInfo* pb = nullptr;
          if (SUCCEEDED(session->GetPlaybackInfo(&pb)) && pb != nullptr) {
            std::int32_t status = 3;
            if (SUCCEEDED(pb->get_PlaybackStatus(&status))) {
              if (status == 4) {
                next.playback_state = TouchBarPlaybackState::Playing;
              } else if (status == 5) {
                next.playback_state = TouchBarPlaybackState::Paused;
              } else if (status == 2) {
                next.playback_state = TouchBarPlaybackState::Buffering;
              } else {
                next.playback_state = TouchBarPlaybackState::Stopped;
              }
            }
            smtc_abi::DmIReferenceDouble* rate_ref = nullptr;
            if (SUCCEEDED(pb->get_PlaybackRate(&rate_ref)) &&
                rate_ref != nullptr) {
              double val = 1.0;
              if (SUCCEEDED(rate_ref->get_Value(&val)) && val > 0.01) {
                rate = val;
              }
              rate_ref->Release();
            }
            smtc_abi::DmSessionPlaybackControls* controls = nullptr;
            if (SUCCEEDED(pb->get_Controls(&controls)) && controls != nullptr) {
              unsigned char flag = 0;
              if (SUCCEEDED(controls->get_IsNextEnabled(&flag)) && flag != 0) {
                next.media_flags |= deskmate::protocol::kTbMediaFlagCanNext;
              }
              flag = 0;
              if (SUCCEEDED(controls->get_IsPreviousEnabled(&flag)) &&
                  flag != 0) {
                next.media_flags |= deskmate::protocol::kTbMediaFlagCanPrev;
              }
              flag = 0;
              if (SUCCEEDED(controls->get_IsPlaybackPositionEnabled(&flag)) &&
                  flag != 0) {
                next.media_flags |= deskmate::protocol::kTbMediaFlagCanSeek;
              }
              controls->Release();
            }
            pb->Release();
          }
        }
        next.playback_rate_x1000 =
            (next.playback_state == TouchBarPlaybackState::Playing)
                ? static_cast<std::uint16_t>(
                      std::clamp(std::lround(rate * 1000.0), 0L, 4000L))
                : 0U;

        // Timeline properties (Position, EndTime, LastUpdatedTime)
        std::int64_t end_ticks = 0;
        std::int64_t pos_ticks = 0;
        std::int64_t last_upd_ticks = 0;
        {
          smtc_abi::DmSessionTimelineProperties* tl = nullptr;
          if (SUCCEEDED(session->GetTimelineProperties(&tl)) && tl != nullptr) {
            (void)tl->get_EndTime(&end_ticks);
            (void)tl->get_Position(&pos_ticks);
            (void)tl->get_LastUpdatedTime(&last_upd_ticks);
            tl->Release();
          }
        }
        session->Release();

        const bool has_smtc_timeline = (end_ticks > 0 || pos_ticks > 0);
        const std::uint32_t duration_ms =
            end_ticks > 0 ? static_cast<std::uint32_t>(end_ticks / 10000LL)
                          : 0U;
        std::uint32_t pos_ms =
            pos_ticks > 0 ? static_cast<std::uint32_t>(pos_ticks / 10000LL)
                          : 0U;

        // Extrapolate from SMTC LastUpdatedTime (Windows FILETIME 100ns ticks).
        if (has_smtc_timeline &&
            next.playback_state == TouchBarPlaybackState::Playing &&
            last_upd_ticks > 0) {
          FILETIME now_ft{};
          GetSystemTimeAsFileTime(&now_ft);
          const std::int64_t now_ticks =
              static_cast<std::int64_t>(
                  (static_cast<std::uint64_t>(now_ft.dwHighDateTime) << 32U) |
                  static_cast<std::uint64_t>(now_ft.dwLowDateTime));
          if (now_ticks > last_upd_ticks) {
            const std::int64_t elapsed_ms = (now_ticks - last_upd_ticks) / 10000LL;
            if (elapsed_ms > 0 && elapsed_ms < 3'600'000LL) {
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
            next.title + "|" + next.artist + "|" +
            std::to_string(duration_ms / 1000U);
        next.track_id = next.title.empty() ? 0U : fnv1a_32(track_key);

        // Fetch SMTC thumbnail once per track_id.
        if (thumb_ref != nullptr) {
          if (next.track_id != 0U && next.track_id != last_thumb_track_id) {
            last_thumb_track_id = next.track_id;
            std::vector<std::uint8_t> raw;
            if (smtc_abi::read_thumbnail_bytes(rt, thumb_ref, stop_flag_,
                                               raw)) {
              TouchBarMediaArtMessage art{};
              art.track_id = next.track_id;
              if (compress_thumbnail_to_64px_jpeg(raw, 64, art)) {
                std::lock_guard lock(media_mutex_);
                media_art_ = std::move(art);
              }
            }
          }
          thumb_ref->Release();
        }

        {
          std::lock_guard lock(media_mutex_);
          const bool track_changed = (media_state_.track_id != next.track_id);
          if (track_changed) {
            if (media_art_.has_value() &&
                media_art_->track_id != next.track_id) {
              media_art_.reset();
            }
            if (lyrics_.track_id != next.track_id) {
              lyrics_ = LyricsResult{};
            }
            if (next.track_id == 0U) {
              last_thumb_track_id = 0;
              pending_lyrics_track_id_ = 0;
              last_fetched_lyrics_id_ = 0;
            }
          } else if (!has_smtc_timeline && next.track_id != 0U) {
            // Sparse-timeline SMTC player fallback: preserve local clock
            // extrapolation and lyrics-matched duration.
            if (media_state_.playback_state == TouchBarPlaybackState::Playing &&
                next.playback_state == TouchBarPlaybackState::Playing &&
                media_state_.anchor_host_us > 0U &&
                next.anchor_host_us >= media_state_.anchor_host_us) {
              const std::uint64_t elapsed_ms =
                  (next.anchor_host_us - media_state_.anchor_host_us) / 1000ULL;
              const std::uint64_t est_pos =
                  static_cast<std::uint64_t>(media_state_.position_ms) +
                  elapsed_ms;
              next.position_ms =
                  media_state_.duration_ms > 0U
                      ? static_cast<std::uint32_t>(std::min<std::uint64_t>(
                            media_state_.duration_ms, est_pos))
                      : static_cast<std::uint32_t>(est_pos);
            } else {
              next.position_ms = media_state_.position_ms;
            }
            next.duration_ms = media_state_.duration_ms;
          }

          if (media_art_.has_value() &&
              media_art_->track_id == next.track_id) {
            next.media_flags |= deskmate::protocol::kTbMediaFlagHasArt;
          }
          if (lyrics_.track_id == next.track_id) {
            if (!lyrics_.lines.empty()) {
              next.media_flags |= deskmate::protocol::kTbMediaFlagHasLyrics;
            }
            if (next.duration_ms == 0U && lyrics_.matched_duration_ms > 0U) {
              next.duration_ms = lyrics_.matched_duration_ms;
            }
          }
          const bool pos_jumped =
              has_smtc_timeline &&
              std::abs(static_cast<std::int64_t>(media_state_.position_ms) -
                       static_cast<std::int64_t>(next.position_ms)) > 600;
          const bool changed =
              track_changed ||
              media_state_.playback_state != next.playback_state ||
              media_state_.media_flags != next.media_flags ||
              media_state_.duration_ms != next.duration_ms ||
              media_state_.title != next.title ||
              media_state_.artist != next.artist || pos_jumped;
          if (next.track_id != 0U && next.track_id != pending_lyrics_track_id_ &&
              next.track_id != lyrics_.track_id) {
            pending_lyrics_track_id_ = next.track_id;
            pending_lyrics_title_ = next.title;
            pending_lyrics_artist_ = next.artist;
            pending_lyrics_album_ = next.album;
            pending_lyrics_source_app_ = next.source_app;
            pending_lyrics_duration_ms_ = next.duration_ms;
          }
          media_state_ = std::move(next);
          if (changed) {
            media_version_++;
          }
        }
      } else {
        // No active SMTC session: forward media actions via VK_MEDIA_* and
        // fall back to window-title probing for legacy non-SMTC players.
        for (const auto& act : actions) {
          execute_media_key_fallback(act.kind);
        }
        TouchBarMediaStateMessage next{};
        next.playback_state = TouchBarPlaybackState::Stopped;
        const bool found = probe_window_title_fallback(next);
        {
          std::lock_guard lock(media_mutex_);
          const bool track_changed = (media_state_.track_id != next.track_id);
          if (track_changed) {
            media_art_.reset();
            lyrics_ = LyricsResult{};
            last_thumb_track_id = 0;
            if (!found) {
              pending_lyrics_track_id_ = 0;
              last_fetched_lyrics_id_ = 0;
            }
          } else if (found && next.track_id != 0U) {
            if (media_state_.playback_state == TouchBarPlaybackState::Playing &&
                media_state_.anchor_host_us > 0U &&
                next.anchor_host_us >= media_state_.anchor_host_us) {
              const std::uint64_t elapsed_ms =
                  (next.anchor_host_us - media_state_.anchor_host_us) / 1000ULL;
              const std::uint64_t est_pos =
                  static_cast<std::uint64_t>(media_state_.position_ms) +
                  elapsed_ms;
              next.position_ms =
                  media_state_.duration_ms > 0U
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
          if (media_art_.has_value() &&
              media_art_->track_id == next.track_id) {
            next.media_flags |= deskmate::protocol::kTbMediaFlagHasArt;
          }
          const bool changed =
              track_changed ||
              media_state_.playback_state != next.playback_state ||
              media_state_.media_flags != next.media_flags ||
              media_state_.duration_ms != next.duration_ms ||
              media_state_.title != next.title ||
              media_state_.artist != next.artist;
          if (found && next.track_id != 0U &&
              next.track_id != pending_lyrics_track_id_ &&
              next.track_id != lyrics_.track_id) {
            pending_lyrics_track_id_ = next.track_id;
            pending_lyrics_title_ = next.title;
            pending_lyrics_artist_ = next.artist;
            pending_lyrics_album_ = next.album;
            pending_lyrics_source_app_ = next.source_app;
            pending_lyrics_duration_ms_ = 0;
          }
          media_state_ = std::move(next);
          if (changed) {
            media_version_++;
          }
        }
      }

      std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }

    if (manager != nullptr) {
      manager->Release();
      manager = nullptr;
    }
    rt.unload();
    CoUninitialize();
  }

  void lyrics_worker_loop() {
    (void)CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    while (!stop_flag_.load(std::memory_order_acquire)) {
      std::uint32_t target_id = 0;
      std::string title;
      std::string artist;
      std::string album;
      std::string source_app;
      std::uint32_t duration_ms = 0;
      {
        std::lock_guard lock(media_mutex_);
        if (pending_lyrics_track_id_ != 0 &&
            pending_lyrics_track_id_ != last_fetched_lyrics_id_) {
          target_id = pending_lyrics_track_id_;
          title = pending_lyrics_title_;
          artist = pending_lyrics_artist_;
          album = pending_lyrics_album_;
          source_app = pending_lyrics_source_app_;
          duration_ms = pending_lyrics_duration_ms_;
          last_fetched_lyrics_id_ = target_id;
        }
      }
      if (target_id == 0 || title.empty()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        continue;
      }

      LyricsResult result = fetch_lyrics_multi_source(
          target_id, title, artist, album, source_app, duration_ms);
      bool need_art_fallback = false;
      std::string fallback_cover_url = result.cover_url;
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
          need_art_fallback = !fallback_cover_url.empty() &&
                              (!media_art_.has_value() ||
                               media_art_->track_id != target_id);
        }
      }
      if (need_art_fallback) {
        std::string fetch_url = fallback_cover_url;
        if (fetch_url.find('?') == std::string::npos) {
          fetch_url += "?param=128y128";
        }
        std::vector<std::uint8_t> raw;
        if (http_get_url_bytes(fetch_url, raw)) {
          TouchBarMediaArtMessage art{};
          art.track_id = target_id;
          if (compress_thumbnail_to_64px_jpeg(raw, 64, art)) {
            std::lock_guard lock(media_mutex_);
            if (media_state_.track_id == target_id &&
                (!media_art_.has_value() ||
                 media_art_->track_id != target_id)) {
              media_art_ = std::move(art);
              media_state_.media_flags |= deskmate::protocol::kTbMediaFlagHasArt;
              media_version_++;
            }
          }
        }
      }
    }
    CoUninitialize();
  }

  enum class LyricSource { Lrclib, NetEase, QQMusic, KuGou };

  struct ScoredLyricCandidate {
    LyricSource source{LyricSource::Lrclib};
    int score{-10000};
    std::string main_lrc;
    std::string trans_lrc;
    std::uint32_t dur_ms{0};
    std::string cover_url;
  };

  static std::string_view extract_balanced_slice(std::string_view json,
                                                 std::size_t open_pos,
                                                 char open_ch,
                                                 char close_ch) {
    if (open_pos >= json.size() || json[open_pos] != open_ch) {
      return {};
    }
    int depth = 0;
    bool in_str = false;
    for (std::size_t i = open_pos; i < json.size(); ++i) {
      const char c = json[i];
      if (in_str) {
        if (c == '\\') {
          ++i;
        } else if (c == '"') {
          in_str = false;
        }
        continue;
      }
      if (c == '"') {
        in_str = true;
      } else if (c == open_ch) {
        ++depth;
      } else if (c == close_ch) {
        --depth;
        if (depth == 0) {
          return json.substr(open_pos, i - open_pos + 1);
        }
      }
    }
    return {};
  }

  static std::vector<std::string_view> extract_array_objects(
      std::string_view arr_json, std::size_t max_items) {
    std::vector<std::string_view> out;
    if (arr_json.empty() || arr_json.front() != '[') {
      return out;
    }
    std::size_t pos = 1;
    while (pos < arr_json.size() && out.size() < max_items) {
      const std::size_t obj_start = arr_json.find('{', pos);
      if (obj_start == std::string_view::npos) {
        break;
      }
      const std::string_view obj =
          extract_balanced_slice(arr_json, obj_start, '{', '}');
      if (obj.empty()) {
        break;
      }
      out.push_back(obj);
      pos = obj_start + obj.size();
    }
    return out;
  }

  static std::string_view extract_key_container(std::string_view json,
                                                std::string_view key,
                                                char open_ch,
                                                char close_ch) {
    const std::string needle = "\"" + std::string(key) + "\"";
    std::size_t pos = json.find(needle);
    if (pos == std::string_view::npos) {
      return {};
    }
    pos += needle.size();
    while (pos < json.size() &&
           (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' ||
            json[pos] == '\n' || json[pos] == ':')) {
      ++pos;
    }
    if (pos >= json.size() || json[pos] != open_ch) {
      return {};
    }
    return extract_balanced_slice(json, pos, open_ch, close_ch);
  }

  static std::string extract_artists_from_array(std::string_view arr_json) {
    std::string joined;
    for (std::string_view obj : extract_array_objects(arr_json, 8)) {
      if (auto name = extract_json_string(obj, "name");
          name.has_value() && !name->empty()) {
        if (!joined.empty()) joined += " / ";
        joined += *name;
      }
    }
    return joined;
  }

  static std::vector<std::uint32_t> decode_utf8_codepoints(
      std::string_view s) {
    std::vector<std::uint32_t> cps;
    cps.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
      const auto b0 = static_cast<unsigned char>(s[i]);
      if (b0 < 0x80U) {
        cps.push_back(b0);
        ++i;
      } else if ((b0 & 0xE0U) == 0xC0U && i + 1 < s.size()) {
        const std::uint32_t cp =
            ((static_cast<std::uint32_t>(b0 & 0x1FU)) << 6U) |
            (static_cast<unsigned char>(s[i + 1]) & 0x3FU);
        cps.push_back(cp);
        i += 2;
      } else if ((b0 & 0xF0U) == 0xE0U && i + 2 < s.size()) {
        const std::uint32_t cp =
            ((static_cast<std::uint32_t>(b0 & 0x0FU)) << 12U) |
            ((static_cast<std::uint32_t>(static_cast<unsigned char>(s[i + 1]) &
                                         0x3FU))
             << 6U) |
            (static_cast<unsigned char>(s[i + 2]) & 0x3FU);
        cps.push_back(cp);
        i += 3;
      } else if ((b0 & 0xF8U) == 0xF0U && i + 3 < s.size()) {
        const std::uint32_t cp =
            ((static_cast<std::uint32_t>(b0 & 0x07U)) << 18U) |
            ((static_cast<std::uint32_t>(static_cast<unsigned char>(s[i + 1]) &
                                         0x3FU))
             << 12U) |
            ((static_cast<std::uint32_t>(static_cast<unsigned char>(s[i + 2]) &
                                         0x3FU))
             << 6U) |
            (static_cast<unsigned char>(s[i + 3]) & 0x3FU);
        cps.push_back(cp);
        i += 4;
      } else {
        ++i;
      }
    }
    return cps;
  }

  static std::vector<std::uint32_t> normalize_for_match_cps(
      const std::string& raw) {
    const std::string simp = to_lower_ascii(normalize_lyrics_script_utf8(raw));
    const auto raw_cps = decode_utf8_codepoints(simp);
    std::vector<std::uint32_t> out;
    out.reserve(raw_cps.size());
    for (std::uint32_t cp : raw_cps) {
      if ((cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9') ||
          (cp >= 0x4E00U && cp <= 0x9FFFU) ||
          (cp >= 0x3400U && cp <= 0x4DBFU) ||
          (cp >= 0x3040U && cp <= 0x30FFU) ||
          (cp >= 0xAC00U && cp <= 0xD7AFU) ||
          (cp >= 0x00C0U && cp <= 0x024FU)) {
        out.push_back(cp);
      }
    }
    return out;
  }

  static double string_similarity_utf8(const std::string& a_raw,
                                       const std::string& b_raw) {
    const auto a = normalize_for_match_cps(a_raw);
    const auto b = normalize_for_match_cps(b_raw);
    if (a.empty() || b.empty()) return 0.0;
    if (a == b) return 1.0;

    auto contains_seq = [](const std::vector<std::uint32_t>& hay,
                           const std::vector<std::uint32_t>& needle) {
      if (needle.empty() || needle.size() > hay.size()) return false;
      return std::search(hay.begin(), hay.end(), needle.begin(), needle.end()) !=
             hay.end();
    };
    if (contains_seq(a, b) || contains_seq(b, a)) {
      const double min_len = static_cast<double>(std::min(a.size(), b.size()));
      const double max_len = static_cast<double>(std::max(a.size(), b.size()));
      const double ratio = min_len / std::max(1.0, max_len);
      if (ratio < 0.35) {
        return std::min(0.35, ratio * 0.9);
      }
      return 0.55 + 0.40 * ratio;
    }

    if (a.size() < 2 || b.size() < 2) return 0.0;
    std::unordered_map<std::uint64_t, int> a_bigrams;
    for (std::size_t i = 0; i + 1 < a.size(); ++i) {
      const std::uint64_t key =
          (static_cast<std::uint64_t>(a[i]) << 32U) | a[i + 1];
      a_bigrams[key]++;
    }
    int inter = 0;
    for (std::size_t i = 0; i + 1 < b.size(); ++i) {
      const std::uint64_t key =
          (static_cast<std::uint64_t>(b[i]) << 32U) | b[i + 1];
      auto it = a_bigrams.find(key);
      if (it != a_bigrams.end() && it->second > 0) {
        ++inter;
        --(it->second);
      }
    }
    return (2.0 * static_cast<double>(inter)) /
           static_cast<double>((a.size() - 1) + (b.size() - 1));
  }

  static std::vector<std::string> split_artists_utf8(const std::string& artist) {
    std::string s = artist;
    auto replace_all = [&](std::string_view from, std::string_view to) {
      std::size_t pos = 0;
      while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
      }
    };
    replace_all(" feat. ", " / ");
    replace_all(" ft. ", " / ");
    replace_all(" FEAT. ", " / ");
    replace_all(" FT. ", " / ");
    replace_all("\xe3\x80\x81", "/"); // 、
    replace_all("\xc3\x97", "/");     // ×
    replace_all(",", "/");
    replace_all("&", "/");

    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= s.size()) {
      const std::size_t slash = s.find('/', start);
      const std::string piece = trim_utf8(
          slash == std::string::npos
              ? std::string_view(s).substr(start)
              : std::string_view(s).substr(start, slash - start));
      if (!piece.empty()) parts.push_back(piece);
      if (slash == std::string::npos) break;
      start = slash + 1;
    }
    return parts;
  }

  static std::uint32_t extract_version_mask(const std::string& raw_title) {
    const std::string norm =
        to_lower_ascii(normalize_lyrics_script_utf8(raw_title));
    auto has_any = [&](std::initializer_list<const char*> needles) {
      for (const char* n : needles) {
        if (norm.find(n) != std::string::npos) return true;
      }
      return false;
    };
    std::uint32_t mask = 0;
    if (has_any({"(live", "\xef\xbc\x88live", "[live", "- live", " live", "\xe7\x8e\xb0\xe5\x9c\xba"})) mask |= (1U << 0U);
    if (has_any({"remix", "\xe6\xb7\xb7\xe9\x9f\xb3"})) mask |= (1U << 1U);
    if (has_any({"dj\xe7\x89\x88", "(dj", "\xef\xbc\x88" "dj", " dj", "dj "})) mask |= (1U << 2U);
    if (has_any({"cover", "\xe7\xbf\xbb\xe5\x94\xb1"})) mask |= (1U << 3U);
    if (has_any({"acoustic", "\xe6\x9c\xa8\xe5\x90\x89\xe4\xbb\x96", "\xe4\xb8\x8d\xe6\x8f\x92\xe7\x94\xb5", "unplugged"})) mask |= (1U << 4U);
    if (has_any({"instrumental", "\xe4\xbc\xb4\xe5\xa5\x8f", "\xe7\xba\xaf\xe9\x9f\xb3\xe4\xb9\x90", "off vocal", "karaoke"})) mask |= (1U << 5U);
    if (has_any({"sped up", "speed up", "nightcore", "\xe5\x8a\xa0\xe9\x80\x9f\xe7\x89\x88"})) mask |= (1U << 6U);
    if (has_any({"slowed", "\xe9\x99\x8d\xe9\x80\x9f\xe7\x89\x88"})) mask |= (1U << 7U);
    if (has_any({"(demo", "\xef\xbc\x88" "demo", " demo", "- demo"})) mask |= (1U << 8U);
    if (has_any({"\xe7\xb2\xa4\xe8\xaf\xad", "(\xe7\xb2\xa4)", "\xef\xbc\x88\xe7\xb2\xa4\xef\xbc\x89", "cantonese"})) mask |= (1U << 9U);
    if (has_any({"\xe5\x9b\xbd\xe8\xaf\xad", "(\xe5\x9b\xbd)", "\xef\xbc\x88\xe5\x9b\xbd\xef\xbc\x89", "mandarin"})) mask |= (1U << 10U);
    return mask;
  }

  static int source_affinity_bonus(LyricSource src,
                                   const std::string& source_app,
                                   bool prefer_chinese) {
    if (source_app == "\xe7\xbd\x91\xe6\x98\x93\xe4\xba\x91\xe9\x9f\xb3\xe4\xb9\x90") {
      return src == LyricSource::NetEase ? 15 : 0;
    }
    if (source_app == "QQ\xe9\x9f\xb3\xe4\xb9\x90") {
      return src == LyricSource::QQMusic ? 15 : 0;
    }
    if (source_app == "\xe9\x85\xb7\xe7\x8b\x97\xe9\x9f\xb3\xe4\xb9\x90") {
      return src == LyricSource::KuGou ? 15 : 0;
    }
    if (source_app == "Apple Music" || source_app == "Spotify" ||
        source_app == "Chrome" || source_app == "Edge" ||
        source_app == "Firefox") {
      if (!prefer_chinese) return src == LyricSource::Lrclib ? 12 : 0;
      return src == LyricSource::Lrclib ? 4 : 5;
    }
    if (prefer_chinese) {
      return src == LyricSource::Lrclib ? 0 : 5;
    }
    return src == LyricSource::Lrclib ? 6 : 0;
  }

  LyricsResult fetch_lyrics_multi_source(std::uint32_t track_id,
                                         const std::string& title,
                                         const std::string& artist,
                                         const std::string& album,
                                         const std::string& source_app,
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
        lyrics_cache_dir() / (L"v4_" + std::to_wstring(track_id) + L".lrc");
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

    const std::string raw_title = trim_utf8(title);
    const std::string clean_title = sanitize_track_title(raw_title);
    const std::string main_artist = primary_artist(artist);
    const std::string clean_album = trim_utf8(album);
    const bool prefer_chinese =
        contains_cjk(raw_title) || contains_cjk(main_artist);
    const auto target_artists = split_artists_utf8(artist);
    const std::uint32_t target_tags = extract_version_mask(raw_title);

    auto score_candidate = [&](const std::string& cand_title,
                               const std::string& cand_artist,
                               const std::string& cand_album,
                               std::uint64_t cand_dur_ms,
                               LyricSource src) -> std::optional<int> {
      const std::string cand_clean = sanitize_track_title(cand_title);
      const double title_sim = std::max(
          string_similarity_utf8(cand_title, raw_title),
          string_similarity_utf8(cand_clean, clean_title));
      if (title_sim < 0.55) {
        return std::nullopt;
      }

      double artist_sim = 0.0;
      const auto cand_artists = split_artists_utf8(cand_artist);
      if (!target_artists.empty() && !cand_artists.empty()) {
        artist_sim = string_similarity_utf8(cand_artist, artist);
        for (const auto& ta : target_artists) {
          for (const auto& ca : cand_artists) {
            artist_sim = std::max(artist_sim, string_similarity_utf8(ca, ta));
          }
        }
        if (artist_sim < 0.45) {
          return std::nullopt;
        }
      }

      int dur_bonus = 0;
      if (duration_ms > 0 && cand_dur_ms > 0) {
        const double diff_s =
            std::abs(static_cast<double>(cand_dur_ms) -
                     static_cast<double>(duration_ms)) /
            1000.0;
        if (diff_s > 10.0) {
          return std::nullopt;
        } else if (diff_s <= 1.5) {
          dur_bonus = 45;
        } else if (diff_s <= 3.0) {
          dur_bonus = 30;
        } else if (diff_s <= 5.0) {
          dur_bonus = 10;
        } else if (diff_s <= 8.0) {
          dur_bonus = -10;
        } else {
          dur_bonus = -25;
        }
      }

      int score = static_cast<int>(std::lround(title_sim * 55.0));
      if (title_sim >= 0.98) score += 5;
      if (!target_artists.empty()) {
        score += static_cast<int>(std::lround(artist_sim * 45.0));
        if (artist_sim >= 0.98) score += 5;
      }
      score += dur_bonus;

      if (!clean_album.empty() && !cand_album.empty()) {
        const double album_sim = string_similarity_utf8(cand_album, clean_album);
        if (album_sim >= 0.95) score += 20;
        else if (album_sim >= 0.65) score += 10;
      }

      constexpr std::uint32_t kVariantBits = 0x1FFU; // bits 0..8
      const std::uint32_t cand_tags = extract_version_mask(cand_title);
      if (((cand_tags & kVariantBits) & ~target_tags) != 0U) score -= 35;
      if (((target_tags & kVariantBits) & ~cand_tags) != 0U) score -= 20;
      constexpr std::uint32_t kCantoneseBit = (1U << 9U);
      constexpr std::uint32_t kMandarinBit = (1U << 10U);
      if (((target_tags & kCantoneseBit) && (cand_tags & kMandarinBit)) ||
          ((target_tags & kMandarinBit) && (cand_tags & kCantoneseBit))) {
        score -= 35;
      }

      score += source_affinity_bonus(src, source_app, prefer_chinese);

      const int min_score = (duration_ms > 0) ? 78 : 68;
      if (score < min_score) {
        return std::nullopt;
      }
      return score;
    };

    auto query_lrclib = [&](const std::string& q_title,
                            const std::string& q_artist)
        -> std::optional<ScoredLyricCandidate> {
      const std::wstring headers =
          L"User-Agent: DeskMate/1.14 (https://github.com/SupremacySakura/desk-mate)\r\n";
      std::string q = "/api/get?track_name=" + url_encode(q_title);
      if (!q_artist.empty()) q += "&artist_name=" + url_encode(q_artist);
      if (!clean_album.empty()) q += "&album_name=" + url_encode(clean_album);
      if (duration_ms >= 1000U) {
        q += "&duration=" + std::to_string(duration_ms / 1000U);
      }
      const std::string body =
          http_get_utf8(L"lrclib.net", utf8_to_wide(q), headers);
      if (!body.empty()) {
        if (auto synced = extract_json_string(body, "syncedLyrics");
            synced.has_value() && parse_lrc(*synced).size() >= 2) {
          const std::string ct =
              extract_json_string(body, "trackName").value_or(q_title);
          const std::string ca =
              extract_json_string(body, "artistName").value_or(q_artist);
          const std::string cal =
              extract_json_string(body, "albumName").value_or(clean_album);
          const std::uint64_t dur_s =
              extract_json_uint(body, "duration").value_or(duration_ms / 1000U);
          if (auto sc = score_candidate(ct, ca, cal, dur_s * 1000ULL,
                                        LyricSource::Lrclib)) {
            return ScoredLyricCandidate{LyricSource::Lrclib, *sc + 10, *synced,
                                        {}, static_cast<std::uint32_t>(dur_s * 1000ULL), {}};
          }
        }
      }

      std::vector<std::string> search_paths;
      {
        std::string sq = "/api/search?track_name=" + url_encode(q_title);
        if (!q_artist.empty()) sq += "&artist_name=" + url_encode(q_artist);
        if (!clean_album.empty()) sq += "&album_name=" + url_encode(clean_album);
        search_paths.push_back(std::move(sq));
      }
      if (!clean_album.empty()) {
        std::string sq = "/api/search?track_name=" + url_encode(q_title);
        if (!q_artist.empty()) sq += "&artist_name=" + url_encode(q_artist);
        search_paths.push_back(std::move(sq));
      }
      if (!q_artist.empty()) {
        search_paths.push_back("/api/search?q=" +
                               url_encode(q_title + " " + q_artist));
      }

      std::optional<ScoredLyricCandidate> best;
      for (const auto& spath : search_paths) {
        const std::string sbody =
            http_get_utf8(L"lrclib.net", utf8_to_wide(spath), headers);
        for (std::string_view obj : extract_array_objects(sbody, 10)) {
          auto synced = extract_json_string(obj, "syncedLyrics");
          if (!synced.has_value() || synced->empty()) continue;
          const std::string ct =
              extract_json_string(obj, "trackName").value_or("");
          const std::string ca =
              extract_json_string(obj, "artistName").value_or("");
          const std::string cal =
              extract_json_string(obj, "albumName").value_or("");
          const std::uint64_t dur_s =
              extract_json_uint(obj, "duration").value_or(0);
          auto sc = score_candidate(ct, ca, cal, dur_s * 1000ULL,
                                    LyricSource::Lrclib);
          if (!sc.has_value()) continue;
          if (!best.has_value() || *sc > best->score) {
            if (parse_lrc(*synced).size() >= 2) {
              best = ScoredLyricCandidate{
                  LyricSource::Lrclib, *sc, *synced, {},
                  static_cast<std::uint32_t>(dur_s * 1000ULL), {}};
            }
          }
        }
        if (best.has_value()) break;
      }
      return best;
    };

    auto query_netease = [&](const std::string& q_title,
                             const std::string& q_artist)
        -> std::optional<ScoredLyricCandidate> {
      const std::string query_str =
          q_artist.empty() ? q_title : (q_title + " " + q_artist);
      const std::wstring headers =
          L"Referer: https://music.163.com/\r\nUser-Agent: Mozilla/5.0\r\n";
      std::string search_body = http_get_utf8(
          L"music.163.com",
          utf8_to_wide("/api/cloudsearch/pc?s=" + url_encode(query_str) +
                       "&type=1&limit=10"),
          headers);
      if (search_body.find("\"songs\"") == std::string::npos) {
        search_body = http_get_utf8(
            L"music.163.com",
            utf8_to_wide("/api/search/get?s=" + url_encode(query_str) +
                         "&type=1&limit=10"),
            headers);
      }
      const std::string_view songs_arr =
          extract_key_container(search_body, "songs", '[', ']');
      struct NetEaseCand {
        std::uint64_t id;
        int score;
        std::uint32_t dur_ms;
        std::string cover_url;
      };
      std::vector<NetEaseCand> cands;
      for (std::string_view song : extract_array_objects(songs_arr, 10)) {
        const auto song_id = extract_json_uint(song, "id");
        if (!song_id.has_value() || *song_id == 0) continue;
        const std::string ct = extract_json_string(song, "name").value_or("");
        auto dt_ms = extract_json_uint(song, "dt");
        if (!dt_ms.has_value()) dt_ms = extract_json_uint(song, "duration");
        std::string_view ar_arr = extract_key_container(song, "ar", '[', ']');
        if (ar_arr.empty()) ar_arr = extract_key_container(song, "artists", '[', ']');
        const std::string ca = extract_artists_from_array(ar_arr);
        std::string_view al_obj = extract_key_container(song, "al", '{', '}');
        if (al_obj.empty()) al_obj = extract_key_container(song, "album", '{', '}');
        const std::string cal =
            al_obj.empty() ? std::string{} : extract_json_string(al_obj, "name").value_or("");
        const std::string pic_url =
            al_obj.empty() ? std::string{} : extract_json_string(al_obj, "picUrl").value_or("");
        auto sc = score_candidate(ct, ca, cal, dt_ms.value_or(0),
                                  LyricSource::NetEase);
        if (!sc.has_value()) continue;
        cands.push_back(NetEaseCand{*song_id, *sc,
                                    static_cast<std::uint32_t>(dt_ms.value_or(0)),
                                    pic_url});
      }
      std::sort(cands.begin(), cands.end(),
                [](const NetEaseCand& a, const NetEaseCand& b) {
                  return a.score > b.score;
                });
      for (std::size_t i = 0; i < std::min<std::size_t>(3, cands.size()); ++i) {
        const std::string lyric_path =
            "/api/song/lyric?id=" + std::to_string(cands[i].id) + "&lv=1&tv=1";
        const std::string lyric_body =
            http_get_utf8(L"music.163.com", utf8_to_wide(lyric_path), headers);
        const std::size_t lrc_pos = lyric_body.find("\"lrc\"");
        if (lrc_pos != std::string::npos) {
          if (auto lrc = extract_json_string(lyric_body, "lyric", lrc_pos);
              lrc.has_value() && parse_lrc(*lrc).size() >= 2) {
            std::string tlrc;
            const std::size_t tlrc_pos = lyric_body.find("\"tlyric\"");
            if (tlrc_pos != std::string::npos) {
              tlrc = extract_json_string(lyric_body, "lyric", tlrc_pos).value_or("");
            }
            return ScoredLyricCandidate{LyricSource::NetEase, cands[i].score,
                                        *lrc, std::move(tlrc), cands[i].dur_ms,
                                        cands[i].cover_url};
          }
        }
      }
      return std::nullopt;
    };

    auto query_qq = [&](const std::string& q_title,
                        const std::string& q_artist)
        -> std::optional<ScoredLyricCandidate> {
      const std::string query_str =
          q_artist.empty() ? q_title : (q_title + " " + q_artist);
      const std::wstring headers =
          L"Referer: https://y.qq.com/\r\nUser-Agent: Mozilla/5.0\r\n";
      const std::string sbody = http_get_utf8(
          L"c.y.qq.com",
          utf8_to_wide("/soso/fcgi-bin/client_search_cp?w=" +
                       url_encode(query_str) + "&format=json&n=8"),
          headers);
      const std::string_view list_arr =
          extract_key_container(sbody, "list", '[', ']');
      struct QQCand {
        std::string mid;
        int score;
        std::uint32_t dur_ms;
        std::string cover_url;
      };
      std::vector<QQCand> cands;
      for (std::string_view item : extract_array_objects(list_arr, 8)) {
        const auto mid = extract_json_string(item, "songmid");
        if (!mid.has_value() || mid->empty()) continue;
        const std::string ct = extract_json_string(item, "songname").value_or("");
        const std::string_view singer_arr =
            extract_key_container(item, "singer", '[', ']');
        const std::string ca = extract_artists_from_array(singer_arr);
        const std::string cal = extract_json_string(item, "albumname").value_or("");
        const std::uint64_t interval_s =
            extract_json_uint(item, "interval").value_or(0);
        const std::string albummid =
            extract_json_string(item, "albummid").value_or("");
        const std::string cover =
            albummid.empty()
                ? std::string{}
                : ("https://y.gtimg.cn/music/photo_new/T002R150x150M000" +
                   albummid + ".jpg");
        auto sc = score_candidate(ct, ca, cal, interval_s * 1000ULL,
                                  LyricSource::QQMusic);
        if (!sc.has_value()) continue;
        cands.push_back(QQCand{*mid, *sc,
                               static_cast<std::uint32_t>(interval_s * 1000ULL),
                               cover});
      }
      std::sort(cands.begin(), cands.end(),
                [](const QQCand& a, const QQCand& b) {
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
            std::string tlrc;
            if (auto t = extract_json_string(lbody, "trans");
                t.has_value() && !t->empty()) {
              tlrc = unescape_html_entities(*t);
            }
            return ScoredLyricCandidate{LyricSource::QQMusic, cands[i].score,
                                        std::move(unescaped), std::move(tlrc),
                                        cands[i].dur_ms, cands[i].cover_url};
          }
        }
      }
      return std::nullopt;
    };

    auto query_kugou = [&](const std::string& q_title,
                           const std::string& q_artist)
        -> std::optional<ScoredLyricCandidate> {
      const std::string query_str =
          q_artist.empty() ? q_title : (q_title + " " + q_artist);
      std::string spath =
          "/search?ver=1&man=yes&client=pc&keyword=" + url_encode(query_str);
      if (duration_ms > 0) {
        spath += "&duration=" + std::to_string(duration_ms);
      }
      const std::string sbody =
          http_get_utf8(L"lyrics.kugou.com", utf8_to_wide(spath));
      const std::string_view cands_arr =
          extract_key_container(sbody, "candidates", '[', ']');
      struct KgCand {
        std::string id;
        std::string key;
        int score;
        std::uint32_t dur_ms;
      };
      std::vector<KgCand> cands;
      for (std::string_view item : extract_array_objects(cands_arr, 8)) {
        const auto kid = extract_json_string(item, "id");
        const auto akey = extract_json_string(item, "accesskey");
        if (!kid.has_value() || !akey.has_value() || kid->empty() ||
            akey->empty()) {
          continue;
        }
        const std::string ct = extract_json_string(item, "song").value_or("");
        const std::string ca = extract_json_string(item, "singer").value_or("");
        const std::uint64_t cdur = extract_json_uint(item, "duration").value_or(0);
        auto sc = score_candidate(ct, ca, "", cdur, LyricSource::KuGou);
        if (!sc.has_value()) continue;
        cands.push_back(KgCand{*kid, *akey, *sc, static_cast<std::uint32_t>(cdur)});
      }
      std::sort(cands.begin(), cands.end(),
                [](const KgCand& a, const KgCand& b) {
                  return a.score > b.score;
                });
      for (std::size_t i = 0; i < std::min<std::size_t>(2, cands.size()); ++i) {
        const std::string dpath =
            "/download?ver=1&client=pc&id=" + url_encode(cands[i].id) +
            "&accesskey=" + url_encode(cands[i].key) +
            "&fmt=lrc&charset=utf8";
        const std::string dbody =
            http_get_utf8(L"lyrics.kugou.com", utf8_to_wide(dpath));
        if (auto b64 = extract_json_string(dbody, "content");
            b64.has_value() && !b64->empty()) {
          std::string decoded = base64_decode_utf8(*b64);
          if (parse_lrc(decoded).size() >= 2) {
            return ScoredLyricCandidate{LyricSource::KuGou, cands[i].score,
                                        std::move(decoded), {}, cands[i].dur_ms,
                                        {}};
          }
        }
      }
      return std::nullopt;
    };

    auto run_parallel_stage = [&](const std::string& q_title,
                                  const std::string& q_artist)
        -> std::optional<ScoredLyricCandidate> {
      std::array<std::optional<ScoredLyricCandidate>, 4> slot;
      std::thread t0([&] { slot[0] = query_lrclib(q_title, q_artist); });
      std::thread t1([&] { slot[1] = query_netease(q_title, q_artist); });
      std::thread t2([&] { slot[2] = query_qq(q_title, q_artist); });
      std::thread t3([&] { slot[3] = query_kugou(q_title, q_artist); });
      t0.join();
      t1.join();
      t2.join();
      t3.join();

      std::optional<ScoredLyricCandidate> best;
      for (auto& cand : slot) {
        if (cand.has_value() &&
            (!best.has_value() || cand->score > best->score)) {
          best = std::move(cand);
        }
      }
      return best;
    };

    // Stage 1: preserve raw title version qualifiers + album for exact match.
    auto winner = run_parallel_stage(raw_title, main_artist);

    // Stage 2: fallback to sanitized title only if Stage 1 had no passing match.
    if (!winner.has_value() &&
        to_lower_ascii(clean_title) != to_lower_ascii(raw_title)) {
      winner = run_parallel_stage(clean_title, main_artist);
    }

    if (winner.has_value() && !winner->main_lrc.empty()) {
      res.lines = parse_lrc(winner->main_lrc);
      if (!winner->trans_lrc.empty()) {
        merge_translated_lrc(res.lines, winner->trans_lrc);
      }
      normalize_lines(res.lines);
      res.matched_duration_ms = winner->dur_ms;
      if (res.matched_duration_ms == 0U && !res.lines.empty()) {
        res.matched_duration_ms = res.lines.back().time_ms + 6000U;
      }
      if (!winner->cover_url.empty()) {
        res.cover_url = winner->cover_url;
      }
      if (res.lines.size() >= 2) {
        std::ofstream out(cache_file, std::ios::binary | std::ios::trunc);
        if (out.is_open()) {
          out << winner->main_lrc;
          if (!winner->trans_lrc.empty()) {
            out << "\n===TLRC===\n" << winner->trans_lrc;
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

  void brightness_worker_loop() {
    (void)CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    WindowsBrightnessBackend backend;
    std::uint64_t next_poll_us = 0;

    while (!stop_flag_.load(std::memory_order_acquire)) {
      std::optional<std::uint8_t> target_pct;
      {
        std::unique_lock lock(brightness_mutex_);
        if (!has_pending_brightness_) {
          const auto wait_ms = any_subscribed_.load(std::memory_order_acquire)
                                   ? std::chrono::milliseconds(500)
                                   : std::chrono::milliseconds(1000);
          brightness_cv_.wait_for(lock, wait_ms, [this] {
            return stop_flag_.load(std::memory_order_acquire) ||
                   has_pending_brightness_;
          });
        }
        if (stop_flag_.load(std::memory_order_acquire)) {
          break;
        }
        if (has_pending_brightness_) {
          target_pct = pending_brightness_pct_;
          has_pending_brightness_ = false;
        }
      }

      if (target_pct.has_value()) {
        if (backend.set(*target_pct)) {
          cached_brightness_pct_.store(*target_pct, std::memory_order_release);
          cached_brightness_valid_.store(true, std::memory_order_release);
        }
        next_poll_us = steady_now_us() + 2'000'000ULL;
        continue;
      }

      if (!any_subscribed_.load(std::memory_order_acquire)) {
        continue;
      }
      const std::uint64_t now_us = steady_now_us();
      if (now_us >= next_poll_us &&
          now_us >= brightness_holdoff_until_us_.load(std::memory_order_acquire)) {
        std::uint8_t pct = 0;
        if (backend.read(pct)) {
          cached_brightness_pct_.store(pct, std::memory_order_release);
          cached_brightness_valid_.store(true, std::memory_order_release);
        }
        next_poll_us = steady_now_us() + 3'000'000ULL;
      }
    }

    backend.shutdown();
    CoUninitialize();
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

    // Display brightness (cached asynchronously by brightness_worker_loop)
    if (cached_brightness_valid_.load(std::memory_order_acquire)) {
      msg.brightness_pct = cached_brightness_pct_.load(std::memory_order_acquire);
      msg.state_flags |= deskmate::protocol::kTbSysFlagBrightnessValid;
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
      case TouchBarActionKind::SetBrightnessAbsolute: {
        const auto pct = static_cast<std::uint8_t>(
            std::clamp<std::int32_t>(act.param_i32, 0, 100));
        {
          std::lock_guard lock(brightness_mutex_);
          pending_brightness_pct_ = pct;
          has_pending_brightness_ = true;
        }
        if (cached_brightness_valid_.load(std::memory_order_acquire)) {
          cached_brightness_pct_.store(pct, std::memory_order_release);
        }
        brightness_holdoff_until_us_.store(steady_now_us() + 1'500'000ULL,
                                           std::memory_order_release);
        brightness_cv_.notify_one();
        break;
      }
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
  std::thread brightness_thread_;

  std::mutex brightness_mutex_;
  std::condition_variable brightness_cv_;
  bool has_pending_brightness_{false};
  std::uint8_t pending_brightness_pct_{0};
  std::atomic<bool> cached_brightness_valid_{false};
  std::atomic<std::uint8_t> cached_brightness_pct_{0xFF};
  std::atomic<std::uint64_t> brightness_holdoff_until_us_{0};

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
  std::string pending_lyrics_album_;
  std::string pending_lyrics_source_app_;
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
                ? (cur_pos_ms + 220U)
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
      std::uint32_t spec_track_id = 0;
      bool spec_playing = false;
      {
        std::lock_guard lock(impl_->media_mutex_);
        spec_track_id = impl_->media_state_.track_id;
        spec_playing =
            (impl_->media_state_.playback_state == TouchBarPlaybackState::Playing);
      }
      if (auto spec = impl_->spectrum_.compute_frame(
              sub_copy.config.spectrum_bands, spec_track_id, spec_playing)) {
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
