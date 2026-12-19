# Run these from the top folder of the project:
#
#   make         build all the tests
#   make test    build the tests and run them
#   make run     build and start the program
#   make asan    build the tests with the memory checker on and run them
#   make build   compile every program, run nothing
#   make ui      build and open the browser interface
#   make clean   delete everything that was built
#
# Every line below is just the command you would type yourself.
# If any command fails, make stops there.

CXX   = g++
FLAGS = -std=c++11 -Wall -Wextra -g -Isrc/structures
# Benchmark only: optimize the measured cache operations; keep test builds debuggable.
BENCH_FLAGS = $(FLAGS) -O2
ASAN  = -fsanitize=address,undefined

# Sources that more than one test needs.
STORE   = src/storage/backing_store.cpp
LRU     = src/cache/lru_cache.cpp
MANAGER = src/cache/cache_manager.cpp

# test_avl_tree is not built here: it includes avl_tree.hpp, which was never
# added to the repo. Delete the test or add the header, then list it below.

all:
	mkdir -p bin
	$(CXX) $(FLAGS) -o bin/test_hash_table tests/test_hash_table.cpp
	$(CXX) $(FLAGS) -o bin/test_hash_table_stress tests/test_hash_table_stress.cpp
	$(CXX) $(FLAGS) -o bin/test_cli tests/test_cli.cpp src/app/cli.cpp
	$(CXX) $(FLAGS) -o bin/test_doubly_linked_list tests/test_doubly_linked_list.cpp
	$(CXX) $(FLAGS) -o bin/test_min_heap tests/test_min_heap.cpp
	$(CXX) $(FLAGS) -o bin/test_lru_cache tests/test_lru_cache.cpp $(LRU)
	$(CXX) $(FLAGS) -o bin/test_lru_audit tests/test_lru_audit.cpp $(LRU)
	$(CXX) $(FLAGS) -o bin/test_expiry_audit tests/test_expiry_audit.cpp $(LRU) $(MANAGER) $(STORE)
	$(CXX) $(FLAGS) -o bin/test_lfu_cache tests/test_lfu_cache.cpp
	$(CXX) $(FLAGS) -o bin/test_backing_store tests/test_backing_store.cpp $(STORE)
	$(CXX) $(FLAGS) -o bin/test_policy_parity tests/test_policy_parity.cpp $(LRU) $(MANAGER) $(STORE)
	$(CXX) $(FLAGS) -o bin/test_integration tests/test_integration.cpp $(LRU) $(MANAGER) $(STORE)

test: all
	./bin/test_hash_table
	./bin/test_hash_table_stress
	./bin/test_cli
	./bin/test_doubly_linked_list
	./bin/test_min_heap
	./bin/test_lru_cache
	./bin/test_lru_audit
	./bin/test_expiry_audit
	./bin/test_lfu_cache
	./bin/test_backing_store
	./bin/test_policy_parity
	./bin/test_integration

benchmark:
	mkdir -p bin data/results
	$(CXX) $(BENCH_FLAGS) -o bin/benchmark benchmarks/benchmark.cpp $(LRU)
	./bin/benchmark

run:
	mkdir -p bin
	$(CXX) $(FLAGS) -o bin/cache src/app/main.cpp src/app/cli.cpp $(LRU) $(MANAGER) $(STORE)
	./bin/cache

# The same tests, built with the memory checker switched on. It catches things
# a normal build does not, like using memory after it was freed.
asan:
	mkdir -p bin
	$(CXX) $(FLAGS) $(ASAN) -o bin/test_hash_table tests/test_hash_table.cpp
	$(CXX) $(FLAGS) $(ASAN) -o bin/test_hash_table_stress tests/test_hash_table_stress.cpp
	$(CXX) $(FLAGS) $(ASAN) -o bin/test_cli tests/test_cli.cpp src/app/cli.cpp
	$(CXX) $(FLAGS) $(ASAN) -o bin/test_doubly_linked_list tests/test_doubly_linked_list.cpp
	$(CXX) $(FLAGS) $(ASAN) -o bin/test_min_heap tests/test_min_heap.cpp
	$(CXX) $(FLAGS) $(ASAN) -o bin/test_lru_cache tests/test_lru_cache.cpp $(LRU)
	$(CXX) $(FLAGS) $(ASAN) -o bin/test_lru_audit tests/test_lru_audit.cpp $(LRU)
	$(CXX) $(FLAGS) $(ASAN) -o bin/test_expiry_audit tests/test_expiry_audit.cpp $(LRU) $(MANAGER) $(STORE)
	$(CXX) $(FLAGS) $(ASAN) -o bin/test_lfu_cache tests/test_lfu_cache.cpp
	$(CXX) $(FLAGS) $(ASAN) -o bin/test_backing_store tests/test_backing_store.cpp $(STORE)
	$(CXX) $(FLAGS) $(ASAN) -o bin/test_policy_parity tests/test_policy_parity.cpp $(LRU) $(MANAGER) $(STORE)
	$(CXX) $(FLAGS) $(ASAN) -o bin/test_integration tests/test_integration.cpp $(LRU) $(MANAGER) $(STORE)
	./bin/test_hash_table
	./bin/test_hash_table_stress
	./bin/test_cli
	./bin/test_doubly_linked_list
	./bin/test_min_heap
	./bin/test_lru_cache
	./bin/test_lru_audit
	./bin/test_expiry_audit
	./bin/test_lfu_cache
	./bin/test_backing_store
	./bin/test_policy_parity
	./bin/test_integration

# --- browser UI (owner: Youanes). See docs/frontend.md ---------------------
web-bridge:
	mkdir -p bin
	$(CXX) $(FLAGS) -o bin/web_bridge src/app/web_bridge.cpp src/app/cli.cpp $(LRU) $(MANAGER) $(STORE)

# Opens http://127.0.0.1:8080 ; real clock. Override: make web PORT=9000 CAP=16
PORT ?= 8080
CAP  ?= 8
web: web-bridge
	python3 frontend/server.py --port $(PORT) --capacity $(CAP)

# Same, with a manual clock so TTL expiry can be shown instantly (ADVANCE button).
web-demo: web-bridge
	python3 frontend/server.py --port $(PORT) --capacity $(CAP) --fake-clock

test-web: web-bridge
	python3 -m unittest discover -s tests -p "test_web_*.py" -v

# --- friendlier front doors (owner: Ali) -----------------------------------

# Compile every program without running any of them: the tests, the command
# line program and the web bridge. Use it to check the whole project still
# builds after a change.
build: all web-bridge
	$(CXX) $(FLAGS) -o bin/cache src/app/main.cpp src/app/cli.cpp $(LRU) $(MANAGER) $(STORE)
	@echo "Built bin/cache (command line), bin/web_bridge (browser UI), and the tests."

# Start the browser interface. Does the same as 'web'; this is the name the
# README and docs/frontend.md tell people to use.
ui: web

clean:
	rm -rf bin

# Tells make these are command names, not files to build.
.PHONY: all test benchmark run asan clean web-bridge web web-demo test-web build ui
