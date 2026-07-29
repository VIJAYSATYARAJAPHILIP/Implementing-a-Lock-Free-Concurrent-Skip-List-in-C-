#pragma once

#include <random>

namespace skiplist {

// max number of levels a node can have. level index goes 0..kMaxLevel-1.
// 16 levels is enough for millions of keys with p = 0.5, way more than
// this project will actually test with.
inline constexpr int kMaxLevel = 16;

// picks a random height for a new node, coin flip style. starts at
// level 0, and keeps going up one level while the coin flip says yes,
// stopping at kMaxLevel - 1 at the latest. higher levels are less
// likely, which is exactly what a skip list wants.
class RandomLevelGenerator {
public:
    explicit RandomLevelGenerator(double p = 0.5, int max_level = kMaxLevel)
        : p_(p), max_level_(max_level), rng_(std::random_device{}()), dist_(0.0, 1.0) {}

    int generate_level() {
        int level = 0;
        while (level < max_level_ - 1 && dist_(rng_) < p_) {
            ++level;
        }
        return level;
    }

private:
    double p_;
    int max_level_;
    std::mt19937 rng_;
    std::uniform_real_distribution<double> dist_;
};

} // namespace skiplist
