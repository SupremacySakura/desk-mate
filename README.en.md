<div align="center">

# DeskMate

**Open-source cross-platform extended display and reverse control tool supporting USB wired direct connection and private LAN — turning HarmonyOS and Android phones/tablets into extended displays, drawing tablets, keyboard/trackpad consoles, and bidirectional audio devices for macOS and Windows.**

[![Website & Docs](https://img.shields.io/badge/Website%20%26%20Docs-GitHub%20Pages-0A59F7?style=flat-square)](https://supremacysakura.github.io/desk-mate/)
[![macOS](https://img.shields.io/badge/macOS-15%2B-111111?style=flat-square&logo=apple&logoColor=white)](./apps/macos-host)
[![Windows](https://img.shields.io/badge/Windows-10%2F11%20x64-0078D6?style=flat-square&logo=windows&logoColor=white)](./apps/windows-host)
[![HarmonyOS NEXT](https://img.shields.io/badge/HarmonyOS-NEXT%206.1%2B-0A59F7?style=flat-square)](./apps/harmonyos-client)
[![Android](https://img.shields.io/badge/Android-8.0%2B-3DDC84?style=flat-square&logo=android&logoColor=white)](./apps/android-client)
[![USB AOA](https://img.shields.io/badge/Transport-USB--C%20AOA-9D193D?style=flat-square)](#architecture)
[![Codec](https://img.shields.io/badge/Video-HEVC%20%2F%20H.264%20up%20to%20120Hz-2D7D5B?style=flat-square)](#features)
[![Stack](https://img.shields.io/badge/Stack-C%2B%2B20%20%C2%B7%20Swift%20%C2%B7%20Win32%2FD2D%20%C2%B7%20ArkTS%20%C2%B7%20Android-5A545E?style=flat-square)](#project-layout)
[![License](https://img.shields.io/badge/License-PolyForm%20Noncommercial%201.0.0-B9975B?style=flat-square)](./LICENSE)

[简体中文](./README.md) | English | [Official Website & Docs (Chinese)](https://supremacysakura.github.io/desk-mate/)

  <br />
  <b>📱 The HarmonyOS NEXT client is available on Huawei AppGallery — HarmonyOS tablet/phone users can search for <code>桌伴副屏</code> in AppGallery and install it directly, no re-signing or DevEco Studio required.</b>

</div>

---

<div align="center">

<table>
  <tr>
    <td align="center" width="50%">
      <img src="./docs/assets/screenshot-host-ui.png" alt="DeskMate Desktop Host Quiet Squircle two-column studio UI and multi-display spatial topology canvas" width="420" />
      <br />
      <sub><b>Desktop Host Studio</b>: Minimalist Quiet Squircle two-column UI with Local / Online / Offline devices & audio routing on the left and a multi-display spatial topology canvas on the right.</sub>
    </td>
    <td align="center" width="50%">
      <img src="./website/src/assets/screenshot-home-modes-phone.jpg" alt="DeskMate phone work mode home screen showing the active host, Vibe Coding, keyboard and trackpad, extended display, mirror display, and paired computers" width="420" />
      <br />
      <sub><b>Client Work Mode Home</b>: The active host, shortcuts for Vibe Coding, Keyboard & Trackpad, Extended Display and Mirror Primary Display, and the list of paired computers.</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="./website/src/assets/screenshot-extended-display.jpg" alt="DeskMate tablet extended display with the performance overlay showing HEVC 10-bit, 2488×1320, and 119.88 FPS" width="420" />
      <br />
      <sub><b>Extended Display</b>: The tablet receives the macOS desktop while the top performance overlay shows frame rate, bitrate, dropped frames, link latency, and decode time.</sub>
    </td>
    <td align="center" width="50%">
      <img src="./website/src/assets/screenshot-keyboard.jpg" alt="DeskMate tablet keyboard and media controls with a full on-screen keyboard, playback controls, brightness, and volume buttons" width="420" />
      <br />
      <sub><b>Keyboard Controls</b>: A full on-screen keyboard, system modifiers and arrow keys, plus quick media playback, brightness, and volume controls.</sub>
    </td>
  </tr>
  <tr>
    <td align="center" colspan="2" width="100%">
      <img src="./website/src/assets/screenshot-trackpad.jpg" alt="DeskMate tablet trackpad with one-finger movement, multi-finger gestures, and bottom left and right buttons" width="420" />
      <br />
      <sub><b>Trackpad</b>: One-finger movement, multi-finger gestures, and bottom left and right buttons, with keyboard and Vibe modes available in the same console.</sub>
    </td>
  </tr>
</table>

</div>

---

## Why DeskMate?

DeskMate is an open-source cross-platform extended display and reverse control tool supporting **USB wired direct connection and private LAN**. It turns HarmonyOS and Android phones/tablets into low-latency extended displays, pressure-sensitive drawing tablets, keyboard/trackpad consoles, and bidirectional audio devices for **macOS and Windows** — **video, touch, audio, and clipboard data transfer directly between connected devices without cloud relay**.

Under the hood, DeskMate pairs a custom binary protocol over **USB Accessory (AOA)** bulk transfers and mutually authenticated, encrypted **private LAN (including IP-over-USB)** links with **ScreenCaptureKit + VideoToolbox + `CGVirtualDisplay`** on macOS, **DXGI Desktop Duplication + WGC + Media Foundation + Parsec VDD** on Windows, and **Rust / AVCodec / MediaCodec** hardware decoding on mobile devices.

---

## Features

### v2.5.0 Canonical Work Modes & Capability Boundaries

DeskMate unifies user-facing naming across all platforms to 5 canonical work modes (legacy config keys and search aliases are preserved). **Vibe Coding** is a layout inside **Keyboard & Trackpad**, not a sixth work mode:

| Work Mode | Direction | Current Support & Gate Status |
| --- | --- | --- |
| **Extended Display** | Computer → tablet/phone display (with reverse touch & direct pen) | Available on all 4 platforms (dedicated virtual display + video) |
| **Mirror Primary Display** | Computer → tablet/phone mirrored physical monitor | Available on all 4 platforms (selectable mirror source on multi-monitor hosts) |
| **Keyboard & Mouse Sharing** | Computer keyboard/mouse → tablet/phone native apps (wired USB AOA 2.0 HID, no video) | **Gated by per-combination hardware verification and independent consent**: all 4 combinations (`macOS × Android`, `Windows × Android`, `macOS × HarmonyOS NEXT`, `Windows × HarmonyOS NEXT`) are currently **pending physical device verification (`待真机`)** and **NOT globally enabled** |
| **Keyboard & Trackpad** | Phone/tablet → computer input console (no video; includes **Vibe Coding** layout) | Available on all 4 platforms (wired or wireless) |
| **Drawing Tablet** | Tablet stylus → mapped computer monitor (no video) | Available on tablets (hidden on phones) |

- **Scope & honesty notes**: Wireless/Bluetooth HID is a feasibility study only (**not supported in v2.5.0**). Unapproved features — general file transfer, image clipboard, single-app casting, workspace presets, and host IME bridge — are **not** claimed or supported in v2.5.0 (clipboard sync supports UTF-8 plain text only).
- **Implemented v2.5.0 enhancements**:
  - **Settings and search** span six groups — **General / Connection / Display / Input / Audio & Collaboration / System & Diagnostics**. Search by legacy names or technical terms to jump to a setting and return to the previous page. On HarmonyOS tablets, selecting a category in the left pane updates the right pane immediately.
  - **Privacy-redacted local diagnostic report**: Strict allowlist redaction; preview and export share the same content, excluding device names, IP/MAC, file paths, pairing codes, and typed text, with zero automatic upload.
  - **Smart idle pacing, performance presets & staged attribution**: Optional **Auto** tiered idle pacing (`<1s` target / `1–5s` 30 FPS / `5–30s` 10 FPS / `≥30s` 2 FPS; preserves existing users' fixed policies), 5 performance presets (**Balanced / Text Sharp / Low Latency / High Quality / Power Saver**) + **Custom**, plus independent per-stage metrics and 7-category evidence-based attribution (missing values show `—`).
  - **Global vs per-device preferences**: Stable-identity inheritance and per-device overrides, lossless migration & rollback, and physically isolated storage for Keyboard & Mouse Sharing consent.
  - **Dual QR separation**: Official client download QR codes and local wireless pairing QR codes are clearly separated, with offline setup notes and rejection of invalid-address or expired pairing codes.

| Capability | Description |
| --- | --- |
| **Wired USB-C AOA Direct Link** | Full-duplex USB bulk transfers (`usb_byte_io` + `fd_byte_io`), zero Wi-Fi jitter, works offline anywhere. |
| **Adaptive video over LAN & IP-over-USB** | Auto-detects active **IP-over-USB** (Windows natively ships **RNDIS / CDC NCM** drivers so USB Tethering works out of the box with no AOA driver required, and automatically checks whether Windows Firewall allows inbound `TCP 19820` / `UDP 19821–19822` on the **Public** profile used by USB Tethering adapters — auto-configuring rules when elevated, and offering a one-click **「一键放行防火墙」** / `--ensure-lan-firewall` action for portable or non-elevated runs; macOS uses IOKit USB NIC & `feth*` virtual USB NIC detection, natively supports **CDC NCM**, and ships a **built-in userspace RNDIS helper daemon `DeskMateUsbNetHelper`** — no TetherKit dependency required! After a one-click admin install it runs as a persistent `LaunchDaemon`, defaults to **Direct Display Only** (direct subnet IPv4 on `fethN`, no default gateway or DNS overwrite), offers an optional **Share Phone Internet** mode via macOS DHCP, and automatically yields if third-party TetherKit is running; both desktop hosts display local NICs / USB NIC IPs in diagnostics and skip AOA hijack on tethered devices; HarmonyOS supplements discovery with `SIOCGIFCONF`, active USB ARP neighbor probing (`/proc/net/arp`), and `@kit.NetworkKit` / `ohos.permission.GET_NETWORK_INFO` so pure USB Tethering discovery works even when PC Wi-Fi is off, immediately evicts unreachable cached IPs on connection timeout, and adds a `USB 共享网络` badge plus USB-IP preemption protection, with explicit user-initiated LAN / USB-IP clicks taking precedence over an idle or unhealthy USB link) with arbiter priority **`IP-over-USB (up to 120 Mbps) > USB AOA > Wi-Fi LAN`**. Uses UDP v2 multi-block small-matrix FEC (`1260 B` default Wi-Fi-friendly / `1120 B` Tailscale shards, 2-parity Auto FEC floor for `k >= 2` P-frames, 12 ms out-of-order frame reorder grace window, DSCP `CS4` + macOS `NET_SERVICE_TYPE_VI` QoS, NEON/SSSE3 SIMD FEC & 4-block vectorized ChaCha20, micro-burst pacing), event-driven macOS LAN TCP self-pipe `poll()` wake, and HarmonyOS dedicated high-priority UDP receive thread + jitter-aware `LanFramePacer` (with transient LAN auto-reconnect). Smoother ABR (`jitter > 25 ms`, `×0.85` cut, 4-window recovery) tunes bitrate; recovery IDRs ship directly over pure UDP+FEC when UDP is healthy (falling back to encrypted TCP otherwise). |
| **Reconnect over LAN** | When you reconnect during a wireless session, HarmonyOS and Android verify the paired computer again and negotiate a new session with your current resolution, refresh rate, and video quality preferences. |
| **macOS & Windows Hosts** | Shared GPUI Studio on macOS and Windows (`desktop/`), combining the **Quiet Squircle** Light/Dark adaptive theme with a minimalist two-column layout: left `Local / Online / Offline` device sidebar (handshake-identified OS icons, live FPS and edge labels, custom `⋯` action menu, and bottom-left refresh/settings/power toolbar), right full-height full-bleed spatial topology canvas (display-tile selection, group dragging, live FPS labels, floating refresh pill, and a bottom-left status capsule for the selected display's resolution and refresh rate), and a centered two-column categorized Settings view. |
| **Dedicated Virtual Displays & 3-Tier HiDPI Scaling** | Plug in **2 or more tablets/phones** at once: macOS creates per-device `CGVirtualDisplay`s with 3 pre-published true-2x HiDPI modes, while Windows uses **Parsec VDD** plus Win32 `DisplayConfig` DPI scaling strictly gated to virtual displays (never touching physical monitor resolution or DPI). Switch between **Larger Text / Default / More Space** per device directly from the topology capsule or device `⋯` menu without dropping the stream. |
| **Mirror Primary Display Mode (Hot-Switch)** | Hot-switch between **Extended Display**, **Mirror Primary Display**, and **Keyboard & Trackpad** across all 4 platforms without dropping USB or audio: switching to Mirror tears down the virtual display immediately, mirrors the chosen physical monitor proportionally (with multi-monitor source selection on desktop hosts and graceful rejection on headless hosts), and maps reverse touch accurately while ignoring letterbox/pillarbox bars. |
| **Up to 120 Hz HW Video · 10-bit / HDR10 & Text Sharp** | Hardware-accelerated **HEVC / H.264** via `VideoToolbox` / `Media Foundation` and `OH_VideoDecoder` / `AMediaCodec`, with client-side **Output Resolution** (`720p–1600p` + custom), refresh rate (`60 / 90 / 120 Hz`), live hot-updatable **Quality Preset (Standard / Text Sharp)** + **Max Bitrate Cap** (up to `100 Mbps` auto / `150 Mbps` manual on macOS, with `1 Mbps` static-idle clamp after 3 idle frames), and **10-bit / HDR (HEVC Main10 / P010)** dynamic range toggle (`Off 8-bit` / `10-bit SDR` / `True HDR`, falling back seamlessly to `8-bit` whenever unsupported). macOS enforces user bitrate caps via `AverageBitRate` + a 150 ms closed-loop `Quality` feedback controller (with an immediate single-frame P-frame `> 4.5×` spike guard) and `PrioritizeEncodingSpeedOverQuality = true` (omitting `DataRateLimits`/CBR lookahead buffering to hold ~9–11 ms encode latency at 120 FPS) and encodes on a dedicated `.userInteractive` queue with real-time `encMs`/`subMs`/`maxMs` telemetry, while HarmonyOS and Android lock LTPO 120 Hz refresh rates. |
| **Direct-Screen Stylus & Drawing Tablet Mode (Pressure / Tilt / Hover)** | Pure user-mode, driverless stylus pipeline (macOS `CGEvent` tablet fields; Windows 10 1809+ Win32 `CreateSyntheticPointerDevice` Windows Ink; full parity on both HarmonyOS NEXT and Android tablets): draw directly on Extended or Mirrored displays with highest-priority pen routing, **450 ms hover-renewed pen palm guard**, persistent palm-ID lock across strokes, and a HUD **Pen-Only Anti-Palm** toggle; or hot-switch tablets into zero-video **Drawing Tablet** mode (tearing down the virtual display, mapping a dark OLED canvas proportionally onto any chosen physical monitor with a Stretch toggle, zero-lag reticle, and collapsible left/right Multi-Profile ExpressKeys + Editor Modal). Both clients also provide a **Custom Pressure Curve Editor & Bypass Real-Time Pen Preview** (`Soft / Linear / Firm / Custom` cubic Bezier with local-only variable-width stroke testing) and **Pen + Hand Canvas Gestures** (2-finger pan/pinch/rotate routed to native `PT_TOUCH` on Windows and smooth zoom on macOS, 2-finger tap Undo, 3-finger tap Redo, `tipDown` palm rejection, and a default **10-second post-stylus activation window** on Extended/Mirrored displays; configurable from the Drawing Tablet toolbar and `Settings → Input → Stylus`; on Windows, enable Windows Ink / Tablet PC in drawing apps and match elevation if running as Administrator). |
| **Reverse Touch & GameTouch Mode** | Control macOS or Windows directly from your tablet or phone: **Compatible Gestures**, **Single-Touch Only**, **Virtual Trackpad**, **Native Screen Touch** (`IOHIDUserDevice` on macOS; `CreateSyntheticPointerDevice(PT_TOUCH)` with multi-monitor negative-coordinate mapping and per-frame contact reconciliation on Windows), plus **GameTouch Mode** on Windows (direct cross-display absolute clicks/drags for card/strategy games, 28/32 ms press floors, 2-finger right-click cancel, and 3/4-finger desktop-shortcut suppression). |
| **Tablet External Keyboard & Mouse Mapping** | Connect a Bluetooth/magnetic keyboard or Bluetooth/USB mouse to HarmonyOS NEXT or Android tablets to control your macOS (`CGEvent`) or Windows (`SendInput`) desktop across Extended Display, Mirror Primary Display, and Keyboard & Trackpad modes—forwarding full physical keyboard HID usages (`InputKind::Key`) and native mouse events (`InputKind::Mouse = 8`: absolute & relative motion, 5 buttons including Back/Forward, drag/multi-click, vertical & horizontal scroll, plus Android 8+ `requestPointerCapture()` in relative mode). On HarmonyOS tablets, DeskMate keeps left clicks, drags, and wheel input as native mouse events. Configurable in `Settings → Input` with toggle, relative mouse mode, and **Swap Ctrl ↔ Cmd** (for macOS), with automatic `ReleaseAll` safety cleanup on background/disconnect/modal open. |
| **Keyboard & Trackpad + Custom Touch Bar (Hot-Switch)** | On both HarmonyOS and Android, switch into a split laptop keyboard + multi-touch trackpad workspace paired with a cross-platform dark OLED **Touch Bar** (live synced lyrics, 12-band audio spectrum, up to **12 customizable Touch Bar scenes** with 4–8 slot visual editor, **350 ms debounced auto-switching by foreground host app** or manual pinning, OS-adapted shortcuts/system actions including macOS Lock Screen/≤256B text snippets/modifier holds, particle fluid brightness/volume sliders, and `fn` instant `F1–F12`), a **Keyboard+Trackpad / Keyboard / Trackpad / Vibe** layout switcher, and a top tuning drawer (OS keymap + pointer/scroll speed). Handshake auto-detects macOS (`Cmd / Option`) and Windows (`Ctrl / Win / Alt`) keycaps, auto-rotates phones to landscape, and provides 75 ms palm rejection, edge deadzone, optional haptic feedback, and hot-switching with Extended Display without dropping USB. macOS routes via `NativeVirtualHID` or a `QuartzCompatible` 120 Hz momentum fallback; Windows runs a pure user-mode `TrackpadEngine` + HID ScanCode/Consumer injector (both desktop hosts support conflict-free `F13–F20` dictation keys). |
| **Vibe Coding Layout (PTT Mic + AI Console)** | Available under **Keyboard & Trackpad → `Vibe`** on both HarmonyOS and Android (a layout inside Keyboard & Trackpad, not a sixth work mode), turning your phone or tablet into a low-latency push-to-talk wireless microphone and AI Agent command console (pure phone mic + PC dictation hotkey bridge, zero on-device ASR; 6 presets: **Doubao Input / Typeless / VoiceInk / macOS Dictation / Windows `Win+H` / Claude `/voice` / Custom**). **Phones** dynamically switch to a **portrait persistent split layout** inside `Vibe` (restoring landscape when switching back to `Keyboard` / `Trackpad`): top live RMS waveform & status strip + single-row horizontal 8-key action capsules (one-tap expand to a 4×2 grid, auto-collapsing after triggering an action), middle persistent trackpad (1-finger cursor move, tap-to-click, tap-and-drag, 2-finger scroll/right-click, bottom physical left-click/drag & right-click buttons; follows the global 3/4-finger gesture settings by default across all trackpad surfaces—Keyboard & Trackpad, Vibe phone/tablet embedded trackpads, and Extended/Mirrored trackpad mode—supporting 3/4-finger swipes, 3-finger drag, and **3-finger tap = middle click**, while direct touch and drawing tablet modes keep their own gesture semantics) + narrow right-side single-finger quick scroll rail, and bottom persistent core remote strip (`Esc`, `⌃C`, `↑`, `↓`, `↵`) with the PTT pad. **Tablets** stay in a **landscape 2-column studio workbench**, embedding the same persistent trackpad (with bottom physical left/right buttons) and narrow right-side quick scroll rail in the middle of the right column for seamless switching between reading AI responses and focusing input boxes. Touch protection temporarily locks the trackpad, multi-finger gestures, and scroll rail only while holding PTT (`holding`), keeping them usable during swipe-up hands-free dictation (`locked`). PTT gestures support **hold to speak** (0 ms unmute + 40 ms pre-key + ~200 ms tail hold; release commits text without Enter), **swipe left to cancel** (with optional `Esc`), **swipe up to lock hands-free** (`取消 / 完成上屏 / 完成并发送 ↵`), and **swipe right to auto-send `Enter`** (default `350 ms` delay). Ships 3 editable 8-slot profiles (`CLI Agent · Claude/Codex`, `IDE Agent · Cursor/VS Code`, `通用终端`) with HID key combos + `0x1D TextInput` UTF-8 Prompt macros, 350 ms debounced foreground-app auto-switch with manual lock, and a visual editor modal. Degrades seamlessly to pure remote-hotkey mode (PC mic/headset) when the host virtual mic driver is unavailable (`kMicControlFlagDriverUnavailable`) or phone mic is toggled off. On HarmonyOS, Vibe shortcut selections update immediately and the action panel uses the latest binding on its next tap. |
| **USB and LAN link grouping** | The desktop host reassesses device identity when it receives the client handshake on either link. Separate devices can stay active even if they advertise identical capabilities. macOS selects the active transport from links that have completed session negotiation. |
| **USB / LAN Audio Routing & Virtual Mic** | Bidirectional ultra-low-latency audio over USB or private LAN: streams macOS (Core Audio Process Tap low-latency period) or Windows (WASAPI `EVENTCALLBACK` / `IAudioClient3`) system audio in **5 ms** chunks to HarmonyOS (`OHAudio`) and Android (`AAudio`), using an independent **`'DA'` UDP audio channel with 1-frame forward redundancy** on LAN plus a client-side **`AudioPcmRingBuffer` adaptive jitter buffer** (12 ms USB / 18 ms LAN baseline, PI micro-resampling, click-free underrun fade) and read-only audio latency diagnostics (auto-restoring speakers on disconnect/sleep/exit); or enable the optional **Virtual Mic** (48 kHz mono S16LE PCM uplink with hardware AEC/NS requested on device, transferred over USB or private LAN to a built-in dual-arch macOS CoreAudio HAL plugin `DeskMate Mic` or Windows VB-Cable `CABLE Input` via WASAPI), requesting standard foreground-session mic permission only on demand across the active work modes. Both desktop hosts can automatically switch to the virtual mic while active and restore the previous input on stop, disconnect, sleep, or quit. This is on by default and respects manual changes during a session. Windows tracks and restores the default recording device and the default communications recording device separately. |
| **Full-Link 10-bit / HDR10 & Display P3** | Switch between **Color Mode (Auto / Standard sRGB / Display P3)** and **10-bit / HDR (Off 8-bit / 10-bit SDR / True HDR)** under client `Settings → Display & Quality` (`SetColorProfile 0x1A` lightweight reconfigure; silent fallback to 8-bit if hardware or H.264 cannot engage Main10): macOS supports `DMVirtualDisplay` EDR probing, `VideoToolbox` Main10, and P010 `IdleFramePacer`. Both desktop hosts provide a persisted, live-updating idle frame-rate policy in `Settings → Display & Layout` (Off / `1–120 FPS` / Match Display Refresh Rate, defaulting to `60 FPS` on macOS and `15 FPS` on Windows). It only paces repeated frames when no new content arrives, leaving changed content, cursor updates, and keyframes on the active cadence. Windows adds `scRGB/PQ → P010` GPU shaders, hardware Main10 MFT, automatic MttVDD system HDR detection, and 10-bit SDR on default Parsec VDD; mobile probes `OH_AVCapability` / `MediaCodec` Main10 and drives HDR Surface output. |
| **Display Placement Memory & Auto-Connect** | Both desktop hosts persist per-device **anchor display + exact relative `(dx, dy)` offset** with bidirectional write-back from canvas drags and OS display settings, automatically restoring placement after cold connect, USB replug, sleep/wake, or mode switches; desktop Settings add a global **Auto-connect on USB attach** toggle and per-device manual-only menu, paired with a **Launch automatically on USB attach** toggle on Android. |
| **Cross-Device Clipboard Sync (USB / Private LAN)** | macOS and Windows Hosts synchronize UTF-8 plain text directly between connected devices over USB or private LAN without cloud relay (broadcast to both USB and LAN sessions that negotiate clipboard capability; zero-polling `AddClipboardFormatListener` on Windows, on-demand `NSPasteboard` check only on negotiated links on macOS); capped at 64 KB (65,536 bytes, with toast warning if exceeded), protected by a 1500 ms FNV-1a anti-loop guard, and toggleable in Settings → General. |
| **Tablet & Phone Adaptive UI** | Responsive **Quiet Squircle** UI (Light/Dark adaptive) across desktop and mobile. On phones, the client stays **portrait** before connecting; during extended display streaming, both tablets and phones support **Landscape (default) / Portrait / Auto-Rotate** orientation modes in Settings plus a draggable edge-snapping full-screen HUD with one-tap **Landscape / Portrait** toggle and **Keyboard & Trackpad** hot-switch (triggering same-link soft reconnect with 600 ms auto-rotate debounce). Both HarmonyOS and Android clients feature a **host hero card + extensible work-mode cards** homepage with a collapsible connection guide and recent hosts list (multi-column grid on tablets, scrollable single-column layout on phones), as well as **Display Safe Area** (**Auto Avoid / Symmetric / Fullscreen**, preserving aspect-ratio letterboxing/pillarboxing when output resolution differs) across both landscape and portrait orientations. |
| **Device Policy & Spatial Topology** | Automatic device tracking, allow/block toggles, custom nicknames, per-device default edge placement (`Left / Right / Top / Bottom`), live client HUD & link telemetry (**Rx/Rd FPS, drop rate, bitrate, USB link RTT, HW decode latency, battery**), and instant per-link disconnect. |
| **Signed In-App Auto-Updates** | macOS, Windows Hosts, and the Android Client fetch updates directly from GitHub Releases (`update-manifest.json`) verified with **SHA-256 + Ed25519** signatures and optional HTTPS mirror prefix support. Desktop hosts check every **2 hours**, re-check on wake/reopen (30 min throttle), retry with **`30s → 2m → 10m` exponential backoff**, persist skipped versions, and notify via **in-app badge, menu-bar/tray indicator, and one-shot OS notification** — automatically elevating once when installed under protected directories like `%ProgramFiles%\DeskMate`, syncing the Windows Uninstall `DisplayVersion`, relaunching unelevated without re-installing drivers, avoiding macOS Gatekeeper quarantine prompts, and verifying/installing signed APKs on Android via JNI + `PackageInstaller.Session` (auto-check defaults to off). On macOS, update badges and install controls appear for available packages, and selecting the system notification opens Settings → System. |
| **Sleep/Wake Recovery, Menu-Bar Mode & 5-Class Diagnostics** | Both desktop hosts (`willSleep`/`didWake` 1.5 s debounce on macOS; `WM_POWERBROADCAST` 1.2 s debounce on Windows) suppress false `SystemSleep` disconnect errors, flush stale USB handles, verify/recreate Parsec VDD displays, and restore saved layout and HiDPI scale presets. On macOS, closing the main window hides the Dock icon and keeps DeskMate resident in the top menu bar, while lock-screen capture remains live while displays are awake so single-display users can unlock directly from their tablet. A shared C++ attribution engine classifies **Missing WinUSB (Windows)**, **Port Occupied (`adb`/`hdc`/mobile suites)**, **Pending Device Auth**, **Suspected Non-AOA**, and **Charging-Only Cable** with actionable guidance and one-click permissionless **Copy Diagnostic Summary** across all four apps. |
| **Privacy & Permissions** | Supports USB wired direct connection and private LAN. Video, touch, audio, and clipboard data transfer directly between connected devices without cloud relay. Android in-app updates access GitHub Releases or a user-selected mirror according to user settings. Mobile apps declare only required permissions: HarmonyOS (`INTERNET`, `GET_NETWORK_INFO`, `VIBRATE`, `KEEP_BACKGROUND_RUNNING`, on-demand `MICROPHONE`) and Android (network/multicast for private LAN discovery & direct links, camera for QR pairing, on-demand `RECORD_AUDIO` and `REQUEST_INSTALL_PACKAGES`, foreground service & vibration). |

In the macOS Studio, right-click a connected device to choose its mirror source or drawing-tablet target. You can follow the primary display or select a specific physical monitor, and DeskMate remembers the choice per device. The same menu switches paired devices between manual-only and automatic USB connection. Touch and multi-finger options are in Settings → Touch, and USB network routing is in Settings → Connection.

---

## Architecture

DeskMate uses a **single Rust core stack with thin native platform bridges**. The wire protocol, session state machines, send scheduler, recovery gates, LAN transport/crypto/FEC and mobile session runtime all live in the zero-external-dependency Rust workspace [`rust/crates/`](./rust/crates) (`deskmate-protocol`, `deskmate-transport`, `deskmate-mobile-engine`). The legacy C++20 core (`core/`, `apps/common/`) and legacy mobile C++ engines (`client_engine.cpp`, `device_engine.cpp`) have been retired and deleted:

- **Desktop Hosts (macOS / Windows)**: call Rust via `deskmate-cabi` (`deskmate_cabi.h`) and the header-only zero-logic C++20 facade under `rust/crates/deskmate-cabi/cpp/include/`. Native C++/ObjC/Swift layers handle ScreenCaptureKit / VideoToolbox / CGVirtualDisplay / libusb and DXGI / Media Foundation / Parsec VDD / WinUSB, with GPUI UI.
- **HarmonyOS Client**: ArkTS calls `MobileSessionRuntime` in `deskmate-ohos-ffi` (`dm_ohos_runtime_v1`) through a thin N-API bridge (`napi_init.cpp` → `libdeskmate_device.so`).
- **Android Client**: Java calls `MobileSessionRuntime` directly through pure Rust JNI in `libdeskmate_android_ffi.so` (`jni_bridge.rs`, 63 native methods).

```text
┌────────────────────────────────────────────────────────────────────────────┐
│   macOS Host (apps/macos-host)     │   Windows Host (apps/windows-host)    │
│  GPUI · CGVirtualDisplay        │ GPUI · Parsec VDD / MttVDD     │
│  ScreenCaptureKit + VideoToolbox   │ DXGI Duplication + Media Foundation   │
└────────────────────────────────────┴───────────────────────────────────────┘
                       │  C++20 facade (deskmate-cabi/cpp) + C ABI
                       ▼
┌────────────────────────────────────────────────────────────────────────────┐
│      Rust Core (rust/crates) · deskmate-cabi / deskmate-mobile-engine       │
│      32B Header · Host/DeviceSession · Scheduler · IDR Gate · LAN FEC/AEAD  │
│      MobileSessionRuntime (USB/LAN · Preemption · Input · Clipboard · Mic)  │
└────────────────────────────────────────────────────────────────────────────┘
             ▲ Thin N-API / pure Rust JNI        │ USB-C AOA / Private LAN (TCP/UDP)
             │                                   ▼
┌──────────────────────────────┐  ┌──────────────────────────────────────────┐
│ HarmonyOS (thin libdeskmate_ │  │ Android (libdeskmate_android_ffi.so pure  │
│  device.so → libdeskmate_    │  │ Rust JNI + MobileSessionRuntime +        │
│  ohos_ffi.a + MobileRuntime) │  │ MediaCodec Surface)                      │
└──────────────────────────────┘  └──────────────────────────────────────────┘
```

---

## Quick Start

> **💡 Prefer ready-to-run binaries?**
> Download prebuilt packages directly from GitHub Releases below. If you'd like to build or customize from source with an AI coding agent (**Antigravity**, **Claude Code**, **Cursor**, **Codex**), simply point it to `https://github.com/SupremacySakura/desk-mate`.
>
> **📱 HarmonyOS users**: the HarmonyOS NEXT client **is available on Huawei AppGallery** — just search **`桌伴副屏`** in AppGallery and install it directly, with no manual re-signing and no DevEco Studio setup.

### Option A: Download Prebuilt Releases (Fastest)

Download the latest artifacts from the [**Official Download Center**](https://supremacysakura.github.io/desk-mate/#download) (with mirror switching and SHA-256 verification) or [**GitHub Releases**](https://github.com/SupremacySakura/desk-mate/releases/latest):

1. **macOS Host (Apple Silicon: `DeskMate-v*-macos-arm64.dmg`; Intel: `DeskMate-v*-macos-x86_64.dmg`; macOS 15.0+ required)**
   - **Homebrew Cask (Recommended · Skips Quarantine Prompt)**: Automatically selects the available architecture build and bypasses Gatekeeper quarantine:
     ```bash
     brew install --cask --no-quarantine SupremacySakura/tap/deskmate
     ```
   - **DMG Installer**: Open the `.dmg` and drag **桌伴副屏.app** into **Applications** (includes visual drag instructions, `首次打开说明.txt`, and bundled `libusb` — no Homebrew or Xcode required).
   - Because the build is ad-hoc signed without Apple notarization, if macOS Gatekeeper blocks first launch after DMG installation, clear quarantine once:
     ```bash
     xattr -dr com.apple.quarantine "/Applications/桌伴副屏.app"
     ```
2. **Windows Host (Recommended: `DeskMate-v*-windows-x64-setup.exe`; Portable: `DeskMate-v*-windows-x64.zip`)**
   - **All-in-One Installer (Recommended, `DeskMate-v*-windows-x64-setup.exe`)**: Double-click to run the guided Inno Setup 6 installer, which installs **`桌伴副屏.exe`**, bundles the full `drivers/` utilities, optionally configures launch-at-login, and silently installs **Parsec VDD** (automatically skipped if already installed; preserved by default on uninstall).
   - **Portable Archive (`DeskMate-v*-windows-x64.zip`)**: Retained for advanced users — extract and double-click **`桌伴副屏.exe`**, with `drivers/` bundled inside.
   - ⚠️ **First-Time Setup on Windows**: **AOA / WinUSB / UsbDk drivers are no longer mandatory** — enable **USB Tethering** on your phone/tablet for driver-free high-speed IP-over-USB, or connect over private LAN. Only bind WinUSB/UsbDk (see **[Step 1](#step-1-optional-bind-usb-aoa-winusb-driver--check-port-conflicts)**) if you use legacy USB AOA direct mode. **Parsec VDD is only needed for an independent extended virtual screen** (mirroring and peripheral-only modes work without it; see **[Step 2](#step-2-optional-install-parsec-vdd-for-standalone-virtual-extended-displays)**).
3. **Android Client (`DeskMate-v*-android.apk`)** *(Ready to install)*
   - Download `DeskMate-v*-android.apk` directly onto your Android 8.0+ tablet or phone and install it (supports `arm64-v8a` hardware & `x86_64` emulators; no USB debugging or Android Studio required).
   - **Official Release Signature Migration**: Starting with `v2.3.0`, official Android builds use a fixed Release signing key. If you previously installed a `v2.2.0` or earlier debug-signed APK, uninstall it once before installing `v2.3.0+`; subsequent versions upgrade in-place via signed in-app auto-updates.
4. **HarmonyOS Client (HarmonyOS NEXT)**
   - **Huawei AppGallery (Recommended)**: the HarmonyOS NEXT client **is available on Huawei AppGallery** under the name **`桌伴副屏`**. HarmonyOS NEXT tablet and phone users can simply open **Huawei AppGallery**, search **`桌伴副屏`**, and install it directly — no manual re-signing and no DevEco Studio required.
   - **Developer / offline alternative (`DeskMate-v*-harmonyos-unsigned.hap`)**: HarmonyOS NEXT does **not** allow installing unsigned `.hap` packages directly. Download `-unsigned.hap` to skip DevEco Studio compilation, **re-sign it with your Huawei debug certificate** bound to your device UDID (`hap-sign-tool` or community re-signing tools), and install via `hdc install`, or build directly in DevEco Studio (Option B).

---

## Windows Host First-Time Setup (As Needed)

Windows driver requirements depend on how you connect and which mode you use: **WinUSB is only required for AOA USB direct mode** (optional when using driverless IP-over-USB / USB Tethering or private LAN), and **Parsec VDD is only required for an independent extended virtual screen** (mirroring or peripheral-only mode works without it):

### Step 1 (Optional): Bind USB AOA (WinUSB) Driver & Check Port Conflicts

> **Driver-free USB Tethering or private LAN is recommended**: Windows natively ships RNDIS and CDC NCM drivers. Turn on **USB Tethering** on your phone/tablet to connect immediately over high-speed **IP-over-USB** (or connect over private LAN) without downloading or binding any AOA / WinUSB / UsbDk driver. The steps below are only needed if you use legacy USB AOA direct mode.

Windows does not automatically attach a `WinUSB` driver when a phone switches to Android Open Accessory (AOA) mode, which prevents `libusb` from claiming the bulk endpoints (only affects legacy AOA mode):

1. **Recommended (one-click binding inside DeskMate Studio)**: Connect your phone/tablet over USB-C and open DeskMate on both sides (tap **Allow** on the device's USB accessory prompt). When Studio detects `18D1:2D0x` without WinUSB, click the **One-Click Bind WinUSB** prompt and approve elevation to run the bundled helper **`drivers/wdi-bind.exe`** (built on `libwdi`, LGPL-3.0), which strictly targets `18D1:2D00..2D05` / `Interface 0` and leaves `12D1:5000` (HDC) and MTP interfaces untouched.
2. **USB port conflict detection & one-click stop**: If **`adb.exe`**, **`hdc.exe`**, or vendor phone-suite tools (e.g. `HiSuite`) hold the USB interface, Studio reports the conflicting process and provides a one-click stop button.
3. **Manual fallback (`Zadig` / `UsbDk`)**: If you prefer manual binding, launch the bundled **`drivers/zadig-2.9.exe`** (or download [**Zadig**](https://zadig.akeo.ie/)) **as Administrator**, enable **`Options` → `List All Devices`**, select **`18D1:2D00`** or **`18D1:2D01`** (`Interface 0`), and install **`WinUSB`** (never overwrite `12D1:5000` HDC or MTP interfaces). You can also install [**UsbDk**](https://github.com/daynix/UsbDk/releases) as an alternative filter driver.
4. Open DeskMate **Settings → System & Drivers** and verify **USB AOA Driver** and **USB Port Conflicts** both show green/ready.

### Step 2 (Optional): Install Parsec VDD for Standalone Virtual Extended Displays

Windows has no built-in user-space API equivalent to macOS `CGVirtualDisplay`. Install a virtual display driver if you want an **independent extended virtual screen** (**mirroring** and **peripheral-only** modes work without it). Without the driver, DeskMate never silently hijacks or mirrors your primary display; you can only manually select an existing physical monitor.

1. Run the bundled **`drivers/parsec-vdd-0.45.0.0-setup.exe`** directly (or click **Install Driver** inside DeskMate; upstream releases are also at [**Parsec VDD Releases**](https://github.com/nomi-san/parsec-vdd/releases)) to install **Parsec Virtual Display Driver** (Microsoft WHQL-signed — **no Windows Test Mode required**; **MttVDD / Virtual Display Driver** is also supported).
2. After installing the driver, **do not keep the standalone `ParsecVDisplay` GUI tray app open** — let DeskMate talk to the driver directly so there is no contention over display indices.
3. **Fully Automatic Display Lifecycle**:
   - When a phone/tablet connects and commits its stream, `桌伴副屏.exe` invokes Parsec VDD IOCTLs to **automatically create** a dedicated virtual extended display matching your device's resolution and refresh rate;
   - Automatically arranges the virtual display alongside your existing physical monitors without overlapping (without touching or hijacking your real secondary screens);
   - Automatically destroys the virtual display when the device disconnects or DeskMate closes.
4. Open DeskMate **Settings → System & Drivers** and confirm **Virtual Display Driver** shows **Parsec VDD ready** (green).

In automatic extended mode, each connection keeps its assigned virtual display; connecting a tablet sets that monitor combination to **Extend** (only the tablet's virtual display is split out, any existing clone group between physical displays is preserved, and unplugging the tablet restores your physical-only setup). If the display temporarily disappears, DeskMate waits for it to return and verifies that it is independently extended before resuming video and reverse touch. An existing virtual display selected manually can use the negotiated resolution and refresh rate and your chosen scaling.

---

### Option B: Build from Source

#### Prerequisites

- **Mac Host**: macOS 15.0+, Xcode Command Line Tools (`xcode-select --install`), Rust stable toolchain (for `desktop-core/` and `apps/macos-host/UsbNetHelper-rs/`), Homebrew [`libusb`](https://formulae.brew.sh/formula/libusb)
- **Windows Host**: Windows 10/11 (x64), Visual Studio 2022 (Desktop C++ and Windows SDK 10.0.22621+), CMake 3.20+, Ninja, Rust stable MSVC, and libusb 1.0.30 source.
- **Android Client**: Android SDK 35 & NDK 27+ (offline script needs no Gradle/Maven network access), USB-C data cable
- **HarmonyOS Client**: HarmonyOS NEXT (`compatibleSdkVersion 6.1.1(24)` / `targetSdkVersion 26.0.0`), **DevEco Studio** (only needed for building & signing the `.hap` from source), USB-C data cable
  > Regular users do not need DevEco Studio: just search **`桌伴副屏`** in **Huawei AppGallery** to install the client (see Option A above).

#### 1. Clone & Build Desktop Host

- **macOS (`apps/macos-host`)**:
  ```bash
  git clone https://github.com/SupremacySakura/desk-mate.git
  cd desk-mate

  brew install libusb
  cd apps/macos-host
  make app        # or `make dmg` for a self-contained .dmg
  open ../../dist/macos/桌伴副屏.app
  ```
  > The `Makefile` auto-detects `libusb` via `brew --prefix libusb` on both Apple Silicon (`/opt/homebrew`) and Intel (`/usr/local`); pass `LIBUSB_PREFIX=...` or `ARCH=x86_64` to override if needed. To sign local builds with a consistent self-signed certificate (`DeskMate Local Signer`, helping avoid rotating ad-hoc CDHashes across updates), run `bash apps/macos-host/scripts/create-self-signed-cert.sh` once and trust it in Keychain Access.

- **Windows (`apps/windows-host`)**:
  ```powershell
  rustup toolchain install stable-x86_64-pc-windows-msvc
  powershell -ExecutionPolicy Bypass -File apps/windows-host/build-portable.ps1 -LibusbSource C:\dm\libusb-1.0.30
  ```

#### 2. Build & Install the Mobile Client

The Android client production build now packages pure-Rust `libdeskmate_android_ffi.so` (JNI natively exported by `deskmate-android-ffi/src/jni_bridge.rs` on `MobileSessionRuntime`). See [ADR-0012](docs/adr/0012-unified-rust-core-and-mobile-migration.md#当前实施状态), the [Android build guide](apps/android-client/README.md#纯-rust-运行时), and the [HarmonyOS build guide](apps/harmonyos-client/README.md#构建) for details and validation progress.

- **Android (`apps/android-client`)**:
  ```bash
  ANDROID_HOME=~/Library/Android/sdk NDK=~/Library/Android/sdk/ndk/27.2.12479018 \
    bash apps/android-client/package_apk.sh
  adb install -r apps/android-client/app/build/outputs/apk/debug/app-debug.apk
  ```
- **HarmonyOS NEXT (`apps/harmonyos-client`)**:
  1. Open `./apps/harmonyos-client` in **DevEco Studio**.
  2. Connect your HarmonyOS tablet or phone via USB with Developer Mode / USB Debugging enabled.
  3. Configure **automatic / personal signing** in DevEco Studio (**File → Project Structure → Signing Configs**).
     > **Security tip**: Never commit your personal `signingConfigs` inside `apps/harmonyos-client/build-profile.json5`.
  4. Click **Run (`entry`)** to install DeskMate onto each HarmonyOS device.

#### 3. Local Build Output Directory Convention

All locally packaged deliverables should be placed under `dist/<platform>/` (never in the repository root), while intermediate build objects stay inside each app's `build/` directory:

| Platform | Deliverable Directory | Typical Artifacts | Intermediate Build Dir |
| --- | --- | --- | --- |
| **Windows Host** | `dist/windows/` | `桌伴副屏.exe`, `DeskMate-v*-windows-x64-setup.exe`, `DeskMate-v*-windows-x64.zip` | `build/` or `apps/windows-host/build/` |
| **macOS Host** | `dist/macos/` | `DeskMate-v*-macos-*.dmg`, `DeskMate-v*-macos-*.zip` | `apps/macos-host/build/` |
| **Android Client** | `dist/android/` | `DeskMate-v*-android-debug.apk` | `apps/android-client/app/build/` |
| **HarmonyOS Client** | `dist/harmonyos/` | `DeskMate-v*-harmonyos-*.hap` | `apps/harmonyos-client/entry/build/` |

#### 4. Grant OS Permissions / Drivers

- **macOS**: Grant **Screen Recording** and **Accessibility** (one-click inside DeskMate Overview/Settings; click **重置旧授权** if rebuilding invalidates cached permissions).
- **Windows**: Follow **[Windows Host First-Time Setup](#windows-host-first-time-setup-as-needed)** as needed (install **Parsec VDD** for standalone extended virtual displays; bind **WinUSB** only if using legacy USB AOA direct mode), then verify green checks in **Settings → System & Drivers**.

#### 5. Connect One or Multiple Devices

1. Open **DeskMate** on your HarmonyOS / Android tablet(s) or phone(s).
2. Connect them to your computer with USB-C cables.
3. Tap **Allow** on the **"Allow USB Accessory"** prompt on each device.
4. DeskMate automatically creates a matching **virtual extended display** for each connected device and arranges them around your primary screen without overlapping.
5. Drag windows onto your new extended displays, click the **Spatial Topology Map** (or per-device **Left / Right / Top / Bottom** buttons) to reposition screens, or switch **Touch Input Modes** in **Settings**.

---

## Reverse Touch Input Modes

Configure under **Settings → 触控输入 (Touch Input)** or the Windows tray:

| Mode | Behavior |
| --- | --- |
| **兼容手势映射** *(Compatible Gestures, Default)* | Maps 1-finger tap/drag/pointer, 2-finger scroll/right-click/pinch zoom, and multi-finger desktop gestures (`⌃←/→/↑/↓` Space switching & Mission Control on macOS; desktop shortcuts & scroll via `SendInput` on Windows). |
| **仅单点触控** *(Single-Touch Only)* | Maps primary single-finger tap & drag cleanly while ignoring multi-finger gestures. |
| **虚拟妙控板 / 触控板（实验性）** *(Virtual Trackpad)* | Relative cursor movement + gesture mapping with drag latching. All trackpad surfaces (Keyboard & Trackpad, Vibe phone/tablet embedded trackpads, and Extended/Mirrored trackpad mode) follow the global 3/4-finger gesture settings (default ON), supporting 3/4-finger swipes, 3-finger drag, and 3-finger tap = middle click; direct touch and drawing tablet modes keep their own gesture semantics (`IOHIDUserDevice` when entitled on macOS, or SendInput fallback). |
| **触屏游戏模式 (GameTouch, Windows)** | Direct cross-display absolute clicks & drags for card/strategy games with 28/32 ms press floors, 2-finger right-click cancel, DPI-scaled scroll deadzone, and 3/4-finger desktop-shortcut suppression. |
| **原生屏幕触控（实验性）** *(Native Screen Touch)* | Direct multi-touch forwarding (`IOHIDUserDevice` on macOS with automatic fallback; Win32 `CreateSyntheticPointerDevice(PT_TOUCH)` with multi-monitor negative-coordinate mapping and frame-level contact reconciliation on Windows). |

---

## Quit the macOS Host

- **Stop streaming service**: Clicking **Stop Streaming Service** on the Mac sends `PeerDisconnected` to each active session and briefly waits for USB writes to drain before tearing down the link, returning connected Android clients to their home screen in all work modes.
- **Quit the app**: Choose **退出桌伴副屏 (Quit)** from the application menu or top menu-bar status item, or press **⌘Q** (closing the main window removes the Dock icon while staying resident in the menu bar).
  Quitting finishes saving appearance and panel preferences and restores the default microphone if DeskMate switched it during the session.

---

## CLI Options & Automated Tests

### macOS Host CLI

```bash
./dist/macos/桌伴副屏.app/Contents/MacOS/DeskMate --list-displays
./dist/macos/桌伴副屏.app/Contents/MacOS/DeskMate --smoke-test
```

### Windows Host CLI (`桌伴副屏.exe`)

```powershell
.\桌伴副屏.exe --list-monitors
.\桌伴副屏.exe --codec hevc --fps 60
.\桌伴副屏.exe --headless
```

### Automated Tests

```bash
# 1. Rust workspace tests plus C ABI / C++20 facade / session / LAN C++ tests linked against Rust
make test

# 2. All pure-Java Android logic tests (JDK 17, 20 test classes)
bash apps/android-client/tests/run_java_tests.sh

# 3. macOS Host build, bundle contract checks, and multi-link USB bridge tests
make -C apps/macos-host test
```

---

## Project Layout

```text
desk-mate/
├── rust/                      # Unified Rust workspace: deskmate-protocol / transport / mobile-core / mobile-engine / cabi / android-ffi / ohos-ffi
├── tests/cpp/                 # C++ C ABI, protocol, session & LAN tests linked against libdeskmate_cabi.a
├── desktop-core/              # Desktop-shared Rust C-ABI staticlib: window snapback, display topology, trackpad & gestures
├── apps/
│   ├── macos-host/            # macOS native backend (ScreenCaptureKit, VideoToolbox, CGVirtualDisplay, libusb + C ABI facade)
│   ├── windows-host/          # Windows native backend (C++ + C ABI facade, Parsec VDD, DXGI, Media Foundation, WinUSB)
│   ├── harmonyos-client/      # HarmonyOS NEXT client (ArkTS UI + thin N-API bridge napi_init.cpp to Rust MobileSessionRuntime)
│   └── android-client/        # Android client (Java UI + pure Rust JNI libdeskmate_android_ffi.so)
├── website/                   # Official Chinese website & online docs portal (Astro + Starlight)
├── docs/
│   ├── assets/                # Documentation screenshots & media
│   ├── architecture.md        # System architecture & platform constraints
│   ├── protocol.md            # Detailed wire format, Session API & golden vector spec
│   ├── ui-design.md           # UI design & motion skill guidance
│   ├── verification.md        # Verification, troubleshooting & measurement
│   └── adr/                   # Architecture Decision Records
├── testdata/golden/           # Independent binary protocol golden test vectors
├── GLOSSARY.md                # Domain terminology
├── CMakeLists.txt             # CMake entrypoint (Windows Host and CTest contract tests)
└── Makefile                   # Rust workspace and C ABI / C++20 facade test entrypoints
```

---

## Troubleshooting

During LAN or USB tethering streaming, DeskMate can recover video over TCP when the host keeps sending new frames but sees no UDP receive progress. It can then retry UDP. The performance panel shows the active transport. See [LAN video recovery](docs/lan-protocol-v2.md#重组恢复与码率).

- **Testing USB AOA direct connection**: Turn off USB tethering on the mobile device and reconnect the cable. If the accessory is attached but the session stalls, use **Reconnect USB** on the mobile home screen to reopen the accessory.
- **Windows: Stays stuck on "Waiting for USB connection" or negotiation after tapping Allow**:
  If using legacy USB AOA mode, run the one-click WinUSB binder (`drivers/wdi-bind.exe`) from DeskMate Studio — see **[Step 1 (Optional)](#step-1-optional-bind-usb-aoa-winusb-driver--check-port-conflicts)** — or use **Zadig** as a manual fallback to bind **WinUSB** to `18D1:2D00` / `18D1:2D01` (`Interface 0`), or install **UsbDk**, and close any running `hdc`, `adb`, or vendor phone-assistant process. Alternatively, enable **USB Tethering** for driver-free IP-over-USB or connect over private LAN.
- **Windows: No new extended display is created (or only a manually selected physical monitor is shown)**:
  Install **[Parsec VDD](#step-2-optional-install-parsec-vdd-for-standalone-virtual-extended-displays)** and verify **Virtual Display Driver** is green in DeskMate **Settings**. Also close any manually opened `ParsecVDisplay` tray window and reconnect the cable. On hybrid-GPU (Optimus) laptops, the host automatically escalates `dxgi1 → dxgi0 → strict WGC`; if frames still do not arrive, set **`桌伴副屏.exe`** to **Power saving (integrated GPU)** in Windows Graphics Settings and retry.
- **Device stays in "Waiting for confirmation" (`awaiting_client_hello`)**:
  The host has claimed the USB interface and is waiting for the client handshake. Unlock the device, keep **DeskMate** in the foreground and tap **Allow** if prompted. If HarmonyOS shows neither a prompt nor a USB connection option, turn off USB tethering, then unplug and reconnect the cable. Retrying the handshake on the host does not re-enumerate the USB accessory. The Android client reads the host serial number after permission is granted.
- **macOS: Black screen or no video frames after connecting**:
  Check **System Settings → Privacy & Security → Screen & System Audio Recording** and confirm DeskMate is enabled.
- **macOS: Touch works visually in diagnostics, but Mac cursor doesn't move**:
  Click **一键获取 (One-Click Grant)** (or **重置旧授权 (Reset Stale Permission)** after recompiling) for Accessibility permission, and make sure **平板触控回传** is toggled **On**.
- **Device stuck in USB Accessory mode after force-quitting**:
  Unplug and re-plug the USB cable once so the device returns cleanly to standard HDC/MTP mode.

---

## Contributing & Docs

- Official Website & Online Docs (Simplified Chinese): [supremacysakura.github.io/desk-mate](https://supremacysakura.github.io/desk-mate/)
- System Architecture & Platform Constraints: [docs/architecture.md](./docs/architecture.md)
- Protocol & Wire Formats: [Session protocol](./docs/protocol.md) · [Private LAN](./docs/lan-protocol-v2.md)
- Pro Display Experience Design (Mirror / Text Sharp / HiDPI Scaling): [docs/pro-display-design.md](./docs/pro-display-design.md)
- Drawing Tablet & Stylus Pen Design (Direct-Screen / Drawing Tablet Mode): [docs/drawing-tablet-design.md](./docs/drawing-tablet-design.md)
- UI Design & Motion Skill Guidance: [docs/ui-design.md](./docs/ui-design.md) (Simplified Chinese)
- Verification, Troubleshooting & Performance Measurement: [docs/verification.md](./docs/verification.md)
- macOS Host Engineering Notes: [apps/macos-host/README.md](./apps/macos-host/README.md)
- Windows Host Driver, Build & Design Notes: [apps/windows-host/README.md](./apps/windows-host/README.md)
- HarmonyOS Client Notes: [apps/harmonyos-client/README.md](./apps/harmonyos-client/README.md)
- Android Client Notes: [apps/android-client/README.md](./apps/android-client/README.md)
- Domain Glossary: [GLOSSARY.md](./GLOSSARY.md)

Issues and Pull Requests are welcome!

---

## License

DeskMate is licensed under the **[PolyForm Noncommercial License 1.0.0](./LICENSE)** (`Copyright (c) 2026 SupremacySakura`):

- **Personal & Non-Commercial Use**: Free to use, study, modify, and share for personal, educational, or other non-commercial purposes.
- **Commercial Use**: Commercial use (including commercial redistribution, commercial bundling, SaaS, or commercial organizational use) requires prior written authorization from the author (`SupremacySakura`). Please open an issue or contact the maintainer for commercial licensing.
