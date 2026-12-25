#include "touchbar_lyrics.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <limits>

namespace deskmate::windows::touchbar_detail {

using deskmate::protocol::TouchBarAppCategory;

std::uint32_t fnv1a_32(std::string_view text) {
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

TouchBarAppCategory classify_app_exe(std::string_view exe_name) {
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

std::string friendly_media_source_name(std::string_view raw_app_id) {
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
        errno = 0;
        const long long parsed = std::strtoll(off_str.c_str(), &endp, 10);
        if (endp != off_str.c_str()) {
          if (errno == ERANGE) {
            offset_ms = (off_str.find('-') != std::string::npos)
                            ? -3'600'000LL
                            : 3'600'000LL;
          } else {
            offset_ms = std::clamp<std::int64_t>(parsed, -3'600'000LL, 3'600'000LL);
          }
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
        const std::string m_str(tag.substr(0, colon));
        const std::string s_str(tag.substr(colon + 1));
        char* m_end = nullptr;
        char* s_end = nullptr;
        errno = 0;
        const long parsed_mm = std::strtol(m_str.c_str(), &m_end, 10);
        const int m_errno = errno;
        errno = 0;
        const double ss = std::strtod(s_str.c_str(), &s_end);
        const int s_errno = errno;
        if (m_end != m_str.c_str() && *m_end == '\0' && m_errno != ERANGE &&
            s_end != s_str.c_str() && *s_end == '\0' && s_errno != ERANGE &&
            parsed_mm >= 0 && parsed_mm <= 9999 && std::isfinite(ss) &&
            ss >= 0.0 && ss < 600.0) {
          const std::int64_t raw_ms =
              std::llround(static_cast<double>(parsed_mm) * 60000.0 + ss * 1000.0);
          const std::int64_t adj_ms = std::clamp<std::int64_t>(
              raw_ms - offset_ms, 0,
              static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max()));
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

std::string sanitize_track_title(std::string_view raw_title) {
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

std::string primary_artist(std::string_view artist) {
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

bool contains_cjk(std::string_view text) {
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

std::string unescape_html_entities(std::string text) {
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

std::string base64_decode_utf8(std::string_view input) {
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

void merge_translated_lrc(std::vector<LyricLine>& main_lines,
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

std::optional<std::string> extract_json_string(std::string_view json,
                                               std::string_view key,
                                               std::size_t search_from) {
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

std::optional<std::uint64_t> extract_json_uint(std::string_view json,
                                               std::string_view key,
                                               std::size_t search_from) {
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

std::string url_encode(std::string_view text) {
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

}  // namespace deskmate::windows::touchbar_detail
