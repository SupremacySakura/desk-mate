#!/usr/bin/env bash
# Uploads the macOS DMG / updater ZIP built by CI to the matching GitHub
# Release, creating the release from CHANGELOG.md when it does not exist yet.
#
# Usage: RELEASE_TAG=v1.5.0 RELEASE_VERSION=1.5.0 ARCH=arm64 \
#        BUILD_DIR=apps/macos-host/build bash scripts/ci-release-macos-assets.sh
set -euo pipefail

RELEASE_TAG="${RELEASE_TAG:?RELEASE_TAG is required}"
RELEASE_VERSION="${RELEASE_VERSION:?RELEASE_VERSION is required}"
ARCH="${ARCH:-$(uname -m)}"
BUILD_DIR="${BUILD_DIR:-apps/macos-host/build}"

DMG_FILE="DeskMate-v${RELEASE_VERSION}-macos-${ARCH}.dmg"
ZIP_FILE="DeskMate-v${RELEASE_VERSION}-macos-${ARCH}.zip"
DMG_PATH="${BUILD_DIR}/${DMG_FILE}"
ZIP_PATH="${BUILD_DIR}/${ZIP_FILE}"

ASSETS=(
  "$DMG_PATH"
  "${DMG_PATH}.sha256"
  "$ZIP_PATH"
  "${ZIP_PATH}.sha256"
)

for artifact in "${ASSETS[@]}"; do
  if [[ ! -f "$artifact" ]]; then
    echo "missing build artifact: $artifact" >&2
    exit 1
  fi
done

CLEANUP_PATHS=()
cleanup_all() {
  local p
  for p in "${CLEANUP_PATHS[@]}"; do
    if [[ -n "$p" ]]; then
      rm -rf "$p"
    fi
  done
}
trap cleanup_all EXIT

sha256_of_file() {
  local file="$1"
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$file" | awk '{print tolower($1)}'
  else
    shasum -a 256 "$file" | awk '{print tolower($1)}'
  fi
}

file_size_of_file() {
  local file="$1"
  wc -c < "$file" | tr -d '[:space:]'
}

read_sha256_sidecar() {
  local sha_file="$1"
  awk 'NR==1 {sub(/\r$/, "", $1); print tolower($1)}' "$sha_file"
}

