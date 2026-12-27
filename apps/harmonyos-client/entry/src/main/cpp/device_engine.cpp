#include "device_engine.hpp"

#include "deskmate/clock.hpp"
#include "deskmate/lan_policy.hpp"
#include "deskmate/platform/lan_host_service.hpp"
#include "fd_byte_io.hpp"
#include "harmony_performance_diagnostics.hpp"
#include "video_decoder.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <optional>
#include <poll.h>
#include <random>
#include <sstream>
#include <tuple>
#include <sys/eventfd.h>
#include <sys/resource.h>
#include <unistd.h>
#if defined(__OHOS__) && __has_include(<native_window/external_window.h>)
#include <native_window/external_window.h>
#endif

#include <hilog/log.h>

// OH_LOG_* expands LOG_DOMAIN / LOG_TAG at the use site, and hilog/log.h only
// supplies 0 / NULL defaults when they are undefined. Without this every line
// landed in domain 0 with a null tag and was invisible to `hilog -T`.
#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0x3210
#define LOG_TAG "DeskMateEngine"

namespace deskmate::device {
namespace {

std::int32_t RetainEngineNativeWindow(void *window)
{
#if defined(__OHOS__) && __has_include(<native_window/external_window.h>)
    if (window == nullptr) {
        return 0;
    }
    return OH_NativeWindow_NativeObjectReference(window);
#else
    (void)window;
    return 0;
#endif
}

std::int32_t ReleaseEngineNativeWindow(void *window)
{
#if defined(__OHOS__) && __has_include(<native_window/external_window.h>)
    if (window == nullptr) {
        return 0;
    }
    return OH_NativeWindow_NativeObjectUnreference(window);
#else
    (void)window;
    return 0;
#endif
}

constexpr int kTimerIntervalMs = 5;
constexpr std::size_t kMaxQueuedInput = 256;
constexpr auto kDecoderRecoveryCooldown = std::chrono::milliseconds(1500);
constexpr std::uint64_t kPerformanceSampleIntervalNs = 100'000'000ULL;

std::uint64_t SteadyNowNs()
{
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

std::uint64_t UnixNowMs()
{
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
}

using protocol::BoundaryResult;
using protocol::CapabilitySet;
using protocol::ControlOpcode;
using protocol::DeviceSession;
using protocol::DeviceSessionConfig;
using protocol::DisplayResolution;
using protocol::InputEvent;
using protocol::InputKind;
using protocol::PixelFormat;
using protocol::SessionCommandStatus;
using protocol::SessionState;
using protocol::StreamProfile;
using protocol::VideoEncoder;

std::uint32_t RandomNonce()
{
    std::random_device device;
    std::uint32_t value = 0;
    while (value == 0) {
        value = (static_cast<std::uint32_t>(device()) << 16) ^ device();
    }
    return value;
}

void AppendResolutionUnique(std::vector<DisplayResolution> &list,
                            std::uint16_t width, std::uint16_t height,
                            std::uint16_t refresh_hz)
{
    if (width == 0 || height == 0 || refresh_hz == 0 ||
        list.size() >= protocol::kMaxCapabilityItems) {
        return;
    }
    const DisplayResolution candidate{width, height, refresh_hz};
    if (std::find(list.begin(), list.end(), candidate) == list.end()) {
        list.push_back(candidate);
    }
}

const char *StateName(SessionState state)
{
    return protocol::session_state_name(state).data();
}

const char *EncoderName(VideoEncoder encoder)
{
    return encoder == VideoEncoder::Hevc ? "hevc" : "h264";
}

std::string JsonEscape(std::string_view input)
{
    std::string out;
    out.reserve(input.size() + 8);
    for (unsigned char ch : input) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", ch);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    return out;
}

std::string Base64Encode(std::span<const std::uint8_t> data)
{
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    std::size_t i = 0;
    while (i + 2 < data.size()) {
        const std::uint32_t n = (static_cast<std::uint32_t>(data[i]) << 16) |
                                (static_cast<std::uint32_t>(data[i + 1]) << 8) |
                                static_cast<std::uint32_t>(data[i + 2]);
        out.push_back(kTable[(n >> 18) & 0x3F]);
        out.push_back(kTable[(n >> 12) & 0x3F]);
        out.push_back(kTable[(n >> 6) & 0x3F]);
        out.push_back(kTable[n & 0x3F]);
        i += 3;
    }
    if (i < data.size()) {
        std::uint32_t n = static_cast<std::uint32_t>(data[i]) << 16;
        out.push_back(kTable[(n >> 18) & 0x3F]);
        if (i + 1 < data.size()) {
            n |= static_cast<std::uint32_t>(data[i + 1]) << 8;
            out.push_back(kTable[(n >> 12) & 0x3F]);
            out.push_back(kTable[(n >> 6) & 0x3F]);
            out.push_back('=');
        } else {
            out.push_back(kTable[(n >> 12) & 0x3F]);
            out.push_back('=');
            out.push_back('=');
        }
    }
    return out;
}

// Timer thread: poll() on the accessory descriptor ignores its timeout on this
// platform (probes/gate1/RUNBOOK.md 5.1 item 3), so periodic work is driven by
// an explicit eventfd tick instead of relying on a poll timeout.
class TickTimer {
public:
    explicit TickTimer(int wake_fd) : wake_fd_(wake_fd) {}
    ~TickTimer() { Stop(); }

    void Start()
    {
        thread_ = std::thread([this] {
            std::unique_lock lock(mutex_);
            while (!stop_) {
                cv_.wait_for(lock, std::chrono::milliseconds(kTimerIntervalMs));
                if (stop_) {
                    break;
                }
                const std::uint64_t value = 1;
                const ssize_t written = ::write(wake_fd_, &value, sizeof(value));
                (void)written;
            }
        });
    }

    void Stop()
    {
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

private:
    int wake_fd_ = -1;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool stop_ = false;
    std::thread thread_;
};

class EngineBoundary final : public protocol::DeviceBoundary {
public:
    explicit EngineBoundary(DeviceEngine *engine) : engine_(engine) {}

    BoundaryResult prepare_stream(const StreamProfile &profile,
                                  std::uint32_t config_id) override
    {
        OH_LOG_INFO(LOG_APP,
                    "prepare_stream config=%{public}u encoder=%{public}s "
                    "%{public}dx%{public}d@%{public}u fmt=%{public}u",
                    config_id, EncoderName(profile.encoder),
                    profile.resolution.width, profile.resolution.height,
                    profile.resolution.refresh_hz,
                    static_cast<unsigned>(profile.pixel_format));
        if (profile.encoder != VideoEncoder::Hevc &&
            profile.encoder != VideoEncoder::H264) {
            OH_LOG_ERROR(LOG_APP, "prepare_stream rejected: encoder");
            return BoundaryResult::Failed;
        }
        if (profile.pixel_format == PixelFormat::Nv12) {
            // Supported on all codecs.
        } else if (profile.pixel_format == PixelFormat::P010) {
            if (profile.encoder != VideoEncoder::Hevc || !engine_->CanUseHardwareMain10()) {
                OH_LOG_ERROR(LOG_APP, "prepare_stream rejected: P010 requires HW HEVC Main10");
                return BoundaryResult::Failed;
            }
        } else {
            OH_LOG_ERROR(LOG_APP, "prepare_stream rejected: pixel format");
            return BoundaryResult::Failed;
        }
        if (profile.resolution.width == 0 || profile.resolution.height == 0) {
            OH_LOG_ERROR(LOG_APP, "prepare_stream rejected: empty resolution");
            return BoundaryResult::Failed;
        }
        OH_LOG_INFO(LOG_APP, "prepare_stream accepted config=%{public}u",
                    config_id);
        return BoundaryResult::Ok;
    }

    BoundaryResult commit_stream(const StreamProfile &profile,
                                 std::uint32_t config_id,
                                 std::uint32_t video_stream_id) override
    {
        const bool ok = engine_->CommitProfile(profile, config_id, video_stream_id);
        OH_LOG_INFO(LOG_APP,
                    "commit_stream config=%{public}u stream=%{public}u "
                    "encoder=%{public}s %{public}dx%{public}d@%{public}u ok=%{public}d",
                    config_id, video_stream_id, EncoderName(profile.encoder),
                    profile.resolution.width, profile.resolution.height,
                    profile.resolution.refresh_hz, ok ? 1 : 0);
        return ok ? BoundaryResult::Ok : BoundaryResult::Failed;
    }

    void rollback_stream(std::uint32_t config_id,
                         std::uint32_t video_stream_id) override
    {
        OH_LOG_INFO(LOG_APP,
                    "rollback_stream config=%{public}u stream=%{public}u",
                    config_id, video_stream_id);
        engine_->RollbackStream(config_id, video_stream_id);
    }

    void release_stream(std::uint32_t config_id,
                        std::uint32_t video_stream_id) override
    {
        OH_LOG_INFO(LOG_APP,
                    "release_stream config=%{public}u stream=%{public}u",
                    config_id, video_stream_id);
        engine_->ReleaseDecoder(config_id, video_stream_id);
    }

private:
    DeviceEngine *engine_;
};

class OhosMicCapturerBackend final : public IMicCapturerBackend {
public:
    explicit OhosMicCapturerBackend(bool aec_ns_enabled,
                                    std::atomic<float> *rms_sink = nullptr)
        : aec_ns_requested_(aec_ns_enabled), rms_sink_(rms_sink)
    {
        inner_.SetRmsSink(rms_sink_);
    }
    ~OhosMicCapturerBackend() override
    {
        inner_.SetRmsSink(nullptr);
    }

    bool Open(std::uint32_t sample_rate_hz, std::uint8_t channels,
              PcmCallback on_pcm) override
    {
        inner_.SetRmsSink(rms_sink_);
        return inner_.Open(sample_rate_hz, channels, aec_ns_requested_,
                           std::move(on_pcm));
    }
    void Close() override
    {
        inner_.Close();
        inner_.SetRmsSink(nullptr);
    }
    void SetMuted(bool muted) override { inner_.SetMuted(muted); }
    bool aec_ns_enabled() const override { return inner_.aec_ns_enabled(); }

private:
    bool aec_ns_requested_ = true;
    std::atomic<float> *rms_sink_ = nullptr;
    MicCapturer inner_;
};

}  // namespace

DeviceEngine &DeviceEngine::Instance()
{
    static DeviceEngine engine;
    return engine;
}

DeviceEngine::DeviceEngine()
{
    const int persistent_wake_fd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (persistent_wake_fd >= 0) {
        wake_fd_.store(persistent_wake_fd, std::memory_order_release);
    }
    const auto &hw_caps = VideoDecoder::ProbeHardwareCapabilities();
    client_supports_hevc_main10_ = hw_caps.supports_hevc_main10;
    client_supports_hdr10_display_ = hw_caps.supports_hdr10;
}

bool DeviceEngine::CanUseHardwareMain10() const
{
    return client_supports_hevc_main10_ &&
           !runtime_main10_fallback_.load(std::memory_order_acquire);
}

DeviceEngine::~DeviceEngine()
{
    (void)StopSession();
    void *old_window = nullptr;
    {
        std::lock_guard lock(mutex_);
        old_window = native_window_;
        native_window_ = nullptr;
    }
    if (old_window != nullptr) {
        std::lock_guard wlock(window_ref_mutex_);
        (void)ReleaseEngineNativeWindow(old_window);
    }
    const int old_wake_fd = wake_fd_.exchange(-1, std::memory_order_acq_rel);
    if (old_wake_fd >= 0) {
        ::close(old_wake_fd);
    }
}

namespace {

std::string ExtractJsonStringField(const std::string &json, std::string_view key)
{
    const std::string needle = "\"" + std::string(key) + "\"";
    const std::size_t kpos = json.find(needle);
    if (kpos == std::string::npos) {
        return {};
    }
    const std::size_t colon = json.find(':', kpos + needle.size());
    if (colon == std::string::npos) {
        return {};
    }
    const std::size_t q1 = json.find('"', colon + 1);
    if (q1 == std::string::npos) {
        return {};
    }
    std::string out;
    for (std::size_t i = q1 + 1; i < json.size(); ++i) {
        const char c = json[i];
        if (c == '\\' && i + 1 < json.size()) {
            out.push_back(json[++i]);
        } else if (c == '"') {
            return out;
        } else {
            out.push_back(c);
        }
    }
    return {};
}

int ExtractJsonIntField(const std::string &json, std::string_view key, int fallback)
{
    const std::string needle = "\"" + std::string(key) + "\"";
    const std::size_t kpos = json.find(needle);
    if (kpos == std::string::npos) {
        return fallback;
    }
    const std::size_t colon = json.find(':', kpos + needle.size());
    if (colon == std::string::npos) {
        return fallback;
    }
    std::size_t pos = colon + 1;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) {
        ++pos;
    }
    if (pos >= json.size()) {
        return fallback;
    }
    char *endptr = nullptr;
    const long val = std::strtol(json.c_str() + pos, &endptr, 10);
    if (endptr == json.c_str() + pos) {
        return fallback;
    }
    return static_cast<int>(val);
}

bool ExtractJsonBoolField(const std::string &json, std::string_view key, bool fallback)
{
    const std::string needle = "\"" + std::string(key) + "\"";
    const std::size_t kpos = json.find(needle);
    if (kpos == std::string::npos) {
        return fallback;
    }
    const std::size_t colon = json.find(':', kpos + needle.size());
    if (colon == std::string::npos) {
        return fallback;
    }
    std::size_t pos = colon + 1;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) {
        ++pos;
    }
    if (json.compare(pos, 4, "true") == 0) {
        return true;
    }
    if (json.compare(pos, 5, "false") == 0) {
        return false;
    }
    return fallback;
}

}  // namespace

bool DeviceEngine::StartSession(int accessory_fd)
{
    if (accessory_fd <= 0) {
        std::lock_guard lock(mutex_);
        last_error_ = "invalid accessory fd";
        return false;
    }
    // USB wired-first preemption: if a high-speed USB-IP session or an
    // explicit user-initiated LAN session is active, ignore unsolicited AOA
    // attach so it never degrades/interrupts the user's chosen LAN session.
    // Otherwise, stop LAN so wired AOA takes over.
    bool should_stop_lan = false;
    {
        std::lock_guard lock(mutex_);
        if (running_.load() && transport_kind_ == TransportKind::Lan &&
            (lan_is_usb_ip_ || lan_user_initiated_)) {
            OH_LOG_INFO(
                LOG_APP,
                "Ignoring USB AOA attach while %{public}s session is active",
                lan_is_usb_ip_ ? "USB-IP" : "user-initiated LAN");
            return false;
        }
        should_stop_lan = (transport_kind_ == TransportKind::Lan);
    }
    if (should_stop_lan && (running_.load() || worker_.joinable())) {
        OH_LOG_INFO(LOG_APP, "USB attached while LAN active; stopping LAN session (wired-first)");
        (void)StopSession();
    }
    if (running_.load()) {
        return true;
    }
    // A worker that exited on its own (accessory unplugged) is still joinable;
    // assigning over a joinable thread would terminate the process.
    if (worker_.joinable()) {
        worker_.join();
    }
    {
        std::lock_guard lock(mutex_);
        transport_kind_ = TransportKind::Usb;
        lan_is_usb_ip_ = false;
        lan_user_initiated_ = false;
        lan_transport_label_ = "usb";
        lan_ip_.clear();
        lan_host_name_.clear();
        lan_fingerprint_.clear();
        lan_rtt_ms_ = -1.0;
        lan_loss_pct_ = 0.0;
        lan_fec_recovered_ = 0;
        lan_unrecoverable_ = 0;
        lan_bitrate_kbps_ = 0;
        lan_error_.clear();
        accessory_fd_ = accessory_fd;
        stop_requested_.store(false);
        reconnect_requested_.store(false, std::memory_order_release);
        last_error_.clear();
        session_failure_.clear();
        session_state_ = "starting";
        decoder_stats_ = {};
        rx_bytes_ = 0;
        active_codec_.clear();
        active_resolution_.clear();
        link_rtt_ms_ = -1.0;
        ++sessions_started_;
    }
    running_.store(true);
    audio_is_lan_.store(false, std::memory_order_release);
    worker_ = std::thread([this] { WorkerMain(); });
    OH_LOG_INFO(LOG_APP, "session worker started fd=%{public}d", accessory_fd);
    return true;
}

bool DeviceEngine::StartLan(const std::string &config_json)
{
    platform::LanConnectRequest req{};
    req.host_ip = ExtractJsonStringField(config_json, "hostIp");
    const int port_val = ExtractJsonIntField(config_json, "tcpPort", lan::kDefaultLanControlPort);
    req.tcp_port = static_cast<std::uint16_t>(std::clamp(port_val, 1, 65535));
    req.pin = ExtractJsonStringField(config_json, "pin");
    req.qr_uri = ExtractJsonStringField(config_json, "qrUri");
    req.expected_fingerprint = ExtractJsonStringField(config_json, "expectedFingerprint");
    std::string trust_store_path = ExtractJsonStringField(config_json, "trustStorePath");
    req.device_name = ExtractJsonStringField(config_json, "clientName");
    if (req.device_name.empty()) {
        req.device_name = "HarmonyOS DeskMate";
    }
    req.client_platform = protocol::ClientPlatform::HarmonyOS;
    const int fec_int = ExtractJsonIntField(config_json, "fecMode", 0);
    if (fec_int == 1) {
        req.fec_mode = protocol::LanFecMode::High;
    } else if (fec_int == 2) {
        req.fec_mode = protocol::LanFecMode::Off;
    } else {
        req.fec_mode = protocol::LanFecMode::Auto;
    }
    (void)ExtractJsonBoolField(config_json, "preferUdpVideo", true);
    const bool allow_preempt_usb = ExtractJsonBoolField(config_json, "allowPreemptUsb", false);
    req.allow_loopback = false;

    // Fail-fast private LAN address validation (AGC filing-free compliance gate).
    std::string target_ip = req.host_ip;
    if (!req.qr_uri.empty()) {
        lan::LanPairingEndpoint parsed;
        if (lan::parse_pairing_uri(req.qr_uri, parsed, false) != lan::LanPolicyError::Ok) {
            std::lock_guard lock(mutex_);
            lan_error_ = "invalid_qr_uri";
            last_error_ = "invalid LAN QR pairing URI";
            return false;
        }
        target_ip = parsed.ip;
    }
    if (lan::validate_lan_address(target_ip, false) != lan::LanPolicyError::Ok) {
        std::lock_guard lock(mutex_);
        lan_error_ = "non_private_address";
        last_error_ = "only private LAN IPv4 addresses are allowed";
        return false;
    }

    const bool target_is_usb_ip = platform::is_peer_on_usb_network(
        target_ip, platform::enumerate_local_lan_ipv4());

    {
        std::lock_guard lock(mutex_);
        const bool usb_genuinely_active =
            running_.load() && transport_kind_ == TransportKind::Usb &&
            (session_state_ == "streaming" || session_state_ == "paused" ||
             session_state_ == "reconfiguring" ||
             session_state_ == "awaiting_first_idr");
        if (usb_genuinely_active && !target_is_usb_ip && !allow_preempt_usb) {
            lan_error_ = "usb_active";
            return false;
        }
    }
    if (running_.load() || worker_.joinable()) {
        if (target_is_usb_ip || allow_preempt_usb) {
            OH_LOG_INFO(LOG_APP,
                        "Stopping existing session to start LAN/USB-IP target=%{public}s usb_ip=%{public}d allow_preempt=%{public}d",
                        target_ip.c_str(), target_is_usb_ip ? 1 : 0,
                        allow_preempt_usb ? 1 : 0);
        }
        (void)StopSession();
    }

    {
        std::lock_guard lock(mutex_);
        transport_kind_ = TransportKind::Lan;
        lan_is_usb_ip_ = target_is_usb_ip;
        lan_user_initiated_ = allow_preempt_usb;
        lan_transport_label_ = "lan_connecting";
        lan_ip_ = target_ip;
        lan_host_name_.clear();
        lan_fingerprint_.clear();
        lan_rtt_ms_ = -1.0;
        lan_loss_pct_ = 0.0;
        lan_fec_recovered_ = 0;
        lan_unrecoverable_ = 0;
        lan_bitrate_kbps_ = 0;
        lan_error_.clear();
        stop_requested_.store(false);
        reconnect_requested_.store(false, std::memory_order_release);
        last_error_.clear();
        session_failure_.clear();
        session_state_ = "starting";
        decoder_stats_ = {};
        rx_bytes_ = 0;
        active_codec_.clear();
        active_resolution_.clear();
        link_rtt_ms_ = -1.0;
        ++sessions_started_;
    }
    running_.store(true);
    audio_is_lan_.store(true, std::memory_order_release);
    desired_work_mode_.store(1, std::memory_order_release);
    pending_work_mode_.store(0, std::memory_order_release);
    worker_ = std::thread(&DeviceEngine::LanWorkerMain, this, std::move(req),
                          std::move(trust_store_path));
    OH_LOG_INFO(LOG_APP, "LAN session worker started ip=%{public}s", target_ip.c_str());
    return true;
}

bool DeviceEngine::StopLan()
{
    bool is_lan = false;
    {
        std::lock_guard lock(mutex_);
        is_lan = (transport_kind_ == TransportKind::Lan);
    }
    if (!is_lan) {
        return true;
    }
    return StopSession();
}

namespace {

std::string FormatDiscoveredHostsJson(
    const std::vector<platform::DiscoveredLanHost> &hosts)
{
    std::ostringstream out;
    out << "[";
    for (std::size_t i = 0; i < hosts.size(); ++i) {
        if (i > 0) {
            out << ",";
        }
        const auto &h = hosts[i];
        out << "{"
            << "\"ip\":\"" << JsonEscape(h.ip) << "\","
            << "\"tcpPort\":" << h.tcp_port << ","
            << "\"hostName\":\"" << JsonEscape(h.host_name) << "\","
            << "\"osTag\":\"" << JsonEscape(h.os_tag) << "\","
            << "\"fingerprint\":\"" << JsonEscape(h.fingerprint) << "\","
            << "\"lastSeenMs\":" << h.last_seen_ms << ","
            << "\"isUsbIp\":" << (h.is_usb_ip ? "true" : "false")
            << "}";
    }
    out << "]";
    return out.str();
}

std::vector<platform::LocalLanInterface> ParseExtraLocalIfacesJson(
    const std::string &json)
{
    std::vector<platform::LocalLanInterface> out;
    if (json.empty()) {
        return out;
    }
    std::size_t pos = json.find('[');
    if (pos == std::string::npos) {
        return out;
    }
    ++pos;
    while (pos < json.size()) {
        const std::size_t obj_start = json.find('{', pos);
        if (obj_start == std::string::npos) {
            break;
        }
        bool in_string = false;
        bool escaped = false;
        int depth = 0;
        std::size_t obj_end = std::string::npos;
        for (std::size_t i = obj_start; i < json.size(); ++i) {
            const char c = json[i];
            if (in_string) {
                if (escaped) {
                    escaped = false;
                } else if (c == '\\') {
                    escaped = true;
                } else if (c == '"') {
                    in_string = false;
                }
                continue;
            }
            if (c == '"') {
                in_string = true;
            } else if (c == '{') {
                ++depth;
            } else if (c == '}') {
                --depth;
                if (depth == 0) {
                    obj_end = i;
                    break;
                }
            }
        }
        if (obj_end == std::string::npos) {
            break;
        }
        const std::string obj = json.substr(obj_start, obj_end - obj_start + 1);
        pos = obj_end + 1;

        std::string name = ExtractJsonStringField(obj, "name");
        std::string ip = ExtractJsonStringField(obj, "ip");
        std::string mask = ExtractJsonStringField(obj, "mask");
        if (ip.empty() ||
            lan::validate_lan_address(ip, false) != lan::LanPolicyError::Ok) {
            continue;
        }
        const bool is_usb = platform::is_usb_network_interface(name, ip);
        const int prio = is_usb ? 250 : platform::lan_ipv4_priority(ip);
        if (prio <= 0) {
            continue;
        }
        out.push_back(platform::LocalLanInterface{
            std::move(name), std::move(ip), prio, is_usb, std::move(mask)});
    }
    return out;
}

}  // namespace

std::string DeviceEngine::DiscoverLanHostsJson(
    int timeout_ms, const std::string &extra_ifaces_json) const
{
    const auto clamped = static_cast<std::uint32_t>(std::clamp(timeout_ms, 150, 3000));
    const auto extra_ifaces = ParseExtraLocalIfacesJson(extra_ifaces_json);
    platform::LanDiscoveryClient discovery;
    const auto hosts = discovery.discover(
        clamped, lan::kDefaultLanDiscoveryUdpPort, false, {}, extra_ifaces);
    return FormatDiscoveredHostsJson(hosts);
}

std::string DeviceEngine::ProbeLanHostJson(const std::string &target_ip,
                                           int timeout_ms) const
{
    if (lan::validate_lan_address(target_ip, false) != lan::LanPolicyError::Ok) {
        return "[]";
    }
    const auto clamped = static_cast<std::uint32_t>(std::clamp(timeout_ms, 150, 3000));
    platform::LanDiscoveryClient discovery;
    const auto hosts = discovery.discover(
        clamped, lan::kDefaultLanDiscoveryUdpPort, false, target_ip);
    return FormatDiscoveredHostsJson(hosts);
}

std::string DeviceEngine::GetLanTrustedHostsJson(const std::string &trust_store_path) const
{
    if (trust_store_path.empty()) {
        return "[]";
    }
    platform::LanIdentityStore store;
    if (!store.load_or_create(trust_store_path)) {
        return "[]";
    }
    const auto devices = store.trusted_devices();
    std::ostringstream out;
    out << "[";
    for (std::size_t i = 0; i < devices.size(); ++i) {
        if (i > 0) {
            out << ",";
        }
        out << "{"
            << "\"fingerprint\":\"" << JsonEscape(devices[i].fingerprint) << "\","
            << "\"name\":\"" << JsonEscape(devices[i].device_name) << "\","
            << "\"lastSeenMs\":" << (devices[i].last_seen_epoch_s * 1000LL)
            << "}";
    }
    out << "]";
    return out.str();
}

bool DeviceEngine::ForgetLanHost(const std::string &trust_store_path,
                                 const std::string &fingerprint) const
{
    if (trust_store_path.empty() || fingerprint.empty()) {
        return false;
    }
    platform::LanIdentityStore store;
    if (!store.load_or_create(trust_store_path)) {
        return false;
    }
    return store.revoke_device(fingerprint);
}

std::string DeviceEngine::ParseLanPairingUriJson(const std::string &uri) const
{
    lan::LanPairingEndpoint parsed;
    std::ostringstream out;
    if (lan::parse_pairing_uri(uri, parsed, false) != lan::LanPolicyError::Ok) {
        out << "{\"valid\":false,\"error\":\"invalid_lan_pairing_uri\"}";
        return out.str();
    }
    out << "{"
        << "\"valid\":true,"
        << "\"version\":2,"
        << "\"hostIp\":\"" << JsonEscape(parsed.ip) << "\","
        << "\"tcpPort\":" << parsed.port << ","
        << "\"fingerprint\":\"" << JsonEscape(parsed.fingerprint_hex) << "\","
        << "\"token\":\"" << JsonEscape(lan::hex_encode(parsed.token)) << "\","
        << "\"name\":\"" << JsonEscape(parsed.name) << "\""
        << "}";
    return out.str();
}

bool DeviceEngine::StopSession()
{
    if (!worker_.joinable()) {
        running_.store(false);
        std::lock_guard lock(mutex_);
        ResetReadinessStateLocked();
        transport_kind_ = TransportKind::None;
        lan_is_usb_ip_ = false;
        lan_user_initiated_ = false;
        lan_transport_label_ = "none";
        return true;
    }
    RequestStop();
    worker_.join();
    running_.store(false);
    {
        std::lock_guard lock(mutex_);
        ResetReadinessStateLocked();
        transport_kind_ = TransportKind::None;
        lan_is_usb_ip_ = false;
        lan_user_initiated_ = false;
        lan_transport_label_ = "none";
    }
    OH_LOG_INFO(LOG_APP, "session worker joined");
    return true;
}

void DeviceEngine::RequestStop()
{
    stop_requested_.store(true);
    {
        std::lock_guard lock(lan_session_mutex_);
        if (active_lan_session_ != nullptr) {
            active_lan_session_->interrupt();
        }
    }
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(fd, &value, sizeof(value));
        (void)written;
    }
    OH_LOG_INFO(LOG_APP, "session stop requested");
}

