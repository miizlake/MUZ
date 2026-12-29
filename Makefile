CXX ?= g++
CC ?= gcc
CXXFLAGS := -std=c++20 -O2 -fPIC -Wall -Wextra -Wpedantic -Iinclude
CFLAGS := -std=c11 -O2 -fPIC -Wall -Wextra -Wpedantic -Iinclude
UNAME_S := $(shell uname -s 2>/dev/null || echo Unknown)
ifeq ($(UNAME_S),Darwin)
  LDFLAGS := -ldl -pthread
  BIN_LDFLAGS := $(LDFLAGS)
  SHARED_EXT := dylib
  SHARED_LDFLAGS := -dynamiclib -install_name @rpath/libmuz.1.dylib
  RPATH_FLAG := -Wl,-rpath,@loader_path/../..
  PLUGIN_LDFLAGS := -dynamiclib -L$(BUILD_DIR) -Wl,-rpath,@loader_path/../.. -lmuz
else
  LDFLAGS := -ldl -pthread
  BIN_LDFLAGS := -rdynamic $(LDFLAGS)
  SHARED_EXT := so
  SHARED_LDFLAGS := -shared -Wl,-soname,libmuz.so.1
  RPATH_FLAG := -Wl,-rpath,'$$ORIGIN/../..'
  PLUGIN_LDFLAGS := -shared
endif
DEPFLAGS := -MMD -MP
BUILD_DIR := build
OBJ_DIR := $(BUILD_DIR)/obj

CORE_SRCS := \
	src/muz/common.cpp \
	src/muz/token.cpp \
	src/muz/lexer.cpp \
	src/muz/ast.cpp \
	src/muz/parser.cpp \
	src/muz/types.cpp \
	src/muz/semantic.cpp \
	src/muz/utf8.cpp \
	src/muz/value.cpp \
	src/muz/json.cpp \
	src/muz/bytecode.cpp \
	src/muz/compiler.cpp \
	src/muz/stdlib.cpp \
	src/muz/stdlib_ext.cpp \
	src/muz/module.cpp \
	src/muz/vm.cpp \
	src/muz/engine.cpp \
	src/muz/semver.cpp \
	src/muz/pkg.cpp \
	src/muz/debugger.cpp \
	src/muz/repl.cpp \
	src/muz/devtools.cpp \
	src/muz/lsp.cpp \
	src/muz/env_manager.cpp \
	src/muz/selfhost_verify.cpp \
	src/muz/platform.cpp \
	src/muz/compat.cpp \
	src/muz/ffi.cpp \
	src/muz/deploy.cpp \
	src/muz/wasm_backend.cpp \
	src/muz/muz_c_api.cpp

TEST_SRCS := \
	tests/test_main.cpp \
	tests/test_lexer.cpp \
	tests/test_parser.cpp \
	tests/test_semantic.cpp \
	tests/test_vm.cpp \
	tests/test_stdlib.cpp \
	tests/test_stdlib_ext.cpp \
	tests/test_modules.cpp \
	tests/test_diagnostics.cpp \
	tests/test_types.cpp \
	tests/test_phase6.cpp \
	tests/test_phase7.cpp \
	tests/test_phase8.cpp \
	tests/test_phase9.cpp \
	tests/test_phase92.cpp

CORE_OBJS := $(patsubst %.cpp,$(OBJ_DIR)/%.o,$(CORE_SRCS))
MAIN_OBJ := $(OBJ_DIR)/src/muz/main.o
TEST_OBJS := $(patsubst %.cpp,$(OBJ_DIR)/%.o,$(TEST_SRCS))
DEPS := $(CORE_OBJS:.o=.d) $(MAIN_OBJ:.o=.d) $(TEST_OBJS:.o=.d)

MUZ_BIN := $(BUILD_DIR)/muz
TEST_BIN := $(BUILD_DIR)/muz_tests
CORE_LIB := $(BUILD_DIR)/libmuz_core.a
SHARED_LIB := $(BUILD_DIR)/libmuz.$(SHARED_EXT)
EX_DIR := $(BUILD_DIR)/examples/phase9
EX_EMBED_C := $(EX_DIR)/embed_c
EX_EMBED_CPP := $(EX_DIR)/embed_cpp
EX_FFI_PLUGIN := $(EX_DIR)/ffi_plugin.$(SHARED_EXT)

.PHONY: all native native-examples test clean asan ubsan sanitize

all: $(MUZ_BIN) $(CORE_LIB)

native: $(CORE_LIB) $(SHARED_LIB)

$(CORE_LIB): $(CORE_OBJS)
	@mkdir -p $(dir $@)
	ar rcs $@ $^

