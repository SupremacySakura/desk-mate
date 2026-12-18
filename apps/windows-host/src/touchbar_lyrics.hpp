#pragma once

#include "deskmate/protocol.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace deskmate::windows::touchbar_detail {

struct LyricLine {
  std::uint32_t time_ms{};
  std::string text;
  std::string sub_text;
};

std::uint32_t fnv1a_32(std::string_view text);
std::string to_lower_ascii(std::string_view input);
std::string trim_utf8(std::string_view input);
deskmate::protocol::TouchBarAppCategory classify_app_exe(
    std::string_view exe_name);
std::string friendly_media_source_name(std::string_view raw_app_id);

std::vector<LyricLine> parse_lrc(std::string_view raw_lrc);
std::string sanitize_track_title(std::string_view raw_title);
std::string primary_artist(std::string_view artist);
bool contains_cjk(std::string_view text);
std::string unescape_html_entities(std::string text);
std::string base64_decode_utf8(std::string_view input);
void merge_translated_lrc(std::vector<LyricLine>& main_lines,
                          std::string_view tlrc);
std::optional<std::string> extract_json_string(std::string_view json,
                                               std::string_view key,
                                               std::size_t search_from = 0);
std::optional<std::uint64_t> extract_json_uint(std::string_view json,
                                               std::string_view key,
                                               std::size_t search_from = 0);
std::string url_encode(std::string_view text);

}  // namespace deskmate::windows::touchbar_detail
