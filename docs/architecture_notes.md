Architecture notes

This document describes how the lock-free skip list works and explains the main implementation choices.

Structure

A skip list is a sorted linked list with additional levels that act as express lanes. Every node is on level 0. A random coin flip determines whether it is also added to level 1, level 2, and so on. A search starts at the highest level and moves down when the next key would be greater than the target.

    L3  head ------------------------------> 50 -----------> tail
    L2  head ---------> 20 ---------------> 50 -----------> tail
    L1  head ---------> 20 -------> 35 ---> 50 --> 70 ----> tail
    L0  head --> 10 --> 20 -> 25 -> 35 ---> 50 --> 60 -> 70 -> tail

For example, a search for 35 moves from the head to level 1, then moves right from 20 to 35.

The head and tail are sentinel nodes. Without them, every traversal would need to check for `nullptr` before dereferencing a pointer, and the key type would need special minimum and maximum values. The sentinels avoid both requirements.

Node layout and the mark bit

Each node stores a key, a value, its top level, and one next pointer for each level. The next pointers are atomic integers that store an address and use the lowest bit as a logical-deletion flag. Heap addresses are aligned, so this bit is available for that purpose.

Packing the flag into the pointer word allows deletion to update the pointer and mark together. If these states were stored in separate variables, another thread could observe them at different times. A single atomic word lets one `compare_exchange` update the relevant state.

Deletion has two stages. First, the delete bit is set, so searches treat the key as absent. Later, a traversal physically unlinks the node. The physical unlink may be performed by a different thread.

A node must be unlinked from every level before it can be freed. Different threads may unlink different levels, so `pending_unlinks` tracks the remaining levels. It starts at the number of levels used by the node and decreases after each level is unlinked by `find()` or `find_predecessor_at_level()`. The thread that reduces it to zero passes the node to the reclaimer.

Insert, search, remove

`search` traverses the levels from top to bottom, skips marked nodes, and does not modify the list. The first operation from a thread may use a CAS to register the thread with the reclaimer. Later searches by that thread do not need this registration step.

`insert` locates the correct position and links the new node at level 0 with a `compare_exchange`. This successful operation makes the key visible to other threads. The higher levels are linked afterward. Re-inserting an existing key removes the old node and links a new node instead of changing the old value in place.

`remove` sets the delete bit from the node's highest level down to level 1, then processes level 0 last. Level 0 determines whether the key is present, so only the thread that successfully marks level 0 reports success. Two concurrent removals of the same key therefore cannot both succeed.

Complexity

Search, insert and remove are all expected O(log n). The coin flip in random_level.hpp is what produces it: with p = 0.5, about half the nodes reach level 1, a quarter reach level 2, and so on, so each level up roughly halves the candidates a descent has to consider. The bound is expected, not worst case. An unlucky run of coin flips can leave the upper levels sparse, and nothing rebalances to correct that.

Two implementation details matter more here than the asymptotic form.

kMaxLevel is fixed at 16. Both find() and search() in the lock free version begin their descent at kMaxLevel - 1 unconditionally, so every operation walks 16 levels no matter how many keys are present. The sequential version tracks top*level* and starts there. On a list holding a few hundred keys, the lock free version spends most of those 16 iterations following a single head to tail pointer at levels nobody occupies. Each is a cheap atomic load, but the sequential version does not pay it at all. Tracking a shared top level under concurrency would need synchronisation of its own, and the atomic loads cost less than that would.

The CAS retry loops have no fixed worst-case bound. A thread retries when its `compare_exchange` fails. A failed CAS means that another thread changed the structure, so the data structure as a whole continues to make progress. This is the lock-free guarantee; it does not guarantee a fixed completion time for each individual operation.

insert costs the expected O(log n) descent plus up to top_level + 1 compare_exchange operations to link the node at each of its levels. remove marks the same number of pointers. Its physical unlinking is folded into whatever find() call passes by later, so a traversal that was happening anyway absorbs that work.

Memory reclamation

The first reclamation approach used hazard pointers. Each thread published the pointer it was about to read, preventing that node from being freed during the read. The approach required repeated pointer bookkeeping during traversal. [ADD YOUR OWN EXPLANATION: Describe any hazard-pointer bugs you personally reproduced, or remove this paragraph if you did not implement that version.]

The implementation uses epoch reclamation. A thread records the current epoch when it starts an operation and clears the record when the operation finishes. Retired nodes are placed on a list tagged with the epoch in which they were removed. The epoch advances only when active threads have moved past the older epoch. After two advances, nodes in the old list can be freed.

The retire lists use intrusive lock-free stacks rather than a vector protected by a mutex. Retiring a node pushes it onto a bucket with a CAS. Reclamation takes the complete list with one atomic exchange, so two threads cannot reclaim the same list. The `retire_link` field adds one pointer to each `LockFreeNode`, increasing its size from 32 to 40 bytes in the measured build. [ADD YOUR OWN EXPLANATION: Confirm these sizes with your compiler.]

