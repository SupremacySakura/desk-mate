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

upload_to_existing_release() {
  # Check each expected asset individually so partial uploads (missing .dmg or
  # .sha256 sidecars) self-heal on re-run without overwriting existing assets.
  local existing_assets
  existing_assets="$(gh release view "$RELEASE_TAG" --json assets --jq '.assets[].name')"
  local missing=()
  local asset name
  for asset in "${ASSETS[@]}"; do
    name="$(basename "$asset")"
    if printf '%s\n' "$existing_assets" | grep -Fxq "$name"; then
      echo "Release $RELEASE_TAG already contains $name; skipping to preserve existing asset."
    else
      missing+=("$asset")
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
trap 'rm -f "$NOTES_FILE"' EXIT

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
