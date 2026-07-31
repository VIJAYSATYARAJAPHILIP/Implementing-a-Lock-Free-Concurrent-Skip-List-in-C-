Architecture notes

How the lock free skip list works, and why parts of it ended up the way they did.

Structure

A skip list is a sorted linked list with express lanes stacked on top. Every node sits on level 0. A coin flip decides whether it also sits on level 1, then level 2, and so on up. Searching starts at the top level and drops down whenever the next key would overshoot, which skips most of the small steps.

    L3  head ------------------------------> 50 -----------> tail
    L2  head ---------> 20 ---------------> 50 -----------> tail
    L1  head ---------> 20 -------> 35 ---> 50 --> 70 ----> tail
    L0  head --> 10 --> 20 -> 25 -> 35 ---> 50 --> 60 -> 70 -> tail

Looking for 35 goes head, down to L1, right to 20, right to 35.

Head and tail are real sentinel nodes. With nullptr at the ends, every traversal would need a null check before every dereference, and K would need some "smallest possible" and "biggest possible" value defined for it. Sentinels avoid both.

Node layout and the mark bit

Each node carries a key, a value, its top level, and one next pointer per level. Those next pointers are not plain pointers. Each is an atomic integer holding a real address plus one stolen bit, the lowest one, meaning the node is logically deleted. Heap addresses come back aligned, so bit 0 is always free.

Packing the flag into the pointer word is what makes the delete atomic. A delete changes two things: whether the node counts as gone, and where its predecessor points. Split those across two variables and another thread can catch them mid update, disagreeing with each other. One word means one compare_exchange settles both.

Deletion runs in two stages. First the delete bit flips, and from that instant the key is gone as far as any searcher is concerned. Later, whichever thread happens to walk past splices the node out for real. The second stage can lag well behind the first, and it is usually a different thread that does it.

A node on several levels has to be spliced out of each one before it can be freed, and different threads may handle different levels. pending_unlinks tracks that. It starts at the number of levels the node occupies and drops by one per level unlinked, in find() or find_predecessor_at_level(). Whichever thread takes it to zero hands the node to the reclaimer.

Insert, search, remove

search walks top down, steps over anything marked, and modifies nothing. Its traversal issues no compare_exchange. A thread's very first call does cost one CAS to register itself with the reclaimer, but that happens once per thread per list, so every search after the first is CAS free.

insert locates its position, then links the new node in at level 0 with a single compare_exchange. That one CAS is the moment the key becomes visible to everyone else. Higher levels get linked afterward, one at a time. Re-inserting an existing key does not edit the old node; it removes it and links a fresh one.

remove flips the delete bit from the node's top level down to level 1, then does level 0 last. Level 0 is what every other thread checks, so whichever thread wins that CAS is the one that gets true back. Two threads racing to delete the same key can only succeed once between them.

Complexity

Search, insert and remove are all expected O(log n). The coin flip in random_level.hpp is what produces it: with p = 0.5, about half the nodes reach level 1, a quarter reach level 2, and so on, so each level up roughly halves the candidates a descent has to consider. The bound is expected, not worst case. An unlucky run of coin flips can leave the upper levels sparse, and nothing rebalances to correct that.

Two implementation details matter more here than the asymptotic form.

kMaxLevel is fixed at 16. Both find() and search() in the lock free version begin their descent at kMaxLevel - 1 unconditionally, so every operation walks 16 levels no matter how many keys are present. The sequential version tracks top_level_ and starts there. On a list holding a few hundred keys, the lock free version spends most of those 16 iterations following a single head to tail pointer at levels nobody occupies. Each is a cheap atomic load, but the sequential version does not pay it at all. Tracking a shared top level under concurrency would need synchronisation of its own, and the atomic loads cost less than that would.

The CAS retry loops leave the worst case unbounded. A thread whose compare_exchange fails goes back and retries, with no bound on how many times that can happen. This is not a hidden stall: a failed CAS means some other thread succeeded, so the structure always moves forward as a whole. That is what the lock free guarantee covers, and it is weaker than a bound on any individual call.

insert costs the expected O(log n) descent plus up to top_level + 1 compare_exchange operations to link the node at each of its levels. remove marks the same number of pointers. Its physical unlinking is folded into whatever find() call passes by later, so a traversal that was happening anyway absorbs that work.

Memory reclamation

Hazard pointers came first. Every thread publishes the exact pointer it is about to read so nobody frees it underneath. The bookkeeping is where it went wrong: one entry per pointer, per step, on every traversal. I found three real bugs in that version, a stale successor pointer during retries, a mark bit getting cleared by a retry, and a registration race the first time a thread touched the list. All three got fixed and it still fell over under load.

I switched to epoch reclamation. A thread records the current epoch when it starts an operation and clears it when it finishes, once per call, nothing per pointer. Retired nodes land on a waiting list tagged with the epoch they died in. The epoch may only move forward when nobody checked in is still sitting on an older one. Two advances later, anything on that old list can go.

Those waiting lists began as a std::vector behind a mutex, which broke the lock free property outright. Both insert and remove reach retire(), so a thread descheduled while holding that mutex blocks everyone else. They are intrusive lock free stacks now. Retiring pushes with a CAS on the bucket head, and reclaiming takes the entire list in one exchange, so two threads can never come away holding the same node. The change cost one extra pointer per node, retire_link, taking LockFreeNode from 32 bytes to 40.

