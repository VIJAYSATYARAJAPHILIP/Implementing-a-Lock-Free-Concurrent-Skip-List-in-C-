#include <algorithm>
#include <atomic>
#include <cassert>
#include <iostream>
#include <numeric>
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

// Single thread checks first, same shape as test_sequential.cpp, so the
// lock free version has to behave the same with no concurrency involved.

void test_empty_list() {
    LockFreeSkipList<int, std::string> list;
    CHECK(list.approx_size() == 0);
    CHECK(!list.search(1).has_value());
    CHECK(!list.remove(1));
}

void test_basic_insert_search() {
    LockFreeSkipList<int, std::string> list;
    CHECK(list.insert(10, "ten") == true);
    CHECK(list.insert(20, "twenty") == true);
    CHECK(list.insert(5, "five") == true);
    CHECK(list.approx_size() == 3);

    auto v = list.search(10);
    CHECK(v.has_value() && v.value() == "ten");
    v = list.search(20);
    CHECK(v.has_value() && v.value() == "twenty");
    v = list.search(5);
    CHECK(v.has_value() && v.value() == "five");
    CHECK(!list.search(999).has_value());
}

void test_insert_updates_existing_key() {
    LockFreeSkipList<int, std::string> list;
    CHECK(list.insert(1, "a") == true);
    CHECK(list.insert(1, "b") == false);
    CHECK(list.approx_size() == 1);
    auto v = list.search(1);
    CHECK(v.has_value() && v.value() == "b");
}

void test_remove() {
    LockFreeSkipList<int, std::string> list;
    list.insert(1, "a");
    list.insert(2, "b");
    list.insert(3, "c");

    CHECK(list.remove(2) == true);
    CHECK(list.approx_size() == 2);
    CHECK(!list.search(2).has_value());
    CHECK(list.search(1).has_value());
    CHECK(list.search(3).has_value());

    CHECK(list.remove(2) == false);
    CHECK(list.remove(999) == false);
}

void test_many_keys_random_order() {
    LockFreeSkipList<int, int> list;
    const int n = 2000;
    std::vector<int> keys(n);
    std::iota(keys.begin(), keys.end(), 0);
    std::mt19937 rng(42);
    std::shuffle(keys.begin(), keys.end(), rng);

    for (int k : keys) list.insert(k, k * 2);
    CHECK(list.approx_size() == static_cast<size_t>(n));

    std::shuffle(keys.begin(), keys.end(), rng);
    for (int k : keys) {
        auto v = list.search(k);
        CHECK(v.has_value() && v.value() == k * 2);
    }

    std::shuffle(keys.begin(), keys.end(), rng);
    for (int i = 0; i < n / 2; ++i) CHECK(list.remove(keys[i]) == true);
    CHECK(list.approx_size() == static_cast<size_t>(n - n / 2));

    for (int i = 0; i < n / 2; ++i) CHECK(!list.search(keys[i]).has_value());
    for (int i = n / 2; i < n; ++i) CHECK(list.search(keys[i]).has_value());
}

void test_remove_all_then_reinsert() {
    LockFreeSkipList<int, int> list;
    const int n = 500;
    for (int i = 0; i < n; ++i) list.insert(i, i);
    for (int i = 0; i < n; ++i) CHECK(list.remove(i) == true);
    CHECK(list.approx_size() == 0);
    for (int i = 0; i < n; ++i) CHECK(!list.search(i).has_value());
    // should still work after being emptied and fully reclaimed
    CHECK(list.insert(1, 1) == true);
    CHECK(list.search(1).has_value());
}

// Update is implemented as remove plus insert, so check that from the
// caller's side it still looks like a plain in place update: latest
// value, size stays at one, no old value left behind.
void test_update_via_delete_reinsert_single_threaded() {
    LockFreeSkipList<int, std::string> list;
    CHECK(list.insert(7, "first") == true);
    CHECK(list.approx_size() == 1);
    CHECK(list.insert(7, "second") == false);
    CHECK(list.approx_size() == 1);
    CHECK(list.insert(7, "third") == false);
    CHECK(list.approx_size() == 1);
    auto v = list.search(7);
    CHECK(v.has_value() && v.value() == "third");
    CHECK(list.remove(7) == true);
    CHECK(!list.search(7).has_value());
}

// Concurrency smoke tests, enough to catch obvious CAS mistakes. The real
// contention testing is in test_concurrent_stress.cpp.