bool DeviceEngine::ReconnectSession()
{
    if (!running_.load()) {
        return false;
    }
    reconnect_requested_.store(true, std::memory_order_release);
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(fd, &value, sizeof(value));
        (void)written;
    }
    OH_LOG_INFO(LOG_APP, "session soft reconnect requested");
    return true;
}

bool DeviceEngine::SurfaceCreated(const std::string &surface_id)
{
    std::lock_guard lock(mutex_);
    surface_id_ = surface_id;
    surface_dirty_ = true;
    config_dirty_.store(true, std::memory_order_release);
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(fd, &value, sizeof(value));
        (void)written;
    }
    return true;
}

bool DeviceEngine::SurfaceDestroyed(const std::string &surface_id)
{
    void *old_window = nullptr;
    {
        std::lock_guard lock(mutex_);
        if (surface_id_ == surface_id) {
            surface_id_.clear();
            old_window = native_window_;
            native_window_ = nullptr;
            surface_dirty_ = true;
            ResetReadinessStateLocked();
            config_dirty_.store(true, std::memory_order_release);
        }
    }
    if (old_window != nullptr) {
        std::lock_guard wlock(window_ref_mutex_);
        (void)ReleaseEngineNativeWindow(old_window);
    }
    return true;
}

void DeviceEngine::SetNativeWindow(void *window)
{
    if (window != nullptr) {
        std::lock_guard wlock(window_ref_mutex_);
        (void)RetainEngineNativeWindow(window);
    }
    void *old_window = nullptr;
    {
        std::lock_guard lock(mutex_);
        old_window = native_window_;
        native_window_ = window;
        surface_dirty_ = true;
        if (window != old_window) {
            if (window != nullptr) {
                surface_generation_.fetch_add(1U, std::memory_order_acq_rel);
            }
            ResetReadinessStateLocked();
        }
        config_dirty_.store(true, std::memory_order_release);
        const int fd = wake_fd_.load(std::memory_order_acquire);
        if (fd >= 0) {
            const std::uint64_t value = 1;
            const ssize_t written = ::write(fd, &value, sizeof(value));
            (void)written;
        }
    }
    if (old_window != nullptr) {
        std::lock_guard wlock(window_ref_mutex_);
        (void)ReleaseEngineNativeWindow(old_window);
    }
}

void DeviceEngine::NoteLifecycle(const std::string &event)
{
    bool wake = false;
    bool release_on_background = false;
    {
        std::lock_guard lock(mutex_);
        const bool was_background = (lifecycle_ == "background");
        lifecycle_ = event;
        if (event == "foreground" && was_background) {
            foreground_recovery_requested_ = true;
            config_dirty_.store(true, std::memory_order_release);
            if (mic_.requested && !mic_.active) {
                // Mint a fresh request generation on foreground return so ArkTS
                // re-runs full permission/session checks instead of reusing any
                // stale pre-background callback.
                ++mic_.request_gen;
            }
            wake = true;
        } else if (event == "background") {
            release_on_background = true;
            mic_vibe_standby_.store(false, std::memory_order_release);
            mic_host_ack_.store(false, std::memory_order_release);
            mic_rms_level_.store(0.0f, std::memory_order_release);
            ++mic_.request_gen;
            mic_.uplink_queue.clear();
            has_pending_mic_uplink_.store(false, std::memory_order_release);
            if (mic_.active) {
                protocol::MicControlMessage stop_msg{};
                stop_msg.command = protocol::MicControlCommand::Stop;
                stop_msg.flags = protocol::kMicControlFlagAck;
                stop_msg.sample_rate_hz = 48000;
                stop_msg.channels = 1;
                EnqueueMicControlLocked(stop_msg);
                wake = true;
            }
        }
    }
    if (release_on_background) {
        StopMicCaptureInternal();
        (void)SendInput(static_cast<std::uint8_t>(InputKind::Key), 0,
                        protocol::kKeyFlagReleaseAll, 0.0F, 0.0F, 0.0F, 0.0F, 0U);
        (void)SendInput(static_cast<std::uint8_t>(InputKind::TouchCancel), 0,
                        protocol::kInputFlagTrackpadSurface, 0.0F, 0.0F, 0.0F, 0.0F, 0U);
    }
    if (wake) {
        const int fd = wake_fd_.load(std::memory_order_acquire);
        if (fd >= 0) {
            const std::uint64_t value = 1;
            const ssize_t written = ::write(fd, &value, sizeof(value));
            (void)written;
        }
    }
}

void DeviceEngine::SetPreferredCodec(const std::string &codec)
{
    std::lock_guard lock(mutex_);
    if (codec == "hevc" || codec == "h264" || codec == "auto") {
        preferred_codec_ = codec;
    } else {
        preferred_codec_ = "auto";
    }
    OH_LOG_INFO(LOG_APP, "preferred codec set to %{public}s",
                preferred_codec_.c_str());
}

void DeviceEngine::SetPreferredRefreshHz(int encoded_hz)
{
    int normalized = 0;
    switch (encoded_hz) {
        case 60:
        case 5994:
        case 90:
        case 120:
        case 11988:
        case 144:
            normalized = encoded_hz;
            break;
        default:
            normalized = 0;
            break;
    }
    std::lock_guard lock(mutex_);
    preferred_refresh_hz_ = normalized;
    OH_LOG_INFO(LOG_APP, "preferred refresh set to %{public}s (raw=%{public}d)",
                normalized > 0
                    ? protocol::format_refresh_hz(
                          static_cast<std::uint16_t>(normalized))
                          .c_str()
                    : "auto",
                normalized);
}


void DeviceEngine::SetPreferredResolution(int width, int height)
{
    int norm_w = 0;
    int norm_h = 0;
    if (width > 0 && height > 0) {
        const bool portrait = height > width;
        int long_edge = std::clamp(std::max(width, height), 640, 3840) & ~1;
        int short_edge = std::clamp(std::min(width, height), 480, 2160) & ~1;
        if (short_edge > 0 &&
            static_cast<double>(long_edge) / static_cast<double>(short_edge) <= 3.5) {
            norm_w = portrait ? short_edge : long_edge;
            norm_h = portrait ? long_edge : short_edge;
        }
    }
    std::lock_guard lock(mutex_);
    preferred_width_ = norm_w;
    preferred_height_ = norm_h;
    OH_LOG_INFO(LOG_APP, "preferred resolution set to %{public}dx%{public}d",
                norm_w, norm_h);
}


void DeviceEngine::SetDisplayMetrics(int pixel_width, int pixel_height,
                                     int refresh_hz)
{
    const int long_edge = std::max(pixel_width, pixel_height);
    const int short_edge = std::min(pixel_width, pixel_height);
    if (long_edge < 640 || short_edge < 480) {
        return;
    }
    // Preserve requested orientation (landscape or portrait) and keep dimensions
    // even for 4:2:0 NV12 / HiDPI 2x compatibility.
    const int w = pixel_width & ~1;
    const int h = pixel_height & ~1;
    int hz = 60;
    if (refresh_hz >= 140) {
        hz = 144;
    } else if (refresh_hz >= 115) {
        hz = 120;
    } else if (refresh_hz >= 85) {
        hz = 90;
    }
    bool notify_display_hz = false;
    {
        std::lock_guard lock(mutex_);
        display_width_ = w;
        display_height_ = h;
        display_refresh_hz_ = hz;
        notify_display_hz = !active_stream_.has_value();
    }
    OH_LOG_INFO(LOG_APP, "device display metrics %{public}dx%{public}d@%{public}d",
                w, h, hz);
    if (notify_display_hz) {
        NotifyExpectedFrameRate(hz);
    }
}

void DeviceEngine::SetExpectedFrameRateCallback(
    ExpectedFrameRateCallback callback)
{
    std::lock_guard lock(frame_rate_cb_mutex_);
    expected_frame_rate_callback_ = std::move(callback);
}

void DeviceEngine::NotifyExpectedFrameRate(int refresh_hz) const
{
    ExpectedFrameRateCallback callback;
    {
        std::lock_guard lock(frame_rate_cb_mutex_);
        callback = expected_frame_rate_callback_;
    }
    if (callback) {
        callback(refresh_hz);
    }
}

CapabilitySet DeviceEngine::BuildDeviceCapabilities() const
{
    std::string codec;
    int width = 2800;
    int height = 1840;
    int refresh_hz = 120;
    int preferred_hz = 0;
    int pref_w = 0;
    int pref_h = 0;
    {
        std::lock_guard lock(mutex_);
        codec = preferred_codec_;
        width = display_width_;
        height = display_height_;
        refresh_hz = display_refresh_hz_;
        preferred_hz = preferred_refresh_hz_;
        pref_w = preferred_width_;
        pref_h = preferred_height_;
    }

    CapabilitySet capabilities;
    if (codec == "hevc") {
        capabilities.encoders = {VideoEncoder::Hevc};
    } else if (codec == "h264") {
        capabilities.encoders = {VideoEncoder::H264};
    } else {
        capabilities.encoders = {VideoEncoder::Hevc, VideoEncoder::H264};
    }
    if (CanUseHardwareMain10()) {
        const int dr_mode = dynamic_range_mode_.load(std::memory_order_acquire);
        if (dr_mode == 1 || dr_mode == 2) {
            capabilities.pixel_formats = {PixelFormat::P010, PixelFormat::Nv12};
        } else {
            capabilities.pixel_formats = {PixelFormat::Nv12, PixelFormat::P010};
        }
    } else {
        capabilities.pixel_formats = {PixelFormat::Nv12};
    }

    const bool has_custom = (pref_w > 0 && pref_h > 0);
    const auto target_w = static_cast<std::uint16_t>(has_custom ? pref_w : width);
    const auto target_h = static_cast<std::uint16_t>(has_custom ? pref_h : height);
    const auto native_w = static_cast<std::uint16_t>(width);
    const auto native_h = static_cast<std::uint16_t>(height);
    const bool target_portrait = target_h > target_w;
    const auto primary_hz = static_cast<std::uint16_t>(
        preferred_hz > 0 ? preferred_hz : refresh_hz);
    const double primary_fps = protocol::decode_refresh_hz(primary_hz);
    AppendResolutionUnique(capabilities.resolutions, target_w, target_h, primary_hz);
    if (primary_fps > 120.5) {
        AppendResolutionUnique(capabilities.resolutions, target_w, target_h, 120);
    }
    if (primary_fps > 90.5) {
        AppendResolutionUnique(capabilities.resolutions, target_w, target_h, 90);
    }
    if (primary_fps > 60.5) {
        AppendResolutionUnique(capabilities.resolutions, target_w, target_h, 60);
    }
    if (has_custom && (native_w != target_w || native_h != target_h)) {
        AppendResolutionUnique(capabilities.resolutions, native_w, native_h, primary_hz);
        AppendResolutionUnique(capabilities.resolutions, native_w, native_h, 60);
    }
    // Standard fallback presets matched to target orientation (capped at kMaxCapabilityItems = 8).
    if (target_portrait) {
        AppendResolutionUnique(capabilities.resolutions, 1840, 2800, 120);
        AppendResolutionUnique(capabilities.resolutions, 1840, 2800, 60);
        AppendResolutionUnique(capabilities.resolutions, 1280, 1920, 120);
        AppendResolutionUnique(capabilities.resolutions, 1280, 1920, 60);
        AppendResolutionUnique(capabilities.resolutions, 800, 1280, 60);
    } else {
        AppendResolutionUnique(capabilities.resolutions, 2800, 1840, 120);
        AppendResolutionUnique(capabilities.resolutions, 2800, 1840, 60);
        AppendResolutionUnique(capabilities.resolutions, 1920, 1280, 120);
        AppendResolutionUnique(capabilities.resolutions, 1920, 1280, 60);
        AppendResolutionUnique(capabilities.resolutions, 1280, 800, 60);
    }
    return capabilities;
}

bool DeviceEngine::SetWorkMode(int mode)
{
    if (mode != static_cast<int>(protocol::WorkMode::ExtendedDisplay) &&
        mode != static_cast<int>(protocol::WorkMode::KeyboardTrackpad) &&
        mode != static_cast<int>(protocol::WorkMode::MirrorDisplay) &&
        mode != static_cast<int>(protocol::WorkMode::DrawingTablet)) {
        return false;
    }
    desired_work_mode_.store(mode, std::memory_order_release);
    pending_work_mode_.store(mode, std::memory_order_release);
    {
        std::lock_guard lock(mutex_);
        if (work_mode_ != mode) {
            work_mode_ = mode;
            ResetReadinessStateLocked();
        }
    }
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(fd, &value, sizeof(value));
        (void)written;
    }
    OH_LOG_INFO(LOG_APP, "requested work mode=%{public}d", mode);
    return true;
}

bool DeviceEngine::SetStreamQuality(int preset, int max_bitrate_mbps)
{
    const int norm_preset = (preset == static_cast<int>(protocol::StreamQualityPreset::TextSharp))
                                ? static_cast<int>(protocol::StreamQualityPreset::TextSharp)
                                : static_cast<int>(protocol::StreamQualityPreset::Standard);
    const int norm_bitrate =
        max_bitrate_mbps <= 0 ? 0 : std::clamp(max_bitrate_mbps, 5, 120);
    stream_quality_preset_.store(norm_preset, std::memory_order_release);
    max_bitrate_mbps_.store(norm_bitrate, std::memory_order_release);
    quality_dirty_.store(true, std::memory_order_release);
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(fd, &value, sizeof(value));
        (void)written;
    }
    OH_LOG_INFO(LOG_APP, "requested stream quality preset=%{public}d maxBitrate=%{public}d",
                norm_preset, norm_bitrate);
    return true;
}

bool DeviceEngine::SetColorProfile(int color_mode)
{
    const int norm_mode = (color_mode == 1 || color_mode == 2) ? color_mode : 0;
    color_profile_mode_.store(norm_mode, std::memory_order_release);
    color_profile_dirty_.store(true, std::memory_order_release);
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(fd, &value, sizeof(value));
        (void)written;
    }
    OH_LOG_INFO(LOG_APP, "requested color profile mode=%{public}d", norm_mode);
    return true;
}

bool DeviceEngine::SetDynamicRangeMode(int dynamic_range_mode)
{
    const int norm_dr = (dynamic_range_mode == 1 || dynamic_range_mode == 2)
                            ? dynamic_range_mode
                            : 0;
    dynamic_range_mode_.store(norm_dr, std::memory_order_release);
    color_profile_dirty_.store(true, std::memory_order_release);
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(fd, &value, sizeof(value));
        (void)written;
    }
    OH_LOG_INFO(LOG_APP, "requested dynamic range mode=%{public}d", norm_dr);
    return true;
}

void DeviceEngine::EnqueueMicControlLocked(const protocol::MicControlMessage &msg)
{
    EnqueueMicControlMessageLocked(mic_, has_pending_mic_control_, msg);
}

void DeviceEngine::StopMicCaptureInternal()
{
    StopAndCleanupMicCapture(
        mutex_, mic_, has_pending_mic_uplink_, has_pending_mic_control_,
        [this] {
            const int fd = wake_fd_.load(std::memory_order_acquire);
            if (fd >= 0) {
                const std::uint64_t value = 1;
                const ssize_t written = ::write(fd, &value, sizeof(value));
                (void)written;
            }
        },
        /*clear_requested_and_notify_stopped=*/false);
}

void DeviceEngine::SetAudioPlaybackEnabled(bool enabled)
{
    const bool prev =
        audio_playback_enabled_.exchange(enabled, std::memory_order_acq_rel);
    if (prev != enabled) {
        const int fd = wake_fd_.load(std::memory_order_acquire);
        if (fd >= 0) {
            const std::uint64_t value = 1;
            const ssize_t written = ::write(fd, &value, sizeof(value));
            (void)written;
        }
        OH_LOG_INFO(LOG_APP, "audio playback enabled=%{public}d",
                    enabled ? 1 : 0);
    }
}

bool DeviceEngine::SetMicAecEnabled(bool enabled)
{
    const bool prev =
        mic_aec_enabled_.exchange(enabled, std::memory_order_acq_rel);
    if (prev == enabled) {
        return true;
    }
    OH_LOG_INFO(LOG_APP, "mic AEC/NS enabled=%{public}d", enabled ? 1 : 0);
    std::uint64_t sgen = 0;
    std::uint64_t rgen = 0;
    bool should_restart = false;
    {
        std::lock_guard lock(mutex_);
        if (running_.load(std::memory_order_acquire) &&
            session_state_ == "streaming" &&
            lifecycle_ != "background" &&
            mic_.requested && mic_.active) {
            ++mic_.request_gen;
            sgen = mic_.session_gen;
            rgen = mic_.request_gen;
            should_restart = true;
        }
    }
    if (!should_restart) {
        return true;
    }
    StopMicCaptureInternal();
    return StartMicCapture(sgen, rgen, enabled);
}

bool DeviceEngine::StartMicCapture(std::uint64_t expected_session_gen,
                                   std::uint64_t expected_request_gen,
                                   std::optional<bool> aec_enabled_override)
{
    if (aec_enabled_override.has_value()) {
        mic_aec_enabled_.store(*aec_enabled_override,
                               std::memory_order_release);
    }
    const bool use_aec_ns =
        mic_aec_enabled_.load(std::memory_order_acquire);
    MicCaptureHooks hooks;
    hooks.is_session_ready = [this]() {
        return running_.load(std::memory_order_acquire) &&
               session_state_ == "streaming";
    };
    hooks.is_background = [this]() {
        return lifecycle_ == "background";
    };
    hooks.wake_worker = [this]() {
        const int fd = wake_fd_.load(std::memory_order_acquire);
        if (fd >= 0) {
            const std::uint64_t value = 1;
            const ssize_t written = ::write(fd, &value, sizeof(value));
            (void)written;
        }
    };
    hooks.create_backend = [this, use_aec_ns]() -> std::unique_ptr<IMicCapturerBackend> {
        return std::make_unique<OhosMicCapturerBackend>(use_aec_ns, &mic_rms_level_);
    };
    const bool started = StartMicCaptureWithCleanup(
        mutex_, mic_, has_pending_mic_uplink_, has_pending_mic_control_, hooks,
        expected_session_gen, expected_request_gen);
    if (!started) {
        OH_LOG_ERROR(LOG_APP,
                     "StartMicCapture failed or invalidated; cleaned up mic state and notified host");
    }
    return started;
}

bool DeviceEngine::StopMicCapture()
{
    mic_vibe_standby_.store(false, std::memory_order_release);
    mic_host_ack_.store(false, std::memory_order_release);
    mic_rms_level_.store(0.0f, std::memory_order_release);
    {
        std::lock_guard lock(mutex_);
        ++mic_.request_gen;
        mic_.requested = false;
        mic_.muted = false;
        protocol::MicControlMessage stop_msg{};
        stop_msg.command = protocol::MicControlCommand::Stop;
        stop_msg.flags = protocol::kMicControlFlagAck;
        stop_msg.sample_rate_hz = 48000;
        stop_msg.channels = 1;
        EnqueueMicControlLocked(stop_msg);
    }
    StopMicCaptureInternal();
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(fd, &value, sizeof(value));
        (void)written;
    }
    return true;
}

bool DeviceEngine::SetMicLocalMuted(bool muted)
{
    if (muted) {
        mic_rms_level_.store(0.0f, std::memory_order_release);
    }
    {
        std::lock_guard lock(mutex_);
        mic_.muted = muted;
        if (mic_.capturer != nullptr) {
            mic_.capturer->SetMuted(muted);
        }
        if (muted) {
            mic_.uplink_queue.clear();
            has_pending_mic_uplink_.store(false, std::memory_order_release);
        }
        protocol::MicControlMessage msg{};
        msg.command = muted ? protocol::MicControlCommand::Mute
                            : protocol::MicControlCommand::Unmute;
        msg.flags = static_cast<std::uint8_t>(
            protocol::kMicControlFlagAck |
            (mic_.aec_ns_enabled ? protocol::kMicControlFlagAecNsEnabled : 0U));
        msg.sample_rate_hz = 48000;
        msg.channels = 1;
        EnqueueMicControlLocked(msg);
    }
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(fd, &value, sizeof(value));
        (void)written;
    }
    return true;
}

bool DeviceEngine::SetMicMuted(bool muted)
{
    return SetMicLocalMuted(muted);
}

