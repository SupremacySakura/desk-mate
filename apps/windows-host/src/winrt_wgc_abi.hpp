#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <objbase.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <memory>
#include <string>

namespace deskmate::windows::wgc_abi {

// ---------------------------------------------------------------------------
// Minimal Windows.Graphics.Capture (WGC) COM ABI declarations.
// Mirrors winrt_smtc_abi.hpp: zero C++/WinRT dependency, zero extra static
// link libraries. Dynamically loads combase.dll and d3d11.dll at runtime so
// both llvm-mingw and MSVC build cleanly and pre-1903 systems fail gracefully.
//
// All IIDs and vtable slot orders are verified against the Windows SDK /
// llvm-mingw windows.graphics.capture.idl and direct3d11.interop.idl.
// ---------------------------------------------------------------------------

using DmHString = void*;

struct DmHStringHeader {
  union {
    void* reserved1;
    char reserved2[24];
  } reserved;
};

struct DmEventToken {
  std::int64_t value{0};
};

struct DmSizeInt32 {
  std::int32_t width{0};
  std::int32_t height{0};
};

inline constexpr std::int32_t kPixelFormatBgra8 = 87;  // DXGI_FORMAT_B8G8R8A8_UNORM

struct DmInspectable : public IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetIids(ULONG* iid_count, GUID** iids) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetRuntimeClassName(
      DmHString* class_name) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetTrustLevel(
      std::int32_t* trust_level) = 0;
};

// {94EA2B94-E9CC-49E0-C0FF-EE64CA8F5B90}
inline constexpr GUID kIidIAgileObject = {
    0x94EA2B94, 0xE9CC, 0x49E0, {0xC0, 0xFF, 0xEE, 0x64, 0xCA, 0x8F, 0x5B, 0x90}};

// {30D5A829-7FA4-4026-83BB-D75BAE4EA99E}
inline constexpr GUID kIidIClosable = {
    0x30D5A829, 0x7FA4, 0x4026, {0x83, 0xBB, 0xD7, 0x5B, 0xAE, 0x4E, 0xA9, 0x9E}};

// {3628E81B-3CAC-4C60-B7F4-23CE0E0C3356}
inline constexpr GUID kIidIGraphicsCaptureItemInterop = {
    0x3628E81B, 0x3CAC, 0x4C60, {0xB7, 0xF4, 0x23, 0xCE, 0x0E, 0x0C, 0x33, 0x56}};

// {79C3F95B-31F7-4EC2-A464-632EF5D30760}
inline constexpr GUID kIidIGraphicsCaptureItem = {
    0x79C3F95B, 0x31F7, 0x4EC2, {0xA4, 0x64, 0x63, 0x2E, 0xF5, 0xD3, 0x07, 0x60}};

// {589B103F-6BBC-5DF5-A991-02E28B3B66D5}
inline constexpr GUID kIidIDirect3D11CaptureFramePoolStatics2 = {
    0x589B103F, 0x6BBC, 0x5DF5, {0xA9, 0x91, 0x02, 0xE2, 0x8B, 0x3B, 0x66, 0xD5}};

// {24EB6D22-1975-422E-82E7-780DBD8DDF24}
inline constexpr GUID kIidIDirect3D11CaptureFramePool = {
    0x24EB6D22, 0x1975, 0x422E, {0x82, 0xE7, 0x78, 0x0D, 0xBD, 0x8D, 0xDF, 0x24}};

// {FA50C623-38DA-4B32-ACF3-FA9734AD800E}
inline constexpr GUID kIidIDirect3D11CaptureFrame = {
    0xFA50C623, 0x38DA, 0x4B32, {0xAC, 0xF3, 0xFA, 0x97, 0x34, 0xAD, 0x80, 0x0E}};

// {A9B3D012-3DF2-4EE3-B8D1-8695F457D3C1}
inline constexpr GUID kIidIDirect3DDxgiInterfaceAccess = {
    0xA9B3D012, 0x3DF2, 0x4EE3, {0xB8, 0xD1, 0x86, 0x95, 0xF4, 0x57, 0xD3, 0xC1}};