upload_to_existing_release() {
  # Treat each (artifact, artifact.sha256) as an atomic pair so partial uploads
  # self-heal without publishing a freshly built sidecar for an older remote binary.
  local existing_assets
  existing_assets="$(gh release view "$RELEASE_TAG" --json assets --jq '.assets[].name' | tr -d '\r')"

  local tmp_dir
  tmp_dir="$(mktemp -d)"
  CLEANUP_PATHS+=("$tmp_dir")

  local has_manifest=0
  local manifest_downloaded=0
  if printf '%s\n' "$existing_assets" | grep -Fxq "update-manifest.json"; then
    has_manifest=1
  fi

  verify_artifact_against_manifest() {
    local bin_name="$1"
    local actual_sha="$2"
    local actual_size="$3"
    local source_label="$4"
    if [[ "$has_manifest" -eq 0 ]]; then
      return 0
    fi
    if [[ "$manifest_downloaded" -eq 0 ]]; then
      gh release download "$RELEASE_TAG" -p "update-manifest.json" -D "$tmp_dir"
      if [[ ! -f "${tmp_dir}/update-manifest.json" ]]; then
        echo "ERROR: failed to download update-manifest.json from $RELEASE_TAG" >&2
        exit 1
      fi
      manifest_downloaded=1
    fi
    python3 - "${tmp_dir}/update-manifest.json" "$bin_name" "$actual_sha" "$actual_size" "$source_label" <<'PYMANIFEST'
import json
import pathlib
import sys

manifest_path, bin_name, actual_sha, actual_size_raw, source_label = (
    sys.argv[1],
    sys.argv[2],
    sys.argv[3].lower(),
    sys.argv[4],
    sys.argv[5],
)
try:
    actual_size = int(actual_size_raw)
except ValueError:
    print(
        f"ERROR: invalid byte size for {source_label} {bin_name}: '{actual_size_raw}'",
        file=sys.stderr,
    )
    sys.exit(1)

data = json.loads(pathlib.Path(manifest_path).read_text(encoding="utf-8"))
artifacts = data.get("artifacts")
if not isinstance(artifacts, dict):
    print("ERROR: update-manifest.json missing object field 'artifacts'", file=sys.stderr)
    sys.exit(1)
matched = 0
for platform, entry in artifacts.items():
    if not isinstance(entry, dict):
        continue
    url = str(entry.get("url", "")).split("?", 1)[0].split("#", 1)[0]
    if url == bin_name or url.endswith("/" + bin_name):
        matched += 1
        expected_sha = str(entry.get("sha256", "")).lower()
        if expected_sha != actual_sha:
            print(
                f"ERROR: {source_label} {bin_name} sha256 ({actual_sha}) disagrees with "
                f"update-manifest.json[{platform}] ({expected_sha})",
                file=sys.stderr,
            )
            sys.exit(1)
        if "size" in entry and entry["size"] is not None:
            expected_size = entry["size"]
            if isinstance(expected_size, bool) or not isinstance(expected_size, int):
                print(
                    f"ERROR: update-manifest.json[{platform}] has non-integer size ({expected_size!r})",
                    file=sys.stderr,
                )
                sys.exit(1)
            if expected_size != actual_size:
                print(
                    f"ERROR: {source_label} {bin_name} size ({actual_size}) disagrees with "
                    f"update-manifest.json[{platform}] ({expected_size})",
                    file=sys.stderr,
                )
                sys.exit(1)
if matched == 0:
    print(f"Note: update-manifest.json has no entry for {bin_name}; skipping manifest check.")
PYMANIFEST
  }

  local missing=()
  local PAIRS=(
    "$DMG_PATH"
    "$ZIP_PATH"
  )
  local bin_path sha_path bin_name sha_name has_bin has_sha remote_sha remote_size local_sha local_size sidecar_sha
  for bin_path in "${PAIRS[@]}"; do
    sha_path="${bin_path}.sha256"
    bin_name="$(basename "$bin_path")"
    sha_name="$(basename "$sha_path")"
    has_bin=0
    has_sha=0
    if printf '%s\n' "$existing_assets" | grep -Fxq "$bin_name"; then
      has_bin=1
    fi
    if printf '%s\n' "$existing_assets" | grep -Fxq "$sha_name"; then
      has_sha=1
    fi

    if [[ "$has_bin" -eq 1 && "$has_sha" -eq 1 ]]; then
      echo "Release $RELEASE_TAG already contains $bin_name and $sha_name; skipping pair."
    elif [[ "$has_bin" -eq 0 && "$has_sha" -eq 0 ]]; then
      local_sha="$(sha256_of_file "$bin_path")"
      if [[ ! "$local_sha" =~ ^[0-9a-f]{64}$ ]]; then
        echo "ERROR: invalid SHA-256 computed for local $bin_name: '$local_sha'" >&2
        exit 1
      fi
      local_size="$(file_size_of_file "$bin_path")"
      if [[ ! "$local_size" =~ ^[0-9]+$ ]]; then
        echo "ERROR: invalid byte size computed for local $bin_name: '$local_size'" >&2
        exit 1
      fi
      sidecar_sha="$(read_sha256_sidecar "$sha_path")"
      if [[ ! "$sidecar_sha" =~ ^[0-9a-f]{64}$ ]]; then
        echo "ERROR: invalid SHA-256 in local sidecar $sha_name: '$sidecar_sha'" >&2
        exit 1
      fi
      if [[ "$sidecar_sha" != "$local_sha" ]]; then
        echo "ERROR: local sidecar $sha_name ($sidecar_sha) does not match local $bin_name ($local_sha)" >&2
        exit 1
      fi
      verify_artifact_against_manifest "$bin_name" "$local_sha" "$local_size" "local"
      missing+=("$bin_path" "$sha_path")
    elif [[ "$has_bin" -eq 1 && "$has_sha" -eq 0 ]]; then
      echo "Release $RELEASE_TAG already contains $bin_name but is missing $sha_name; downloading remote binary to compute matching checksum."
      gh release download "$RELEASE_TAG" -p "$bin_name" -D "$tmp_dir"
      if [[ ! -f "${tmp_dir}/${bin_name}" ]]; then
        echo "ERROR: failed to download remote $bin_name from $RELEASE_TAG" >&2
        exit 1
      fi
      remote_sha="$(sha256_of_file "${tmp_dir}/${bin_name}")"
      if [[ ! "$remote_sha" =~ ^[0-9a-f]{64}$ ]]; then
        echo "ERROR: invalid SHA-256 computed for remote $bin_name: '$remote_sha'" >&2
        exit 1
      fi
      remote_size="$(file_size_of_file "${tmp_dir}/${bin_name}")"
      if [[ ! "$remote_size" =~ ^[0-9]+$ ]]; then
        echo "ERROR: invalid byte size computed for remote $bin_name: '$remote_size'" >&2
        exit 1
      fi
      verify_artifact_against_manifest "$bin_name" "$remote_sha" "$remote_size" "remote"
      printf '%s  %s\n' "$remote_sha" "$bin_name" > "${tmp_dir}/${sha_name}"
      missing+=("${tmp_dir}/${sha_name}")
    else
      echo "ERROR: Release $RELEASE_TAG already contains $sha_name but is missing $bin_name. Refusing to upload a newly built binary that could disagree with the published checksum." >&2
      exit 1
    fi
  done
  if [[ "${#missing[@]}" -eq 0 ]]; then
    echo "Release $RELEASE_TAG already contains all macOS ${ARCH} assets; nothing to upload."
    return 0
  fi
  echo "Uploading missing macOS ${ARCH} assets to $RELEASE_TAG: ${missing[*]}"
  gh release upload "$RELEASE_TAG" "${missing[@]}"
}