bool DeviceEngine::RequestMicHotStandby(bool enabled)
{
    if (!enabled) {
        mic_vibe_standby_.store(false, std::memory_order_release);
        mic_driver_unavailable_.store(false, std::memory_order_release);
        mic_host_ack_.store(false, std::memory_order_release);
        mic_rms_level_.store(0.0f, std::memory_order_release);
        {
            std::lock_guard lock(mutex_);
            ++mic_.request_gen;
            mic_.requested = false;
            mic_.muted = false;
            mic_.uplink_queue.clear();
            has_pending_mic_uplink_.store(false, std::memory_order_release);
            protocol::MicControlMessage stop_msg{};
            stop_msg.command = protocol::MicControlCommand::Stop;
            stop_msg.flags = 0;
            stop_msg.sample_rate_hz = 48000;
            stop_msg.channels = 1;
            EnqueueMicControlLocked(stop_msg);
        }
        StopMicCaptureInternal();
        const int fd = wake_fd_.load(std::memory_order_acquire);
        if (fd >= 0) {
            const std::uint64_t value = 1;
            const ssize_t written = ::write(fd, &value, sizeof(value));
            (void)written;
        }
        return true;
    }

    if (!running_.load(std::memory_order_acquire)) {
        return false;
    }
    bool accepted = false;
    std::unique_ptr<IMicCapturerBackend> stale_capturer;
    {
        std::lock_guard lock(mutex_);
        if (session_state_ == "streaming" && lifecycle_ != "background") {
            mic_vibe_standby_.store(true, std::memory_order_release);
            mic_driver_unavailable_.store(false, std::memory_order_release);
            mic_host_ack_.store(false, std::memory_order_release);
            mic_rms_level_.store(0.0f, std::memory_order_release);
            mic_.uplink_queue.clear();
            has_pending_mic_uplink_.store(false, std::memory_order_release);
            if (!ReuseActiveMicCaptureLocked(
                    mic_, has_pending_mic_uplink_, /*muted=*/true)) {
                stale_capturer = DetachInvalidActiveCapturerLocked(mic_);
                mic_.requested = true;
                mic_.muted = true;
                ++mic_.request_gen;
                ++mic_.control_seq;
            }
            // Start host virtual mic stream immediately in muted warm standby
            // so zero ambient audio leaks before the user presses PTT.
            protocol::MicControlMessage start_msg{};
            start_msg.command = protocol::MicControlCommand::Start;
            start_msg.flags = 0;
            start_msg.sample_rate_hz = 48000;
            start_msg.channels = 1;
            EnqueueMicControlLocked(start_msg);

            protocol::MicControlMessage mute_msg{};
            mute_msg.command = protocol::MicControlCommand::Mute;
            mute_msg.flags = 0;
            mute_msg.sample_rate_hz = 48000;
            mute_msg.channels = 1;
            EnqueueMicControlLocked(mute_msg);
            accepted = true;
        }
    }
    if (stale_capturer != nullptr) {
        stale_capturer->Close();
    }
    if (accepted) {
        const int fd = wake_fd_.load(std::memory_order_acquire);
        if (fd >= 0) {
            const std::uint64_t value = 1;
            const ssize_t written = ::write(fd, &value, sizeof(value));
            (void)written;
        }
    }
    return accepted;
}

bool DeviceEngine::ReportMicPermissionDenied()
{
    mic_vibe_standby_.store(false, std::memory_order_release);
    mic_host_ack_.store(false, std::memory_order_release);
    mic_rms_level_.store(0.0f, std::memory_order_release);
    {
        std::lock_guard lock(mutex_);
        ++mic_.request_gen;
        mic_.requested = false;
        mic_.muted = false;
        protocol::MicControlMessage denied{};
        denied.command = protocol::MicControlCommand::StatusReport;
        denied.flags = protocol::kMicControlFlagPermissionDenied;
        denied.sample_rate_hz = 48000;
        denied.channels = 1;
        EnqueueMicControlLocked(denied);
    }
    StopMicCaptureInternal();
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(fd, &value, sizeof(value));
        (void)written;
    }
    return true;
}

bool DeviceEngine::SendTouchBarSubscribe(std::uint16_t feature_mask,
                                         std::uint8_t flags,
                                         std::uint8_t spectrum_hz,
                                         std::uint8_t spectrum_bands)
{
    protocol::TouchBarSubscribeMessage msg;
    msg.flags = flags;
    msg.feature_mask = feature_mask;
    msg.spectrum_hz = spectrum_hz;
    msg.spectrum_bands = spectrum_bands;
    msg.art_max_px = 64;
    msg.system_stats_hz = 1;
    const auto encoded = protocol::encode_touch_bar_subscribe(msg);
    if (!encoded) {
        return false;
    }
    {
        std::lock_guard lock(mutex_);
        if (touchbar_outbound_queue_.size() >= 32) {
            touchbar_outbound_queue_.pop_front();
        }
        touchbar_outbound_queue_.push_back(protocol::ReceivedTouchBarMessage{
            ControlOpcode::TouchBarSubscribe, encoded.value()});
        has_pending_touchbar_.store(true, std::memory_order_release);
    }
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(fd, &value, sizeof(value));
        (void)written;
    }
    return true;
}

bool DeviceEngine::SendTouchBarAction(std::uint8_t action_kind,
                                      std::int32_t param_i32,
                                      const std::string &payload)
{
    protocol::TouchBarActionMessage msg;
    msg.action_kind = static_cast<protocol::TouchBarActionKind>(action_kind);
    msg.flags = 0;
    msg.param_i32 = param_i32;
    msg.payload = payload;
    const auto encoded = protocol::encode_touch_bar_action(msg);
    if (!encoded) {
        return false;
    }
    {
        std::lock_guard lock(mutex_);
        if (touchbar_outbound_queue_.size() >= 32) {
            touchbar_outbound_queue_.pop_front();
        }
        touchbar_outbound_queue_.push_back(protocol::ReceivedTouchBarMessage{
            ControlOpcode::TouchBarAction, encoded.value()});
        has_pending_touchbar_.store(true, std::memory_order_release);
    }
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(fd, &value, sizeof(value));
        (void)written;
    }
    return true;
}

DeviceEngine::ClipboardSendStatus DeviceEngine::SendClipboardText(
    const std::string &utf8)
{
    if (utf8.empty()) {
        return ClipboardSendStatus::EmptyPayload;
    }
    if (utf8.size() > protocol::kClipboardMaxUtf8Bytes) {
        return ClipboardSendStatus::TooLarge;
    }
    if (!protocol::is_valid_utf8(utf8)) {
        return ClipboardSendStatus::InvalidUtf8;
    }
    {
        std::lock_guard lock(mutex_);
        if (!running_.load(std::memory_order_acquire) ||
            session_state_ != "streaming" || !clipboard_sync_negotiated_) {
            return ClipboardSendStatus::NotNegotiated;
        }
        if (clipboard_outbound_queue_.size() >= 16) {
            clipboard_outbound_queue_.pop_front();
        }
        clipboard_outbound_queue_.push_back(utf8);
        has_pending_clipboard_.store(true, std::memory_order_release);
    }
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(fd, &value, sizeof(value));
        (void)written;
    }
    return ClipboardSendStatus::Queued;
}

bool DeviceEngine::SendTextInput(const std::string &utf8)
{
    if (utf8.empty() || utf8.size() > protocol::kMaxTextInputBytes ||
        !protocol::is_valid_utf8(utf8)) {
        return false;
    }
    {
        std::lock_guard lock(mutex_);
        if (!running_.load(std::memory_order_acquire) ||
            session_state_ != "streaming" ||
            (host_capabilities_.input_capabilities & protocol::kInputCapTextInput) == 0) {
            return false;
        }
        if (text_input_outbound_queue_.size() >= 64) {
            text_input_outbound_queue_.pop_front();
            text_input_seq_queue_.pop_front();
        }
        text_input_outbound_queue_.push_back(utf8);
        text_input_seq_queue_.push_back(++next_outbound_input_seq_);
        has_pending_text_input_.store(true, std::memory_order_release);
    }
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(fd, &value, sizeof(value));
        (void)written;
    }
    return true;
}

void DeviceEngine::SetClipboardCallback(ClipboardCallback callback)
{
    std::deque<std::string> pending;
    {
        std::lock_guard lock(clipboard_cb_mutex_);
        clipboard_callback_ = std::move(callback);
        if (clipboard_callback_) {
            std::lock_guard state_lock(mutex_);
            pending.swap(clipboard_inbound_queue_);
        }
    }
    if (!pending.empty()) {
        ClipboardCallback cb;
        {
            std::lock_guard lock(clipboard_cb_mutex_);
            cb = clipboard_callback_;
        }
        if (cb) {
            for (const auto &text : pending) {
                cb(text);
            }
        }
    }
}

std::string DeviceEngine::TakeClipboardText()
{
    std::lock_guard lock(mutex_);
    if (clipboard_inbound_queue_.empty()) {
        return {};
    }
    std::string next = std::move(clipboard_inbound_queue_.front());
    clipboard_inbound_queue_.pop_front();
    return next;
}

bool DeviceEngine::SendInput(std::uint8_t kind, std::uint8_t pointer_id,
                             std::uint16_t flags, float x, float y, float dx,
                             float dy, std::uint32_t keycode)
{
    {
        std::lock_guard lock(mutex_);
        if (input_queue_.size() >= kMaxQueuedInput) {
            input_queue_.pop_front();
            input_seq_queue_.pop_front();
            ++input_events_rejected_;
        }
        InputEvent event;
        event.kind = static_cast<InputKind>(kind);
        event.pointer_id = pointer_id;
        event.flags = flags;
        event.x = x;
        event.y = y;
        event.dx = dx;
        event.dy = dy;
        event.keycode = keycode;
        event.timestamp_us = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count());
        input_queue_.push_back(event);
        input_seq_queue_.push_back(++next_outbound_input_seq_);
        has_pending_input_.store(true, std::memory_order_release);
    }
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(fd, &value, sizeof(value));
        (void)written;
    }
    return true;
}

void DeviceEngine::DrainOrderedInputAndText()
{
    if (!has_pending_input_.load(std::memory_order_acquire) &&
        !has_pending_text_input_.load(std::memory_order_acquire)) {
        return;
    }
    std::deque<InputEvent> pending_input;
    std::deque<std::uint64_t> pending_input_seqs;
    std::deque<std::string> pending_text;
    std::deque<std::uint64_t> pending_text_seqs;
    {
        std::lock_guard lock(mutex_);
        has_pending_input_.store(false, std::memory_order_release);
        has_pending_text_input_.store(false, std::memory_order_release);
        pending_input.swap(input_queue_);
        pending_input_seqs.swap(input_seq_queue_);
        pending_text.swap(text_input_outbound_queue_);
        pending_text_seqs.swap(text_input_seq_queue_);
    }
    std::uint64_t sent = 0;
    std::uint64_t rejected = 0;
    std::size_t in_idx = 0;
    std::size_t tx_idx = 0;
    while (in_idx < pending_input.size() && tx_idx < pending_text.size()) {
        const std::uint64_t in_seq =
            in_idx < pending_input_seqs.size() ? pending_input_seqs[in_idx] : 0;
        const std::uint64_t tx_seq =
            tx_idx < pending_text_seqs.size() ? pending_text_seqs[tx_idx] : 0;
        if (in_seq <= tx_seq) {
            if (session_ != nullptr &&
                session_->send_input(pending_input[in_idx++]) == SessionCommandStatus::Ok) {
                ++sent;
            } else {
                ++rejected;
            }
        } else {
            if (session_ != nullptr) {
                (void)session_->send_text_input(pending_text[tx_idx++]);
            } else {
                ++tx_idx;
            }
        }
    }
    while (in_idx < pending_input.size()) {
        if (session_ != nullptr &&
            session_->send_input(pending_input[in_idx++]) == SessionCommandStatus::Ok) {
            ++sent;
        } else {
            ++rejected;
        }
    }
    while (tx_idx < pending_text.size()) {
        if (session_ != nullptr) {
            (void)session_->send_text_input(pending_text[tx_idx++]);
        } else {
            ++tx_idx;
        }
    }
    if (sent > 0 || rejected > 0) {
        std::lock_guard lock(mutex_);
        input_events_sent_ += sent;
        input_events_rejected_ += rejected;
    }
}

bool DeviceEngine::SendPenInput(std::uint8_t phase, std::uint16_t flags,
                                float x, float y, float pressure,
                                float tilt_x, float tilt_y, float twist)
{
    {
        std::lock_guard lock(mutex_);
        if (pen_input_queue_.size() >= kMaxQueuedInput) {
            pen_input_queue_.pop_front();
            ++input_events_rejected_;
        }
        protocol::PenInputEvent event{};
        event.phase = static_cast<protocol::PenPhase>(phase);
        event.flags = flags;
        event.x = x;
        event.y = y;
        event.pressure = pressure;
        event.tilt_x = tilt_x;
        event.tilt_y = tilt_y;
        event.twist = twist;
        event.timestamp_us = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count());
        pen_input_queue_.push_back(event);
        has_pending_pen_input_.store(true, std::memory_order_release);
    }
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(fd, &value, sizeof(value));
        (void)written;
    }
    return true;
}

bool DeviceEngine::CommitProfile(const StreamProfile &profile,
                                 std::uint32_t config_id,
                                 std::uint32_t video_stream_id)
{
    std::lock_guard lock(mutex_);
    const std::uint64_t now_ns = SteadyNowNs();
    const bool stream_changed =
        !active_stream_.has_value() ||
        active_stream_->video_stream_id != video_stream_id;
    performance_diagnostics_.ObserveStream(video_stream_id, now_ns);
    if (stream_changed) {
        observed_recovery_id_ = 0;
        ResetReadinessStateLocked();
        render_stall_policy_.Reset(
            static_cast<std::int64_t>(now_ns / 1'000'000ULL),
            frames_received_,
            0,
            /*reset_consecutive=*/true);
    }
    if (active_stream_.has_value() &&
        (active_stream_->config_id != config_id ||
         active_stream_->video_stream_id != video_stream_id)) {
        previous_stream_ = active_stream_;
    }
    active_stream_ = protocol::NegotiatedStream{profile, config_id, video_stream_id};
    pending_profile_ = profile;
    profile_dirty_ = true;
    release_requested_ = false;
    config_dirty_.store(true, std::memory_order_release);
    return true;
}

void DeviceEngine::RollbackStream(std::uint32_t config_id,
                                  std::uint32_t video_stream_id)
{
    std::lock_guard lock(mutex_);
    if (!active_stream_.has_value() ||
        active_stream_->config_id != config_id ||
        active_stream_->video_stream_id != video_stream_id) {
        return;
    }
    if (previous_stream_.has_value()) {
        performance_diagnostics_.ObserveStream(
            previous_stream_->video_stream_id, SteadyNowNs());
        observed_recovery_id_ = 0;
        ResetReadinessStateLocked();
        active_stream_ = previous_stream_;
        previous_stream_.reset();
        pending_profile_ = active_stream_->profile;
        profile_dirty_ = true;
        release_requested_ = false;
        config_dirty_.store(true, std::memory_order_release);
    } else {
        performance_diagnostics_.ObserveStream(0, SteadyNowNs());
        observed_recovery_id_ = 0;
        ResetReadinessStateLocked();
        active_stream_.reset();
        pending_profile_.reset();
        profile_dirty_ = false;
        release_requested_ = true;
        config_dirty_.store(true, std::memory_order_release);
    }
}

void DeviceEngine::ReleaseDecoder(std::uint32_t config_id,
                                  std::uint32_t video_stream_id)
{
    std::lock_guard lock(mutex_);
    if (previous_stream_.has_value() &&
        previous_stream_->config_id == config_id &&
        previous_stream_->video_stream_id == video_stream_id) {
        previous_stream_.reset();
    }
    // During live reconfiguration (e.g. ExtendedDisplay <-> MirrorDisplay),
    // DeviceSession commits the new stream first and only releases the
    // previous stream when the first IDR of the new stream arrives. Ignore
    // releases for superseded stream IDs so the newly opened decoder stays alive.
    if (active_stream_.has_value() &&
        (active_stream_->config_id != config_id ||
         active_stream_->video_stream_id != video_stream_id)) {
        OH_LOG_INFO(LOG_APP,
                    "ignoring superseded release_stream config=%{public}u stream=%{public}u "
                    "(active config=%{public}u stream=%{public}u)",
                    config_id, video_stream_id,
                    active_stream_->config_id, active_stream_->video_stream_id);
        return;
    }
    performance_diagnostics_.ObserveStream(0, SteadyNowNs());
    observed_recovery_id_ = 0;
    ResetReadinessStateLocked();
    active_stream_.reset();
    previous_stream_.reset();
    pending_profile_.reset();
    profile_dirty_ = false;
    release_requested_ = true;
    config_dirty_.store(true, std::memory_order_release);
}

void DeviceEngine::CloseAndResetDecoder()
{
    std::shared_ptr<VideoDecoder> old_decoder;
    {
        std::lock_guard lock(mutex_);
        old_decoder = std::move(decoder_);
    }
    if (old_decoder != nullptr) {
        old_decoder->Close();
    }
}

bool DeviceEngine::EnsureDecoder()
{
    std::optional<StreamProfile> profile;
    std::uint32_t target_stream_id = 0;
    void *window = nullptr;
    std::uint32_t window_surface_gen = 0;
    bool is_lan_transport = false;
    std::shared_ptr<VideoDecoder> old_dec;
    {
        std::lock_guard lock(mutex_);
        surface_dirty_ = false;
        if (!profile_dirty_ && decoder_ != nullptr) {
            return true;
        }
        profile = pending_profile_;
        target_stream_id = active_stream_.has_value() ? active_stream_->video_stream_id : 0;
        window = native_window_;
        window_surface_gen = surface_generation_.load(std::memory_order_acquire);
        if (window != nullptr) {
            std::lock_guard wlock(window_ref_mutex_);
            (void)RetainEngineNativeWindow(window);
        }
        is_lan_transport = (transport_kind_ == TransportKind::Lan);
        old_dec = std::move(decoder_);
        decoder_stream_id_ = 0;
        decoder_surface_generation_ = 0;
    }
    if (old_dec != nullptr) {
        old_dec->Close();
        old_dec.reset();
    }
    if (!profile.has_value()) {
        if (window != nullptr) {
            std::lock_guard wlock(window_ref_mutex_);
            (void)ReleaseEngineNativeWindow(window);
        }
        return false;
    }

    DecoderConfig config;
    config.mime = profile->encoder == VideoEncoder::Hevc
                      ? OH_AVCODEC_MIMETYPE_VIDEO_HEVC
                      : OH_AVCODEC_MIMETYPE_VIDEO_AVC;
    config.width = profile->resolution.width;
    config.height = profile->resolution.height;
    config.frame_rate = protocol::decode_refresh_hz(profile->resolution.refresh_hz);
    config.is_10bit = (profile->pixel_format == PixelFormat::P010);
    config.dynamic_range_mode = active_dynamic_range_.load(std::memory_order_acquire);

    auto dec = std::make_shared<VideoDecoder>(wake_fd_.load(std::memory_order_acquire));
    dec->SetColorProfileState(
        active_color_profile_.load(std::memory_order_acquire),
        config.dynamic_range_mode,
        config.is_10bit);
    const bool ok = dec->Open(config, window, is_lan_transport);
    if (window != nullptr) {
        std::lock_guard wlock(window_ref_mutex_);
        (void)ReleaseEngineNativeWindow(window);
    }
    {
        std::lock_guard lock(mutex_);
        profile_dirty_ = false;
        if (ok) {
            decoder_ = dec;
            decoder_stream_id_ = target_stream_id;
            decoder_surface_generation_ = window_surface_gen;
            decoder_is_10bit_ = config.is_10bit;
            ++decoder_opens_;
            active_codec_ = profile->encoder == VideoEncoder::Hevc ? "HEVC" : "H.264";
            active_pixel_format_ = config.is_10bit ? "p010" : "nv12";
            active_resolution_ =
                std::to_string(config.width) + "x" +
                std::to_string(config.height) + "@" +
                protocol::format_refresh_hz(profile->resolution.refresh_hz);
            negotiated_ = std::string(config.mime) + " " + active_resolution_;
        } else {
            last_error_ = dec->last_error();
        }
    }
    if (ok) {
        NotifyExpectedFrameRate(static_cast<int>(std::lround(config.frame_rate)));
    }
    if (ok && is_lan_transport && dec != nullptr) {
        const std::int64_t open_now_ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count();
        lan_recovery_coordinator_.OnDecoderOpened(target_stream_id, open_now_ns);
        dec->sync_idr_throttle_anchor(
            lan_recovery_coordinator_.throttle_anchor_ns());
    }
    if (!ok && config.is_10bit && window != nullptr) {
        TriggerRuntimeMain10Fallback("p010_decoder_open_failed");
    }
    return ok;
}

void DeviceEngine::ObserveRecoveryId(
    platform::RecoveryRequestSource source, std::uint64_t now_ns)
{
    if (session_ == nullptr || session_->state() != SessionState::Streaming) {
        return;
    }
    const std::optional<std::uint32_t> recovery_id = session_->recovery_id();
    if (!recovery_id.has_value() || *recovery_id == 0 ||
        *recovery_id == observed_recovery_id_) {
        return;
    }
    observed_recovery_id_ = *recovery_id;
    std::lock_guard lock(mutex_);
    performance_diagnostics_.ObserveRecoveryRequest(source, *recovery_id,
                                                     now_ns);
}

void DeviceEngine::ObserveAutoRecovery(
    platform::RecoveryRequestSource source, std::uint64_t now_ns)
{
    ObserveRecoveryId(source, now_ns);
}

void DeviceEngine::RequestIdrForObservation(
    platform::RecoveryRequestSource source)
{
    if (session_ == nullptr || session_->state() != SessionState::Streaming) {
        return;
    }
    const std::uint64_t now_ns = SteadyNowNs();
    const SessionCommandStatus status = session_->request_idr();
    if (status == SessionCommandStatus::Ok) {
        ObserveRecoveryId(source, now_ns);
    } else if (status == SessionCommandStatus::Duplicate ||
               status == SessionCommandStatus::InvalidState) {
        std::lock_guard lock(mutex_);
        ++session_idr_rejects_;
    }
}

