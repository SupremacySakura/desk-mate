ifeq ($(origin CXX),default)
CXX := clang++
endif
CXXFLAGS ?= -std=c++20 -Wall -Wextra -Wpedantic -Werror -Icore/include
CPPFLAGS ?=
LDFLAGS ?=

BUILD_DIR := build
LIB := $(BUILD_DIR)/libdeskmate-protocol.a
PROTOCOL_TEST_BIN := $(BUILD_DIR)/deskmate-tests
PROTOCOL_EXT_TEST_BIN := $(BUILD_DIR)/deskmate-protocol-ext-tests
SESSION_HANDSHAKE_TEST_BIN := $(BUILD_DIR)/deskmate-session-handshake-tests
SESSION_LIFECYCLE_TEST_BIN := $(BUILD_DIR)/deskmate-session-lifecycle-tests
SESSION_EXT_TEST_BIN := $(BUILD_DIR)/deskmate-session-ext-tests
SCHEDULING_TEST_BIN := $(BUILD_DIR)/deskmate-scheduling-tests
LAN_TEST_BIN := $(BUILD_DIR)/deskmate-lan-core-tests
TEST_BINS := $(PROTOCOL_TEST_BIN) $(PROTOCOL_EXT_TEST_BIN) $(SESSION_HANDSHAKE_TEST_BIN) $(SESSION_LIFECYCLE_TEST_BIN) $(SESSION_EXT_TEST_BIN) $(SCHEDULING_TEST_BIN) $(LAN_TEST_BIN)

LIB_SOURCES := $(wildcard core/src/*.cpp)
TEST_SOURCES := $(wildcard core/tests/*.cpp)
LIB_OBJECTS := $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(LIB_SOURCES))
TEST_OBJECTS := $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(TEST_SOURCES))
DEPS := $(LIB_OBJECTS:.o=.d) $(TEST_OBJECTS:.o=.d)

.PHONY: all lib test clean

all: $(LIB) $(TEST_BINS)

lib: $(LIB)

$(LIB): $(LIB_OBJECTS)
	mkdir -p $(dir $@)
	$(AR) rcs $@ $^

$(PROTOCOL_TEST_BIN): $(BUILD_DIR)/core/tests/protocol_tests.o $(LIB)
	mkdir -p $(dir $@)
	$(CXX) $(LDFLAGS) $^ -o $@

$(PROTOCOL_EXT_TEST_BIN): $(BUILD_DIR)/core/tests/protocol_extensions_tests.o $(LIB)
	mkdir -p $(dir $@)
	$(CXX) $(LDFLAGS) $^ -o $@

$(SESSION_HANDSHAKE_TEST_BIN): $(BUILD_DIR)/core/tests/session_handshake_tests.o $(LIB)
	mkdir -p $(dir $@)
	$(CXX) $(LDFLAGS) $^ -o $@

$(SESSION_LIFECYCLE_TEST_BIN): $(BUILD_DIR)/core/tests/session_lifecycle_tests.o $(LIB)
	mkdir -p $(dir $@)
	$(CXX) $(LDFLAGS) $^ -o $@

$(SESSION_EXT_TEST_BIN): $(BUILD_DIR)/core/tests/session_extensions_tests.o $(LIB)
	mkdir -p $(dir $@)
	$(CXX) $(LDFLAGS) $^ -o $@

$(SCHEDULING_TEST_BIN): $(BUILD_DIR)/core/tests/scheduling_tests.o $(LIB)
	mkdir -p $(dir $@)
	$(CXX) $(LDFLAGS) $^ -o $@

$(LAN_TEST_BIN): $(BUILD_DIR)/core/tests/lan_core_tests.o $(LIB)
	mkdir -p $(dir $@)
	$(CXX) $(LDFLAGS) $^ -o $@

$(BUILD_DIR)/%.o: %.cpp
	mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

test: $(TEST_BINS)
	./$(PROTOCOL_TEST_BIN) testdata/golden
	./$(PROTOCOL_EXT_TEST_BIN)
	./$(SESSION_HANDSHAKE_TEST_BIN)
	./$(SESSION_LIFECYCLE_TEST_BIN)
	./$(SESSION_EXT_TEST_BIN)
	./$(SCHEDULING_TEST_BIN)
	./$(LAN_TEST_BIN)

clean:
	rm -rf $(BUILD_DIR)

-include $(DEPS)
