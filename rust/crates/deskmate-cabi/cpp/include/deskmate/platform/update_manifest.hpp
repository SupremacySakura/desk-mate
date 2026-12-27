#pragma once

#include "deskmate/detail/cabi_helpers.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace deskmate::platform {

inline constexpr const char* kDefaultUpdateManifestUrl =
    "https://github.com/SupremacySakura/desk-mate/releases/latest/download/"
    "update-manifest.json";

inline constexpr const char* kDefaultReleasesUrl =
    "https://github.com/SupremacySakura/desk-mate/releases/latest";

inline constexpr const char* kAllowedReleasesUrlPrefix =
    "https://github.com/SupremacySakura/desk-mate/releases/";

inline constexpr const char* kUpdatePublicKeyHex =
    "4a4128a91fed00f0bb0f5f157e56f8fae6749b4575dff2d21bdc8546e0d98391";

inline constexpr std::uint64_t kMaxUpdateArtifactBytes = 256ULL * 1024ULL * 1024ULL;

struct SemVer {
  int major{0};
  int minor{0};
  int patch{0};
  std::string prerelease;
};

[[nodiscard]] inline bool parse_semver(std::string_view text, SemVer& out) {
  auto cb = [](void* ctx, const DmSemVer* sv) {
    auto* d = static_cast<SemVer*>(ctx);
    d->major = sv->major;
    d->minor = sv->minor;
    d->patch = sv->patch;
    d->prerelease = cabi_detail::to_string(sv->prerelease);
  };
  return dm_platform_parse_semver(cabi_detail::to_slice(text), &out, cb);
}

[[nodiscard]] inline int compare_semver(const SemVer& a,
                                        const SemVer& b) noexcept {
  const DmSemVer ca{a.major, a.minor, a.patch,
                    cabi_detail::to_slice(a.prerelease)};
  const DmSemVer cb{b.major, b.minor, b.patch,
                    cabi_detail::to_slice(b.prerelease)};
  return dm_platform_compare_semver_struct(&ca, &cb);
}

[[nodiscard]] inline bool is_newer_version(std::string_view candidate,
                                           std::string_view current) {
  return dm_platform_is_newer_version(cabi_detail::to_slice(candidate),
                                      cabi_detail::to_slice(current));
}

struct UpdateArtifact {
  std::string url;
  std::string sha256;
  std::uint64_t size{0};
  std::string signature;
};

struct UpdateManifest {
  int schema{0};
  std::string version;
  std::string tag;
  std::string published_at;
  std::string release_url;
  std::string notes;
  std::optional<UpdateArtifact> artifact;
};

[[nodiscard]] inline std::string canonical_update_message(
    std::string_view version, std::string_view platform,
    std::string_view sha256_hex, std::uint64_t size) {
  cabi_detail::OwnedBytesGuard out;
  (void)dm_platform_canonical_update_message(
      cabi_detail::to_slice(version), cabi_detail::to_slice(platform),
      cabi_detail::to_slice(sha256_hex), size, &out.buf);
  return out.to_string();
}

[[nodiscard]] inline bool parse_update_manifest(std::string_view json,
                                                std::string_view platform_key,
                                                UpdateManifest& out,
                                                std::string& error) {
  cabi_detail::OwnedBytesGuard err;
  auto cb = [](void* ctx, const DmUpdateManifest* m) {
    auto* d = static_cast<UpdateManifest*>(ctx);
    d->schema = m->schema;
    d->version = cabi_detail::to_string(m->version);
    d->tag = cabi_detail::to_string(m->tag);
    d->published_at = cabi_detail::to_string(m->published_at);
    d->release_url = cabi_detail::to_string(m->release_url);
    d->notes = cabi_detail::to_string(m->notes);
    if (m->has_artifact) {
      d->artifact = UpdateArtifact{cabi_detail::to_string(m->artifact.url),
                                   cabi_detail::to_string(m->artifact.sha256),
                                   m->artifact.size,
                                   cabi_detail::to_string(m->artifact.signature)};
    } else {
      d->artifact.reset();
    }
  };
  const bool ok = dm_platform_parse_update_manifest(
      cabi_detail::to_slice(json), cabi_detail::to_slice(platform_key),
      &err.buf, &out, cb);
  if (!ok) {
    error = err.to_string();
  }
  return ok;
}

[[nodiscard]] inline bool verify_artifact_signature(
    std::string_view version, std::string_view platform,
    const UpdateArtifact& artifact,
    std::string_view pubkey_hex = kUpdatePublicKeyHex) {
  const DmUpdateArtifact ca{cabi_detail::to_slice(artifact.url),
                            cabi_detail::to_slice(artifact.sha256),
                            artifact.size,
                            cabi_detail::to_slice(artifact.signature)};
  return dm_platform_verify_artifact_signature(
      cabi_detail::to_slice(version), cabi_detail::to_slice(platform), &ca,
      cabi_detail::to_slice(pubkey_hex));
}

[[nodiscard]] inline std::string apply_mirror_prefix(
    std::string_view url, std::string_view mirror_prefix) {
  cabi_detail::OwnedBytesGuard out;
  (void)dm_platform_apply_mirror_prefix(cabi_detail::to_slice(url),
                                        cabi_detail::to_slice(mirror_prefix),
                                        &out.buf);
  return out.to_string();
}

}  // namespace deskmate::platform
