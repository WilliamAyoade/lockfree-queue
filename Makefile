CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -O2 -pthread
TSAN_CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -g -O1 -pthread -fsanitize=thread
ASAN_CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -g -O1 -pthread -fsanitize=address

SRC_DIR = src
TEST_DIR = test
BENCH_DIR = bench
BUILD_DIR = build

QUEUE_SRCS = $(SRC_DIR)/mutex_queue.c $(SRC_DIR)/lockfree_queue.c

.PHONY: all clean test bench tsan asan plot results lincheck checker-test mutants verify

all: test bench

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/stress_test: $(TEST_DIR)/stress_test.c $(QUEUE_SRCS) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR) $^ -o $@

$(BUILD_DIR)/benchmark: $(BENCH_DIR)/benchmark.c $(QUEUE_SRCS) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR) $^ -o $@ -lm

test: $(BUILD_DIR)/stress_test
	./$(BUILD_DIR)/stress_test

bench: $(BUILD_DIR)/benchmark
	mkdir -p results
	./$(BUILD_DIR)/benchmark results/benchmark_results.csv

plot: bench
	MPLCONFIGDIR=results/.matplotlib python3 $(BENCH_DIR)/plot_results.py results/benchmark_results.csv

results: plot

$(BUILD_DIR)/stress_test_tsan: $(TEST_DIR)/stress_test.c $(QUEUE_SRCS) | $(BUILD_DIR)
	$(CC) $(TSAN_CFLAGS) -I$(SRC_DIR) $^ -o $@

tsan: $(BUILD_DIR)/stress_test_tsan
	./$(BUILD_DIR)/stress_test_tsan

$(BUILD_DIR)/stress_test_asan: $(TEST_DIR)/stress_test.c $(QUEUE_SRCS) | $(BUILD_DIR)
	$(CC) $(ASAN_CFLAGS) -I$(SRC_DIR) $^ -o $@

asan: $(BUILD_DIR)/stress_test_asan
	./$(BUILD_DIR)/stress_test_asan

VERIFY_SRCS = verify/lincheck.c

$(BUILD_DIR)/test_checker: verify/test_checker.c $(VERIFY_SRCS) verify/lincheck.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -Iverify verify/test_checker.c $(VERIFY_SRCS) -o $@

$(BUILD_DIR)/lin_stress: verify/lin_stress.c $(VERIFY_SRCS) $(QUEUE_SRCS) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -I$(SRC_DIR) -Iverify verify/lin_stress.c $(VERIFY_SRCS) $(QUEUE_SRCS) -o $@

# checker vs exhaustive search on 60k random small histories
checker-test: $(BUILD_DIR)/test_checker
	./$(BUILD_DIR)/test_checker 60000

# record real runs of the queue and check them for linearizability
lincheck: $(BUILD_DIR)/lin_stress
	./$(BUILD_DIR)/lin_stress split 8 8 250000 lockfree 1
	./$(BUILD_DIR)/lin_stress split 8 4 250000 lockfree 2
	./$(BUILD_DIR)/lin_stress mixed 16 0 125000 lockfree 3
	./$(BUILD_DIR)/lin_stress mixed 8 0 250000 lockfree 4

# seeded bugs x oracles; RUNS per cell (default 20)
RUNS ?= 20
mutants:
	python3 verify/mutation_matrix.py $(RUNS)

verify: checker-test lincheck

clean:
	rm -rf $(BUILD_DIR) results/benchmark_results.csv results/throughput_vs_threads.png results/latency_vs_threads.png