new and delete sit outside the guarantee, since the global allocator locks internally. So the accurate claim is that the algorithm and the reclamation are lock free, with allocation as the usual exception.

Epoch reclamation also has a cost. Hazard pointers protect only the nodes that a thread is currently using. Epoch reclamation can delay all nodes retired after a slow thread entered its epoch, even if that thread will never access those nodes. This can temporarily increase memory usage, but it avoids per-pointer hazard bookkeeping.

Level linking during insert retries

Changing the reclamation method would not fix an error in the level-linking logic. The level-linking code therefore needs its own retry handling.

When insert fails to link a new node at some level and retries, it originally called the same general find() used everywhere else. find() searches by key, and the node being linked already carries that key at whatever lower levels it finished linking. So the retry's own search could walk straight into the node it was still linking, then return a predecessor and successor entangled with that node's half finished state. The result was a node reachable from two different predecessors at the same level, later unlinked twice and freed twice.

`find_predecessor_at_level` handles this retry by searching only one level and treating the node being linked as invisible. Linking one level therefore does not depend on the node's state at another level. [ADD YOUR OWN EXPLANATION: Report the number of repeated test runs only if you actually performed them.]

Value handling during insert retries

insert also mishandled its value argument. It built the new node inside the retry loop with std::move(value), so a lost level 0 CAS deleted that node and sent the loop around to move the same value a second time. The second attempt stored a moved-from value, which for std::string means an empty string.

If the value type is an integer, this problem may be difficult to detect because moving an integer does not change its value. A string-based test is more useful because a moved-from string may be empty after the failed attempt.

`insert` builds the node once and reuses it across retries. A failed CAS did not publish the node, so it can be reused and the value is moved only once. `test_string_values_survive_insert_retries` checks this behavior with a value type that records moves while readers and writers run concurrently.

Retire bucket indexing

The retire lists use 4 buckets, indexed by epoch modulo 4. Three buckets would seem sufficient, given a node needs 2 epochs to pass before release, but three is wrong.

Freeing two epoch old garbage with 3 buckets means clearing bucket (g-2) mod 3 at the moment the epoch steps from g to g+1. Those two indexes are always the same slot, being exactly 3 apart in a 3 slot ring. So the bucket about to be swept is the same bucket a new retire() call would push into once the advance becomes visible. A push landing inside that window gets collected along with the real garbage and freed immediately, with none of its two epochs of protection. Any thread still mid traversal holding that node then reads freed memory.

The fourth bucket leaves an unused slot between the entries being freed and the entries still protected by the epoch delay. `test_reclaimer_bucket_math_never_collides` checks this spacing across a range of epoch values. [ADD YOUR OWN EXPLANATION: Describe how you discovered this issue only if you personally investigated it.]

sizeof(LockFreeNode) is unaffected by this fix. The extra bucket is one more array slot inside EpochReclaimer, so it costs one slot per list instance.

Node immutability

A node's key and value freeze once it is linked and visible. Re-inserting a key marks the old node deleted and links a new one.

search is the reason. It reads value with no lock and no protection beyond the epoch check in covering the call. Writing that field in place while another thread reads it is a data race, which makes it undefined behaviour. Immutable nodes eliminate the problem. The cost is an extra allocation and an extra delete cycle every time a key gets updated.

The fine grained lock baseline follows the same rule for the same reason.

Benchmark baselines

`coarse_lock_skiplist.hpp` wraps the sequential list in one mutex held for the whole operation. It provides a simple coarse-lock baseline.

fine_grained_skiplist.hpp gives every node its own mutex, following the lazy skip list pattern. search takes no lock. insert and remove lock only the nodes they intend to change, and where several locks are needed at once they gather every node involved, sort by address, then lock in that order. Both operations follow the same rule, so neither can end up holding the lock the other one wants, which is what rules out deadlock.

This baseline has two limitations: removed nodes are not freed, and its unlocked search reads the key and value without an acquire operation that matches the publishing store. These issues are documented because this structure is used only as a comparison baseline.

coarse_lock does not leak. The sequential list underneath it deletes nodes properly on remove.

Memory ordering

Loads used for traversal decisions use acquire ordering. The `compare_exchange` operations that link or unlink nodes use acquire-release ordering. The release part makes a newly initialized node visible to a thread that later loads its pointer. The ordering is slightly conservative, but it keeps the synchronization rules consistent.

relaxed appears in several places, so here is the full list. Writes to a node no other thread can reach yet. The approximate size counter. The destructor walks, which only ever run single threaded. The epoch counter read inside try_advance, before the CAS re-checks it. And the refresh of a linking node's own next pointer in insert, which is relaxed because the value being stored points at a node some other thread already published, leaving no new data that needs a release to become visible.

One pair of operations in the reclaimer uses sequential consistency: the store that records a thread entering an epoch and the scan that checks whether all threads have advanced. With only acquire and release ordering, the two operations could observe stale information about each other. Sequential consistency prevents that ordering of events.
