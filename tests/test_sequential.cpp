#include <algorithm>
#include <cassert>
#include <iostream>
#include <numeric>
#include <random>
#include <string>
#include <vector>

#include "skiplist/sequential_skiplist.hpp"

using skiplist::SequentialSkipList;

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

void test_empty_list() {
    SequentialSkipList<int, std::string> list;
    CHECK(list.size() == 0);
    CHECK(!list.search(1).has_value());
    CHECK(!list.remove(1));
}

void test_basic_insert_search() {
    SequentialSkipList<int, std::string> list;
    CHECK(list.insert(10, "ten") == true);
    CHECK(list.insert(20, "twenty") == true);
    CHECK(list.insert(5, "five") == true);
    CHECK(list.size() == 3);

    auto v = list.search(10);
    CHECK(v.has_value() && v.value() == "ten");

    v = list.search(20);
    CHECK(v.has_value() && v.value() == "twenty");

    v = list.search(5);
    CHECK(v.has_value() && v.value() == "five");

    CHECK(!list.search(999).has_value());
}

void test_insert_updates_existing_key() {
    SequentialSkipList<int, std::string> list;
    CHECK(list.insert(1, "a") == true);
    CHECK(list.insert(1, "b") == false); // key already there, just updates
    CHECK(list.size() == 1);
    auto v = list.search(1);
    CHECK(v.has_value() && v.value() == "b");
}

void test_remove() {
    SequentialSkipList<int, std::string> list;
    list.insert(1, "a");
    list.insert(2, "b");
    list.insert(3, "c");

    CHECK(list.remove(2) == true);
    CHECK(list.size() == 2);
    CHECK(!list.search(2).has_value());
    CHECK(list.search(1).has_value());
    CHECK(list.search(3).has_value());

    CHECK(list.remove(2) == false); // already gone
    CHECK(list.remove(999) == false); // never existed
}

void test_many_keys_in_order() {
    SequentialSkipList<int, int> list;
    const int n = 2000;
    for (int i = 0; i < n; ++i) {
        CHECK(list.insert(i, i * 10) == true);
    }
    CHECK(list.size() == static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        auto v = list.search(i);
        CHECK(v.has_value() && v.value() == i * 10);
    }
}

void test_many_keys_random_order() {
    SequentialSkipList<int, int> list;
    const int n = 2000;
    std::vector<int> keys(n);
    std::iota(keys.begin(), keys.end(), 0);
    std::mt19937 rng(42);
    std::shuffle(keys.begin(), keys.end(), rng);

    for (int k : keys) {
        list.insert(k, k * 2);
    }
    CHECK(list.size() == static_cast<size_t>(n));

    // search in a different random order than insert
    std::shuffle(keys.begin(), keys.end(), rng);
    for (int k : keys) {
        auto v = list.search(k);
        CHECK(v.has_value() && v.value() == k * 2);
    }

    // remove half of them, in yet another order
    std::shuffle(keys.begin(), keys.end(), rng);
    for (int i = 0; i < n / 2; ++i) {
        CHECK(list.remove(keys[i]) == true);
    }
    CHECK(list.size() == static_cast<size_t>(n - n / 2));

    for (int i = 0; i < n / 2; ++i) {
        CHECK(!list.search(keys[i]).has_value());
    }
    for (int i = n / 2; i < n; ++i) {
        CHECK(list.search(keys[i]).has_value());
    }
}

void test_remove_all_leaves_empty_list() {
    SequentialSkipList<int, int> list;
    const int n = 500;
    for (int i = 0; i < n; ++i) list.insert(i, i);
    for (int i = 0; i < n; ++i) CHECK(list.remove(i) == true);
    CHECK(list.size() == 0);
    for (int i = 0; i < n; ++i) CHECK(!list.search(i).has_value());
    // list should still work fine after being emptied
    CHECK(list.insert(1, 1) == true);
    CHECK(list.search(1).has_value());
}

int main() {
    test_empty_list();
    test_basic_insert_search();
    test_insert_updates_existing_key();
    test_remove();
    test_many_keys_in_order();
    test_many_keys_random_order();
    test_remove_all_leaves_empty_list();

    std::cout << tests_run << " checks run, " << tests_failed << " failed\n";
    return tests_failed == 0 ? 0 : 1;
}
