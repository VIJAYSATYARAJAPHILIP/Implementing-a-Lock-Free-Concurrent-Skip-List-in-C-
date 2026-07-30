#pragma once

#include <random>

namespace bench {

enum class OpKind { Search, Insert, Remove };

struct Op {
    OpKind kind;
    int key;
};

// Random key in [0, key_range) plus an operation kind weighted by
// read_percent. At 80, about 80 of every 100 calls are Search and the
// other 20 split between Insert and Remove. One number for the mix is
// easier to sweep than three that have to add up to 100.
class Workload {
public:
    Workload(int read_percent, int key_range, unsigned seed)
        : read_percent_(read_percent),
          key_dist_(0, key_range - 1),
          op_roll_(0, 99),
          rng_(seed) {}

    Op next() {
        int key = key_dist_(rng_);
        int roll = op_roll_(rng_);
        if (roll < read_percent_) {
            return {OpKind::Search, key};
        }
        // Split the writes evenly, so an all write mix is still both
        // inserts and removes instead of one or the other.
        int write_roll = roll - read_percent_;
        int write_span = 100 - read_percent_;
        bool is_insert = write_roll * 2 < write_span;
        return {is_insert ? OpKind::Insert : OpKind::Remove, key};
    }

private:
    int read_percent_;
    std::uniform_int_distribution<int> key_dist_;
    std::uniform_int_distribution<int> op_roll_;
    std::mt19937 rng_;
};

} // namespace bench