// {A37624AB-8D5F-4650-9D3E-9EAE3D9BC670}
inline constexpr GUID kIidIDirect3DDevice = {
    0xA37624AB, 0x8D5F, 0x4650, {0x9D, 0x3E, 0x9E, 0xAE, 0x3D, 0x9B, 0xC6, 0x70}};

// {0BF4A146-13C1-4694-BEE3-7ABF15EAF586}
inline constexpr GUID kIidIDirect3DSurface = {
    0x0BF4A146, 0x13C1, 0x4694, {0xBE, 0xE3, 0x7A, 0xBF, 0x15, 0xEA, 0xF5, 0x86}};

// {814E42A9-F70F-4AD7-939B-FDDCC6EB880D}
inline constexpr GUID kIidIGraphicsCaptureSession = {
    0x814E42A9, 0xF70F, 0x4AD7, {0x93, 0x9B, 0xFD, 0xDC, 0xC6, 0xEB, 0x88, 0x0D}};

// {2C39AE40-7D2E-5044-804E-8B6799D4CF9E} (Win10 2004 / 19041+)
inline constexpr GUID kIidIGraphicsCaptureSession2 = {
    0x2C39AE40, 0x7D2E, 0x5044, {0x80, 0x4E, 0x8B, 0x67, 0x99, 0xD4, 0xCF, 0x9E}};

// {F2CDD966-22AE-5EA1-9596-3A289344C3BE} (Win11 22000+)
inline constexpr GUID kIidIGraphicsCaptureSession3 = {
    0xF2CDD966, 0x22AE, 0x5EA1, {0x95, 0x96, 0x3A, 0x28, 0x93, 0x44, 0xC3, 0xBE}};

// {2224A540-5974-49AA-B232-0882536F4CB5}
inline constexpr GUID kIidIGraphicsCaptureSessionStatics = {
    0x2224A540, 0x5974, 0x49AA, {0xB2, 0x32, 0x08, 0x82, 0x53, 0x6F, 0x4C, 0xB5}};

// TypedEventHandler<Direct3D11CaptureFramePool*, IInspectable*>
// {51A947F7-79CF-5A3E-A3A5-1289CFA6DFE8}
inline constexpr GUID kIidFrameArrivedHandler = {
    0x51A947F7, 0x79CF, 0x5A3E, {0xA3, 0xA5, 0x12, 0x89, 0xCF, 0xA6, 0xDF, 0xE8}};

// TypedEventHandler<GraphicsCaptureItem*, IInspectable*>
// {E9C610C0-A68C-5BD9-8021-8589346EEEE2}
inline constexpr GUID kIidItemClosedHandler = {
    0xE9C610C0, 0xA68C, 0x5BD9, {0x80, 0x21, 0x85, 0x89, 0x34, 0x6E, 0xEE, 0xE2}};

struct DmIClosable : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE Close() = 0;
};

struct DmIDirect3DDxgiInterfaceAccess : public IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetInterface(REFIID iid, void** object) = 0;
};

struct DmIGraphicsCaptureItemInterop : public IUnknown {
  virtual HRESULT STDMETHODCALLTYPE CreateForWindow(HWND window, REFIID iid,
                                                    void** result) = 0;
  virtual HRESULT STDMETHODCALLTYPE CreateForMonitor(HMONITOR monitor,
                                                     REFIID iid,
                                                     void** result) = 0;
};

struct DmIGraphicsCaptureItem : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_DisplayName(DmHString* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_Size(DmSizeInt32* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE add_Closed(IUnknown* handler,
                                               DmEventToken* token) = 0;
  virtual HRESULT STDMETHODCALLTYPE remove_Closed(DmEventToken token) = 0;
};

struct DmIDirect3D11CaptureFrame : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_Surface(DmInspectable** value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_SystemRelativeTime(
      std::int64_t* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_ContentSize(DmSizeInt32* value) = 0;
};

struct DmIGraphicsCaptureSession : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE StartCapture() = 0;
};

struct DmIGraphicsCaptureSession2 : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_IsCursorCaptureEnabled(
      unsigned char* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE put_IsCursorCaptureEnabled(
      unsigned char value) = 0;
};

struct DmIGraphicsCaptureSession3 : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE get_IsBorderRequired(
      unsigned char* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE put_IsBorderRequired(
      unsigned char value) = 0;
};

struct DmIGraphicsCaptureSessionStatics : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE IsSupported(unsigned char* result) = 0;
};

