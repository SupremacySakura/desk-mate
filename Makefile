SHELL := /bin/bash

ifeq ($(origin CXX),default)
CXX := clang++
endif
CARGO ?= $(shell command -v cargo 2>/dev/null || echo "$(HOME)/.cargo/bin/cargo")
PYTHON ?= python3

BUILD_DIR := build
CPP_TEST_DIR := tests/cpp
CABI_TARGET_DIR := rust/target
CABI_ARCHIVE := $(CABI_TARGET_DIR)/release/libdeskmate_cabi.a

CPPFLAGS_FACADE := -Irust/crates/deskmate-cabi/cpp/include -Irust/crates/deskmate-cabi/include -I$(CPP_TEST_DIR)
CXXFLAGS_FACADE ?= -std=c++20 -Wall -Wextra -Wpedantic -Wno-deprecated-enum-enum-conversion
ifeq ($(shell uname -s),Darwin)
CABI_LDLIBS := -lpthread -ldl -lm
else
CABI_LDLIBS := -lpthread -ldl -lm
endif

CPP_TEST_NAMES := \
	update_tests \
	rust_cabi_test \
	protocol_extensions_tests \
	session_extensions_tests \
	session_handshake_tests \
	session_lifecycle_tests \
	lan_core_tests
CPP_TEST_BINS := $(addprefix $(BUILD_DIR)/cpp-tests/,$(CPP_TEST_NAMES))
FACADE_SMOKE_BIN := $(BUILD_DIR)/cpp-tests/cpp_facade_smoke
CABI_HEADERS := $(wildcard rust/crates/deskmate-cabi/include/*.h rust/crates/deskmate-cabi/cpp/include/deskmate/*.hpp rust/crates/deskmate-cabi/cpp/include/deskmate/*.h rust/crates/deskmate-cabi/cpp/include/deskmate/platform/*.hpp)
CABI_RUST_SOURCES := $(shell find \
	rust/crates/deskmate-cabi/src \
	rust/crates/deskmate-protocol/src \
	rust/crates/deskmate-transport/src \
	desktop-core/src \
	desktop-core/include \
	-type f \( -name '*.rs' -o -name '*.h' \)) \
	rust/crates/deskmate-cabi/Cargo.toml \
	rust/crates/deskmate-protocol/Cargo.toml \
	rust/crates/deskmate-transport/Cargo.toml \
	desktop-core/Cargo.toml \
	rust/Cargo.toml \
	rust/Cargo.lock

.PHONY: all test test-rust test-cabi test-facade test-lint facade-lib clean help

all: test

help:
	@printf '%s\n' \
		'make test        Run Rust workspace tests and C++ C-ABI/facade tests' \
		'make test-rust   Run cargo test on the Rust workspace' \
		'make test-cabi   Build and run C ABI and session/protocol tests against libdeskmate_cabi.a' \
		'make test-facade Build and run the zero-logic C++20 facade smoke test' \
		'make test-lint   Run cargo fmt --check and clippy with -D warnings'

$(CABI_ARCHIVE): $(CABI_RUST_SOURCES)
	$(CARGO) build --locked --manifest-path rust/Cargo.toml --release -p deskmate-cabi --features standalone-desktop --target-dir $(CABI_TARGET_DIR)

$(BUILD_DIR)/cpp-tests/%: $(CPP_TEST_DIR)/%.cpp $(CABI_HEADERS) $(CABI_ARCHIVE)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS_FACADE) $(CPPFLAGS_FACADE) $< $(CABI_ARCHIVE) $(CABI_LDLIBS) -o $@

$(FACADE_SMOKE_BIN): rust/crates/deskmate-cabi/tests/cpp_facade_smoke.cpp $(CABI_HEADERS) $(CABI_ARCHIVE)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS_FACADE) $(CPPFLAGS_FACADE) $< $(CABI_ARCHIVE) $(CABI_LDLIBS) -o $@

test-rust:
	$(CARGO) test --locked --manifest-path rust/Cargo.toml --workspace

test-cabi: $(CPP_TEST_BINS)
	@set -euo pipefail; \
	for bin in $(CPP_TEST_BINS); do \
		printf '==> %s\n' "$$bin"; \
		./"$$bin" testdata/golden; \
	done

test-facade: $(FACADE_SMOKE_BIN)
	./$(FACADE_SMOKE_BIN)

test-lint:
	$(CARGO) fmt --manifest-path rust/Cargo.toml --all -- --check
	$(CARGO) clippy --locked --manifest-path rust/Cargo.toml --all-targets -- -D warnings

test: test-rust test-cabi test-facade

clean:
	rm -rf $(BUILD_DIR)
