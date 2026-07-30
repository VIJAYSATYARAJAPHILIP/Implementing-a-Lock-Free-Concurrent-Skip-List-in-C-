#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <vector>

namespace bench {

// Times a whole run, for throughput as total ops over total seconds.
class Stopwatch {
public:
    void start() { start_ = clock::now(); }
    double elapsed_seconds() const {
        return std::chrono::duration<double>(clock::now() - start_).count();
    }

private:
    using clock = std::chrono::steady_clock;
    clock::time_point start_;
};

// Per operation timings in nanoseconds. One recorder per thread on
// purpose, a shared vector would contend and skew the numbers it is
// supposed to be measuring.
class LatencyRecorder {
public:
    explicit LatencyRecorder(std::size_t reserve_count) { samples_.reserve(reserve_count); }

    void record(std::int64_t nanoseconds) { samples_.push_back(nanoseconds); }

    const std::vector<std::int64_t>& samples() const { return samples_; }

private:
    std::vector<std::int64_t> samples_;
};

// p999 needs at least a thousand samples to mean anything. Below that it
// just repeats p99 or the max, which is expected.
struct LatencyStats {
    double avg_us = 0.0;
    double p50_us = 0.0;
    double p99_us = 0.0;
    double p999_us = 0.0;
    double max_us = 0.0;
};

inline LatencyStats compute_latency_stats(std::vector<std::int64_t> all_samples_ns) {
    LatencyStats stats;
    if (all_samples_ns.empty()) {
        return stats;
    }
    std::sort(all_samples_ns.begin(), all_samples_ns.end());

    double sum = 0.0;
    for (std::int64_t ns : all_samples_ns) {
        sum += static_cast<double>(ns);
    }
    std::size_t n = all_samples_ns.size();

    auto at_percentile = [&](double p) -> double {
        std::size_t index = static_cast<std::size_t>(p * static_cast<double>(n));
        if (index >= n) index = n - 1;
        return static_cast<double>(all_samples_ns[index]) / 1000.0; // ns -> us
    };

    stats.avg_us = (sum / static_cast<double>(n)) / 1000.0;
    stats.p50_us = at_percentile(0.50);
    stats.p99_us = at_percentile(0.99);
    stats.p999_us = at_percentile(0.999);
    stats.max_us = static_cast<double>(all_samples_ns.back()) / 1000.0;
    return stats;
}

} // namespace bench
