#include "client_engine.hpp"
#include "deskmate/platform/update_crypto.hpp"
#include "deskmate/platform/update_manifest.hpp"
#include "jni_helpers.hpp"
#include "qr_decoder.hpp"

#include <android/log.h>
#include <android/native_window_jni.h>
#include <jni.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#define LOG_TAG "DeskMateJni"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)

namespace {

std::mutex g_engines_mutex;
std::atomic<jlong> g_next_engine_handle{1};
std::unordered_map<jlong, std::shared_ptr<deskmate::android::ClientEngine>>
    g_engines;

jlong register_engine(std::shared_ptr<deskmate::android::ClientEngine> engine) {
  const jlong handle = g_next_engine_handle.fetch_add(1, std::memory_order_relaxed);
  std::lock_guard lock(g_engines_mutex);
  g_engines.emplace(handle, std::move(engine));
  return handle;
}

std::shared_ptr<deskmate::android::ClientEngine> from_handle(jlong handle) {
  if (handle <= 0) {
    return {};
  }
  std::lock_guard lock(g_engines_mutex);
  const auto it = g_engines.find(handle);
  if (it == g_engines.end()) {
    return {};
  }
  return it->second;
}

std::shared_ptr<deskmate::android::ClientEngine> remove_engine(jlong handle) {
  if (handle <= 0) {
    return {};
  }
  std::lock_guard lock(g_engines_mutex);
  const auto it = g_engines.find(handle);
  if (it == g_engines.end()) {
    return {};
  }
  auto engine = std::move(it->second);
  g_engines.erase(it);
  return engine;
}

jstring utf8_to_jstring(JNIEnv* env, std::string_view utf8) {
  const std::u16string u16 = deskmate::android::jni_helpers::utf8_to_utf16(utf8);
  return env->NewString(reinterpret_cast<const jchar*>(u16.data()),
                        static_cast<jsize>(u16.size()));
}

void append_json_escaped(std::string& out, const std::string& input) {
  out.push_back('"');
  for (char ch : input) {
    switch (ch) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (static_cast<unsigned char>(ch) < 0x20) {
          out.push_back(' ');
        } else {
          out.push_back(ch);
        }
        break;
    }
  }
  out.push_back('"');
}

void append_json_str_field(std::string& out, const char* key,
                           const std::string& value, bool first = false) {
  if (!first) {
    out.push_back(',');
  }
  out.push_back('"');
  out += key;
  out += "\":";
  append_json_escaped(out, value);
}

void append_json_u64_field(std::string& out, const char* key,
                           std::uint64_t value) {
  out += ",\"";
  out += key;
  out += "\":";
  out += std::to_string(value);
}

void append_json_bool_field(std::string& out, const char* key, bool value) {
  out += ",\"";
  out += key;
  out += "\":";
  out += value ? "true" : "false";
}

void append_json_double_field(std::string& out, const char* key, double value) {
  char buf[32]{};
  std::snprintf(buf, sizeof(buf), "%.2f", value);
  out += ",\"";
  out += key;
  out += "\":";
  out += buf;
}

struct ClipboardJniTarget {
  jobject listener_global{nullptr};
  jmethodID on_received_mid{nullptr};
};

std::mutex g_clipboard_jni_mutex;
JavaVM* g_jvm = nullptr;
std::unordered_map<deskmate::android::ClientEngine*, ClipboardJniTarget>
    g_clipboard_targets;

void remove_clipboard_target_locked(
    JNIEnv* env, deskmate::android::ClientEngine* engine) {
  const auto it = g_clipboard_targets.find(engine);
  if (it == g_clipboard_targets.end()) {
    return;
  }
  if (it->second.listener_global != nullptr && env != nullptr) {
    env->DeleteGlobalRef(it->second.listener_global);
  }
  g_clipboard_targets.erase(it);
}

std::string to_lower_ascii(std::string_view sv) {
  std::string out(sv);
  for (char& ch : out) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return out;
}

bool has_ctrl_or_ws(std::string_view sv) {
  for (unsigned char ch : sv) {
    if (ch < 0x20u || ch == 0x7Fu || std::isspace(ch) != 0) {
      return true;
    }
  }
  return false;
}

bool is_allowed_artifact_url(std::string_view url) {
  if (url.rfind("https://", 0) != 0 || has_ctrl_or_ws(url) ||
      url.find('\\') != std::string_view::npos) {
    return false;
  }
  const std::string_view rest = url.substr(8);
  const std::size_t slash = rest.find('/');
  const std::string host = to_lower_ascii(
      slash == std::string_view::npos ? rest : rest.substr(0, slash));
  if (slash != std::string_view::npos) {
    std::string_view path = rest.substr(slash);
    const std::size_t q = path.find_first_of("?#");
    if (q != std::string_view::npos) {
      path = path.substr(0, q);
    }
    const std::string lower_path = to_lower_ascii(path);
    if (lower_path.find("/../") != std::string::npos ||
        lower_path.find("%2e%2e") != std::string::npos ||
        (lower_path.size() >= 3 &&
         lower_path.compare(lower_path.size() - 3, 3, "/..") == 0)) {
      return false;
    }
  }
  if (host == "github.com") {
    return url.rfind(deskmate::platform::kAllowedReleasesUrlPrefix, 0) == 0;
  }
  return host == "objects.githubusercontent.com" ||
         host == "release-assets.githubusercontent.com";
}

bool is_hex_string_of_len(std::string_view sv, std::size_t expected_len) {
  if (sv.size() != expected_len) {
    return false;
  }
  for (unsigned char ch : sv) {
    if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') ||
          (ch >= 'A' && ch <= 'F'))) {
      return false;
    }
  }
  return true;
}

std::string make_update_error_json(const std::string& error_message) {
  std::string json;
  json.reserve(error_message.size() + 64);
  json.push_back('{');
  json += "\"ok\":false";
  append_json_str_field(json, "error", error_message);
  append_json_bool_field(json, "hasUpdate", false);
  append_json_bool_field(json, "hasArtifact", false);
  json.push_back('}');
  return json;
}

}  // namespace

extern "C" {

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
  g_jvm = vm;
  return JNI_VERSION_1_6;
}

JNIEXPORT jlong JNICALL
Java_dev_deskmate_client_NativeBridge_create(JNIEnv*, jobject) {
  return register_engine(std::make_shared<deskmate::android::ClientEngine>());
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_start(JNIEnv* env, jobject, jlong handle,
                                            jint accessory_fd, jobject surface,
                                            jint width, jint height,
                                            jint refresh_hz) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return JNI_FALSE;
  }
  ANativeWindow* window = nullptr;
  if (surface != nullptr) {
    window = ANativeWindow_fromSurface(env, surface);
  }
  std::string error;
  const bool ok = engine->start(accessory_fd, window, width, height,
                                refresh_hz, error);
  if (!ok) {
    LOGI("start failed: %s", error.c_str());
  }
  // ClientEngine owns the acquired ANativeWindow reference until stop().
  return ok ? JNI_TRUE : JNI_FALSE;
}

static std::string jstring_to_std_string(JNIEnv* env, jstring jstr) {
  if (jstr == nullptr) {
    return {};
  }
  const char* raw = env->GetStringUTFChars(jstr, nullptr);
  if (raw == nullptr) {
    return {};
  }
  std::string out(raw);
  env->ReleaseStringUTFChars(jstr, raw);
  return out;
}