void test_concurrent_disjoint_insert_and_search() {
    LockFreeSkipList<int, long long> list;
    const int num_threads = 8;
    const int keys_per_thread = 2000;

    std::atomic<bool> stop_readers{false};
    std::vector<std::thread> inserters;
    std::vector<std::thread> readers;

    for (int t = 0; t < num_threads; ++t) {
        inserters.emplace_back([&list, t]() {
            int start = t * keys_per_thread;
            int end = start + keys_per_thread;
            for (int k = start; k < end; ++k) {
                list.insert(k, static_cast<long long>(k) * 7);
            }
        });
    }

    for (int r = 0; r < 4; ++r) {
        readers.emplace_back([&list, &stop_readers, num_threads, keys_per_thread]() {
            std::mt19937 rng(std::random_device{}());
            std::uniform_int_distribution<int> dist(0, num_threads * keys_per_thread - 1);
            while (!stop_readers.load(std::memory_order_relaxed)) {
                list.search(dist(rng)); // must not crash or hang, value not checked here
            }
        });
    }

    for (auto& th : inserters) th.join();
    stop_readers.store(true, std::memory_order_relaxed);
    for (auto& th : readers) th.join();

    CHECK(list.approx_size() == static_cast<size_t>(num_threads * keys_per_thread));
    for (int k = 0; k < num_threads * keys_per_thread; ++k) {
        auto v = list.search(k);
        CHECK(v.has_value() && v.value() == static_cast<long long>(k) * 7);
    }
}

void test_concurrent_disjoint_remove() {
    LockFreeSkipList<int, int> list;
    const int num_threads = 8;
    const int keys_per_thread = 2000;
    const int total = num_threads * keys_per_thread;

    for (int k = 0; k < total; ++k) list.insert(k, k);
    CHECK(list.approx_size() == static_cast<size_t>(total));

    std::vector<std::thread> removers;
    std::vector<std::atomic<int>> removed_count(num_threads);
    for (auto& c : removed_count) c.store(0);

    for (int t = 0; t < num_threads; ++t) {
        removers.emplace_back([&list, &removed_count, t, keys_per_thread]() {
            int start = t * keys_per_thread;
            int end = start + keys_per_thread;
            int count = 0;
            for (int k = start; k < end; ++k) {
                if (list.remove(k)) ++count;
            }
            removed_count[static_cast<size_t>(t)].store(count, std::memory_order_relaxed);
        });
    }
    for (auto& th : removers) th.join();

    int total_removed = 0;
    for (auto& c : removed_count) total_removed += c.load();
    CHECK(total_removed == total);
    CHECK(list.approx_size() == 0);
    for (int k = 0; k < total; ++k) CHECK(!list.search(k).has_value());
}

void test_concurrent_racing_remove_of_same_key() {
    LockFreeSkipList<int, int> list;
    list.insert(42, 42);

    const int num_threads = 50;
    std::vector<std::thread> threads;
    std::atomic<int> success_count{0};

    for (int t = 0; t < num_threads; ++t) {
        threads.emplace_back([&list, &success_count]() {
            if (list.remove(42)) success_count.fetch_add(1, std::memory_order_relaxed);
        });
    }
    for (auto& th : threads) th.join();

    CHECK(success_count.load() == 1);
    CHECK(!list.search(42).has_value());
}

void test_concurrent_mixed_hammer_no_crash() {
    LockFreeSkipList<int, int> list;
    const int num_threads = 8;
    const int ops_per_thread = 20000;
    const int key_range = 200;

    std::vector<std::thread> threads;
    for (int t = 0; t < num_threads; ++t) {
        threads.emplace_back([&list, t, ops_per_thread, key_range]() {
            std::mt19937 rng(static_cast<unsigned>(t) * 7919u + 1u);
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
    // Threads raced on the same small key range on purpose, so the final
    // contents are unpredictable. This only checks for a crash or hang.
    CHECK(true);
}

#define TRACE(name) do { std::cout << "running " name << std::endl; std::cout.flush(); } while (0)

int main() {
    TRACE("test_empty_list"); test_empty_list();
    TRACE("test_basic_insert_search"); test_basic_insert_search();
    TRACE("test_insert_updates_existing_key"); test_insert_updates_existing_key();
    TRACE("test_remove"); test_remove();
    TRACE("test_many_keys_random_order"); test_many_keys_random_order();
    TRACE("test_remove_all_then_reinsert"); test_remove_all_then_reinsert();
    TRACE("test_update_via_delete_reinsert_single_threaded"); test_update_via_delete_reinsert_single_threaded();

    TRACE("test_concurrent_disjoint_insert_and_search"); test_concurrent_disjoint_insert_and_search();
    TRACE("test_concurrent_disjoint_remove"); test_concurrent_disjoint_remove();
    TRACE("test_concurrent_racing_remove_of_same_key"); test_concurrent_racing_remove_of_same_key();
    TRACE("test_concurrent_mixed_hammer_no_crash"); test_concurrent_mixed_hammer_no_crash();

    std::cout << tests_run << " checks run, " << tests_failed << " failed\n";
    return tests_failed == 0 ? 0 : 1;
}
