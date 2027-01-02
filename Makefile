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
MODEL_CORPUS ?= build/model-corpus
MODEL_DATA_ENGINE ?= ./build/kci
MODEL_GAMES ?= 256
MODEL_PLIES ?= 64
MODEL_LABELS ?= 4096
MODEL_DEPTH ?= 10
MODEL_LABEL_WORKERS ?= 4
MODEL_VENV ?= build/model-venv
MODEL_PYTHON ?= $(MODEL_VENV)/bin/python
MODEL_DATASET ?= $(MODEL_CORPUS)/dataset
MODEL_RUN ?= build/model-run
MODEL_EXPORT ?= $(MODEL_RUN)/export
MODEL_FILE ?= $(MODEL_EXPORT)/model.kci
MODEL_ALTERNATE ?=
BACKEND_MODEL ?=
BACKEND_VALUE_ONLY ?= 0
MODEL_EPOCHS ?= 12
MODEL_BATCH ?= 64
MODEL_STOP_AFTER ?= 0
HYBRID_OUT ?= evidence/0.0.1/I
MATCH_JOBS ?= 2
TRAIN_MODELS ?= models
TRAIN_PYTHON ?= auto
TRAIN_STOCKFISH ?= $(if $(and $(filter stockfish,$(STOCKFISH)),$(wildcard stockfishtmp/stockfishbin)),./stockfishtmp/stockfishbin,$(STOCKFISH))
TRAIN_EPOCHS ?= 1
TRAIN_DEVICE ?= auto
TRAIN_GAMES ?= 512
TRAIN_ENDGAMES ?= 768
TRAIN_LABELS ?= 16384
TRAIN_DEPTH ?= 14
TRAIN_BATCH ?= 0
TRAIN_BENCHMARK_MS ?= 30
TRAIN_BENCHMARK_PLIES ?= 160
TRAIN_BENCHMARK_PAIRS ?= 2
TRAIN_PGN ?=
ENGINE_FLAGS := -pthread -std=c++20 -Wall -Wextra -Wpedantic -Iengine/include
SOURCES := analysis board evaluation fen game movegen neural rules search
OBJECTS := $(addprefix build/,$(addsuffix .o,$(SOURCES)))
PROGRAM_OBJECTS := build/analysis_cli.o build/main.o build/pgn.o build/pgn_san.o build/protocol.o build/uci.o
FORMAT_FILES := $(wildcard engine/include/kci/*.hpp engine/src/*.hpp engine/src/*.cpp engine/tests/*.cpp)

.PHONY: all help test test-engine test-pgn test-uci test-analysis backend run-backend test-backend bench-review test-reference bench-analysis dataset-fixtures dataset-generate dataset-validate test-dataset train train-env model-corpus model-train model-export test-model bench-hybrid bench-hybrid-match bench-hybrid-review test-hybrid-backend format-check clean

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
		'make train          Resume training, publish latest.kci and play Stockfish benchmarks' \
		'make train-env      Install the pinned CPU training packages into MODEL_VENV' \
		'make model-train    Train or resume the value and policy heads' \
		'make model-export   Publish native weights and held-out metrics' \
		'make test-model     Verify trained native inference and UCI modes' \
		'make bench-hybrid   Compare held-out decisions and native inference timings' \
		'make bench-hybrid-match Run the equal-time colour-paired games' \
		'make bench-hybrid-review Measure the three review modes on localhost' \
		'make test-hybrid-backend Verify model and mode isolation in the Go cache' \
		'make model-corpus   Generate and label a bounded local training corpus' \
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
	./build/kci-backend -listen "$(LISTEN)" -db "$(DATABASE)" $(if $(CONFIG),-config "$(CONFIG)") $(if $(BACKEND_MODEL),-model "$(BACKEND_MODEL)") $(if $(filter 1,$(BACKEND_VALUE_ONLY)),-value-only)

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

build/kci-corpus: build/corpus.o build/pgn_san.o build/libkci.a
	$(CXX) -pthread $(CXXFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

model-corpus: build/kci-corpus build/kci
	mkdir -p "$(MODEL_CORPUS)"
	./build/kci-corpus "$(DATASET_SEED)" "$(MODEL_GAMES)" "$(MODEL_PLIES)" > "$(MODEL_CORPUS)/games.pgn"
	$(PYTHON) -B training/dataset.py fixtures --output "$(MODEL_CORPUS)/endgames.jsonl" --seed "$(DATASET_SEED)" --count 512
	$(PYTHON) -B training/dataset.py generate --engine "$(MODEL_DATA_ENGINE)" --stockfish "$(STOCKFISH)" \
		--pgn "$(MODEL_CORPUS)/games.pgn" --positions "$(MODEL_CORPUS)/endgames.jsonl" \
		--output "$(MODEL_CORPUS)/dataset" --version kci-0.0.1-H --depth "$(MODEL_DEPTH)" \
		--seed "$(DATASET_SEED)" --sample-limit "$(MODEL_LABELS)" --workers "$(MODEL_LABEL_WORKERS)" --phase-balance \
		--max-new-labels "$(DATASET_MAX_NEW_LABELS)"

train: build/kci build/kci-corpus
	$(PYTHON) -B training/train.py --python "$(TRAIN_PYTHON)" --models "$(TRAIN_MODELS)" \
		--stockfish "$(TRAIN_STOCKFISH)" --epochs "$(TRAIN_EPOCHS)" --device "$(TRAIN_DEVICE)" \
		--seed "$(DATASET_SEED)" --games "$(TRAIN_GAMES)" --endgames "$(TRAIN_ENDGAMES)" \
		--labels "$(TRAIN_LABELS)" --depth "$(TRAIN_DEPTH)" --batch "$(TRAIN_BATCH)" \
		--benchmark-ms "$(TRAIN_BENCHMARK_MS)" --benchmark-plies "$(TRAIN_BENCHMARK_PLIES)" \
		--benchmark-pairs "$(TRAIN_BENCHMARK_PAIRS)" $(if $(TRAIN_PGN),--pgn "$(TRAIN_PGN)")

train-env:
	$(PYTHON) -m venv "$(MODEL_VENV)"
	"$(MODEL_PYTHON)" -m pip install --index-url https://download.pytorch.org/whl/cpu -r training/requirements-model.txt

model-train:
	"$(MODEL_PYTHON)" -B training/model.py train --dataset "$(MODEL_DATASET)" --run "$(MODEL_RUN)" \
		--seed "$(DATASET_SEED)" --epochs "$(MODEL_EPOCHS)" --batch "$(MODEL_BATCH)" --stop-after "$(MODEL_STOP_AFTER)"

model-export:
	"$(MODEL_PYTHON)" -B training/model.py export --dataset "$(MODEL_DATASET)" --run "$(MODEL_RUN)" --output "$(MODEL_EXPORT)"

test-model: build/kci
	"$(MODEL_PYTHON)" -B training/test_model.py ./build/kci "$(MODEL_FILE)" "$(MODEL_RUN)/checkpoint.pt"

build/kci-hybrid-bench: build/hybrid_bench.o build/protocol.o build/pgn_san.o build/libkci.a
	$(CXX) -pthread $(CXXFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

bench-hybrid: build/kci build/kci-hybrid-bench
	$(PYTHON) -B training/bench_hybrid.py positions --dataset "$(MODEL_DATASET)" \
		--model "$(MODEL_FILE)" --stockfish "$(STOCKFISH)" --output "$(HYBRID_OUT)"

bench-hybrid-match: build/kci build/kci-hybrid-bench
	$(PYTHON) -B training/bench_hybrid.py match --dataset "$(MODEL_DATASET)" \
		--model "$(MODEL_FILE)" --output "$(HYBRID_OUT)" --jobs "$(MATCH_JOBS)"

bench-hybrid-review:
	@$(MAKE) --no-print-directory build/kci-backend build/kci >&2
	@$(PYTHON) -B backend/local_bench.py --hybrid "$(MODEL_FILE)"

test-hybrid-backend: build/kci
	KCI_ENGINE="$(CURDIR)/build/kci" KCI_MODEL="$(abspath $(MODEL_FILE))" \
		KCI_ALTERNATE_MODEL="$(if $(MODEL_ALTERNATE),$(abspath $(MODEL_ALTERNATE)))" \
		$(GO) test -race -count=1 -v ./backend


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
		$(PROGRAM_OBJECTS:.o=.d) build/tests.d build/libkci.a build/kci build/kci-tests build/kci-backend build/corpus.o build/corpus.d build/kci-corpus build/hybrid_bench.o build/hybrid_bench.d build/kci-hybrid-bench

-include $(OBJECTS:.o=.d) $(PROGRAM_OBJECTS:.o=.d) build/tests.d build/corpus.d build/hybrid_bench.d