static jboolean start_lan_impl(
    JNIEnv* env, jlong handle, jstring host_ip, jint tcp_port, jstring pin,
    jstring qr_uri, jstring expected_fingerprint, jstring trust_store_path,
    jstring device_name, jint fec_mode, jboolean allow_preempt_usb,
    jboolean target_is_usb_ip_hint, jobject surface, jint width, jint height,
    jint refresh_hz) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return JNI_FALSE;
  }
  deskmate::platform::LanConnectRequest req{};
  req.host_ip = jstring_to_std_string(env, host_ip);
  if (tcp_port > 0 && tcp_port <= 65535) {
    req.tcp_port = static_cast<std::uint16_t>(tcp_port);
  }
  req.pin = jstring_to_std_string(env, pin);
  req.qr_uri = jstring_to_std_string(env, qr_uri);
  req.expected_fingerprint = jstring_to_std_string(env, expected_fingerprint);
  req.device_name = jstring_to_std_string(env, device_name);
  req.allow_loopback = false;
  if (fec_mode == 1) {
    req.fec_mode = deskmate::protocol::LanFecMode::Off;
  } else if (fec_mode == 2) {
    req.fec_mode = deskmate::protocol::LanFecMode::High;
  } else {
    req.fec_mode = deskmate::protocol::LanFecMode::Auto;
  }
  const std::string trust_path = jstring_to_std_string(env, trust_store_path);
  ANativeWindow* window = nullptr;
  if (surface != nullptr) {
    window = ANativeWindow_fromSurface(env, surface);
  }
  std::string error;
  const bool ok = engine->start_lan(
      req, trust_path, window, width, height, refresh_hz, error,
      allow_preempt_usb == JNI_TRUE, target_is_usb_ip_hint == JNI_TRUE);
  if (!ok) {
    LOGI("startLan failed: %s", error.c_str());
  }
  return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_startLan(
    JNIEnv* env, jobject, jlong handle, jstring host_ip, jint tcp_port,
    jstring pin, jstring qr_uri, jstring expected_fingerprint,
    jstring trust_store_path, jstring device_name, jint fec_mode,
    jobject surface, jint width, jint height, jint refresh_hz) {
  return start_lan_impl(env, handle, host_ip, tcp_port, pin, qr_uri,
                        expected_fingerprint, trust_store_path, device_name,
                        fec_mode, JNI_FALSE, JNI_FALSE, surface, width, height,
                        refresh_hz);
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_startLanWithOptions(
    JNIEnv* env, jobject, jlong handle, jstring host_ip, jint tcp_port,
    jstring pin, jstring qr_uri, jstring expected_fingerprint,
    jstring trust_store_path, jstring device_name, jint fec_mode,
    jboolean allow_preempt_usb, jboolean target_is_usb_ip_hint,
    jobject surface, jint width, jint height, jint refresh_hz) {
  return start_lan_impl(env, handle, host_ip, tcp_port, pin, qr_uri,
                        expected_fingerprint, trust_store_path, device_name,
                        fec_mode, allow_preempt_usb, target_is_usb_ip_hint,
                        surface, width, height, refresh_hz);
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_stopLan(JNIEnv*, jobject, jlong handle) {
  if (auto engine = from_handle(handle); engine != nullptr) {
    engine->stop_lan();
  }
}

JNIEXPORT jstring JNICALL
Java_dev_deskmate_client_NativeBridge_discoverLanHosts(JNIEnv* env, jobject,
                                                       jint timeout_ms) {
  const std::string json =
      deskmate::android::ClientEngine::discover_lan_hosts_json(timeout_ms, "");
  return utf8_to_jstring(env, json);
}

JNIEXPORT jstring JNICALL
Java_dev_deskmate_client_NativeBridge_discoverLanHostsWithIfaces(
    JNIEnv* env, jobject, jint timeout_ms, jstring extra_ifaces_json) {
  const std::string json =
      deskmate::android::ClientEngine::discover_lan_hosts_json(
          timeout_ms, jstring_to_std_string(env, extra_ifaces_json));
  return utf8_to_jstring(env, json);
}

JNIEXPORT jstring JNICALL
Java_dev_deskmate_client_NativeBridge_probeLanHost(JNIEnv* env, jobject,
                                                   jstring target_ip,
                                                   jint timeout_ms) {
  const std::string json =
      deskmate::android::ClientEngine::probe_lan_host_json(
          jstring_to_std_string(env, target_ip), timeout_ms);
  return utf8_to_jstring(env, json);
}

JNIEXPORT jstring JNICALL
Java_dev_deskmate_client_NativeBridge_getLanTrustedHosts(
    JNIEnv* env, jobject, jstring trust_store_path) {
  const std::string json =
      deskmate::android::ClientEngine::get_lan_trusted_hosts_json(
          jstring_to_std_string(env, trust_store_path));
  return utf8_to_jstring(env, json);
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_forgetLanHost(
    JNIEnv* env, jobject, jstring trust_store_path, jstring fingerprint) {
  const bool ok = deskmate::android::ClientEngine::forget_lan_host(
      jstring_to_std_string(env, trust_store_path),
      jstring_to_std_string(env, fingerprint));
  return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_dev_deskmate_client_NativeBridge_parseLanPairingUri(JNIEnv* env, jobject,
                                                         jstring uri) {
  const std::string json =
      deskmate::android::ClientEngine::parse_lan_pairing_uri_json(
          jstring_to_std_string(env, uri));
  return utf8_to_jstring(env, json);
}

JNIEXPORT jstring JNICALL
Java_dev_deskmate_client_NativeBridge_parseAndVerifyUpdateManifest(
    JNIEnv* env, jclass, jstring manifest_json, jstring current_version,
    jstring platform_key) {
  const std::string json_str = jstring_to_std_string(env, manifest_json);
  const std::string current_ver = jstring_to_std_string(env, current_version);
  std::string plat = jstring_to_std_string(env, platform_key);
  if (plat.empty()) {
    plat = "android";
  }
  if (json_str.empty()) {
    return utf8_to_jstring(env, make_update_error_json("更新清单内容为空"));
  }

  deskmate::platform::UpdateManifest manifest{};
  std::string parse_error;
  if (!deskmate::platform::parse_update_manifest(json_str, plat, manifest,
                                                   parse_error)) {
    return utf8_to_jstring(
        env, make_update_error_json(parse_error.empty() ? "更新清单解析失败"
                                                        : parse_error));
  }

  const bool has_artifact = manifest.artifact.has_value();
  if (has_artifact) {
    const auto& art = *manifest.artifact;
    if (!is_allowed_artifact_url(art.url)) {
      return utf8_to_jstring(
          env, make_update_error_json("安装包下载地址不在官方 HTTPS 白名单内"));
    }
    if (!deskmate::platform::verify_artifact_signature(manifest.version, plat,
                                                       art)) {
      return utf8_to_jstring(
          env, make_update_error_json("更新清单 Ed25519 数字签名校验失败"));
    }
  }

  const bool has_update =
      deskmate::platform::is_newer_version(manifest.version, current_ver);

  std::string out;
  out.reserve(512 + manifest.notes.size());
  out.push_back('{');
  out += "\"ok\":true";
  append_json_str_field(out, "error", "");
  append_json_bool_field(out, "hasUpdate", has_update);
  append_json_bool_field(out, "hasArtifact", has_artifact);
  append_json_str_field(out, "version", manifest.version);
  append_json_str_field(out, "tag", manifest.tag);
  append_json_str_field(out, "publishedAt", manifest.published_at);
  append_json_str_field(out, "releaseUrl", manifest.release_url);
  append_json_str_field(out, "notes", manifest.notes);
  if (has_artifact) {
    const auto& art = *manifest.artifact;
    append_json_str_field(out, "url", art.url);
    append_json_str_field(out, "sha256", art.sha256);
    append_json_u64_field(out, "size", art.size);
    append_json_str_field(out, "signature", art.signature);
  } else {
    append_json_str_field(out, "url", "");
    append_json_str_field(out, "sha256", "");
    append_json_u64_field(out, "size", 0);
    append_json_str_field(out, "signature", "");
  }
  out.push_back('}');
  return utf8_to_jstring(env, out);
}

JNIEXPORT jstring JNICALL
Java_dev_deskmate_client_NativeBridge_verifyUpdateArtifactFile(
    JNIEnv* env, jclass, jstring file_path, jstring version,
    jstring platform_key, jstring expected_sha256, jlong expected_size,
    jstring signature_hex) {
  const std::string path = jstring_to_std_string(env, file_path);
  const std::string ver = jstring_to_std_string(env, version);
  std::string plat = jstring_to_std_string(env, platform_key);
  if (plat.empty()) {
    plat = "android";
  }
  const std::string want_sha =
      to_lower_ascii(jstring_to_std_string(env, expected_sha256));
  const std::string sig_hex =
      to_lower_ascii(jstring_to_std_string(env, signature_hex));

  if (path.empty() || ver.empty()) {
    return utf8_to_jstring(env, "安装包校验参数不完整");
  }
  if (expected_size <= 0 ||
      static_cast<std::uint64_t>(expected_size) >
          deskmate::platform::kMaxUpdateArtifactBytes) {
    return utf8_to_jstring(env, "安装包声明大小超出安全限制");
  }
  if (!is_hex_string_of_len(want_sha, 64)) {
    return utf8_to_jstring(env, "安装包 SHA-256 摘要格式无效");
  }
  if (!is_hex_string_of_len(sig_hex, 128)) {
    return utf8_to_jstring(env, "安装包 Ed25519 签名格式无效");
  }

  std::array<std::uint8_t, 32> actual_hash{};
  std::uint64_t actual_size = 0;
  if (!deskmate::platform::sha256_file(path, actual_hash, actual_size)) {
    return utf8_to_jstring(env, "无法读取已下载的安装包文件");
  }
  if (actual_size != static_cast<std::uint64_t>(expected_size)) {
    return utf8_to_jstring(env, "安装包文件大小与清单不一致，可能下载不完整");
  }
  const std::string actual_sha = deskmate::platform::hex_encode(actual_hash);
  if (actual_sha != want_sha) {
    return utf8_to_jstring(env, "安装包 SHA-256 校验失败，文件可能已损坏或被篡改");
  }

  deskmate::platform::UpdateArtifact art{};
  art.sha256 = want_sha;
  art.size = static_cast<std::uint64_t>(expected_size);
  art.signature = sig_hex;
  if (!deskmate::platform::verify_artifact_signature(ver, plat, art)) {
    return utf8_to_jstring(env, "安装包 Ed25519 数字签名校验失败");
  }
  return utf8_to_jstring(env, "");
}

JNIEXPORT jstring JNICALL
Java_dev_deskmate_client_NativeBridge_applyUpdateMirrorPrefix(
    JNIEnv* env, jclass, jstring url, jstring mirror_prefix) {
  const std::string u = jstring_to_std_string(env, url);
  const std::string p = jstring_to_std_string(env, mirror_prefix);
  const std::string result = deskmate::platform::apply_mirror_prefix(u, p);
  return utf8_to_jstring(env, result);
}

JNIEXPORT jstring JNICALL
Java_dev_deskmate_client_NativeBridge_decodeQrLuma(JNIEnv* env, jobject,
                                                   jbyteArray y_plane,
                                                   jint width, jint height,
                                                   jint row_stride) {
  if (y_plane == nullptr) {
    return utf8_to_jstring(env, "");
  }
  const jsize len = env->GetArrayLength(y_plane);
  if (!deskmate::android::jni_helpers::validate_qr_luma_bounds(
          width, height, row_stride, static_cast<std::int64_t>(len))) {
    return utf8_to_jstring(env, "");
  }
  jbyte* ptr = env->GetByteArrayElements(y_plane, nullptr);
  if (ptr == nullptr) {
    return utf8_to_jstring(env, "");
  }
  const std::string decoded = deskmate::android::qr::decode_qr_luma(
      reinterpret_cast<const std::uint8_t*>(ptr), width, height, row_stride);
  env->ReleaseByteArrayElements(y_plane, ptr, JNI_ABORT);
  return utf8_to_jstring(env, decoded);
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_isRunning(JNIEnv*, jobject,
                                                jlong handle) {
  auto engine = from_handle(handle);
  return (engine != nullptr && engine->running()) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_reconnectSession(JNIEnv*, jobject,
                                                       jlong handle) {
  auto engine = from_handle(handle);
  return (engine != nullptr && engine->reconnect_session()) ? JNI_TRUE
                                                            : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_requestStop(JNIEnv*, jobject,
                                                  jlong handle) {
  if (auto engine = from_handle(handle); engine != nullptr) {
    engine->request_stop();
  }
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_stop(JNIEnv*, jobject, jlong handle) {
  if (auto engine = from_handle(handle); engine != nullptr) {
    engine->stop();
  }
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_destroy(JNIEnv* env, jobject,
                                              jlong handle) {
  auto engine = remove_engine(handle);
  if (engine == nullptr) {
    return;
  }
  engine->request_stop();
  engine->stop();
  engine->set_clipboard_callback(nullptr);
  {
    std::lock_guard lock(g_clipboard_jni_mutex);
    remove_clipboard_target_locked(env, engine.get());
  }
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_setSurface(JNIEnv* env, jobject,
                                                 jlong handle,
                                                 jobject surface) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return;
  }
  engine->set_surface(surface != nullptr ? ANativeWindow_fromSurface(env, surface)
                                         : nullptr);
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_setViewport(JNIEnv*, jobject,
                                                  jlong handle, jint width,
                                                  jint height) {
  if (auto engine = from_handle(handle); engine != nullptr) {
    engine->set_viewport(width, height);
  }
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_setDisplayMetrics(JNIEnv*, jobject,
                                                        jlong handle,
                                                        jint width, jint height,
                                                        jint refresh_hz) {
  if (auto engine = from_handle(handle); engine != nullptr) {
    engine->set_display_metrics(width, height, refresh_hz);
  }
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_setPreferredCodec(JNIEnv* env, jobject,
                                                        jlong handle,
                                                        jstring codec) {
  auto engine = from_handle(handle);
  if (engine == nullptr || codec == nullptr) {
    return;
  }
  const char* raw = env->GetStringUTFChars(codec, nullptr);
  if (raw != nullptr) {
    engine->set_preferred_codec(raw);
    env->ReleaseStringUTFChars(codec, raw);
  }
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_setPreferredRefreshHz(JNIEnv*, jobject,
                                                            jlong handle,
                                                            jint refresh_hz) {
  if (auto engine = from_handle(handle); engine != nullptr) {
    engine->set_preferred_refresh_hz(refresh_hz);
  }
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_setPreferredResolution(JNIEnv*, jobject,
                                                             jlong handle,
                                                             jint width,
                                                             jint height) {
  if (auto engine = from_handle(handle); engine != nullptr) {
    engine->set_preferred_resolution(width, height);
  }
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_setTouchEnabled(JNIEnv*, jobject,
                                                      jlong handle,
                                                      jboolean enabled) {
  if (auto engine = from_handle(handle); engine != nullptr) {
    engine->set_touch_enabled(enabled == JNI_TRUE);
  }
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_setAudioPlaybackEnabled(
    JNIEnv*, jobject, jlong handle, jboolean enabled) {
  if (auto engine = from_handle(handle); engine != nullptr) {
    engine->set_audio_playback_enabled(enabled == JNI_TRUE);
  }
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_setDisplayTrackpadTuning(
    JNIEnv*, jobject, jlong handle, jfloat pointer_speed, jfloat scroll_speed) {
  if (auto engine = from_handle(handle); engine != nullptr) {
    engine->set_display_trackpad_tuning(pointer_speed, scroll_speed);
  }
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_setWorkMode(JNIEnv*, jobject,
                                                  jlong handle, jint mode) {
  auto engine = from_handle(handle);
  return (engine != nullptr && engine->set_work_mode(mode)) ? JNI_TRUE
                                                            : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_setStreamQuality(
    JNIEnv*, jobject, jlong handle, jint preset, jint max_bitrate_mbps) {
  auto engine = from_handle(handle);
  return (engine != nullptr &&
          engine->set_stream_quality(preset, max_bitrate_mbps))
             ? JNI_TRUE
             : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_setColorProfile(
    JNIEnv*, jobject, jlong handle, jint color_mode) {
  auto engine = from_handle(handle);
  return (engine != nullptr && engine->set_color_profile(color_mode))
             ? JNI_TRUE
             : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_setDynamicRangeMode(
    JNIEnv*, jobject, jlong handle, jint dynamic_range_mode) {
  auto engine = from_handle(handle);
  return (engine != nullptr &&
          engine->set_dynamic_range_mode(dynamic_range_mode))
             ? JNI_TRUE
             : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_setClientHdrCapabilities(
    JNIEnv* env, jobject, jlong handle, jboolean supports_hevc_main10,
    jboolean supports_hdr10_display, jstring hevc_hw_codec_name) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return;
  }
  std::string codec_name;
  if (hevc_hw_codec_name != nullptr) {
    const char* raw = env->GetStringUTFChars(hevc_hw_codec_name, nullptr);
    if (raw != nullptr) {
      codec_name = raw;
      env->ReleaseStringUTFChars(hevc_hw_codec_name, raw);
    }
  }
  engine->set_client_hdr_capabilities(supports_hevc_main10 == JNI_TRUE,
                                      supports_hdr10_display == JNI_TRUE,
                                      codec_name);
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_setClientHevc444Support(
    JNIEnv*, jobject, jlong handle, jboolean supported) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return;
  }
  engine->set_client_hevc444_support(supported == JNI_TRUE);
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_sendInput(JNIEnv*, jobject, jlong handle,
                                                jint kind, jint pointer_id,
                                                jint flags, jfloat x, jfloat y,
                                                jfloat dx, jfloat dy,
                                                jint keycode) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return JNI_FALSE;
  }
  return engine->send_input(static_cast<std::uint8_t>(kind),
                            static_cast<std::uint8_t>(pointer_id),
                            static_cast<std::uint16_t>(flags), x, y, dx, dy,
                            static_cast<std::uint32_t>(keycode))
             ? JNI_TRUE
             : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_sendTextInputUtf8(JNIEnv* env, jobject,
                                                        jlong handle,
                                                        jbyteArray utf8_bytes) {
  auto engine = from_handle(handle);
  if (engine == nullptr || utf8_bytes == nullptr) {
    return JNI_FALSE;
  }
  const jsize len = env->GetArrayLength(utf8_bytes);
  if (len <= 0 ||
      static_cast<std::size_t>(len) > deskmate::protocol::kMaxTextInputBytes) {
    return JNI_FALSE;
  }
  std::string utf8(static_cast<std::size_t>(len), '\0');
  env->GetByteArrayRegion(utf8_bytes, 0, len,
                          reinterpret_cast<jbyte*>(utf8.data()));
  if (env->ExceptionCheck() == JNI_TRUE) {
    env->ExceptionClear();
    return JNI_FALSE;
  }
  return engine->send_text_input(utf8) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_sendPenInput(JNIEnv*, jobject, jlong handle,
                                                   jint phase, jint flags,
                                                   jfloat x, jfloat y,
                                                   jfloat pressure,
                                                   jfloat tilt_x, jfloat tilt_y,
                                                   jfloat twist) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return JNI_FALSE;
  }
  return engine->send_pen_input(static_cast<std::uint8_t>(phase),
                                static_cast<std::uint16_t>(flags), x, y,
                                pressure, tilt_x, tilt_y, twist)
             ? JNI_TRUE
             : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_touchBarSubscribe(JNIEnv*, jobject,
                                                        jlong handle,
                                                        jint feature_mask,
                                                        jint flags,
                                                        jint spectrum_hz,
                                                        jint spectrum_bands) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return JNI_FALSE;
  }
  return engine->send_touchbar_subscribe(
             static_cast<std::uint16_t>(feature_mask),
             static_cast<std::uint8_t>(flags),
             static_cast<std::uint8_t>(spectrum_hz),
             static_cast<std::uint8_t>(spectrum_bands))
             ? JNI_TRUE
             : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_touchBarAction(JNIEnv* env, jobject,
                                                     jlong handle,
                                                     jint action_kind,
                                                     jint param_i32,
                                                     jstring payload) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return JNI_FALSE;
  }
  std::string body;
  if (payload != nullptr) {
    const char* raw = env->GetStringUTFChars(payload, nullptr);
    if (raw != nullptr) {
      body = raw;
      env->ReleaseStringUTFChars(payload, raw);
    }
  }
  return engine->send_touchbar_action(static_cast<std::uint8_t>(action_kind),
                                      static_cast<std::int32_t>(param_i32),
                                      body)
             ? JNI_TRUE
             : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_dev_deskmate_client_NativeBridge_touchBarStateJson(JNIEnv* env, jobject,
                                                        jlong handle) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return utf8_to_jstring(env, "{}");
  }
  return utf8_to_jstring(env, engine->touchbar_state_json());
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_setClipboardListener(JNIEnv* env, jobject,
                                                           jlong handle,
                                                           jobject listener) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return;
  }
  if (listener == nullptr) {
    engine->set_clipboard_callback(nullptr);
    std::lock_guard lock(g_clipboard_jni_mutex);
    remove_clipboard_target_locked(env, engine.get());
    return;
  }
  if (g_jvm == nullptr) {
    env->GetJavaVM(&g_jvm);
  }
  jclass cls = env->GetObjectClass(listener);
  if (cls == nullptr) {
    return;
  }
  jmethodID mid = env->GetMethodID(cls, "onClipboardReceived", "([B)V");
  env->DeleteLocalRef(cls);
  if (mid == nullptr) {
    if (env->ExceptionCheck() == JNI_TRUE) {
      env->ExceptionClear();
    }
    return;
  }
  jobject global_ref = env->NewGlobalRef(listener);
  if (global_ref == nullptr) {
    return;
  }
  deskmate::android::ClientEngine* engine_key = engine.get();
  engine->set_clipboard_callback(nullptr);
  {
    std::lock_guard lock(g_clipboard_jni_mutex);
    remove_clipboard_target_locked(env, engine_key);
    g_clipboard_targets[engine_key] = ClipboardJniTarget{global_ref, mid};
  }
  engine->set_clipboard_callback([engine_key](const std::string& utf8) {
    if (utf8.empty()) {
      return;
    }
    std::lock_guard lock(g_clipboard_jni_mutex);
    if (g_jvm == nullptr) {
      return;
    }
    const auto it = g_clipboard_targets.find(engine_key);
    if (it == g_clipboard_targets.end() ||
        it->second.listener_global == nullptr ||
        it->second.on_received_mid == nullptr) {
      return;
    }
    JNIEnv* jni_env = nullptr;
    bool attached = false;
    const jint get_res =
        g_jvm->GetEnv(reinterpret_cast<void**>(&jni_env), JNI_VERSION_1_6);
    if (get_res == JNI_EDETACHED) {
      if (g_jvm->AttachCurrentThread(&jni_env, nullptr) != JNI_OK ||
          jni_env == nullptr) {
        return;
      }
      attached = true;
    } else if (get_res != JNI_OK || jni_env == nullptr) {
      return;
    }
    const jsize len = static_cast<jsize>(utf8.size());
    jbyteArray arr = jni_env->NewByteArray(len);
    if (arr != nullptr) {
      jni_env->SetByteArrayRegion(
          arr, 0, len, reinterpret_cast<const jbyte*>(utf8.data()));
      jni_env->CallVoidMethod(it->second.listener_global,
                              it->second.on_received_mid, arr);
      if (jni_env->ExceptionCheck() == JNI_TRUE) {
        jni_env->ExceptionClear();
      }
      jni_env->DeleteLocalRef(arr);
    } else if (jni_env->ExceptionCheck() == JNI_TRUE) {
      jni_env->ExceptionClear();
    }
    if (attached) {
      g_jvm->DetachCurrentThread();
    }
  });
}

JNIEXPORT jint JNICALL
Java_dev_deskmate_client_NativeBridge_sendClipboardUtf8(JNIEnv* env, jobject,
                                                        jlong handle,
                                                        jbyteArray utf8_bytes) {
  using Status = deskmate::android::ClientEngine::ClipboardSendStatus;
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return static_cast<jint>(Status::NotNegotiated);
  }
  if (utf8_bytes == nullptr) {
    return static_cast<jint>(Status::EmptyPayload);
  }
  const jsize len = env->GetArrayLength(utf8_bytes);
  if (len <= 0) {
    return static_cast<jint>(Status::EmptyPayload);
  }
  if (static_cast<std::size_t>(len) >
      deskmate::protocol::kClipboardMaxUtf8Bytes) {
    return static_cast<jint>(Status::TooLarge);
  }
  std::string utf8(static_cast<std::size_t>(len), '\0');
  env->GetByteArrayRegion(utf8_bytes, 0, len,
                          reinterpret_cast<jbyte*>(utf8.data()));
  if (env->ExceptionCheck() == JNI_TRUE) {
    env->ExceptionClear();
    return static_cast<jint>(Status::InvalidUtf8);
  }
  return static_cast<jint>(engine->send_clipboard_text(utf8));
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_setMicCaptureGate(
    JNIEnv*, jobject, jlong handle, jboolean active, jlong session_gen,
    jlong request_gen) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return JNI_FALSE;
  }
  const std::uint64_t sgen =
      session_gen > 0 ? static_cast<std::uint64_t>(session_gen) : 0ULL;
  const std::uint64_t rgen =
      request_gen > 0 ? static_cast<std::uint64_t>(request_gen) : 0ULL;
  return engine->set_mic_capture_gate(active == JNI_TRUE, sgen, rgen)
             ? JNI_TRUE
             : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_requestMicHotStandby(
    JNIEnv*, jobject, jlong handle, jboolean enabled) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return JNI_FALSE;
  }
  return engine->request_mic_hot_standby(enabled == JNI_TRUE) ? JNI_TRUE
                                                              : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_setMicMuted(
    JNIEnv*, jobject, jlong handle, jboolean muted) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return JNI_FALSE;
  }
  return engine->set_mic_muted(muted == JNI_TRUE) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_sendUplinkMicPcm(
    JNIEnv* env, jobject, jlong handle, jbyteArray pcm_bytes, jint length,
    jint sample_rate_hz, jint channels, jint flags) {
  auto engine = from_handle(handle);
  if (engine == nullptr || pcm_bytes == nullptr || length <= 0) {
    return JNI_FALSE;
  }
  const jsize arr_len = env->GetArrayLength(pcm_bytes);
  const jsize copy_len = std::min(arr_len, static_cast<jsize>(length));
  if (copy_len <= 0) {
    return JNI_FALSE;
  }
  std::vector<std::uint8_t> buf(static_cast<std::size_t>(copy_len));
  env->GetByteArrayRegion(pcm_bytes, 0, copy_len,
                          reinterpret_cast<jbyte*>(buf.data()));
  if (env->ExceptionCheck() == JNI_TRUE) {
    env->ExceptionClear();
    return JNI_FALSE;
  }
  return engine->send_uplink_mic_pcm(
             buf.data(), buf.size(),
             static_cast<std::uint32_t>(std::max(8000, sample_rate_hz)),
             static_cast<std::uint8_t>(std::clamp(channels, 1, 2)),
             static_cast<std::uint16_t>(flags))
             ? JNI_TRUE
             : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_dev_deskmate_client_NativeBridge_sendMicControl(
    JNIEnv*, jobject, jlong handle, jint command, jint flags,
    jint sample_rate_hz, jint channels) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return JNI_FALSE;
  }
  return engine->send_mic_control(
             static_cast<std::uint8_t>(command),
             static_cast<std::uint8_t>(flags),
             static_cast<std::uint32_t>(std::max(0, sample_rate_hz)),
             static_cast<std::uint8_t>(std::clamp(channels, 0, 2)))
             ? JNI_TRUE
             : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_touch(JNIEnv*, jobject, jlong handle,
                                            jint action, jint pointer_id,
                                            jfloat x, jfloat y) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return;
  }
  switch (action) {
    case 0:
      engine->touch_down(pointer_id, x, y);
      break;
    case 1:
      engine->touch_move(pointer_id, x, y);
      break;
    case 2:
      engine->touch_up(pointer_id, x, y);
      break;
    default:
      engine->touch_cancel();
      break;
  }
}

namespace {

void submit_touch_frame(JNIEnv* env, jlong handle, jboolean cancel,
                        bool canvas_touch, jint count, jintArray ids,
                        jfloatArray xs, jfloatArray ys) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return;
  }
  if (cancel == JNI_TRUE) {
    engine->touch_snapshot({}, true, canvas_touch);
    return;
  }
  if (count <= 0) {
    // Releasing the final contact notifies TouchTracker so the pointer-up
    // frame is transmitted instead of silently dropped.
    engine->touch_snapshot({}, false, canvas_touch);
    return;
  }
  if (ids == nullptr || xs == nullptr || ys == nullptr ||
      env->GetArrayLength(ids) < count || env->GetArrayLength(xs) < count ||
      env->GetArrayLength(ys) < count) {
    return;
  }

  constexpr jsize kStackCap = 16;
  if (count <= kStackCap) {
    std::array<jint, kStackCap> id_values{};
    std::array<jfloat, kStackCap> x_values{};
    std::array<jfloat, kStackCap> y_values{};
    env->GetIntArrayRegion(ids, 0, count, id_values.data());
    env->GetFloatArrayRegion(xs, 0, count, x_values.data());
    env->GetFloatArrayRegion(ys, 0, count, y_values.data());
    if (env->ExceptionCheck() == JNI_TRUE) {
      return;
    }
    std::array<deskmate::platform::TouchSample, kStackCap> samples{};
    for (jsize index = 0; index < count; ++index) {
      samples[static_cast<std::size_t>(index)] = deskmate::platform::TouchSample{
          id_values[static_cast<std::size_t>(index)],
          x_values[static_cast<std::size_t>(index)],
          y_values[static_cast<std::size_t>(index)],
          true,
      };
    }
    engine->touch_snapshot(
        std::span<const deskmate::platform::TouchSample>(
            samples.data(), static_cast<std::size_t>(count)),
        false, canvas_touch);
    return;
  }

  std::vector<jint> id_values(static_cast<std::size_t>(count));
  std::vector<jfloat> x_values(static_cast<std::size_t>(count));
  std::vector<jfloat> y_values(static_cast<std::size_t>(count));
  env->GetIntArrayRegion(ids, 0, count, id_values.data());
  env->GetFloatArrayRegion(xs, 0, count, x_values.data());
  env->GetFloatArrayRegion(ys, 0, count, y_values.data());
  if (env->ExceptionCheck() == JNI_TRUE) {
    return;
  }
  std::vector<deskmate::platform::TouchSample> samples(
      static_cast<std::size_t>(count));
  for (jsize index = 0; index < count; ++index) {
    samples[static_cast<std::size_t>(index)] = deskmate::platform::TouchSample{
        id_values[static_cast<std::size_t>(index)],
        x_values[static_cast<std::size_t>(index)],
        y_values[static_cast<std::size_t>(index)],
        true,
    };
  }
  engine->touch_snapshot(samples, false, canvas_touch);
}

}  // namespace

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_touchFrame(JNIEnv* env, jobject,
                                                 jlong handle, jboolean cancel,
                                                 jint count, jintArray ids,
                                                 jfloatArray xs,
                                                 jfloatArray ys) {
  submit_touch_frame(env, handle, cancel, false, count, ids, xs, ys);
}

JNIEXPORT void JNICALL
Java_dev_deskmate_client_NativeBridge_touchFrameWithOptions(
    JNIEnv* env, jobject, jlong handle, jboolean cancel, jboolean canvasTouch,
    jint count, jintArray ids, jfloatArray xs, jfloatArray ys) {
  submit_touch_frame(env, handle, cancel, canvasTouch == JNI_TRUE, count, ids,
                     xs, ys);
}

JNIEXPORT jstring JNICALL
Java_dev_deskmate_client_NativeBridge_snapshot(JNIEnv* env, jobject,
                                               jlong handle) {
  auto engine = from_handle(handle);
  if (engine == nullptr) {
    return utf8_to_jstring(env, "{}");
  }
  const auto snapshot = engine->snapshot();
  std::string json;
  json.reserve(640);
  json.push_back('{');
  append_json_str_field(json, "session", snapshot.state, true);
  append_json_str_field(json, "state", snapshot.state);
  append_json_str_field(json, "failure", snapshot.failure);
  append_json_str_field(json, "profile", snapshot.profile);
  append_json_str_field(json, "codec", snapshot.codec);
  append_json_str_field(json, "resolution", snapshot.resolution);
  append_json_str_field(json, "preferredCodec", snapshot.preferred_codec);
  append_json_u64_field(json, "preferredRefreshHz",
                        static_cast<std::uint64_t>(std::max(0, snapshot.preferred_refresh_hz)));
  append_json_str_field(json, "preferredRefreshLabel", snapshot.preferred_refresh_label);
  append_json_str_field(json, "preferredResolution", snapshot.preferred_resolution);
  append_json_str_field(json, "displayResolution", snapshot.display_resolution);
  append_json_u64_field(json, "displayRefreshHz",
                        static_cast<std::uint64_t>(std::max(0, snapshot.display_refresh_hz)));
  append_json_str_field(json, "surface", snapshot.surface);
  append_json_str_field(json, "error", snapshot.error);
  append_json_u64_field(json, "frames", snapshot.frames);
  append_json_u64_field(json, "framesReceived", snapshot.frames_received);
  append_json_u64_field(json, "framesDropped", snapshot.frames_dropped);
  append_json_u64_field(json, "decoderRendered", snapshot.decoder_rendered);
  append_json_u64_field(json, "decoderKeyframesRendered",
                        snapshot.decoder_keyframes_rendered);
  append_json_u64_field(json, "decoderSubmitted", snapshot.decoder_submitted);
  append_json_u64_field(json, "decoderDropped", snapshot.decoder_dropped);
  append_json_u64_field(json, "decoderErrors", snapshot.decoder_errors);
  append_json_double_field(json, "decoderPushMaxGapMs", snapshot.decoder_push_max_gap_ms);
  append_json_double_field(json, "decoderOutMinGapMs", snapshot.decoder_out_min_gap_ms);
  append_json_double_field(json, "decoderOutAvgGapMs", snapshot.decoder_out_avg_gap_ms);
  append_json_double_field(json, "decoderOutMaxGapMs", snapshot.decoder_out_max_gap_ms);
  append_json_u64_field(json, "surface_generation",
                        snapshot.surface_generation);
  append_json_u64_field(json, "decoderFrames5s", snapshot.decoder_frames_5s);
  append_json_u64_field(json, "decoderPushJitter2x",
                        snapshot.decoder_push_jitter_2x);
  append_json_u64_field(json, "decoderPushJitter3x",
                        snapshot.decoder_push_jitter_3x);
  append_json_u64_field(json, "decoderOutJitter2x",
                        snapshot.decoder_out_jitter_2x);
  append_json_u64_field(json, "decoderOutJitter3x",
                        snapshot.decoder_out_jitter_3x);
  append_json_u64_field(json, "decoderWinPushJitter2x",
                        snapshot.decoder_win_push_jitter_2x);
  append_json_u64_field(json, "decoderWinPushJitter3x",
                        snapshot.decoder_win_push_jitter_3x);
  append_json_u64_field(json, "decoderWinOutJitter2x",
                        snapshot.decoder_win_out_jitter_2x);
  append_json_u64_field(json, "decoderWinOutJitter3x",
                        snapshot.decoder_win_out_jitter_3x);
  append_json_u64_field(json, "decoderRecoveries", snapshot.decoder_recoveries);
  append_json_double_field(json, "decodeAvgMs", snapshot.decode_avg_ms);
  append_json_double_field(json, "linkRttMs", snapshot.link_rtt_ms);
  append_json_u64_field(json, "decoderOpens", snapshot.decoder_opens);
  append_json_u64_field(json, "inputSent", snapshot.input_events);
  append_json_u64_field(json, "inputRejected", snapshot.input_rejected);
  append_json_u64_field(json, "input", snapshot.input_events);
  append_json_u64_field(json, "rxBytes", snapshot.rx_bytes);
  append_json_u64_field(json, "rx", snapshot.rx_bytes);
  append_json_u64_field(json, "txBytes", snapshot.tx_bytes);
  append_json_u64_field(json, "tx", snapshot.tx_bytes);
  append_json_u64_field(json, "workMode",
                        static_cast<std::uint64_t>(std::max(1, snapshot.work_mode)));
  append_json_u64_field(json, "workModeRejectionCount",
                        snapshot.work_mode_rejection_count);
  append_json_u64_field(json, "workModeAckRevision",
                        snapshot.work_mode_ack_revision);
  append_json_u64_field(json, "streamQualityPreset",
                        static_cast<std::uint64_t>(std::max(0, snapshot.stream_quality_preset)));
  append_json_u64_field(json, "maxBitrateMbps",
                        static_cast<std::uint64_t>(std::max(0, snapshot.max_bitrate_mbps)));
  append_json_u64_field(json, "colorProfileMode",
                        static_cast<std::uint64_t>(std::max(0, snapshot.color_profile_mode)));
  append_json_u64_field(json, "activeColorProfile",
                        static_cast<std::uint64_t>(std::max(0, snapshot.active_color_profile)));
  append_json_bool_field(json, "clientSupportsHevcMain10",
                         snapshot.client_supports_hevc_main10);
  append_json_bool_field(json, "clientSupportsHdr10Display",
                         snapshot.client_supports_hdr10_display);
  append_json_bool_field(json, "clientSupportsHevc444",
                         snapshot.client_supports_hevc_444);
  append_json_u64_field(json, "dynamicRangeMode",
                        static_cast<std::uint64_t>(std::max(0, snapshot.dynamic_range_mode)));
  append_json_u64_field(json, "activeDynamicRange",
                        static_cast<std::uint64_t>(std::max(0, snapshot.active_dynamic_range)));
  append_json_str_field(json, "activePixelFormat", snapshot.active_pixel_format);
  append_json_bool_field(json, "hdrFallback8Bit", snapshot.hdr_fallback_8bit);
  append_json_bool_field(json, "hostSupportsMirrorDisplay",
                         snapshot.host_supports_mirror_display);
  append_json_bool_field(json, "hostSupportsStreamQuality",
                         snapshot.host_supports_stream_quality);
  append_json_bool_field(json, "hostSupportsStylusPen",
                         snapshot.host_supports_stylus_pen);
  append_json_bool_field(json, "hostSupportsCanvasNativeTouch",
                         snapshot.host_supports_canvas_native_touch);
  append_json_bool_field(json, "hostSupportsColorProfile",
                         snapshot.host_supports_color_profile);
  append_json_bool_field(json, "hostSupportsHdr10",
                         snapshot.host_supports_hdr10);
  append_json_bool_field(json, "hostSupportsClipboardSync",
                         snapshot.host_supports_clipboard_sync);
  append_json_bool_field(json, "hostSupportsTextInput",
                         snapshot.host_supports_text_input);
  append_json_bool_field(json, "hostSupportsMicUplink",
                         snapshot.host_supports_mic_uplink);
  append_json_bool_field(json, "micRequested", snapshot.mic_requested);
  append_json_bool_field(json, "micRemoteMuted", snapshot.mic_remote_muted);
  append_json_bool_field(json, "micDriverUnavailable",
                         snapshot.mic_driver_unavailable);
  append_json_bool_field(json, "micHostAck", snapshot.mic_host_ack);
  append_json_bool_field(json, "micHotStandby", snapshot.mic_hot_standby);
  append_json_bool_field(json, "micMuted", snapshot.mic_muted);
  append_json_u64_field(json, "micControlSeq", snapshot.mic_control_seq);
  append_json_u64_field(json, "micSessionGen", snapshot.mic_session_gen);
  append_json_u64_field(json, "micRequestGen", snapshot.mic_request_gen);
  append_json_u64_field(json, "tabletTargetWidth", snapshot.tablet_target_width);
  append_json_u64_field(json, "tabletTargetHeight", snapshot.tablet_target_height);
  append_json_str_field(json, "hostOs", snapshot.host_os);
  append_json_str_field(json, "trackpadBackend", snapshot.trackpad_backend);
  append_json_u64_field(json, "inputCapabilities", snapshot.input_capabilities);
  append_json_bool_field(json, "audioActive", snapshot.audio_active);
  append_json_double_field(json, "audioFillMs", snapshot.audio_fill_ms);
  append_json_double_field(json, "audioTargetMs", snapshot.audio_target_ms);
  append_json_double_field(json, "audioRatePpm", snapshot.audio_rate_ppm);
  append_json_u64_field(json, "audioUnderruns", snapshot.audio_underruns);
  append_json_u64_field(json, "audioTrims", snapshot.audio_trims);
  append_json_str_field(json, "audioMode", snapshot.audio_mode);
  append_json_str_field(json, "transport", snapshot.transport);
  append_json_bool_field(json, "lanIsUsbIp", snapshot.lan_is_usb_ip);
  append_json_str_field(json, "lanIp", snapshot.lan_ip);
  append_json_str_field(json, "lanHostName", snapshot.lan_host_name);
  append_json_str_field(json, "lanFingerprint", snapshot.lan_fingerprint);
  append_json_double_field(json, "lanRttMs", snapshot.lan_rtt_ms);
  append_json_double_field(json, "lanLossPct", snapshot.lan_loss_pct);
  append_json_u64_field(json, "lanFecRecovered", snapshot.lan_fec_recovered);
  append_json_u64_field(json, "lanUnrecoverable", snapshot.lan_unrecoverable);
  append_json_u64_field(json, "lanBitrateKbps",
                        static_cast<std::uint64_t>(snapshot.lan_bitrate_kbps));
  append_json_str_field(json, "lanError", snapshot.lan_error);
  append_json_u64_field(json, "streamId", snapshot.stream_id);
  append_json_u64_field(json, "sessionGeneration", snapshot.session_generation);
  append_json_u64_field(json, "clientReceiveFrames",
                        snapshot.client_receive_frames);
  append_json_u64_field(json, "clientReceiveWindowFrames",
                        snapshot.client_receive_window_frames);
  append_json_u64_field(json, "clientReceiveWindowElapsedNs",
                        snapshot.client_receive_window_elapsed_ns);
  append_json_double_field(json, "clientReceiveWindowFps",
                           snapshot.client_receive_window_fps);
  append_json_u64_field(json, "clientReceiveEpoch",
                        snapshot.client_receive_epoch);
  append_json_u64_field(json, "clientReceiveRollbackCount",
                        snapshot.client_receive_rollback_count);
  append_json_bool_field(json, "clientReceiveRollbackDetected",
                         snapshot.client_receive_rollback_detected);
  append_json_u64_field(json, "clientSubmitFrames",
                        snapshot.client_submit_frames);
  append_json_u64_field(json, "clientSubmitWindowFrames",
                        snapshot.client_submit_window_frames);
  append_json_u64_field(json, "clientSubmitWindowElapsedNs",
                        snapshot.client_submit_window_elapsed_ns);
  append_json_double_field(json, "clientSubmitWindowFps",
                           snapshot.client_submit_window_fps);
  append_json_u64_field(json, "clientSubmitEpoch",
                        snapshot.client_submit_epoch);
  append_json_u64_field(json, "clientSubmitRollbackCount",
                        snapshot.client_submit_rollback_count);
  append_json_bool_field(json, "clientSubmitRollbackDetected",
                         snapshot.client_submit_rollback_detected);
  append_json_u64_field(json, "clientRenderFrames",
                        snapshot.client_render_frames);
  append_json_u64_field(json, "clientRenderWindowFrames",
                        snapshot.client_render_window_frames);
  append_json_u64_field(json, "clientRenderWindowElapsedNs",
                        snapshot.client_render_window_elapsed_ns);
  append_json_double_field(json, "clientRenderWindowFps",
                           snapshot.client_render_window_fps);
  append_json_u64_field(json, "clientRenderEpoch",
                        snapshot.client_render_epoch);
  append_json_u64_field(json, "clientRenderRollbackCount",
                        snapshot.client_render_rollback_count);
  append_json_bool_field(json, "clientRenderRollbackDetected",
                         snapshot.client_render_rollback_detected);
  append_json_u64_field(json, "keyframeCount", snapshot.keyframe_count);
  append_json_u64_field(json, "keyframeWindow", snapshot.keyframe_window);
  append_json_u64_field(json, "keyframeEpoch", snapshot.keyframe_epoch);
  append_json_u64_field(json, "keyframeRollbackCount",
                        snapshot.keyframe_rollback_count);
  append_json_bool_field(json, "keyframeRollbackDetected",
                         snapshot.keyframe_rollback_detected);
  append_json_u64_field(json, "mftCongestion", snapshot.mft_congestion);
  append_json_u64_field(json, "mftCongestionWindow",
                        snapshot.mft_congestion_window);
  append_json_u64_field(json, "idrReject", snapshot.idr_reject);
  append_json_u64_field(json, "idrRejectWindow", snapshot.idr_reject_window);
  append_json_u64_field(json, "idrRejectEpoch", snapshot.idr_reject_epoch);
  append_json_u64_field(json, "idrRejectRollbackCount",
                        snapshot.idr_reject_rollback_count);
  append_json_bool_field(json, "idrRejectRollbackDetected",
                         snapshot.idr_reject_rollback_detected);
  append_json_u64_field(json, "unrecoverable", snapshot.unrecoverable);
  append_json_u64_field(json, "unrecoverableWindow",
                        snapshot.unrecoverable_window);
  append_json_u64_field(json, "unrecoverableEpoch",
                        snapshot.unrecoverable_epoch);
  append_json_u64_field(json, "unrecoverableRollbackCount",
                        snapshot.unrecoverable_rollback_count);
  append_json_bool_field(json, "unrecoverableRollbackDetected",
                         snapshot.unrecoverable_rollback_detected);
  append_json_u64_field(json, "udpBytesReceived",
                        snapshot.udp_bytes_received);
  append_json_u64_field(json, "udpDataBytesReceived",
                        snapshot.udp_data_bytes_received);
  append_json_u64_field(json, "udpFecBytesReceived",
                        snapshot.udp_fec_bytes_received);
  append_json_u64_field(json, "udpBytesWindow", snapshot.udp_bytes_window);
  append_json_u64_field(json, "udpDataBytesWindow",
                        snapshot.udp_data_bytes_window);
  append_json_u64_field(json, "udpFecBytesWindow",
                        snapshot.udp_fec_bytes_window);
  append_json_u64_field(json, "tcpBytesReceived",
                        snapshot.tcp_bytes_received);
  append_json_u64_field(json, "tcpBytesSent", snapshot.tcp_bytes_sent);
  append_json_u64_field(json, "tcpBytesWindow", snapshot.tcp_bytes_window);
  append_json_u64_field(json, "tcpFallbackFrames",
                        snapshot.tcp_fallback_frames);
  append_json_u64_field(json, "tcpFallbackFramesWindow",
                        snapshot.tcp_fallback_frames_window);
  append_json_u64_field(json, "tcpVideoFrames", snapshot.tcp_video_frames);
  append_json_u64_field(json, "tcpVideoFramesWindow",
                        snapshot.tcp_video_frames_window);
  append_json_double_field(json, "measuredBitrateKbps",
                           snapshot.measured_bitrate_kbps);
  append_json_u64_field(json, "targetBitrateKbps",
                        snapshot.target_bitrate_kbps);
  append_json_str_field(json, "targetBitrateSource",
                        snapshot.target_bitrate_source);
  append_json_u64_field(json, "recoveryRequests",
                        snapshot.recovery_requests);
  append_json_u64_field(json, "recoveryPeerRequests",
                        snapshot.recovery_peer_requests);
  append_json_u64_field(json, "recoveryCongestionRequests",
                        snapshot.recovery_congestion_requests);
  append_json_u64_field(json, "recoveryClientRequests",
                        snapshot.recovery_client_requests);
  append_json_u64_field(json, "recoveryCompleted",
                        snapshot.recovery_completed);
  append_json_u64_field(json, "recoverySuperseded",
                        snapshot.recovery_superseded);
  append_json_u64_field(json, "recoveryPending",
                        snapshot.recovery_pending);
  append_json_u64_field(json, "recoveryLastWaitNs",
                        snapshot.recovery_last_wait_ns);
  append_json_u64_field(json, "recoveryMaxWaitNs",
                        snapshot.recovery_max_wait_ns);
  append_json_u64_field(json, "recoveryEpoch", snapshot.recovery_epoch);
  append_json_str_field(json, "recoveryLastSource",
                        snapshot.recovery_last_source);
  append_json_u64_field(json, "idrCooldownRejects",
                        snapshot.idr_cooldown_rejects);
  append_json_bool_field(json, "lastDisconnectValid",
                         snapshot.last_disconnect_valid);
  append_json_str_field(json, "lastDisconnectReason",
                        snapshot.last_disconnect_reason);
  append_json_u64_field(json, "lastDisconnectGeneration",
                        snapshot.last_disconnect_generation);
  append_json_u64_field(json, "lastDisconnectLinkId",
                        snapshot.last_disconnect_link_id);
  append_json_u64_field(json, "lastDisconnectAtUnixMs",
                        snapshot.last_disconnect_at_unix_ms);
  append_json_u64_field(json, "reconnectAttempts",
                        snapshot.reconnect_attempts);
  append_json_u64_field(json, "reconnectCompleted",
                        snapshot.reconnect_completed);
  append_json_u64_field(json, "reconnectLastDurationMs",
                        snapshot.reconnect_last_duration_ms);
  append_json_u64_field(json, "reconnectMaxDurationMs",
                        snapshot.reconnect_max_duration_ms);
  append_json_str_field(json, "reconnectLastSource",
                        snapshot.reconnect_last_source);
  json.push_back('}');
  return utf8_to_jstring(env, json);
}

}  // extern "C"
