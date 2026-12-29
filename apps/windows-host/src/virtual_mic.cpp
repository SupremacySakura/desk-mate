#include "deskmate/windows/virtual_mic.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <audioclient.h>
#include <avrt.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#endif

namespace deskmate::windows {

namespace {

std::string to_lower_ascii(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  for (const char ch : input) {
    out.push_back(static_cast<char>(
        std::tolower(static_cast<unsigned char>(ch))));
  }
  return out;
}

#ifdef _WIN32
constexpr GUID kMicKsSubtypePcm = {
    0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
constexpr GUID kMicKsSubtypeIeeeFloat = {
    0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
// PKEY_Device_FriendlyName: {A45C254E-DF1C-4EFD-8020-67D146A850E0}, pid 14.
// Defined locally so MSVC builds do not depend on INITGUID or header order
// with <functiondiscoverykeys_devpkey.h>.
constexpr PROPERTYKEY kDeviceFriendlyNameKey = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}},
    14};

// Undocumented Vista–Win11 COM class & interface for switching the default
// audio endpoint without requiring external headers or third-party libraries.
constexpr CLSID kClsidPolicyConfigClient = {
    0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}};
constexpr IID kIidPolicyConfig = {
    0xf8679f50, 0x850a, 0x41cf, {0x9c, 0x72, 0x43, 0x0f, 0x29, 0x02, 0x90, 0xc8}};

struct DeviceShareMode;

// Exact vtable layout matching Windows IPolicyConfig (12 methods after IUnknown):
//  0..2  IUnknown
//  3     GetMixFormat
//  4     GetDeviceFormat
//  5     ResetDeviceFormat
//  6     SetDeviceFormat
//  7     GetProcessingPeriod
//  8     SetProcessingPeriod
//  9     GetShareMode
//  10    SetShareMode
//  11    GetPropertyValue
//  12    SetPropertyValue
//  13    SetDefaultEndpoint
//  14    SetEndpointVisibility
struct IPolicyConfig : public IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, WAVEFORMATEX**) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, WAVEFORMATEX**) = 0;
  virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
  virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, WAVEFORMATEX*,
                                                    WAVEFORMATEX*) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64,
                                                        PINT64) = 0;
  virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, DeviceShareMode*) = 0;
  virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, DeviceShareMode*) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, BOOL,
                                                     const PROPERTYKEY&,
                                                     PROPVARIANT*) = 0;
  virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, BOOL,
                                                     const PROPERTYKEY&,
                                                     PROPVARIANT*) = 0;
  virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR wszDeviceId,
                                                       ERole role) = 0;
  virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};

std::string wide_to_utf8(const wchar_t* wide) {
  if (wide == nullptr || wide[0] == L'\0') {
    return {};
  }
  const int len = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0,
                                      nullptr, nullptr);
  if (len <= 1) {
    return {};
  }
  std::string out(static_cast<std::size_t>(len - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), len, nullptr, nullptr);
  return out;
}

std::wstring utf8_to_wide(const std::string& utf8) {
  if (utf8.empty()) {
    return {};
  }
  const int len = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
  if (len <= 1) {
    return {};
  }
  std::wstring out(static_cast<std::size_t>(len - 1), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, out.data(), len);
  return out;
}

std::string read_device_id_utf8(IMMDevice* dev) {
  if (dev == nullptr) {
    return {};
  }
  LPWSTR id_w = nullptr;
  if (FAILED(dev->GetId(&id_w)) || id_w == nullptr) {
    return {};
  }
  std::string id = wide_to_utf8(id_w);
  CoTaskMemFree(id_w);
  return id;
}

