Architecture notes

How the lock free skip list works and why it ended up built this way, including the parts I got wrong first.

The shape of the thing

A skip list is a sorted linked list with extra express lanes on top. A node lives on level 0 and, with a coin flip each time, maybe a few levels above that. Searching starts at the top level and drops down whenever the next key is too big, so most of the small steps get skipped.

    L3  head ------------------------------> 50 -----------> tail
    L2  head ---------> 20 ---------------> 50 -----------> tail
    L1  head ---------> 20 -------> 35 ---> 50 --> 70 ----> tail
    L0  head --> 10 --> 20 -> 25 -> 35 ---> 50 --> 60 -> 70 -> tail

Looking for 35 goes head, down to L1, right to 20, right to 35. Head and tail are real sentinel nodes rather than nullptr, which means no traversal ever has to special case the ends, and K never needs a "smallest possible" or "biggest possible" value.

Node layout and the mark bit

Each node holds a key, a value, its top level, and one next pointer per level. The next pointers are not plain pointers. Each one is an atomic integer holding a real address plus one stolen bit, the lowest one, meaning "this node is logically deleted". Heap addresses are always aligned, so that bit is free.

Packing the flag into the pointer word is the whole trick. A delete has to change both "am I deleted" and "where do I point" as one step. Two separate variables could be updated one at a time and another thread would catch them out of sync. One word means one compare_exchange does both.

Deleting happens in two stages. First the delete bit gets flipped, and from that moment the key is gone as far as any searcher is concerned. Later, whichever thread happens to walk past splices the node out for real. That second stage can happen much later, and usually by a different thread than the one that did the delete. That is normal for this algorithm, not a leak.

Insert, search, remove

search walks top down, steps over anything marked, and changes nothing in the list. The traversal itself uses no compare_exchange, though a thread's very first call registers it with the reclaimer, which does one CAS.

insert finds its spot, links the new node in at level 0 with one compare_exchange, and that single CAS is the moment the key becomes real. Higher levels get linked after, one at a time. Inserting a key that already exists does not edit the old node, it removes it and links a fresh one.

remove flips the delete bit from the top level down to level 1, then level 0 last, because level 0 is what everyone else checks. Whoever wins the level 0 CAS is the one thread that gets true back, so racing deletes of the same key can only succeed once.

Freeing nodes without crashing

I started with hazard pointers, where every thread publishes the exact pointer it is about to read so nobody frees it underneath. The bookkeeping is fiddly, one entry per pointer per step of every traversal, and I found three real bugs in my version: a stale successor pointer during retries, a mark bit getting cleared by a retry, and a registration race the first time a thread touched the list. After fixing all three it still failed under load.

Rather than keep hunting, I switched to epoch reclamation. A thread just records the current epoch when it starts an operation and clears it when done, once per call instead of once per pointer. Retired nodes go on a waiting list tagged with the epoch. The epoch only moves forward when nobody checked in is still on an older one, and after two advances anything on that old list is safe to free.

The waiting lists started out as a std::vector guarded by a mutex, which quietly broke the whole point: insert and remove both reach retire(), so a thread descheduled while holding that mutex would block everyone else, and the structure was not lock free after all. They are intrusive lock free stacks now. A retire pushes with a CAS on the bucket head, and reclaiming takes the whole list in one exchange so two threads can never get the same node. That costs one extra pointer per node, retire_link, which is why LockFreeNode is 40 bytes instead of 32.

What is left outside the guarantee is new and delete. The global allocator locks internally, so the honest claim is that the algorithm and the reclamation are lock free, and allocation is the usual exception.

That is a real trade off and not a free win. Hazard pointers only hold back the specific nodes a slow thread touches. Epochs hold back everything retired since that thread checked in, including nodes it will never look at, because there is no way to know which. If a thread stalled for a long time, memory would pile up in a way hazard pointers would avoid. Every operation here is short, so I took the simpler scheme.

The bug that was not a reclamation bug

The same failure kept happening after the switch, which proved it had never been a hazard pointer problem. The actual bug was in linking.

When insert fails to link a new node at some level and retries, it originally called the same general find() used everywhere else. But find() searches by key, and the node being linked already carries that key at the lower levels it has finished linking. So the retry's own search could walk straight into the node it was in the middle of linking and hand back a predecessor and successor tangled up with that node's half finished state. The result was a node reachable from two different predecessors at the same level, which later got unlinked twice and freed twice.

The fix was find_predecessor_at_level, a single level search that treats the node being linked as invisible. Linking at one level is then completely independent of that node's state at other levels. The test case that used to fail every run passed over a hundred times after.

