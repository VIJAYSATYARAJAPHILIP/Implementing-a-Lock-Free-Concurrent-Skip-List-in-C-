Performance report

Every number here comes from one run of bench/benchmark_main.cpp on my machine, saved in results/benchmark_results.csv. Nothing is estimated.

These were measured after the reclaimer was rewritten to use lock free retire lists, which made each node 8 bytes bigger, so they do not match earlier runs of this project.

The machine is an Intel Core i3-7020U, 2 physical cores, 4 logical processors. That matters for reading the thread counts, since an 8 thread run has nowhere near 8 way real parallelism to use.

Setup: three structures, coarse_lock (one mutex around everything), fine_grained (one mutex per node), and lock_free (the actual project). Each is prefilled with 20000 inserts of random keys from a range of 50000, so roughly 16 to 17 thousand distinct keys actually land. Then 50000 operations per thread, thread counts 1, 2, 4 and 8, read mixes 100%, 80%, 50% and 20%, the rest split evenly between insert and remove. Every operation is timed on its own, so the percentiles are measured and not derived from the total.

About noise, because it turned out to matter more than I assumed. Each configuration runs once, not averaged. I ran the whole sweep twice while working on this and compared: the lock free 8 thread 50/50 number moved by 23 percent between sweeps, the fine grained 2 thread number by 36 percent, and the lock free 1 thread pure read number by 73 percent. The pure read runs finish in 11 to 165 milliseconds, short enough that scheduling noise lands right in the measurement, and the shortest runs moved the most. So treat the large gaps below as real and anything under about 30 percent as unproven.

Throughput

![throughput vs thread count](charts/throughput_vs_threads.svg)

Held at a 50/50 mix, since that is where waiting on other threads actually costs something.

At 1 thread coarse_lock wins outright, 1.20M ops/sec against 579k for lock_free and 382k for fine_grained. An uncontended mutex is cheap, cheaper than CAS retry loops and an epoch check in on every call. With nothing to contend for the simplest thing wins.

That flips with more threads. coarse_lock drops to 539k at 2 threads and 480k at 8, below its own 1 thread number, because threads now queue on one lock instead of working. lock_free climbs to 1.11M at 2 and peaks at 1.68M at 4. fine_grained climbs more slowly to 1.00M at 8.

At 8 threads with this mix, lock_free (1.05M) and fine_grained (1.00M) are close enough that I would not claim a winner. lock_free also drops from its 4 thread peak of 1.68M down to 1.05M, a bigger fall than fine_grained's, and that 4 to 8 thread region was the least repeatable part of the whole sweep.

![throughput vs read write mix](charts/throughput_vs_mix.svg)

Thread count pinned at 8, mix varying. On pure reads coarse_lock leads at 4.21M, then fine_grained at 2.60M and lock_free at 2.43M. With no writes each read takes the lock briefly and nothing queues behind it. The gap between the two non coarse structures here is small enough to be noise.

Adding writes is where it separates properly. At 80% reads coarse_lock collapses to 682k while lock_free holds 2.15M and fine_grained 1.40M. At 20% reads coarse_lock is at 324k, lock_free at 1.10M (3.4 times faster) and fine_grained at 767k (2.4 times faster). Those gaps are large and they held in both sweeps I ran.

Where it stops scaling

With 2 physical cores an 8 thread run wants four times the hardware that exists. lock_free on pure reads goes 1.02M at 1 thread, 1.69M at 2, 2.84M at 4, then back to 2.43M at 8. Past 4 threads there is no more hardware, so the extra threads add scheduling work and nothing else.

Coarse lock has its own problem on top of that. Even on pure reads, where nothing needs serialising for correctness, it peaks at 2 threads (6.49M) and settles around 4.2 to 4.5M at 4 and 8. Reads never conflict with each other, but coarse lock funnels all of them through one mutex anyway, so more threads buy nothing.

Latency

![p99 latency vs read write mix](charts/p99_latency_vs_mix.svg)

Averages hide bad cases, which is what the tail is for. At 8 threads and 20% reads, the heaviest write contention in the sweep, times in microseconds:

structure | avg | p50 | p99 | p999 | max
--- | --- | --- | --- | --- | ---
coarse_lock | 23.7 | 1.7 | 648.0 | 3017.4 | 26596.1
fine_grained | 6.8 | 2.4 | 10.3 | 123.4 | 77191.3
lock_free | 3.9 | 1.5 | 5.9 | 51.5 | 50334.6

This is the clearest result in the report. coarse_lock averages 23.7us, and its median of 1.7us shows most operations really are fast, so the average is being dragged up by the tail: 648us at p99 and 3017us at p999, nearly 1800 times its own median. lock_free is best at avg, p50, p99 and p999, and its p999 of 51.5us is roughly 60 times better than coarse_lock's. fine_grained sits in between.

The max column is odd for all three, tens of milliseconds, far beyond p999 even for the well behaved ones. Since it happens to every structure and not just one, it is almost certainly the operating system descheduling a thread, not the algorithms.

Memory per node

Measured with sizeof() on this compiler:

Node (sequential and coarse lock) is 40 bytes. LockFreeNode is 40. FineGrainedNode is 56. A std::mutex is 8.

LockFreeNode used to be 32. It grew by 8 when I made reclamation lock free: retired nodes now link into an intrusive stack through a retire_link pointer instead of going into a mutex protected vector. That pointer is the direct cost of dropping the lock.

Those are fixed parts only, not the separately allocated next pointer array each node carries, which scales with node height in all three. fine_grained is biggest because it holds a mutex, two atomic bools, and a std::vector whose begin/end/capacity fields cost more than a bare pointer.

sizeof does not show everything. The reclaimer holds retired nodes through two epoch advances before freeing them, so more memory is in flight at any moment than the live key count suggests. That is the deliberate cost of the design in architecture_notes.md.

The fine_grained baseline also never frees removed nodes, on purpose, so a long delete heavy run would keep growing. coarse_lock does not have that problem, it wraps the sequential list which deletes properly on remove.

What I take from this

Coarse locking is fine, sometimes fastest, when there is no real contention: one thread, or many threads only reading. It falls apart once several threads mix reads and writes, and the tail falls apart faster than the throughput does.

Between fine grained locking and lock free, throughput is closer than I expected on this machine. Lock free clearly won the write heavy mixes at 80% and 20% reads, but at 50/50 and on pure reads the two were within noise of each other. The convincing difference is latency: lock free was better at every percentile under the heaviest contention, and its p999 was better than fine grained's by more than a factor of two.

Two cores is enough hardware to show all of that, but not enough to say anything trustworthy about how these scale past four threads.
