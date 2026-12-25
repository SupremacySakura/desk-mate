#include "deskmate/windows/audio_capture.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <audioclient.h>
#include <avrt.h>
#include <endpointvolume.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <objbase.h>
#include <windows.h>

namespace deskmate::windows {

namespace {

// Local definitions for Windows 10 2004+ Process Loopback activation so the
// file compiles cleanly across both MSVC and llvm-mingw SDK versions.
constexpr wchar_t kVirtualAudioDeviceProcessLoopback[] = L"VAD\\Process_Loopback";

enum class LocalAudioClientActivationType : uint32_t {
  Default = 0,
  ProcessLoopback = 1,
};

enum class LocalProcessLoopbackMode : uint32_t {
  IncludeTargetProcessTree = 0,
  ExcludeTargetProcessTree = 1,
};

struct LocalProcessLoopbackParams {
  DWORD target_process_id;
  LocalProcessLoopbackMode process_loopback_mode;
};

struct LocalAudioClientActivationParams {
  LocalAudioClientActivationType activation_type;
  union {
    LocalProcessLoopbackParams process_loopback_params;
  };
};

using ActivateAudioInterfaceAsyncFn = HRESULT(WINAPI*)(
    LPCWSTR device_interface_path,
    REFIID riid,
    PROPVARIANT* activation_params,
    IActivateAudioInterfaceCompletionHandler* completion_handler,
    IActivateAudioInterfaceAsyncOperation** activation_operation);

// IID_IAgileObject: {94EA2B94-E9CC-49E0-C0FF-EE64CA8F5B90}
constexpr GUID kIidAgileObject = {
    0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};

// llvm-mingw exposes the KSDATAFORMAT subtype declarations but does not link
// their GUID definitions from ksmedia.h, so keep local copies here.
constexpr GUID kKsDataFormatSubtypePcm = {
    0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
constexpr GUID kKsDataFormatSubtypeIeeeFloat = {
    0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

class ProcessLoopbackCompletionHandler final : public IActivateAudioInterfaceCompletionHandler {
 public:
  ProcessLoopbackCompletionHandler() : completed_event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
  ~ProcessLoopbackCompletionHandler() {
    if (audio_client_ != nullptr) {
      audio_client_->Release();
      audio_client_ = nullptr;
    }
    if (completed_event_ != nullptr) {
      CloseHandle(completed_event_);
      completed_event_ = nullptr;
    }
  }

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (ppv == nullptr) {
      return E_POINTER;
    }
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, __uuidof(IActivateAudioInterfaceCompletionHandler)) ||
        IsEqualIID(riid, kIidAgileObject)) {
      *ppv = static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }

  ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&ref_count_)); }

  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG count = static_cast<ULONG>(InterlockedDecrement(&ref_count_));
    if (count == 0) {
      delete this;
    }
    return count;
  }

  HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* operation) override {
    HRESULT activate_hr = E_FAIL;
    IUnknown* activated_interface = nullptr;
    const HRESULT hr = operation->GetActivateResult(&activate_hr, &activated_interface);
    if (SUCCEEDED(hr) && SUCCEEDED(activate_hr) && activated_interface != nullptr) {
      activate_hr = activated_interface->QueryInterface(__uuidof(IAudioClient),
                                                        reinterpret_cast<void**>(&audio_client_));
      activated_interface->Release();
    } else if (FAILED(hr)) {
      activate_hr = hr;
    }
    activate_hr_ = activate_hr;
    if (completed_event_ != nullptr) {
      SetEvent(completed_event_);
    }
    return S_OK;
  }

  bool wait(DWORD timeout_ms) const {
    return completed_event_ != nullptr && WaitForSingleObject(completed_event_, timeout_ms) == WAIT_OBJECT_0;
  }

  HRESULT activate_hr() const { return activate_hr_; }

  IAudioClient* detach_client() {
    IAudioClient* client = audio_client_;
    audio_client_ = nullptr;
    return client;
  }

 private:
  LONG ref_count_ = 1;
  HANDLE completed_event_ = nullptr;
  HRESULT activate_hr_ = E_FAIL;
  IAudioClient* audio_client_ = nullptr;
};

struct EndpointMuteGuard {
  IAudioEndpointVolume* volume = nullptr;
  BOOL previous_mute = FALSE;
  bool muted_by_us = false;