$(SHARED_LIB): $(CORE_OBJS)
	@mkdir -p $(dir $@)
	$(CXX) $(SHARED_LDFLAGS) -DMUZ_BUILDING_SHARED $(CXXFLAGS) -o $@ $^ $(LDFLAGS)
	ln -sf libmuz.$(SHARED_EXT) $(BUILD_DIR)/libmuz.$(SHARED_EXT).1

$(MUZ_BIN): $(CORE_OBJS) $(MAIN_OBJ)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(BIN_LDFLAGS)

$(TEST_BIN): $(CORE_OBJS) $(TEST_OBJS)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(BIN_LDFLAGS)

$(OBJ_DIR)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(DEPFLAGS) -c -o $@ $<

native-examples: $(SHARED_LIB) $(EX_EMBED_C) $(EX_EMBED_CPP) $(EX_FFI_PLUGIN)

$(EX_EMBED_C): examples/phase9/embed_c.c $(SHARED_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -o $@ $< -L$(BUILD_DIR) $(RPATH_FLAG) -lmuz

$(EX_EMBED_CPP): examples/phase9/embed_cpp.cpp $(SHARED_LIB)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -o $@ $< -L$(BUILD_DIR) $(RPATH_FLAG) -lmuz

$(EX_FFI_PLUGIN): examples/phase9/ffi_plugin.c $(SHARED_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -o $@ $< $(PLUGIN_LDFLAGS)

test: $(TEST_BIN) $(MUZ_BIN) $(CORE_LIB) $(SHARED_LIB) $(EX_FFI_PLUGIN)
	./$(TEST_BIN)

# Incremental parallel sanitizer builds (separate directories preserve fast rebuilds)
ASAN_DIR := $(BUILD_DIR)/asan
ASAN_OBJ_DIR := $(ASAN_DIR)/obj
ASAN_FLAGS := -std=c++20 -O1 -g -fPIC -fsanitize=address -fno-omit-frame-pointer -Wall -Wextra -Wpedantic -Iinclude
ASAN_CORE_OBJS := $(patsubst %.cpp,$(ASAN_OBJ_DIR)/%.o,$(CORE_SRCS))
ASAN_TEST_OBJS := $(patsubst %.cpp,$(ASAN_OBJ_DIR)/%.o,$(TEST_SRCS))
ASAN_DEPS := $(ASAN_CORE_OBJS:.o=.d) $(ASAN_TEST_OBJS:.o=.d)
ASAN_BIN := $(ASAN_DIR)/muz_tests

$(ASAN_OBJ_DIR)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(ASAN_FLAGS) $(DEPFLAGS) -c -o $@ $<

$(ASAN_BIN): $(ASAN_CORE_OBJS) $(ASAN_TEST_OBJS)
	@mkdir -p $(dir $@)
	$(CXX) $(ASAN_FLAGS) -o $@ $^ $(BIN_LDFLAGS)

asan: $(ASAN_BIN) $(CORE_LIB) $(SHARED_LIB) $(EX_FFI_PLUGIN)
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=1:print_stacktrace=1 ./$(ASAN_BIN)

UBSAN_DIR := $(BUILD_DIR)/ubsan
UBSAN_OBJ_DIR := $(UBSAN_DIR)/obj
UBSAN_FLAGS := -std=c++20 -O1 -g -fPIC -fsanitize=undefined -fno-omit-frame-pointer -Wall -Wextra -Wpedantic -Iinclude
UBSAN_CORE_OBJS := $(patsubst %.cpp,$(UBSAN_OBJ_DIR)/%.o,$(CORE_SRCS))
UBSAN_TEST_OBJS := $(patsubst %.cpp,$(UBSAN_OBJ_DIR)/%.o,$(TEST_SRCS))
UBSAN_DEPS := $(UBSAN_CORE_OBJS:.o=.d) $(UBSAN_TEST_OBJS:.o=.d)
UBSAN_BIN := $(UBSAN_DIR)/muz_tests

$(UBSAN_OBJ_DIR)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(UBSAN_FLAGS) $(DEPFLAGS) -c -o $@ $<

$(UBSAN_BIN): $(UBSAN_CORE_OBJS) $(UBSAN_TEST_OBJS)
	@mkdir -p $(dir $@)
	$(CXX) $(UBSAN_FLAGS) -o $@ $^ $(BIN_LDFLAGS)

ubsan: $(UBSAN_BIN) $(CORE_LIB) $(SHARED_LIB) $(EX_FFI_PLUGIN)
	UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 ./$(UBSAN_BIN)

sanitize: asan ubsan

clean:
	rm -rf $(BUILD_DIR)

-include $(DEPS) $(ASAN_DEPS) $(UBSAN_DEPS)
