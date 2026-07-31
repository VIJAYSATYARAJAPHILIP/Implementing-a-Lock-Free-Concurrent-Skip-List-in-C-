Performance report

Numbers here all come from one run of bench/benchmark_main.cpp on my machine, saved in results/benchmark_results.csv. Nothing is estimated.

I measured these after rewriting the reclaimer to use lock free retire lists, a change that made each node 8 bytes bigger, so they will not line up with earlier runs of this project.

Hardware is an Intel Core i3-7020U: 2 physical cores, 4 logical processors. Keep that in mind reading the thread counts, because an 8 thread run has nowhere near 8 way real parallelism available to it.

Setup: three structures compared, coarse_lock with one mutex around everything, fine_grained with one mutex per node, and lock_free, the actual project. Each gets prefilled with 20000 inserts of random keys drawn from a range of 50000, so somewhere around 16 to 17 thousand distinct keys actually land. Then 50000 operations per thread, at thread counts 1, 2, 4 and 8, across read mixes of 100%, 80%, 50% and 20%, with the remainder split evenly between insert and remove. Timing happens per operation, so the percentiles below are measured rather than derived from a total.

Noise deserves a warning up front, since it matters more on this box than I expected. Each configuration ran once, not averaged. Running the full sweep twice and comparing showed the lock free 8 thread 50/50 figure moving 23 percent between sweeps, fine grained at 2 threads moving 36 percent, and lock free at 1 thread on pure reads moving 73 percent. Pure read runs finish somewhere between 17 and 164 milliseconds, short enough that scheduling noise lands squarely inside the measurement, and the shortest runs moved worst. Treat the large gaps below as real and anything under roughly 30 percent as unproven.

Throughput

![throughput vs thread count](charts/throughput_vs_threads.svg)

Mix is pinned at 50/50 for this chart, since that is where waiting on other threads costs something real.

One thread favours coarse_lock outright: 1.19M ops/sec, against 617k for lock_free and 473k for fine_grained. An uncontended mutex is cheap, cheaper than CAS retry loops plus an epoch check in on every single call. Nothing is competing, so the simplest thing wins.

More threads flip it. coarse_lock slides to 594k at 2 threads and 521k at 8, below its own single thread number, because the threads now queue on one lock instead of doing work. lock_free climbs to 1.29M at 2 threads and tops out at 1.91M at 4. fine_grained climbs more gradually and finishes at 886k on 8 threads. Across 8 threads at this mix, lock_free (1.35M) sits clearly ahead of fine_grained (886k) and coarse_lock (521k).

![throughput vs read write mix](charts/throughput_vs_mix.svg)

Thread count holds at 8 here while the mix varies. Pure reads put coarse_lock in front at 4.29M, then lock_free at 2.90M and fine_grained at 2.44M. Every read takes the lock briefly and nothing queues behind it when there are no writers around.

Writes are where coarse_lock comes apart. 80% reads already drops it to 949k while lock_free holds 2.38M and fine_grained 1.60M. Push to 20% reads and coarse_lock reaches 267k, lock_free 827k (3.1 times faster), fine_grained 777k (2.9 times faster). Those last two land close enough that calling a winner between them would be overreading a single run.

Where it stops scaling

Two physical cores against an 8 thread run means asking for four times the hardware that exists. lock_free on pure reads goes 1.03M at 1 thread, 1.95M at 2, 2.98M at 4, then back down to 2.90M at 8, flat past the 4 thread mark. No hardware remains at that point, so extra threads buy scheduling overhead and not much else.

coarse_lock carries a separate problem on top. Pure reads never need serialising for correctness, yet it peaks at 2 threads (5.89M), drops to 4.02M at 4, and lands at 4.29M on 8. Reads do not conflict with one another; funnelling all of them through a single mutex anyway means additional threads gain nothing.

Latency

![p99 latency vs read write mix](charts/p99_latency_vs_mix.svg)

Averages bury the bad cases, which is what tail percentiles exist for. Running 8 threads at 20% reads, the heaviest write contention in the sweep, in microseconds:

structure | avg | p50 | p99 | p999 | max
--- | --- | --- | --- | --- | ---
coarse_lock | 28.9 | 2.0 | 647.2 | 5032.3 | 27429.8
fine_grained | 6.4 | 2.4 | 12.0 | 121.1 | 51718.2
lock_free | 4.4 | 1.7 | 10.8 | 150.2 | 66463.7

Look at coarse_lock's median of 2.0us next to its 28.9us average. Most individual operations really are quick; the tail drags everything up. p99 hits 647.2us and p999 reaches 5032.3us, over 2500 times its own median. lock_free takes the best average and the best median. On this run fine_grained edges ahead at p999 (121.1us against 150.2us) while lock_free stays slightly better at p99 (10.8us against 12.0us), leaving the two close at the tail rather than one sweeping it.

That max column looks wrong for all three, tens of milliseconds, far past p999 even for the well behaved ones. Since every structure shows it and not just one, the operating system descheduling a thread explains it far better than anything in the algorithms, and the machine was visibly under outside load while these ran.

Memory per node

Measured with sizeof() on this compiler:

Node, used by the sequential list and coarse lock, is 40 bytes. LockFreeNode is 40. FineGrainedNode is 56. A std::mutex is 8.

LockFreeNode measured 32 before the reclaimer moved to lock free retire lists, and stayed at 40 through the later bucket count fix, since that fix only altered how many buckets the reclaimer itself holds rather than anything stored per node. retire_link remains the sole added field, and remains the direct price of retiring a node without a lock.

Those figures cover fixed parts only. Neither includes the separately allocated next pointer array every node carries, which scales with node height in all three cases. fine_grained runs biggest because it holds a mutex, two atomic bools, and a std::vector whose begin/end/capacity fields cost more than a bare pointer would.

sizeof leaves things out, though. Retired nodes sit through two epoch advances before the reclaimer frees them, putting more memory in flight at any moment than the live key count suggests. That is the deliberate cost of the design described in architecture_notes.md.

fine_grained also never frees removed nodes, on purpose, so a long delete heavy run would keep growing. coarse_lock avoids that entirely by wrapping the sequential list, which deletes properly on remove.

What I take from this

Coarse locking holds up fine, sometimes fastest, wherever contention is absent: a single thread, or many threads doing nothing but reading. Mix reads and writes across several threads and it comes apart, with the tail degrading faster than the throughput does.

Between fine grained locking and lock free, throughput landed closer than I expected on this hardware. Lock free clearly took the write heavy mixes at 80% and 20% reads. At 50/50 and on pure reads the two sat within noise of each other. Latency is where the difference actually shows, though even there the picture is mixed: lock free led on average, median and p99, while fine grained came out ahead at p999.

Two cores is enough to expose that pattern. It is not enough, and this machine was not quiet enough either, to say anything trustworthy about how these scale past four threads.
