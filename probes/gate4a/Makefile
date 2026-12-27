# 历史验证探针：依赖已退役的 core/ C++ 参考实现快照，不参与当前构建/CI。
ifeq ($(origin CXX),default)
CXX := clang++
endif

ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
REPO := $(abspath $(ROOT)/../..)
BUILD_DIR ?= $(ROOT)/build
RECORDS_DIR := $(ROOT)/records
PYTHON ?= python3

CXXFLAGS := -std=c++20 -Wall -Wextra -Wpedantic -Werror -O2 -pthread
INCLUDES := -I$(ROOT)/bench

BENCH_BIN := $(BUILD_DIR)/gate4a-bench
BASELINE_JSON := $(RECORDS_DIR)/local-software-baseline.json

.PHONY: all build test bench records clean

all: test

$(BUILD_DIR):
	@mkdir -p "$(BUILD_DIR)"

$(RECORDS_DIR):
	@mkdir -p "$(RECORDS_DIR)"

$(BENCH_BIN):
	@echo "error: 历史验证探针，依赖已退役的 C++ 参考实现快照（core/），不参与当前构建/CI。" >&2
	@exit 1
build: $(BENCH_BIN)

# `make test` runs the C++20 benchmark self-tests plus every Python unit test
# and the record schema validator. No third-party build dependency: standard
# `clang++ -std=c++20` and Python 3 stdlib only.
test: $(BENCH_BIN)
	"$(BENCH_BIN)" --self-test
	cd "$(ROOT)" && $(PYTHON) -m unittest discover -s tests -p 'test_*.py' -v
	cd "$(ROOT)" && $(PYTHON) scripts/validate_records.py "$(RECORDS_DIR)"

# `make bench` runs the real local software baseline and rewrites
# records/local-software-baseline.json. It never fabricates optical or USB
# hardware numbers.
bench: $(BENCH_BIN) | $(RECORDS_DIR)
	"$(BENCH_BIN)" --json "$(BASELINE_JSON)"
	cd "$(ROOT)" && $(PYTHON) scripts/validate_records.py "$(BASELINE_JSON)"

records:
	cd "$(ROOT)" && $(PYTHON) scripts/validate_records.py "$(RECORDS_DIR)"

clean:
	rm -rf "$(BUILD_DIR)"
