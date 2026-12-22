# INFINITY compiler build (v0.2 systems-foundation milestone).
# Toolchain: g++ 14.2, GNU Make. C++23 per the locked implementation-language
# decision (INFINITY Design Document v0.4 §1.2) under IC23-PX §0.
#
# Modes:
#   make                development build (strict diagnostics, -Werror)
#   make SAN=1           validation build with ASan+UBSan (IC23-PX §12.3)
#   make test            unit tests + golden/integration + lexer fuzz
#   make clean
#
# Build-record note (IC23-PX §9.9): release builds require a recorded
# manifest; this development Makefile is not a release configuration.

CXX ?= g++
rwildcard = $(wildcard $1$2) $(foreach d,$(wildcard $1*/),$(call rwildcard,$d,$2))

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

.PHONY: all test clean

all: $(BIN)/infc $(BIN)/unit_tests

$(BIN)/infc: $(COMPILER_SRC) $(call rwildcard,compiler/,*.hpp)
	@mkdir -p $(BIN)
	$(CXX) $(CXXFLAGS) $(COMPILER_SRC) -o $@ $(LDFLAGS)

$(BIN)/unit_tests: $(COMPILER_SRC) $(UNIT_SRC)
	@mkdir -p $(BIN)
	$(CXX) $(CXXFLAGS) $(UNIT_SRC) -o $@ $(LDFLAGS)

test: all
	$(BIN)/unit_tests
	python3 tests/run_tests.py ./$(BIN)/infc
	python3 tests/fuzz_lexer.py ./$(BIN)/infc

clean:
	rm -rf $(BIN)
