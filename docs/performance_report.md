Performance report

The numbers in this section come from one run of `bench/benchmark_main.cpp`. The program writes `results/benchmark_results.csv`, which is generated and ignored by Git. The figures below record that run, but a later run may produce different values because of scheduling and system load. [ADD YOUR OWN EXPLANATION: State the machine and environment used for your run.]

These results use the version with lock-free retire lists. That change added 8 bytes per node, so the results are not directly comparable with earlier versions. [ADD YOUR OWN EXPLANATION: Describe this implementation change if you personally made and measured it.]

The test system has 2 physical cores and 4 logical processors. Therefore, an 8-thread run cannot execute all threads simultaneously. [ADD YOUR OWN EXPLANATION: Confirm the processor details for your test system.]

The benchmark compares three structures: `coarse_lock` uses one mutex for the whole list, `fine_grained` uses one mutex per node, and `lock_free` is the main implementation. Each structure is first populated with 20,000 inserts using random keys from a range of 50,000. This produces approximately 16,000 to 17,000 distinct keys. The benchmark then performs 50,000 operations per thread with 1, 2, 4, or 8 threads. The read mixes are 100%, 80%, 50%, and 20%; the remaining operations are divided evenly between insert and remove. The benchmark records the time of each operation, which allows it to calculate latency percentiles.

The results should be interpreted carefully because each configuration was run once without averaging. [ADD YOUR OWN EXPLANATION: Report any repeated-run comparisons you actually performed.] Short runs are especially sensitive to scheduling noise. Differences smaller than the variation between repeated runs should not be treated as conclusive.

Throughput

![throughput vs thread count](charts/throughput_vs_threads.svg)

This chart uses a 50% read and 50% write mix so that contention between threads is visible.

With one thread, `coarse_lock` has the highest throughput: 1.19M operations per second, compared with 617k for `lock_free` and 473k for `fine_grained`. With no contention, the mutex overhead is lower than the compare-exchange retries and epoch checks used by the lock-free implementation.

The results change as the thread count increases. `coarse_lock` falls to 594k operations per second with 2 threads and 521k with 8 threads because all threads wait for the same mutex. `lock_free` reaches 1.29M with 2 threads and peaks at 1.91M with 4 threads. `fine_grained` increases more gradually and reaches 886k with 8 threads. At 8 threads, `lock_free` reaches 1.35M, ahead of `fine_grained` at 886k and `coarse_lock` at 521k.

![throughput vs read write mix](charts/throughput_vs_mix.svg)

This chart keeps the thread count at 8 and changes the read/write mix. With only reads, `coarse_lock` reaches 4.29M operations per second, followed by `lock_free` at 2.90M and `fine_grained` at 2.44M. Because there are no writers, each read holds the mutex only briefly.

The difference is larger when writes are included. At 80% reads, `coarse_lock` drops to 949k while `lock_free` reaches 2.38M and `fine_grained` reaches 1.60M. At 20% reads, `coarse_lock` reaches 267k, `lock_free` reaches 827k, and `fine_grained` reaches 777k. The last two results are close, so one run is not enough to determine which implementation is faster in that case.

Where it stops scaling

The test system has two physical cores, so the 8-thread run creates more runnable threads than the hardware can execute simultaneously. On pure reads, `lock_free` reaches 1.03M operations per second with 1 thread, 1.95M with 2, 2.98M with 4, and then falls to 2.90M with 8. Throughput is therefore nearly flat after 4 threads, where scheduling overhead begins to offset the benefit of additional threads.

`coarse_lock` has an additional limitation. Pure reads do not need to be serialized for correctness, but the implementation still sends every read through one mutex. It peaks at 2 threads at 5.89M operations per second, then drops to 4.02M with 4 threads and 4.29M with 8 threads.

Latency

![p99 latency vs read write mix](charts/p99_latency_vs_mix.svg)

Average latency does not show the slowest operations, so the report also includes tail percentiles. The following values are from the 8-thread, 20%-read workload, which has the highest write contention in the benchmark:

| structure    | avg  | p50 | p99   | p999   | max     |
| ------------ | ---- | --- | ----- | ------ | ------- |
| coarse_lock  | 28.9 | 2.0 | 647.2 | 5032.3 | 27429.8 |
| fine_grained | 6.4  | 2.4 | 12.0  | 121.1  | 51718.2 |
| lock_free    | 4.4  | 1.7 | 10.8  | 150.2  | 66463.7 |

The `coarse_lock` median is 2.0 microseconds, much lower than its 28.9-microsecond average. This means that a small number of slow operations has a large effect on the average. Its p99 is 647.2 microseconds and its p999 is 5032.3 microseconds. `lock_free` has the lowest average and median. `fine_grained` has the lower p999 in this run, while `lock_free` has the lower p99, so the two implementations have similar tail behavior at some percentiles.

The maximum values are tens of milliseconds, which is much higher than the p999 values. This may indicate that some operations were delayed by operating-system scheduling. [ADD YOUR OWN EXPLANATION: State whether you observed external system load during the benchmark.]

Memory per node

The following sizes were measured with `sizeof()` on the compiler used for the benchmark. [ADD YOUR OWN EXPLANATION: Confirm the compiler and build configuration.]

Node, used by the sequential list and coarse lock, is 40 bytes. LockFreeNode is 40. FineGrainedNode is 56. A std::mutex is 8.

`LockFreeNode` was 32 bytes before the reclaimer used lock-free retire lists and 40 bytes afterward. The later bucket-count fix did not change the node size because it changed storage inside the reclaimer. The added `retire_link` field allows a node to be retired without taking a lock.

These figures cover only the fixed part of each node. Each node also has a separately allocated next-pointer array whose size depends on the node height. `fine_grained` is the largest because its node contains a mutex, two atomic booleans, and a `std::vector`.

`sizeof()` does not include the memory temporarily held by retired nodes. A retired node remains in the reclaimer for two epoch advances, so the total allocated memory can be higher than the memory used by live keys. This is a cost of the epoch-reclamation design described in `architecture_notes.md`.

fine_grained never frees removed nodes, so a long delete heavy run would keep growing. coarse_lock avoids that by wrapping the sequential list, which deletes properly on remove.

What the numbers show

Coarse locking performs well when contention is low, including single-threaded and read-only workloads. With several threads performing both reads and writes, its throughput decreases and its tail latency becomes worse.

The throughput of `fine_grained` and `lock_free` is similar in some workloads. `lock_free` has higher throughput in the 80%-read and 20%-read mixes. At 50/50 and with pure reads, the difference is smaller than the variation expected from a single run. For latency, `lock_free` has the lower average, median, and p99 in these results, while `fine_grained` has the lower p999.

The two-core test system shows the difference between low contention and write-heavy workloads, but it does not provide enough hardware to make a strong claim about scaling beyond four threads. [ADD YOUR OWN EXPLANATION: Add any conclusion supported by repeated runs on your system.]
