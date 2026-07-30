#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "skiplist/lockfree_skiplist.hpp"

using skiplist::LockFreeSkipList;

static int tests_run = 0;
static int tests_failed = 0;

#define CHECK(cond) \
    do { \
        ++tests_run; \
        if (!(cond)) { \
            ++tests_failed; \
            std::cout << "FAIL: " << #cond << " (line " << __LINE__ << ")\n"; \
        } \
    } while (0)

#define TRACE(name) do { std::cout << "running " name << std::endl; std::cout.flush(); } while (0)

// Heavier than test_lockfree_basic.cpp: more threads, more operations,
// and checks that the data is actually right afterward, not only that
// nothing crashed. Races here need real contention to show up.

// This shape of test, many threads on a small key range with plenty of
// multi level nodes, is what caught the worst bug in this whole project:
// a node could end up linked from two different predecessors at the same
// level, then get unlinked and freed twice. Fixed by find_predecessor_at_level
// in lockfree_skiplist.hpp. Test stays so a repeat gets caught.
void test_high_contention_small_key_range_regression() {
    LockFreeSkipList<int, int> list;
    const int num_threads = 8;
    const int ops_per_thread = 30000;
    const int key_range = 200;

    std::vector<std::thread> threads;
    for (int t = 0; t < num_threads; ++t) {
        threads.emplace_back([&list, t, ops_per_thread, key_range]() {
            std::mt19937 rng(static_cast<unsigned>(t) * 104729u + 7u);
            std::uniform_int_distribution<int> key_dist(0, key_range - 1);
            std::uniform_int_distribution<int> op_dist(0, 2);
            for (int i = 0; i < ops_per_thread; ++i) {
                int key = key_dist(rng);
                switch (op_dist(rng)) {
                    case 0: list.insert(key, key); break;
                    case 1: list.search(key); break;
                    default: list.remove(key); break;
                }
            }
        });
    }
    for (auto& th : threads) th.join();
    CHECK(true); // getting here without a crash is the point
}

// Each thread inserts its own disjoint range while readers search at
// random. Checked afterward for exact values, not just no crash.
void test_large_scale_disjoint_correctness() {
    LockFreeSkipList<int, long long> list;
    const int num_threads = 8;
    const int keys_per_thread = 20000;
    const int total = num_threads * keys_per_thread;

    std::atomic<bool> stop_readers{false};
    std::vector<std::thread> inserters;
    std::vector<std::thread> readers;

    for (int t = 0; t < num_threads; ++t) {
        inserters.emplace_back([&list, t, keys_per_thread]() {
            int start = t * keys_per_thread;
            int end = start + keys_per_thread;
            for (int k = start; k < end; ++k) {
                list.insert(k, static_cast<long long>(k) * 3 + 1);
            }
        });
    }
    for (int r = 0; r < 4; ++r) {
        readers.emplace_back([&list, &stop_readers, total]() {
            std::mt19937 rng(std::random_device{}());
            std::uniform_int_distribution<int> dist(0, total - 1);
            while (!stop_readers.load(std::memory_order_relaxed)) {
                list.search(dist(rng));
            }
        });
    }
    for (auto& th : inserters) th.join();
    stop_readers.store(true, std::memory_order_relaxed);
    for (auto& th : readers) th.join();

    CHECK(list.approx_size() == static_cast<std::size_t>(total));
    for (int k = 0; k < total; ++k) {
        auto v = list.search(k);
        CHECK(v.has_value() && v.value() == static_cast<long long>(k) * 3 + 1);
    }
}

// Threads racing to update one key, each writing a value only it writes.
// Which one lands last is undefined and that is fine, but the final value
// has to be one somebody actually wrote, not garbage or a torn mix.
void test_concurrent_update_race_no_corruption() {
    LockFreeSkipList<int, int> list;
    const int num_threads = 16;
    const int writes_per_thread = 500;
    list.insert(1, -1);

    std::vector<std::thread> threads;
    for (int t = 0; t < num_threads; ++t) {
        threads.emplace_back([&list, t, writes_per_thread]() {
            for (int i = 0; i < writes_per_thread; ++i) {
                list.insert(1, t * writes_per_thread + i);
            }
        });
    }
    for (auto& th : threads) th.join();

    auto v = list.search(1);
    CHECK(v.has_value());
    CHECK(*v >= 0 && *v < num_threads * writes_per_thread);
    CHECK(list.approx_size() == 1);
}