std::string find_vbcable_capture_id(IMMDeviceEnumerator* enumerator,
                                    std::string* friendly_name_out = nullptr) {
  if (friendly_name_out != nullptr) {
    friendly_name_out->clear();
  }
  if (enumerator == nullptr) {
    return {};
  }
  IMMDeviceCollection* collection = nullptr;
  HRESULT hr = enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE,
                                              &collection);
  if (FAILED(hr) || collection == nullptr) {
    return {};
  }
  UINT count = 0;
  std::string matched_id;
  if (SUCCEEDED(collection->GetCount(&count))) {
    for (UINT i = 0; i < count; ++i) {
      IMMDevice* dev = nullptr;
      if (FAILED(collection->Item(i, &dev)) || dev == nullptr) {
        continue;
      }
      IPropertyStore* props = nullptr;
      if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) &&
          props != nullptr) {
        PROPVARIANT var_name;
        PropVariantInit(&var_name);
        if (SUCCEEDED(props->GetValue(kDeviceFriendlyNameKey, &var_name)) &&
            var_name.vt == VT_LPWSTR && var_name.pwszVal != nullptr) {
          const std::string name = wide_to_utf8(var_name.pwszVal);
          if (is_vbcable_output_name(name)) {
            matched_id = read_device_id_utf8(dev);
            if (friendly_name_out != nullptr) {
              *friendly_name_out = name;
            }
          }
        }
        PropVariantClear(&var_name);
        props->Release();
      }
      dev->Release();
      if (!matched_id.empty()) {
        break;
      }
    }
  }
  collection->Release();
  return matched_id;
}

std::string query_default_capture_id(IMMDeviceEnumerator* enumerator, ERole role) {
  if (enumerator == nullptr) {
    return {};
  }
  IMMDevice* dev = nullptr;
  if (FAILED(enumerator->GetDefaultAudioEndpoint(eCapture, role, &dev)) ||
      dev == nullptr) {
    return {};
  }
  std::string id = read_device_id_utf8(dev);
  dev->Release();
  return id;
}

bool set_default_capture_endpoint(const std::string& device_id_utf8,
                                  ERole role, std::string* log_out) {
  if (device_id_utf8.empty()) {
    return false;
  }
  static std::atomic<bool> com_failure_logged{false};
  IPolicyConfig* policy = nullptr;
  HRESULT hr = CoCreateInstance(kClsidPolicyConfigClient, nullptr, CLSCTX_ALL,
                                kIidPolicyConfig,
                                reinterpret_cast<void**>(&policy));
  if (FAILED(hr) || policy == nullptr) {
    if (!com_failure_logged.exchange(true, std::memory_order_acq_rel)) {
      const std::string msg =
          "IPolicyConfig 不可用，跳过默认录音设备自动切换";
      OutputDebugStringA((msg + "\n").c_str());
      if (log_out != nullptr) {
        *log_out = msg;
      }
    }
    return false;
  }
  const std::wstring wide_id = utf8_to_wide(device_id_utf8);
  const bool ok = !wide_id.empty() &&
                  SUCCEEDED(policy->SetDefaultEndpoint(wide_id.c_str(), role));
  policy->Release();
  return ok;
}

IMMDevice* find_vbcable_render_device(IMMDeviceEnumerator* enumerator,
                                      std::string& friendly_name_out) {
  friendly_name_out.clear();
  if (enumerator == nullptr) {
    return nullptr;
  }
  IMMDeviceCollection* collection = nullptr;
  HRESULT hr = enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE,
                                              &collection);
  if (FAILED(hr) || collection == nullptr) {
    return nullptr;
  }
  UINT count = 0;
  hr = collection->GetCount(&count);
  IMMDevice* matched = nullptr;
  if (SUCCEEDED(hr)) {
    for (UINT i = 0; i < count; ++i) {
      IMMDevice* dev = nullptr;
      if (FAILED(collection->Item(i, &dev)) || dev == nullptr) {
        continue;
      }
      IPropertyStore* props = nullptr;
      if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) &&
          props != nullptr) {
        PROPVARIANT var_name;
        PropVariantInit(&var_name);
        if (SUCCEEDED(props->GetValue(kDeviceFriendlyNameKey, &var_name)) &&
            var_name.vt == VT_LPWSTR && var_name.pwszVal != nullptr) {
          const std::string name = wide_to_utf8(var_name.pwszVal);
          if (is_vbcable_input_name(name)) {
            friendly_name_out = name;
            matched = dev;
            dev = nullptr;
          }
        }
        PropVariantClear(&var_name);
        props->Release();
      }
      if (dev != nullptr) {
        dev->Release();
      }
      if (matched != nullptr) {
        break;
      }
    }
  }
  collection->Release();
  return matched;
}

