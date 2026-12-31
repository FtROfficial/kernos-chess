CXXFLAGS ?= -O2 -g
CLANG_FORMAT ?= clang-format
STOCKFISH ?= stockfish
PYTHON ?= python3
ENGINE_FLAGS := -pthread -std=c++20 -Wall -Wextra -Wpedantic -Iengine/include
SOURCES := analysis board evaluation fen game movegen rules search
OBJECTS := $(addprefix build/,$(addsuffix .o,$(SOURCES)))
PROGRAM_OBJECTS := build/analysis_cli.o build/main.o build/protocol.o build/uci.o
FORMAT_FILES := $(wildcard engine/include/kci/*.hpp engine/src/*.hpp engine/src/*.cpp engine/tests/*.cpp)

.PHONY: all help test test-engine test-uci test-analysis test-reference bench-analysis format-check clean

all: build/libkci.a build/kci

help:
	@printf '%s\n' 'make [all]          Build the engine library and executable' \
		'make test           Run all local engine and protocol tests' \
		'make test-engine    Run C++ rules and search tests, CLI checks and perft' \
		'make test-uci       Exercise a local UCI session' \
		'make test-analysis  Check the JSON analysis process and UCI parity' \
		'make bench-analysis Measure local depth-four analysis and emit CSV' \
		'make test-reference Compare perft and legal moves with STOCKFISH=/path/to/stockfish' \
		'make format-check   Check C++ formatting against .clang-format' \
		'make clean          Remove generated engine build files'

test-reference: build/kci
	sh engine/tests/reference.sh "$(STOCKFISH)"
	sh engine/tests/perft.sh ./build/kci "$(STOCKFISH)"

test-uci: build/kci
	$(PYTHON) engine/tests/uci.py ./build/kci

test-analysis: build/kci
	$(PYTHON) -B engine/tests/analysis.py ./build/kci

bench-analysis:
	@$(MAKE) --no-print-directory build/kci >&2
	@$(PYTHON) -B engine/tests/analysis.py ./build/kci --benchmark

test: test-engine test-uci test-analysis

test-engine: build/kci-tests build/kci
	./build/kci-tests
	sh engine/tests/cli.sh ./build/kci
	sh engine/tests/perft.sh ./build/kci

format-check:
	$(CLANG_FORMAT) --dry-run --Werror $(FORMAT_FILES)

build/libkci.a: $(OBJECTS)
	$(AR) rcs $@ $^

build/kci: $(PROGRAM_OBJECTS) build/libkci.a
	$(CXX) -pthread $(CXXFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

build/kci-tests: build/tests.o build/libkci.a
	$(CXX) -pthread $(CXXFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

build/tests.o: engine/tests/tests.cpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(ENGINE_FLAGS) -MMD -MP -c $< -o $@

build/%.o: engine/src/%.cpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(ENGINE_FLAGS) -MMD -MP -c $< -o $@

build:
	mkdir -p $@

clean:
	rm -f $(OBJECTS) $(PROGRAM_OBJECTS) build/tests.o $(OBJECTS:.o=.d) \
		$(PROGRAM_OBJECTS:.o=.d) build/tests.d build/libkci.a build/kci build/kci-tests

-include $(OBJECTS:.o=.d) $(PROGRAM_OBJECTS:.o=.d) build/tests.d