One thing worth writing down about how that got confirmed. Partway through, a PowerShell test loop told me the fix failed 100% of the time, including on an unrelated trivial program with no skip list code in it. The cause was reading Process.ExitCode right after a timed WaitForExit, getting null, and PowerShell treating null as not equal to zero. The fix had been working the whole time. If a Windows test loop ever reports every single run failing, including runs that could not possibly be affected, suspect the harness first.

The moved-from value bug

The other real bug was in insert(). It built the new node inside the retry loop with std::move(value), so when the level 0 CAS lost a race, the node was deleted and the loop went round again and moved the same value a second time. The second attempt stored a moved-from value, which for std::string means an empty string.

Nothing caught this for a long time because every concurrent test used int values, and a moved-from int still holds its old value. The one test using strings was single threaded, so its CAS never failed. Now insert() builds the node once and reuses it across retries, since a failed CAS never published it, so value is moved exactly once. test_string_values_survive_insert_retries in test_concurrent_stress.cpp uses a value type that records whether it was moved out of, with readers sampling while writers run, because a bad value gets overwritten quickly and would not survive to a check at the end.

The bucket collision bug

The lock free retire lists use 4 buckets, indexed by epoch number modulo 4, not 3. There is a real reason for that specific number.

A retired node needs 2 epochs to pass before it is safe to free. With 3 buckets, freeing "2 epochs old" garbage means freeing bucket (g-2) mod 3 right as the epoch moves from g to g+1. But (g-2) mod 3 and (g+1) mod 3 are always the same slot, since they are exactly 3 apart and there are only 3 buckets. That means the bucket being swept for old garbage is the exact same bucket a brand new retire() call would push into right after the epoch advance becomes visible. If that push happens in the small window before the sweep runs, the sweep grabs the fresh node along with the old garbage and frees it immediately, no epochs of safety at all. Any thread still mid traversal with a pointer to that fresh node would then be reading freed memory.

I found this by working through the modulo arithmetic on the bucket index, not from a test failing. The window is only a few instructions wide, so it would not show up reliably under the stress tests here, which is exactly why it is worth writing down: absence of a test failure does not mean the arithmetic is right. Four buckets with the same 2 epoch lag puts one empty slot of distance between the bucket being freed and anything currently in use, and there is a small deterministic test in test_memory_safety.cpp, test_reclaimer_bucket_math_never_collides, that checks this directly for a wide range of epoch values instead of relying on timing to catch it.

sizeof(LockFreeNode) did not change from this fix. The extra bucket is one more array slot inside EpochReclaimer itself, a cost per list instance, not per node.

Why values never change after a node is published

Once a node is linked and visible, its key and value are fixed. Re-inserting a key marks the old node deleted and links a new one instead of editing in place.

This matters because search reads value with no lock and no protection beyond the epoch check in for the call. An in place write while another thread reads the same field is a plain data race, which is undefined behaviour, not just theoretically risky. Immutable nodes remove that whole problem. The cost is an extra allocation and an extra delete every time a key is updated.

The two benchmark baselines

coarse_lock_skiplist.hpp wraps the sequential list in one mutex held for the entire call. Only one thread does anything at a time. It is meant to be the bad one.

fine_grained_skiplist.hpp gives every node its own mutex, the lazy skip list pattern. search takes no lock. insert and remove lock only the nodes they change, and when several locks are needed they collect every node involved, sort by address, and lock in that order. Both operations follow the same rule, so two of them can never end up each holding the lock the other wants. That is what rules out deadlock here. It also uses the same immutable node idea, for the same reason, and it leaks removed nodes on purpose since it only exists to be compared against. Its unlocked search reads key and value without an acquire on the publishing store, which is a data race I left alone because this structure is a benchmark baseline and not something to ship.

coarse_lock does not leak, since the sequential list it wraps deletes nodes properly on remove.

Memory ordering

Loads that a traversal decision depends on are acquire, and the compare_exchange calls that link or unlink a node are acq_rel, where the release half is what makes a freshly built node's fields visible to whoever later loads the pointer. It is a uniform, slightly conservative choice rather than a tuned one, since on most hardware these compile to nearly the same instructions and being obviously correct was worth more.

relaxed does show up in more than one place, so it is worth being specific rather than claiming a rule I do not follow. It is used for writes to a node no other thread can reach yet, for the approximate size counter, for the destructor walks that only run single threaded, for reading the epoch counter inside try_advance before the CAS re-checks it, and for the refresh of a linking node's own next pointer in insert. That last one is relaxed because the value being stored is a pointer to a node some other thread already published, so there is no new data needing a release to become visible.

The reclaimer needs one pair of operations to be seq_cst instead: a thread's "I am at epoch G" store, and the scan that checks whether everyone is caught up. Picture a thread recording its epoch just as another thread decides whether something is safe to free. With only acquire and release, both can see a stale view of the other, one believing it already published its epoch and the other believing nobody is on the old one. seq_cst on both sides rules that out.