bool is_float32_format(const WAVEFORMATEX* fmt) {
  if (fmt == nullptr) {
    return false;
  }
  if (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && fmt->wBitsPerSample == 32) {
    return true;
  }
  if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && fmt->cbSize >= 22) {
    const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(fmt);
    return IsEqualGUID(ext->SubFormat, kMicKsSubtypeIeeeFloat) &&
           fmt->wBitsPerSample == 32;
  }
  return false;
}

bool is_int16_format(const WAVEFORMATEX* fmt) {
  if (fmt == nullptr) {
    return false;
  }
  if (fmt->wFormatTag == WAVE_FORMAT_PCM && fmt->wBitsPerSample == 16) {
    return true;
  }
  if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && fmt->cbSize >= 22) {
    const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(fmt);
    return IsEqualGUID(ext->SubFormat, kMicKsSubtypePcm) &&
           fmt->wBitsPerSample == 16;
  }
  return false;
}
#endif

}  // namespace

bool is_vbcable_input_name(std::string_view friendly_name) noexcept {
  if (friendly_name.empty()) {
    return false;
  }
  const std::string lower = to_lower_ascii(friendly_name);
  if (lower.find("cable input") != std::string::npos) {
    return true;
  }
  if (lower.find("vb-audio virtual cable") != std::string::npos &&
      lower.find("output") == std::string::npos) {
    return true;
  }
  return false;
}

bool is_vbcable_output_name(std::string_view friendly_name) noexcept {
  if (friendly_name.empty()) {
    return false;
  }
  const std::string lower = to_lower_ascii(friendly_name);
  if (lower.find("cable output") != std::string::npos) {
    return true;
  }
  if (lower.find("vb-audio virtual cable") != std::string::npos &&
      lower.find("output") != std::string::npos &&
      lower.find("input") == std::string::npos) {
    return true;
  }
  return false;
}

bool DefaultInputAutoSwitchGuard::sync_role(
    Role role, RoleState& state, bool should_switch,
    const std::string& current_id, const std::string& virtual_id,
    const SetDefault& set_default) {
  if (!should_switch) {
    state.switch_attempted = false;
  }
  if (current_id.empty()) {
    return false;
  }
  if (state.saved.has_value()) {
    state.switch_attempted = should_switch;
    if (current_id != state.saved->virtual_id) {
      // The role already moved away from the endpoint we selected.
      state.saved.reset();
    } else if (!should_switch &&
               set_default(role, state.saved->original_id)) {
      state.saved.reset();
      return true;
    }
    return false;
  }
  if (!should_switch || state.switch_attempted || virtual_id.empty()) {
    return false;
  }
  state.switch_attempted = true;
  if (current_id == virtual_id) {
    return false;
  }
  SavedDefault saved{current_id, virtual_id};
  if (!set_default(role, virtual_id)) {
    return false;
  }
  state.saved = std::move(saved);
  return true;
}

bool DefaultInputAutoSwitchGuard::sync(
    bool should_switch, const std::string& virtual_mic_id,
    const QueryDefault& query_default, const SetDefault& set_default) {
  const auto console_id = query_default(Role::Console);
  const auto communications_id = query_default(Role::Communications);
  const bool console_changed =
      sync_role(Role::Console, console_, should_switch, console_id,
                virtual_mic_id, set_default);
  const bool communications_changed =
      sync_role(Role::Communications, communications_, should_switch,
                communications_id, virtual_mic_id, set_default);
  return console_changed || communications_changed;
}

