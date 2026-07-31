Where each requirement lives

Maps what the assignment asked for onto the code that does it.

Lock free skip list in C++20
  include/skiplist/lockfree_skiplist.hpp, class LockFreeSkipList, together with node.hpp and random_level.hpp.

Node with atomic pointers and a mark bit for logical delete
  LockFreeNode in lockfree_skiplist.hpp. Next pointers are std::atomic<uintptr_t> carrying the delete flag in bit 0, packed and unpacked through pack(), unpack_ptr() and unpack_mark(). remove() marks top down; physical unlinking happens later, inside find().

Safe memory reclamation, no use after free and no ABA
  include/skiplist/epoch_reclaimer.hpp. Epoch based rather than hazard pointers, with architecture_notes.md covering why I switched. Guard, retire() and try_advance() do the work. A Guard opens insert(), search() and remove(). approx_size() has none, since it only reads a counter and follows no pointers. Bucket count sits at 4 rather than 3 because 3 let a freshly retired node collide with the exact slot being swept for old garbage, a real bug written up in architecture_notes.md and pinned down by test_reclaimer_bucket_math_never_collides.

Lock free insert, search and delete
  LockFreeSkipList::insert(), ::search(), ::remove(). None of them takes a lock, and neither does the reclaimer they call into, since the retire lists are intrusive lock free stacks. Every state change runs through compare_exchange. new and delete are the exception, the global allocator locking internally.

Multi threaded benchmark across thread counts and read/write mixes
  bench/benchmark_main.cpp drives it, with run_benchmark() handling a single run. Keys and mix come from bench/workload.hpp; timing and percentiles from bench/timer.hpp. Comparison baselines are bench/coarse_lock_skiplist.hpp and bench/fine_grained_skiplist.hpp.

Performance report with graphs and real latency numbers
  docs/performance_report.md, charts under docs/charts/, everything sourced from results/benchmark_results.csv.

Supporting pieces
  include/skiplist/sequential_skiplist.hpp doubles as the single thread reference and the guts of the coarse lock baseline. Tests are tests/test_sequential.cpp, test_lockfree_basic.cpp, test_concurrent_stress.cpp and test_memory_safety.cpp, all registered with ctest.

State of the repo

A clean rebuild from an empty build/ finishes with no warnings. ctest runs 4 test programs, all 4 passing. benchmark_main writes 48 rows of results when run from the repo root.

Three regression tests stay in place deliberately, one per real bug this project had. test_high_contention_small_key_range_regression covers a node getting linked from two predecessors simultaneously. test_string_values_survive_insert_retries covers insert() moving its value twice on a retry, which corrupted non trivial value types like std::string. test_reclaimer_bucket_math_never_collides checks the reclaimer's bucket index arithmetic directly, that bug having a window too narrow to catch reliably by running the list under load.

Known gaps, stated rather than buried. No leak checker runs against this code, ASan and valgrind both being unavailable on the machine I built it on, so the memory tests demonstrate no early free rather than no leak. Benchmark configurations each ran once, not averaged. The fine_grained baseline leaks removed nodes on purpose and carries a data race in its unlocked search; coarse_lock does not leak.