void DeviceEngine::NoteDisconnectForObservation(std::string reason)
{
    if (stop_requested_.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard lock(mutex_);
    if (stop_requested_.load(std::memory_order_acquire)) {
        return;
    }
    performance_diagnostics_.NoteDisconnect(
        std::move(reason), performance_generation_, performance_generation_,
        UnixNowMs());
}

void DeviceEngine::ObservePerformance(
    std::uint64_t now_ns, const VideoDecoder::Stats &decoder_stats,
    std::uint64_t session_rx_bytes,
    const platform::LanClientStats *lan_stats)
{
    std::lock_guard lock(mutex_);
    const std::uint64_t active_stream_id =
        active_stream_.has_value() ? active_stream_->video_stream_id : 0;
    if (performance_diagnostics_.video_stream_id() != active_stream_id) {
        performance_diagnostics_.ObserveStream(active_stream_id, now_ns);
        observed_recovery_id_ = 0;
    }
    const int max_bitrate_mbps =
        std::max(0, max_bitrate_mbps_.load(std::memory_order_acquire));
    performance_diagnostics_.ObserveTargetBitrateKbps(
        static_cast<std::uint32_t>(max_bitrate_mbps) * 1000U);
    const std::uint64_t idr_reject_total =
        session_idr_rejects_ + decoder_stats.idr_cooldown_rejects;
    performance_diagnostics_.ObserveReceive(frames_transport_received_, now_ns);
    performance_diagnostics_.ObserveSubmit(decoder_stats.frames_submitted,
                                           now_ns);
    performance_diagnostics_.ObserveRender(decoder_stats.frames_rendered,
                                           now_ns);
    performance_diagnostics_.ObserveKeyframes(
        decoder_stats.keyframes_rendered, now_ns);
    performance_diagnostics_.ObserveMftCongestion(0, now_ns);
    performance_diagnostics_.ObserveIdrReject(idr_reject_total, now_ns);
    if (lan_stats != nullptr) {
        performance_diagnostics_.ObserveUnrecoverable(
            lan_stats->unrecoverable_frames, now_ns);
        performance_diagnostics_.ObserveUdpBytes(
            lan_stats->udp_bytes_received,
            lan_stats->udp_data_bytes_received,
            lan_stats->udp_fec_bytes_received, now_ns);
        performance_diagnostics_.ObserveUdpDatagrams(
            lan_stats->udp_datagrams_received,
            lan_stats->udp_datagrams_accepted);
        performance_diagnostics_.ObserveTcpBytes(
            tcp_video_payload_bytes_,
            lan_stats->tcp_total_bytes_received,
            lan_stats->tcp_fallback_frames, now_ns);
        performance_diagnostics_.ObserveLanBitrateKbps(
            lan_stats->rx_bitrate_kbps);
        performance_diagnostics_.ObserveMeasuredRxBytes(
            lan_stats->tcp_total_bytes_received +
                lan_stats->udp_bytes_received,
            now_ns);
    } else {
        performance_diagnostics_.ObserveUnrecoverable(0, now_ns);
        performance_diagnostics_.ObserveUdpBytes(0, 0, 0, now_ns);
        performance_diagnostics_.ObserveUdpDatagrams(0, 0);
        performance_diagnostics_.ObserveTcpBytes(0, 0, 0, now_ns);
        performance_diagnostics_.ObserveLanBitrateKbps(0);
        performance_diagnostics_.ObserveMeasuredRxBytes(session_rx_bytes,
                                                          now_ns);
    }
    DecoderJitterSnapshot jitter_snap{};
    jitter_snap.push_avg_gap_ms = decoder_stats.push_avg_gap_ms;
    jitter_snap.push_max_gap_ms = decoder_stats.push_max_gap_ms;
    jitter_snap.out_min_gap_ms = decoder_stats.out_min_gap_ms;
    jitter_snap.out_avg_gap_ms = decoder_stats.out_avg_gap_ms;
    jitter_snap.out_max_gap_ms = decoder_stats.out_max_gap_ms;
    jitter_snap.frames_5s = decoder_stats.frames_5s;
    jitter_snap.push_jitter_2x_frames = decoder_stats.push_jitter_2x_frames;
    jitter_snap.push_jitter_3x_frames = decoder_stats.push_jitter_3x_frames;
    jitter_snap.out_jitter_2x_frames = decoder_stats.out_jitter_2x_frames;
    jitter_snap.out_jitter_3x_frames = decoder_stats.out_jitter_3x_frames;
    jitter_snap.queue_wait_avg_ms = decoder_stats.queue_wait_avg_ms;
    jitter_snap.queue_wait_max_ms = decoder_stats.queue_wait_max_ms;
    jitter_snap.queue_depth_max = decoder_stats.queue_depth_max;
    jitter_snap.win_push_max_gap_ms = decoder_stats.win_push_max_gap_ms;
    jitter_snap.win_out_min_gap_ms = decoder_stats.win_out_min_gap_ms;
    jitter_snap.win_out_avg_gap_ms = decoder_stats.win_out_avg_gap_ms;
    jitter_snap.win_out_max_gap_ms = decoder_stats.win_out_max_gap_ms;
    jitter_snap.win_frames = decoder_stats.win_frames;
    jitter_snap.win_push_jitter_2x_frames = decoder_stats.win_push_jitter_2x_frames;
    jitter_snap.win_push_jitter_3x_frames = decoder_stats.win_push_jitter_3x_frames;
    jitter_snap.win_out_jitter_2x_frames = decoder_stats.win_out_jitter_2x_frames;
    jitter_snap.win_out_jitter_3x_frames = decoder_stats.win_out_jitter_3x_frames;
    jitter_snap.win_queue_wait_max_ms = decoder_stats.win_queue_wait_max_ms;
    performance_diagnostics_.ObserveDecoderJitter(jitter_snap);
    performance_diagnostics_.ObserveDecoderObservationCounters(
        decoder_stats.idr_wait_rejects,
        decoder_stats.queue_overflow_drops,
        decoder_stats.keyframe_superseded_drops, now_ns);
}

// COMMIT can arrive before the XComponent surface exists (AOA re-enumeration
// moves the Ability to the background). When the window shows up later the
// decoder is reopened against it instead of staying surface-less forever.
void DeviceEngine::ApplyPendingSurface()
{
    bool dirty = false;
    void *window = nullptr;
    {
        std::lock_guard lock(mutex_);
        dirty = surface_dirty_;
        window = native_window_;
    }
    if (!dirty) {
        return;
    }
    if (decoder_ == nullptr) {
        std::lock_guard lock(mutex_);
        surface_dirty_ = false;
        return;
    }
    if (window == nullptr) {
        if (decoder_->surface_attached()) {
            // The surface is gone: freeze on the last frame and reopen later.
            CloseAndResetDecoder();
            std::lock_guard lock(mutex_);
            performance_diagnostics_.ObserveDecoderRebuild(
                session_idr_rejects_, SteadyNowNs());
            profile_dirty_ = true;
            surface_dirty_ = false;
        } else {
            std::lock_guard lock(mutex_);
            surface_dirty_ = false;
        }
        return;
    }
    if (decoder_->surface_attached() && decoder_->attached_window() == window) {
        std::lock_guard lock(mutex_);
        surface_dirty_ = false;
        return;
    }
    CloseAndResetDecoder();
    {
        std::lock_guard lock(mutex_);
        performance_diagnostics_.ObserveDecoderRebuild(
            session_idr_rejects_, SteadyNowNs());
        profile_dirty_ = true;
        surface_dirty_ = false;
    }
    const bool opened = EnsureDecoder();
    if (opened && session_ != nullptr &&
        session_->state() == SessionState::Streaming) {
        bool is_lan_transport = false;
        {
            std::lock_guard lock(mutex_);
            is_lan_transport = (transport_kind_ == TransportKind::Lan);
        }
        if (is_lan_transport) {
            const std::int64_t now_ns =
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now().time_since_epoch())
                    .count();
            const IdrRequestResult res = RequestLanIdrIfAllowed(
                now_ns, "surface_attach",
                platform::RecoveryRequestSource::ForegroundResume);
            if (decoder_ != nullptr) {
                decoder_->complete_keyframe_request(
                    now_ns, res,
                    platform::RecoveryRequestSource::ForegroundResume);
            }
        } else {
            RequestIdrForObservation(
                platform::RecoveryRequestSource::ForegroundResume);
        }
    }
    OH_LOG_INFO(LOG_APP, "decoder attached to late surface");
}

void DeviceEngine::RecoverDecoder(const char *reason)
{
    if (session_ == nullptr || session_->state() != SessionState::Streaming) {
        pending_decoder_recovery_ = false;
        pending_decoder_recovery_reason_ = nullptr;
        return;
    }
    const auto rebuild_start = std::chrono::steady_clock::now();
    if (last_decoder_recovery_.time_since_epoch().count() != 0 &&
        rebuild_start - last_decoder_recovery_ < kDecoderRecoveryCooldown) {
        pending_decoder_recovery_ = true;
        pending_decoder_recovery_reason_ = reason;
        return;
    }
    void *window = nullptr;
    bool has_profile = false;
    bool is_lan_transport = false;
    {
        std::lock_guard lock(mutex_);
        window = native_window_;
        has_profile = pending_profile_.has_value();
        is_lan_transport = (transport_kind_ == TransportKind::Lan);
    }
    if (window == nullptr || !has_profile) {
        pending_decoder_recovery_ = true;
        pending_decoder_recovery_reason_ = reason;
        return;
    }

    pending_decoder_recovery_ = false;
    pending_decoder_recovery_reason_ = nullptr;
    last_decoder_recovery_ = rebuild_start;
    const bool was_10bit = decoder_is_10bit_;
    const std::uint64_t rendered_before =
        decoder_ != nullptr ? decoder_->stats().frames_rendered : 0;
    if (decoder_ != nullptr) {
        CloseAndResetDecoder();
        std::lock_guard lock(mutex_);
        performance_diagnostics_.ObserveDecoderRebuild(
            session_idr_rejects_, SteadyNowNs());
    }
    if (was_10bit && rendered_before == 0) {
        TriggerRuntimeMain10Fallback(reason != nullptr ? reason : "p010_decode_error");
        return;
    }
    {
        std::lock_guard lock(mutex_);
        profile_dirty_ = true;
        ++decoder_recoveries_;
    }
    const platform::RecoveryRequestSource obs_source =
        MapDecoderRecoveryReason(reason);
    bool ok = false;
    if (is_lan_transport) {
        const char *idr_source =
            reason != nullptr ? reason : "decoder_recovery";
        const auto outcome = ExecuteLanDecoderRebuild(
            lan_stall_watchdog_,
            []() -> std::int64_t {
                return std::chrono::duration_cast<std::chrono::nanoseconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                    .count();
            },
            [this]() { return EnsureDecoder(); },
            [this]() {
                return session_ != nullptr &&
                       session_->state() == SessionState::Streaming;
            },
            [this, idr_source, obs_source](std::int64_t idr_now_ns) {
                return RequestLanIdrIfAllowed(idr_now_ns, idr_source,
                                              obs_source);
            },
            [this, obs_source](std::int64_t idr_now_ns, IdrRequestResult res) {
                if (decoder_ != nullptr) {
                    decoder_->complete_keyframe_request(idr_now_ns, res,
                                                        obs_source);
                }
            });
        ok = outcome.reopened;
        const std::uint64_t rendered_after =
            decoder_ != nullptr ? decoder_->stats().frames_rendered : 0;
        const std::int64_t post_now_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count();
        render_stall_policy_.Reset(
            post_now_ms, frames_received_, rendered_after,
            /*reset_consecutive=*/false);
        lan_last_rendered_seen_ = rendered_after;
    } else {
        ok = EnsureDecoder();
        const std::uint64_t rendered_after =
            decoder_ != nullptr ? decoder_->stats().frames_rendered : 0;
        const std::int64_t post_now_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                rebuild_start.time_since_epoch())
                .count();
        render_stall_policy_.Reset(
            post_now_ms, frames_received_, rendered_after,
            /*reset_consecutive=*/false);
        if (ok && session_ != nullptr &&
            session_->state() == SessionState::Streaming) {
            RequestIdrForObservation(obs_source);
        }
    }
    OH_LOG_WARN(LOG_APP,
                "decoder recovery finished reason=%{public}s ok=%{public}d "
                "recoveries=%{public}llu",
                reason != nullptr ? reason : "unknown", ok ? 1 : 0,
                static_cast<unsigned long long>(decoder_recoveries_));
}

IdrRequestResult DeviceEngine::RequestLanIdrIfAllowed(
    std::int64_t now_ns, const char *source,
    platform::RecoveryRequestSource obs_source)
{
    const bool is_streaming =
        session_ != nullptr && session_->state() == SessionState::Streaming;
    const bool recovery_gated =
        session_ != nullptr && session_->recovery_gated();
    const std::optional<std::uint32_t> recovery_id =
        session_ != nullptr ? session_->recovery_id() : std::nullopt;
    const LanIdrAccountingOutcome accounting = ExecuteLanIdrRequestWithAccounting(
        lan_recovery_coordinator_, now_ns, is_streaming, recovery_gated,
        recovery_id, obs_source,
        [this]() -> IdrRequestResult {
            const SessionCommandStatus status = session_->request_idr();
            switch (status) {
                case SessionCommandStatus::Ok:
                    return IdrRequestResult::Accepted;
                case SessionCommandStatus::Duplicate:
                    return IdrRequestResult::Duplicate;
                case SessionCommandStatus::InvalidState:
                default:
                    return IdrRequestResult::InvalidState;
            }
        },
        [this]() -> std::optional<std::uint32_t> {
            return session_ != nullptr ? session_->recovery_id() : std::nullopt;
        },
        [this](platform::RecoveryRequestSource src, std::uint32_t rec_id,
               std::uint64_t ts_ns) -> bool {
            if (rec_id == 0 || rec_id == observed_recovery_id_) {
                return false;
            }
            observed_recovery_id_ = rec_id;
            std::lock_guard lock(mutex_);
            performance_diagnostics_.ObserveRecoveryRequest(src, rec_id, ts_ns);
            return true;
        },
        [this]() {
            std::lock_guard lock(mutex_);
            ++session_idr_rejects_;
        });
    if (accounting.request.should_log) {
        OH_LOG_INFO(LOG_APP,
                    "LAN IDR attempt source=%{public}s result=%{public}u",
                    source != nullptr ? source : "unknown",
                    static_cast<unsigned>(accounting.request.result));
    }
    return accounting.request.result;
}

void DeviceEngine::TriggerRuntimeMain10Fallback(const char *reason)
{
    const bool already = runtime_main10_fallback_.exchange(true, std::memory_order_acq_rel);
    hdr_fallback_8bit_.store(true, std::memory_order_release);
    color_profile_dirty_.store(true, std::memory_order_release);
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(fd, &value, sizeof(value));
        (void)written;
    }
    if (!already) {
        OH_LOG_WARN(LOG_APP,
                    "runtime P010 Main10 fallback latched reason=%{public}s; requesting 8-bit NV12",
                    reason != nullptr ? reason : "unknown");
    }
}

void DeviceEngine::ResetReadinessStateLocked()
{
    readiness_work_mode_ = 0;
    readiness_stream_id_ = 0;
    readiness_surface_generation_ = 0;
    readiness_packets_received_ = false;
    readiness_highest_stage_ = 0;
    readiness_has_emitted_ = false;
}

void DeviceEngine::NoteReadinessPacketReceived(std::uint32_t stream_id)
{
    std::lock_guard lock(mutex_);
    if (!active_stream_.has_value() ||
        active_stream_->video_stream_id != stream_id) {
        return;
    }
    if (work_mode_ != static_cast<int>(protocol::WorkMode::ExtendedDisplay) &&
        work_mode_ != static_cast<int>(protocol::WorkMode::MirrorDisplay)) {
        return;
    }
    const std::uint32_t cur_surface_gen =
        surface_generation_.load(std::memory_order_acquire);
    if (readiness_work_mode_ != work_mode_ ||
        readiness_stream_id_ != stream_id ||
        readiness_surface_generation_ != cur_surface_gen) {
        ResetReadinessStateLocked();
        readiness_work_mode_ = work_mode_;
        readiness_stream_id_ = stream_id;
        readiness_surface_generation_ = cur_surface_gen;
    }
    readiness_packets_received_ = true;
}

void DeviceEngine::UpdateSessionReadiness(
    const VideoDecoder::Stats &decoder_stats)
{
    if (session_ == nullptr ||
        !session_->readiness_feedback_negotiated() ||
        session_->state() != SessionState::Streaming ||
        !session_->negotiated_stream().has_value()) {
        return;
    }
    const protocol::WorkMode wm = session_->work_mode();
    const int wm_int = static_cast<int>(wm);
    const bool is_video_mode =
        wm == protocol::WorkMode::ExtendedDisplay ||
        wm == protocol::WorkMode::MirrorDisplay;
    const bool is_input_mode =
        wm == protocol::WorkMode::KeyboardTrackpad ||
        wm == protocol::WorkMode::DrawingTablet;
    if (!is_video_mode && !is_input_mode) {
        return;
    }
    const auto neg = *session_->negotiated_stream();
    const std::uint32_t cur_surface_gen =
        surface_generation_.load(std::memory_order_acquire);

    std::vector<protocol::SessionReadinessMessage> pending;
    {
        std::lock_guard lock(mutex_);
        const std::uint32_t expected_stream_id =
            is_video_mode
                ? (active_stream_.has_value() ? active_stream_->video_stream_id
                                              : neg.video_stream_id)
                : 0U;
        if (readiness_work_mode_ != wm_int ||
            readiness_stream_id_ != expected_stream_id ||
            readiness_surface_generation_ != cur_surface_gen) {
            ResetReadinessStateLocked();
            readiness_work_mode_ = wm_int;
            readiness_stream_id_ = expected_stream_id;
            readiness_surface_generation_ = cur_surface_gen;
        }
        auto maybe_queue = [&](protocol::ReadinessStage stage,
                               std::uint8_t flags,
                               std::uint8_t current_highest,
                               bool current_emitted) {
            const std::uint8_t stage_val = static_cast<std::uint8_t>(stage);
            if (current_emitted && stage_val <= current_highest) {
                return std::pair<std::uint8_t, bool>{current_highest, current_emitted};
            }
            protocol::SessionReadinessMessage msg;
            msg.version = protocol::kSessionReadinessEncodingVersion;
            msg.work_mode = wm;
            msg.stage = stage;
            msg.flags = flags;
            msg.video_stream_id = expected_stream_id;
            msg.surface_generation = cur_surface_gen;
            msg.config_generation = neg.config_id;
            msg.reason_code = 0;
            pending.push_back(msg);
            return std::pair<std::uint8_t, bool>{stage_val, true};
        };

        std::uint8_t highest = readiness_highest_stage_;
        bool emitted = readiness_has_emitted_;
        if (is_input_mode) {
            std::tie(highest, emitted) = maybe_queue(
                protocol::ReadinessStage::InputChannelReady, 0U,
                highest, emitted);
        } else {
            const bool decoder_matches =
                decoder_ != nullptr &&
                decoder_->surface_attached() &&
                decoder_stream_id_ == expected_stream_id &&
                decoder_surface_generation_ == cur_surface_gen;
            const bool saw_rendered =
                decoder_matches && decoder_stats.frames_rendered > 0;
            const bool saw_decoded =
                decoder_matches &&
                (decoder_stats.output_callbacks > 0 || saw_rendered);
            const bool saw_packets =
                readiness_packets_received_ || saw_decoded;
            if (saw_packets) {
                std::tie(highest, emitted) = maybe_queue(
                    protocol::ReadinessStage::PacketsReceived,
                    protocol::kReadinessFlagVideoMode, highest, emitted);
            }
            if (saw_decoded) {
                std::tie(highest, emitted) = maybe_queue(
                    protocol::ReadinessStage::DecodedOutput,
                    protocol::kReadinessFlagVideoMode, highest, emitted);
            }
            if (saw_rendered) {
                std::tie(highest, emitted) = maybe_queue(
                    protocol::ReadinessStage::RenderCommitted,
                    protocol::kReadinessFlagVideoMode, highest, emitted);
            }
        }
    }

    for (const auto &msg : pending) {
        if (session_->send_session_readiness(msg) !=
            protocol::SessionCommandStatus::Ok) {
            break;
        }
        std::lock_guard lock(mutex_);
        if (readiness_work_mode_ == wm_int &&
            readiness_surface_generation_ == cur_surface_gen &&
            readiness_stream_id_ == msg.video_stream_id) {
            const std::uint8_t stage_val = static_cast<std::uint8_t>(msg.stage);
            if (!readiness_has_emitted_ || stage_val > readiness_highest_stage_) {
                readiness_highest_stage_ = stage_val;
                readiness_has_emitted_ = true;
            }
        }
    }
}

void DeviceEngine::DrainVideo()
{
    if (session_ == nullptr || decoder_ == nullptr) {
        return;
    }
    auto frames = session_->take_video_frames();
    // A paused stream keeps the last rendered frame on screen: the frames that
    // keep arriving are consumed from the session but never pushed, otherwise
    // the surface would keep advancing while the host believes it is frozen.
    std::uint32_t expected_stream_id = 0;
    {
        std::lock_guard lock(mutex_);
        expected_stream_id = decoder_stream_id_;
    }
    const bool paused = session_->state() == SessionState::Paused;
    std::uint64_t batch_transport_rx = 0;
    std::uint64_t batch_rx = 0;
    std::uint64_t batch_dropped = 0;
    std::vector<std::pair<std::uint32_t, std::uint64_t>> completed_recoveries;
    for (auto &frame : frames) {
        if (paused ||
            (expected_stream_id != 0 &&
             frame.header.video_stream_id != expected_stream_id)) {
            ++batch_transport_rx;
            ++batch_dropped;
            continue;
        }
        const bool keyframe =
            (frame.header.flags & protocol::kFlagKeyFrame) != 0;
        const std::optional<std::uint32_t> recovery_id = frame.recovery_id;
        NoteReadinessPacketReceived(frame.header.video_stream_id);
        if (decoder_->Push(std::move(frame.payload),
                           static_cast<std::int64_t>(frame.header.timestamp_us),
                           keyframe)) {
            ++batch_transport_rx;
            ++batch_rx;
            if (recovery_id.has_value()) {
                completed_recoveries.emplace_back(*recovery_id, SteadyNowNs());
            }
        } else {
            ++batch_transport_rx;
            ++batch_dropped;
        }
    }
    if (batch_transport_rx > 0 || !completed_recoveries.empty()) {
        std::lock_guard lock(mutex_);
        frames_transport_received_ += batch_transport_rx;
        frames_received_ += batch_rx;
        frames_dropped_ += batch_dropped;
        for (const auto &[rid, done_ns] : completed_recoveries) {
            performance_diagnostics_.ObserveRecoveryCompletion(rid, done_ns);
        }
    }
    if (decoder_->consume_keyframe_request() &&
        session_->state() == SessionState::Streaming) {
        RequestIdrForObservation(platform::RecoveryRequestSource::QueueOverflow);
    }
}

void DeviceEngine::DrainAudio(platform::LanClientSession *lan_client)
{
    if (session_ == nullptr) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const bool is_lan = audio_is_lan_.load(std::memory_order_acquire);
    const bool udp_audio_active =
        lan_client != nullptr && lan_client->udp_audio_active();
    auto apply_transport_suffix = [&](AudioDiagnostics &diag) {
        if (is_lan && lan_client != nullptr && diag.is_open &&
            !diag.mode.empty()) {
            diag.mode += udp_audio_active ? " · UDP" : " · TCP";
        }
    };
    auto frames = session_->take_audio_frames();
    if (lan_client != nullptr) {
        auto udp_frames = lan_client->take_udp_audio_frames();
        if (!udp_frames.empty()) {
            if (frames.empty()) {
                frames = std::move(udp_frames);
            } else {
                frames.reserve(frames.size() + udp_frames.size());
                for (auto &frame : udp_frames) {
                    frames.push_back(std::move(frame));
                }
            }
        }
    }
    if (session_->state() == SessionState::Paused ||
        !audio_playback_enabled_.load(std::memory_order_acquire)) {
        if (audio_player_ != nullptr) {
            audio_player_->Close();
            audio_player_.reset();
        }
        last_audio_frame_at_ = {};
        std::lock_guard lock(mutex_);
        audio_active_ = false;
        audio_diag_ = AudioDiagnostics{};
        return;
    }
    if (frames.empty()) {
        if (audio_player_ != nullptr && audio_player_->IsOpen() &&
            last_audio_frame_at_.time_since_epoch().count() != 0 &&
            (now - last_audio_frame_at_) >= std::chrono::milliseconds(3000)) {
            audio_player_->Close();
            audio_player_.reset();
            last_audio_frame_at_ = {};
            std::lock_guard lock(mutex_);
            audio_active_ = false;
            audio_diag_ = AudioDiagnostics{};
            return;
        }
        if (audio_player_ != nullptr) {
            audio_player_->SetTransportMode(is_lan);
            auto diag = audio_player_->Diagnostics();
            apply_transport_suffix(diag);
            std::lock_guard lock(mutex_);
            audio_diag_ = diag;
        }
        return;
    }
    bool pushed_any = false;
    for (const auto &received : frames) {
        if (received.frame.codec != protocol::AudioCodec::PcmS16Le ||
            received.frame.data.empty()) {
            continue;
        }
        if (audio_player_ == nullptr) {
            audio_player_ = std::make_unique<AudioPlayer>();
        }
        audio_player_->SetTransportMode(is_lan);
        if (!audio_player_->IsOpen() ||
            audio_player_->sample_rate_hz() != received.frame.sample_rate_hz ||
            audio_player_->channels() != received.frame.channels) {
            if (!audio_player_->Open(received.frame.sample_rate_hz,
                                     received.frame.channels)) {
                continue;
            }
        }
        audio_player_->Push(received.frame.data.data(),
                            received.frame.data.size());
        pushed_any = true;
    }
    if (audio_player_ != nullptr) {
        auto diag = audio_player_->Diagnostics();
        apply_transport_suffix(diag);
        std::lock_guard lock(mutex_);
        audio_diag_ = diag;
        if (pushed_any) {
            last_audio_frame_at_ = now;
            audio_active_ = true;
        }
    }
}

void DeviceEngine::DrainMicControl()
{
    if (session_ == nullptr) {
        return;
    }
    auto messages = session_->take_mic_control_messages();
    if (messages.empty()) {
        return;
    }
    bool should_stop = false;
    std::unique_ptr<IMicCapturerBackend> stale_capturer;
    for (const auto &msg : messages) {
        switch (msg.command) {
            case protocol::MicControlCommand::Start: {
                std::lock_guard lock(mutex_);
                if (ReuseActiveMicCaptureLocked(
                        mic_, has_pending_mic_uplink_, /*muted=*/false)) {
                    protocol::MicControlMessage ack{};
                    ack.command = protocol::MicControlCommand::StatusReport;
                    ack.flags = static_cast<std::uint8_t>(
                        protocol::kMicControlFlagAck |
                        (mic_.aec_ns_enabled ? protocol::kMicControlFlagAecNsEnabled : 0U));
                    ack.sample_rate_hz = 48000;
                    ack.channels = 1;
                    EnqueueMicControlLocked(ack);
                } else {
                    auto detached = DetachInvalidActiveCapturerLocked(mic_);
                    if (detached != nullptr) {
                        stale_capturer = std::move(detached);
                    }
                    mic_.requested = true;
                    mic_.muted = false;
                    ++mic_.request_gen;
                    ++mic_.control_seq;
                }
                break;
            }
            case protocol::MicControlCommand::Stop: {
                should_stop = true;
                std::lock_guard lock(mutex_);
                ++mic_.request_gen;
                mic_.requested = false;
                mic_.muted = false;
                mic_.uplink_queue.clear();
                has_pending_mic_uplink_.store(false, std::memory_order_release);
                protocol::MicControlMessage ack{};
                ack.command = protocol::MicControlCommand::Stop;
                ack.flags = protocol::kMicControlFlagAck;
                ack.sample_rate_hz = 48000;
                ack.channels = 1;
                EnqueueMicControlLocked(ack);
                break;
            }
            case protocol::MicControlCommand::Mute: {
                std::lock_guard lock(mutex_);
                mic_.muted = true;
                if (mic_.capturer != nullptr) {
                    mic_.capturer->SetMuted(true);
                }
                mic_.uplink_queue.clear();
                has_pending_mic_uplink_.store(false, std::memory_order_release);
                break;
            }
            case protocol::MicControlCommand::Unmute: {
                std::lock_guard lock(mutex_);
                mic_.muted = false;
                if (mic_.capturer != nullptr) {
                    mic_.capturer->SetMuted(false);
                }
                break;
            }
            case protocol::MicControlCommand::StatusReport: {
                if ((msg.flags & protocol::kMicControlFlagDriverUnavailable) != 0U) {
                    should_stop = true;
                    std::lock_guard lock(mutex_);
                    HandleMicDriverUnavailableLocked(
                        mic_, has_pending_mic_uplink_, mic_driver_unavailable_,
                        mic_host_ack_, mic_vibe_standby_, mic_rms_level_);
                } else if ((msg.flags & protocol::kMicControlFlagAck) != 0U) {
                    mic_driver_unavailable_.store(false, std::memory_order_release);
                    mic_host_ack_.store(true, std::memory_order_release);
                }
                break;
            }
            default:
                break;
        }
    }
    if (stale_capturer != nullptr) {
        stale_capturer->Close();
    }
    if (should_stop) {
        StopMicCaptureInternal();
    }
}

