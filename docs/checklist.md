Where each requirement lives

A map from what the assignment asked for to the code that does it.

Lock free skip list in C++20
  include/skiplist/lockfree_skiplist.hpp, class LockFreeSkipList, along with node.hpp and random_level.hpp.

Node with atomic pointers and a mark bit for logical delete
  LockFreeNode in lockfree_skiplist.hpp. Next pointers are std::atomic<uintptr_t> with the delete flag in bit 0, packed and unpacked by pack(), unpack_ptr() and unpack_mark(). remove() marks top down, and the physical unlinking happens later inside find().

Safe memory reclamation, no use after free and no ABA
  include/skiplist/epoch_reclaimer.hpp. Epoch based, not hazard pointers, with architecture_notes.md covering why I switched. Guard, retire() and try_advance() do the work. insert(), search() and remove() each open with a Guard; approx_size() does not, since it only reads a counter and follows no pointers. The bucket count is 4 rather than 3, because 3 let a freshly retired node collide with the exact slot being swept for old garbage. That bug is written up in architecture_notes.md and checked by test_reclaimer_bucket_math_never_collides.

Lock free insert, search and delete
  LockFreeSkipList::insert(), ::search(), ::remove(). None of them takes a lock, and neither does the reclaimer they call into, since the retire lists are intrusive lock free stacks. Every state change goes through compare_exchange. new and delete are the exception, because the global allocator locks internally.

Multi threaded benchmark across thread counts and read/write mixes
  bench/benchmark_main.cpp drives it, with run_benchmark() handling a single run. Keys and the mix come from bench/workload.hpp, timing and percentiles from bench/timer.hpp. The comparison baselines are bench/coarse_lock_skiplist.hpp and bench/fine_grained_skiplist.hpp.

Performance report with graphs and real latency numbers
  docs/performance_report.md, with charts under docs/charts/. Every figure comes from one benchmark run.

Supporting pieces
  include/skiplist/sequential_skiplist.hpp is both the single thread reference and the guts of the coarse lock baseline. The tests are tests/test_sequential.cpp, test_lockfree_basic.cpp, test_concurrent_stress.cpp and test_memory_safety.cpp, all registered with ctest.

State of the repo

A clean rebuild from an empty build/ finishes with no warnings. ctest runs 4 test programs and all 4 pass. benchmark_main writes 48 rows of results when run from the repo root.

Three regression tests are kept deliberately, one for each real bug this project had. test_high_contention_small_key_range_regression covers a node getting linked from two predecessors at once. test_string_values_survive_insert_retries covers insert() moving its value twice on a retry, which corrupted non trivial value types like std::string. test_reclaimer_bucket_math_never_collides checks the reclaimer's bucket index arithmetic directly, since that bug had a window too narrow to catch reliably by running the list under load.

Known gaps, written down here so nobody has to find them the hard way. No leak checker runs against this code, since ASan and valgrind were not available on the machine I built it on, so the memory tests show no early free rather than no leak. Each benchmark configuration ran once, not averaged. The fine_grained baseline leaks removed nodes on purpose and has a data race in its unlocked search. coarse_lock does not leak.
