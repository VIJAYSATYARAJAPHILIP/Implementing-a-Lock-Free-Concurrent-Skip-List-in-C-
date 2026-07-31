Concurrent lock free skip list in C++20

A sorted key/value skip list that many threads can insert, search and remove from at once. Structural changes all go through compare_exchange. Removed nodes get freed by an epoch based scheme, so nothing disappears while another thread is still reading it. Waiting lists inside the reclaimer are lock free stacks too, which means no operation anywhere takes a lock. One exception, and it is the usual one: new and delete, since the global allocator locks internally. So the code is lock free apart from allocation.

Alongside it I wrote a plain single thread version and two lock based ones, one big lock and one lock per node. That way the benchmark measures against something real instead of just asserting the lock free version is faster.

Layout

include/skiplist/ holds the data structure, all headers since it is template code.
  node.hpp, node struct plus the head/tail sentinel tag.
  random_level.hpp, coin flip height for a new node.
  sequential_skiplist.hpp, single thread version. Reused underneath the coarse lock baseline.
  lockfree_skiplist.hpp, the real one, compare_exchange everywhere.
  epoch_reclaimer.hpp, works out when a removed node can safely be freed.

bench/ is benchmark only code.
  coarse_lock_skiplist.hpp, single mutex wrapped around the whole list.
  fine_grained_skiplist.hpp, one mutex per node.
  workload.hpp, random keys and the read/write mix.
  timer.hpp, per operation timings, averages and percentiles.
  benchmark_main.cpp, runs the sweep and writes the CSV.

Four programs live in tests/. test_sequential.cpp and test_lockfree_basic.cpp cover single thread behaviour plus light concurrency. Heavy lifting happens in test_concurrent_stress.cpp, which pushes up to 32 threads and over a million operations in a single test, and keeps regression tests for two real bugs this project hit. test_memory_safety.cpp hammers the reclaimer on its own and holds the regression test for a third.

results/ takes the benchmark CSV. Gitignored, since it is generated, but every number quoted in the performance report comes straight out of it.

Building

You need a C++20 compiler and cmake. I built and tested with MinGW g++ 16.1 on Windows. Any recent g++ or clang ought to work.

cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build

Tests

From build/:

ctest --output-on-failure

All four should pass, 0 failures. Running any of them directly works too, for instance build/test_concurrent_stress.exe.

Benchmark

Run this from the repo root rather than inside build/, because the output path it writes is relative:

./build/benchmark_main.exe

It sweeps 3 structures across 4 thread counts and 4 read/write mixes, 48 runs total, and takes a while. Throughput and latency percentiles end up in results/benchmark_results.csv.

Further reading: docs/architecture_notes.md walks through how the algorithm works and why the memory reclamation ended up where it did. Measured numbers and charts are in docs/performance_report.md. docs/checklist.md maps each assignment requirement onto the file or function that covers it.
