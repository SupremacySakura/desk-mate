#!/usr/bin/env bash
# Compiles and runs all pure-Java Android client logic tests on a host JDK 17
# with zero Android SDK or Gradle dependency.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
JAVA_SRC="$ROOT/apps/android-client/app/src/main/java/dev/deskmate/client"
TEST_DIR="$ROOT/apps/android-client/tests"

jdk_usable() {
  [[ -n "${1:-}" && -x "$1/bin/javac" ]] && "$1/bin/javac" -version >/dev/null 2>&1
}

resolve_path() {
  local target="$1"
  local depth=0
  while [[ -L "$target" && $depth -lt 32 ]]; do
    local link
    link="$(readlink "$target")"
    case "$link" in
      /*) target="$link" ;;
      *)  target="$(dirname "$target")/$link" ;;
    esac
    depth=$((depth + 1))
  done
  printf '%s\n' "$target"
}

JDK_HOME="${JAVA_HOME:-}"
if ! jdk_usable "$JDK_HOME"; then
  JDK_HOME=""
  for candidate in "/Applications/Android Studio.app/Contents/jbr/Contents/Home" \
                   "$(/usr/libexec/java_home 2>/dev/null || true)"; do
    if jdk_usable "$candidate"; then
      JDK_HOME="$candidate"
      break
    fi
  done
fi
if [[ -z "$JDK_HOME" ]]; then
  JAVAC_ON_PATH="$(command -v javac || true)"
  if [[ -n "$JAVAC_ON_PATH" ]]; then
    JAVAC_REAL="$(resolve_path "$JAVAC_ON_PATH")"
    CANDIDATE_HOME="$(cd "$(dirname "$JAVAC_REAL")/.." 2>/dev/null && pwd || true)"
    if jdk_usable "$CANDIDATE_HOME"; then
      JDK_HOME="$CANDIDATE_HOME"
    fi
  fi
fi
if [[ -z "$JDK_HOME" ]]; then
  echo "missing a working JDK 17: set JAVA_HOME to a JDK that provides javac" >&2
  exit 1
fi

TMP_CLASSES="$(mktemp -d)"
trap 'rm -rf "$TMP_CLASSES"' EXIT

MAIN_SOURCES=(
  BridgeJson.java
  PressureCurve.java
  PenRoutingLogic.java
  TabletExpressKeys.java
  CanvasGestureRecognizer.java
  ConnectionDiagnostics.java
  ClipboardSyncHelper.java
  UsbAutoLaunchPolicy.java
  UsbPermissionTimeoutPolicy.java
  MicSessionGate.java
  HdrDisplayPolicy.java
  TouchBarCustomScenes.java
  DefaultConnectModePolicy.java
  InputShareConsentState.java
  LanClientPolicy.java
  ThemeTokens.java
  MobileWorkspaceModel.java
  UpdatePolicy.java
  VibeCodingModel.java
  VibePttController.java
  DisplayRecoveryWatchdog.java
  DisplayTransitionState.java
  DisplayAutoReconnectPolicy.java
  BackgroundKeepAlivePolicy.java
  DisplayKeyboardHelper.java
  ExternalInputMapper.java
)

TEST_FILES=("$TEST_DIR"/*Test.java)
if (( ${#TEST_FILES[@]} == 0 )); then
  echo "no *Test.java files found under $TEST_DIR" >&2
  exit 1
fi

STUB_FILES=()
while IFS= read -r stub; do
  STUB_FILES+=("$stub")
done < <(find "$TEST_DIR/stubs" -name '*.java' -type f | sort)

COMPILE_SOURCES=()
for name in "${MAIN_SOURCES[@]}"; do
  COMPILE_SOURCES+=("$JAVA_SRC/$name")
done
COMPILE_SOURCES+=("${STUB_FILES[@]}" "${TEST_FILES[@]}")

echo "==> javac ${#TEST_FILES[@]} pure-Java Android test classes (JDK: $JDK_HOME)"
"$JDK_HOME/bin/javac" --release 17 -Werror -Xlint:all \
  -sourcepath "$JAVA_SRC:$TEST_DIR:$TEST_DIR/stubs" \
  -d "$TMP_CLASSES" \
  "${COMPILE_SOURCES[@]}"

for test_file in "${TEST_FILES[@]}"; do
  class_name="$(basename "$test_file" .java)"
  echo "==> java dev.deskmate.client.$class_name"
  (cd "$ROOT" && "$JDK_HOME/bin/java" -cp "$TMP_CLASSES" "dev.deskmate.client.$class_name")
done

# Isolated AppUpdater race/cancellation regression test compiled against the
# real AppUpdater.java + UpdatePolicy.java using minimal Android stubs.
TMP_UPDATER_CLASSES="$(mktemp -d)"
trap 'rm -rf "$TMP_CLASSES" "$TMP_UPDATER_CLASSES"' EXIT

UPDATER_STUBS=()
while IFS= read -r stub; do
  UPDATER_STUBS+=("$stub")
done < <(find "$TEST_DIR/stubs_updater" -name '*.java' -type f | sort)

echo "==> javac AppUpdaterRaceTest (real AppUpdater.java + UpdateInstallReceiver.java with stubs_updater)"
"$JDK_HOME/bin/javac" --release 17 -Werror -Xlint:all \
  -d "$TMP_UPDATER_CLASSES" \
  "${UPDATER_STUBS[@]}" \
  "$JAVA_SRC/UpdatePolicy.java" \
  "$JAVA_SRC/AppUpdater.java" \
  "$JAVA_SRC/UpdateInstallReceiver.java" \
  "$TEST_DIR/updater/AppUpdaterRaceTest.java"

echo "==> java dev.deskmate.client.AppUpdaterRaceTest"
(cd "$ROOT" && "$JDK_HOME/bin/java" -cp "$TMP_UPDATER_CLASSES" dev.deskmate.client.AppUpdaterRaceTest)
