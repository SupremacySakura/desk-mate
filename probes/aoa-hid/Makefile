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
	$(PROBE_DIR)/aoa_hid_probe.cpp \
	$(REPO_ROOT)/apps/common/src/aoa.cpp \
	$(REPO_ROOT)/apps/common/src/aoa_hid.cpp

INCLUDES := -I$(REPO_ROOT)/apps/common/include

.PHONY: all probe-h0 clean

all: $(BIN)

$(BUILD_DIR):
	@mkdir -p "$(BUILD_DIR)"

$(BIN): $(SRCS) $(REPO_ROOT)/apps/common/include/deskmate/platform/aoa.hpp $(REPO_ROOT)/apps/common/include/deskmate/platform/aoa_hid.hpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(LIBUSB_CFLAGS) $(SRCS) $(LIBUSB_LIBS) -o "$(BIN)"

probe-h0: $(BIN)
	@"$(BIN)" --probe-h0

clean:
	@rm -rf "$(BUILD_DIR)"