bool DefaultInputAutoSwitchGuard::has_saved_default() const noexcept {
  return console_.saved.has_value() || communications_.saved.has_value();
}

VirtualMicRingBuffer::VirtualMicRingBuffer() : buffer_(kCapacityFrames, 0.0F) {}

float VirtualMicRingBuffer::push_pcm_s16(const std::uint8_t* pcm_bytes,
                                         std::size_t byte_count,
                                         std::uint8_t channels,
                                         bool muted) noexcept {
  if (pcm_bytes == nullptr || byte_count < 2) {
    return 0.0F;
  }
  const std::size_t ch = (channels >= 2) ? 2U : 1U;
  const std::size_t frame_bytes = ch * sizeof(std::int16_t);
  const std::size_t frames = byte_count / frame_bytes;
  if (frames == 0) {
    return 0.0F;
  }

  double sum_sq = 0.0;
  std::lock_guard lock(mutex_);
  for (std::size_t i = 0; i < frames; ++i) {
    float sample = 0.0F;
    if (!muted) {
      std::int16_t s0 = 0;
      std::memcpy(&s0, pcm_bytes + i * frame_bytes, sizeof(std::int16_t));
      if (ch == 2) {
        std::int16_t s1 = 0;
        std::memcpy(&s1, pcm_bytes + i * frame_bytes + sizeof(std::int16_t),
                    sizeof(std::int16_t));
        sample = (static_cast<float>(s0) + static_cast<float>(s1)) /
                 (2.0F * 32768.0F);
      } else {
        sample = static_cast<float>(s0) / 32768.0F;
      }
      sample = std::clamp(sample, -1.0F, 1.0F);
      sum_sq += static_cast<double>(sample) * static_cast<double>(sample);
    }
    if (count_ >= kMaxBufferedFrames) {
      // Drop oldest sample to keep latency bounded.
      read_pos_ = (read_pos_ + 1) % kCapacityFrames;
      --count_;
    }
    buffer_[write_pos_] = sample;
    write_pos_ = (write_pos_ + 1) % kCapacityFrames;
    ++count_;
  }
  if (muted) {
    return 0.0F;
  }
  const float rms =
      static_cast<float>(std::sqrt(sum_sq / static_cast<double>(frames)));
  return std::clamp(rms, 0.0F, 1.0F);
}

std::size_t VirtualMicRingBuffer::pop_frames(
    float* out, std::size_t frame_count, std::uint16_t out_channels) noexcept {
  if (out == nullptr || frame_count == 0 || out_channels == 0) {
    return 0;
  }
  std::lock_guard lock(mutex_);
  const std::size_t to_read = std::min(frame_count, count_);
  for (std::size_t i = 0; i < to_read; ++i) {
    const float sample = buffer_[read_pos_];
    read_pos_ = (read_pos_ + 1) % kCapacityFrames;
    for (std::uint16_t c = 0; c < out_channels; ++c) {
      out[i * out_channels + c] = sample;
    }
  }
  count_ -= to_read;
  if (to_read < frame_count) {
    const std::size_t silent_samples =
        (frame_count - to_read) * static_cast<std::size_t>(out_channels);
    std::fill_n(out + to_read * static_cast<std::size_t>(out_channels),
                silent_samples, 0.0F);
  }
  return to_read;
}

void VirtualMicRingBuffer::clear() noexcept {
  std::lock_guard lock(mutex_);
  read_pos_ = 0;
  write_pos_ = 0;
  count_ = 0;
}

std::size_t VirtualMicRingBuffer::available_frames() const noexcept {
  std::lock_guard lock(mutex_);
  return count_;
}

VirtualMicOutput::VirtualMicOutput() = default;

VirtualMicOutput::~VirtualMicOutput() { stop(); }

