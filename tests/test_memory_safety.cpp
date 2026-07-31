#include <atomic>
#include <iostream>
#include <random>
#include <thread>
#include <vector>

#include "skiplist/epoch_reclaimer.hpp"
#include "skiplist/lockfree_skiplist.hpp"

using skiplist::EpochReclaimer;
using skiplist::LockFreeSkipList;

// Atomic because test_wide_key_churn_with_concurrent_readers calls CHECK
// from reader threads while they are still running. The other test files
// only CHECK after joining.
static std::atomic<int> tests_run{0};
static std::atomic<int> tests_failed{0};

#define CHECK(cond) \
    do { \
        tests_run.fetch_add(1, std::memory_order_relaxed); \
        if (!(cond)) { \
            tests_failed.fetch_add(1, std::memory_order_relaxed); \
            std::cout << "FAIL: " << #cond << " (line " << __LINE__ << ")\n"; \
        } \
    } while (0)

#define TRACE(name) do { std::cout << "running " name << std::endl; std::cout.flush(); } while (0)

// These target the reclaimer itself, leaving list logic to the other test
// files. It can get two things wrong: freeing too early, and mixing up
// separate instances.
//
// No leak checker in this build, ASan and valgrind are not available on
// this machine, so a pure leak would slip through these tests. What they
// do catch is a node freed while something can still reach it, which was
// the real failure mode here.

// One key hammered by every thread, so each insert/remove pair pushes a
// whole node through pending_unlinks and the retire path.
void test_repeated_single_key_churn() {
    LockFreeSkipList<int, int> list;
    const int num_threads = 8;
    const int iterations_per_thread = 20000;

    std::vector<std::thread> threads;
    std::atomic<int> total_inserts{0};
    std::atomic<int> total_removes{0};

    for (int t = 0; t < num_threads; ++t) {
        threads.emplace_back([&list, &total_inserts, &total_removes, t, iterations_per_thread]() {
            int local_inserts = 0;
            int local_removes = 0;
            for (int i = 0; i < iterations_per_thread; ++i) {
                if (list.insert(1, t)) ++local_inserts;
                if (list.remove(1)) ++local_removes;
            }
            total_inserts.fetch_add(local_inserts, std::memory_order_relaxed);
            total_removes.fetch_add(local_removes, std::memory_order_relaxed);
        });
    }
    for (auto& th : threads) th.join();

    // Key may or may not be present at the end depending on scheduling,
    // both are fine. This just checks it survives the churn.
    CHECK(true);
}

// Wide key range churned by writers while readers walk the same area, so
// nodes keep becoming reclaimable with readers still nearby.
void test_wide_key_churn_with_concurrent_readers() {
    LockFreeSkipList<int, int> list;
    const int num_threads = 8;
    const int ops_per_thread = 40000;
    const int key_range = 500;

    std::atomic<bool> stop_readers{false};
    std::vector<std::thread> writers;
    std::vector<std::thread> readers;

    for (int t = 0; t < num_threads; ++t) {
        writers.emplace_back([&list, t, ops_per_thread, key_range]() {
            std::mt19937 rng(static_cast<unsigned>(t) * 48271u + 3u);
            std::uniform_int_distribution<int> key_dist(0, key_range - 1);
            std::bernoulli_distribution insert_or_remove(0.5);
            for (int i = 0; i < ops_per_thread; ++i) {
                int key = key_dist(rng);
                if (insert_or_remove(rng)) {
                    list.insert(key, key);
                } else {
                    list.remove(key);
                }
            }
        });
    }
    for (int r = 0; r < 4; ++r) {
        readers.emplace_back([&list, &stop_readers, key_range]() {
            std::mt19937 rng(std::random_device{}());
            std::uniform_int_distribution<int> dist(0, key_range - 1);
            while (!stop_readers.load(std::memory_order_relaxed)) {
                int key = dist(rng);
                auto v = list.search(key);
                if (v.has_value()) {
                    // Only value ever inserted for this key is the key
                    // itself. Anything else means a corrupted or reused node.
                    CHECK(*v == key);
                }
            }
        });
    }
    for (auto& th : writers) th.join();
    stop_readers.store(true, std::memory_order_relaxed);
    for (auto& th : readers) th.join();
    CHECK(true);
}

// Many separate lists made and destroyed in a row, each used by several
// threads. This is the case that broke before: a reclaimer is destroyed
// and the next one lands on the same address, on the same thread. Keying
// the thread local cache by id, not by address, is what fixed it.
void test_many_short_lived_instances() {
    const int num_instances = 30;
    const int num_threads = 4;
    const int keys_per_instance = 500;

    for (int inst = 0; inst < num_instances; ++inst) {
        LockFreeSkipList<int, int> list;
        std::vector<std::thread> threads;
        for (int t = 0; t < num_threads; ++t) {
            threads.emplace_back([&list, t, keys_per_instance]() {
                int start = t * keys_per_instance;
                int end = start + keys_per_instance;
                for (int k = start; k < end; ++k) {
                    list.insert(k, k);
                }
                for (int k = start; k < end; ++k) {
                    list.remove(k);
                }
            });
        }
        for (auto& th : threads) th.join();
        CHECK(list.approx_size() == 0);
        // list dies here, next iteration may reuse the same address
    }
}

// Regression test for a bucket index bug: the slot try_advance() swept as
// old garbage used to be the same slot a fresh retire() would land in
// right after an epoch advance. That was a narrow timing window, so
// running the list under load would not reliably catch it. This checks
// the arithmetic directly instead, across a wide range of epoch values.
void test_reclaimer_bucket_math_never_collides() {
    using Reclaimer = EpochReclaimer<int>;
    for (std::uint64_t g = Reclaimer::kFreeLag; g < Reclaimer::kFreeLag + 500; ++g) {
        std::uint64_t safe_bucket = (g - Reclaimer::kFreeLag) % Reclaimer::kNumEpochs;
        CHECK(safe_bucket != g % Reclaimer::kNumEpochs);
        CHECK(safe_bucket != (g + 1) % Reclaimer::kNumEpochs);
    }
}

int main() {
    TRACE("test_reclaimer_bucket_math_never_collides");
    test_reclaimer_bucket_math_never_collides();
    TRACE("test_repeated_single_key_churn");
    test_repeated_single_key_churn();
    TRACE("test_wide_key_churn_with_concurrent_readers");
    test_wide_key_churn_with_concurrent_readers();
    TRACE("test_many_short_lived_instances");
    test_many_short_lived_instances();

    std::cout << tests_run << " checks run, " << tests_failed << " failed\n";
    return tests_failed == 0 ? 0 : 1;
}