  void mute_default_render(IMMDeviceEnumerator* enumerator) {
    restore();
    if (enumerator == nullptr) {
      return;
    }
    IMMDevice* device = nullptr;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || device == nullptr) {
      return;
    }
    IAudioEndpointVolume* endpoint_vol = nullptr;
    const HRESULT hr = device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                        reinterpret_cast<void**>(&endpoint_vol));
    device->Release();
    if (FAILED(hr) || endpoint_vol == nullptr) {
      return;
    }
    BOOL was_muted = FALSE;
    if (SUCCEEDED(endpoint_vol->GetMute(&was_muted))) {
      previous_mute = was_muted;
      if (!was_muted) {
        if (SUCCEEDED(endpoint_vol->SetMute(TRUE, nullptr))) {
          volume = endpoint_vol;
          muted_by_us = true;
          return;
        }
      }
    }
    endpoint_vol->Release();
  }

  void restore() {
    if (volume != nullptr) {
      if (muted_by_us) {
        volume->SetMute(previous_mute, nullptr);
      }
      volume->Release();
      volume = nullptr;
    }
    muted_by_us = false;
    previous_mute = FALSE;
  }

  ~EndpointMuteGuard() { restore(); }
};

IAudioClient* try_activate_process_loopback(WAVEFORMATEX* out_format) {
  HMODULE mmdevapi = LoadLibraryW(L"mmdevapi.dll");
  if (mmdevapi == nullptr) {
    return nullptr;
  }
  auto activate_fn = reinterpret_cast<ActivateAudioInterfaceAsyncFn>(
      GetProcAddress(mmdevapi, "ActivateAudioInterfaceAsync"));
  if (activate_fn == nullptr) {
    FreeLibrary(mmdevapi);
    return nullptr;
  }

  LocalAudioClientActivationParams params{};
  params.activation_type = LocalAudioClientActivationType::ProcessLoopback;
  params.process_loopback_params.target_process_id = GetCurrentProcessId();
  params.process_loopback_params.process_loopback_mode =
      LocalProcessLoopbackMode::ExcludeTargetProcessTree;

  PROPVARIANT activate_params{};
  activate_params.vt = VT_BLOB;
  activate_params.blob.cbSize = sizeof(params);
  activate_params.blob.pBlobData = reinterpret_cast<BYTE*>(&params);

  auto* handler = new ProcessLoopbackCompletionHandler();
  IActivateAudioInterfaceAsyncOperation* async_op = nullptr;
  const HRESULT hr = activate_fn(kVirtualAudioDeviceProcessLoopback, __uuidof(IAudioClient),
                                 &activate_params, handler, &async_op);
  IAudioClient* client = nullptr;
  if (SUCCEEDED(hr) && handler->wait(3000) && SUCCEEDED(handler->activate_hr())) {
    client = handler->detach_client();
  }
  if (async_op != nullptr) {
    async_op->Release();
  }
  handler->Release();
  FreeLibrary(mmdevapi);

  if (client != nullptr && out_format != nullptr) {
    // Process loopback clients accept a standard 48 kHz 2ch 16-bit PCM format directly.
    std::memset(out_format, 0, sizeof(WAVEFORMATEX));
    out_format->wFormatTag = WAVE_FORMAT_PCM;
    out_format->nChannels = AudioCapture::kChannels;
    out_format->nSamplesPerSec = AudioCapture::kSampleRateHz;
    out_format->wBitsPerSample = 16;
    out_format->nBlockAlign = static_cast<WORD>(out_format->nChannels * (out_format->wBitsPerSample / 8));
    out_format->nAvgBytesPerSec = out_format->nSamplesPerSec * out_format->nBlockAlign;
    out_format->cbSize = 0;
  }
  return client;
}

uint64_t steady_now_us() {
  return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                   std::chrono::steady_clock::now().time_since_epoch())
                                   .count());
}

int16_t float_to_s16(float sample) {
  const float clamped = std::clamp(sample, -1.0F, 1.0F);
  const float scaled = clamped * 32767.0F;
  return static_cast<int16_t>(std::lrintf(scaled));
}

enum class SampleEncoding {
  Float32,
  Int16,
  Int24,
  Int32,
  Unsupported,
};

