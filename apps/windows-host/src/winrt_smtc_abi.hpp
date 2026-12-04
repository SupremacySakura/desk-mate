#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <objbase.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace deskmate::windows::smtc_abi {

// ---------------------------------------------------------------------------
// Minimal WinRT COM ABI declarations (zero C++/WinRT / MSVC SDK dependency).
// Works on llvm-mingw (MinGW-w64 + Clang) by dynamically loading combase.dll
// and shcore.dll at runtime without altering static link flags.
// ---------------------------------------------------------------------------

using DmHString = void*;

struct DmHStringHeader {
  union {
    void* reserved1;
    char reserved2[24];
  } reserved;
};

struct DmInspectable : public IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetIids(ULONG* iid_count, GUID** iids) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetRuntimeClassName(DmHString* class_name) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetTrustLevel(std::int32_t* trust_level) = 0;
};

// {00000036-0000-0000-C000-000000000046}
inline constexpr GUID kIidIAsyncInfo = {
    0x00000036, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

// {30D5A829-7FA4-4026-83BB-D75BAE4EA99E}
inline constexpr GUID kIidIClosable = {
    0x30D5A829, 0x7FA4, 0x4026, {0x83, 0xBB, 0xD7, 0x5B, 0xAE, 0x4E, 0xA9, 0x9E}};

// {2050C4EE-11A0-57DE-AED7-C97C70338245}
inline constexpr GUID kIidSessionManagerStatics = {
    0x2050C4EE, 0x11A0, 0x57DE, {0xAE, 0xD7, 0xC9, 0x7C, 0x70, 0x33, 0x82, 0x45}};

struct DmIAsyncInfo : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_Id(std::uint32_t* id) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Status(std::int32_t* status) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_ErrorCode(HRESULT* error_code) = 0;
  virtual HRESULT STDMETHODCALLTYPE Cancel() = 0;
  virtual HRESULT STDMETHODCALLTYPE Close() = 0;
};

struct DmIClosable : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE Close() = 0;
};

template <typename TResult>
struct DmIAsyncOperation : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE put_Completed(void* handler) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Completed(void** handler) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetResults(TResult* results) = 0;
};

struct DmIReferenceDouble : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_Value(double* value) = 0;
};

struct DmIRandomAccessStreamReference : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE OpenReadAsync(
      DmIAsyncOperation<DmInspectable*>** operation) = 0;
};