void DeviceEngine::DrainTouchBar()
{
    if (session_ == nullptr) {
        return;
    }
    auto messages = session_->take_touch_bar_messages();
    if (messages.empty()) {
        return;
    }
    std::lock_guard lock(mutex_);
    for (const auto &msg : messages) {
        switch (msg.opcode) {
            case ControlOpcode::TouchBarSubscribe: {
                const auto dec = protocol::decode_touch_bar_subscribe(msg.body);
                if (dec) {
                    touchbar_granted_mask_ = dec.value().feature_mask;
                    ++touchbar_version_;
                }
                break;
            }
            case ControlOpcode::TouchBarSystemState: {
                const auto dec = protocol::decode_touch_bar_system_state(msg.body);
                if (dec) {
                    tb_system_ = dec.value();
                    ++touchbar_version_;
                }
                break;
            }
            case ControlOpcode::TouchBarMediaState: {
                const auto dec = protocol::decode_touch_bar_media_state(msg.body);
                if (dec) {
                    if (tb_media_.has_value() && tb_media_->track_id != dec.value().track_id) {
                        tb_lyric_.reset();
                        tb_art_.reset();
                        tb_art_base64_.clear();
                        ++tb_art_version_;
                    }
                    tb_media_ = dec.value();
                    tb_media_rx_us_ = static_cast<std::uint64_t>(
                        std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count());
                    ++tb_media_version_;
                    ++touchbar_version_;
                }
                break;
            }
            case ControlOpcode::TouchBarLyricState: {
                const auto dec = protocol::decode_touch_bar_lyric_state(msg.body);
                if (dec) {
                    tb_lyric_ = dec.value();
                    ++touchbar_version_;
                }
                break;
            }
            case ControlOpcode::TouchBarMediaArt: {
                const auto dec = protocol::decode_touch_bar_media_art(msg.body);
                if (dec) {
                    if (!tb_media_.has_value() || tb_media_->track_id == 0 ||
                        tb_media_->track_id == dec.value().track_id) {
                        if (dec.value().image_bytes.empty()) {
                            tb_art_.reset();
                            tb_art_base64_.clear();
                        } else {
                            tb_art_base64_ = Base64Encode(dec.value().image_bytes);
                            tb_art_ = dec.value();
                        }
                        ++tb_art_version_;
                        ++touchbar_version_;
                    }
                }
                break;
            }
            case ControlOpcode::TouchBarSpectrum: {
                const auto dec = protocol::decode_touch_bar_spectrum(msg.body);
                if (dec) {
                    tb_spectrum_ = dec.value();
                    ++tb_spectrum_version_;
                    ++touchbar_version_;
                }
                break;
            }
            default:
                break;
        }
    }
}

void DeviceEngine::DrainClipboard()
{
    if (session_ == nullptr) {
        return;
    }
    auto texts = session_->take_clipboard_texts();
    if (texts.empty()) {
        return;
    }
    ClipboardCallback cb;
    {
        std::lock_guard lock(clipboard_cb_mutex_);
        cb = clipboard_callback_;
    }
    if (cb) {
        for (const auto &item : texts) {
            if (!item.text.empty()) {
                cb(item.text);
            }
        }
        return;
    }
    std::lock_guard lock(mutex_);
    for (auto &item : texts) {
        if (item.text.empty()) {
            continue;
        }
        if (clipboard_inbound_queue_.size() >= 16) {
            clipboard_inbound_queue_.pop_front();
        }
        clipboard_inbound_queue_.push_back(std::move(item.text));
    }
}

void DeviceEngine::PumpTimer()
{
    // Drain the eventfd counter so the next tick blocks again.
    const int fd = wake_fd_.load(std::memory_order_acquire);
    if (fd < 0) {
        return;
    }
    std::uint64_t value = 0;
    while (::read(fd, &value, sizeof(value)) > 0) {
    }
}

