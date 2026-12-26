SHELL := /bin/bash

ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
REPO := $(abspath $(ROOT)/../..)
BUILD_DIR := $(ROOT)/build
MODULE_CACHE := $(BUILD_DIR)/module-cache
APP := $(BUILD_DIR)/桌伴副屏.app
BIN := $(APP)/Contents/MacOS/DeskMate
VERSION ?= 2.3.0
ARCH ?= $(shell uname -m)
OBJ_DIR := $(BUILD_DIR)/obj-$(ARCH)
CORE_OBJ_DIR := $(OBJ_DIR)/core
DMG := $(BUILD_DIR)/DeskMate-v$(VERSION)-macos-$(ARCH).dmg
APP_ZIP := $(BUILD_DIR)/DeskMate-v$(VERSION)-macos-$(ARCH).zip

CORE_SOURCES := $(wildcard $(REPO)/core/src/*.cpp)
CORE_OBJECTS := $(patsubst $(REPO)/core/src/%.cpp,$(CORE_OBJ_DIR)/%.o,$(CORE_SOURCES))
APP_COMMON_SOURCES := \
	$(REPO)/apps/common/src/aoa.cpp \
	$(REPO)/apps/common/src/clipboard_sync.cpp \
	$(REPO)/apps/common/src/connection_diagnostics.cpp \
	$(REPO)/apps/common/src/lan_socket.cpp \
	$(REPO)/apps/common/src/lan_host_service.cpp \
	$(REPO)/apps/common/src/performance_diagnostics.cpp
APP_COMMON_OBJECTS := $(patsubst $(REPO)/apps/common/src/%.cpp,$(OBJ_DIR)/common-%.o,$(APP_COMMON_SOURCES))
BRIDGE_SOURCES := $(wildcard $(ROOT)/Sources/Bridge*.cpp)
BRIDGE_OBJECTS := $(patsubst $(ROOT)/Sources/%.cpp,$(OBJ_DIR)/%.o,$(BRIDGE_SOURCES))
OBJC_OBJECT := $(OBJ_DIR)/DMVirtualDisplay.o
HID_OBJC_OBJECT := $(OBJ_DIR)/DMVirtualHID.o
MR_ADAPTER_DYLIB := $(OBJ_DIR)/libDMMediaRemoteAdapter.dylib
MR_ADAPTER_SCRIPT := $(ROOT)/Resources/dm-mediaremote-adapter.pl
VIRTUAL_MIC_DRIVER := $(BUILD_DIR)/DeskMateVirtualMic.driver
VIRTUAL_MIC_BIN := $(VIRTUAL_MIC_DRIVER)/Contents/MacOS/DeskMateVirtualMic
VIRTUAL_MIC_SRC := $(ROOT)/AudioDriver/DeskMateVirtualMic.cpp
VIRTUAL_MIC_SHM := $(ROOT)/AudioDriver/DeskMateMicShm.hpp
VIRTUAL_MIC_PLIST := $(ROOT)/AudioDriver/Info.plist
CARGO ?= $(shell command -v cargo 2>/dev/null || echo "$(HOME)/.cargo/bin/cargo")
RUST_TARGET := $(if $(filter x86_64,$(ARCH)),x86_64-apple-darwin,aarch64-apple-darwin)
DESKTOP_CORE_DIR := $(REPO)/desktop-core
DESKTOP_CORE_INC := $(DESKTOP_CORE_DIR)/include
DESKTOP_CORE_TARGET_DIR := $(OBJ_DIR)/desktop-core-target
DESKTOP_CORE_LIB := $(DESKTOP_CORE_TARGET_DIR)/$(RUST_TARGET)/release/libdeskmate_desktop_core.a
DESKTOP_CORE_SOURCES := $(wildcard $(DESKTOP_CORE_DIR)/src/*.rs) $(DESKTOP_CORE_DIR)/include/deskmate_desktop_core.h $(DESKTOP_CORE_DIR)/Cargo.toml

USB_NET_HELPER_DIR := $(ROOT)/UsbNetHelper-rs
USB_NET_HELPER_TARGET_DIR := $(OBJ_DIR)/usbnet-helper-target
USB_NET_HELPER_BIN := $(OBJ_DIR)/DeskMateUsbNetHelper
USB_NET_HELPER_SOURCES := $(wildcard $(USB_NET_HELPER_DIR)/src/*.rs) $(USB_NET_HELPER_DIR)/build.rs $(USB_NET_HELPER_DIR)/Cargo.toml
USB_NET_HELPER_BUILT_BIN := $(USB_NET_HELPER_TARGET_DIR)/$(RUST_TARGET)/release/DeskMateUsbNetHelper
USB_BYTE_IO_TEST := $(OBJ_DIR)/usb-byte-io-test
TRACKPAD_KEYBOARD_TEST := $(OBJ_DIR)/trackpad-keyboard-test
PEN_INPUT_TEST := $(OBJ_DIR)/pen-input-test
MULTI_FINGER_GESTURE_TEST := $(OBJ_DIR)/multi-finger-gesture-test
MAIN_MENU_TEST := $(OBJ_DIR)/main-menu-test
DISPLAY_TOPOLOGY_TEST := $(OBJ_DIR)/display-topology-test
VIRTUAL_MIC_INSTALL_TEST := $(OBJ_DIR)/virtual-mic-install-test
VIRTUAL_MIC_DRIVER_TEST := $(OBJ_DIR)/virtual-mic-driver-test
USB_NET_HELPER_INSTALL_TEST := $(OBJ_DIR)/usb-net-helper-install-test
IDLE_FRAME_PACER_TEST := $(OBJ_DIR)/idle-frame-pacer-test
HDR10_PIPELINE_TEST := $(OBJ_DIR)/hdr10-pipeline-test
DOCK_POWER_POLICY_TEST := $(OBJ_DIR)/dock-power-policy-test
TOUCH_BAR_ACTION_ROUTER_TEST := $(OBJ_DIR)/touch-bar-action-router-test
TOUCH_BAR_LYRICS_TEST := $(OBJ_DIR)/touch-bar-lyrics-test
AUDIO_CAPTURE_PACKETIZER_TEST := $(OBJ_DIR)/audio-capture-packetizer-test
WINDOW_SNAPBACK_TEST := $(OBJ_DIR)/window-snapback-test
LAN_BRIDGE_TEST := $(OBJ_DIR)/lan-bridge-test
OINK_UI_TEST := $(OBJ_DIR)/oink-ui-test
TEXT_INPUT_TEST := $(OBJ_DIR)/text-input-test
UPDATE_MANAGER_TEST := $(OBJ_DIR)/update-manager-test

SWIFT_SOURCES := $(wildcard $(ROOT)/Sources/*.swift)
INPUT_TEST_SOURCES := \
	$(ROOT)/Sources/TouchInputMode.swift \
	$(ROOT)/Sources/MultiFingerGestureRouter.swift \
	$(ROOT)/Sources/TrackpadKeyboardInjector.swift \
	$(ROOT)/Sources/InputEventValues.swift \
	$(ROOT)/Sources/TouchInputSink.swift \
	$(ROOT)/Sources/LiveTouchInputSink.swift \
	$(ROOT)/Sources/InputInjector.swift
BRIDGE_HEADER := $(ROOT)/Sources/include/DeskMateBridge.h
GLYPH_SOURCES := $(wildcard $(REPO)/shared/icons/svg/*.svg)

MIN_MACOS_VERSION ?= 15.0
SDK := $(shell xcrun --sdk macosx --show-sdk-path)
SWIFTC := xcrun --sdk macosx swiftc
SWIFT_TARGET := $(ARCH)-apple-macosx$(MIN_MACOS_VERSION)
DIST_LIBUSB_PREFIX := $(BUILD_DIR)/libusb-$(ARCH)-macos$(MIN_MACOS_VERSION)
DEFAULT_LIBUSB_PREFIX = $(shell if test -f "$(DIST_LIBUSB_PREFIX)/lib/libusb-1.0.0.dylib"; then echo "$(DIST_LIBUSB_PREFIX)"; else brew --prefix libusb 2>/dev/null || (test -d /opt/homebrew && echo /opt/homebrew || echo /usr/local); fi)
LIBUSB_PREFIX ?= $(DEFAULT_LIBUSB_PREFIX)

FRAMEWORKS := \
	-framework Accelerate \
	-framework AppKit \
	-framework AudioToolbox \
	-framework CoreAudio \
	-framework CoreFoundation \
	-framework CoreGraphics \
	-framework CoreImage \
	-framework CoreMedia \
	-framework CoreVideo \
	-framework IOKit \
	-framework ScreenCaptureKit \
	-framework VideoToolbox \
	-framework ApplicationServices \
	-framework ServiceManagement \
	-framework UserNotifications

CORE_INCLUDES := -I$(REPO)/core/include -I$(REPO)/apps/common/include -I$(ROOT)/include -I$(ROOT)/Sources/include -I$(ROOT)/AudioDriver \
	-I$(LIBUSB_PREFIX)/include
CORE_FLAGS := -std=c++20 -Wall -Wextra -Wpedantic -Wno-deprecated-enum-enum-conversion \
	-O2 -arch $(ARCH) -mmacosx-version-min=$(MIN_MACOS_VERSION) -isysroot $(SDK) $(CORE_INCLUDES)

.PHONY: all build app libusb dmg zip test clean list-displays help

all: app

help:
	@printf '%s\n' \
		'make app           Build build/桌伴副屏.app' \
		'make libusb        Build macOS $(MIN_MACOS_VERSION)-targeted libusb into build/' \
		'make dmg           Bundle macOS $(MIN_MACOS_VERSION)-compatible libusb and package DeskMate.dmg' \
		'make test          Build and run host contract checks' \
		'make list-displays Print the online display inventory' \
		'make device-foreground HDC=... Push and start the AOA foreground helper' \
		'make clean         Remove build output'

$(BUILD_DIR):
	@mkdir -p "$(BUILD_DIR)"

$(MODULE_CACHE):
	@mkdir -p "$(MODULE_CACHE)"

$(OBJ_DIR):
	@mkdir -p "$(OBJ_DIR)"

$(CORE_OBJ_DIR):
	@mkdir -p "$@"

CORE_HEADERS := $(wildcard $(REPO)/core/include/deskmate/*.hpp)
APP_COMMON_HEADERS := $(wildcard $(REPO)/apps/common/include/deskmate/platform/*.hpp)

$(CORE_OBJ_DIR)/%.o: $(REPO)/core/src/%.cpp $(CORE_HEADERS) | $(CORE_OBJ_DIR)
	@printf 'Building %s\n' "$@"
	@xcrun --sdk macosx clang++ $(CORE_FLAGS) -c "$<" -o "$@"

$(OBJ_DIR)/common-%.o: $(REPO)/apps/common/src/%.cpp $(CORE_HEADERS) $(APP_COMMON_HEADERS) | $(OBJ_DIR)
	@printf 'Building %s\n' "$@"
	@xcrun --sdk macosx clang++ $(CORE_FLAGS) -c "$<" -o "$@"

$(OBJ_DIR)/%.o: $(ROOT)/Sources/%.cpp $(ROOT)/Sources/BridgeInternal.hpp $(ROOT)/include/DMBridge.h $(CORE_HEADERS) $(APP_COMMON_HEADERS) | $(OBJ_DIR)
	@printf 'Building %s\n' "$@"
	@xcrun --sdk macosx clang++ $(CORE_FLAGS) -c "$<" -o "$@"

$(OBJC_OBJECT): $(ROOT)/Sources/DMVirtualDisplay.m $(BRIDGE_HEADER) | $(OBJ_DIR) $(MODULE_CACHE)
	@printf 'Building %s\n' "$@"
	@CLANG_MODULE_CACHE_PATH="$(MODULE_CACHE)/clang" \
		xcrun --sdk macosx clang \
		-arch "$(ARCH)" \
		-isysroot "$(SDK)" \
		-mmacosx-version-min=$(MIN_MACOS_VERSION) \
		-fobjc-arc \
		-fmodules \
		-I "$(ROOT)/Sources/include" \
		-I "$(DESKTOP_CORE_INC)" \
		-c "$<" \
		-o "$@"

$(HID_OBJC_OBJECT): $(ROOT)/Sources/DMVirtualHID.m $(BRIDGE_HEADER) | $(OBJ_DIR) $(MODULE_CACHE)
	@printf 'Building %s\n' "$@"
	@CLANG_MODULE_CACHE_PATH="$(MODULE_CACHE)/clang" \
		xcrun --sdk macosx clang \
		-arch "$(ARCH)" \
		-isysroot "$(SDK)" \
		-mmacosx-version-min=$(MIN_MACOS_VERSION) \
		-fobjc-arc \
		-fmodules \
		-I "$(ROOT)/Sources/include" \
		-I "$(DESKTOP_CORE_INC)" \
		-c "$<" \
		-o "$@"

$(MR_ADAPTER_DYLIB): $(ROOT)/Sources/DMMediaRemoteAdapter.m | $(OBJ_DIR)
	@printf 'Building %s\n' "$@"
	@xcrun --sdk macosx clang \
		-dynamiclib \
		-fobjc-arc \
		-O2 \
		-arch "$(ARCH)" \
		-isysroot "$(SDK)" \
		-mmacosx-version-min=$(MIN_MACOS_VERSION) \
		-framework Foundation \
		-framework CoreFoundation \
		-install_name "@rpath/libDMMediaRemoteAdapter.dylib" \
		"$<" \
		-o "$@"

$(VIRTUAL_MIC_BIN): $(VIRTUAL_MIC_SRC) $(VIRTUAL_MIC_SHM) $(VIRTUAL_MIC_PLIST) | $(BUILD_DIR)
	@printf 'Building %s (universal arm64 + x86_64)\n' "$(VIRTUAL_MIC_DRIVER)"
	@rm -rf "$(VIRTUAL_MIC_DRIVER)"
	@mkdir -p "$(VIRTUAL_MIC_DRIVER)/Contents/MacOS"
	@cp "$(VIRTUAL_MIC_PLIST)" "$(VIRTUAL_MIC_DRIVER)/Contents/Info.plist"
	@xcrun --sdk macosx clang++ \
		-std=c++20 -Wall -Wextra -O2 -bundle \
		-arch arm64 -arch x86_64 \
		-mmacosx-version-min=$(MIN_MACOS_VERSION) \
		-isysroot "$(SDK)" \
		-I"$(ROOT)/AudioDriver" \
		-framework CoreFoundation \
		"$(VIRTUAL_MIC_SRC)" \
		-o "$(VIRTUAL_MIC_BIN)"

$(DESKTOP_CORE_LIB): $(DESKTOP_CORE_SOURCES) | $(OBJ_DIR)
	@printf 'Building %s (%s)\n' "$@" "$(RUST_TARGET)"
	@MACOSX_DEPLOYMENT_TARGET="$(MIN_MACOS_VERSION)" \
		CARGO_TARGET_DIR="$(DESKTOP_CORE_TARGET_DIR)" \
		"$(CARGO)" build --release --manifest-path "$(DESKTOP_CORE_DIR)/Cargo.toml" --target "$(RUST_TARGET)"

$(USB_NET_HELPER_BIN): $(USB_NET_HELPER_SOURCES) | $(OBJ_DIR)
	@printf 'Building %s (%s)\n' "$@" "$(RUST_TARGET)"
	@MACOSX_DEPLOYMENT_TARGET="$(MIN_MACOS_VERSION)" \
		LIBUSB_PREFIX="$(LIBUSB_PREFIX)" \
		CARGO_TARGET_DIR="$(USB_NET_HELPER_TARGET_DIR)" \
		"$(CARGO)" build --release --manifest-path "$(USB_NET_HELPER_DIR)/Cargo.toml" --target "$(RUST_TARGET)"
	@cp -f "$(USB_NET_HELPER_BUILT_BIN)" "$@"
	@chmod 755 "$@"
	@linked="$$(otool -L "$@" | awk '/libusb-1\.0.*\.dylib/{print $$1; exit}')"; \
	if [[ -n "$$linked" && "$$linked" != "@rpath/libusb-1.0.0.dylib" ]]; then \
		install_name_tool -change "$$linked" "@rpath/libusb-1.0.0.dylib" "$@"; \
	fi
	@if ! otool -l "$@" | grep -A2 LC_RPATH | grep -q '@executable_path/../../Frameworks'; then \
		install_name_tool -add_rpath "@executable_path/../../Frameworks" "$@"; \
	fi
	@install_name_tool -delete_rpath "$(LIBUSB_PREFIX)/lib" "$@" 2>/dev/null || true
	@install_name_tool -delete_rpath "/opt/homebrew/lib" "$@" 2>/dev/null || true
	@install_name_tool -delete_rpath "/usr/local/lib" "$@" 2>/dev/null || true
	@codesign --force --sign - "$@"

build: $(CORE_OBJECTS) $(APP_COMMON_OBJECTS) $(BRIDGE_OBJECTS) $(OBJC_OBJECT) $(HID_OBJC_OBJECT) $(DESKTOP_CORE_LIB) $(MR_ADAPTER_DYLIB) $(MR_ADAPTER_SCRIPT) $(VIRTUAL_MIC_BIN) $(USB_NET_HELPER_BIN) $(ROOT)/Resources/AppIcon.icns $(GLYPH_SOURCES) | $(BUILD_DIR) $(MODULE_CACHE)
	@rm -rf "$(APP)"
	@mkdir -p "$(APP)/Contents/MacOS" "$(APP)/Contents/Frameworks" "$(APP)/Contents/Resources/icons" "$(APP)/Contents/Library/Audio/Plug-Ins/HAL" "$(APP)/Contents/Library/Helpers"
	@cp -R "$(VIRTUAL_MIC_DRIVER)" "$(APP)/Contents/Library/Audio/Plug-Ins/HAL/DeskMateVirtualMic.driver"
	@cp -f "$(USB_NET_HELPER_BIN)" "$(APP)/Contents/Library/Helpers/DeskMateUsbNetHelper"
	@chmod 755 "$(APP)/Contents/Library/Helpers/DeskMateUsbNetHelper"
	@if test -f "$(LIBUSB_PREFIX)/lib/libusb-1.0.0.dylib"; then \
		REAL_LIBUSB="$$(python3 -c 'import os, sys; print(os.path.realpath(sys.argv[1]))' "$(LIBUSB_PREFIX)/lib/libusb-1.0.0.dylib")"; \
		cp -f "$$REAL_LIBUSB" "$(APP)/Contents/Frameworks/libusb-1.0.0.dylib"; \
		chmod 755 "$(APP)/Contents/Frameworks/libusb-1.0.0.dylib"; \
		install_name_tool -id "@rpath/libusb-1.0.0.dylib" "$(APP)/Contents/Frameworks/libusb-1.0.0.dylib"; \
		codesign --force --sign - "$(APP)/Contents/Frameworks/libusb-1.0.0.dylib"; \
	fi
	@cp "$(ROOT)/Info.plist" "$(APP)/Contents/Info.plist"
	@cp "$(ROOT)/Resources/AppIcon.icns" "$(APP)/Contents/Resources/AppIcon.icns"
	@cp "$(REPO)/shared/icons/svg/"*.svg "$(APP)/Contents/Resources/icons/"
	@cp "$(MR_ADAPTER_DYLIB)" "$(APP)/Contents/Frameworks/libDMMediaRemoteAdapter.dylib"
	@cp "$(MR_ADAPTER_SCRIPT)" "$(APP)/Contents/Resources/dm-mediaremote-adapter.pl"
	@chmod 755 "$(APP)/Contents/Frameworks/libDMMediaRemoteAdapter.dylib" "$(APP)/Contents/Resources/dm-mediaremote-adapter.pl"
	@printf 'Linking %s\n' "$(BIN)"
	@CLANG_MODULE_CACHE_PATH="$(MODULE_CACHE)/clang" \
		SWIFT_MODULE_CACHE_PATH="$(MODULE_CACHE)/swift" \
		$(SWIFTC) \
		-sdk "$(SDK)" \
		-target "$(SWIFT_TARGET)" \
		-swift-version 5 \
		-module-cache-path "$(MODULE_CACHE)/swift" \
		-import-objc-header "$(BRIDGE_HEADER)" \
		-O \
		$(FRAMEWORKS) \
		-Xcc -I$(ROOT)/include \
		-Xcc -I$(DESKTOP_CORE_INC) \
		-Xlinker -L$(LIBUSB_PREFIX)/lib \
		-Xlinker -lusb-1.0 \
		-Xlinker -lc++ \
		-Xlinker -rpath -Xlinker $(LIBUSB_PREFIX)/lib \
		-o "$(BIN)" \
		$(SWIFT_SOURCES) \
		$(CORE_OBJECTS) \
		$(APP_COMMON_OBJECTS) \
		$(BRIDGE_OBJECTS) \
		$(OBJC_OBJECT) \
		$(HID_OBJC_OBJECT) \
		$(DESKTOP_CORE_LIB)

app: build

libusb:
	@bash "$(ROOT)/scripts/build-libusb.sh" "$(DIST_LIBUSB_PREFIX)" "$(ARCH)" "$(MIN_MACOS_VERSION)"

dmg:
	@set -euo pipefail; \
	PKG_LIBUSB_PREFIX="$(LIBUSB_PREFIX)"; \
	if ! bash "$(ROOT)/scripts/build-libusb.sh" --check "$$PKG_LIBUSB_PREFIX" "$(ARCH)" "$(MIN_MACOS_VERSION)"; then \
		printf 'libusb at %s is missing or targets macOS > %s; building macOS %s-compatible libusb...\n' "$$PKG_LIBUSB_PREFIX" "$(MIN_MACOS_VERSION)" "$(MIN_MACOS_VERSION)"; \
		bash "$(ROOT)/scripts/build-libusb.sh" "$(DIST_LIBUSB_PREFIX)" "$(ARCH)" "$(MIN_MACOS_VERSION)"; \
		PKG_LIBUSB_PREFIX="$(DIST_LIBUSB_PREFIX)"; \
	fi; \
	$(MAKE) -C "$(ROOT)" app ARCH="$(ARCH)" VERSION="$(VERSION)" MIN_MACOS_VERSION="$(MIN_MACOS_VERSION)" LIBUSB_PREFIX="$$PKG_LIBUSB_PREFIX"; \
	MIN_MACOS_VERSION="$(MIN_MACOS_VERSION)" bash "$(ROOT)/scripts/package-dmg.sh" "$(APP)" "$(DMG)" "$$PKG_LIBUSB_PREFIX" "桌伴副屏" "$(APP_ZIP)"
	@mkdir -p "$(REPO)/dist/macos"
	@cp -f "$(DMG)" "$(REPO)/dist/macos/"
	@cp -f "$(APP_ZIP)" "$(REPO)/dist/macos/"
	@printf 'Copied macOS packages to %s\n' "$(REPO)/dist/macos/"

zip: dmg

$(USB_BYTE_IO_TEST): $(ROOT)/tests/usb_byte_io_test.cpp $(BRIDGE_OBJECTS) $(APP_COMMON_OBJECTS) $(ROOT)/Sources/BridgeInternal.hpp $(ROOT)/include/DMBridge.h $(CORE_OBJECTS) | $(OBJ_DIR)
	@xcrun --sdk macosx clang++ $(CORE_FLAGS) "$<" $(BRIDGE_OBJECTS) $(APP_COMMON_OBJECTS) $(CORE_OBJECTS) \
		-framework IOKit -framework CoreFoundation \
		-L"$(LIBUSB_PREFIX)/lib" -lusb-1.0 -Wl,-rpath,"$(LIBUSB_PREFIX)/lib" -o "$@"

$(TRACKPAD_KEYBOARD_TEST): $(ROOT)/tests/trackpad_keyboard_test.swift $(ROOT)/Sources/TrackpadKeyboardInjector.swift $(ROOT)/Sources/MultiFingerGestureRouter.swift $(DESKTOP_CORE_LIB) $(BRIDGE_HEADER) | $(OBJ_DIR) $(MODULE_CACHE)
	@CLANG_MODULE_CACHE_PATH="$(MODULE_CACHE)/clang" \
		SWIFT_MODULE_CACHE_PATH="$(MODULE_CACHE)/swift" \
		$(SWIFTC) -sdk "$(SDK)" -target "$(SWIFT_TARGET)" -swift-version 5 \
		-module-cache-path "$(MODULE_CACHE)/swift" \
		-import-objc-header "$(BRIDGE_HEADER)" -O \
		-framework AppKit -framework CoreGraphics -framework Foundation \
		-Xcc -I$(ROOT)/include \
		-Xcc -I$(DESKTOP_CORE_INC) \
		-parse-as-library -o "$@" \
		"$(ROOT)/Sources/MultiFingerGestureRouter.swift" \
		"$(ROOT)/Sources/TrackpadKeyboardInjector.swift" \
		"$(DESKTOP_CORE_LIB)" "$<"

$(PEN_INPUT_TEST): $(ROOT)/tests/pen_input_test.swift $(INPUT_TEST_SOURCES) $(HID_OBJC_OBJECT) $(DESKTOP_CORE_LIB) $(BRIDGE_HEADER) | $(OBJ_DIR) $(MODULE_CACHE)
	@CLANG_MODULE_CACHE_PATH="$(MODULE_CACHE)/clang" \
		SWIFT_MODULE_CACHE_PATH="$(MODULE_CACHE)/swift" \
		$(SWIFTC) -sdk "$(SDK)" -target "$(SWIFT_TARGET)" -swift-version 5 \
		-module-cache-path "$(MODULE_CACHE)/swift" \
		-import-objc-header "$(BRIDGE_HEADER)" -O \
		-framework AppKit -framework CoreGraphics -framework Foundation -framework IOKit \
		-Xcc -I$(ROOT)/include \
		-Xcc -I$(DESKTOP_CORE_INC) \
		-parse-as-library -o "$@" \
		$(INPUT_TEST_SOURCES) \
		"$(HID_OBJC_OBJECT)" \
		"$(DESKTOP_CORE_LIB)" "$<"

$(MULTI_FINGER_GESTURE_TEST): $(ROOT)/tests/multi_finger_gesture_test.swift $(INPUT_TEST_SOURCES) $(HID_OBJC_OBJECT) $(DESKTOP_CORE_LIB) $(BRIDGE_HEADER) | $(OBJ_DIR) $(MODULE_CACHE)
	@CLANG_MODULE_CACHE_PATH="$(MODULE_CACHE)/clang" \
		SWIFT_MODULE_CACHE_PATH="$(MODULE_CACHE)/swift" \
		$(SWIFTC) -sdk "$(SDK)" -target "$(SWIFT_TARGET)" -swift-version 5 \
		-module-cache-path "$(MODULE_CACHE)/swift" \
		-import-objc-header "$(BRIDGE_HEADER)" -O \
		-framework AppKit -framework CoreGraphics -framework Foundation -framework IOKit \
		-Xcc -I$(ROOT)/include \
		-Xcc -I$(DESKTOP_CORE_INC) \
		-parse-as-library -o "$@" \
		$(INPUT_TEST_SOURCES) \
		"$(HID_OBJC_OBJECT)" \
		"$(DESKTOP_CORE_LIB)" "$<"

$(MAIN_MENU_TEST): $(ROOT)/tests/main_menu_test.swift $(ROOT)/Sources/MainMenu.swift | $(OBJ_DIR)
	@$(SWIFTC) -sdk "$(SDK)" -target "$(SWIFT_TARGET)" -swift-version 5 $^ -o "$@"

$(DISPLAY_TOPOLOGY_TEST): $(ROOT)/tests/display_topology_test.swift $(ROOT)/Sources/PairedDeviceStore.swift $(ROOT)/Sources/DisplayTopology.swift $(DESKTOP_CORE_LIB) $(BRIDGE_HEADER) | $(OBJ_DIR) $(MODULE_CACHE)
	@CLANG_MODULE_CACHE_PATH="$(MODULE_CACHE)/clang" \
		SWIFT_MODULE_CACHE_PATH="$(MODULE_CACHE)/swift" \
		$(SWIFTC) -sdk "$(SDK)" -target "$(SWIFT_TARGET)" -swift-version 5 \
		-module-cache-path "$(MODULE_CACHE)/swift" \
		-import-objc-header "$(BRIDGE_HEADER)" -O \
		-framework AppKit -framework CoreGraphics -framework Foundation -framework SwiftUI \
		-Xcc -I$(ROOT)/include \
		-Xcc -I$(DESKTOP_CORE_INC) \
		-parse-as-library -o "$@" \
		"$(ROOT)/Sources/PairedDeviceStore.swift" \
		"$(ROOT)/Sources/DisplayTopology.swift" \
		"$(DESKTOP_CORE_LIB)" "$<"

$(VIRTUAL_MIC_INSTALL_TEST): $(ROOT)/tests/virtual_mic_install_test.swift $(ROOT)/Sources/VirtualMicManager.swift | $(OBJ_DIR)
	@$(SWIFTC) -sdk "$(SDK)" -target "$(SWIFT_TARGET)" -swift-version 5 -framework CoreAudio -parse-as-library $^ -o "$@"

$(VIRTUAL_MIC_DRIVER_TEST): $(ROOT)/tests/virtual_mic_driver_test.cpp $(VIRTUAL_MIC_SRC) $(VIRTUAL_MIC_SHM) | $(OBJ_DIR)
	@xcrun --sdk macosx clang++ -std=c++20 -Wall -Wextra -O2 \
		-arch "$(ARCH)" -mmacosx-version-min=$(MIN_MACOS_VERSION) -isysroot "$(SDK)" \
		-I"$(ROOT)/AudioDriver" \
		-framework CoreFoundation \
		"$(ROOT)/tests/virtual_mic_driver_test.cpp" "$(VIRTUAL_MIC_SRC)" -o "$@"

$(USB_NET_HELPER_INSTALL_TEST): $(ROOT)/tests/usb_net_helper_install_test.swift $(ROOT)/Sources/UsbNetHelperManager.swift | $(OBJ_DIR)
	@$(SWIFTC) -sdk "$(SDK)" -target "$(SWIFT_TARGET)" -swift-version 5 -parse-as-library $^ -o "$@"

$(IDLE_FRAME_PACER_TEST): $(ROOT)/tests/idle_frame_pacer_test.swift $(ROOT)/Sources/IdleFramePacer.swift | $(OBJ_DIR) $(MODULE_CACHE)
	@CLANG_MODULE_CACHE_PATH="$(MODULE_CACHE)/clang" \
		SWIFT_MODULE_CACHE_PATH="$(MODULE_CACHE)/swift" \
		$(SWIFTC) -sdk "$(SDK)" -target "$(SWIFT_TARGET)" -swift-version 5 \
		-module-cache-path "$(MODULE_CACHE)/swift" -O \
		-framework CoreMedia -framework CoreVideo -framework Foundation \
		-parse-as-library -o "$@" \
		"$(ROOT)/Sources/IdleFramePacer.swift" "$<"

$(HDR10_PIPELINE_TEST): $(ROOT)/tests/hdr10_pipeline_test.swift $(ROOT)/Sources/AnnexB.swift $(ROOT)/Sources/VideoEncoder.swift $(ROOT)/Sources/CapturePipeline.swift $(ROOT)/Sources/IdleFramePacer.swift $(OBJC_OBJECT) $(BRIDGE_HEADER) | $(OBJ_DIR) $(MODULE_CACHE)
	@CLANG_MODULE_CACHE_PATH="$(MODULE_CACHE)/clang" \
		SWIFT_MODULE_CACHE_PATH="$(MODULE_CACHE)/swift" \
		$(SWIFTC) -sdk "$(SDK)" -target "$(SWIFT_TARGET)" -swift-version 5 \
		-module-cache-path "$(MODULE_CACHE)/swift" \
		-import-objc-header "$(BRIDGE_HEADER)" -O \
		-framework AppKit -framework CoreGraphics -framework CoreMedia -framework CoreVideo -framework Foundation -framework ScreenCaptureKit -framework VideoToolbox \
		-Xcc -I$(ROOT)/include \
		-Xcc -I$(DESKTOP_CORE_INC) \
		-parse-as-library -o "$@" \
		"$(ROOT)/Sources/AnnexB.swift" \
		"$(ROOT)/Sources/IdleFramePacer.swift" \
		"$(ROOT)/Sources/VideoEncoder.swift" \
		"$(ROOT)/Sources/CapturePipeline.swift" \
		"$(OBJC_OBJECT)" "$<"

$(DOCK_POWER_POLICY_TEST): $(ROOT)/tests/dock_power_policy_test.swift $(ROOT)/Sources/DockVisibilityPolicy.swift $(ROOT)/Sources/MacSystemPowerPolicy.swift $(ROOT)/Sources/LanDiscoveryPublisher.swift $(ROOT)/Sources/PowerKeepAliveController.swift | $(OBJ_DIR)
	@$(SWIFTC) -sdk "$(SDK)" -target "$(SWIFT_TARGET)" -swift-version 5 -framework IOKit -parse-as-library $^ -o "$@"

$(TOUCH_BAR_ACTION_ROUTER_TEST): $(ROOT)/tests/touch_bar_action_router_test.swift $(ROOT)/Sources/TouchBarActionRouter.swift | $(OBJ_DIR)
	@$(SWIFTC) -sdk "$(SDK)" -target "$(SWIFT_TARGET)" -swift-version 5 -parse-as-library $^ -o "$@"

$(TOUCH_BAR_LYRICS_TEST): $(ROOT)/tests/touch_bar_lyrics_test.swift $(ROOT)/Sources/TouchBarLyricsService.swift | $(OBJ_DIR)
	@$(SWIFTC) -sdk "$(SDK)" -target "$(SWIFT_TARGET)" -swift-version 5 -framework Foundation -parse-as-library $^ -o "$@"

$(AUDIO_CAPTURE_PACKETIZER_TEST): $(ROOT)/tests/audio_capture_packetizer_test.swift $(ROOT)/Sources/AudioCapturePipeline.swift | $(OBJ_DIR) $(MODULE_CACHE)
	@CLANG_MODULE_CACHE_PATH="$(MODULE_CACHE)/clang" \
		SWIFT_MODULE_CACHE_PATH="$(MODULE_CACHE)/swift" \
		$(SWIFTC) -sdk "$(SDK)" -target "$(SWIFT_TARGET)" -swift-version 5 \
		-module-cache-path "$(MODULE_CACHE)/swift" -O \
		-framework AudioToolbox -framework CoreAudio -framework Foundation \
		-parse-as-library -o "$@" \
		"$(ROOT)/Sources/AudioCapturePipeline.swift" "$<"

$(WINDOW_SNAPBACK_TEST): $(ROOT)/tests/window_snapback_test.swift $(ROOT)/Sources/WindowSnapbackPlanner.swift $(DESKTOP_CORE_LIB) $(BRIDGE_HEADER) | $(OBJ_DIR) $(MODULE_CACHE)
	@CLANG_MODULE_CACHE_PATH="$(MODULE_CACHE)/clang" \
		SWIFT_MODULE_CACHE_PATH="$(MODULE_CACHE)/swift" \
		$(SWIFTC) -sdk "$(SDK)" -target "$(SWIFT_TARGET)" -swift-version 5 \
		-module-cache-path "$(MODULE_CACHE)/swift" \
		-import-objc-header "$(BRIDGE_HEADER)" -O \
		-framework CoreGraphics -framework Foundation \
		-Xcc -I$(ROOT)/include \
		-Xcc -I$(DESKTOP_CORE_INC) \
		-parse-as-library -o "$@" \
		"$(ROOT)/Sources/WindowSnapbackPlanner.swift" \
		"$(DESKTOP_CORE_LIB)" "$<"

$(LAN_BRIDGE_TEST): $(ROOT)/tests/lan_bridge_test.cpp $(BRIDGE_OBJECTS) $(APP_COMMON_OBJECTS) $(ROOT)/Sources/BridgeInternal.hpp $(ROOT)/include/DMBridge.h $(CORE_OBJECTS) | $(OBJ_DIR)
	@xcrun --sdk macosx clang++ $(CORE_FLAGS) "$<" $(BRIDGE_OBJECTS) $(APP_COMMON_OBJECTS) $(CORE_OBJECTS) \
		-framework IOKit -framework CoreFoundation \
		-L"$(LIBUSB_PREFIX)/lib" -lusb-1.0 -Wl,-rpath,"$(LIBUSB_PREFIX)/lib" -o "$@"

$(OINK_UI_TEST): $(ROOT)/tests/oink_ui_test.swift $(ROOT)/Sources/OinkTheme.swift $(ROOT)/Sources/PerformanceMetrics.swift | $(OBJ_DIR) $(MODULE_CACHE)
	@CLANG_MODULE_CACHE_PATH="$(MODULE_CACHE)/clang" \
		SWIFT_MODULE_CACHE_PATH="$(MODULE_CACHE)/swift" \
		$(SWIFTC) -sdk "$(SDK)" -target "$(SWIFT_TARGET)" -swift-version 5 \
		-module-cache-path "$(MODULE_CACHE)/swift" -O \
		-framework AppKit -framework Foundation -framework SwiftUI \
		-parse-as-library -o "$@" \
		"$(ROOT)/Sources/OinkTheme.swift" \
		"$(ROOT)/Sources/PerformanceMetrics.swift" "$<"

$(TEXT_INPUT_TEST): $(ROOT)/tests/text_input_test.swift $(INPUT_TEST_SOURCES) $(HID_OBJC_OBJECT) $(DESKTOP_CORE_LIB) $(BRIDGE_HEADER) | $(OBJ_DIR) $(MODULE_CACHE)
	@CLANG_MODULE_CACHE_PATH="$(MODULE_CACHE)/clang" \
		SWIFT_MODULE_CACHE_PATH="$(MODULE_CACHE)/swift" \
		$(SWIFTC) -sdk "$(SDK)" -target "$(SWIFT_TARGET)" -swift-version 5 \
		-module-cache-path "$(MODULE_CACHE)/swift" \
		-import-objc-header "$(BRIDGE_HEADER)" -O \
		-framework AppKit -framework CoreGraphics -framework Foundation -framework IOKit \
		-Xcc -I$(ROOT)/include \
		-Xcc -I$(DESKTOP_CORE_INC) \
		-parse-as-library -o "$@" \
		$(INPUT_TEST_SOURCES) \
		"$(HID_OBJC_OBJECT)" \
		"$(DESKTOP_CORE_LIB)" "$<"

$(UPDATE_MANAGER_TEST): $(ROOT)/tests/update_manager_test.swift $(ROOT)/Sources/UpdateManager.swift | $(OBJ_DIR) $(MODULE_CACHE)
	@CLANG_MODULE_CACHE_PATH="$(MODULE_CACHE)/clang" \
		SWIFT_MODULE_CACHE_PATH="$(MODULE_CACHE)/swift" \
		$(SWIFTC) -sdk "$(SDK)" -target "$(SWIFT_TARGET)" -swift-version 5 \
		-module-cache-path "$(MODULE_CACHE)/swift" -O \
		-framework AppKit -framework CryptoKit -framework Foundation \
		-parse-as-library -o "$@" \
		"$(ROOT)/Sources/UpdateManager.swift" "$<"

test: app $(USB_BYTE_IO_TEST) $(TRACKPAD_KEYBOARD_TEST) $(PEN_INPUT_TEST) $(MULTI_FINGER_GESTURE_TEST) $(MAIN_MENU_TEST) $(DISPLAY_TOPOLOGY_TEST) $(VIRTUAL_MIC_INSTALL_TEST) $(VIRTUAL_MIC_DRIVER_TEST) $(USB_NET_HELPER_INSTALL_TEST) $(IDLE_FRAME_PACER_TEST) $(HDR10_PIPELINE_TEST) $(DOCK_POWER_POLICY_TEST) $(TOUCH_BAR_ACTION_ROUTER_TEST) $(TOUCH_BAR_LYRICS_TEST) $(AUDIO_CAPTURE_PACKETIZER_TEST) $(WINDOW_SNAPBACK_TEST) $(LAN_BRIDGE_TEST) $(OINK_UI_TEST) $(TEXT_INPUT_TEST) $(UPDATE_MANAGER_TEST)
	@EXPECTED_ARCH="$(ARCH)" bash "$(ROOT)/tests/contract.sh" "$(APP)"
	@CARGO_TARGET_DIR="$(DESKTOP_CORE_TARGET_DIR)" "$(CARGO)" test --manifest-path "$(DESKTOP_CORE_DIR)/Cargo.toml" --target "$(RUST_TARGET)"
	@LIBUSB_PREFIX="$(LIBUSB_PREFIX)" CARGO_TARGET_DIR="$(USB_NET_HELPER_TARGET_DIR)" "$(CARGO)" test --manifest-path "$(USB_NET_HELPER_DIR)/Cargo.toml" --target "$(RUST_TARGET)"
	@"$(USB_BYTE_IO_TEST)"
	@"$(LAN_BRIDGE_TEST)"
	@"$(TRACKPAD_KEYBOARD_TEST)"
	@"$(PEN_INPUT_TEST)"
	@"$(MULTI_FINGER_GESTURE_TEST)"
	@"$(MAIN_MENU_TEST)"
	@"$(DISPLAY_TOPOLOGY_TEST)"
	@"$(VIRTUAL_MIC_INSTALL_TEST)"
	@"$(VIRTUAL_MIC_DRIVER_TEST)"
	@"$(USB_NET_HELPER_INSTALL_TEST)"
	@"$(IDLE_FRAME_PACER_TEST)"
	@"$(HDR10_PIPELINE_TEST)"
	@"$(DOCK_POWER_POLICY_TEST)"
	@"$(TOUCH_BAR_ACTION_ROUTER_TEST)"
	@"$(TOUCH_BAR_LYRICS_TEST)"
	@"$(AUDIO_CAPTURE_PACKETIZER_TEST)"
	@"$(WINDOW_SNAPBACK_TEST)"
	@"$(OINK_UI_TEST)"
	@"$(TEXT_INPUT_TEST)"
	@"$(UPDATE_MANAGER_TEST)"

list-displays: app
	@"$(BIN)" --list-displays

# Pushes the "keep the ability in the foreground across the AOA flip" helper and
# starts it detached on the tablet. Must be run while the tablet is still HDC.
device-foreground:
	@test -n "$(HDC)" || { echo 'usage: make device-foreground HDC=/path/to/hdc' >&2; exit 2; }
	@test -n "$(BUNDLE)" || { echo 'usage: make device-foreground HDC=... BUNDLE=com.example.app' >&2; exit 2; }
	@"$(HDC)" file send "$(ROOT)/tools/device-foreground.sh" /data/local/tmp/deskmate_fg.sh
	@"$(HDC)" shell "chmod 755 /data/local/tmp/deskmate_fg.sh"
	@"$(HDC)" shell "DESKMATE_BUNDLE=$(BUNDLE) nohup sh /data/local/tmp/deskmate_fg.sh >/dev/null 2>&1 &"
	@echo "foreground helper running on the tablet for bundle $(BUNDLE)"

clean:
	@rm -rf "$(BUILD_DIR)"