SampleEncoding detect_encoding(const WAVEFORMATEX* fmt) {
  if (fmt == nullptr) {
    return SampleEncoding::Unsupported;
  }
  if (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && fmt->wBitsPerSample == 32) {
    return SampleEncoding::Float32;
  }
  if (fmt->wFormatTag == WAVE_FORMAT_PCM) {
    if (fmt->wBitsPerSample == 16) return SampleEncoding::Int16;
    if (fmt->wBitsPerSample == 24) return SampleEncoding::Int24;
    if (fmt->wBitsPerSample == 32) return SampleEncoding::Int32;
    return SampleEncoding::Unsupported;
  }
  if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && fmt->cbSize >= 22) {
    const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(fmt);
    if (IsEqualGUID(ext->SubFormat, kKsDataFormatSubtypeIeeeFloat) && fmt->wBitsPerSample == 32) {
      return SampleEncoding::Float32;
    }
    if (IsEqualGUID(ext->SubFormat, kKsDataFormatSubtypePcm)) {
      if (fmt->wBitsPerSample == 16) return SampleEncoding::Int16;
      if (fmt->wBitsPerSample == 24) return SampleEncoding::Int24;
      if (fmt->wBitsPerSample == 32) return SampleEncoding::Int32;
    }
  }
  return SampleEncoding::Unsupported;
}

float read_sample_as_float(const uint8_t* ptr, SampleEncoding enc) {
  switch (enc) {
    case SampleEncoding::Float32: {
      float v = 0.0F;
      std::memcpy(&v, ptr, sizeof(float));
      return v;
    }
    case SampleEncoding::Int16: {
      int16_t v = 0;
      std::memcpy(&v, ptr, sizeof(int16_t));
      return static_cast<float>(v) / 32768.0F;
    }
    case SampleEncoding::Int24: {
      int32_t v = (static_cast<int32_t>(ptr[0])) | (static_cast<int32_t>(ptr[1]) << 8) |
                  (static_cast<int32_t>(static_cast<int8_t>(ptr[2])) << 16);
      return static_cast<float>(v) / 8388608.0F;
    }
    case SampleEncoding::Int32: {
      int32_t v = 0;
      std::memcpy(&v, ptr, sizeof(int32_t));
      return static_cast<float>(v) / 2147483648.0F;
    }
    default:
      return 0.0F;
  }
}

class PcmConverterAndPacketizer {
 public:
  void reset(uint32_t input_sample_rate, uint16_t input_channels, SampleEncoding encoding,
             uint16_t bytes_per_sample) {
    input_rate_ = input_sample_rate > 0 ? input_sample_rate : AudioCapture::kSampleRateHz;
    input_channels_ = input_channels > 0 ? input_channels : 2;
    encoding_ = encoding;
    bytes_per_sample_ = bytes_per_sample;
    resample_phase_ = 0.0;
    has_prev_sample_ = false;
    prev_l_ = 0.0F;
    prev_r_ = 0.0F;
    packet_buffer_.clear();
    packet_buffer_.reserve(AudioCapture::kFrameBytes);
  }