struct DmIDirect3D11CaptureFramePool : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE Recreate(DmInspectable* device,
                                             std::int32_t pixel_format,
                                             std::int32_t number_of_buffers,
                                             DmSizeInt32 size) = 0;
  virtual HRESULT STDMETHODCALLTYPE TryGetNextFrame(
      DmIDirect3D11CaptureFrame** result) = 0;
  virtual HRESULT STDMETHODCALLTYPE add_FrameArrived(IUnknown* handler,
                                                     DmEventToken* token) = 0;
  virtual HRESULT STDMETHODCALLTYPE remove_FrameArrived(
      DmEventToken token) = 0;
  virtual HRESULT STDMETHODCALLTYPE CreateCaptureSession(
      DmIGraphicsCaptureItem* item, DmIGraphicsCaptureSession** result) = 0;
  virtual HRESULT STDMETHODCALLTYPE get_DispatcherQueue(
      DmInspectable** value) = 0;
};

struct DmIDirect3D11CaptureFramePoolStatics2 : public DmInspectable {
  virtual HRESULT STDMETHODCALLTYPE CreateFreeThreaded(
      DmInspectable* device, std::int32_t pixel_format,
      std::int32_t number_of_buffers, DmSizeInt32 size,
      DmIDirect3D11CaptureFramePool** result) = 0;
};

struct WgcRuntime {
  using RoGetActivationFactoryFn = HRESULT(WINAPI*)(DmHString, REFIID, void**);
  using WindowsCreateStringReferenceFn =
      HRESULT(WINAPI*)(PCWSTR, UINT32, DmHStringHeader*, DmHString*);
  using WindowsDeleteStringFn = HRESULT(WINAPI*)(DmHString);
  using CreateD3D11DeviceFromDxgiFn = HRESULT(WINAPI*)(IDXGIDevice*,
                                                       IInspectable**);

  HMODULE combase{nullptr};
  HMODULE d3d11{nullptr};
  RoGetActivationFactoryFn ro_get_activation_factory{nullptr};
  WindowsCreateStringReferenceFn create_string_ref{nullptr};
  WindowsDeleteStringFn delete_string{nullptr};
  CreateD3D11DeviceFromDxgiFn create_d3d_device_from_dxgi{nullptr};

  bool load() {
    if (ro_get_activation_factory != nullptr && create_string_ref != nullptr &&
        create_d3d_device_from_dxgi != nullptr) {
      return true;
    }
    combase = LoadLibraryW(L"combase.dll");
    d3d11 = LoadLibraryW(L"d3d11.dll");
    if (combase == nullptr || d3d11 == nullptr) {
      unload();
      return false;
    }
    ro_get_activation_factory = reinterpret_cast<RoGetActivationFactoryFn>(
        GetProcAddress(combase, "RoGetActivationFactory"));
    create_string_ref = reinterpret_cast<WindowsCreateStringReferenceFn>(
        GetProcAddress(combase, "WindowsCreateStringReference"));
    delete_string = reinterpret_cast<WindowsDeleteStringFn>(
        GetProcAddress(combase, "WindowsDeleteString"));
    create_d3d_device_from_dxgi = reinterpret_cast<CreateD3D11DeviceFromDxgiFn>(
        GetProcAddress(d3d11, "CreateDirect3D11DeviceFromDXGIDevice"));
    if (ro_get_activation_factory == nullptr || create_string_ref == nullptr ||
        delete_string == nullptr || create_d3d_device_from_dxgi == nullptr) {
      unload();
      return false;
    }
    return true;
  }