void DeviceEngine::WorkerMain()
{
    (void)setpriority(PRIO_PROCESS, 0, -8);
    audio_is_lan_.store(false, std::memory_order_release);
    if (audio_player_ != nullptr) {
        audio_player_->SetTransportMode(false);
    }
    const int created_wake_fd = wake_fd_.load(std::memory_order_acquire);
    if (created_wake_fd < 0) {
        std::lock_guard lock(mutex_);
        last_error_ = "eventfd creation failed";
        running_.store(false);
        return;
    }
    PumpTimer();
    FdByteIo io(accessory_fd_);
    protocol::SteadyClock clock;
    EngineBoundary boundary(this);
    TickTimer timer(created_wake_fd);
    timer.Start();

    int rebuilds = 0;
    auto last_report_ns = std::chrono::steady_clock::now();
    while (!stop_requested_.load()) {
        io.reset_for_new_session();
        active_color_profile_.store(0, std::memory_order_release);
        active_dynamic_range_.store(0, std::memory_order_release);
        hdr_fallback_8bit_.store(false, std::memory_order_release);
        runtime_main10_fallback_.store(false, std::memory_order_release);
        decoder_is_10bit_ = false;
        {
            std::lock_guard lock(mutex_);
            active_pixel_format_.clear();
        }
        last_color_profile_rev_ = 0;
        color_profile_dirty_.store(
            color_profile_mode_.load(std::memory_order_acquire) != 0 ||
                dynamic_range_mode_.load(std::memory_order_acquire) != 0,
            std::memory_order_release);
        const CapabilitySet capabilities = BuildDeviceCapabilities();
        DeviceSessionConfig session_config;
        session_config.session_nonce = RandomNonce();
        session_config.capabilities = capabilities;
        session_config.client_platform = protocol::ClientPlatform::HarmonyOS;
        session_config.limits.initial_idr_timeout_ns = 10'000'000'000ULL;
        session_config.supports_clipboard_sync = true;
        session_config.supports_readiness_feedback = true;
        const std::uint64_t io_rx_baseline = io.stats().bytes_read;
        {
            std::lock_guard lock(mutex_);
            ResetReadinessStateLocked();
            session_failure_.clear();
            ++performance_generation_;
            performance_rx_baseline_bytes_ = io_rx_baseline;
            frames_transport_received_ = 0;
            tcp_video_payload_bytes_ = 0;
            session_idr_rejects_ = 0;
            observed_recovery_id_ = 0;
            decoder_stats_ = {};
            performance_diagnostics_.ObserveGeneration(
                performance_generation_, SteadyNowNs());
            session_ = std::make_unique<DeviceSession>(
                io, clock, std::move(session_config), &boundary);
        }
        session_->start();

        bool rebuild = false;
        bool is_io_failure = false;
        bool was_streaming_on_link = false;
        bool reconnect_attempt_recorded = false;
        bool user_initiated_reconnect = false;
        bool enter_disconnected_hold = false;
        bool hung_up = false;
        SessionState last_published_state = SessionState::Idle;
        std::uint64_t last_perf_sample_ns = 0;
        const auto session_start_now = std::chrono::steady_clock::now();
        render_stall_policy_.Reset(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                session_start_now.time_since_epoch())
                .count(),
            frames_received_,
            0,
            /*reset_consecutive=*/true);
        last_decoder_recovery_ = {};
        last_clock_sync_ = {};
        {
            std::lock_guard lock(mutex_);
            active_stream_.reset();
            previous_stream_.reset();
            pending_profile_.reset();
            decoder_stream_id_ = 0;
            profile_dirty_ = false;
            release_requested_ = false;
            link_rtt_ms_ = -1.0;
            clock_offset_us_ = 0;
            work_mode_ = 1;
            work_mode_rejection_count_ = 0;
            work_mode_ack_revision_ = 0;
            host_capabilities_ = protocol::HostCapabilities{};
            clipboard_sync_negotiated_ = false;
            clipboard_outbound_queue_.clear();
            clipboard_inbound_queue_.clear();
            has_pending_clipboard_.store(false, std::memory_order_release);
            input_queue_.clear();
            input_seq_queue_.clear();
            has_pending_input_.store(false, std::memory_order_release);
            text_input_outbound_queue_.clear();
            text_input_seq_queue_.clear();
            next_outbound_input_seq_ = 0;
            has_pending_text_input_.store(false, std::memory_order_release);
            ++mic_.session_gen;
            ++mic_.request_gen;
            mic_.active_session_gen = 0;
            mic_.active_request_gen = 0;
            mic_.requested = false;
            mic_.muted = false;
            mic_vibe_standby_.store(false, std::memory_order_release);
            mic_driver_unavailable_.store(false, std::memory_order_release);
            mic_host_ack_.store(false, std::memory_order_release);
            mic_rms_level_.store(0.0f, std::memory_order_release);
            mic_.uplink_queue.clear();
            mic_.control_outbound_queue.clear();
            has_pending_mic_uplink_.store(false, std::memory_order_release);
            has_pending_mic_control_.store(false, std::memory_order_release);
            session_state_ = "starting";
            tablet_target_width_ = 0;
            tablet_target_height_ = 0;
            touchbar_granted_mask_ = 0;
            tb_system_.reset();
            tb_media_.reset();
            tb_media_rx_us_ = 0;
            tb_lyric_.reset();
            tb_art_.reset();
            tb_art_base64_.clear();
            tb_spectrum_.reset();
            ++tb_media_version_;
            ++tb_art_version_;
            ++tb_spectrum_version_;
            ++touchbar_version_;
        }
        desired_work_mode_.store(1, std::memory_order_release);
        pending_work_mode_.store(0, std::memory_order_release);
        quality_dirty_.store(
            stream_quality_preset_.load(std::memory_order_acquire) != 0 ||
                max_bitrate_mbps_.load(std::memory_order_acquire) != 0,
            std::memory_order_release);
        pending_decoder_recovery_ = false;
        pending_decoder_recovery_reason_ = nullptr;
        config_dirty_.store(true, std::memory_order_release);
        while (!stop_requested_.load()) {
            // poll() on the accessory descriptor ignores its timeout on this
            // platform, so this loop is driven by the 5 ms eventfd tick; the
            // descriptor is only watched for readable/hangup transitions. A
            // NAK'd OUT endpoint is retried on the next tick rather than via
            // POLLOUT, which would otherwise make poll() spin when writable.
            pollfd fds[2] = {
                {accessory_fd_, POLLIN, 0},
                {created_wake_fd, POLLIN, 0},
            };
            const int ready = ::poll(fds, 2, 1000);
            if (ready < 0 && errno != EINTR) {
                {
                    std::lock_guard lock(mutex_);
                    last_error_ = std::string("poll failed: ") +
                                  std::strerror(errno);
                    session_state_ = "reconnecting";
                    host_capabilities_ = protocol::HostCapabilities{};
                    input_queue_.clear();
                    input_seq_queue_.clear();
                    has_pending_input_.store(false, std::memory_order_release);
                    text_input_outbound_queue_.clear();
                    text_input_seq_queue_.clear();
                    next_outbound_input_seq_ = 0;
                    has_pending_text_input_.store(false, std::memory_order_release);
                }
                NoteDisconnectForObservation("io_poll_error");
                is_io_failure = true;
                rebuild = true;
                break;
            }
            if ((fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
                io.note_poll_revents(fds[0].revents);
                {
                    std::lock_guard lock(mutex_);
                    last_error_ = "accessory descriptor hung up";
                    session_state_ = "disconnected";
                    host_capabilities_ = protocol::HostCapabilities{};
                    input_queue_.clear();
                    input_seq_queue_.clear();
                    has_pending_input_.store(false, std::memory_order_release);
                    text_input_outbound_queue_.clear();
                    text_input_seq_queue_.clear();
                    next_outbound_input_seq_ = 0;
                    has_pending_text_input_.store(false, std::memory_order_release);
                }
                NoteDisconnectForObservation("usb_hung_up");
                hung_up = true;
                is_io_failure = true;
                rebuild = false;
                break;
            }
            io.note_poll_revents(fds[0].revents);
            const bool woke_by_eventfd = (fds[1].revents & POLLIN) != 0;
            if (woke_by_eventfd) {
                PumpTimer();
            }
            DrainOrderedInputAndText();
            if (has_pending_pen_input_.exchange(false, std::memory_order_acq_rel)) {
                std::deque<protocol::PenInputEvent> pending_pen;
                {
                    std::lock_guard lock(mutex_);
                    pending_pen.swap(pen_input_queue_);
                }
                std::uint64_t sent = 0;
                std::uint64_t rejected = 0;
                for (const protocol::PenInputEvent &event : pending_pen) {
                    if (session_ != nullptr &&
                        session_->send_pen_input(event) == SessionCommandStatus::Ok) {
                        ++sent;
                    } else {
                        ++rejected;
                    }
                }
                if (sent > 0 || rejected > 0) {
                    std::lock_guard lock(mutex_);
                    input_events_sent_ += sent;
                    input_events_rejected_ += rejected;
                }
            }
            if (reconnect_requested_.exchange(false, std::memory_order_acq_rel)) {
                {
                    std::lock_guard lock(mutex_);
                    ResetReadinessStateLocked();
                    session_state_ = "reconnecting";
                    host_capabilities_ = protocol::HostCapabilities{};
                    input_queue_.clear();
                    input_seq_queue_.clear();
                    has_pending_input_.store(false, std::memory_order_release);
                    text_input_outbound_queue_.clear();
                    text_input_seq_queue_.clear();
                    next_outbound_input_seq_ = 0;
                    has_pending_text_input_.store(false, std::memory_order_release);
                    performance_diagnostics_.NoteReconnectAttempt(
                        "usb_user", SteadyNowNs());
                }
                reconnect_attempt_recorded = true;
                user_initiated_reconnect = true;
                if (session_ != nullptr) {
                    session_->request_reconnect();
                }
                OH_LOG_INFO(LOG_APP, "sent soft reconnect notice to host; rebuilding session");
                is_io_failure = false;
                rebuild = true;
                break;
            }
            const int pending_wm = pending_work_mode_.load(std::memory_order_acquire);
            if (pending_wm != 0 && session_ != nullptr &&
                session_->state() == SessionState::Streaming) {
                const auto target_wm = static_cast<protocol::WorkMode>(pending_wm);
                if (session_->request_work_mode(target_wm) == SessionCommandStatus::Ok) {
                    pending_work_mode_.store(0, std::memory_order_release);
                    if (target_wm == protocol::WorkMode::ExtendedDisplay ||
                        target_wm == protocol::WorkMode::MirrorDisplay) {
                        const auto mode_now = std::chrono::steady_clock::now();
                        const std::uint64_t rendered_now =
                            decoder_ != nullptr ? decoder_->stats().frames_rendered : 0;
                        render_stall_policy_.Reset(
                            std::chrono::duration_cast<std::chrono::milliseconds>(
                                mode_now.time_since_epoch())
                                .count(),
                            frames_received_,
                            rendered_now,
                            /*reset_consecutive=*/true);
                    }
                }
            }
            if (quality_dirty_.load(std::memory_order_acquire) &&
                session_ != nullptr &&
                session_->state() == SessionState::Streaming) {
                const bool host_supports_quality =
                    (session_->host_capabilities().input_capabilities &
                     protocol::kInputCapStreamQuality) != 0;
                if (!host_supports_quality) {
                    quality_dirty_.store(false, std::memory_order_release);
                } else {
                    protocol::StreamQualityMessage qmsg;
                    qmsg.preset = static_cast<protocol::StreamQualityPreset>(
                        stream_quality_preset_.load(std::memory_order_acquire));
                    qmsg.chroma_hint = protocol::StreamChromaHint::Auto420;
                    qmsg.max_bitrate_mbps = static_cast<std::uint16_t>(
                        max_bitrate_mbps_.load(std::memory_order_acquire));
                    if (session_->request_stream_quality(qmsg) ==
                        SessionCommandStatus::Ok) {
                        quality_dirty_.store(false, std::memory_order_release);
                    }
                }
            }
            if (color_profile_dirty_.load(std::memory_order_acquire) &&
                session_ != nullptr &&
                session_->state() == SessionState::Streaming) {
                const auto host_caps_flags = session_->host_capabilities().input_capabilities;
                const bool host_supports_color =
                    (host_caps_flags & protocol::kInputCapColorProfile) != 0;
                const bool host_supports_hdr10 =
                    (host_caps_flags & protocol::kInputCapHdr10) != 0;
                if (!host_supports_color) {
                    color_profile_dirty_.store(false, std::memory_order_release);
                    active_color_profile_.store(0, std::memory_order_release);
                    active_dynamic_range_.store(0, std::memory_order_release);
                    if (decoder_ != nullptr) {
                        decoder_->SetColorProfileState(0, 0, decoder_is_10bit_);
                    }
                } else {
                    int effective_dr = dynamic_range_mode_.load(std::memory_order_acquire);
                    if (!host_supports_hdr10 || !CanUseHardwareMain10()) {
                        effective_dr = 0;
                    } else if (effective_dr == 2 && !client_supports_hdr10_display_) {
                        effective_dr = 1;
                    }
                    protocol::ColorProfileMessage cmsg{};
                    cmsg.flags = 0;
                    cmsg.color_mode = static_cast<protocol::ColorProfileMode>(
                        color_profile_mode_.load(std::memory_order_acquire));
                    cmsg.dynamic_range_mode = static_cast<protocol::DynamicRangeMode>(effective_dr);
                    cmsg = protocol::sanitize_outgoing_color_profile(cmsg, host_supports_hdr10);
                    if (session_->send_color_profile(cmsg) ==
                        SessionCommandStatus::Ok) {
                        color_profile_dirty_.store(false, std::memory_order_release);
                        if (!host_supports_hdr10) {
                            active_dynamic_range_.store(0, std::memory_order_release);
                        }
                    }
                }
            }
            if (has_pending_touchbar_.exchange(false, std::memory_order_acq_rel)) {
                std::deque<protocol::ReceivedTouchBarMessage> pending_tb;
                {
                    std::lock_guard lock(mutex_);
                    pending_tb.swap(touchbar_outbound_queue_);
                }
                for (const auto &tb_msg : pending_tb) {
                    if (session_ != nullptr) {
                        (void)session_->send_touch_bar_message(tb_msg.opcode, tb_msg.body);
                    }
                }
            }
            if (has_pending_clipboard_.exchange(false, std::memory_order_acq_rel)) {
                std::deque<std::string> pending_clip;
                {
                    std::lock_guard lock(mutex_);
                    pending_clip.swap(clipboard_outbound_queue_);
                }
                for (const auto &clip_utf8 : pending_clip) {
                    if (session_ != nullptr) {
                        (void)session_->send_clipboard_text(clip_utf8);
                    }
                }
            }
            if (has_pending_mic_control_.exchange(false, std::memory_order_acq_rel)) {
                std::deque<protocol::MicControlMessage> pending_mic_ctrl;
                {
                    std::lock_guard lock(mutex_);
                    pending_mic_ctrl.swap(mic_.control_outbound_queue);
                }
                for (const auto &mmsg : pending_mic_ctrl) {
                    if (session_ != nullptr) {
                        (void)session_->send_mic_control(mmsg);
                    }
                }
            }
            if (has_pending_mic_uplink_.exchange(false, std::memory_order_acq_rel)) {
                std::deque<protocol::AudioFrame> pending_uplink;
                bool allow_send = false;
                {
                    std::lock_guard lock(mutex_);
                    allow_send = mic_.active && !mic_.muted &&
                                 lifecycle_ != "background" &&
                                 mic_.active_session_gen == mic_.session_gen &&
                                 mic_.active_request_gen == mic_.request_gen;
                    if (allow_send) {
                        pending_uplink.swap(mic_.uplink_queue);
                    } else {
                        mic_.uplink_queue.clear();
                    }
                }
                if (allow_send) {
                    const std::uint64_t uplink_now_us = static_cast<std::uint64_t>(
                        std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count());
                    for (const auto &uframe : pending_uplink) {
                        if (session_ != nullptr) {
                            (void)session_->send_uplink_audio_frame(uframe, uplink_now_us);
                        }
                    }
                }
            }
            session_->pump();
            ObserveAutoRecovery(platform::RecoveryRequestSource::Unknown,
                                SteadyNowNs());

            if (config_dirty_.exchange(false, std::memory_order_acq_rel)) {
                bool dirty = false;
                bool release = false;
                bool foreground_recovery = false;
                {
                    std::lock_guard lock(mutex_);
                    dirty = profile_dirty_;
                    release = release_requested_;
                    release_requested_ = false;
                    foreground_recovery = foreground_recovery_requested_;
                    foreground_recovery_requested_ = false;
                }
                if (release && decoder_ != nullptr) {
                    CloseAndResetDecoder();
                    std::lock_guard lock(mutex_);
                    performance_diagnostics_.ObserveDecoderRebuild(
                        session_idr_rejects_, SteadyNowNs());
                    decoder_stream_id_ = 0;
                }
                ApplyPendingSurface();
                if (dirty) {
                    (void)EnsureDecoder();
                }
                if (foreground_recovery &&
                    session_->state() == SessionState::Streaming &&
                    session_->work_mode() != protocol::WorkMode::KeyboardTrackpad &&
                    session_->work_mode() != protocol::WorkMode::DrawingTablet) {
                    RecoverDecoder("foreground_resume");
                }
            }
            DrainAudio();
            DrainVideo();
            DrainMicControl();
            DrainTouchBar();
            DrainClipboard();
            if (decoder_ != nullptr && decoder_->consume_recovery_request()) {
                RecoverDecoder("decoder_error");
            } else if (pending_decoder_recovery_) {
                RecoverDecoder(pending_decoder_recovery_reason_ != nullptr
                                   ? pending_decoder_recovery_reason_
                                   : "deferred_recovery");
            }
            ObserveAutoRecovery(platform::RecoveryRequestSource::Unknown,
                                SteadyNowNs());

            const SessionState current_state = session_->state();
            if (current_state == SessionState::Streaming) {
                if (!was_streaming_on_link) {
                    std::lock_guard lock(mutex_);
                    performance_diagnostics_.NoteReconnectCompleted(
                        SteadyNowNs());
                }
                was_streaming_on_link = true;
                rebuilds = 0;
                const auto sync_now = std::chrono::steady_clock::now();
                if (last_clock_sync_.time_since_epoch().count() == 0 ||
                    sync_now - last_clock_sync_ >= std::chrono::seconds(1)) {
                    (void)session_->request_clock_sync();
                    last_clock_sync_ = sync_now;
                }
            }
            const std::uint64_t perf_now_ns = SteadyNowNs();
            const bool perf_due =
                last_perf_sample_ns == 0 ||
                perf_now_ns >=
                    last_perf_sample_ns + kPerformanceSampleIntervalNs;
            if (perf_due || current_state != last_published_state ||
                session_->is_terminal()) {
                const VideoDecoder::Stats perf_decoder =
                    decoder_ != nullptr ? decoder_->stats()
                                        : VideoDecoder::Stats{};
                const auto perf_io = io.stats();
                const std::uint64_t session_rx_bytes =
                    perf_io.bytes_read >= performance_rx_baseline_bytes_
                        ? perf_io.bytes_read - performance_rx_baseline_bytes_
                        : 0;
                ObservePerformance(perf_now_ns, perf_decoder,
                                   session_rx_bytes, nullptr);
                last_perf_sample_ns = perf_now_ns;
            }
            if (woke_by_eventfd || current_state != last_published_state ||
                session_->is_terminal()) {
                last_published_state = current_state;
                const auto watchdog_now = std::chrono::steady_clock::now();
                std::string current_lifecycle;
                {
                    std::lock_guard lock(mutex_);
                    current_lifecycle = lifecycle_;
                }
                if (current_state == SessionState::Streaming &&
                    session_->work_mode() != protocol::WorkMode::KeyboardTrackpad &&
                    session_->work_mode() != protocol::WorkMode::DrawingTablet &&
                    decoder_ != nullptr && decoder_->surface_attached() &&
                    current_lifecycle != "background") {
                    const std::uint64_t rendered_now = decoder_->stats().frames_rendered;
                    const std::int64_t watchdog_now_ms =
                        std::chrono::duration_cast<std::chrono::milliseconds>(
                            watchdog_now.time_since_epoch())
                            .count();
                    const RenderStallDecision stall_decision =
                        render_stall_policy_.Evaluate(
                            watchdog_now_ms, frames_received_, rendered_now);
                    if (stall_decision == RenderStallDecision::RecoverDecoder) {
                        RecoverDecoder("render_stall");
                        const std::uint64_t rendered_after =
                            decoder_ != nullptr ? decoder_->stats().frames_rendered : 0;
                        render_stall_policy_.NoteRecoveryTriggered(
                            watchdog_now_ms, frames_received_, rendered_after);
                    } else if (stall_decision == RenderStallDecision::LimitReached) {
                        OH_LOG_WARN(
                            LOG_APP,
                            "render_stall local recovery limit reached (%d); "
                            "deferring to upper reconnect policy",
                            kMaxConsecutiveRenderStallRecoveries);
                    }
                } else {
                    const std::uint64_t rendered_now =
                        decoder_ != nullptr ? decoder_->stats().frames_rendered : 0;
                    const std::int64_t watchdog_now_ms =
                        std::chrono::duration_cast<std::chrono::milliseconds>(
                            watchdog_now.time_since_epoch())
                            .count();
                    render_stall_policy_.Reset(
                        watchdog_now_ms, frames_received_, rendered_now,
                        /*reset_consecutive=*/false);
                }
                const VideoDecoder::Stats latest_decoder =
                    decoder_ != nullptr ? decoder_->stats() : VideoDecoder::Stats{};
                const auto io_snapshot = io.stats();
                const auto clock_est = session_->clock_estimate();
                const auto host_caps = session_->host_capabilities();
                const auto tablet_info = session_->tablet_target_info();
                const int cur_wm = static_cast<int>(session_->work_mode());
                const auto rej_count = session_->work_mode_rejection_count();
                const auto wm_ack_rev = session_->work_mode_ack_revision();
                const bool clip_negotiated = session_->clipboard_sync_negotiated();
                const auto color_rev = session_->color_profile_revision();
                if (color_rev != last_color_profile_rev_) {
                    last_color_profile_rev_ = color_rev;
                    const auto ack = session_->color_profile();
                    const int effective_mode = static_cast<int>(ack.color_mode);
                    const int effective_dr = static_cast<int>(ack.dynamic_range_mode);
                    const bool fallback_8bit =
                        ((ack.flags & protocol::kColorProfileFlagFallback8Bit) != 0) ||
                        runtime_main10_fallback_.load(std::memory_order_acquire);
                    active_color_profile_.store(effective_mode, std::memory_order_release);
                    active_dynamic_range_.store(effective_dr, std::memory_order_release);
                    hdr_fallback_8bit_.store(fallback_8bit, std::memory_order_release);
                    if (decoder_ != nullptr) {
                        decoder_->SetColorProfileState(
                            effective_mode, effective_dr, decoder_is_10bit_);
                    }
                }
                std::lock_guard lock(mutex_);
                decoder_stats_ = latest_decoder;
                rx_bytes_ = io_snapshot.bytes_read;
                if (work_mode_ != cur_wm) {
                    ResetReadinessStateLocked();
                }
                work_mode_ = cur_wm;
                work_mode_rejection_count_ = rej_count;
                work_mode_ack_revision_ = wm_ack_rev;
                host_capabilities_ = host_caps;
                clipboard_sync_negotiated_ = clip_negotiated;
                tablet_target_width_ =
                    tablet_info.has_value() ? tablet_info->target_width_px : 0;
                tablet_target_height_ =
                    tablet_info.has_value() ? tablet_info->target_height_px : 0;
                if (clock_est.has_value()) {
                    link_rtt_ms_ =
                        static_cast<double>(clock_est->rtt_ns) / 1'000'000.0;
                    clock_offset_us_ = clock_est->offset_ns / 1000LL;
                }
                session_state_ = StateName(current_state);
                if (current_state == SessionState::Streaming) {
                    last_error_.clear();
                }
                if (session_->failure().has_value()) {
                    session_failure_ =
                        std::string(protocol::session_failure_name(
                            *session_->failure()));
                }
            }
            if (!session_->is_terminal()) {
                const VideoDecoder::Stats rd_decoder =
                    decoder_ != nullptr ? decoder_->stats() : VideoDecoder::Stats{};
                UpdateSessionReadiness(rd_decoder);
            }

            if (session_->is_terminal()) {
                const auto failure = session_->failure();
                {
                    std::lock_guard lock(mutex_);
                    ResetReadinessStateLocked();
                    session_state_ =
                        (failure.has_value() &&
                         *failure == protocol::SessionFailure::PeerDisconnected)
                            ? "disconnected"
                            : "reconnecting";
                    host_capabilities_ = protocol::HostCapabilities{};
                    input_queue_.clear();
                    input_seq_queue_.clear();
                    has_pending_input_.store(false, std::memory_order_release);
                    text_input_outbound_queue_.clear();
                    text_input_seq_queue_.clear();
                    next_outbound_input_seq_ = 0;
                    has_pending_text_input_.store(false, std::memory_order_release);
                }
                const bool peer_disconnected =
                    failure.has_value() &&
                    *failure == protocol::SessionFailure::PeerDisconnected;
                const bool peer_reconnect =
                    failure.has_value() &&
                    *failure == protocol::SessionFailure::PeerReconnect;
                is_io_failure = failure.has_value() &&
                                *failure == protocol::SessionFailure::IoError;
                NoteDisconnectForObservation(
                    failure.has_value()
                        ? std::string(protocol::session_failure_name(*failure))
                        : std::string("session_terminal"));
                OH_LOG_ERROR(LOG_APP,
                             "session terminal state=%{public}s "
                             "failure=%{public}s detail=%{public}s "
                             "rebuilds=%{public}d",
                             StateName(session_->state()),
                             failure.has_value()
                                 ? protocol::session_failure_name(*failure)
                                       .data()
                                 : "none",
                             std::string(session_->failure_detail()).c_str(),
                             rebuilds);
                if (peer_disconnected) {
                    enter_disconnected_hold = true;
                    rebuild = false;
                } else if (!peer_reconnect && was_streaming_on_link &&
                           !stop_requested_.load()) {
                    enter_disconnected_hold = true;
                    rebuild = false;
                } else {
                    rebuild = true;
                }
                break;
            }

            // One line per second so a stalled handshake can be diagnosed from
            // hilog alone: which state the session sits in and what the
            // descriptor actually did.
            const auto now = std::chrono::steady_clock::now();
            if (now - last_report_ns >= std::chrono::seconds(1)) {
                last_report_ns = now;
                const auto stats = io.stats();
                const auto state = session_->state();
                bool surface = false;
                bool window = false;
                {
                    std::lock_guard lock(mutex_);
                    surface = !surface_id_.empty();
                    window = native_window_ != nullptr;
                }
                const bool decoder_open = decoder_ != nullptr && decoder_->open();
                const bool decoder_surface =
                    decoder_ != nullptr && decoder_->surface_attached();
                OH_LOG_INFO(
                    LOG_APP,
                    "state=%{public}s failure=%{public}s detail=%{public}s "
                    "reads=%{public}llu bytes=%{public}llu read_err=%{public}llu "
                    "errno=%{public}d zero=%{public}llu "
                    "write_err=%{public}llu werrno=%{public}d "
                    "tx=%{public}llu pending=%{public}zu einval=%{public}llu "
                    "wblk=%{public}llu partial=%{public}llu "
                    "revents=0x%{public}x nonce=0x%{public}x "
                    "rebuilds=%{public}d stop=%{public}d "
                    "surface=%{public}d window=%{public}d decoder=%{public}d "
                    "dopen=%{public}d dsurface=%{public}d "
                    "rx=%{public}llu dropped=%{public}llu "
                    "dsubmit=%{public}llu dinput_cb=%{public}llu "
                    "dout_cb=%{public}llu dinput=%{public}llu "
                    "drendered=%{public}llu ddrop=%{public}llu "
                    "derr=%{public}llu dstale=%{public}llu dstream=%{public}llu "
                    "width=%{public}d height=%{public}d fmt=%{public}d "
                    "derror=%{public}s",
                    StateName(state),
                    session_->failure().has_value()
                        ? protocol::session_failure_name(*session_->failure())
                              .data()
                        : "none",
                    std::string(session_->failure_detail()).c_str(),
                    static_cast<unsigned long long>(stats.reads),
                    static_cast<unsigned long long>(stats.bytes_read),
                    static_cast<unsigned long long>(stats.read_errors),
                    stats.last_read_errno,
                    static_cast<unsigned long long>(stats.zero_reads),
                    static_cast<unsigned long long>(stats.write_errors),
                    stats.last_write_errno,
                    static_cast<unsigned long long>(stats.bytes_written),
                    stats.pending_write_bytes,
                    static_cast<unsigned long long>(stats.einval_shrinks),
                    static_cast<unsigned long long>(stats.write_would_block),
                    static_cast<unsigned long long>(stats.write_partials),
                    stats.last_poll_revents, session_->session_nonce(), rebuilds,
                    stop_requested_.load() ? 1 : 0, surface ? 1 : 0,
                    window ? 1 : 0, decoder_ != nullptr ? 1 : 0,
                    decoder_open ? 1 : 0, decoder_surface ? 1 : 0,
                    static_cast<unsigned long long>(frames_received_.load(std::memory_order_relaxed)),
                    static_cast<unsigned long long>(frames_dropped_),
                    static_cast<unsigned long long>(decoder_stats_.frames_submitted),
                    static_cast<unsigned long long>(decoder_stats_.input_callbacks),
                    static_cast<unsigned long long>(decoder_stats_.output_callbacks),
                    static_cast<unsigned long long>(decoder_stats_.input_buffers),
                    static_cast<unsigned long long>(decoder_stats_.frames_rendered),
                    static_cast<unsigned long long>(decoder_stats_.frames_dropped),
                    static_cast<unsigned long long>(decoder_stats_.output_errors),
                    static_cast<unsigned long long>(decoder_stats_.stale_callbacks),
                    static_cast<unsigned long long>(decoder_stats_.stream_changes),
                    decoder_stats_.width, decoder_stats_.height,
                    decoder_stats_.pixel_format,
                    decoder_ != nullptr ? decoder_->last_error().c_str() : "none");
            }
        }

        if (decoder_ != nullptr) {
            decoder_->Close();
            decoder_.reset();
        }
        if (audio_player_ != nullptr) {
            audio_player_->Close();
            audio_player_.reset();
        }
        StopMicCaptureInternal();
        last_audio_frame_at_ = {};
        {
            std::lock_guard lock(mutex_);
            audio_active_ = false;
            audio_diag_ = AudioDiagnostics{};
            ++mic_.session_gen;
            ++mic_.request_gen;
            mic_.active_session_gen = 0;
            mic_.active_request_gen = 0;
            audio_active_ = false;
            mic_.requested = false;
            mic_.muted = false;
            mic_vibe_standby_.store(false, std::memory_order_release);
            mic_driver_unavailable_.store(false, std::memory_order_release);
            mic_host_ack_.store(false, std::memory_order_release);
            mic_rms_level_.store(0.0f, std::memory_order_release);
            mic_.control_outbound_queue.clear();
            has_pending_mic_control_.store(false, std::memory_order_release);
            clipboard_sync_negotiated_ = false;
            clipboard_outbound_queue_.clear();
            has_pending_clipboard_.store(false, std::memory_order_release);
            session_state_ =
                (rebuild && !hung_up && !stop_requested_.load())
                    ? "reconnecting"
                    : "disconnected";
            host_capabilities_ = protocol::HostCapabilities{};
            input_queue_.clear();
            input_seq_queue_.clear();
            has_pending_input_.store(false, std::memory_order_release);
            text_input_outbound_queue_.clear();
            text_input_seq_queue_.clear();
            next_outbound_input_seq_ = 0;
            has_pending_text_input_.store(false, std::memory_order_release);
        }
        session_.reset();
        const SessionRebuildDecision rebuild_decision = EvaluateSessionRebuild(
            rebuild,
            enter_disconnected_hold,
            is_io_failure,
            user_initiated_reconnect,
            hung_up,
            stop_requested_.load(),
            rebuilds,
            kMaxSessionRebuilds);
        if (rebuild_decision.hit_limit) {
            std::lock_guard lock(mutex_);
            last_error_ = "session rebuild limit reached";
        }
        enter_disconnected_hold = rebuild_decision.enter_disconnected_hold;
        rebuild = rebuild_decision.rebuild;
        if (enter_disconnected_hold && !hung_up && !stop_requested_.load()) {
            {
                std::lock_guard lock(mutex_);
                session_state_ = "disconnected";
                active_codec_.clear();
                active_resolution_.clear();
                link_rtt_ms_ = -1.0;
            }
            OH_LOG_INFO(LOG_APP,
                        "session disconnected; holding link for user reconnect or USB unplug");
            bool resume_from_hold = false;
            while (!stop_requested_.load()) {
                pollfd fds[2] = {
                    {accessory_fd_, 0, 0},
                    {created_wake_fd, POLLIN, 0},
                };
                const int ready = ::poll(fds, 2, 1000);
                if (ready < 0 && errno != EINTR) {
                    NoteDisconnectForObservation("io_poll_error");
                    break;
                }
                if ((fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
                    NoteDisconnectForObservation("usb_hung_up");
                    break;
                }
                if ((fds[1].revents & POLLIN) != 0) {
                    PumpTimer();
                }
                if (reconnect_requested_.exchange(false, std::memory_order_acq_rel)) {
                    {
                        std::lock_guard lock(mutex_);
                        performance_diagnostics_.NoteReconnectAttempt(
                            "usb_hold", SteadyNowNs());
                        session_failure_.clear();
                        last_error_.clear();
                        session_state_ = "starting";
                    }
                    reconnect_attempt_recorded = true;
                    rebuilds = 0;
                    resume_from_hold = true;
                    OH_LOG_INFO(LOG_APP, "resuming session from disconnected hold");
                    break;
                }
            }
            if (resume_from_hold && !stop_requested_.load()) {
                continue;
            }
            break;
        }
        if (!rebuild || stop_requested_.load()) {
            break;
        }
        if (!reconnect_attempt_recorded) {
            const char *source =
                is_io_failure ? "usb_io_failure" : "usb_peer_reconnect";
            std::lock_guard lock(mutex_);
            performance_diagnostics_.NoteReconnectAttempt(source,
                                                           SteadyNowNs());
        }
        rebuilds = rebuild_decision.next_rebuilds;
        if (rebuild_decision.sleep_ms > 0) {
            std::this_thread::sleep_for(
                std::chrono::milliseconds(rebuild_decision.sleep_ms));
        }
    }

    timer.Stop();
    CloseAndResetDecoder();
    if (audio_player_ != nullptr) {
        audio_player_->Close();
        audio_player_.reset();
    }
    StopMicCaptureInternal();
    last_audio_frame_at_ = {};
    {
        std::lock_guard lock(mutex_);
        audio_active_ = false;
        audio_diag_ = AudioDiagnostics{};
    }
    session_.reset();
    {
        std::lock_guard lock(mutex_);
        ++worker_exits_;
        session_state_ = "stopped";
    }
    running_.store(false);
    OH_LOG_INFO(LOG_APP, "session worker exited");
}

bool DeviceEngine::PushLanUdpFrame(deskmate::lan::LanReassembledFrame &&frame)
{
    std::shared_ptr<VideoDecoder> dec;
    std::uint32_t expected_stream_id = 0;
    {
        std::lock_guard lock(mutex_);
        dec = decoder_;
        expected_stream_id = decoder_stream_id_;
    }
    const bool paused = lan_session_paused_.load(std::memory_order_acquire);
    if (paused || dec == nullptr ||
        (expected_stream_id != 0 &&
         frame.video_stream_id != expected_stream_id)) {
        std::lock_guard lock(mutex_);
        ++frames_transport_received_;
        ++frames_dropped_;
        return false;
    }
    NoteReadinessPacketReceived(frame.video_stream_id);
    const bool keyframe = frame.is_keyframe;
    const bool was_waiting =
        keyframe ? dec->stats().waiting_for_keyframe : false;
    const bool pushed = dec->Push(
        std::move(frame.payload),
        static_cast<std::int64_t>(frame.timestamp_us), keyframe);
    if (pushed && keyframe && was_waiting) {
        const std::int64_t now_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count();
        pending_udp_kf_enqueued_ms_.store(now_ms, std::memory_order_release);
    }
    {
        std::lock_guard lock(mutex_);
        ++frames_transport_received_;
        if (pushed) {
            ++frames_received_;
        } else {
            ++frames_dropped_;
        }
    }
    return pushed;
}

void DeviceEngine::DrainLanVideo(platform::LanClientSession &lan_client)
{
    if (session_ == nullptr) {
        return;
    }
    std::uint32_t expected_stream_id = 0;
    double target_fps = 60.0;
    {
        std::lock_guard lock(mutex_);
        expected_stream_id = decoder_stream_id_;
        if (active_stream_.has_value()) {
            target_fps = protocol::decode_refresh_hz(
                active_stream_->profile.resolution.refresh_hz);
        }
    }
    const bool paused = session_->state() == SessionState::Paused;
    lan_session_paused_.store(paused, std::memory_order_release);
    const std::int64_t async_kf_ms =
        pending_udp_kf_enqueued_ms_.exchange(0, std::memory_order_acq_rel);
    if (async_kf_ms > 0) {
        lan_recovery_coordinator_.OnKeyframeEnqueued(async_kf_ms, true);
    }
    const auto drain_now = std::chrono::steady_clock::now();
    const std::int64_t drain_now_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            drain_now.time_since_epoch())
            .count();
    auto tcp_frames = session_->take_video_frames();
    std::uint64_t tcp_batch_transport_rx = 0;
    std::uint64_t tcp_batch_rx = 0;
    std::uint64_t tcp_batch_dropped = 0;
    std::uint64_t tcp_batch_bytes = 0;
    std::vector<std::pair<std::uint32_t, std::uint64_t>> tcp_completed_recoveries;
    for (auto &frame : tcp_frames) {
        lan_client.note_tcp_fallback_frame();
        const std::uint64_t payload_bytes =
            static_cast<std::uint64_t>(frame.payload.size());
        const std::optional<std::uint32_t> recovery_id = frame.recovery_id;
        ++tcp_batch_transport_rx;
        tcp_batch_bytes += payload_bytes;
        if (paused || decoder_ == nullptr ||
            (expected_stream_id != 0 &&
             frame.header.video_stream_id != expected_stream_id)) {
            ++tcp_batch_dropped;
            continue;
        }
        NoteReadinessPacketReceived(frame.header.video_stream_id);
        const bool keyframe =
            (frame.header.flags & protocol::kFlagKeyFrame) != 0;
        const bool was_waiting =
            keyframe ? decoder_->stats().waiting_for_keyframe : false;
        if (decoder_->Push(std::move(frame.payload),
                           static_cast<std::int64_t>(frame.header.timestamp_us),
                           keyframe)) {
            if (keyframe) {
                lan_recovery_coordinator_.OnKeyframeEnqueued(
                    drain_now_ms, was_waiting);
            }
            ++tcp_batch_rx;
            if (recovery_id.has_value()) {
                tcp_completed_recoveries.emplace_back(*recovery_id, SteadyNowNs());
            }
        } else {
            ++tcp_batch_dropped;
        }
    }
    if (tcp_batch_transport_rx > 0 || !tcp_completed_recoveries.empty()) {
        std::lock_guard lock(mutex_);
        frames_transport_received_ += tcp_batch_transport_rx;
        tcp_video_payload_bytes_ += tcp_batch_bytes;
        frames_received_ += tcp_batch_rx;
        frames_dropped_ += tcp_batch_dropped;
        for (const auto &[rid, done_ns] : tcp_completed_recoveries) {
            performance_diagnostics_.ObserveRecoveryCompletion(rid, done_ns);
        }
    }
    const std::uint64_t now_us = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
    const std::uint64_t frame_interval_us =
        target_fps > 1.0 ? static_cast<std::uint64_t>(1'000'000.0 / target_fps)
                         : 16'667ULL;
    std::uint32_t rtt_u32 = 0U;
    {
        std::lock_guard lock(mutex_);
        if (link_rtt_ms_ > 0.0) {
            rtt_u32 = static_cast<std::uint32_t>(link_rtt_ms_ * 1000.0);
        }
    }
    auto media =
        lan_client.pump_media(*session_, now_us, frame_interval_us, rtt_u32);
    const auto post_pump_now = std::chrono::steady_clock::now();
    const std::int64_t post_pump_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            post_pump_now.time_since_epoch())
            .count();
    const std::uint64_t udp_now_ns = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            post_pump_now.time_since_epoch())
            .count());
    if (media.should_request_idr) {
        ObserveAutoRecovery(platform::RecoveryRequestSource::Congestion,
                            udp_now_ns);
    }
    ObserveAutoRecovery(platform::RecoveryRequestSource::Unknown, udp_now_ns);
    std::uint64_t udp_batch_transport_rx = 0;
    std::uint64_t udp_batch_rx = 0;
    std::uint64_t udp_batch_dropped = 0;
    for (auto &frame : media.udp_frames) {
        ++udp_batch_transport_rx;
        if (paused || decoder_ == nullptr ||
            (expected_stream_id != 0 &&
             frame.video_stream_id != expected_stream_id)) {
            ++udp_batch_dropped;
            continue;
        }
        const bool keyframe = frame.is_keyframe;
        const bool was_waiting =
            keyframe ? decoder_->stats().waiting_for_keyframe : false;
        if (decoder_->Push(std::move(frame.payload),
                           static_cast<std::int64_t>(frame.timestamp_us),
                           keyframe)) {
            if (keyframe) {
                lan_recovery_coordinator_.OnKeyframeEnqueued(
                    post_pump_ms, was_waiting);
            }
            ++udp_batch_rx;
        } else {
            ++udp_batch_dropped;
        }
    }
    if (udp_batch_transport_rx > 0) {
        std::lock_guard lock(mutex_);
        frames_transport_received_ += udp_batch_transport_rx;
        frames_received_ += udp_batch_rx;
        frames_dropped_ += udp_batch_dropped;
    }
    lan_recovery_coordinator_.SyncProtocolRecoveryState(
        session_->recovery_gated(), session_->recovery_id());
    if (decoder_ != nullptr) {
        const std::int64_t idr_now_ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count();
        if (decoder_->has_pending_keyframe_request(
                idr_now_ns, lan_recovery_coordinator_.throttle_anchor_ns())) {
            const platform::RecoveryRequestSource pending_source =
                decoder_->pending_keyframe_request_source();
            const IdrRequestResult res = RequestLanIdrIfAllowed(
                idr_now_ns,
                platform::recovery_request_source_id(pending_source),
                pending_source);
            decoder_->complete_keyframe_request(idr_now_ns, res,
                                                pending_source);
        }
    }
    (void)lan_client.flush_tx();
}

void DeviceEngine::LanWorkerMain(platform::LanConnectRequest req, std::string trust_store_path)
{
    lan_auto_reconnect_attempts_ = 0;
    while (!stop_requested_.load() && RunLanConnection(req, trust_store_path)) {
        const int mode = desired_work_mode_.load(std::memory_order_acquire);
        pending_work_mode_.store(mode == 1 ? 0 : mode, std::memory_order_release);
        if (lan_auto_reconnect_attempts_ > 0 && !stop_requested_.load()) {
            // Brief backoff before auto-reconnecting so the host finishes
            // tearing down the previous socket cleanly.
            for (int step = 0; step < 12 && !stop_requested_.load(); ++step) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        }
    }
    running_.store(false);
    OH_LOG_INFO(LOG_APP, "LAN session worker exited");
}