float VirtualMicOutput::write_pcm_s16(const std::uint8_t* pcm_bytes,
                                      std::size_t byte_count,
                                      std::uint8_t channels,
                                      bool muted) noexcept {
  return ring_.push_pcm_s16(pcm_bytes, byte_count, channels, muted);
}

void VirtualMicOutput::set_owner_and_clear(std::uint64_t link_id,
                                           std::uint64_t generation) noexcept {
  std::lock_guard lock(owner_mutex_);
  ring_.clear();
  owner_link_id_ = link_id;
  owner_gen_ = generation;
  owner_muted_ = false;
}

void VirtualMicOutput::clear_owner_and_silence() noexcept {
  std::lock_guard lock(owner_mutex_);
  owner_link_id_ = 0;
  owner_gen_ = 0;
  owner_muted_ = false;
  ring_.clear();
}

bool VirtualMicOutput::clear_owner_if_matches(
    std::uint64_t link_id, std::uint64_t generation) noexcept {
  std::lock_guard lock(owner_mutex_);
  if (link_id == 0 || owner_link_id_ != link_id ||
      (generation != 0 && owner_gen_ != generation)) {
    return false;
  }
  owner_link_id_ = 0;
  owner_gen_ = 0;
  owner_muted_ = false;
  ring_.clear();
  return true;
}

bool VirtualMicOutput::set_owner_muted(std::uint64_t link_id,
                                       std::uint64_t generation, bool muted,
                                       bool clear_ring) noexcept {
  std::lock_guard lock(owner_mutex_);
  if (link_id == 0 || generation == 0 || owner_link_id_ != link_id ||
      owner_gen_ != generation) {
    return false;
  }
  owner_muted_ = muted;
  if (clear_ring) {
    ring_.clear();
  }
  return true;
}

bool VirtualMicOutput::write_pcm_s16_if_owner(
    std::uint64_t link_id, std::uint64_t generation,
    const std::uint8_t* pcm_bytes, std::size_t byte_count,
    std::uint8_t channels, bool muted, float* rms_out) noexcept {
  std::lock_guard lock(owner_mutex_);
  if (link_id == 0 || generation == 0 || owner_link_id_ != link_id ||
      owner_gen_ != generation) {
    return false;
  }
  const bool eff_muted = muted || owner_muted_;
  const float rms =
      ring_.push_pcm_s16(pcm_bytes, byte_count, channels, eff_muted);
  if (rms_out != nullptr) {
    *rms_out = rms;
  }
  return true;
}

void VirtualMicOutput::silence() noexcept {
  std::lock_guard lock(owner_mutex_);
  ring_.clear();
}

std::string VirtualMicOutput::active_device_name() const {
  std::lock_guard lock(info_mutex_);
  return active_device_name_;
}

#ifdef _WIN32

VirtualMicStatus VirtualMicOutput::probe_vbcable() {
  VirtualMicStatus status;
  const HRESULT co_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const bool com_init = SUCCEEDED(co_hr);
  IMMDeviceEnumerator* enumerator = nullptr;
  const HRESULT hr = CoCreateInstance(
      __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
      __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator));
  if (SUCCEEDED(hr) && enumerator != nullptr) {
    std::string name;
    IMMDevice* dev = find_vbcable_render_device(enumerator, name);
    if (dev != nullptr) {
      status.installed = true;
      status.device_name = name;
      status.detail = "已检测到 " + name + "，开启设备麦克风后系统录音端请选择 CABLE Output";
      dev->Release();
    } else {
      status.detail =
          "未检测到 VB-Cable（CABLE Input）。安装免费 VB-Cable 驱动后即可将平板作为电脑麦克风使用。";
    }
    enumerator->Release();
  } else {
    status.detail = "无法初始化 WASAPI 设备枚举器。";
  }
  if (com_init) {
    CoUninitialize();
  }
  return status;
}

