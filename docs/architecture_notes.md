Architecture notes

How the lock free skip list works, and why it ended up built this way, including the parts I got wrong first.

The shape of the thing

A skip list is a sorted linked list with express lanes stacked on top. Every node sits on level 0, and a coin flip decides whether it also sits on level 1, then level 2, and so on. A search starts at the top level and drops down whenever the next key would overshoot, so most of the small steps get skipped.

    L3  head ------------------------------> 50 -----------> tail
    L2  head ---------> 20 ---------------> 50 -----------> tail
    L1  head ---------> 20 -------> 35 ---> 50 --> 70 ----> tail
    L0  head --> 10 --> 20 -> 25 -> 35 ---> 50 --> 60 -> 70 -> tail

Looking for 35 goes head, down to L1, right to 20, right to 35. Head and tail are real sentinel nodes rather than nullptr. That way no traversal has to special case the ends, and K never needs a "smallest possible" or "biggest possible" value invented for it.

Node layout and the mark bit

Each node carries a key, a value, its top level, and one next pointer per level. Those next pointers are not plain pointers. Each one is an atomic integer holding a real address plus one stolen bit, the lowest one, meaning the node is logically deleted. Heap addresses come back aligned, so bit 0 is always free to borrow.

Packing the flag into the pointer word is the whole trick. Deleting has to change two things at once: whether the node counts as gone, and where its predecessor points. If those live in separate variables, another thread eventually catches them mid update and sees them disagree. One word means one compare_exchange settles both.

Deletion runs in two stages. First the delete bit flips, and from that instant the key is gone as far as any searcher is concerned. Some time later, whichever thread happens to walk past splices the node out for real. The second stage can lag well behind the first, and it is usually a different thread that does it. That is how the algorithm is meant to behave, not a leak.

Insert, search, remove

search walks top down, steps over anything marked, and modifies nothing. Its traversal issues no compare_exchange at all. A thread's very first call does cost one CAS, because it has to register itself with the reclaimer, but that happens once per thread per list rather than once per search.

insert locates its position, then links the new node in at level 0 with a single compare_exchange. That one CAS is the moment the key becomes visible to everyone else. Higher levels get linked afterward, one at a time. Re-inserting a key that already exists does not edit the old node; it removes it and links a fresh one.

remove flips the delete bit from the node's top level down to level 1, then does level 0 last, since level 0 is what every other thread actually checks. Whichever thread wins the level 0 CAS is the one that gets true back, so two threads racing to delete the same key can only succeed once between them.

Complexity, and what the implementation adds to it

Search, insert and remove are all expected O(log n). The reason is the coin flip in random_level.hpp: with p = 0.5, about half the nodes reach level 1, a quarter reach level 2, and so on, so each level up roughly halves the number of candidates a descent has to consider. Nothing rebalances, and the bound is expected rather than worst case, because an unlucky run of coin flips can leave the upper levels sparse.

Two implementation details matter more than the asymptotic form here.

The first is that kMaxLevel is fixed at 16. Both find() and search() in the lock free version start their descent at kMaxLevel - 1 unconditionally, so every operation walks 16 levels regardless of how many keys are present. The sequential version does not do this; it tracks top_level_ and starts there instead. On a list holding a few hundred keys, the lock free version spends most of those 16 iterations following a single head to tail pointer at levels nobody occupies. Each one is a cheap atomic load, but it is a constant the sequential version does not pay. I left it that way because tracking a shared top level under concurrency would need its own synchronisation, and the atomic loads are cheaper than that would be.

The second is that the CAS retry loops make the worst case unbounded. A thread whose compare_exchange fails goes back and retries, and there is no bound on how many times that can happen. This is not a hidden stall: a failed CAS means some other thread succeeded, so the structure as a whole always moves forward. That is the lock free progress guarantee, and it is weaker than saying any individual call finishes in bounded time.

insert costs the expected O(log n) descent plus up to top_level + 1 compare_exchange operations to link the node in at each of its levels. remove marks the same number of pointers, and the physical unlinking is folded into whatever find() call passes by later, so it is paid for by a traversal that was happening anyway rather than by a separate pass.

Freeing nodes without crashing

Hazard pointers came first. Every thread publishes the exact pointer it is about to read so nobody frees it underneath. The bookkeeping turned out to be the problem: one entry per pointer, per step, on every traversal. I found three real bugs in that version, a stale successor pointer during retries, a mark bit getting cleared by a retry, and a registration race the first time a thread touched the list. Even after all three were fixed it still fell over under load.

Rather than keep hunting, I switched to epoch reclamation. A thread records the current epoch when it starts an operation and clears it when it finishes, once per call, nothing per pointer. Retired nodes land on a waiting list tagged with the epoch they died in. The epoch is only allowed to move forward when nobody checked in is still sitting on an older one. Two advances later, anything on that old list can go.

Those waiting lists began as a std::vector behind a mutex, which quietly wrecked the whole point. Both insert and remove reach retire(), so a thread descheduled while holding that mutex blocks everyone else, and the structure was not lock free at all. They are intrusive lock free stacks now. Retiring pushes with a CAS on the bucket head, and reclaiming takes the entire list in one exchange, so two threads can never come away holding the same node. That change cost one extra pointer per node, retire_link, which is why LockFreeNode grew from 32 bytes to 40.

new and delete sit outside the guarantee. The global allocator locks internally, so the honest version of the claim is that the algorithm and the reclamation are lock free, with allocation as the usual exception.

None of this is free. Hazard pointers only hold back the specific nodes a slow thread is touching. Epochs hold back every node retired since that thread checked in, including ones it will never look at, because there is no way to tell which is which. Stall a thread long enough and memory piles up in a way hazard pointers would have avoided. The operations here are all short, so I took the simpler scheme and accepted that.

