# INFINITY compiler build (v0.4 native-backend milestone).
# Toolchain: g++ 14.2, GNU Make. C++23 per the locked implementation-language
# decision (INFINITY Design Document v0.5 §1.2) under IC23-PX §0.
#
# Modes:
#   make                development build (strict diagnostics, -Werror)
#   make SAN=1           validation build with ASan+UBSan (IC23-PX §12.3)
#   make test            unit tests + golden/integration + lexer fuzz
#                        (header check first, then build, then unit tests)
#   make native          v0.4 native-path gate: runtime shim object + infc +
#                        tests/run_native.py (requires a platform cc to build
#                        bin/runtime.o and a platform linker for infc --build
#                        via the documented linker driver)
#   make verify-headers  standalone compile of every compiler/ header
#   make clean
#
# Build-record note (IC23-PX §9.9): release builds require a recorded
# manifest; this development Makefile is not a release configuration.

CXX ?= g++
# Platform C compiler for the runtime shim object (cc; overridable).
CC ?= cc
rwildcard = $(wildcard $1$2) $(foreach d,$(wildcard $1*/),$(call rwildcard,$d,$2))

# Sources are auto-discovered by rwildcard: the v0.4 native-backend
# components (compiler/passes/*, compiler/codegen/*) are picked up
# automatically once they exist; no source list is maintained by hand.
COMPILER_SRC := $(call rwildcard,compiler/,*.cpp)
# The unit-test binary links the compiler sources except the driver's own
# entry point; tests/unit/test_main.cpp provides main().
UNIT_SRC     := $(call rwildcard,tests/unit/,*.cpp) \
                $(filter-out compiler/driver/main.cpp,$(COMPILER_SRC))

WARNINGS := -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror
BASE     := -std=c++23 -g
# Note: sanitizer flags are set in the ifeq block below. Do not inline them
# into $(if ...) arguments: GNU make splits $(if) arguments on every comma,
# which corrupts the flag list.
ifeq ($(SAN),1)
  OPT     := -O1 -fsanitize=address,undefined -fno-omit-frame-pointer
  LDFLAGS := -fsanitize=address,undefined
else
  OPT     := -O2
  LDFLAGS :=
endif
CXXFLAGS := $(BASE) $(OPT) $(WARNINGS) -I.

BIN := bin

.PHONY: all test verify-headers clean native

all: $(BIN)/infc $(BIN)/unit_tests

$(BIN)/infc: $(COMPILER_SRC) $(call rwildcard,compiler/,*.hpp)
	@mkdir -p $(BIN)
	$(CXX) $(CXXFLAGS) $(COMPILER_SRC) -o $@ $(LDFLAGS)

# Header prerequisites for unit_tests: without them a header-only edit
# leaves a stale test binary while infc rebuilds (build correctness).
$(BIN)/unit_tests: $(COMPILER_SRC) $(UNIT_SRC) \
                $(call rwildcard,compiler/,*.hpp) \
                $(call rwildcard,tests/unit/,*.hpp)
	@mkdir -p $(BIN)
	$(CXX) $(CXXFLAGS) $(UNIT_SRC) -o $@ $(LDFLAGS)

# Runtime shim object (v0.4 runtime boundary, docs/decisions.md; Design
# §38.8 platform startup contract): the language builtin interface
# (Malloc/Realloc/Free — §6.2 LOCKED builtins) resolves as external
# C-ABI symbols from this object; program-declared platform libc symbols
# (puts) resolve against the platform link. Compiled with the platform cc
# as C99 under the strict warning set (the rule documented in
# runtime/README.md); consumed by infc --build through the documented
# linker driver (bin/runtime.o is the --runtime-obj default).
$(BIN)/runtime.o: runtime/infinity_runtime.c
	@mkdir -p $(BIN)
	$(CC) -std=c99 -Wall -Wextra -Werror -c runtime/infinity_runtime.c -o $(BIN)/runtime.o

# Header self-containment check (v0.3 wave requirement; IC23-PX §15.3
# "headers and modules MUST minimize unnecessary dependencies"): every
# compiler/ header must compile standalone under the strict warning set —
# a header that only compiles inside a translation unit that happens to
# include its dependencies first is a latent build defect. Runs FIRST in
# `make test`, before the build and the unit tests (fail-closed, IC23-PX
# §16.4), and is independently runnable.
verify-headers:
	python3 tests/check_headers.py

# parallel make: order-only prerequisite keeps verify-headers strictly
# first even under `make -j` (the recorded fail-closed ordering).
test: | verify-headers
test: all
	$(BIN)/unit_tests
	python3 tests/run_tests.py ./$(BIN)/infc
	python3 tests/fuzz_lexer.py ./$(BIN)/infc

# v0.4 native-path gate (Design §45 Phase H): build the runtime shim object
# and the compiler, then run the native-path harness (tests/run_native.py is
# a v0.4 deliverable of this wave). Requires a platform cc (runtime shim)
# and a platform linker (infc --build invokes it through the linker driver).
# The `test` regression gate above is unchanged and needs neither.
native: $(BIN)/runtime.o $(BIN)/infc
	python3 tests/run_native.py ./$(BIN)/infc

clean:
	rm -rf $(BIN)
