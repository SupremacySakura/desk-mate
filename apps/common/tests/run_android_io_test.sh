#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
BUILD="$ROOT/build/platform-tests"
mkdir -p "$BUILD"

cat > "$BUILD/android_log_stub.h" <<'EOF'
#pragma once
#define ANDROID_LOG_INFO 4
#define ANDROID_LOG_WARN 5
#define ANDROID_LOG_ERROR 6
static inline int __android_log_print(int, const char*, const char*, ...) {
  return 0;
}
EOF

mkdir -p "$BUILD/android_stub/android" "$BUILD/android_stub/media"
cp "$BUILD/android_log_stub.h" "$BUILD/android_stub/android/log.h"

cat > "$BUILD/android_stub/android/native_window.h" <<'EOF'
#pragma once
struct ANativeWindow;
#ifdef __cplusplus
extern "C" {
#endif
void ANativeWindow_release(ANativeWindow*);
#ifdef __cplusplus
}
#endif
EOF

mkdir -p "$BUILD/android_stub/aaudio"
cat > "$BUILD/android_stub/aaudio/AAudio.h" <<'EOF'
#pragma once
#include <cstdint>
struct AAudioStream;
typedef std::int32_t aaudio_result_t;
typedef std::int32_t aaudio_data_callback_result_t;
EOF

cat > "$BUILD/android_stub/media/NdkMediaCodec.h" <<'EOF'
#pragma once
#include <cstddef>
#include <cstdint>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

struct ANativeWindow;
struct AMediaCodec;
struct AMediaFormat;

typedef int media_status_t;
constexpr media_status_t AMEDIA_OK = 0;

struct AMediaCodecBufferInfo {
  int32_t offset;
  int32_t size;
  int64_t presentationTimeUs;
  uint32_t flags;
};

constexpr const char* AMEDIAFORMAT_KEY_MIME = "mime";
constexpr const char* AMEDIAFORMAT_KEY_WIDTH = "width";
constexpr const char* AMEDIAFORMAT_KEY_HEIGHT = "height";
constexpr const char* AMEDIAFORMAT_KEY_MAX_INPUT_SIZE = "max-input-size";
constexpr const char* AMEDIAFORMAT_KEY_FRAME_RATE = "frame-rate";

constexpr uint32_t AMEDIACODEC_BUFFER_FLAG_KEY_FRAME = 1;
constexpr uint32_t AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM = 4;

constexpr ssize_t AMEDIACODEC_INFO_TRY_AGAIN_LATER = -1;
constexpr ssize_t AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED = -2;
constexpr ssize_t AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED = -3;

AMediaFormat* AMediaFormat_new();
void AMediaFormat_delete(AMediaFormat*);
void AMediaFormat_setString(AMediaFormat*, const char*, const char*);
void AMediaFormat_setInt32(AMediaFormat*, const char*, int32_t);
bool AMediaFormat_getInt32(AMediaFormat*, const char*, int32_t*);

AMediaCodec* AMediaCodec_createDecoderByType(const char*);
media_status_t AMediaCodec_configure(AMediaCodec*, const AMediaFormat*,
                                     ANativeWindow*, void*, uint32_t);
media_status_t AMediaCodec_start(AMediaCodec*);
media_status_t AMediaCodec_stop(AMediaCodec*);
media_status_t AMediaCodec_delete(AMediaCodec*);
ssize_t AMediaCodec_dequeueInputBuffer(AMediaCodec*, int64_t timeoutUs);
uint8_t* AMediaCodec_getInputBuffer(AMediaCodec*, size_t idx, size_t* out_size);
media_status_t AMediaCodec_queueInputBuffer(AMediaCodec*, size_t idx,
                                          off_t offset, size_t size,
                                          uint64_t time, uint32_t flags);
ssize_t AMediaCodec_dequeueOutputBuffer(AMediaCodec*,
                                        AMediaCodecBufferInfo* info,
                                        int64_t timeoutUs);
media_status_t AMediaCodec_releaseOutputBufferAtTime(AMediaCodec*, size_t idx,
                                                     int64_t timestampNs);
media_status_t AMediaCodec_releaseOutputBuffer(AMediaCodec*, size_t idx,
                                               bool render);
AMediaFormat* AMediaCodec_getOutputFormat(AMediaCodec*);

#ifdef __cplusplus
}
#endif
EOF

clang++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -pthread \
  -I"$ROOT/core/include" \
  -I"$ROOT/apps/common/include" \
  -I"$ROOT/apps/android-client/app/src/main/cpp" \
  -I"$BUILD/android_stub" \
  "$ROOT/apps/android-client/app/src/main/cpp/accessory_io_test.cpp" \
  "$ROOT/apps/android-client/app/src/main/cpp/accessory_io.cpp" \
  -o "$BUILD/android-io-tests"

"$BUILD/android-io-tests"

clang++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -pthread \
  -I"$ROOT/core/include" \
  -I"$ROOT/apps/common/include" \
  -I"$ROOT/apps/android-client/app/src/main/cpp" \
  -I"$BUILD/android_stub" \
  "$ROOT/apps/android-client/app/src/main/cpp/video_decoder_test.cpp" \
  "$ROOT/apps/android-client/app/src/main/cpp/video_decoder.cpp" \
  -o "$BUILD/android-video-decoder-tests"

