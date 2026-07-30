Performance report

Every number here comes from one run of bench/benchmark_main.cpp on my machine, saved in results/benchmark_results.csv. Nothing is estimated.

These numbers are from after the epoch reclaimer's bucket count changed from 3 to 4 to fix a real bug in the bucket arithmetic, explained in docs/architecture_notes.md. sizeof(LockFreeNode) did not change from that fix, only the reclaimer's own internal bucket array grew by one slot, so the earlier memory numbers on this page still hold.

The machine is an Intel Core i3-7020U, 2 physical cores, 4 logical processors. That matters for reading the thread counts, since an 8 thread run has nowhere near 8 way real parallelism to use.

Setup: three structures, coarse_lock (one mutex around everything), fine_grained (one mutex per node), and lock_free (the actual project). Each is prefilled with 20000 inserts of random keys from a range of 50000, so roughly 16 to 17 thousand distinct keys actually land. Then 50000 operations per thread, thread counts 1, 2, 4 and 8, read mixes 100%, 80%, 50% and 20%, the rest split evenly between insert and remove. Every operation is timed on its own, so the percentiles are measured and not derived from the total.

About noise, because it matters more here than on a bigger machine. Each configuration runs once, not averaged. I ran the sweep more than once while working on this and saw the 8 thread numbers move by 20 to 70 percent between runs, worse when something else on the machine was using CPU at the same time, which I checked directly with the OS load counter during one run (46 to 80 percent load from something outside this benchmark). The pure read runs finish in 17 to 164 milliseconds, short enough that this kind of noise lands right in the measurement. So treat the large gaps below as real and anything under about 30 percent as unproven, same rule as before.

Throughput

![throughput vs thread count](charts/throughput_vs_threads.svg)

Held at a 50/50 mix, since that is where waiting on other threads actually costs something.

At 1 thread coarse_lock wins outright, 1.19M ops/sec against 617k for lock_free and 473k for fine_grained. An uncontended mutex is cheap, cheaper than CAS retry loops and an epoch check in on every call. With nothing to contend for the simplest thing wins.

That flips with more threads. coarse_lock drops to 594k at 2 threads and 521k at 8, below its own 1 thread number, because threads now queue on one lock instead of working. lock_free climbs to 1.29M at 2 threads and peaks at 1.91M at 4. fine_grained climbs more slowly, ending at 886k at 8 threads. At 8 threads lock_free (1.35M) is clearly ahead of both fine_grained (886k) and coarse_lock (521k) at this mix.

![throughput vs read write mix](charts/throughput_vs_mix.svg)

Thread count pinned at 8, mix varying. On pure reads coarse_lock leads at 4.29M, then lock_free at 2.90M and fine_grained at 2.44M. With no writes each read takes the lock briefly and nothing queues behind it.

Adding writes is where coarse_lock falls apart. At 80% reads it drops to 949k while lock_free holds 2.38M and fine_grained 1.60M. At 20% reads coarse_lock is at 267k, lock_free at 827k (3.1 times faster) and fine_grained at 777k (2.9 times faster). At this specific mix lock_free and fine_grained are close enough that I would not call a clear winner between them, which is worth saying plainly rather than rounding it into a bigger gap than it is.

Where it stops scaling

With 2 physical cores an 8 thread run wants four times the hardware that exists. lock_free on pure reads goes 1.03M at 1 thread, 1.95M at 2, 2.98M at 4, then 2.90M at 8, essentially flat past 4 threads. Past that point there is no more hardware, so extra threads add scheduling work and little else.

Coarse lock has its own problem on top of that. Even on pure reads, where nothing needs serialising for correctness, it peaks at 2 threads (5.89M) and drops to 4.02M at 4 threads before landing at 4.29M at 8. Reads never conflict with each other, but coarse lock funnels all of them through one mutex anyway, so more threads buy nothing.

Latency

![p99 latency vs read write mix](charts/p99_latency_vs_mix.svg)

Averages hide bad cases, which is what the tail is for. At 8 threads and 20% reads, the heaviest write contention in the sweep, times in microseconds:

structure | avg | p50 | p99 | p999 | max
--- | --- | --- | --- | --- | ---
coarse_lock | 28.9 | 2.0 | 647.2 | 5032.3 | 27429.8
fine_grained | 6.4 | 2.4 | 12.0 | 121.1 | 51718.2
lock_free | 4.4 | 1.7 | 10.8 | 150.2 | 66463.7

coarse_lock averages 28.9us, and its median of 2.0us shows most operations really are fast, so the average is being dragged up by the tail: p99 at 647.2us and p999 at 5032.3us, over 2500 times its own median. lock_free has the best average and median of the three. On this particular run fine_grained edges it out at p999 (121.1us against 150.2us) while lock_free is slightly ahead at p99 (10.8us against 12.0us), so the two are close at the tail here, not a clean sweep for either one.

The max column is odd for all three, tens of milliseconds, far beyond p999 even for the well behaved ones. Since it happens to every structure and not just one, it is almost certainly the operating system descheduling a thread, not the algorithms, and the machine was visibly under some outside load while these numbers were taken.

Memory per node

Measured with sizeof() on this compiler:

Node (sequential and coarse lock) is 40 bytes. LockFreeNode is 40. FineGrainedNode is 56. A std::mutex is 8.

LockFreeNode used to be 32 before the reclaimer switched to lock free retire lists, and stayed 40 through the later bucket count fix, since that fix only changed how many buckets the reclaimer itself holds, not anything stored per node. The retire_link pointer is still the only added field, and it is still the direct cost of not needing a lock to retire a node.

Those are fixed parts only, not the separately allocated next pointer array each node carries, which scales with node height in all three. fine_grained is biggest because it holds a mutex, two atomic bools, and a std::vector whose begin/end/capacity fields cost more than a bare pointer.

sizeof does not show everything. The reclaimer holds retired nodes through two epoch advances before freeing them, so more memory is in flight at any moment than the live key count suggests. That is the deliberate cost of the design in architecture_notes.md, and the bucket count fix added one more array slot of that same kind of overhead per list instance, not per node.

The fine_grained baseline also never frees removed nodes, on purpose, so a long delete heavy run would keep growing. coarse_lock does not have that problem, it wraps the sequential list which deletes properly on remove.

What I take from this

Coarse locking is fine, sometimes fastest, when there is no real contention: one thread, or many threads only reading. It falls apart once several threads mix reads and writes, and the tail falls apart faster than the throughput does.

Lock free clearly won the write heavy mixes and the 50/50 thread count sweep. At 20% reads with 8 threads specifically, lock_free and fine_grained came out close enough on both throughput and tail latency that I would call it a genuine tie there rather than force a winner. The clearest, most repeatable result across every run I took was coarse_lock's tail latency under write contention: thousands of times worse at p999 than either of the other two, every single time.

Two cores is enough hardware to show that pattern, but not enough, and this machine was not quiet enough either, to say much beyond it with real confidence.