  void unload() {
    ro_get_activation_factory = nullptr;
    create_string_ref = nullptr;
    delete_string = nullptr;
    create_d3d_device_from_dxgi = nullptr;
    if (d3d11 != nullptr) {
      FreeLibrary(d3d11);
      d3d11 = nullptr;
    }
    if (combase != nullptr) {
      FreeLibrary(combase);
      combase = nullptr;
    }
  }

  HRESULT get_activation_factory(const wchar_t* class_name, REFIID iid,
                                 void** out_factory) const {
    if (ro_get_activation_factory == nullptr || create_string_ref == nullptr ||
        class_name == nullptr || out_factory == nullptr) {
      return E_POINTER;
    }
    *out_factory = nullptr;
    DmHStringHeader header{};
    DmHString hs = nullptr;
    const HRESULT hr = create_string_ref(
        class_name, static_cast<UINT32>(std::wcslen(class_name)), &header, &hs);
    if (FAILED(hr)) {
      return hr;
    }
    return ro_get_activation_factory(hs, iid, out_factory);
  }
};

// Shared callback state outlives any concurrent WinRT thread-pool invocation.
// Handlers NEVER hold a raw pointer to DxgiCaptureEncoder.
struct WgcCallbackState {
  std::atomic<bool> closed{false};
  std::atomic<bool> item_closed{false};
  std::atomic<bool> frame_arrived{false};
  HANDLE wake_event{nullptr};

  WgcCallbackState() : wake_event(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {}
  ~WgcCallbackState() {
    if (wake_event != nullptr) {
      (void)CloseHandle(wake_event);
      wake_event = nullptr;
    }
  }

  WgcCallbackState(const WgcCallbackState&) = delete;
  WgcCallbackState& operator=(const WgcCallbackState&) = delete;

  void signal() const noexcept {
    if (wake_event != nullptr) {
      (void)SetEvent(wake_event);
    }
  }
};

// Minimal agile COM implementation of ITypedEventHandler<TSender, IInspectable*>.
class WgcEventHandler final : public IUnknown {
 public:
  WgcEventHandler(const GUID& handler_iid,
                  std::shared_ptr<WgcCallbackState> state, bool is_closed_event)
      : handler_iid_(handler_iid),
        state_(std::move(state)),
        is_closed_event_(is_closed_event) {}

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid,
                                           void** object) override {
    if (object == nullptr) {
      return E_POINTER;
    }
    if (riid == IID_IUnknown || riid == handler_iid_ ||
        riid == kIidIAgileObject) {
      *object = static_cast<IUnknown*>(this);
      AddRef();
      return S_OK;
    }
    *object = nullptr;
    return E_NOINTERFACE;
  }

  ULONG STDMETHODCALLTYPE AddRef() override {
    return static_cast<ULONG>(++refs_);
  }

  ULONG STDMETHODCALLTYPE Release() override {
    const auto remaining = static_cast<ULONG>(--refs_);
    if (remaining == 0) {
      delete this;
    }
    return remaining;
  }

  // Slot 3 of ITypedEventHandler<TSender, IInspectable*>::Invoke
  virtual HRESULT STDMETHODCALLTYPE Invoke(IUnknown* /*sender*/,
                                           IUnknown* /*args*/) {
    auto state = state_;
    if (state == nullptr || state->closed.load(std::memory_order_acquire)) {
      return S_OK;
    }
    if (is_closed_event_) {
      state->item_closed.store(true, std::memory_order_release);
    } else {
      state->frame_arrived.store(true, std::memory_order_release);
    }
    state->signal();
    return S_OK;
  }

 private:
  ~WgcEventHandler() = default;

  std::atomic<long> refs_{1};
  GUID handler_iid_;
  std::shared_ptr<WgcCallbackState> state_;
  bool is_closed_event_{false};
};

inline void close_if_closable(IUnknown* obj) {
  if (obj == nullptr) {
    return;
  }
  Microsoft::WRL::ComPtr<DmIClosable> closable;
  if (SUCCEEDED(obj->QueryInterface(
          kIidIClosable, reinterpret_cast<void**>(closable.GetAddressOf()))) &&
      closable != nullptr) {
    (void)closable->Close();
  }
}