bool DeviceEngine::RunLanConnection(platform::LanConnectRequest &req,
                                    const std::string &trust_store_path)
{
    audio_is_lan_.store(true, std::memory_order_release);
    if (audio_player_ != nullptr) {
        audio_player_->SetTransportMode(true);
    }
    const int created_wake_fd = wake_fd_.load(std::memory_order_acquire);
    if (created_wake_fd < 0) {
        std::lock_guard lock(mutex_);
        last_error_ = "eventfd creation failed";
        lan_error_ = "eventfd_failed";
        return false;
    }
    PumpTimer();
    protocol::SteadyClock clock;
    EngineBoundary boundary(this);
    TickTimer timer(created_wake_fd);
    timer.Start();

    platform::LanIdentityStore identity_store;
    if (!identity_store.load_or_create(trust_store_path)) {
        timer.Stop();
        {
            std::lock_guard lock(mutex_);
            lan_error_ = "identity_store_error";
            last_error_ = "failed to load LAN identity store";
            session_failure_ = "identity_store_error";
            session_state_ = "error";
            lan_is_usb_ip_ = false;
            lan_user_initiated_ = false;
            lan_transport_label_ = "none";
            ++worker_exits_;
        }
        return false;
    }

    platform::LanClientSession lan_client(identity_store);
    struct ActiveLanSessionGuard {
        std::mutex &mu;
        platform::LanClientSession *&slot;
        ActiveLanSessionGuard(std::mutex &m, platform::LanClientSession *&s,
                              platform::LanClientSession *ptr)
            : mu(m), slot(s)
        {
            std::lock_guard lock(mu);
            slot = ptr;
        }
        ~ActiveLanSessionGuard()
        {
            std::lock_guard lock(mu);
            slot = nullptr;
        }
    } active_lan_guard(lan_session_mutex_, active_lan_session_, &lan_client);
    const auto conn_err = lan_client.connect(req, &stop_requested_);
    if (conn_err != platform::LanClientError::None || stop_requested_.load()) {
        const auto err_stats = lan_client.stats();
        const std::string err_code = std::string(platform::lan_client_error_name(conn_err));
        const std::string detail = err_stats.last_error_detail;
        OH_LOG_ERROR(LOG_APP, "LAN connect failed err=%{public}s detail=%{public}s",
                     err_code.c_str(), detail.c_str());
        timer.Stop();
        {
            std::lock_guard lock(mutex_);
            ++performance_generation_;
            performance_diagnostics_.ObserveGeneration(
                performance_generation_, SteadyNowNs());
            lan_error_ = err_code;
            last_error_ = detail.empty() ? err_code : detail;
            session_failure_ = err_code;
            session_state_ = "error";
            lan_is_usb_ip_ = false;
            lan_user_initiated_ = false;
            lan_transport_label_ = "none";
            performance_diagnostics_.NoteDisconnect(
                err_code, performance_generation_, performance_generation_,
                UnixNowMs());
            ++worker_exits_;
        }
        return false;
    }

    platform::LanConnectRequest trusted_reconnect_req = req;
    const bool have_trusted_reconnect_req =
        lan_client.prepare_trusted_reconnect(trusted_reconnect_req);
    {
        const auto init_stats = lan_client.stats();
        std::lock_guard lock(mutex_);
        ++performance_generation_;
        performance_rx_baseline_bytes_ = lan_client.tcp_rx_bytes();
        frames_transport_received_ = 0;
        tcp_video_payload_bytes_ = 0;
        session_idr_rejects_ = 0;
        observed_recovery_id_ = 0;
        decoder_stats_ = {};
        performance_diagnostics_.ObserveGeneration(
            performance_generation_, SteadyNowNs());
        lan_ip_ = init_stats.host_ip;
        lan_host_name_ = init_stats.host_name;
        lan_fingerprint_ = init_stats.host_fingerprint;
        lan_is_usb_ip_ = init_stats.is_usb_ip;
        lan_transport_label_ =
            init_stats.is_usb_ip ? "lan_usb_ip_tcp" : "lan_tcp";
        lan_error_.clear();
        last_error_.clear();
    }

    active_color_profile_.store(0, std::memory_order_release);
    active_dynamic_range_.store(0, std::memory_order_release);
    hdr_fallback_8bit_.store(false, std::memory_order_release);
    runtime_main10_fallback_.store(false, std::memory_order_release);
    decoder_is_10bit_ = false;
    last_color_profile_rev_ = 0;
    color_profile_dirty_.store(
        color_profile_mode_.load(std::memory_order_acquire) != 0 ||
            dynamic_range_mode_.load(std::memory_order_acquire) != 0,
        std::memory_order_release);

    const CapabilitySet capabilities = BuildDeviceCapabilities();
    DeviceSessionConfig session_config;
    session_config.session_nonce = RandomNonce();
    session_config.capabilities = capabilities;
    session_config.client_platform = protocol::ClientPlatform::HarmonyOS;
    session_config.limits.initial_idr_timeout_ns = 10'000'000'000ULL;
    session_config.supports_clipboard_sync = true;
    session_config.supports_readiness_feedback = true;
    {
        std::lock_guard lock(mutex_);
        ResetReadinessStateLocked();
        active_pixel_format_.clear();
        session_failure_.clear();
        active_stream_.reset();
        previous_stream_.reset();
        pending_profile_.reset();
        decoder_stream_id_ = 0;
        profile_dirty_ = false;
        release_requested_ = false;
        link_rtt_ms_ = -1.0;
        clock_offset_us_ = 0;
        work_mode_ = 1;
        work_mode_rejection_count_ = 0;
        work_mode_ack_revision_ = 0;
        host_capabilities_ = protocol::HostCapabilities{};
        clipboard_sync_negotiated_ = false;
        clipboard_outbound_queue_.clear();
        clipboard_inbound_queue_.clear();
        has_pending_clipboard_.store(false, std::memory_order_release);
        input_queue_.clear();
        input_seq_queue_.clear();
        has_pending_input_.store(false, std::memory_order_release);
        text_input_outbound_queue_.clear();
        text_input_seq_queue_.clear();
        next_outbound_input_seq_ = 0;
        has_pending_text_input_.store(false, std::memory_order_release);
        ++mic_.session_gen;
        ++mic_.request_gen;
        mic_.active_session_gen = 0;
        mic_.active_request_gen = 0;
        mic_.requested = false;
        mic_.muted = false;
        mic_vibe_standby_.store(false, std::memory_order_release);
        mic_driver_unavailable_.store(false, std::memory_order_release);
        mic_host_ack_.store(false, std::memory_order_release);
        mic_rms_level_.store(0.0f, std::memory_order_release);
        mic_.uplink_queue.clear();
        mic_.control_outbound_queue.clear();
        has_pending_mic_uplink_.store(false, std::memory_order_release);
        has_pending_mic_control_.store(false, std::memory_order_release);
        tablet_target_width_ = 0;
        tablet_target_height_ = 0;
        touchbar_granted_mask_ = 0;
        tb_system_.reset();
        tb_media_.reset();
        tb_media_rx_us_ = 0;
        tb_lyric_.reset();
        tb_art_.reset();
        tb_art_base64_.clear();
        tb_spectrum_.reset();
        ++tb_media_version_;
        ++tb_art_version_;
        ++tb_spectrum_version_;
        ++touchbar_version_;
        session_ = std::make_unique<DeviceSession>(
            *lan_client.byte_io(), clock, std::move(session_config), &boundary);
    }
    session_->start();
    lan_session_paused_.store(false, std::memory_order_release);
    pending_udp_kf_enqueued_ms_.store(0, std::memory_order_release);
    lan_client.set_udp_audio_callback(
        [created_wake_fd](const protocol::ReceivedAudioFrame &) {
            if (created_wake_fd >= 0) {
                const std::uint64_t value = 1;
                const ssize_t written = ::write(created_wake_fd, &value, sizeof(value));
                (void)written;
            }
        });
    lan_client.start_udp_rx_thread(
        [this](deskmate::lan::LanReassembledFrame frame) {
            (void)PushLanUdpFrame(std::move(frame));
        },
        [created_wake_fd]() {
            const std::uint64_t value = 1;
            const ssize_t written = ::write(created_wake_fd, &value, sizeof(value));
            (void)written;
        });

    quality_dirty_.store(
        stream_quality_preset_.load(std::memory_order_acquire) != 0 ||
            max_bitrate_mbps_.load(std::memory_order_acquire) != 0,
        std::memory_order_release);
    pending_decoder_recovery_ = false;
    pending_decoder_recovery_reason_ = nullptr;
    config_dirty_.store(true, std::memory_order_release);

    SessionState last_published_state = SessionState::Idle;
    const auto lan_start_now = std::chrono::steady_clock::now();
    const auto lan_start_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        lan_start_now.time_since_epoch()).count();
    render_stall_policy_.Reset(
        lan_start_ms, frames_received_, 0, /*reset_consecutive=*/true);
    lan_stall_watchdog_.Reset(lan_start_ms);
    lan_recovery_coordinator_.Reset();
    lan_last_rendered_seen_ = 0;
    auto last_lan_watchdog_at = lan_start_now;
    last_decoder_recovery_ = {};
    last_clock_sync_ = {};

    bool reconnect = false;
    bool was_streaming_on_link = false;
    bool disconnect_recorded = false;
    std::uint64_t last_perf_sample_ns = 0;
    while (!stop_requested_.load()) {
        if (reconnect_requested_.exchange(false, std::memory_order_acq_rel) &&
            (lan_client.prepare_trusted_reconnect(req) || have_trusted_reconnect_req)) {
            if (req.host_ip.empty() && have_trusted_reconnect_req) {
                req = trusted_reconnect_req;
            }
            lan_auto_reconnect_attempts_ = 0;
            {
                std::lock_guard lock(mutex_);
                session_state_ = "reconnecting";
                host_capabilities_ = protocol::HostCapabilities{};
                input_queue_.clear();
                input_seq_queue_.clear();
                has_pending_input_.store(false, std::memory_order_release);
                text_input_outbound_queue_.clear();
                text_input_seq_queue_.clear();
                next_outbound_input_seq_ = 0;
                has_pending_text_input_.store(false, std::memory_order_release);
                performance_diagnostics_.NoteReconnectAttempt(
                    "lan_user", SteadyNowNs());
            }
            reconnect = true;
            break;
        }
        pollfd pfds[3]{};
        nfds_t nfds = 0;
        pfds[nfds++] = pollfd{created_wake_fd, POLLIN, 0};
        const int tcp_fd = static_cast<int>(lan_client.tcp_native_handle());
        if (tcp_fd >= 0) {
            pfds[nfds++] = pollfd{tcp_fd, POLLIN, 0};
        }
        // When the dedicated UDP RX thread is running, do not poll udp_fd on
        // the control thread to avoid thundering-herd wakeups.
        if (!lan_client.udp_rx_thread_running()) {
            const int udp_fd = static_cast<int>(lan_client.udp_native_handle());
            if (udp_fd >= 0) {
                pfds[nfds++] = pollfd{udp_fd, POLLIN, 0};
            }
        }
        const int poll_timeout_ms =
            (session_->state() == SessionState::Streaming) ? 10 : 20;
        const int ready = ::poll(pfds, nfds, poll_timeout_ms);
        if (ready < 0 && errno != EINTR) {
            {
                std::lock_guard lock(mutex_);
                last_error_ =
                    std::string("LAN poll failed: ") + std::strerror(errno);
                lan_error_ = "io_error";
                session_state_ = "disconnected";
                host_capabilities_ = protocol::HostCapabilities{};
                input_queue_.clear();
                input_seq_queue_.clear();
                has_pending_input_.store(false, std::memory_order_release);
                text_input_outbound_queue_.clear();
                text_input_seq_queue_.clear();
                next_outbound_input_seq_ = 0;
                has_pending_text_input_.store(false, std::memory_order_release);
            }
            NoteDisconnectForObservation("lan_poll_error");
            disconnect_recorded = true;
            break;
        }
        const bool woke_by_eventfd = (pfds[0].revents & POLLIN) != 0;
        if (ready > 0) {
            bool socket_nval = false;
            for (nfds_t i = 1; i < nfds; ++i) {
                if ((pfds[i].revents & POLLNVAL) != 0) {
                    socket_nval = true;
                }
            }
            if (socket_nval) {
                // Guard against spinning if a socket fd closed between
                // handle lookup and poll().
                std::this_thread::yield();
            }
        }
        if (woke_by_eventfd) {
            PumpTimer();
        }

        DrainOrderedInputAndText();
        if (has_pending_pen_input_.exchange(false, std::memory_order_acq_rel)) {
            std::deque<protocol::PenInputEvent> pending_pen;
            {
                std::lock_guard lock(mutex_);
                pending_pen.swap(pen_input_queue_);
            }
            std::uint64_t sent = 0;
            std::uint64_t rejected = 0;
            for (const protocol::PenInputEvent &event : pending_pen) {
                if (session_ != nullptr &&
                    session_->send_pen_input(event) == SessionCommandStatus::Ok) {
                    ++sent;
                } else {
                    ++rejected;
                }
            }
            if (sent > 0 || rejected > 0) {
                std::lock_guard lock(mutex_);
                input_events_sent_ += sent;
                input_events_rejected_ += rejected;
            }
        }
        const int pending_wm = pending_work_mode_.load(std::memory_order_acquire);
        if (pending_wm != 0 && session_ != nullptr &&
            session_->state() == SessionState::Streaming) {
            const auto target_wm = static_cast<protocol::WorkMode>(pending_wm);
            if (session_->request_work_mode(target_wm) == SessionCommandStatus::Ok) {
                pending_work_mode_.store(0, std::memory_order_release);
                if (target_wm == protocol::WorkMode::ExtendedDisplay ||
                    target_wm == protocol::WorkMode::MirrorDisplay) {
                    const auto mode_now = std::chrono::steady_clock::now();
                    const std::int64_t mode_now_ms =
                        std::chrono::duration_cast<std::chrono::milliseconds>(
                            mode_now.time_since_epoch()).count();
                    const std::uint64_t rendered_now =
                        decoder_ != nullptr ? decoder_->stats().frames_rendered : 0;
                    render_stall_policy_.Reset(
                        mode_now_ms, frames_received_, rendered_now,
                        /*reset_consecutive=*/true);
                    lan_stall_watchdog_.Reset(mode_now_ms);
                }
            }
        }
        if (quality_dirty_.load(std::memory_order_acquire) &&
            session_ != nullptr &&
            session_->state() == SessionState::Streaming) {
            const bool host_supports_quality =
                (session_->host_capabilities().input_capabilities &
                 protocol::kInputCapStreamQuality) != 0;
            if (!host_supports_quality) {
                quality_dirty_.store(false, std::memory_order_release);
            } else {
                protocol::StreamQualityMessage qmsg;
                qmsg.preset = static_cast<protocol::StreamQualityPreset>(
                    stream_quality_preset_.load(std::memory_order_acquire));
                qmsg.chroma_hint = protocol::StreamChromaHint::Auto420;
                qmsg.max_bitrate_mbps = static_cast<std::uint16_t>(
                    max_bitrate_mbps_.load(std::memory_order_acquire));
                if (session_->request_stream_quality(qmsg) == SessionCommandStatus::Ok) {
                    quality_dirty_.store(false, std::memory_order_release);
                }
            }
        }
        if (color_profile_dirty_.load(std::memory_order_acquire) &&
            session_ != nullptr &&
            session_->state() == SessionState::Streaming) {
            const auto host_caps_flags = session_->host_capabilities().input_capabilities;
            const bool host_supports_color =
                (host_caps_flags & protocol::kInputCapColorProfile) != 0;
            const bool host_supports_hdr10 =
                (host_caps_flags & protocol::kInputCapHdr10) != 0;
            if (!host_supports_color) {
                color_profile_dirty_.store(false, std::memory_order_release);
                active_color_profile_.store(0, std::memory_order_release);
                active_dynamic_range_.store(0, std::memory_order_release);
                if (decoder_ != nullptr) {
                    decoder_->SetColorProfileState(0, 0, decoder_is_10bit_);
                }
            } else {
                int effective_dr = dynamic_range_mode_.load(std::memory_order_acquire);
                if (!host_supports_hdr10 || !CanUseHardwareMain10()) {
                    effective_dr = 0;
                } else if (effective_dr == 2 && !client_supports_hdr10_display_) {
                    effective_dr = 1;
                }
                protocol::ColorProfileMessage cmsg{};
                cmsg.flags = 0;
                cmsg.color_mode = static_cast<protocol::ColorProfileMode>(
                    color_profile_mode_.load(std::memory_order_acquire));
                cmsg.dynamic_range_mode = static_cast<protocol::DynamicRangeMode>(effective_dr);
                cmsg = protocol::sanitize_outgoing_color_profile(cmsg, host_supports_hdr10);
                if (session_->send_color_profile(cmsg) == SessionCommandStatus::Ok) {
                    color_profile_dirty_.store(false, std::memory_order_release);
                    if (!host_supports_hdr10) {
                        active_dynamic_range_.store(0, std::memory_order_release);
                    }
                }
            }
        }
        if (has_pending_touchbar_.exchange(false, std::memory_order_acq_rel)) {
            std::deque<protocol::ReceivedTouchBarMessage> pending_tb;
            {
                std::lock_guard lock(mutex_);
                pending_tb.swap(touchbar_outbound_queue_);
            }
            for (const auto &tb_msg : pending_tb) {
                if (session_ != nullptr) {
                    (void)session_->send_touch_bar_message(tb_msg.opcode, tb_msg.body);
                }
            }
        }
        if (has_pending_clipboard_.exchange(false, std::memory_order_acq_rel)) {
            std::deque<std::string> pending_clip;
            {
                std::lock_guard lock(mutex_);
                pending_clip.swap(clipboard_outbound_queue_);
            }
            for (const auto &clip_utf8 : pending_clip) {
                if (session_ != nullptr) {
                    (void)session_->send_clipboard_text(clip_utf8);
                }
            }
        }
        if (has_pending_mic_control_.exchange(false, std::memory_order_acq_rel)) {
            std::deque<protocol::MicControlMessage> pending_mic_ctrl;
            {
                std::lock_guard lock(mutex_);
                pending_mic_ctrl.swap(mic_.control_outbound_queue);
            }
            for (const auto &mmsg : pending_mic_ctrl) {
                if (session_ != nullptr) {
                    (void)session_->send_mic_control(mmsg);
                }
            }
        }
        if (has_pending_mic_uplink_.exchange(false, std::memory_order_acq_rel)) {
            std::deque<protocol::AudioFrame> pending_uplink;
            bool allow_send = false;
            {
                std::lock_guard lock(mutex_);
                allow_send = mic_.active && !mic_.muted &&
                             lifecycle_ != "background" &&
                             mic_.active_session_gen == mic_.session_gen &&
                             mic_.active_request_gen == mic_.request_gen;
                if (allow_send) {
                    pending_uplink.swap(mic_.uplink_queue);
                } else {
                    mic_.uplink_queue.clear();
                }
            }
            if (allow_send) {
                const std::uint64_t uplink_now_us = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now().time_since_epoch())
                        .count());
                for (const auto &uframe : pending_uplink) {
                    if (session_ != nullptr) {
                        (void)session_->send_uplink_audio_frame(uframe, uplink_now_us);
                    }
                }
            }
        }

        session_->pump();
        ObserveAutoRecovery(platform::RecoveryRequestSource::Unknown,
                            SteadyNowNs());

        if (config_dirty_.exchange(false, std::memory_order_acq_rel)) {
            bool dirty = false;
            bool release = false;
            bool foreground_recovery = false;
            {
                std::lock_guard lock(mutex_);
                dirty = profile_dirty_;
                release = release_requested_;
                release_requested_ = false;
                foreground_recovery = foreground_recovery_requested_;
                foreground_recovery_requested_ = false;
            }
            if (release && decoder_ != nullptr) {
                CloseAndResetDecoder();
                std::lock_guard lock(mutex_);
                performance_diagnostics_.ObserveDecoderRebuild(
                    session_idr_rejects_, SteadyNowNs());
                decoder_stream_id_ = 0;
            }
            ApplyPendingSurface();
            if (dirty) {
                (void)EnsureDecoder();
            }
            if (foreground_recovery &&
                session_->state() == SessionState::Streaming &&
                session_->work_mode() != protocol::WorkMode::KeyboardTrackpad &&
                session_->work_mode() != protocol::WorkMode::DrawingTablet) {
                RecoverDecoder("foreground_resume");
            }
        }

        if (session_->state() == SessionState::Streaming) {
            std::uint32_t current_stream_id = 0;
            {
                std::lock_guard lock(mutex_);
                if (active_stream_.has_value()) {
                    current_stream_id = active_stream_->video_stream_id;
                }
            }
            if (current_stream_id != 0) {
                const auto now_us = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now().time_since_epoch())
                        .count());
                (void)lan_client.ensure_video_config(*session_, current_stream_id, 0, now_us);
            }
        }

        DrainAudio(&lan_client);
        DrainLanVideo(lan_client);
        DrainMicControl();
        DrainTouchBar();
        DrainClipboard();
        bool ran_lan_recovery = false;
        if (decoder_ != nullptr && decoder_->consume_recovery_request()) {
            RecoverDecoder("decoder_error");
            ran_lan_recovery = true;
        } else if (pending_decoder_recovery_) {
            RecoverDecoder(pending_decoder_recovery_reason_ != nullptr
                               ? pending_decoder_recovery_reason_
                               : "deferred_recovery");
            ran_lan_recovery = true;
        }
        if (ran_lan_recovery) {
            (void)lan_client.flush_tx();
        }

        const SessionState current_state = session_->state();
        if (current_state == SessionState::Streaming) {
            if (!was_streaming_on_link) {
                lan_auto_reconnect_attempts_ = 0;
                std::lock_guard lock(mutex_);
                performance_diagnostics_.NoteReconnectCompleted(
                    SteadyNowNs());
            }
            was_streaming_on_link = true;
            const auto sync_now = std::chrono::steady_clock::now();
            if (last_clock_sync_.time_since_epoch().count() == 0 ||
                sync_now - last_clock_sync_ >= std::chrono::seconds(1)) {
                (void)session_->request_clock_sync();
                last_clock_sync_ = sync_now;
            }
        }
        const auto lan_now = std::chrono::steady_clock::now();
        const bool lan_watchdog_due =
            (lan_now - last_lan_watchdog_at) >= std::chrono::milliseconds(200);
        if (woke_by_eventfd || lan_watchdog_due ||
            current_state != last_published_state ||
            session_->is_terminal()) {
            last_published_state = current_state;
            last_lan_watchdog_at = lan_now;
            const VideoDecoder::Stats latest_decoder =
                decoder_ != nullptr ? decoder_->stats() : VideoDecoder::Stats{};
            if (latest_decoder.frames_rendered != lan_last_rendered_seen_) {
                lan_last_rendered_seen_ = latest_decoder.frames_rendered;
                if (latest_decoder.frames_rendered > 0) {
                    lan_recovery_coordinator_.OnFrameRendered();
                }
            }
            const auto lstats_for_watchdog = lan_client.stats();
            std::string current_lifecycle;
            std::uint32_t current_stream_id_for_wd = 0;
            {
                std::lock_guard lock(mutex_);
                current_lifecycle = lifecycle_;
                current_stream_id_for_wd = decoder_stream_id_;
            }
            LanWatchdogSample wd_sample{};
            wd_sample.now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                lan_now.time_since_epoch()).count();
            wd_sample.is_streaming = (current_state == SessionState::Streaming);
            wd_sample.work_mode = static_cast<int>(session_->work_mode());
            wd_sample.is_video_work_mode =
                session_->work_mode() != protocol::WorkMode::KeyboardTrackpad &&
                session_->work_mode() != protocol::WorkMode::DrawingTablet;
            wd_sample.surface_attached =
                decoder_ != nullptr && decoder_->surface_attached();
            wd_sample.is_background = (current_lifecycle == "background");
            wd_sample.stream_id = current_stream_id_for_wd;
            wd_sample.frames_received = frames_received_;
            wd_sample.frames_dropped_waiting_keyframe =
                latest_decoder.frames_dropped_waiting_keyframe;
            wd_sample.frames_submitted = latest_decoder.frames_submitted;
            wd_sample.frames_rendered = latest_decoder.frames_rendered;
            wd_sample.lan_unrecoverable = lstats_for_watchdog.unrecoverable_frames;
            wd_sample.waiting_for_keyframe = latest_decoder.waiting_for_keyframe;
            wd_sample.deferred_idr_pending = latest_decoder.deferred_idr_pending;
            wd_sample.idr_response_window_until_ms =
                lan_recovery_coordinator_.response_window_until_ms();
            if (lan_stall_watchdog_.Evaluate(wd_sample) ==
                LanRecoveryAction::RecoverDecoder) {
                RecoverDecoder("lan_render_stall");
                (void)lan_client.flush_tx();
            }
            const auto clock_est = session_->clock_estimate();
            const auto host_caps = session_->host_capabilities();
            const auto tablet_info = session_->tablet_target_info();
            const int cur_wm = static_cast<int>(session_->work_mode());
            const auto rej_count = session_->work_mode_rejection_count();
            const auto wm_ack_rev = session_->work_mode_ack_revision();
            const bool clip_negotiated = session_->clipboard_sync_negotiated();
            const auto color_rev = session_->color_profile_revision();
            if (color_rev != last_color_profile_rev_) {
                last_color_profile_rev_ = color_rev;
                const auto ack = session_->color_profile();
                const int effective_mode = static_cast<int>(ack.color_mode);
                const int effective_dr = static_cast<int>(ack.dynamic_range_mode);
                const bool fallback_8bit =
                    ((ack.flags & protocol::kColorProfileFlagFallback8Bit) != 0) ||
                    runtime_main10_fallback_.load(std::memory_order_acquire);
                active_color_profile_.store(effective_mode, std::memory_order_release);
                active_dynamic_range_.store(effective_dr, std::memory_order_release);
                hdr_fallback_8bit_.store(fallback_8bit, std::memory_order_release);
                if (decoder_ != nullptr) {
                    decoder_->SetColorProfileState(
                        effective_mode, effective_dr, decoder_is_10bit_);
                }
            }
            const auto lstats = lan_client.stats();
            std::lock_guard lock(mutex_);
            decoder_stats_ = latest_decoder;
            rx_bytes_ = lan_client.tcp_rx_bytes();
            if (work_mode_ != cur_wm) {
                ResetReadinessStateLocked();
            }
            work_mode_ = cur_wm;
            work_mode_rejection_count_ = rej_count;
            work_mode_ack_revision_ = wm_ack_rev;
            host_capabilities_ = host_caps;
            clipboard_sync_negotiated_ = clip_negotiated;
            tablet_target_width_ =
                tablet_info.has_value() ? tablet_info->target_width_px : 0;
            tablet_target_height_ =
                tablet_info.has_value() ? tablet_info->target_height_px : 0;
            lan_is_usb_ip_ = lstats.is_usb_ip;
            if (lstats.is_usb_ip) {
                lan_transport_label_ =
                    lstats.udp_active ? "lan_usb_ip_udp_fec" : "lan_usb_ip_tcp";
            } else {
                lan_transport_label_ =
                    lstats.udp_active ? "lan_udp_fec" : "lan_tcp";
            }
            lan_ip_ = lstats.host_ip;
            lan_host_name_ = lstats.host_name;
            lan_fingerprint_ = lstats.host_fingerprint;
            lan_loss_pct_ = static_cast<double>(lstats.loss_ppm) / 10000.0;
            lan_fec_recovered_ = lstats.fec_recovered_frames;
            lan_unrecoverable_ = lstats.unrecoverable_frames;
            lan_bitrate_kbps_ = lstats.rx_bitrate_kbps;
            if (clock_est.has_value()) {
                link_rtt_ms_ = static_cast<double>(clock_est->rtt_ns) / 1'000'000.0;
                lan_rtt_ms_ = link_rtt_ms_;
                clock_offset_us_ = clock_est->offset_ns / 1000LL;
            } else if (lstats.rtt_us > 0) {
                lan_rtt_ms_ = static_cast<double>(lstats.rtt_us) / 1000.0;
            }
            session_state_ = StateName(current_state);
            if (current_state == SessionState::Streaming) {
                last_error_.clear();
                lan_error_.clear();
            }
            if (session_->failure().has_value()) {
                session_failure_ =
                    std::string(protocol::session_failure_name(*session_->failure()));
            }
        }
        if (!session_->is_terminal()) {
            const VideoDecoder::Stats rd_decoder =
                decoder_ != nullptr ? decoder_->stats() : VideoDecoder::Stats{};
            UpdateSessionReadiness(rd_decoder);
        }

        const std::uint64_t perf_now_ns = SteadyNowNs();
        const bool perf_due =
            last_perf_sample_ns == 0 ||
            perf_now_ns >= last_perf_sample_ns + kPerformanceSampleIntervalNs;
        if (perf_due || current_state != last_published_state ||
            session_->is_terminal()) {
            const VideoDecoder::Stats perf_decoder =
                decoder_ != nullptr ? decoder_->stats() : VideoDecoder::Stats{};
            const auto perf_lan_stats = lan_client.stats();
            ObservePerformance(perf_now_ns, perf_decoder, 0,
                               &perf_lan_stats);
            last_perf_sample_ns = perf_now_ns;
        }

        if (session_->is_terminal()) {
            const auto term_failure = session_->failure();
            const bool transient_lan_drop =
                was_streaming_on_link && have_trusted_reconnect_req &&
                !stop_requested_.load() && term_failure.has_value() &&
                (*term_failure == protocol::SessionFailure::IoError ||
                 *term_failure == protocol::SessionFailure::HeartbeatTimeout ||
                 *term_failure == protocol::SessionFailure::InitialIdrTimeout ||
                 *term_failure == protocol::SessionFailure::UnexpectedMessage);
            if (transient_lan_drop && lan_auto_reconnect_attempts_ < 3) {
                ++lan_auto_reconnect_attempts_;
                req = trusted_reconnect_req;
                {
                    std::lock_guard lock(mutex_);
                    ResetReadinessStateLocked();
                    session_state_ = "reconnecting";
                    host_capabilities_ = protocol::HostCapabilities{};
                    input_queue_.clear();
                    input_seq_queue_.clear();
                    has_pending_input_.store(false, std::memory_order_release);
                    text_input_outbound_queue_.clear();
                    text_input_seq_queue_.clear();
                    next_outbound_input_seq_ = 0;
                    has_pending_text_input_.store(false, std::memory_order_release);
                    performance_diagnostics_.NoteReconnectAttempt(
                        "lan_auto_recover", SteadyNowNs());
                }
                OH_LOG_WARN(LOG_APP,
                            "LAN transient failure=%{public}s; scheduling trusted auto-reconnect %{public}d/3",
                            protocol::session_failure_name(*term_failure).data(),
                            lan_auto_reconnect_attempts_);
                reconnect = true;
                break;
            }
            {
                std::lock_guard lock(mutex_);
                session_state_ = "disconnected";
                host_capabilities_ = protocol::HostCapabilities{};
                input_queue_.clear();
                input_seq_queue_.clear();
                has_pending_input_.store(false, std::memory_order_release);
                text_input_outbound_queue_.clear();
                text_input_seq_queue_.clear();
                next_outbound_input_seq_ = 0;
                has_pending_text_input_.store(false, std::memory_order_release);
            }
            NoteDisconnectForObservation(
                term_failure.has_value()
                    ? std::string(protocol::session_failure_name(
                          *term_failure))
                    : std::string("lan_session_terminal"));
            disconnect_recorded = true;
            break;
        }
    }

    // Stop the dedicated UDP RX thread and clear audio callback first so no
    // callback runs during teardown.
    lan_client.set_udp_audio_callback(nullptr);
    lan_client.stop_udp_rx_thread();
    timer.Stop();
    CloseAndResetDecoder();
    if (audio_player_ != nullptr) {
        audio_player_->Close();
        audio_player_.reset();
    }
    StopMicCaptureInternal();
    last_audio_frame_at_ = {};
    {
        std::lock_guard lock(mutex_);
        audio_active_ = false;
        audio_diag_ = AudioDiagnostics{};
        host_capabilities_ = protocol::HostCapabilities{};
        clipboard_sync_negotiated_ = false;
        clipboard_outbound_queue_.clear();
        has_pending_clipboard_.store(false, std::memory_order_release);
        text_input_outbound_queue_.clear();
        text_input_seq_queue_.clear();
        next_outbound_input_seq_ = 0;
        has_pending_text_input_.store(false, std::memory_order_release);
        input_queue_.clear();
        input_seq_queue_.clear();
        has_pending_input_.store(false, std::memory_order_release);
        session_state_ =
            (reconnect && !stop_requested_.load()) ? "starting" : "disconnected";
    }
    session_.reset();
    lan_client.disconnect();
    {
        std::lock_guard lock(mutex_);
        if (reconnect && !stop_requested_.load()) {
            input_queue_.clear();
            input_seq_queue_.clear();
            pen_input_queue_.clear();
            text_input_outbound_queue_.clear();
            text_input_seq_queue_.clear();
            has_pending_text_input_.store(false, std::memory_order_release);
            touchbar_outbound_queue_.clear();
            session_state_ = "starting";
            lan_transport_label_ = "lan_connecting";
            decoder_stats_ = {};
            rx_bytes_ = 0;
            active_codec_.clear();
            active_resolution_.clear();
            ++sessions_started_;
            return true;
        }
        if (!disconnect_recorded && !stop_requested_.load()) {
            performance_diagnostics_.NoteDisconnect(
                "lan_worker_exit", performance_generation_,
                performance_generation_, UnixNowMs());
        }
        ++worker_exits_;
        if (session_state_ != "error") {
            session_state_ = "stopped";
        }
        lan_is_usb_ip_ = false;
        lan_user_initiated_ = false;
        lan_transport_label_ = "none";
    }
    return false;
}

