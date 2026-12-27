#!/usr/bin/env bash
# Compiles and runs pure-Java Android client logic unit tests (pen tilt/mapping/
# palm rejection & ExpressKeys multi-profile JSON/CRUD) on the host JDK 17 with
# zero Android SDK or Gradle dependency.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
JAVA_SRC="$ROOT/apps/android-client/app/src/main/java/dev/deskmate/client"
TEST_SRC="$ROOT/apps/android-client/tests"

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

if ! jdk_usable "${JAVA_HOME:-}"; then
  JAVA_HOME=""
  for candidate in "/Applications/Android Studio.app/Contents/jbr/Contents/Home" \
                   "$(/usr/libexec/java_home 2>/dev/null || true)"; do
    if jdk_usable "$candidate"; then
      JAVA_HOME="$candidate"
      break
    fi
  done
fi
if [[ -z "$JAVA_HOME" ]]; then
  JAVAC_ON_PATH="$(command -v javac || true)"
  JAVAC_REAL="$(resolve_path "$JAVAC_ON_PATH")"
  CANDIDATE_HOME="$(cd "$(dirname "$JAVAC_REAL")/.." 2>/dev/null && pwd || true)"
  if jdk_usable "$CANDIDATE_HOME"; then
    JAVA_HOME="$CANDIDATE_HOME"
  fi
fi
if [[ -z "$JAVA_HOME" ]]; then
  echo "missing a working JDK: set JAVA_HOME to a JDK that provides javac" >&2
  exit 1
fi

TMP_CLASSES="$(mktemp -d)"
trap 'rm -rf "$TMP_CLASSES"' EXIT

echo "==> javac pure-Java Android logic tests"
"$JAVA_HOME/bin/javac" --release 17 -Werror -Xlint:all \
  -d "$TMP_CLASSES" \
  "$JAVA_SRC/PressureCurve.java" \
  "$JAVA_SRC/PenRoutingLogic.java" \
  "$JAVA_SRC/TabletExpressKeys.java" \
  "$JAVA_SRC/CanvasGestureRecognizer.java" \
  "$JAVA_SRC/ConnectionDiagnostics.java" \
  "$JAVA_SRC/ClipboardSyncHelper.java" \
  "$JAVA_SRC/UsbAutoLaunchPolicy.java" \
  "$JAVA_SRC/MicSessionGate.java" \
  "$JAVA_SRC/HdrDisplayPolicy.java" \
  "$JAVA_SRC/TouchBarCustomScenes.java" \
  "$JAVA_SRC/DefaultConnectModePolicy.java" \
  "$JAVA_SRC/InputShareConsentState.java" \
  "$JAVA_SRC/LanClientPolicy.java" \
  "$JAVA_SRC/ThemeTokens.java" \
  "$JAVA_SRC/MobileWorkspaceModel.java" \
  "$JAVA_SRC/UpdatePolicy.java" \
  "$JAVA_SRC/VibeCodingModel.java" \
  "$JAVA_SRC/VibePttController.java" \
  "$TEST_SRC/DrawingTabletLogicTest.java" \
  "$TEST_SRC/PressureCurveTest.java" \
  "$TEST_SRC/CanvasGestureRecognizerTest.java" \
  "$TEST_SRC/ConnectionDiagnosticsTest.java" \
  "$TEST_SRC/ClipboardSyncHelperTest.java" \
  "$TEST_SRC/UsbAutoLaunchPolicyTest.java" \
  "$TEST_SRC/MicSessionGateTest.java" \
  "$TEST_SRC/HdrDisplayPolicyTest.java" \
  "$TEST_SRC/TouchBarCustomScenesTest.java" \
  "$TEST_SRC/DefaultConnectModePolicyTest.java" \
  "$TEST_SRC/InputShareConsentStateTest.java" \
  "$TEST_SRC/MultiFingerTouchPassthroughTest.java" \
  "$TEST_SRC/LanClientPolicyTest.java" \
  "$TEST_SRC/MobileThemeAndSettingsModelTest.java" \
  "$TEST_SRC/MobileWorkspaceModelTest.java" \
  "$TEST_SRC/AppUpdatePolicyTest.java" \
  "$TEST_SRC/VibeCodingLogicTest.java"

