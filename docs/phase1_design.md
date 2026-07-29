Phase 1 Design Notes

This is just design, no code yet. I am writing down folder layout, file jobs, class and function list, and some ascii pictures so i know what i am building before i touch c++.

Folder layout

concurrent_lockfree_skiplist is the root folder.

Inside it, include folder, and inside that a skiplist folder, holding node.hpp, random_level.hpp, hazard_pointer.hpp, lockfree_skiplist.hpp, sequential_skiplist.hpp.

Then a tests folder with test_sequential.cpp, test_lockfree_basic.cpp, test_concurrent_stress.cpp, test_memory_safety.cpp.

Then a bench folder with workload.hpp, timer.hpp, coarse_lock_skiplist.hpp, fine_grained_skiplist.hpp, benchmark_main.cpp.

Then a docs folder with phase1_design.md which is this file, and later architecture_notes.md and performance_report.md.

Then a results folder, empty for now, this is where csv files from benchmark runs go later.

Then at root level, CMakeLists.txt and README.md.

Why this layout. I keep skip list code in include folder as headers because it is template code, key type and value type can change, and template code in c++ mostly needs to live in header files. tests and bench are separate folders so it stays clear what is testing correctness and what is measuring speed. results folder is just for raw numbers so the report writing later can read real csv files and not make up numbers.

File by file, what each one does

node.hpp has the Node struct, just one struct. It holds key, value, height of the node meaning how many levels it lives on, and an array of atomic next pointers, one pointer per level. This is also where the mark bit trick is, explained more below in the diagram part.

random_level.hpp is a small class that picks random height for a new node when we insert it. Its only job is to give back a level number. Used by both sequential and lock free skip list so the coin flip code is not repeated twice.

sequential_skiplist.hpp is the phase 2 file. Single thread version, no need for real atomics or CAS loops yet, just to get the skip list logic correct before adding the concurrency part.

hazard_pointer.hpp is the phase 4 file. This is the memory safety system. It keeps a small fixed array of hazard slots per thread, and a retire list per thread of nodes that are waiting to be freed. Its only job is dont let thread A delete a node that thread B is still reading.

lockfree_skiplist.hpp is the phase 3 and phase 4 file. This is the real lock free version. Uses compare_exchange for insert, delete, and uses hazard_pointer.hpp to free memory safely.

coarse_lock_skiplist.hpp is phase 6, only for comparison. Skip list with one single mutex around the whole structure, this is the bad baseline.

fine_grained_skiplist.hpp is also phase 6, only for comparison. Skip list with one mutex per node, lock only the node you are touching instead of the whole list, this is the medium baseline.

workload.hpp generates the operation mix for the benchmark, like 80 percent read 20 percent write, or 50-50, and picks random keys.

timer.hpp is a small stopwatch helper, start and stop, records how long each operation took so average and tail latency like p99 can be computed.

benchmark_main.cpp runs all three skip list versions, lock free, coarse lock, fine grained, under different thread counts and different read write mixes, and writes numbers to the results folder as csv.

The test files are for correctness. Sequential test checks basic insert search delete on one thread. Concurrent test throws many threads at it together and checks nothing breaks, no lost keys, no duplicate, no crash. Memory safety test checks no use after free, maybe run under address sanitizer.

Main classes and functions, just written in words, no code yet

Node with key type K and value type V holds key, value, top_level as an int, and next which is an array of atomic pointers sized top_level plus one. It is mostly just a data holder, not many methods.

RandomLevelGenerator has one function generate_level which returns an int, a random level number for a new node, something like 1 up to a max level, higher levels less likely, like a coin flip, 50 percent chance to go one level higher each time.

SequentialSkipList with key type K and value type V has insert taking a key and a value and returning a bool, true if it inserted something new, false if the key was already there and it just updated the value. It has search taking a key and returning something like an optional value, present if found, empty if not. It has remove taking a key and returning a bool, true if removed, false if the key was not there. It also has a private helper find_position that takes a key and returns the array of predecessor pointers at each level, used by both insert and remove.

HazardPointerManager has acquire_record which gives the calling thread its own record the first time it touches the structure. It has protect which takes a slot index and a pointer and marks that pointer as in use, meaning dont free this yet. It has clear which takes a slot index and says im done looking, ok to free now. It has retire which takes a pointer and puts a deleted node on a waiting list instead of deleting it right away. It has scan which looks at every threads hazard slots and actually frees nodes from the retire list that nobody is protecting anymore.

