#include "deskmate/platform/update_manifest.hpp"

#include "deskmate/platform/update_crypto.hpp"
#include "update_json.hpp"
#include "update_string_utils.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

namespace deskmate::platform {
namespace {

std::string to_lower_ascii(std::string_view sv) {
  std::string out(sv);
  for (char& ch : out) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return out;
}

bool has_control_or_whitespace(std::string_view sv) {
  for (unsigned char ch : sv) {
    if (ch < 0x20u || ch == 0x7Fu || std::isspace(ch) != 0) {
      return true;
    }
  }
  return false;
}

bool is_valid_https_url(std::string_view sv) {
  return sv.rfind("https://", 0) == 0 && !has_control_or_whitespace(sv);
}

bool is_allowed_release_url(std::string_view sv) {
  return sv.rfind(kAllowedReleasesUrlPrefix, 0) == 0 &&
         !has_control_or_whitespace(sv);
}

}  // namespace

std::string canonical_update_message(std::string_view version,
                                     std::string_view platform,
                                     std::string_view sha256_hex,
                                     std::uint64_t size) {
  return "deskmate-update-v1\n" + std::string(version) + "\n" +
         std::string(platform) + "\n" + to_lower_ascii(sha256_hex) + "\n" +
         std::to_string(size);
}

bool parse_update_manifest(std::string_view json, std::string_view platform_key,
                           UpdateManifest& out, std::string& error) {
  out = UpdateManifest{};
  error.clear();

  detail::JsonVal root;
  detail::MiniJsonParser parser(json);
  if (!parser.parse(root) || root.type != detail::JsonVal::Type::Object) {
    error = "更新清单 JSON 格式无效";
    return false;
  }

  const auto* schema_val = root.find("schema");
  if (schema_val == nullptr ||
      schema_val->type != detail::JsonVal::Type::Number ||
      !schema_val->valid_uint || schema_val->uint_val != 1ULL) {
    error = "不支持的更新清单版本";
    return false;
  }
  out.schema = 1;

  const auto* ver_val = root.find("version");
  SemVer sv{};
  if (ver_val == nullptr ||
      ver_val->type != detail::JsonVal::Type::String ||
      !parse_semver(ver_val->str_val, sv)) {
    error = "更新清单缺少有效版本号";
    return false;
  }
  out.version = ver_val->str_val;

  if (const auto* tag_val = root.find("tag");
      tag_val != nullptr && tag_val->type == detail::JsonVal::Type::String) {
    out.tag = tag_val->str_val;
  } else {
    out.tag = "v" + out.version;
  }
  if (const auto* pub_val = root.find("published_at");
      pub_val != nullptr && pub_val->type == detail::JsonVal::Type::String) {
    out.published_at = pub_val->str_val;
  }
  if (const auto* rel_val = root.find("release_url");
      rel_val != nullptr && rel_val->type == detail::JsonVal::Type::String &&
      is_allowed_release_url(rel_val->str_val)) {
    out.release_url = rel_val->str_val;
  } else {
    out.release_url = kDefaultReleasesUrl;
  }
  if (const auto* notes_val = root.find("notes");
      notes_val != nullptr && notes_val->type == detail::JsonVal::Type::String) {
    out.notes = notes_val->str_val;
  }

  const auto* artifacts_val = root.find("artifacts");
  if (artifacts_val == nullptr ||
      artifacts_val->type != detail::JsonVal::Type::Object) {
    error = "更新清单缺少 artifacts 字段";
    return false;
  }

  const auto* item = artifacts_val->find(platform_key);
  if (item == nullptr) {
    return true;  // Valid manifest, no package published for this platform yet.
  }
  if (item->type != detail::JsonVal::Type::Object) {
    error = "平台安装包描述格式无效";
    return false;
  }

  const auto* url_v = item->find("url");
  const auto* sha_v = item->find("sha256");
  const auto* size_v = item->find("size");
  const auto* sig_v = item->find("signature");
  if (url_v == nullptr || url_v->type != detail::JsonVal::Type::String ||
      !is_valid_https_url(url_v->str_val)) {
    error = "安装包下载地址必须为 HTTPS";
    return false;
  }

  std::vector<std::uint8_t> tmp;
  if (sha_v == nullptr || sha_v->type != detail::JsonVal::Type::String ||
      sha_v->str_val.size() != 64 || !hex_decode(sha_v->str_val, tmp) ||
      tmp.size() != 32) {
    error = "安装包 SHA-256 格式无效";
    return false;
  }
  if (size_v == nullptr || size_v->type != detail::JsonVal::Type::Number ||
      !size_v->valid_uint || size_v->uint_val == 0 ||
      size_v->uint_val > kMaxUpdateArtifactBytes) {
    error = "安装包文件大小超出允许范围";
    return false;
  }
  if (sig_v == nullptr || sig_v->type != detail::JsonVal::Type::String ||
      sig_v->str_val.size() != 128 || !hex_decode(sig_v->str_val, tmp) ||
      tmp.size() != 64) {
    error = "安装包数字签名格式无效";
    return false;
  }

  UpdateArtifact art;
  art.url = url_v->str_val;
  art.sha256 = to_lower_ascii(sha_v->str_val);
  art.size = size_v->uint_val;
  art.signature = to_lower_ascii(sig_v->str_val);
  out.artifact = std::move(art);
  return true;
}

bool verify_artifact_signature(std::string_view version,
                               std::string_view platform,
                               const UpdateArtifact& artifact,
                               std::string_view pubkey_hex) {
  std::vector<std::uint8_t> pk_bytes;
  std::vector<std::uint8_t> sig_bytes;
  if (!hex_decode(pubkey_hex, pk_bytes) || pk_bytes.size() != 32) {
    return false;
  }
  if (!hex_decode(artifact.signature, sig_bytes) || sig_bytes.size() != 64) {
    return false;
  }
  std::array<std::uint8_t, 32> pk{};
  std::array<std::uint8_t, 64> sig{};
  std::copy_n(pk_bytes.begin(), 32, pk.begin());
  std::copy_n(sig_bytes.begin(), 64, sig.begin());

  const std::string msg = canonical_update_message(
      version, platform, artifact.sha256, artifact.size);
  return ed25519_verify(
      pk,
      std::span<const std::uint8_t>(
          reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size()),
      sig);
}

std::string apply_mirror_prefix(std::string_view url,
                                std::string_view mirror_prefix) {
  std::string prefix = detail::trim_sv(mirror_prefix);
  if (prefix.empty()) {
    return std::string(url);
  }
  if (!is_valid_https_url(prefix)) {
    return std::string(url);
  }
  if (prefix.back() != '/') {
    prefix.push_back('/');
  }
  if (url.rfind(prefix, 0) == 0) {
    return std::string(url);
  }
  if (url.rfind("https://github.com/", 0) != 0 &&
      url.rfind("https://objects.githubusercontent.com/", 0) != 0 &&
      url.rfind("https://release-assets.githubusercontent.com/", 0) != 0) {
    return std::string(url);
  }
  return prefix + std::string(url);
}

}  // namespace deskmate::platform