if gh release view "$RELEASE_TAG" >/dev/null 2>&1; then
  upload_to_existing_release
  exit 0
fi

NOTES_FILE="$(mktemp)"
CLEANUP_PATHS+=("$NOTES_FILE")

python3 - "$RELEASE_TAG" "$RELEASE_VERSION" "$NOTES_FILE" <<'PYEOF'
import os
import pathlib
import re
import sys

tag, version, out_path = sys.argv[1], sys.argv[2], sys.argv[3]
changelog = pathlib.Path("CHANGELOG.md")
if not changelog.exists():
    sys.exit(0)

text = changelog.read_text(encoding="utf-8")
pattern = re.compile(
    rf"^## \[(?:{re.escape(tag)}|{re.escape(version)})\](?:\s|$).*?(?=\n## \[|\Z)",
    re.M | re.S,
)
match = pattern.search(text)
if not match:
    sys.exit(0)

body = match.group(0).strip()
repo = os.environ.get("GITHUB_REPOSITORY", "")
readme_url = (
    f"https://github.com/{repo}/blob/{tag}/README.md"
    if repo
    else "README.md"
)
body += (
    "\n\n---\n"
    f"> 安装步骤、驱动配置与常见问题请查阅 [README.md]({readme_url})。\n"
)
pathlib.Path(out_path).write_text(body, encoding="utf-8")
PYEOF

create_status=0
if [[ -s "$NOTES_FILE" ]]; then
  gh release create "$RELEASE_TAG" \
    "$DMG_PATH" "${DMG_PATH}.sha256" \
    "$ZIP_PATH" "${ZIP_PATH}.sha256" \
    --title "DeskMate ${RELEASE_TAG}" --notes-file "$NOTES_FILE" || create_status=$?
else
  gh release create "$RELEASE_TAG" \
    "$DMG_PATH" "${DMG_PATH}.sha256" \
    "$ZIP_PATH" "${ZIP_PATH}.sha256" \
    --title "DeskMate ${RELEASE_TAG}" --generate-notes || create_status=$?
fi

# When arm64 and x86_64 matrix jobs finish concurrently on a new tag, the
# second `gh release create` can race with the first; fall back to uploading
# into the release that just appeared.
if [[ "$create_status" -ne 0 ]]; then
  for _ in 1 2 3; do
    if gh release view "$RELEASE_TAG" >/dev/null 2>&1; then
      upload_to_existing_release
      exit 0
    fi
    sleep 2
  done
  exit "$create_status"
fi