struct DmSessionMediaProperties : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_Title(DmHString* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Subtitle(DmHString* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_AlbumArtist(DmHString* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Artist(DmHString* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_AlbumTitle(DmHString* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_TrackNumber(std::int32_t* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Genres(DmInspectable** value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_AlbumTrackCount(std::int32_t* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_PlaybackType(DmInspectable** value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Thumbnail(
      DmIRandomAccessStreamReference** value) = 0;
};

struct DmSessionPlaybackControls : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_IsPlayEnabled(unsigned char* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_IsPauseEnabled(unsigned char* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_IsStopEnabled(unsigned char* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_IsRecordEnabled(unsigned char* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_IsFastForwardEnabled(unsigned char* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_IsRewindEnabled(unsigned char* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_IsNextEnabled(unsigned char* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_IsPreviousEnabled(unsigned char* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_IsChannelUpEnabled(unsigned char* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_IsChannelDownEnabled(unsigned char* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_IsPlayPauseToggleEnabled(unsigned char* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_IsShuffleEnabled(unsigned char* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_IsRepeatEnabled(unsigned char* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_IsPlaybackRateEnabled(unsigned char* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_IsPlaybackPositionEnabled(unsigned char* value) = 0;
};

struct DmSessionPlaybackInfo : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_Controls(
      DmSessionPlaybackControls** value) = 0;
  // 0=Closed, 1=Opened, 2=Changing, 3=Stopped, 4=Playing, 5=Paused
  virtual HRESULT STDMETHODCALLTYPE get_PlaybackStatus(std::int32_t* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_PlaybackType(DmInspectable** value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_AutoRepeatMode(DmInspectable** value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_PlaybackRate(
      DmIReferenceDouble** value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_IsShuffleActive(DmInspectable** value) = 0;
};

struct DmSessionTimelineProperties : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_StartTime(std::int64_t* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_EndTime(std::int64_t* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_MinSeekTime(std::int64_t* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_MaxSeekTime(std::int64_t* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Position(std::int64_t* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_LastUpdatedTime(std::int64_t* value) = 0;
};

struct DmSession : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_SourceAppUserModelId(
      DmHString* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE TryGetMediaPropertiesAsync(
      DmIAsyncOperation<DmSessionMediaProperties*>** operation) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetTimelineProperties(
      DmSessionTimelineProperties** result) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetPlaybackInfo(
      DmSessionPlaybackInfo** result) = 0;
  virtual HRESULT STDMETHODCALLTYPE TryPlayAsync(
      DmIAsyncOperation<unsigned char>** operation) = 0;
  virtual HRESULT STDMETHODCALLTYPE TryPauseAsync(
      DmIAsyncOperation<unsigned char>** operation) = 0;
  virtual HRESULT STDMETHODCALLTYPE TryStopAsync(
      DmIAsyncOperation<unsigned char>** operation) = 0;
  virtual HRESULT STDMETHODCALLTYPE TryRecordAsync(
      DmIAsyncOperation<unsigned char>** operation) = 0;
  virtual HRESULT STDMETHODCALLTYPE TryFastForwardAsync(
      DmIAsyncOperation<unsigned char>** operation) = 0;
  virtual HRESULT STDMETHODCALLTYPE TryRewindAsync(
      DmIAsyncOperation<unsigned char>** operation) = 0;
  virtual HRESULT STDMETHODCALLTYPE TrySkipNextAsync(
      DmIAsyncOperation<unsigned char>** operation) = 0;
  virtual HRESULT STDMETHODCALLTYPE TrySkipPreviousAsync(
      DmIAsyncOperation<unsigned char>** operation) = 0;
  virtual HRESULT STDMETHODCALLTYPE TryChangeChannelUpAsync(
      DmIAsyncOperation<unsigned char>** operation) = 0;
  virtual HRESULT STDMETHODCALLTYPE TryChangeChannelDownAsync(
      DmIAsyncOperation<unsigned char>** operation) = 0;
  virtual HRESULT STDMETHODCALLTYPE TryTogglePlayPauseAsync(
      DmIAsyncOperation<unsigned char>** operation) = 0;
  virtual HRESULT STDMETHODCALLTYPE TryChangeAutoRepeatModeAsync(
      std::int32_t requested_mode,
      DmIAsyncOperation<unsigned char>** operation) = 0;
  virtual HRESULT STDMETHODCALLTYPE TryChangePlaybackRateAsync(
      double requested_rate,
      DmIAsyncOperation<unsigned char>** operation) = 0;
  virtual HRESULT STDMETHODCALLTYPE TryChangeShuffleActiveAsync(
      unsigned char requested_shuffle,
      DmIAsyncOperation<unsigned char>** operation) = 0;
  virtual HRESULT STDMETHODCALLTYPE TryChangePlaybackPositionAsync(
      std::int64_t requested_position_ticks,
      DmIAsyncOperation<unsigned char>** operation) = 0;
};

struct DmSessionManager : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE GetCurrentSession(DmSession** result) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetSessions(DmInspectable** result) = 0;
};

struct DmSessionManagerStatics : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE RequestAsync(
      DmIAsyncOperation<DmSessionManager*>** operation) = 0;
};

struct WinRtRuntime {
  using RoInitializeFn = HRESULT(WINAPI*)(std::int32_t);
  using RoUninitializeFn = void(WINAPI*)();
  using RoGetActivationFactoryFn = HRESULT(WINAPI*)(DmHString, REFIID, void**);
  using WindowsCreateStringReferenceFn =
      HRESULT(WINAPI*)(PCWSTR, UINT32, DmHStringHeader*, DmHString*);
  using WindowsGetStringRawBufferFn = PCWSTR(WINAPI*)(DmHString, UINT32*);
  using WindowsDeleteStringFn = HRESULT(WINAPI*)(DmHString);
  using CreateStreamOverRasFn = HRESULT(WINAPI*)(IUnknown*, REFIID, void**);

  HMODULE combase{nullptr};
  HMODULE shcore{nullptr};
  RoInitializeFn ro_initialize{nullptr};
  RoUninitializeFn ro_uninitialize{nullptr};
  RoGetActivationFactoryFn ro_get_activation_factory{nullptr};
  WindowsCreateStringReferenceFn create_string_ref{nullptr};
  WindowsGetStringRawBufferFn get_string_raw_buffer{nullptr};
  WindowsDeleteStringFn delete_string{nullptr};
  CreateStreamOverRasFn create_stream_over_ras{nullptr};
  bool initialized{false};

  bool load() {
    combase = LoadLibraryW(L"combase.dll");
    if (combase == nullptr) {
      return false;
    }
    ro_initialize = reinterpret_cast<RoInitializeFn>(
        GetProcAddress(combase, "RoInitialize"));
    ro_uninitialize = reinterpret_cast<RoUninitializeFn>(
        GetProcAddress(combase, "RoUninitialize"));
    ro_get_activation_factory = reinterpret_cast<RoGetActivationFactoryFn>(
        GetProcAddress(combase, "RoGetActivationFactory"));
    create_string_ref = reinterpret_cast<WindowsCreateStringReferenceFn>(
        GetProcAddress(combase, "WindowsCreateStringReference"));
    get_string_raw_buffer = reinterpret_cast<WindowsGetStringRawBufferFn>(
        GetProcAddress(combase, "WindowsGetStringRawBuffer"));
    delete_string = reinterpret_cast<WindowsDeleteStringFn>(
        GetProcAddress(combase, "WindowsDeleteString"));

    shcore = LoadLibraryW(L"shcore.dll");
    if (shcore != nullptr) {
      create_stream_over_ras = reinterpret_cast<CreateStreamOverRasFn>(
          GetProcAddress(shcore, "CreateStreamOverRandomAccessStream"));
    }

    if (ro_initialize == nullptr || ro_get_activation_factory == nullptr ||
        create_string_ref == nullptr || get_string_raw_buffer == nullptr ||
        delete_string == nullptr) {
      return false;
    }
    // 1 == RO_INIT_MULTITHREADED
    const HRESULT hr = ro_initialize(1);
    if (SUCCEEDED(hr)) {
      initialized = true;
    }
    // RPC_E_CHANGED_MODE is acceptable if COM/WinRT was already initialized.
    return SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE;
  }

  void unload() {
    if (initialized && ro_uninitialize != nullptr) {
      ro_uninitialize();
      initialized = false;
    }
    if (shcore != nullptr) {
      FreeLibrary(shcore);
      shcore = nullptr;
    }
    if (combase != nullptr) {
      FreeLibrary(combase);
      combase = nullptr;
    }
  }

  std::wstring hstring_to_wstring_and_delete(DmHString hs) const {
    if (hs == nullptr) {
      return {};
    }
    UINT32 len = 0;
    const wchar_t* raw = get_string_raw_buffer(hs, &len);
    std::wstring out;
    if (raw != nullptr && len > 0) {
      out.assign(raw, len);
    }
    delete_string(hs);
    return out;
  }
};

inline void close_if_closable(IUnknown* obj) {
  if (obj == nullptr) {
    return;
  }
  DmIClosable* closable = nullptr;
  if (SUCCEEDED(obj->QueryInterface(kIidIClosable,
                                    reinterpret_cast<void**>(&closable))) &&
      closable != nullptr) {
    (void)closable->Close();
    closable->Release();
  }
}

template <typename TResult>
bool await_async_operation(DmIAsyncOperation<TResult>* op,
                           TResult& out_result,
                           const std::atomic<bool>& stop_flag,
                           int timeout_ms = 1500) {
  if (op == nullptr) {
    return false;
  }
  DmIAsyncInfo* info = nullptr;
  if (FAILED(op->QueryInterface(kIidIAsyncInfo,
                                reinterpret_cast<void**>(&info))) ||
      info == nullptr) {
    return false;
  }

  std::int32_t status = 0;  // 0=Started, 1=Completed, 2=Canceled, 3=Error
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (true) {
    if (FAILED(info->get_Status(&status))) {
      info->Release();
      return false;
    }
    if (status != 0) {
      break;
    }
    if (stop_flag.load(std::memory_order_acquire) ||
        std::chrono::steady_clock::now() >= deadline) {
      (void)info->Cancel();
      (void)info->Close();
      info->Release();
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }

  bool ok = false;
  if (status == 1) {
    ok = SUCCEEDED(op->GetResults(&out_result));
  }
  (void)info->Close();
  info->Release();
  return ok;
}

inline DmSessionManager* request_session_manager(
    const WinRtRuntime& rt, const std::atomic<bool>& stop_flag) {
  static constexpr wchar_t kClassName[] =
      L"Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager";
  DmHStringHeader header{};
  DmHString class_id = nullptr;
  if (FAILED(rt.create_string_ref(
          kClassName, static_cast<UINT32>(std::wcslen(kClassName)), &header,
          &class_id))) {
    return nullptr;
  }
  DmSessionManagerStatics* statics = nullptr;
  if (FAILED(rt.ro_get_activation_factory(
          class_id, kIidSessionManagerStatics,
          reinterpret_cast<void**>(&statics))) ||
      statics == nullptr) {
    return nullptr;
  }
  DmIAsyncOperation<DmSessionManager*>* op = nullptr;
  const HRESULT hr = statics->RequestAsync(&op);
  statics->Release();
  if (FAILED(hr) || op == nullptr) {
    return nullptr;
  }
  DmSessionManager* manager = nullptr;
  const bool ok = await_async_operation(op, manager, stop_flag, 2000);
  op->Release();
  return ok ? manager : nullptr;
}

inline bool read_thumbnail_bytes(const WinRtRuntime& rt,
                                 DmIRandomAccessStreamReference* thumb_ref,
                                 const std::atomic<bool>& stop_flag,
                                 std::vector<std::uint8_t>& out_bytes) {
  out_bytes.clear();
  if (thumb_ref == nullptr || rt.create_stream_over_ras == nullptr) {
    return false;
  }
  DmIAsyncOperation<DmInspectable*>* open_op = nullptr;
  if (FAILED(thumb_ref->OpenReadAsync(&open_op)) || open_op == nullptr) {
    return false;
  }
  DmInspectable* ras = nullptr;
  const bool opened = await_async_operation(open_op, ras, stop_flag, 1500);
  open_op->Release();
  if (!opened || ras == nullptr) {
    return false;
  }

  IStream* stream = nullptr;
  const HRESULT hr = rt.create_stream_over_ras(
      ras, __uuidof(IStream), reinterpret_cast<void**>(&stream));
  if (FAILED(hr) || stream == nullptr) {
    close_if_closable(ras);
    ras->Release();
    return false;
  }

  LARGE_INTEGER zero{};
  (void)stream->Seek(zero, STREAM_SEEK_SET, nullptr);
  constexpr std::size_t kMaxThumbBytes = 8 * 1024 * 1024;
  std::uint8_t chunk[16384];
  while (out_bytes.size() < kMaxThumbBytes) {
    ULONG read = 0;
    const HRESULT rhr = stream->Read(chunk, sizeof(chunk), &read);
    if (FAILED(rhr) || read == 0) {
      break;
    }
    const std::size_t to_copy =
        (out_bytes.size() + read > kMaxThumbBytes)
            ? (kMaxThumbBytes - out_bytes.size())
            : static_cast<std::size_t>(read);
    out_bytes.insert(out_bytes.end(), chunk, chunk + to_copy);
  }

  stream->Release();
  close_if_closable(ras);
  ras->Release();
  return !out_bytes.empty();
}

}  // namespace deskmate::windows::smtc_abi

#endif  // _WIN32