// Long mixed run, enough operations to push the reclaimer through a lot
// of retire and advance cycles. The closest thing here to leaving it
// running for a while and seeing if anything breaks.
void test_big_operation_count_stress() {
    LockFreeSkipList<int, int> list;
    const int num_threads = 8;
    const int ops_per_thread = 150000; // 1.2 million operations total
    const int key_range = 5000;

    auto start_time = std::chrono::steady_clock::now();
    std::vector<std::thread> threads;
    for (int t = 0; t < num_threads; ++t) {
        threads.emplace_back([&list, t, ops_per_thread, key_range]() {
            std::mt19937 rng(static_cast<unsigned>(t) * 2654435761u + 1u);
            std::uniform_int_distribution<int> key_dist(0, key_range - 1);
            std::uniform_int_distribution<int> op_dist(0, 9);
            for (int i = 0; i < ops_per_thread; ++i) {
                int key = key_dist(rng);
                int op = op_dist(rng);
                if (op < 4) {
                    list.insert(key, key);
                } else if (op < 8) {
                    list.search(key);
                } else {
                    list.remove(key);
                }
            }
        });
    }
    for (auto& th : threads) th.join();
    auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start_time).count();

    std::cout << "  " << (num_threads * ops_per_thread) << " ops in " << elapsed << "s\n";
    CHECK(true);
}

// Value that knows whether it was moved out of. insert() used to move its
// value argument once per retry, so a failed level 0 CAS left the next
// attempt building a node from an already moved-from value. With an int
// value that is invisible, which is why every other test here missed it.
struct TrackedValue {
    std::string text;
    bool moved_from = false;

    TrackedValue() = default;
    explicit TrackedValue(std::string t) : text(std::move(t)) {}
    TrackedValue(const TrackedValue&) = default;
    TrackedValue& operator=(const TrackedValue&) = default;
    TrackedValue(TrackedValue&& other) noexcept
        : text(std::move(other.text)), moved_from(other.moved_from) {
        other.moved_from = true;
    }
    TrackedValue& operator=(TrackedValue&& other) noexcept {
        text = std::move(other.text);
        moved_from = other.moved_from;
        other.moved_from = true;
        return *this;
    }
};

// Tiny key range so the level 0 CAS loses races constantly. Readers sample
// while the writers run, because a bad value gets overwritten quickly and
// would not show up in a check done only at the end.
void test_string_values_survive_insert_retries() {
    LockFreeSkipList<int, TrackedValue> list;
    const int num_writers = 8;
    const int ops_per_thread = 40000;
    const int key_range = 8;

    std::atomic<long long> bad{0};
    std::atomic<bool> stop_readers{false};
    std::vector<std::thread> writers;
    std::vector<std::thread> readers;

    for (int t = 0; t < num_writers; ++t) {
        writers.emplace_back([&list, t, ops_per_thread, key_range]() {
            for (int i = 0; i < ops_per_thread; ++i) {
                int key = (t * 31 + i) % key_range;
                list.insert(key, TrackedValue("payload-" + std::to_string(key)));
            }
        });
    }
    for (int r = 0; r < 4; ++r) {
        readers.emplace_back([&list, &stop_readers, &bad, key_range]() {
            while (!stop_readers.load(std::memory_order_relaxed)) {
                for (int k = 0; k < key_range; ++k) {
                    auto v = list.search(k);
                    if (v.has_value() && (v->moved_from || v->text.empty())) {
                        bad.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
        });
    }
    for (auto& th : writers) th.join();
    stop_readers.store(true, std::memory_order_relaxed);
    for (auto& th : readers) th.join();

    CHECK(bad.load() == 0);
    for (int k = 0; k < key_range; ++k) {
        auto v = list.search(k);
        if (v.has_value()) {
            CHECK(!v->moved_from);
            CHECK(v->text == "payload-" + std::to_string(k));
        }
    }
}

// Far more threads than this machine has cores, to improve the odds of
// catching a race that needs several threads genuinely running at once.
void test_many_threads_disjoint_correctness() {
    LockFreeSkipList<int, int> list;
    const int num_threads = 32;
    const int keys_per_thread = 3000;
    const int total = num_threads * keys_per_thread;

    std::vector<std::thread> threads;
    for (int t = 0; t < num_threads; ++t) {
        threads.emplace_back([&list, t, keys_per_thread]() {
            int start = t * keys_per_thread;
            int end = start + keys_per_thread;
            for (int k = start; k < end; ++k) {
                list.insert(k, k);
            }
        });
    }
    for (auto& th : threads) th.join();

    CHECK(list.approx_size() == static_cast<std::size_t>(total));
    for (int k = 0; k < total; ++k) {
        auto v = list.search(k);
        CHECK(v.has_value() && v.value() == k);
    }
}

int main() {
    TRACE("test_high_contention_small_key_range_regression");
    test_high_contention_small_key_range_regression();
    TRACE("test_large_scale_disjoint_correctness");
    test_large_scale_disjoint_correctness();
    TRACE("test_concurrent_update_race_no_corruption");
    test_concurrent_update_race_no_corruption();
    TRACE("test_big_operation_count_stress");
    test_big_operation_count_stress();
    TRACE("test_string_values_survive_insert_retries");
    test_string_values_survive_insert_retries();
    TRACE("test_many_threads_disjoint_correctness");
    test_many_threads_disjoint_correctness();

    std::cout << tests_run << " checks run, " << tests_failed << " failed\n";
    return tests_failed == 0 ? 0 : 1;
}