bool VirtualMicOutput::start(std::string* error_out) {
  std::lock_guard lock(lifecycle_mutex_);
  if (running_.load(std::memory_order_acquire)) {
    return true;
  }
  const auto status = probe_vbcable();
  if (!status.installed) {
    if (error_out != nullptr) {
      *error_out = status.detail;
    }
    return false;
  }
  {
    std::lock_guard ilock(info_mutex_);
    active_device_name_ = status.device_name;
  }

  stop_requested_.store(true, std::memory_order_release);
  if (stop_event_ != nullptr) {
    SetEvent(static_cast<HANDLE>(stop_event_));
  }
  if (worker_.joinable()) {
    worker_.join();
  }
  if (stop_event_ != nullptr) {
    CloseHandle(static_cast<HANDLE>(stop_event_));
    stop_event_ = nullptr;
  }

  stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (stop_event_ == nullptr) {
    if (error_out != nullptr) {
      *error_out = "无法创建虚拟麦克风停止事件。";
    }
    return false;
  }

  clear_owner_and_silence();
  stop_requested_.store(false, std::memory_order_release);
  running_.store(true, std::memory_order_release);
  worker_ = std::thread([this]() { worker_loop(); });
  return true;
}

void VirtualMicOutput::stop() {
  {
    std::lock_guard lock(lifecycle_mutex_);
    stop_requested_.store(true, std::memory_order_release);
    if (stop_event_ != nullptr) {
      SetEvent(static_cast<HANDLE>(stop_event_));
    }
    if (worker_.joinable()) {
      worker_.join();
    }
    if (stop_event_ != nullptr) {
      CloseHandle(static_cast<HANDLE>(stop_event_));
      stop_event_ = nullptr;
    }
    clear_owner_and_silence();
    running_.store(false, std::memory_order_release);
  }
  force_restore_default_input();
}

void VirtualMicOutput::sync_default_input(bool active, bool auto_switch_enabled,
                                          std::string* log_out) {
  std::lock_guard guard_lock(default_input_mutex_);
  const bool should_switch = active && auto_switch_enabled;
  if (!should_switch && !default_input_guard_.has_saved_default()) {
    default_input_guard_ = {};
    return;
  }
  const HRESULT co_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const bool com_init = SUCCEEDED(co_hr);
  IMMDeviceEnumerator* enumerator = nullptr;
  (void)CoCreateInstance(
      __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
      __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator));
  std::string vm_name;
  const std::string vm_id =
      should_switch ? find_vbcable_capture_id(enumerator, &vm_name) : "";
  std::string err_log;
  using Role = DefaultInputAutoSwitchGuard::Role;
  const auto windows_role = [](Role role) {
    return role == Role::Console ? eConsole : eCommunications;
  };
  const bool changed = default_input_guard_.sync(
      should_switch, vm_id,
      [&](Role role) {
        return query_default_capture_id(enumerator, windows_role(role));
      },
      [&](Role role, const std::string& endpoint_id) {
        return set_default_capture_endpoint(endpoint_id, windows_role(role),
                                            &err_log);
      });
  if (enumerator != nullptr) {
    enumerator->Release();
  }
  if (com_init) {
    CoUninitialize();
  }
  if (log_out != nullptr) {
    if (changed) {
      *log_out = should_switch
                     ? ("已自动将系统录音设备切换至 " +
                        (vm_name.empty() ? "CABLE Output" : vm_name))
                     : "已自动恢复原系统录音设备";
    } else if (!err_log.empty()) {
      *log_out = std::move(err_log);
    }
  }
}

void VirtualMicOutput::force_restore_default_input(std::string* log_out) {
  sync_default_input(false, false, log_out);
}