echo "==> java dev.deskmate.client.DrawingTabletLogicTest"
"$JAVA_HOME/bin/java" -cp "$TMP_CLASSES" dev.deskmate.client.DrawingTabletLogicTest

echo "==> java dev.deskmate.client.PressureCurveTest"
"$JAVA_HOME/bin/java" -cp "$TMP_CLASSES" dev.deskmate.client.PressureCurveTest

echo "==> java dev.deskmate.client.CanvasGestureRecognizerTest"
"$JAVA_HOME/bin/java" -cp "$TMP_CLASSES" dev.deskmate.client.CanvasGestureRecognizerTest

echo "==> java dev.deskmate.client.ConnectionDiagnosticsTest"
"$JAVA_HOME/bin/java" -cp "$TMP_CLASSES" dev.deskmate.client.ConnectionDiagnosticsTest

echo "==> java dev.deskmate.client.ClipboardSyncHelperTest"
"$JAVA_HOME/bin/java" -cp "$TMP_CLASSES" dev.deskmate.client.ClipboardSyncHelperTest

echo "==> java dev.deskmate.client.UsbAutoLaunchPolicyTest"
"$JAVA_HOME/bin/java" -cp "$TMP_CLASSES" dev.deskmate.client.UsbAutoLaunchPolicyTest

echo "==> java dev.deskmate.client.MicSessionGateTest"
"$JAVA_HOME/bin/java" -cp "$TMP_CLASSES" dev.deskmate.client.MicSessionGateTest

echo "==> java dev.deskmate.client.HdrDisplayPolicyTest"
"$JAVA_HOME/bin/java" -cp "$TMP_CLASSES" dev.deskmate.client.HdrDisplayPolicyTest

echo "==> java dev.deskmate.client.TouchBarCustomScenesTest"
"$JAVA_HOME/bin/java" -cp "$TMP_CLASSES" dev.deskmate.client.TouchBarCustomScenesTest

echo "==> java dev.deskmate.client.DefaultConnectModePolicyTest"
"$JAVA_HOME/bin/java" -cp "$TMP_CLASSES" dev.deskmate.client.DefaultConnectModePolicyTest

echo "==> java dev.deskmate.client.InputShareConsentStateTest"
"$JAVA_HOME/bin/java" -cp "$TMP_CLASSES" dev.deskmate.client.InputShareConsentStateTest

echo "==> java dev.deskmate.client.MultiFingerTouchPassthroughTest"
"$JAVA_HOME/bin/java" -cp "$TMP_CLASSES" dev.deskmate.client.MultiFingerTouchPassthroughTest

echo "==> java dev.deskmate.client.LanClientPolicyTest"
"$JAVA_HOME/bin/java" -cp "$TMP_CLASSES" dev.deskmate.client.LanClientPolicyTest

echo "==> java dev.deskmate.client.MobileThemeAndSettingsModelTest"
"$JAVA_HOME/bin/java" -cp "$TMP_CLASSES" dev.deskmate.client.MobileThemeAndSettingsModelTest

echo "==> java dev.deskmate.client.MobileWorkspaceModelTest"
"$JAVA_HOME/bin/java" -cp "$TMP_CLASSES" dev.deskmate.client.MobileWorkspaceModelTest

echo "==> java dev.deskmate.client.AppUpdatePolicyTest"
"$JAVA_HOME/bin/java" -cp "$TMP_CLASSES" dev.deskmate.client.AppUpdatePolicyTest

echo "==> java dev.deskmate.client.VibeCodingLogicTest"
"$JAVA_HOME/bin/java" -cp "$TMP_CLASSES" dev.deskmate.client.VibeCodingLogicTest