inline std::string wgc_hex_hr(HRESULT hr) {
  char buf[16]{};
  std::snprintf(buf, sizeof(buf), "0x%08lX",
                static_cast<unsigned long>(static_cast<std::uint32_t>(hr)));
  return buf;
}

struct WgcCaptureSession {
  WgcRuntime runtime;
  Microsoft::WRL::ComPtr<DmInspectable> winrt_device;
  Microsoft::WRL::ComPtr<DmIGraphicsCaptureItem> item;
  Microsoft::WRL::ComPtr<DmIDirect3D11CaptureFramePool> frame_pool;
  Microsoft::WRL::ComPtr<DmIGraphicsCaptureSession> session;
  Microsoft::WRL::ComPtr<WgcEventHandler> frame_handler;
  Microsoft::WRL::ComPtr<WgcEventHandler> closed_handler;
  std::shared_ptr<WgcCallbackState> state;
  DmEventToken frame_token{};
  DmEventToken closed_token{};
  DmSizeInt32 pool_size{};
  bool frame_subscribed{false};
  bool closed_subscribed{false};
  bool cursor_capture_enabled{false};
  bool border_disabled{false};
  bool active{false};

  ~WgcCaptureSession() { stop(); }

  bool start_for_monitor(ID3D11Device* d3d_device, HMONITOR monitor,
                         std::string& error) {
    stop();
    if (d3d_device == nullptr || monitor == nullptr) {
      error = "wgc: invalid D3D11 device or HMONITOR";
      return false;
    }
    if (!runtime.load()) {
      error = "wgc: combase.dll/d3d11.dll runtime unavailable";
      return false;
    }

    // Check OS support (Win10 1803+; CreateFreeThreaded requires 1903+).
    Microsoft::WRL::ComPtr<DmIGraphicsCaptureSessionStatics> session_statics;
    HRESULT hr = runtime.get_activation_factory(
        L"Windows.Graphics.Capture.GraphicsCaptureSession",
        kIidIGraphicsCaptureSessionStatics,
        reinterpret_cast<void**>(session_statics.GetAddressOf()));
    if (FAILED(hr) || session_statics == nullptr) {
      error = "wgc: GraphicsCaptureSession activation unavailable: " +
              wgc_hex_hr(hr);
      stop();
      return false;
    }
    unsigned char supported = 0;
    hr = session_statics->IsSupported(&supported);
    if (FAILED(hr) || supported == 0) {
      error = "wgc: GraphicsCaptureSession::IsSupported failed/false: " +
              wgc_hex_hr(hr);
      stop();
      return false;
    }

    // Wrap ID3D11Device -> IDirect3DDevice via IDXGIDevice.
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi_device;
    hr = d3d_device->QueryInterface(IID_PPV_ARGS(&dxgi_device));
    if (FAILED(hr) || dxgi_device == nullptr) {
      error = "wgc: QueryInterface(IDXGIDevice) failed: " + wgc_hex_hr(hr);
      stop();
      return false;
    }
    Microsoft::WRL::ComPtr<IInspectable> inspectable_device;
    hr = runtime.create_d3d_device_from_dxgi(
        dxgi_device.Get(),
        reinterpret_cast<IInspectable**>(inspectable_device.GetAddressOf()));
    if (FAILED(hr) || inspectable_device == nullptr) {
      error = "wgc: CreateDirect3D11DeviceFromDXGIDevice failed: " +
              wgc_hex_hr(hr);
      stop();
      return false;
    }
    hr = inspectable_device->QueryInterface(
        kIidIDirect3DDevice,
        reinterpret_cast<void**>(winrt_device.GetAddressOf()));
    if (FAILED(hr) || winrt_device == nullptr) {
      error = "wgc: QueryInterface(IDirect3DDevice) failed: " + wgc_hex_hr(hr);
      stop();
      return false;
    }

    // Create GraphicsCaptureItem for the verified HMONITOR.
    Microsoft::WRL::ComPtr<DmIGraphicsCaptureItemInterop> interop;
    hr = runtime.get_activation_factory(
        L"Windows.Graphics.Capture.GraphicsCaptureItem",
        kIidIGraphicsCaptureItemInterop,
        reinterpret_cast<void**>(interop.GetAddressOf()));
    if (FAILED(hr) || interop == nullptr) {
      error = "wgc: IGraphicsCaptureItemInterop unavailable: " + wgc_hex_hr(hr);
      stop();
      return false;
    }
    hr = interop->CreateForMonitor(
        monitor, kIidIGraphicsCaptureItem,
        reinterpret_cast<void**>(item.GetAddressOf()));
    if (FAILED(hr) || item == nullptr) {
      error = "wgc: CreateForMonitor failed: " + wgc_hex_hr(hr);
      stop();
      return false;
    }

    DmSizeInt32 size{};
    hr = item->get_Size(&size);
    if (FAILED(hr) || size.width <= 0 || size.height <= 0) {
      error = "wgc: item->get_Size failed or empty: " + wgc_hex_hr(hr);
      stop();
      return false;
    }
    pool_size = size;

    // Create free-threaded frame pool (Win10 1903+); no DispatcherQueue needed.
    Microsoft::WRL::ComPtr<DmIDirect3D11CaptureFramePoolStatics2> pool_statics2;
    hr = runtime.get_activation_factory(
        L"Windows.Graphics.Capture.Direct3D11CaptureFramePool",
        kIidIDirect3D11CaptureFramePoolStatics2,
        reinterpret_cast<void**>(pool_statics2.GetAddressOf()));
    if (FAILED(hr) || pool_statics2 == nullptr) {
      error = "wgc: CreateFreeThreaded factory unavailable (<Win10 1903?): " +
              wgc_hex_hr(hr);
      stop();
      return false;
    }
    hr = pool_statics2->CreateFreeThreaded(
        winrt_device.Get(), kPixelFormatBgra8, 2, pool_size,
        frame_pool.GetAddressOf());
    if (FAILED(hr) || frame_pool == nullptr) {
      error = "wgc: CreateFreeThreaded failed: " + wgc_hex_hr(hr);
      stop();
      return false;
    }

    state = std::make_shared<WgcCallbackState>();
    closed_handler.Attach(
        new WgcEventHandler(kIidItemClosedHandler, state, true));
    frame_handler.Attach(
        new WgcEventHandler(kIidFrameArrivedHandler, state, false));

    if (SUCCEEDED(item->add_Closed(closed_handler.Get(), &closed_token))) {
      closed_subscribed = true;
    }
    if (SUCCEEDED(
            frame_pool->add_FrameArrived(frame_handler.Get(), &frame_token))) {
      frame_subscribed = true;
    }

    hr = frame_pool->CreateCaptureSession(item.Get(), session.GetAddressOf());
    if (FAILED(hr) || session == nullptr) {
      error = "wgc: CreateCaptureSession failed: " + wgc_hex_hr(hr);
      stop();
      return false;
    }

    // Optional Win10 2004+ cursor capture.
    Microsoft::WRL::ComPtr<DmIGraphicsCaptureSession2> session2;
    if (SUCCEEDED(session->QueryInterface(
            kIidIGraphicsCaptureSession2,
            reinterpret_cast<void**>(session2.GetAddressOf()))) &&
        session2 != nullptr) {
      if (SUCCEEDED(session2->put_IsCursorCaptureEnabled(1))) {
        cursor_capture_enabled = true;
      }
    }

    // Optional Win11 22000+ yellow-border suppression (gracefully skipped on Win10).
    Microsoft::WRL::ComPtr<DmIGraphicsCaptureSession3> session3;
    if (SUCCEEDED(session->QueryInterface(
            kIidIGraphicsCaptureSession3,
            reinterpret_cast<void**>(session3.GetAddressOf()))) &&
        session3 != nullptr) {
      if (SUCCEEDED(session3->put_IsBorderRequired(0))) {
        border_disabled = true;
      }
    }

    hr = session->StartCapture();
    if (FAILED(hr)) {
      error = "wgc: StartCapture failed: " + wgc_hex_hr(hr);
      stop();
      return false;
    }
    active = true;
    return true;
  }

