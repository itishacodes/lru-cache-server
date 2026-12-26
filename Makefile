CXX ?= g++
CXXFLAGS = -std=c++17 -Wall -Wextra -pthread
HEADERS = $(wildcard src/*.hpp)

.PHONY: all test tsan asan run clean
all: server bench_tool

server: src/server.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) -O2 src/server.cpp -o $@
bench_tool: bench/bench.cpp
	$(CXX) $(CXXFLAGS) -O2 $< -o $@
unit_tests: tests/unit.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) -g $< -o $@

test: server unit_tests
	./unit_tests
	python3 tests/integration.py ./server

tsan:
	$(CXX) $(CXXFLAGS) -g -fsanitize=thread tests/unit.cpp -o unit_tsan
	$(CXX) $(CXXFLAGS) -g -fsanitize=thread src/server.cpp -o server_tsan
	./unit_tsan
	python3 tests/integration.py ./server_tsan

asan:
	$(CXX) $(CXXFLAGS) -g -fsanitize=address,undefined tests/unit.cpp -o unit_asan
	$(CXX) $(CXXFLAGS) -g -fsanitize=address,undefined src/server.cpp -o server_asan
	./unit_asan
	python3 tests/integration.py ./server_asan

run: server
	./server
clean:
	rm -f server bench_tool unit_tests unit_tsan unit_asan server_tsan server_asan
