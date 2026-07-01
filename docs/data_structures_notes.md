# Data Structures Design Notes
## Advanced Print Spooler Simulator — Technical Documentation

---

## 1. MinHeap<T, Compare> — `ds/MinHeap.h`

### Why a Heap?

The print spooler needs to always serve the **highest-priority job next** from
a dynamically changing set. A min-heap gives us:

| Operation | Time Complexity | Alternative (sorted array) |
|-----------|-----------------|---------------------------|
| Insert    | O(log n)        | O(n)                      |
| Peek min  | O(1)            | O(1)                      |
| Extract min | O(log n)     | O(n)                      |
| Remove arbitrary | O(log n) | O(n)                   |
| Update key | O(log n)       | O(n)                      |

A sorted array would require O(n) insertions — too slow when jobs arrive
frequently. A linked list has poor cache locality. The array-based heap is
the optimal choice.

### Array Representation

The heap uses **zero-indexed** array storage:

```
Index:    0    1    2    3    4    5    6
Parent:   —    0    0    1    1    2    2
Children: 1,2  3,4  5,6  7,8  …

Formula:
  parent(i)      = (i - 1) / 2
  left_child(i)  = 2 * i + 1
  right_child(i) = 2 * i + 2
```

Zero-indexed is chosen over 1-indexed because:
- No index translation needed when interfacing with `std::vector`
- The formulas are equally simple
- Industry convention for array-based heaps

### siftUp — Bubble Up (O(log n))

Called after **insertion** at the end of the array.

```
Insert value V at index i = size

While i > 0:
    parent = (i - 1) / 2
    If Compare(data[i], data[parent]):   ← i is "smaller" (higher priority)
        swap(data[i], data[parent])
        i = parent
    Else:
        break
```

**Example**: Insert priority-1 job into heap of [P2, P3, P4]:
```
Before:  [P2, P3, P4]
Insert:  [P2, P3, P4, P1]  ← placed at index 3
siftUp:  compare P1 < P2 (parent at (3-1)/2=1) → swap
         [P2, P1, P4, P3]
siftUp:  compare P1 < P2 (parent at (1-1)/2=0) → swap
         [P1, P2, P4, P3]  ← P1 at root ✓
```

### siftDown — Sink Down (O(log n))

Called after **extraction** (root removed, last element placed at root)
or **arbitrary removal** (last element placed at removed position).

```
While true:
    smallest = i
    left  = 2*i + 1
    right = 2*i + 2
    
    If left  < size AND Compare(data[left],  data[smallest]): smallest = left
    If right < size AND Compare(data[right], data[smallest]): smallest = right
    
    If smallest != i:
        swap(data[i], data[smallest])
        i = smallest
    Else:
        break
```

Always swaps with the **smaller of the two children** to maintain heap property.

### Heapify — Floyd's Algorithm (O(n))

Building a heap from an arbitrary array in O(n) (not O(n log n)):

```
For i from (n/2 - 1) downto 0:
    siftDown(i)
```

The key insight: elements at indices n/2 through n-1 are leaves (no children).
They are already valid 1-element heaps. By sifting down from the last internal
node upward, we do less work at each level (O(1) work at the bottom, O(log n)
at the top, but fewer nodes exist near the top). Total work = O(n).

### Comparator Design

Rather than hardcoding a priority comparison, we use a template comparator:

```cpp
MinHeap<std::shared_ptr<PrintJob>, JobCompare>
```

where `JobCompare::operator()(a, b)` returns `true` if job `a` should be
**above** job `b` in the heap (i.e., `a` has higher scheduling priority).

This makes the heap reusable for any type without modification.

---

## 2. HashMap<K, V, Hash> — `ds/HashMap.h`

### Why a Hash Map?

The spooler needs O(1) lookup by Job ID for:
- Cancel: "Is JOB-0042 in the system?" → immediate response
- Priority update: find the job object to change its field
- UI display: "Show me all info about JOB-0099"

A sorted array or balanced BST would give O(log n) lookup — acceptable for
small n, but unnecessary when O(1) is achievable.

### Collision Resolution: Separate Chaining

Each of the N buckets holds the head pointer of a singly-linked list.
Multiple keys that hash to the same bucket form a chain.

```
Bucket array:
  [0] → null
  [1] → {JOB-0001, job1} → null
  [2] → {JOB-0007, job7} → {JOB-0003, job3} → null  ← collision!
  [3] → null
  ...
```

**Chosen over open addressing because:**
1. **Deletion**: No tombstone sentinels needed. A node is simply unlinked and freed.
   Open addressing with linear probing requires a "deleted" marker that pollutes
   subsequent lookups.
2. **Load factor > 1**: Chains can grow beyond 1 entry per bucket without
   catastrophic clustering. Open addressing breaks down at high load factors.
3. **Implementation simplicity**: Pointer-based chains are straightforward to
   implement correctly without subtle off-by-one errors.
4. **Cache behavior**: For our use case (string keys, moderate load), separate
   chaining's occasional pointer chase is acceptable and predictable.

**Trade-off**: Each node requires an extra `next` pointer (8 bytes on 64-bit).
For our job counts (hundreds to low thousands), this is negligible.