void VirtualMicOutput::worker_loop() {
  const HRESULT co_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const bool com_init = SUCCEEDED(co_hr);

  DWORD task_index = 0;
  HANDLE avrt_handle = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task_index);

  std::vector<float> float_scratch;

  while (!stop_requested_.load(std::memory_order_acquire)) {
    IMMDeviceEnumerator* enumerator = nullptr;
    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
        __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator));
    if (FAILED(hr) || enumerator == nullptr) {
      break;
    }

    std::string device_name;
    IMMDevice* device = find_vbcable_render_device(enumerator, device_name);
    if (device == nullptr) {
      enumerator->Release();
      break;
    }
    {
      std::lock_guard ilock(info_mutex_);
      active_device_name_ = device_name;
    }

    IAudioClient* audio_client = nullptr;
    hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                          reinterpret_cast<void**>(&audio_client));
    device->Release();
    if (FAILED(hr) || audio_client == nullptr) {
      enumerator->Release();
      break;
    }

    // Prefer 48 kHz 2ch IEEE float with WASAPI auto-conversion so VB-Cable's
    // configured sample rate (44.1 / 48 / 96 kHz) is handled seamlessly.
    WAVEFORMATEX preferred{};
    preferred.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    preferred.nChannels = 2;
    preferred.nSamplesPerSec = VirtualMicRingBuffer::kSampleRateHz;
    preferred.wBitsPerSample = 32;
    preferred.nBlockAlign =
        static_cast<WORD>(preferred.nChannels * (preferred.wBitsPerSample / 8));
    preferred.nAvgBytesPerSec =
        preferred.nSamplesPerSec * preferred.nBlockAlign;
    preferred.cbSize = 0;

    constexpr REFERENCE_TIME kBufferDuration100Ns = 400000;  // 40 ms
    WAVEFORMATEX* active_fmt = &preferred;
    WAVEFORMATEX* mix_fmt = nullptr;
    hr = audio_client->Initialize(
        AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
            AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
        kBufferDuration100Ns, 0, &preferred, nullptr);
    if (FAILED(hr)) {
      if (SUCCEEDED(audio_client->GetMixFormat(&mix_fmt)) &&
          mix_fmt != nullptr) {
        active_fmt = mix_fmt;
        hr = audio_client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0,
                                      kBufferDuration100Ns, 0, mix_fmt,
                                      nullptr);
      }
    }
    if (FAILED(hr)) {
      if (mix_fmt != nullptr) CoTaskMemFree(mix_fmt);
      audio_client->Release();
      enumerator->Release();
      break;
    }

    const bool use_float32 = is_float32_format(active_fmt);
    const bool use_int16 = !use_float32 && is_int16_format(active_fmt);
    const std::uint16_t out_channels =
        active_fmt->nChannels > 0 ? active_fmt->nChannels : 2;
    UINT32 buffer_frames = 0;
    hr = audio_client->GetBufferSize(&buffer_frames);
    IAudioRenderClient* render_client = nullptr;
    if (SUCCEEDED(hr)) {
      hr = audio_client->GetService(__uuidof(IAudioRenderClient),
                                    reinterpret_cast<void**>(&render_client));
    }
    if (FAILED(hr) || render_client == nullptr || buffer_frames == 0 ||
        (!use_float32 && !use_int16)) {
      if (render_client != nullptr) render_client->Release();
      if (mix_fmt != nullptr) CoTaskMemFree(mix_fmt);
      audio_client->Release();
      enumerator->Release();
      break;
    }

    // Pre-fill initial buffer with silence before starting.
    BYTE* init_buf = nullptr;
    if (SUCCEEDED(render_client->GetBuffer(buffer_frames, &init_buf)) &&
        init_buf != nullptr) {
      std::memset(init_buf, 0,
                  static_cast<std::size_t>(buffer_frames) *
                      active_fmt->nBlockAlign);
      render_client->ReleaseBuffer(buffer_frames, AUDCLNT_BUFFERFLAGS_SILENT);
    }

    hr = audio_client->Start();
    if (FAILED(hr)) {
      render_client->Release();
      if (mix_fmt != nullptr) CoTaskMemFree(mix_fmt);
      audio_client->Release();
      enumerator->Release();
      break;
    }

    bool invalidated = false;
    while (!stop_requested_.load(std::memory_order_acquire)) {
      UINT32 padding = 0;
      hr = audio_client->GetCurrentPadding(&padding);
      if (hr == AUDCLNT_E_DEVICE_INVALIDATED ||
          hr == AUDCLNT_E_SERVICE_NOT_RUNNING) {
        invalidated = true;
        break;
      }
      if (FAILED(hr)) {
        break;
      }
      const UINT32 avail =
          (buffer_frames > padding) ? (buffer_frames - padding) : 0;
      if (avail > 0) {
        BYTE* dst = nullptr;
        hr = render_client->GetBuffer(avail, &dst);
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED ||
            hr == AUDCLNT_E_SERVICE_NOT_RUNNING) {
          invalidated = true;
          break;
        }
        if (SUCCEEDED(hr) && dst != nullptr) {
          float_scratch.resize(static_cast<std::size_t>(avail) * out_channels);
          const std::size_t popped =
              ring_.pop_frames(float_scratch.data(), avail, out_channels);
          if (popped == 0) {
            std::memset(dst, 0,
                        static_cast<std::size_t>(avail) *
                            active_fmt->nBlockAlign);
            render_client->ReleaseBuffer(avail, AUDCLNT_BUFFERFLAGS_SILENT);
          } else if (use_float32) {
            std::memcpy(dst, float_scratch.data(),
                        float_scratch.size() * sizeof(float));
            render_client->ReleaseBuffer(avail, 0);
          } else {
            auto* out_s16 = reinterpret_cast<std::int16_t*>(dst);
            for (std::size_t i = 0; i < float_scratch.size(); ++i) {
              const float clamped = std::clamp(float_scratch[i], -1.0F, 1.0F);
              out_s16[i] = static_cast<std::int16_t>(
                  std::lrintf(clamped * 32767.0F));
            }
            render_client->ReleaseBuffer(avail, 0);
          }
        }
      }
      if (WaitForSingleObject(static_cast<HANDLE>(stop_event_), 5) ==
          WAIT_OBJECT_0) {
        break;
      }
    }

    audio_client->Stop();
    render_client->Release();
    if (mix_fmt != nullptr) CoTaskMemFree(mix_fmt);
    audio_client->Release();
    enumerator->Release();

    if (invalidated && !stop_requested_.load(std::memory_order_acquire)) {
      WaitForSingleObject(static_cast<HANDLE>(stop_event_), 250);
      continue;
    }
    break;
  }

  if (avrt_handle != nullptr) {
    AvRevertMmThreadCharacteristics(avrt_handle);
  }
  if (com_init) {
    CoUninitialize();
  }
  running_.store(false, std::memory_order_release);
}

#else

VirtualMicStatus VirtualMicOutput::probe_vbcable() {
  VirtualMicStatus status;
  status.installed = false;
  status.detail = "当前平台不支持 Windows VB-Cable。";
  return status;
}

bool VirtualMicOutput::start(std::string* error_out) {
  std::lock_guard lock(lifecycle_mutex_);
  (void)error_out;
  clear_owner_and_silence();
  running_.store(true, std::memory_order_release);
  return true;
}

void VirtualMicOutput::stop() {
  {
    std::lock_guard lock(lifecycle_mutex_);
    clear_owner_and_silence();
    running_.store(false, std::memory_order_release);
  }
  force_restore_default_input();
}

void VirtualMicOutput::sync_default_input(bool active, bool auto_switch_enabled,
                                          std::string* log_out) {
  (void)active;
  (void)auto_switch_enabled;
  (void)log_out;
}

void VirtualMicOutput::force_restore_default_input(std::string* log_out) {
  (void)log_out;
}

void VirtualMicOutput::worker_loop() {}

#endif

}  // namespace deskmate::windows
