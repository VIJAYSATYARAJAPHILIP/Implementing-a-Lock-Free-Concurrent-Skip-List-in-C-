Performance report

All the numbers here come from a single run of bench/benchmark_main.cpp on my machine. The program writes its output to results/benchmark_results.csv, which is gitignored because it is generated, so the figures quoted below are the record of that run rather than something you can re-derive from a file in the repo. Re-running the benchmark will not reproduce them exactly, for reasons covered under noise below.

These were measured after the reclaimer was rewritten to use lock free retire lists, a change that made each node 8 bytes bigger, so they do not line up with earlier runs of this project.

The machine is an Intel Core i3-7020U with 2 physical cores and 4 logical processors. That matters when reading the thread counts, because an 8 thread run has nowhere near 8 way real parallelism available.

Setup: three structures compared. coarse_lock puts one mutex around everything, fine_grained gives each node its own mutex, and lock_free is the actual project. Each is prefilled with 20000 inserts of random keys drawn from a range of 50000, so roughly 16 to 17 thousand distinct keys actually land. Then 50000 operations per thread, at thread counts 1, 2, 4 and 8, across read mixes of 100%, 80%, 50% and 20%, with the remainder split evenly between insert and remove. Timing is per operation, so the percentiles below are measured rather than derived from a total.

Noise is worth flagging up front, because it matters more on this machine than I expected. Each configuration ran once, not averaged. Running the full sweep twice and comparing showed the lock free 8 thread 50/50 figure moving 23 percent between sweeps, fine grained at 2 threads moving 36 percent, and lock free at 1 thread on pure reads moving 73 percent. The pure read runs finish somewhere between 17 and 164 milliseconds, short enough that scheduling noise lands inside the measurement, and the shortest runs moved the most. Treat the large gaps below as real and anything under roughly 30 percent as unproven.

Throughput

![throughput vs thread count](charts/throughput_vs_threads.svg)

The mix is pinned at 50/50 for this chart, since that is where waiting on other threads actually costs something.

At one thread coarse_lock wins outright: 1.19M ops/sec, against 617k for lock_free and 473k for fine_grained. An uncontended mutex is cheap, cheaper than CAS retry loops plus an epoch check in on every call. With nothing competing, the simplest approach wins.

More threads flip that. coarse_lock slides to 594k at 2 threads and 521k at 8, below its own single thread number, because the threads now queue on one lock instead of doing work. lock_free climbs to 1.29M at 2 threads and peaks at 1.91M at 4. fine_grained climbs more gradually and finishes at 886k on 8 threads. At 8 threads with this mix, lock_free reaches 1.35M, ahead of fine_grained at 886k and coarse_lock at 521k.

![throughput vs read write mix](charts/throughput_vs_mix.svg)

Here the thread count holds at 8 while the mix varies. On pure reads coarse_lock leads at 4.29M, followed by lock_free at 2.90M and fine_grained at 2.44M. With no writers around, each read takes the lock briefly and nothing queues behind it.

Writes are where coarse_lock comes apart. At 80% reads it drops to 949k while lock_free holds 2.38M and fine_grained 1.60M. At 20% reads coarse_lock reaches 267k, lock_free 827k (3.1 times faster) and fine_grained 777k (2.9 times faster). Those last two are close enough that calling a winner between them would be reading too much into a single run.

Where it stops scaling

Two physical cores against an 8 thread run means asking for four times the hardware that exists. lock_free on pure reads goes 1.03M at 1 thread, 1.95M at 2, 2.98M at 4, then back down to 2.90M at 8, essentially flat past the 4 thread mark. There is no hardware left at that point, so the extra threads buy scheduling overhead and little else.

coarse_lock has a separate problem on top of that. Pure reads never need serialising for correctness, yet it peaks at 2 threads (5.89M), drops to 4.02M at 4, and lands at 4.29M on 8. Reads do not conflict with each other, but funnelling all of them through a single mutex means extra threads gain nothing.

Latency

![p99 latency vs read write mix](charts/p99_latency_vs_mix.svg)

Averages bury the bad cases, which is what the tail percentiles are for. At 8 threads and 20% reads, the heaviest write contention in the sweep, times in microseconds:

structure | avg | p50 | p99 | p999 | max
--- | --- | --- | --- | --- | ---
coarse_lock | 28.9 | 2.0 | 647.2 | 5032.3 | 27429.8
fine_grained | 6.4 | 2.4 | 12.0 | 121.1 | 51718.2
lock_free | 4.4 | 1.7 | 10.8 | 150.2 | 66463.7

coarse_lock's median of 2.0us sits well below its 28.9us average, which says most individual operations really are quick and the tail is dragging everything up. Its p99 hits 647.2us and its p999 reaches 5032.3us, over 2500 times its own median. lock_free has the best average and the best median. On this run fine_grained edges ahead at p999 (121.1us against 150.2us) while lock_free stays slightly better at p99 (10.8us against 12.0us), so the two are close at the tail rather than one sweeping it.

The max column looks wrong for all three, tens of milliseconds, far past p999 even for the well behaved ones. Since every structure shows it rather than just one, the operating system descheduling a thread explains it better than anything in the algorithms, and the machine was visibly under outside load while these ran.

Memory per node

Measured with sizeof() on this compiler:

Node, used by the sequential list and coarse lock, is 40 bytes. LockFreeNode is 40. FineGrainedNode is 56. A std::mutex is 8.

LockFreeNode measured 32 before the reclaimer moved to lock free retire lists, and stayed at 40 through the later bucket count fix, since that fix only changed how many buckets the reclaimer itself holds rather than anything stored per node. retire_link is the only added field, and it is the direct price of retiring a node without taking a lock.

Those figures cover the fixed part of each node only. None of them include the separately allocated next pointer array every node carries, which scales with node height in all three cases. fine_grained is the biggest because it holds a mutex, two atomic bools, and a std::vector whose begin, end and capacity fields cost more than a bare pointer would.

sizeof also leaves something out. Retired nodes sit through two epoch advances before the reclaimer frees them, so more memory is in flight at any moment than the live key count suggests. That is the deliberate cost of the design described in architecture_notes.md.

fine_grained never frees removed nodes at all, on purpose, so a long delete heavy run would keep growing. coarse_lock avoids that by wrapping the sequential list, which deletes properly on remove.

What I take from this

Coarse locking holds up fine, sometimes best, wherever contention is absent: a single thread, or many threads doing nothing but reading. Mix reads and writes across several threads and it comes apart, with the tail degrading faster than the throughput does.

Between fine grained locking and lock free, throughput landed closer than I expected on this hardware. Lock free clearly took the write heavy mixes at 80% and 20% reads. At 50/50 and on pure reads the two sat within noise of each other. Latency shows the difference more clearly, though even there the picture is mixed: lock free led on average, median and p99, while fine grained came out ahead at p999.

Two cores is enough to expose that pattern. It is not enough, and this machine was not quiet enough either, to say anything trustworthy about how these scale past four threads.