### Hash Function: FNV-1a (32-bit)

```
hash = 2166136261  (FNV offset basis)
for each byte b in key:
    hash = hash XOR b        (XOR before multiply — "a" variant)
    hash = hash * 16777619   (FNV prime)
```

**Why FNV-1a over alternatives?**
- **djb2**: Simpler but worse avalanche effect (similar-prefix strings cluster)
- **std::hash<string>**: Forbidden (counts as using STL hash maps indirectly)
- **MD5/SHA**: Overkill; security not needed for a local key-value index
- **FNV-1a**: Fast, no collisions on short strings, excellent distribution for
  prefixed keys like "JOB-0001", "JOB-0002", ... (the exact keys we use)

### Load Factor: 0.75

When `size / capacity > 0.75`, the bucket array doubles (rehash).

- At load factor 0.75, expected chain length ≈ 0.75 elements → O(1) lookups
- At load factor 1.0, chains average 1 element → still O(1) but more collisions
- Java's `HashMap` uses 0.75 for the same reason (empirically optimal balance)

### Rehash Strategy

Rehash re-links existing nodes into the new bucket array **without
re-allocating** them. This is O(n) with zero extra heap allocations.

---

## 3. Thread Safety Strategy

### The Problem

Five printer threads concurrently:
1. Read the heap to find the next job
2. Remove a job from the heap
3. Update a job's status

The UI thread concurrently:
1. Reads all jobs for the queue table
2. Reads printer states for the printer panel
3. Reads heap snapshot for visualization

Without synchronization, this is a **data race** (undefined behavior in C++).

### Solution: Single Mutex + Condition Variable

```cpp
std::mutex              spoolerMutex_;   // Guards heap_, jobIndex_, allJobs_
std::condition_variable jobAvailable_;   // Wakes printer threads on new jobs
std::atomic<bool>       running_;        // Shutdown flag (lock-free)
```

**Printer thread lifecycle:**

```cpp
void printerLoop(int id) {
    while (running_) {
        PrintJob* job = nullptr;
        {
            unique_lock<mutex> lock(spoolerMutex_);
            // WAIT: releases lock, blocks until condition is true
            jobAvailable_.wait(lock, [&]() {
                return !running_ || (hasAvailableJob() && printer.isAvailable());
            });
            if (!running_) break;
            job = heap_.extractMin();        // O(log n) under lock
            job->markPrinting(id);
        }
        // PRINT: long sleep happens OUTSIDE the lock
        simulatePrinting(printer, job->pages);

        {
            lock_guard<mutex> lock(spoolerMutex_);
            job->markCompleted();           // O(1) under lock
        }
    }
}
```

**Key design decisions:**
1. **Lock duration minimized**: The expensive work (sleep/print simulation)
   runs outside the mutex. Other threads can add/cancel jobs during printing.
2. **condition_variable** avoids busy-waiting. Printer threads sleep in the OS
   scheduler until signaled, using zero CPU while idle.
3. **Atomic progress counter**: `printer.pagesCompleted` is `std::atomic<int>`,
   updated by the printer thread and read by the UI thread — no mutex needed.
   Uses `memory_order_relaxed` (no synchronization guarantees needed, just
   atomicity for the UI's display purposes).
4. **Atomic running_ flag**: `std::atomic<bool>` ensures the shutdown signal
   is immediately visible to all threads without memory ordering issues.

### Why Not One Mutex Per Printer?

Multiple mutexes would risk **deadlock** (Thread A holds mutex1, wants mutex2;
Thread B holds mutex2, wants mutex1). A single global mutex for all job-related
state eliminates this risk entirely. The lock is held only briefly, so
contention between the 5 printer threads is minimal in practice.

---

## 4. Job Container Architecture

Three containers maintain different views of the job set:

| Container | Contains | Purpose |
|-----------|----------|---------|
| `allJobs_` (vector) | ALL jobs ever created | Display table, statistics |
| `jobIndex_` (HashMap) | Non-canceled jobs only | O(1) lookup by Job ID |
| `heap_` (MinHeap) | QUEUED jobs only | Priority scheduling |

**State transitions and container membership:**

```
addJob():
  QUEUED → allJobs_ ✓ | jobIndex_ ✓ | heap_ ✓

delayJob():
  QUEUED → DELAYED
  removeFromHeap() → allJobs_ ✓ | jobIndex_ ✓ | heap_ ✗

restoreJob():
  DELAYED → QUEUED
  heap_.insert() → allJobs_ ✓ | jobIndex_ ✓ | heap_ ✓

printer picks up job:
  QUEUED → PRINTING
  heap_.extractMin() → allJobs_ ✓ | jobIndex_ ✓ | heap_ ✗

job completes:
  PRINTING → COMPLETED
  allJobs_ ✓ | jobIndex_ ✓ | heap_ ✗

cancelJob():
  any → CANCELED
  removeFromHeap() + jobIndex_.remove()
  allJobs_ ✓ | jobIndex_ ✗ | heap_ ✗
```

This design satisfies AC-03 ("hashmap no longer returns canceled jobs on lookup")
while preserving canceled jobs in the display table for session history.