LockFreeSkipList with key type K and value type V has insert taking a key and value and returning a bool, this is lock free and uses compare_exchange_weak in a retry loop. It has search taking a key and returning an optional value, this is lock free reading, no CAS needed here, just careful pointer following while checking the mark bit. It has remove taking a key and returning a bool, done in two steps, first flip the mark bit which is the logical delete, then try to physically unlink the node with CAS. It also has a private find helper that takes a key plus predecessor and successor arrays to fill in, walking the list from the top level down to the bottom, and along the way it also helps clean up marked nodes it passes, which is how deleted nodes actually get unlinked over time.

CoarseLockSkipList and FineGrainedSkipList are bench only, phase 6, and they use the exact same function names and return types as above, insert search remove, just implemented with std mutex instead of atomics, so the benchmark code can call all three the same way without special casing.

On the benchmark side, there is a function run_benchmark that takes a small config, thread count, read write ratio, how many operations, and gives back a result holding throughput number, average latency, p99 latency, thread count, and mix ratio used.

Node diagram, a single node with height 3, meaning it lives on level 0, level 1, and level 2

key equals 42
value equals apple
top level equals 2
next at index 2 points to a node on level 2
next at index 1 points to a node on level 1
next at index 0 points to a node on level 0
the lowest bit of each next pointer is used as a mark flag meaning logically deleted

Mark bit idea in plain words. A pointer address is always a multiple of some number because of memory alignment rules, so the lowest bit of the address is normally always zero and unused. We steal that unused bit and use it as a flag. If the bit is 1 it means this node is logically deleted, ignore its value, but the pointer is still there so the list is not broken yet. This way we can flip the delete flag and move the pointer together in one single atomic compare exchange, we dont need two separate atomic variables which would not be safe together.

Skip list layout, multiple levels, drawn as rows

level 3 row, head connects straight across to node 50, then to tail
level 2 row, head connects to node 20, then to node 50, then to tail
level 1 row, head connects to node 20, then node 35, then node 50, then node 70, then tail
level 0 row, head connects to node 10, then 20, then 25, then 35, then 50, then 60, then 70, then tail

so search for key 35 goes like this, start at head on the top level, move right while the next key is smaller, drop down a level when the next key is too big or missing, repeat until level 0, then you land right before 35 or on it. This is why skip list is fast, average o log n, we skip most of the small steps by using higher levels like a highway.

Thread movement diagram, concurrent case

Thread A is searching for 35 at the same time. It goes head, then 20, then 35, reading next pointers and checking the mark bit each hop, never blocked by any lock.

Thread B is deleting 20 at the same time. Step one, flip the mark bit on node 20, this is the logical delete. Step two, try a CAS to unlink node 20 from its predecessor, this is the physical delete. Step three, if the CAS fails because someone else changed the pointer, retry step two again, dont give up.

Thread C is inserting 22 at the same time. It reads the predecessor and successor around where 22 should go, builds the new node 22, points its own next to the successor, then does a CAS on the predecessor to point to the new node 22. If that CAS fails because the list changed, it redoes the whole find and retries, still no lock needed anywhere.

The point of this picture is that no thread ever waits on a mutex. Worst case a thread just retries its CAS loop again. This is what lock free means here, some thread in the system always makes progress even if others are stuck retrying.

Hazard pointer picture, just the shape, real explanation comes in phase 4

Thread 1 has two hazard slots, one currently protecting node 20, the other empty.
Thread 2 has two hazard slots, one currently protecting node 35, the other empty.
Thread 3 has two hazard slots, both empty right now.

The retire list, nodes that are logically deleted and waiting to be freed, currently holds node 20, node 8, and node 41.

When scan runs, it checks is node 20 protected by anyone right now. Yes, thread 1 has it, so dont free node 20 yet, keep it waiting. Node 8 and node 41, nobody is protecting them, so it is safe to actually free that memory.

This is the whole point of hazard pointers, we dont free a node until we are sure no other thread still has a raw pointer to it in the middle of reading it. This is what stops segfault and the aba problem, without needing a garbage collector.

Things i am not fully sure about yet

The max level constant value, probably 16 or so, will decide when actually writing code.

Whether search should return an optional value or a bool plus an out parameter, will decide in phase 2 when writing the sequential version first.

Epoch based reclamation is the other option instead of hazard pointers. I am going with hazard pointers because i already know it a little from a student project before. Can revisit if it turns out too slow in the benchmark later.

That is everything for phase 1. No code written yet. Waiting for approval before moving to phase 2.
