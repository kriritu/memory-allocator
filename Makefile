CC       = gcc
CXX      = g++
CFLAGS   = -std=c11 -Wall -Wextra -Isrc
CXXFLAGS = -std=c++17 -Wall -Wextra -Isrc
OPT      = -g -O1
SAN      = -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined

# 0 explicit first-fit, 1 explicit best-fit, 2 segregated-fit, 3 implicit first-fit
POLICIES = 0 1 2 3
TRACES   = $(patsubst traces/%.rep.gz,build/%.rep,$(wildcard traces/*.rep.gz))

.PHONY: test asan-test valgrind-test bench demo clean
.SECONDARY:

test: $(POLICIES:%=build/stress_%) build/test_mm build/test_mmap
	@set -e; for p in $(POLICIES); do ./build/stress_$$p; done
	@./build/test_mm > /dev/null && ./build/test_mmap > /dev/null && echo "basic and mmap tests ran"

asan-test: $(POLICIES:%=build/stress_asan_%)
	@set -e; for p in $(POLICIES); do ./build/stress_asan_$$p; done

valgrind-test: $(POLICIES:%=build/stress_%)
	@set -e; for p in $(POLICIES); do \
	  valgrind -q --error-exitcode=1 --leak-check=full ./build/stress_$$p; done

bench: $(POLICIES:%=build/replay_%) $(TRACES)
	python3 bench/run.py

# Walk-through of block splitting, coalescing and realloc
demo: build/test_mm build/test_frag
	./build/test_mm
	./build/test_frag

build:
	mkdir -p build

build/mm_%.o: src/mm.c src/mm.h | build
	$(CC) $(CFLAGS) $(OPT) -DPLACEMENT_POLICY=$* -c $< -o $@
build/mm_asan_%.o: src/mm.c src/mm.h | build
	$(CC) $(CFLAGS) $(SAN) -DPLACEMENT_POLICY=$* -c $< -o $@
build/mm_bench_%.o: src/mm.c src/mm.h | build
	$(CC) $(CFLAGS) -O2 -DPLACEMENT_POLICY=$* -c $< -o $@

build/stress_asan_%: tests/test_stress.cpp build/mm_asan_%.o
	$(CXX) $(CXXFLAGS) $(SAN) $^ -o $@
build/stress_%: tests/test_stress.cpp build/mm_%.o
	$(CXX) $(CXXFLAGS) $(OPT) $^ -o $@
build/replay_%: bench/replay.cpp build/mm_bench_%.o
	$(CXX) $(CXXFLAGS) -O2 $^ -o $@

build/test_mm: tests/test_mm.c build/mm_0.o
	$(CC) $(CFLAGS) $(OPT) $^ -o $@
build/test_mmap: tests/test_mmap.c build/mm_0.o
	$(CC) $(CFLAGS) $(OPT) $^ -o $@
build/test_frag: tests/test_fragmentation.c build/mm_0.o
	$(CC) $(CFLAGS) $(OPT) $^ -o $@

build/trace_record.so: tools/trace_record.c | build
	$(CC) -std=c11 -Wall -Wextra -O2 -shared -fPIC $< -o $@
build/%.rep: traces/%.rep.gz | build
	gunzip -c $< > $@

clean:
	rm -rf build
