CXXFLAGS ?= -O2 -g
CLANG_FORMAT ?= clang-format
STOCKFISH ?= stockfish
PYTHON ?= python3
GO ?= go
GOFMT ?= gofmt
LISTEN ?= 127.0.0.1:8080
DATABASE ?= build/kci.sqlite
CONFIG ?=
DATASET_PGN ?=
DATASET_POSITIONS ?=
DATASET_OUT ?= build/dataset
DATASET_VERSION ?= kci-0.0.1-G
DATASET_DEPTH ?= 6
DATASET_SEED ?= 42
DATASET_SAMPLE_LIMIT ?= 0
DATASET_MAX_NEW_LABELS ?= 0
FIXTURE_POSITIONS ?= build/teacher-fixtures.jsonl
ENGINE_FLAGS := -pthread -std=c++20 -Wall -Wextra -Wpedantic -Iengine/include
SOURCES := analysis board evaluation fen game movegen rules search
OBJECTS := $(addprefix build/,$(addsuffix .o,$(SOURCES)))
PROGRAM_OBJECTS := build/analysis_cli.o build/main.o build/pgn.o build/pgn_san.o build/protocol.o build/uci.o
FORMAT_FILES := $(wildcard engine/include/kci/*.hpp engine/src/*.hpp engine/src/*.cpp engine/tests/*.cpp)

.PHONY: all help test test-engine test-pgn test-uci test-analysis backend run-backend test-backend bench-review test-reference bench-analysis dataset-fixtures dataset-generate dataset-validate test-dataset format-check clean

all: build/libkci.a build/kci

help:
	@printf '%s\n' 'make [all]          Build the engine library and executable' \
		'make test           Run all local engine and protocol tests' \
		'make test-engine    Run C++ rules and search tests, CLI checks and perft' \
		'make backend        Build the local Go review service' \
		'make run-backend    Run the service on LISTEN with DATABASE and optional CONFIG' \
		'make test-backend   Test import, review and recovery with local KCI' \
		'make bench-review   Exercise localhost review and measure queue and live latency' \
		'make test-pgn       Verify local PGN import and replay' \
		'make test-uci       Exercise a local UCI session' \
		'make test-analysis  Check the JSON analysis process and UCI parity' \
		'make bench-analysis Measure local depth-four analysis and emit CSV' \
		'make dataset-fixtures Generate a small reproducible FEN input set' \
		'make dataset-generate Label DATASET_PGN or DATASET_POSITIONS with STOCKFISH' \
		'make dataset-validate Verify DATASET_OUT against native legal replay' \
		'make test-dataset    Check real teacher labels, splits and checkpoint recovery' \
		'make test-reference Compare perft and legal moves with STOCKFISH=/path/to/stockfish' \
		'make format-check   Check .clang-format and Go formatting' \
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

test-pgn: build/kci
	$(PYTHON) -B engine/tests/pgn.py ./build/kci

backend: build/kci-backend

build/kci-backend: $(wildcard backend/*.go) go.mod go.sum | build
	$(GO) build -o $@ ./backend

run-backend: backend build/kci
	./build/kci-backend -listen "$(LISTEN)" -db "$(DATABASE)" $(if $(CONFIG),-config "$(CONFIG)")

test-backend: build/kci
	KCI_ENGINE="$(CURDIR)/build/kci" $(GO) test -count=1 ./backend

bench-review:
	@$(MAKE) --no-print-directory build/kci-backend build/kci >&2
	@$(PYTHON) -B backend/local_bench.py

test: test-engine test-uci test-analysis test-pgn test-backend

test-engine: build/kci-tests build/kci
	./build/kci-tests
	sh engine/tests/cli.sh ./build/kci
	sh engine/tests/perft.sh ./build/kci

dataset-fixtures: | build
	$(PYTHON) -B training/dataset.py fixtures --output "$(FIXTURE_POSITIONS)" --seed "$(DATASET_SEED)"

dataset-generate: build/kci
	$(PYTHON) -B training/dataset.py generate --stockfish "$(STOCKFISH)" \
		--version "$(DATASET_VERSION)" --output "$(DATASET_OUT)" --depth "$(DATASET_DEPTH)" --seed "$(DATASET_SEED)" \
		--sample-limit "$(DATASET_SAMPLE_LIMIT)" --max-new-labels "$(DATASET_MAX_NEW_LABELS)" \
		$(if $(DATASET_PGN),--pgn "$(DATASET_PGN)") $(if $(DATASET_POSITIONS),--positions "$(DATASET_POSITIONS)")

dataset-validate: build/kci
	$(PYTHON) -B training/dataset.py validate --dataset "$(DATASET_OUT)"

test-dataset: build/kci
	$(PYTHON) -B training/test_dataset.py "$(STOCKFISH)"

format-check:
	$(CLANG_FORMAT) --dry-run --Werror $(FORMAT_FILES)
	@unformatted="$$($(GOFMT) -l backend)" && { test -z "$$unformatted" || { printf '%s\n' "$$unformatted"; exit 1; }; }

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
		$(PROGRAM_OBJECTS:.o=.d) build/tests.d build/libkci.a build/kci build/kci-tests build/kci-backend

-include $(OBJECTS:.o=.d) $(PROGRAM_OBJECTS:.o=.d) build/tests.d