The bug that was not a reclamation bug

Switching to epochs did not stop the failure, which proved it had never been a hazard pointer problem. The fault was in linking.

When insert fails to link a new node at some level and retries, it originally called the same general find() used everywhere else. But find() searches by key, and the node being linked already carries that key at whatever lower levels it finished linking. So the retry's own search could walk straight into the node it was still in the middle of linking, then hand back a predecessor and successor tangled up with that node's half finished state. The result was a node reachable from two different predecessors at the same level, later unlinked twice and freed twice.

find_predecessor_at_level fixed it. It is a single level search that treats the node being linked as invisible, so linking at one level became independent of that node's state at any other level. A test case that used to fail every single run then passed over a hundred times in a row.

The way that got confirmed is worth recording, because it nearly sent me the wrong way. Partway through, a PowerShell test loop insisted the fix failed 100% of the time, including on a trivial unrelated program containing no skip list code at all. The cause was reading Process.ExitCode straight after a timed WaitForExit, getting null back, and PowerShell treating null as not equal to zero. The fix had been working the entire time. If a Windows test loop ever claims every single run failed, including runs that could not possibly be affected by what changed, suspect the harness before the code.

The moved-from value bug

insert had a second problem. It built the new node inside the retry loop using std::move(value), so when the level 0 CAS lost a race, that node got deleted and the loop went around and moved the same value a second time. The second attempt then stored a moved-from value, which for std::string means an empty string.

Nothing caught this for a long time because every concurrent test used int values, and a moved-from int still holds its old value, so the corruption was invisible. One test did use strings, but it was single threaded, where the CAS never fails. insert now builds the node once and reuses it across retries, which is safe because a failed CAS never published it, so value moves exactly once. test_string_values_survive_insert_retries in test_concurrent_stress.cpp guards against a repeat. It uses a value type that records whether it was moved out of, with readers sampling while the writers run. Sampling live matters, since a bad value gets overwritten quickly and would not survive to a check at the end.

The bucket collision bug

The retire lists use 4 buckets, indexed by epoch modulo 4. Three would seem to be enough, given a node only needs 2 epochs to pass before it is safe to release, but three is wrong.

Freeing two epoch old garbage with 3 buckets means clearing bucket (g-2) mod 3 at the moment the epoch steps from g to g+1. Those two indexes, (g-2) mod 3 and (g+1) mod 3, are always the same slot, being exactly 3 apart in a 3 slot ring. So the bucket about to be swept is the same bucket a new retire() call would push into once the advance becomes visible. If a push lands inside that window, the sweep collects the fresh node along with the real garbage and frees it immediately, with none of its two epochs of protection. Any thread still mid traversal holding that node then reads freed memory.

I found this by working through the modulo arithmetic, not from a failing test. The window is only a few instructions wide, so it would not show up reliably under the stress tests in this repo. A test passing does not prove the arithmetic is right; it only proves nothing hit the window that time. Adding a fourth bucket, keeping the 2 epoch lag, leaves an empty slot of distance between whatever is being freed and whatever is in use. test_reclaimer_bucket_math_never_collides in test_memory_safety.cpp checks that spacing directly across a wide range of epoch values instead of waiting for timing to expose it.

sizeof(LockFreeNode) did not change from this fix. The extra bucket is one more array slot inside EpochReclaimer, so the cost lands per list instance rather than per node.

Why values never change after a node is published

A node's key and value freeze once it is linked and visible. Re-inserting a key marks the old node deleted and links a new one instead of editing anything in place.

The reason is search. It reads value with no lock and no protection beyond the epoch check in covering the call. Writing that field in place while another thread reads it is a plain data race, undefined behaviour rather than a theoretical worry. Immutable nodes remove the problem entirely. The cost is an extra allocation and an extra delete cycle every time a key gets updated.

The two benchmark baselines

coarse_lock_skiplist.hpp wraps the sequential list in a single mutex held for the whole call, so one thread does anything at a time. Being the obviously bad option is the point of it.

fine_grained_skiplist.hpp gives every node its own mutex, following the lazy skip list pattern. search takes no lock. insert and remove lock only the nodes they intend to change, and where several locks are needed at once they gather every node involved, sort by address, then lock in that order. Since both operations follow the same rule, neither can end up holding the lock the other one wants, which is what rules out deadlock. Removed nodes leak on purpose, since this exists as a comparison structure and not something to ship. Its unlocked search also reads key and value without an acquire against the publishing store, which is a data race I left alone for the same reason.

coarse_lock does not leak, because the sequential list underneath it deletes nodes properly on remove.

Memory ordering

Loads feeding a traversal decision use acquire. The compare_exchange calls that link or unlink a node use acq_rel, where the release half is what makes a freshly built node's fields visible to whoever later loads the pointer. Choosing uniformly and slightly conservatively beat hand tuning here, since on most hardware these compile to nearly identical instructions and being obviously correct was worth more.

relaxed appears in more than one place, so listing them is better than claiming a rule I do not actually follow. Writes to a node no other thread can reach yet use it, as does the approximate size counter, along with the destructor walks that only ever run single threaded, and the epoch counter read inside try_advance before the CAS re-checks it. The last one is the refresh of a linking node's own next pointer in insert. That is relaxed because the value being stored points at a node some other thread already published, so there is no new data needing a release to become visible.

One pair of operations in the reclaimer has to be seq_cst rather than acquire/release: a thread's store recording the epoch it is entering, and the scan deciding whether everyone has caught up. Picture a thread recording its epoch at the same instant another thread is working out whether something can be freed. Under acquire and release alone, both are allowed to see a stale view of the other, one believing it already published its epoch and the other believing nobody sits on the old one. Making both sides seq_cst rules that interleaving out.
