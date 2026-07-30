#pragma once

#include <random>

namespace skiplist {

// Level index goes 0..kMaxLevel-1. 16 is plenty for the key counts here.
inline constexpr int kMaxLevel = 16;

// Coin flip height for a new node, so higher levels get fewer nodes.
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
