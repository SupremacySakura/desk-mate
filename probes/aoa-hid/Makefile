# 历史验证探针：依赖已退役的 apps/common C++ 参考实现快照，不参与当前构建/CI。
# 当前 AOA HID 实现与测试位于 rust/crates/deskmate-transport/src/aoa_hid.rs 及其集成测试。
SHELL := /bin/bash

PROBE_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
REPO_ROOT := $(abspath $(PROBE_DIR)/../..)
BUILD_DIR := $(PROBE_DIR)/build
BIN := $(BUILD_DIR)/aoa_hid_probe

CXX ?= clang++
CXXFLAGS := -std=c++20 -Wall -Wextra -Wpedantic -Werror -O2 -g

PKG_CONFIG := $(shell command -v pkg-config 2>/dev/null)
ifneq ($(PKG_CONFIG),)
  LIBUSB_CFLAGS := $(shell pkg-config --cflags libusb-1.0 2>/dev/null)
  LIBUSB_LIBS := $(shell pkg-config --libs libusb-1.0 2>/dev/null)
endif

ifeq ($(LIBUSB_LIBS),)
  ifeq ($(shell test -f /opt/homebrew/opt/libusb/include/libusb-1.0/libusb.h && echo yes),yes)
    LIBUSB_CFLAGS := -isystem /opt/homebrew/opt/libusb/include
    LIBUSB_LIBS := -L/opt/homebrew/opt/libusb/lib -lusb-1.0 -Wl,-rpath,/opt/homebrew/opt/libusb/lib
  else ifeq ($(shell test -f /usr/local/opt/libusb/include/libusb-1.0/libusb.h && echo yes),yes)
    LIBUSB_CFLAGS := -isystem /usr/local/opt/libusb/include
    LIBUSB_LIBS := -L/usr/local/opt/libusb/lib -lusb-1.0 -Wl,-rpath,/opt/homebrew/opt/libusb/lib
  else
    $(error libusb-1.0 not found; install via Homebrew (brew install libusb) or pkg-config)
  endif
else
  LIBUSB_CFLAGS := $(patsubst -I%,-isystem %,$(LIBUSB_CFLAGS))
endif

SRCS := \
	$(PROBE_DIR)/aoa_hid_probe.cpp

INCLUDES :=

.PHONY: all probe-h0 clean

all: $(BIN)

$(BUILD_DIR):
	@mkdir -p "$(BUILD_DIR)"

$(BIN): $(SRCS) | $(BUILD_DIR)
	@echo "error: 历史验证探针，依赖已退役的 C++ 参考实现快照（apps/common），不参与当前构建/CI。" >&2
	@echo "当前 Rust 等价实现见 rust/crates/deskmate-transport/src/aoa.rs 与 aoa_hid.rs。" >&2
	@exit 1
probe-h0: $(BIN)
	@"$(BIN)" --probe-h0

clean:
	@rm -rf "$(BUILD_DIR)"