LINK_FLAGS=()
if [[ "$(uname -s)" == "Darwin" ]]; then
  LINK_FLAGS=(-framework IOKit -framework CoreFoundation)
fi

clang++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -pthread \
  -I"$ROOT/core/include" \
  -I"$ROOT/apps/common/include" \
  -I"$ROOT/apps/android-client/app/src/main/cpp" \
  -I"$BUILD/android_stub" \
  "$ROOT/apps/android-client/app/src/main/cpp/drawing_tablet_engine_test.cpp" \
  "$ROOT/apps/android-client/app/src/main/cpp/client_engine.cpp" \
  "$ROOT/apps/android-client/app/src/main/cpp/accessory_io.cpp" \
  "$ROOT"/apps/common/src/*.cpp \
  "$ROOT"/core/src/*.cpp \
  "${LINK_FLAGS[@]}" \
  -o "$BUILD/android-drawing-tablet-engine-tests"

"$BUILD/android-drawing-tablet-engine-tests"

"$BUILD/android-video-decoder-tests"

clang++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -pthread \
  -I"$ROOT/core/include" \
  -I"$ROOT/apps/common/include" \
  -I"$ROOT/apps/android-client/app/src/main/cpp" \
  -I"$BUILD/android_stub" \
  "$ROOT/apps/android-client/app/src/main/cpp/session_reconnect_policy_test.cpp" \
  -o "$BUILD/android-session-reconnect-policy-tests"

"$BUILD/android-session-reconnect-policy-tests"

clang++ -std=c++20 -Wall -Wextra -Wpedantic -Werror \
  -I"$ROOT/apps/android-client/app/src/main/cpp" \
  "$ROOT/apps/android-client/app/src/main/cpp/jni_helpers_test.cpp" \
  -o "$BUILD/android-jni-helpers-tests"

"$BUILD/android-jni-helpers-tests"

JAVA_SRC="$ROOT/apps/android-client/app/src/main/java/dev/deskmate/client"
TEST_SRC="$ROOT/apps/android-client/tests"
JDK_HOME="${JAVA_HOME:-}"
if [[ -z "$JDK_HOME" || ! -x "$JDK_HOME/bin/javac" ]]; then
  for candidate in "/Applications/Android Studio.app/Contents/jbr/Contents/Home" \
                   "$(/usr/libexec/java_home 2>/dev/null || true)"; do
    if [[ -n "$candidate" && -x "$candidate/bin/javac" ]]; then
      JDK_HOME="$candidate"
      break
    fi
  done
fi
if [[ -z "$JDK_HOME" || ! -x "$JDK_HOME/bin/javac" ]]; then
  JAVAC_ON_PATH="$(command -v javac || true)"
  if [[ -n "$JAVAC_ON_PATH" ]]; then
    JDK_HOME="$(cd "$(dirname "$JAVAC_ON_PATH")/.." 2>/dev/null && pwd || true)"
  fi
fi
if [[ -n "$JDK_HOME" && -x "$JDK_HOME/bin/javac" ]]; then
  TMP_JAVA="$BUILD/step3a-java-classes"
  rm -rf "$TMP_JAVA"
  mkdir -p "$TMP_JAVA"
  "$JDK_HOME/bin/javac" --release 17 -Werror -Xlint:all \
    -d "$TMP_JAVA" \
    "$JAVA_SRC/DisplayRecoveryWatchdog.java" \
    "$JAVA_SRC/DisplayTransitionState.java" \
    "$JAVA_SRC/DisplayAutoReconnectPolicy.java" \
    "$JAVA_SRC/BackgroundKeepAlivePolicy.java" \
    "$JAVA_SRC/DefaultConnectModePolicy.java" \
    "$JAVA_SRC/LanClientPolicy.java" \
    "$JAVA_SRC/ConnectionDiagnostics.java" \
    "$JAVA_SRC/ThemeTokens.java" \
    "$JAVA_SRC/DisplayKeyboardHelper.java" \
    "$JAVA_SRC/MicCapturer.java" \
    "$JAVA_SRC/VibeCodingModel.java" \
    "$JAVA_SRC/VibePttController.java" \
    "$TEST_SRC"/stubs/android/annotation/*.java \
    "$TEST_SRC"/stubs/android/media/*.java \
    "$TEST_SRC"/stubs/android/media/audiofx/*.java \
    "$TEST_SRC/MicCapturerTest.java" \
    "$TEST_SRC/Step3aParityTest.java" \
    "$TEST_SRC/Step3bUiAndKeyboardTest.java" \
    "$TEST_SRC/DisplayTransitionStateTest.java" \
    "$TEST_SRC/VibeCodingLogicTest.java"
  "$JDK_HOME/bin/java" -cp "$TMP_JAVA" dev.deskmate.client.Step3aParityTest
  (cd "$ROOT" && "$JDK_HOME/bin/java" -cp "$TMP_JAVA" dev.deskmate.client.Step3bUiAndKeyboardTest)
  "$JDK_HOME/bin/java" -cp "$TMP_JAVA" dev.deskmate.client.DisplayTransitionStateTest
  "$JDK_HOME/bin/java" -cp "$TMP_JAVA" dev.deskmate.client.MicCapturerTest
  "$JDK_HOME/bin/java" -cp "$TMP_JAVA" dev.deskmate.client.VibeCodingLogicTest
else
  echo "missing JDK for Step3aParityTest" >&2
  exit 1
fi