  void push(const uint8_t* data, uint32_t num_frames, bool silent,
            const AudioCapture::PcmCallback& on_pcm) {
    if (num_frames == 0 || !on_pcm) {
      return;
    }

    // Fast path: 48 kHz stereo S16LE with no resampling needed.
    if (input_rate_ == AudioCapture::kSampleRateHz && input_channels_ == 2 &&
        encoding_ == SampleEncoding::Int16) {
      const size_t total_bytes = static_cast<size_t>(num_frames) * 4;
      size_t offset = 0;
      while (offset < total_bytes) {
        const size_t need = AudioCapture::kFrameBytes - packet_buffer_.size();
        const size_t chunk = std::min(need, total_bytes - offset);
        if (silent || data == nullptr) {
          packet_buffer_.insert(packet_buffer_.end(), chunk, 0);
        } else {
          packet_buffer_.insert(packet_buffer_.end(), data + offset, data + offset + chunk);
        }
        offset += chunk;
        if (packet_buffer_.size() == AudioCapture::kFrameBytes) {
          on_pcm(packet_buffer_.data(), packet_buffer_.size(), steady_now_us());
          packet_buffer_.clear();
        }
      }
      return;
    }

    stereo_scratch_.resize(static_cast<size_t>(num_frames) * 2);
    if (silent || data == nullptr) {
      std::fill(stereo_scratch_.begin(), stereo_scratch_.end(), 0.0F);
    } else {
      const size_t frame_stride = static_cast<size_t>(input_channels_) * bytes_per_sample_;
      for (uint32_t i = 0; i < num_frames; ++i) {
        const uint8_t* frame_ptr = data + static_cast<size_t>(i) * frame_stride;
        const float left = read_sample_as_float(frame_ptr, encoding_);
        const float right =
            input_channels_ >= 2 ? read_sample_as_float(frame_ptr + bytes_per_sample_, encoding_) : left;
        stereo_scratch_[static_cast<size_t>(i) * 2] = left;
        stereo_scratch_[static_cast<size_t>(i) * 2 + 1] = right;
      }
    }

    if (input_rate_ == AudioCapture::kSampleRateHz) {
      for (uint32_t i = 0; i < num_frames; ++i) {
        emit_stereo_sample(stereo_scratch_[static_cast<size_t>(i) * 2],
                           stereo_scratch_[static_cast<size_t>(i) * 2 + 1], on_pcm);
      }
      return;
    }

    const double step = static_cast<double>(input_rate_) / static_cast<double>(AudioCapture::kSampleRateHz);
    if (!has_prev_sample_) {
      prev_l_ = stereo_scratch_[0];
      prev_r_ = stereo_scratch_[1];
      has_prev_sample_ = true;
    }

    // Linear interpolation across the input block.
    double pos = resample_phase_;
    while (pos < static_cast<double>(num_frames)) {
      const int idx0 = static_cast<int>(std::floor(pos));
      const double frac = pos - static_cast<double>(idx0);
      float l0 = prev_l_;
      float r0 = prev_r_;
      if (idx0 >= 0) {
        l0 = stereo_scratch_[static_cast<size_t>(idx0) * 2];
        r0 = stereo_scratch_[static_cast<size_t>(idx0) * 2 + 1];
      }
      const int idx1 = std::min(idx0 + 1, static_cast<int>(num_frames) - 1);
      const float l1 = stereo_scratch_[static_cast<size_t>(idx1) * 2];
      const float r1 = stereo_scratch_[static_cast<size_t>(idx1) * 2 + 1];

      const float out_l = l0 + static_cast<float>(frac) * (l1 - l0);
      const float out_r = r0 + static_cast<float>(frac) * (r1 - r0);
      emit_stereo_sample(out_l, out_r, on_pcm);
      pos += step;
    }
    resample_phase_ = pos - static_cast<double>(num_frames);
    prev_l_ = stereo_scratch_[static_cast<size_t>(num_frames - 1) * 2];
    prev_r_ = stereo_scratch_[static_cast<size_t>(num_frames - 1) * 2 + 1];
  }

 private:
  void emit_stereo_sample(float l, float r, const AudioCapture::PcmCallback& on_pcm) {
    const int16_t s_l = float_to_s16(l);
    const int16_t s_r = float_to_s16(r);
    const size_t base = packet_buffer_.size();
    packet_buffer_.resize(base + 4);
    packet_buffer_[base] = static_cast<uint8_t>(s_l & 0xFF);
    packet_buffer_[base + 1] = static_cast<uint8_t>((s_l >> 8) & 0xFF);
    packet_buffer_[base + 2] = static_cast<uint8_t>(s_r & 0xFF);
    packet_buffer_[base + 3] = static_cast<uint8_t>((s_r >> 8) & 0xFF);
    if (packet_buffer_.size() == AudioCapture::kFrameBytes) {
      on_pcm(packet_buffer_.data(), packet_buffer_.size(), steady_now_us());
      packet_buffer_.clear();
    }
  }

  uint32_t input_rate_ = AudioCapture::kSampleRateHz;
  uint16_t input_channels_ = 2;
  SampleEncoding encoding_ = SampleEncoding::Float32;
  uint16_t bytes_per_sample_ = 4;
  double resample_phase_ = 0.0;
  bool has_prev_sample_ = false;
  float prev_l_ = 0.0F;
  float prev_r_ = 0.0F;
  std::vector<float> stereo_scratch_;
  std::vector<uint8_t> packet_buffer_;
};

}  // namespace

AudioCapture::AudioCapture() = default;

AudioCapture::~AudioCapture() { stop(); }

