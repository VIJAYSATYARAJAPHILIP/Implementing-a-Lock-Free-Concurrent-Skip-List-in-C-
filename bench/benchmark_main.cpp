#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "coarse_lock_skiplist.hpp"
#include "fine_grained_skiplist.hpp"
#include "timer.hpp"
#include "workload.hpp"
#include "skiplist/lockfree_skiplist.hpp"

using namespace bench;

// Run this from the repo root. The CSV path below is relative, so running
// it from build/ just fails to write the file.

struct BenchResult {
    std::string structure;
    int num_threads = 0;
    int read_percent = 0;
    long long total_ops = 0;
    double total_seconds = 0.0;
    double throughput_ops_per_sec = 0.0;
    LatencyStats latency;
};

// One benchmark run: prefill, then num_threads each do ops_per_thread
// mixed operations. Every operation is timed on its own so tail latency
// is real and not guessed from the total.
template <typename SkipListT>
BenchResult run_benchmark(const std::string& structure_name, int num_threads, int read_percent,
                           int key_range, int prefill_count, int ops_per_thread) {
    SkipListT list;

    std::mt19937 prefill_rng(12345);
    std::uniform_int_distribution<int> prefill_dist(0, key_range - 1);
    for (int i = 0; i < prefill_count; ++i) {
        list.insert(prefill_dist(prefill_rng), 0);
    }

    std::vector<LatencyRecorder> recorders;
    recorders.reserve(static_cast<std::size_t>(num_threads));
    for (int t = 0; t < num_threads; ++t) {
        recorders.emplace_back(static_cast<std::size_t>(ops_per_thread));
    }

    std::vector<std::thread> threads;
    Stopwatch sw;
    sw.start();
    for (int t = 0; t < num_threads; ++t) {
        threads.emplace_back([&list, &recorders, t, read_percent, key_range, ops_per_thread]() {
            Workload workload(read_percent, key_range, static_cast<unsigned>(t) * 7919u + 17u);
            LatencyRecorder& rec = recorders[static_cast<std::size_t>(t)];
            for (int i = 0; i < ops_per_thread; ++i) {
                Op op = workload.next();
                auto op_start = std::chrono::steady_clock::now();
                switch (op.kind) {
                    case OpKind::Search:
                        list.search(op.key);
                        break;
                    case OpKind::Insert:
                        list.insert(op.key, op.key);
                        break;
                    case OpKind::Remove:
                        list.remove(op.key);
                        break;
                }
                auto op_end = std::chrono::steady_clock::now();
                rec.record(std::chrono::duration_cast<std::chrono::nanoseconds>(op_end - op_start).count());
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    double total_seconds = sw.elapsed_seconds();

    std::vector<std::int64_t> all_samples;
    long long total_ops = 0;
    for (auto& rec : recorders) {
        total_ops += static_cast<long long>(rec.samples().size());
    }
    all_samples.reserve(static_cast<std::size_t>(total_ops));
    for (auto& rec : recorders) {
        all_samples.insert(all_samples.end(), rec.samples().begin(), rec.samples().end());
    }

    BenchResult result;
    result.structure = structure_name;
    result.num_threads = num_threads;
    result.read_percent = read_percent;
    result.total_ops = total_ops;
    result.total_seconds = total_seconds;
    result.throughput_ops_per_sec = static_cast<double>(total_ops) / total_seconds;
    result.latency = compute_latency_stats(std::move(all_samples));
    return result;
}

int main() {
    const std::vector<int> thread_counts = {1, 2, 4, 8};
    const std::vector<int> read_percents = {100, 80, 50, 20};
    const int key_range = 50000;
    const int prefill_count = 20000;
    const int ops_per_thread = 50000;

    std::vector<BenchResult> results;

    for (int num_threads : thread_counts) {
        for (int read_percent : read_percents) {
            std::cout << "coarse_lock   threads=" << num_threads << " read%=" << read_percent << " ... ";
            std::cout.flush();
            results.push_back(run_benchmark<skiplist::CoarseLockSkipList<int, int>>(
                "coarse_lock", num_threads, read_percent, key_range, prefill_count, ops_per_thread));
            std::cout << results.back().throughput_ops_per_sec << " ops/sec\n";

            std::cout << "fine_grained  threads=" << num_threads << " read%=" << read_percent << " ... ";
            std::cout.flush();
            results.push_back(run_benchmark<skiplist::FineGrainedSkipList<int, int>>(
                "fine_grained", num_threads, read_percent, key_range, prefill_count, ops_per_thread));
            std::cout << results.back().throughput_ops_per_sec << " ops/sec\n";

            std::cout << "lock_free     threads=" << num_threads << " read%=" << read_percent << " ... ";
            std::cout.flush();
            results.push_back(run_benchmark<skiplist::LockFreeSkipList<int, int>>(
                "lock_free", num_threads, read_percent, key_range, prefill_count, ops_per_thread));
            std::cout << results.back().throughput_ops_per_sec << " ops/sec\n";
        }
    }

    std::ofstream csv("results/benchmark_results.csv");
    csv << "structure,num_threads,read_percent,total_ops,total_seconds,throughput_ops_per_sec,"
           "avg_latency_us,p50_latency_us,p99_latency_us,p999_latency_us,max_latency_us\n";
    for (const auto& r : results) {
        csv << r.structure << ','
            << r.num_threads << ','
            << r.read_percent << ','
            << r.total_ops << ','
            << r.total_seconds << ','
            << r.throughput_ops_per_sec << ','
            << r.latency.avg_us << ','
            << r.latency.p50_us << ','
            << r.latency.p99_us << ','
            << r.latency.p999_us << ','
            << r.latency.max_us << '\n';
    }
    csv.close();

    std::cout << "\nwrote " << results.size() << " rows to results/benchmark_results.csv\n";
    return 0;
}
