Concurrent lock free skip list in C++20

A sorted key/value skip list that many threads can insert, search and remove from at the same time. Every structural change goes through compare_exchange. Removed nodes are freed by an epoch based scheme, so nothing gets deleted while another thread is still reading it. The reclaimer keeps its waiting lists as lock free stacks too, so no operation takes a lock. The exception is new and delete, since the global allocator locks internally, which makes the code lock free apart from allocation.

I also wrote a plain single thread version and two lock based ones, one big lock and one lock per node, so the benchmark compares against something real instead of just claiming the lock free version is faster.

Layout

include/skiplist/ holds the data structure, all headers since it is template code.
  node.hpp, the node struct and the head/tail sentinel tag.
  random_level.hpp, coin flip height for a new node.
  sequential_skiplist.hpp, the single thread version. The coarse lock baseline reuses it.
  lockfree_skiplist.hpp, the real one, compare_exchange everywhere.
  epoch_reclaimer.hpp, decides when a removed node can actually be freed.

bench/ is benchmark only code.
  coarse_lock_skiplist.hpp, one mutex around the whole list.
  fine_grained_skiplist.hpp, one mutex per node.
  workload.hpp, random keys and the read/write mix.
  timer.hpp, per operation timings, averages and percentiles.
  benchmark_main.cpp, runs the sweep and writes the CSV.

tests/ has four programs. test_sequential.cpp and test_lockfree_basic.cpp cover single thread behaviour plus light concurrency. test_concurrent_stress.cpp is the heavy one, up to 32 threads and over a million operations in a single test, and it holds regression tests for two real bugs this project hit. test_memory_safety.cpp hammers the reclaimer on its own and holds the regression test for a third.

results/ is where the benchmark writes its CSV. It is gitignored, since the file is generated, so it will not be there until you run the benchmark yourself.

Building

You need a C++20 compiler and cmake. I built and tested with MinGW g++ 16.1 on Windows. Any recent g++ or clang should work.

cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build

Tests

From build/:

ctest --output-on-failure

All four should pass with 0 failures. You can also run any of them directly, for example build/test_concurrent_stress.exe.

Benchmark

Run it from the repo root rather than inside build/, because the output path it writes is relative:

./build/benchmark_main.exe

It sweeps 3 structures across 4 thread counts and 4 read/write mixes, so 48 runs, and takes a while. Throughput and latency percentiles go to results/benchmark_results.csv.

docs/architecture_notes.md explains how the algorithm works, where the complexity comes from, and why the memory reclamation ended up the way it did. docs/performance_report.md has the measured numbers and the charts. docs/checklist.md maps each assignment requirement onto the file or function that covers it.
