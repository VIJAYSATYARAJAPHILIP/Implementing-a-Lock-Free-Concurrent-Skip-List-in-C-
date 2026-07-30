Where each requirement lives

Short map from what the assignment asked for to the code that does it.

Lock free skip list in C++20
  include/skiplist/lockfree_skiplist.hpp, class LockFreeSkipList, plus node.hpp and random_level.hpp.

Node with atomic pointers and a mark bit for logical delete
  LockFreeNode in lockfree_skiplist.hpp. Next pointers are std::atomic<uintptr_t> with the delete flag in bit 0, packed and unpacked by pack(), unpack_ptr() and unpack_mark(). remove() marks top down, physical unlinking happens later inside find().

Safe memory reclamation, no use after free and no ABA
  include/skiplist/epoch_reclaimer.hpp. Epoch based, not hazard pointers, and architecture_notes.md explains why I switched. Guard, retire() and try_advance() are the moving parts. insert(), search() and remove() each open with a Guard. approx_size() does not, since it only reads a counter and follows no pointers. The bucket count is 4, not 3, because 3 buckets let a freshly retired node collide with the exact slot being swept for old garbage, a real bug explained in architecture_notes.md and checked directly by test_reclaimer_bucket_math_never_collides.

Lock free insert, search and delete
  LockFreeSkipList::insert(), ::search(), ::remove(). No lock in any of them, and none in the reclaimer they call into: the retire lists are intrusive lock free stacks. All state changes go through compare_exchange. new and delete are the exception, since the global allocator locks internally.

Multi threaded benchmark across thread counts and read/write mixes
  bench/benchmark_main.cpp drives it, run_benchmark() is the single run. bench/workload.hpp picks keys and the mix, bench/timer.hpp does the timing and percentiles. bench/coarse_lock_skiplist.hpp and bench/fine_grained_skiplist.hpp are the two comparison baselines.

Performance report with graphs and real latency numbers
  docs/performance_report.md, charts in docs/charts/, all sourced from results/benchmark_results.csv.

Supporting pieces
  include/skiplist/sequential_skiplist.hpp is the single thread reference and the guts of the coarse lock baseline. Tests are tests/test_sequential.cpp, test_lockfree_basic.cpp, test_concurrent_stress.cpp and test_memory_safety.cpp, all wired into ctest.

State of the repo

Clean rebuild from an empty build/ succeeds with no warnings. ctest runs 4 test programs and all 4 pass. benchmark_main writes 48 rows of results from the repo root.

Three regression tests are kept deliberately, each for a real bug this project had. test_high_contention_small_key_range_regression covers a node getting linked from two predecessors at once. test_string_values_survive_insert_retries covers insert() moving its value twice on a retry, which corrupted non trivial value types like std::string. test_reclaimer_bucket_math_never_collides covers the reclaimer's bucket index arithmetic directly, since that bug had a window too narrow to reliably catch by just running the list under load.

Known gaps, stated rather than hidden. No leak checker runs against this code, since ASan and valgrind are not available on the machine I built it on, so the memory tests prove no early free rather than no leak. Each benchmark configuration was run once, not averaged. The fine_grained baseline leaks removed nodes on purpose and has a data race in its unlocked search; coarse_lock does not leak.