new and delete sit outside the guarantee, since the global allocator locks internally. So the accurate claim is that the algorithm and the reclamation are lock free, with allocation as the usual exception.

The scheme has a cost. Hazard pointers hold back only the specific nodes a slow thread is touching. Epochs hold back every node retired since that thread checked in, including ones it will never look at, because there is no way to tell which is which. Stall a thread long enough and memory piles up in a way hazard pointers would have avoided. Operations here are all short, so I took the simpler scheme.

Level linking during insert retries

Switching to epochs did not stop the failure that hazard pointers had been showing, which located the fault in linking instead of reclamation.

When insert fails to link a new node at some level and retries, it originally called the same general find() used everywhere else. find() searches by key, and the node being linked already carries that key at whatever lower levels it finished linking. So the retry's own search could walk straight into the node it was still linking, then return a predecessor and successor entangled with that node's half finished state. The result was a node reachable from two different predecessors at the same level, later unlinked twice and freed twice.

find_predecessor_at_level replaced that call. It searches a single level and treats the node being linked as invisible, so linking at one level no longer depends on that node's state at any other level. A test case that had failed every run then passed over a hundred times consecutively.

Value handling during insert retries

insert also mishandled its value argument. It built the new node inside the retry loop with std::move(value), so a lost level 0 CAS deleted that node and sent the loop around to move the same value a second time. The second attempt stored a moved-from value, which for std::string means an empty string.

Every concurrent test used int values, and a moved-from int still holds its old value, so nothing detected this for a long time. One test did use strings, but single threaded, where the CAS never fails.

insert now builds the node once and reuses it across retries. A failed CAS never published it, so reuse is safe, and value moves exactly once. test_string_values_survive_insert_retries in test_concurrent_stress.cpp covers it, using a value type that records whether it was moved out of, with readers sampling while writers run. Sampling live matters here, since a bad value gets overwritten quickly and would not survive to a check at the end.

Retire bucket indexing

The retire lists use 4 buckets, indexed by epoch modulo 4. Three buckets would seem sufficient, given a node needs 2 epochs to pass before release, but three is wrong.

Freeing two epoch old garbage with 3 buckets means clearing bucket (g-2) mod 3 at the moment the epoch steps from g to g+1. Those two indexes are always the same slot, being exactly 3 apart in a 3 slot ring. So the bucket about to be swept is the same bucket a new retire() call would push into once the advance becomes visible. A push landing inside that window gets collected along with the real garbage and freed immediately, with none of its two epochs of protection. Any thread still mid traversal holding that node then reads freed memory.

The modulo arithmetic is how I found this, since the window is only a few instructions wide and would not show up reliably under the stress tests here. Adding a fourth bucket, keeping the 2 epoch lag, leaves an empty slot of distance between whatever is being freed and whatever is in use. test_reclaimer_bucket_math_never_collides in test_memory_safety.cpp checks that spacing across a wide range of epoch values.

sizeof(LockFreeNode) is unaffected by this fix. The extra bucket is one more array slot inside EpochReclaimer, so it costs one slot per list instance.

Node immutability

A node's key and value freeze once it is linked and visible. Re-inserting a key marks the old node deleted and links a new one.

search is the reason. It reads value with no lock and no protection beyond the epoch check in covering the call. Writing that field in place while another thread reads it is a data race, which makes it undefined behaviour. Immutable nodes eliminate the problem. The cost is an extra allocation and an extra delete cycle every time a key gets updated.

The fine grained lock baseline follows the same rule for the same reason.

Benchmark baselines

coarse_lock_skiplist.hpp wraps the sequential list in a single mutex held for the whole call, so one thread does anything at a time. It exists to be the obviously bad option.

fine_grained_skiplist.hpp gives every node its own mutex, following the lazy skip list pattern. search takes no lock. insert and remove lock only the nodes they intend to change, and where several locks are needed at once they gather every node involved, sort by address, then lock in that order. Both operations follow the same rule, so neither can end up holding the lock the other one wants, which is what rules out deadlock.

Two deliberate compromises in that baseline: removed nodes are never freed, and its unlocked search reads key and value without an acquire against the publishing store, which is a data race. Both were acceptable because the structure exists only as a comparison point.

coarse_lock does not leak. The sequential list underneath it deletes nodes properly on remove.

Memory ordering

Loads feeding a traversal decision use acquire. The compare_exchange calls that link or unlink a node use acq_rel, where the release half makes a freshly built node's fields visible to whoever later loads the pointer. The choice is uniform and slightly conservative. On most hardware these compile to nearly identical instructions, so being obviously correct was worth more than tuning.

relaxed appears in several places, so here is the full list. Writes to a node no other thread can reach yet. The approximate size counter. The destructor walks, which only ever run single threaded. The epoch counter read inside try_advance, before the CAS re-checks it. And the refresh of a linking node's own next pointer in insert, which is relaxed because the value being stored points at a node some other thread already published, leaving no new data that needs a release to become visible.

One pair of operations in the reclaimer needs seq_cst: a thread's store recording the epoch it is entering, and the scan deciding whether everyone has caught up. Picture a thread recording its epoch at the same instant another thread works out whether something can be freed. Under acquire and release alone, both are allowed to see a stale view of the other, one believing it already published its epoch and the other believing nobody sits on the old one. seq_cst on both sides rules that interleaving out.