std::string DeviceEngine::SnapshotJson() const
{
    std::lock_guard lock(mutex_);
    std::ostringstream json;
    const VideoDecoder::Stats decoder_stats = decoder_stats_;
    json << "{"
         << "\"session\":\"" << session_state_ << "\","
         << "\"failure\":\"" << session_failure_ << "\","
         << "\"profile\":\"" << negotiated_ << "\","
         << "\"codec\":\"" << active_codec_ << "\","
         << "\"resolution\":\"" << active_resolution_ << "\","
         << "\"preferredCodec\":\"" << preferred_codec_ << "\","
         << "\"preferredRefreshHz\":" << preferred_refresh_hz_ << ","
         << "\"preferredRefreshLabel\":\""
         << (preferred_refresh_hz_ > 0
                 ? (protocol::format_refresh_hz(
                        static_cast<std::uint16_t>(preferred_refresh_hz_)) +
                    " Hz")
                 : "自动")
         << "\","
         << "\"preferredResolution\":\""
         << (preferred_width_ > 0 && preferred_height_ > 0
                 ? (std::to_string(preferred_width_) + "x" +
                    std::to_string(preferred_height_))
                 : "auto")
         << "\","
         << "\"displayResolution\":\"" << display_width_ << "x"
         << display_height_ << "\","
         << "\"displayRefreshHz\":" << display_refresh_hz_ << ","
         << "\"rxBytes\":" << rx_bytes_ << ","
         << "\"lifecycle\":\"" << lifecycle_ << "\","
         << "\"surface\":\"" << (surface_id_.empty() ? "none" : "attached") << "\","
         << "\"surface_generation\":" << surface_generation_.load(std::memory_order_acquire) << ","
         << "\"framesReceived\":" << frames_received_.load(std::memory_order_relaxed) << ","
         << "\"framesDropped\":" << frames_dropped_ << ","
         << "\"decoderRendered\":" << decoder_stats.frames_rendered << ","
         << "\"decoderKeyframesRendered\":" << decoder_stats.keyframes_rendered << ","
         << "\"decoderSubmitted\":" << decoder_stats.frames_submitted << ","
         << "\"decoderDropped\":" << decoder_stats.frames_dropped << ","
         << "\"decoderWaitingKeyframeDrops\":" << decoder_stats.frames_dropped_waiting_keyframe << ","
         << "\"decoderWaitingForKeyframe\":" << (decoder_stats.waiting_for_keyframe ? "true" : "false") << ","
         << "\"decoderDeferredIdrPending\":" << (decoder_stats.deferred_idr_pending ? "true" : "false") << ","
         << "\"decoderErrors\":" << decoder_stats.output_errors << ","
         << "\"decoderPushMaxGapMs\":" << decoder_stats.push_max_gap_ms << ","
         << "\"decoderPushAvgGapMs\":" << decoder_stats.push_avg_gap_ms << ","
         << "\"decoderOutMinGapMs\":" << decoder_stats.out_min_gap_ms << ","
         << "\"decoderOutAvgGapMs\":" << decoder_stats.out_avg_gap_ms << ","
         << "\"decoderOutMaxGapMs\":" << decoder_stats.out_max_gap_ms << ","
         << "\"decoderFrames5s\":" << decoder_stats.frames_5s << ","
         << "\"decoderPushJitter2x\":" << decoder_stats.push_jitter_2x_frames << ","
         << "\"decoderPushJitter3x\":" << decoder_stats.push_jitter_3x_frames << ","
         << "\"decoderOutJitter2x\":" << decoder_stats.out_jitter_2x_frames << ","
         << "\"decoderOutJitter3x\":" << decoder_stats.out_jitter_3x_frames << ","
         << "\"decoderQueueWaitAvgMs\":" << decoder_stats.queue_wait_avg_ms << ","
         << "\"decoderQueueWaitMaxMs\":" << decoder_stats.queue_wait_max_ms << ","
         << "\"decoderQueueDepthMax\":" << decoder_stats.queue_depth_max << ","
         << "\"decoderWinPushMaxGapMs\":" << decoder_stats.win_push_max_gap_ms << ","
         << "\"decoderWinOutMinGapMs\":" << decoder_stats.win_out_min_gap_ms << ","
         << "\"decoderWinOutAvgGapMs\":" << decoder_stats.win_out_avg_gap_ms << ","
         << "\"decoderWinOutMaxGapMs\":" << decoder_stats.win_out_max_gap_ms << ","
         << "\"decoderWinFrames\":" << decoder_stats.win_frames << ","
         << "\"decodeAvgMs\":" << decoder_stats.decode_avg_ms << ","
         << "\"linkRttMs\":" << link_rtt_ms_ << ","
         << "\"decoderOpens\":" << decoder_opens_ << ","
         << "\"decoderRecoveries\":" << decoder_recoveries_ << ","
         << "\"inputSent\":" << input_events_sent_ << ","
         << "\"inputRejected\":" << input_events_rejected_ << ","
         << "\"sessions\":" << sessions_started_ << ","
         << "\"workerExits\":" << worker_exits_ << ","
         << "\"workMode\":" << work_mode_ << ","
         << "\"workModeRejectionCount\":" << work_mode_rejection_count_ << ","
         << "\"workModeAckRevision\":" << work_mode_ack_revision_ << ","
         << "\"streamQualityPreset\":" << stream_quality_preset_.load(std::memory_order_acquire) << ","
         << "\"maxBitrateMbps\":" << max_bitrate_mbps_.load(std::memory_order_acquire) << ","
         << "\"hostOs\":\"" << protocol::host_os_name(host_capabilities_.host_os) << "\","
         << "\"trackpadBackend\":\"" << protocol::trackpad_backend_name(host_capabilities_.trackpad_backend) << "\","
         << "\"inputCapabilities\":" << host_capabilities_.input_capabilities << ","
         << "\"hostSupportsMirrorDisplay\":" << ((host_capabilities_.input_capabilities & protocol::kInputCapMirrorDisplay) != 0 ? "true" : "false") << ","
         << "\"hostSupportsStreamQuality\":" << ((host_capabilities_.input_capabilities & protocol::kInputCapStreamQuality) != 0 ? "true" : "false") << ","
         << "\"hostSupportsStylusPen\":" << ((host_capabilities_.input_capabilities & protocol::kInputCapStylusPen) != 0 ? "true" : "false") << ","
         << "\"hostSupportsCanvasNativeTouch\":" << ((host_capabilities_.input_capabilities & protocol::kInputCapCanvasNativeTouch) != 0 ? "true" : "false") << ","
         << "\"hostSupportsColorProfile\":" << ((host_capabilities_.input_capabilities & protocol::kInputCapColorProfile) != 0 ? "true" : "false") << ","
         << "\"hostSupportsHdr10\":" << ((host_capabilities_.input_capabilities & protocol::kInputCapHdr10) != 0 ? "true" : "false") << ","
         << "\"hostSupportsMicUplink\":" << ((host_capabilities_.input_capabilities & protocol::kInputCapMicUplink) != 0 ? "true" : "false") << ","
         << "\"colorProfileMode\":" << color_profile_mode_.load(std::memory_order_acquire) << ","
         << "\"activeColorProfile\":" << active_color_profile_.load(std::memory_order_acquire) << ","
         << "\"clientSupportsHevcMain10\":" << (client_supports_hevc_main10_ ? "true" : "false") << ","
         << "\"clientSupportsHdr10Display\":" << (client_supports_hdr10_display_ ? "true" : "false") << ","
         << "\"dynamicRangeMode\":" << dynamic_range_mode_.load(std::memory_order_acquire) << ","
         << "\"activeDynamicRange\":" << active_dynamic_range_.load(std::memory_order_acquire) << ","
         << "\"activePixelFormat\":\"" << active_pixel_format_ << "\","
         << "\"hdrFallback8Bit\":" << (hdr_fallback_8bit_.load(std::memory_order_acquire) ? "true" : "false") << ","
         << "\"hostSupportsClipboardSync\":" << (clipboard_sync_negotiated_ ? "true" : "false") << ","
         << "\"hostSupportsTextInput\":" << ((host_capabilities_.input_capabilities & protocol::kInputCapTextInput) != 0 ? "true" : "false") << ","
         << "\"tabletTargetWidth\":" << tablet_target_width_ << ","
         << "\"tabletTargetHeight\":" << tablet_target_height_ << ","
         << "\"audioActive\":" << (audio_active_ ? "true" : "false") << ","
         << "\"audioFillMs\":" << audio_diag_.ring.fill_ms << ","
         << "\"audioTargetMs\":" << audio_diag_.ring.target_ms << ","
         << "\"audioRatePpm\":" << audio_diag_.ring.rate_ppm << ","
         << "\"audioUnderruns\":" << audio_diag_.ring.underrun_count << ","
         << "\"audioTrims\":" << audio_diag_.ring.trim_count << ","
         << "\"audioMode\":\"" << JsonEscape(audio_diag_.mode) << "\","
         << "\"micRequested\":" << (mic_.requested ? "true" : "false") << ","
         << "\"micActive\":" << (mic_.active ? "true" : "false") << ","
         << "\"micMuted\":" << (mic_.muted ? "true" : "false") << ","
         << "\"micAecNsEnabled\":" << (mic_.aec_ns_enabled ? "true" : "false") << ","
         << "\"micDriverUnavailable\":" << (mic_driver_unavailable_.load(std::memory_order_acquire) ? "true" : "false") << ","
         << "\"micHostAck\":" << (mic_host_ack_.load(std::memory_order_acquire) ? "true" : "false") << ","
         << "\"micRms\":" << mic_rms_level_.load(std::memory_order_acquire) << ","
         << "\"micControlSeq\":" << mic_.control_seq << ","
         << "\"micSessionGen\":" << mic_.session_gen << ","
         << "\"micRequestGen\":" << mic_.request_gen << ","
         << "\"transport\":\"" << JsonEscape(lan_transport_label_) << "\","
         << "\"lanIsUsbIp\":" << (lan_is_usb_ip_ ? "true" : "false") << ","
         << "\"lanIp\":\"" << JsonEscape(lan_ip_) << "\","
         << "\"lanHostName\":\"" << JsonEscape(lan_host_name_) << "\","
         << "\"lanFingerprint\":\"" << JsonEscape(lan_fingerprint_) << "\","
         << "\"lanRttMs\":" << lan_rtt_ms_ << ","
         << "\"lanLossPct\":" << lan_loss_pct_ << ","
         << "\"lanFecRecovered\":" << lan_fec_recovered_ << ","
         << "\"lanUnrecoverable\":" << lan_unrecoverable_ << ","
         << "\"lanBitrateKbps\":" << lan_bitrate_kbps_ << ","
         << "\"lanError\":\"" << JsonEscape(lan_error_) << "\","
         << "\"performance\":"
         << performance_diagnostics_.ToJson(SteadyNowNs()) << ","
         << "\"error\":\"" << JsonEscape(last_error_) << "\""
         << "}";
    return json.str();
}

std::string DeviceEngine::TouchBarStateJson() const
{
    std::lock_guard lock(mutex_);
    const std::uint64_t now_us = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
    std::ostringstream json;
    json << "{"
         << "\"version\":" << touchbar_version_ << ","
         << "\"mediaVersion\":" << tb_media_version_ << ","
         << "\"artVersion\":" << tb_art_version_ << ","
         << "\"spectrumVersion\":" << tb_spectrum_version_ << ","
         << "\"supported\":" << ((host_capabilities_.input_capabilities & protocol::kInputCapTouchBar) != 0 ? "true" : "false") << ","
         << "\"grantedMask\":" << touchbar_granted_mask_ << ","
         << "\"deviceNowUs\":" << now_us << ","
         << "\"clockOffsetUs\":" << clock_offset_us_ << ",";

    if (tb_system_.has_value()) {
        const auto &s = *tb_system_;
        json << "\"system\":{"
             << "\"appCategory\":" << static_cast<int>(s.app_category) << ","
             << "\"stateFlags\":" << s.state_flags << ","
             << "\"volumePct\":" << static_cast<int>(s.volume_pct) << ","
             << "\"brightnessPct\":" << static_cast<int>(s.brightness_pct) << ","
             << "\"cpuPct\":" << static_cast<int>(s.cpu_pct) << ","
             << "\"memPct\":" << static_cast<int>(s.mem_pct) << ","
             << "\"batteryPct\":" << static_cast<int>(s.battery_pct) << ","
             << "\"imeMode\":" << static_cast<int>(s.ime_mode) << ","
             << "\"hostEpochMs\":" << s.host_epoch_ms << ","
             << "\"appId\":\"" << JsonEscape(s.app_id) << "\","
             << "\"appName\":\"" << JsonEscape(s.app_name) << "\","
             << "\"imeLabel\":\"" << JsonEscape(s.ime_label) << "\""
             << "},";
    } else {
        json << "\"system\":null,";
    }

    if (tb_media_.has_value()) {
        const auto &m = *tb_media_;
        json << "\"media\":{"
             << "\"version\":" << tb_media_version_ << ","
             << "\"playbackState\":" << static_cast<int>(m.playback_state) << ","
             << "\"mediaFlags\":" << m.media_flags << ","
             << "\"trackId\":" << m.track_id << ","
             << "\"durationMs\":" << m.duration_ms << ","
             << "\"positionMs\":" << m.position_ms << ","
             << "\"playbackRateX1000\":" << m.playback_rate_x1000 << ","
             << "\"anchorHostUs\":" << m.anchor_host_us << ","
             << "\"rxDeviceUs\":" << tb_media_rx_us_ << ","
             << "\"title\":\"" << JsonEscape(m.title) << "\","
             << "\"artist\":\"" << JsonEscape(m.artist) << "\","
             << "\"album\":\"" << JsonEscape(m.album) << "\","
             << "\"sourceApp\":\"" << JsonEscape(m.source_app) << "\""
             << "},";
    } else {
        json << "\"media\":null,";
    }

    if (tb_lyric_.has_value()) {
        const auto &l = *tb_lyric_;
        json << "\"lyric\":{"
             << "\"flags\":" << static_cast<int>(l.lyric_flags) << ","
             << "\"trackId\":" << l.track_id << ","
             << "\"lineIndex\":" << l.line_index << ","
             << "\"startMs\":" << l.line_start_ms << ","
             << "\"endMs\":" << l.line_end_ms << ","
             << "\"text\":\"" << JsonEscape(l.text) << "\","
             << "\"sub\":\"" << JsonEscape(l.sub_text) << "\","
             << "\"next\":\"" << JsonEscape(l.next_text) << "\","
             << "\"words\":[";
        for (std::size_t i = 0; i < l.word_spans.size(); ++i) {
            if (i > 0) json << ",";
            json << "[" << l.word_spans[i].offset_ms << ","
                 << static_cast<int>(l.word_spans[i].duration_x10_ms) << ","
                 << static_cast<int>(l.word_spans[i].utf8_byte_len) << "]";
        }
        json << "]},";
    } else {
        json << "\"lyric\":null,";
    }

    if (tb_art_.has_value()) {
        const auto &a = *tb_art_;
        const char *mime = a.image_format == protocol::TouchBarArtFormat::WebP
                               ? "image/webp"
                               : (a.image_format == protocol::TouchBarArtFormat::Png
                                      ? "image/png"
                                      : "image/jpeg");
        json << "\"art\":{"
             << "\"version\":" << tb_art_version_ << ","
             << "\"trackId\":" << a.track_id << ","
             << "\"r\":" << static_cast<int>(a.accent_r) << ","
             << "\"g\":" << static_cast<int>(a.accent_g) << ","
             << "\"b\":" << static_cast<int>(a.accent_b) << ","
             << "\"dataUri\":\"data:" << mime << ";base64," << tb_art_base64_ << "\""
             << "},";
    } else {
        json << "\"art\":null,";
    }

    if (tb_spectrum_.has_value()) {
        const auto &sp = *tb_spectrum_;
        json << "\"spectrum\":{"
             << "\"version\":" << tb_spectrum_version_ << ","
             << "\"seq\":" << sp.frame_seq << ","
             << "\"peak\":" << static_cast<int>(sp.peak_level) << ","
             << "\"silent\":" << ((sp.flags & protocol::kTbSpectrumFlagSilent) != 0 ? "true" : "false") << ","
             << "\"bands\":[";
        for (std::size_t i = 0; i < sp.bands.size(); ++i) {
            if (i > 0) json << ",";
            json << static_cast<int>(sp.bands[i]);
        }
        json << "]}";
    } else {
        json << "\"spectrum\":null";
    }

    json << "}";
    return json.str();
}

}  // namespace deskmate::device