bool AudioCapture::start(bool mute_host, PcmCallback on_pcm, ErrorCallback on_error) {
  std::lock_guard<std::mutex> lock(lifecycle_mutex_);
  if (running_.load(std::memory_order_acquire)) {
    if (mute_host_.load(std::memory_order_acquire) == mute_host) {
      std::lock_guard<std::mutex> cb_lock(callback_mutex_);
      on_pcm_ = std::move(on_pcm);
      on_error_ = std::move(on_error);
      return true;
    }
  }

  // Stop any previous worker cleanly first.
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
    if (on_error) {
      on_error("Unable to create audio capture stop event.");
    }
    return false;
  }

  stop_requested_.store(false, std::memory_order_release);
  mute_host_.store(mute_host, std::memory_order_release);
  {
    std::lock_guard<std::mutex> cb_lock(callback_mutex_);
    on_pcm_ = std::move(on_pcm);
    on_error_ = std::move(on_error);
  }
  running_.store(true, std::memory_order_release);

  worker_ = std::thread([this]() { worker_loop(); });
  return true;
}

void AudioCapture::stop() {
  std::lock_guard<std::mutex> lock(lifecycle_mutex_);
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
  running_.store(false, std::memory_order_release);
}

void AudioCapture::worker_loop() {
  const HRESULT co_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const bool com_initialized = SUCCEEDED(co_hr);

  DWORD avrt_task_index = 0;
  HANDLE avrt_handle = AvSetMmThreadCharacteristicsW(L"Pro Audio", &avrt_task_index);

  auto report_error = [this](const std::string& msg) {
    ErrorCallback cb;
    {
      std::lock_guard<std::mutex> cb_lock(callback_mutex_);
      cb = on_error_;
    }
    if (cb) {
      cb(msg);
    }
  };

  EndpointMuteGuard mute_guard;
  PcmConverterAndPacketizer packetizer;
  bool disable_process_loopback = false;

  while (!stop_requested_.load(std::memory_order_acquire)) {
    IMMDeviceEnumerator* enumerator = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator),
                                  reinterpret_cast<void**>(&enumerator));
    if (FAILED(hr) || enumerator == nullptr) {
      report_error("WASAPI device enumerator unavailable.");
      break;
    }

    IAudioClient* audio_client = nullptr;
    WAVEFORMATEX* mix_format = nullptr;
    WAVEFORMATEX local_process_format{};
    bool own_mix_format_co_mem = false;
    bool using_process_loopback = false;

    const bool want_mute = mute_host_.load(std::memory_order_acquire);
    if (!disable_process_loopback) {
      audio_client = try_activate_process_loopback(&local_process_format);
      if (audio_client != nullptr) {
        mix_format = &local_process_format;
        using_process_loopback = true;
      }
    }

    if (audio_client == nullptr) {
      IMMDevice* render_device = nullptr;
      hr = enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &render_device);
      if (FAILED(hr) || render_device == nullptr) {
        hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &render_device);
      }
      if (FAILED(hr) || render_device == nullptr) {
        enumerator->Release();
        report_error("No default Windows audio playback device found.");
        break;
      }
      hr = render_device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                   reinterpret_cast<void**>(&audio_client));
      render_device->Release();
      if (FAILED(hr) || audio_client == nullptr) {
        enumerator->Release();
        report_error("Failed to activate Windows WASAPI audio client.");
        break;
      }
      hr = audio_client->GetMixFormat(&mix_format);
      if (FAILED(hr) || mix_format == nullptr) {
        audio_client->Release();
        enumerator->Release();
        report_error("Failed to query WASAPI mix format.");
        break;
      }
      own_mix_format_co_mem = true;
    }

    const SampleEncoding encoding = detect_encoding(mix_format);
    if (encoding == SampleEncoding::Unsupported) {
      if (own_mix_format_co_mem) CoTaskMemFree(mix_format);
      audio_client->Release();
      enumerator->Release();
      report_error("Unsupported Windows audio mix format.");
      break;
    }

    constexpr REFERENCE_TIME kBufferDuration100Ns = 400000;  // 40 ms
    const DWORD stream_flags =
        AUDCLNT_STREAMFLAGS_LOOPBACK | (using_process_loopback ? AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM : 0);
    hr = audio_client->Initialize(AUDCLNT_SHAREMODE_SHARED, stream_flags, kBufferDuration100Ns, 0,
                                  mix_format, nullptr);
    if (FAILED(hr)) {
      if (own_mix_format_co_mem) CoTaskMemFree(mix_format);
      audio_client->Release();
      enumerator->Release();
      if (using_process_loopback) {
        disable_process_loopback = true;
        continue;
      }
      report_error("Failed to initialize WASAPI loopback capture.");
      break;
    }

    IAudioCaptureClient* capture_client = nullptr;
    hr = audio_client->GetService(__uuidof(IAudioCaptureClient),
                                  reinterpret_cast<void**>(&capture_client));
    if (FAILED(hr) || capture_client == nullptr) {
      if (own_mix_format_co_mem) CoTaskMemFree(mix_format);
      audio_client->Release();
      enumerator->Release();
      report_error("Failed to acquire WASAPI capture client.");
      break;
    }

    packetizer.reset(mix_format->nSamplesPerSec, mix_format->nChannels, encoding,
                     static_cast<uint16_t>(mix_format->wBitsPerSample / 8));

    if (want_mute) {
      mute_guard.mute_default_render(enumerator);
    } else {
      mute_guard.restore();
    }

    hr = audio_client->Start();
    if (FAILED(hr)) {
      mute_guard.restore();
      capture_client->Release();
      if (own_mix_format_co_mem) CoTaskMemFree(mix_format);
      audio_client->Release();
      enumerator->Release();
      report_error("Failed to start WASAPI loopback capture.");
      break;
    }

    bool device_invalidated = false;
    while (!stop_requested_.load(std::memory_order_acquire)) {
      UINT32 next_packet_frames = 0;
      hr = capture_client->GetNextPacketSize(&next_packet_frames);
      if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_SERVICE_NOT_RUNNING) {
        device_invalidated = true;
        break;
      }
      if (FAILED(hr)) {
        break;
      }

      if (next_packet_frames == 0) {
        if (WaitForSingleObject(static_cast<HANDLE>(stop_event_), 5) == WAIT_OBJECT_0) {
          break;
        }
        continue;
      }

      while (next_packet_frames > 0 && !stop_requested_.load(std::memory_order_acquire)) {
        BYTE* data = nullptr;
        UINT32 num_frames = 0;
        DWORD flags = 0;
        hr = capture_client->GetBuffer(&data, &num_frames, &flags, nullptr, nullptr);
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_SERVICE_NOT_RUNNING) {
          device_invalidated = true;
          break;
        }
        if (FAILED(hr)) {
          break;
        }

        const bool is_silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
        PcmCallback pcm_cb;
        {
          std::lock_guard<std::mutex> cb_lock(callback_mutex_);
          pcm_cb = on_pcm_;
        }
        packetizer.push(data, num_frames, is_silent, pcm_cb);

        capture_client->ReleaseBuffer(num_frames);
        hr = capture_client->GetNextPacketSize(&next_packet_frames);
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_SERVICE_NOT_RUNNING) {
          device_invalidated = true;
          break;
        }
        if (FAILED(hr)) {
          break;
        }
      }

      if (device_invalidated) {
        break;
      }
    }

    audio_client->Stop();
    mute_guard.restore();
    capture_client->Release();
    if (own_mix_format_co_mem) CoTaskMemFree(mix_format);
    audio_client->Release();
    enumerator->Release();

    if (device_invalidated && !stop_requested_.load(std::memory_order_acquire)) {
      WaitForSingleObject(static_cast<HANDLE>(stop_event_), 250);
      continue;
    }
    break;
  }

  mute_guard.restore();
  if (avrt_handle != nullptr) {
    AvRevertMmThreadCharacteristics(avrt_handle);
  }
  if (com_initialized) {
    CoUninitialize();
  }
  running_.store(false, std::memory_order_release);
}

}  // namespace deskmate::windows

#else

namespace deskmate::windows {

AudioCapture::AudioCapture() = default;
AudioCapture::~AudioCapture() { stop(); }

bool AudioCapture::start(bool mute_host, PcmCallback on_pcm, ErrorCallback on_error) {
  std::lock_guard<std::mutex> lock(lifecycle_mutex_);
  mute_host_.store(mute_host, std::memory_order_release);
  on_pcm_ = std::move(on_pcm);
  on_error_ = std::move(on_error);
  running_.store(true, std::memory_order_release);
  return true;
}

void AudioCapture::stop() {
  std::lock_guard<std::mutex> lock(lifecycle_mutex_);
  running_.store(false, std::memory_order_release);
}

}  // namespace deskmate::windows

#endif
