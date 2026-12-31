CXXFLAGS ?= -O2 -g
CLANG_FORMAT ?= clang-format
ENGINE_FLAGS := -std=c++20 -Wall -Wextra -Wpedantic -Iengine/include
SOURCES := board fen movegen rules
OBJECTS := $(addprefix build/,$(addsuffix .o,$(SOURCES)))
FORMAT_FILES := $(wildcard engine/include/kci/*.hpp engine/src/*.hpp engine/src/*.cpp engine/tests/*.cpp)

.PHONY: all test format-check clean

all: build/libkci.a build/kci

test: build/kci-tests build/kci
	./build/kci-tests
	sh engine/tests/cli.sh ./build/kci

format-check:
	$(CLANG_FORMAT) --dry-run --Werror $(FORMAT_FILES)

build/libkci.a: $(OBJECTS)
	$(AR) rcs $@ $^

build/kci: build/main.o build/libkci.a
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

build/kci-tests: build/tests.o build/libkci.a
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

build/tests.o: engine/tests/tests.cpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(ENGINE_FLAGS) -MMD -MP -c $< -o $@

build/%.o: engine/src/%.cpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(ENGINE_FLAGS) -MMD -MP -c $< -o $@

build:
	mkdir -p $@

clean:
	rm -f $(OBJECTS) build/main.o build/tests.o $(OBJECTS:.o=.d) \
		build/main.d build/tests.d build/libkci.a build/kci build/kci-tests

-include $(OBJECTS:.o=.d) build/main.d build/tests.d