  // Returns true if a frame texture was acquired, setting `recreated` when the
  // pool had to be resized to match a changed ContentSize.
  bool try_acquire_frame(Microsoft::WRL::ComPtr<ID3D11Texture2D>& out_texture,
                         bool& recreated, std::uint32_t wait_ms) {
    out_texture.Reset();
    recreated = false;
    if (!active || frame_pool == nullptr || winrt_device == nullptr) {
      return false;
    }
    if (state != nullptr && wait_ms > 0 &&
        !state->frame_arrived.exchange(false, std::memory_order_acq_rel) &&
        !state->item_closed.load(std::memory_order_acquire) &&
        state->wake_event != nullptr) {
      (void)WaitForSingleObject(state->wake_event, wait_ms);
    }
    if (state != nullptr && state->item_closed.load(std::memory_order_acquire)) {
      return false;
    }
    if (state != nullptr) {
      state->frame_arrived.store(false, std::memory_order_release);
    }

    Microsoft::WRL::ComPtr<DmIDirect3D11CaptureFrame> frame;
    HRESULT hr = frame_pool->TryGetNextFrame(frame.GetAddressOf());
    if (FAILED(hr) || frame == nullptr) {
      return false;
    }

    DmSizeInt32 content_size{};
    if (SUCCEEDED(frame->get_ContentSize(&content_size)) &&
        content_size.width > 0 && content_size.height > 0 &&
        (content_size.width != pool_size.width ||
         content_size.height != pool_size.height)) {
      pool_size = content_size;
      close_if_closable(frame.Get());
      frame.Reset();
      (void)frame_pool->Recreate(winrt_device.Get(), kPixelFormatBgra8, 2,
                                 pool_size);
      recreated = true;
      return false;
    }

    Microsoft::WRL::ComPtr<DmInspectable> surface;
    hr = frame->get_Surface(surface.GetAddressOf());
    if (FAILED(hr) || surface == nullptr) {
      close_if_closable(frame.Get());
      return false;
    }
    Microsoft::WRL::ComPtr<DmIDirect3DDxgiInterfaceAccess> access;
    hr = surface->QueryInterface(
        kIidIDirect3DDxgiInterfaceAccess,
        reinterpret_cast<void**>(access.GetAddressOf()));
    if (FAILED(hr) || access == nullptr) {
      close_if_closable(frame.Get());
      return false;
    }
    hr = access->GetInterface(
        __uuidof(ID3D11Texture2D),
        reinterpret_cast<void**>(out_texture.GetAddressOf()));
    close_if_closable(frame.Get());
    return SUCCEEDED(hr) && out_texture != nullptr;
  }

  [[nodiscard]] bool is_item_closed() const noexcept {
    return state != nullptr &&
           state->item_closed.load(std::memory_order_acquire);
  }

  void stop() {
    active = false;
    if (state != nullptr) {
      state->closed.store(true, std::memory_order_release);
      state->signal();
    }
    if (frame_subscribed && frame_pool != nullptr) {
      (void)frame_pool->remove_FrameArrived(frame_token);
      frame_subscribed = false;
    }
    if (closed_subscribed && item != nullptr) {
      (void)item->remove_Closed(closed_token);
      closed_subscribed = false;
    }
    if (session != nullptr) {
      close_if_closable(session.Get());
      session.Reset();
    }
    if (frame_pool != nullptr) {
      close_if_closable(frame_pool.Get());
      frame_pool.Reset();
    }
    item.Reset();
    winrt_device.Reset();
    frame_handler.Reset();
    closed_handler.Reset();
    state.reset();
    frame_token = {};
    closed_token = {};
    pool_size = {};
    cursor_capture_enabled = false;
    border_disabled = false;
    runtime.unload();
  }
};

}  // namespace deskmate::windows::wgc_abi

#endif  // _WIN32
