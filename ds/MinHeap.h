#pragma once
/**
 * ds/MinHeap.h — Custom Min-Heap implementation (NO STL heap operations used).
 *
 * ════════════════════════════════════════════════════════════════════════════
 * DESIGN DECISIONS
 * ════════════════════════════════════════════════════════════════════════════
 *
 * Array-Based, Zero-Indexed:
 *   The heap is stored in a contiguous array (std::vector used as a dynamic
 *   array container — NOT for any heap operations). For node at index i:
 *       parent     = (i - 1) / 2
 *       left child = 2 * i + 1
 *       right child= 2 * i + 2
 *   This layout gives O(1) parent/child access with excellent cache locality.
 *
 * Comparator-Parameterized:
 *   The template parameter Compare defines ordering.
 *   Compare()(a, b) == true means 'a' should be ABOVE 'b' in the heap
 *   (i.e., 'a' is "smaller" in the min-heap sense).
 *
 *   For PrintJob*: priority 1 > priority 2 > ... > priority 5.
 *   The comparator returns true when a->priority < b->priority,
 *   so priority-1 jobs naturally float to the root.
 *
 * Internal Array Resize:
 *   When size_ reaches capacity_, the vector is resized to capacity_ * 2.
 *   This gives amortized O(1) insertion (same as std::vector push_back).
 *
 * siftUp() — Restores heap property after INSERT:
 *   A newly inserted element at the last index is bubbled UP by repeatedly
 *   comparing with its parent and swapping if out of order. O(log n).
 *
 * siftDown() — Restores heap property after EXTRACT/REMOVE:
 *   The replacement element at the root (or removed position) is sunk DOWN
 *   by repeatedly swapping with the smallest of its two children. O(log n).
 *
 * STL HEAP OPERATIONS ARE NOT USED ANYWHERE IN THIS FILE.
 * (std::make_heap, std::push_heap, std::pop_heap, std::sort are all absent.)
 * ════════════════════════════════════════════════════════════════════════════
 */

#include <vector>
#include <stdexcept>
#include <functional>
#include <algorithm>  // only for std::swap

template<typename T, typename Compare = std::less<T>>
class MinHeap {
public:
    // ── Constructor / Destructor ─────────────────────────────────────────────

    /**
     * @param initialCapacity  Starting array size (will auto-resize).
     * @param cmp              Comparator: cmp(a, b) == true → a before b in heap.
     */
    explicit MinHeap(int initialCapacity = 16, Compare cmp = Compare())
        : data_(static_cast<size_t>(initialCapacity)),
          size_(0),
          capacity_(initialCapacity),
          compare_(cmp) {}

    ~MinHeap() = default;

    // Non-copyable to prevent accidental expensive copies.
    MinHeap(const MinHeap&) = delete;
    MinHeap& operator=(const MinHeap&) = delete;
    MinHeap(MinHeap&&) = default;
    MinHeap& operator=(MinHeap&&) = default;

    // ── Core Operations ──────────────────────────────────────────────────────

    /**
     * insert — Appends the element at the end, then sifts it up.
     *
     * Step-by-step:
     *   1. If full, double the capacity (resize).
     *   2. Place the new element at index size_ (the next free slot).
     *   3. Increment size_.
     *   4. Call siftUp(size_ - 1) to restore the heap property.
     *
     * Time: O(log n) worst case, O(1) amortized for resize.
     */
    void insert(const T& value) {
        if (size_ >= capacity_) {
            resize();
        }
        data_[static_cast<size_t>(size_)] = value;  // Place at end
        siftUp(size_);                               // Restore heap property
        ++size_;
    }

    /**
     * extractMin — Removes and returns the root element (the minimum).
     *
     * Step-by-step:
     *   1. Save the root value (data_[0]) to return.
     *   2. Overwrite root with the last element (data_[size_ - 1]).
     *   3. Decrement size_ (logically removes the old last element).
     *   4. Call siftDown(0) to restore the heap property from the root down.
     *
     * Time: O(log n).
     * Throws: std::underflow_error if heap is empty.
     */
    T extractMin() {
        if (isEmpty()) {
            throw std::underflow_error("MinHeap::extractMin() — heap is empty");
        }
        T minValue = data_[0];           // ① Save root
        --size_;
        if (size_ > 0) {
            data_[0] = data_[static_cast<size_t>(size_)]; // ② Move last → root
            siftDown(0);                                   // ④ Restore property
        }
        return minValue;
    }

    /**
     * peek — Returns the minimum element without removing it.
     * Time: O(1).
     * Throws: std::underflow_error if heap is empty.
     */
    const T& peek() const {
        if (isEmpty()) {
            throw std::underflow_error("MinHeap::peek() — heap is empty");
        }
        return data_[0];
    }

    /**
     * removeAt — Removes the element at a specific index.
     *
     * Used for job cancellation where we know the position.
     *
     * Step-by-step:
     *   1. Replace element at 'index' with the last element.
     *   2. Decrement size_.
     *   3. Try siftUp(index)  — handles case where new element < parent.
     *   4. Try siftDown(index) — handles case where new element > children.
     *   (Only one of the two will actually move the element.)
     *
     * Time: O(log n).
     * Throws: std::out_of_range if index is invalid.
     */
    void removeAt(int index) {
        if (index < 0 || index >= size_) {
            throw std::out_of_range("MinHeap::removeAt() — index out of range");
        }
        --size_;
        if (index == size_) {
            // Removed the very last element — nothing more to do.
            return;
        }
        // Replace with last element and restore heap property in both directions.
        data_[static_cast<size_t>(index)] = data_[static_cast<size_t>(size_)];
        siftUp(index);      // In case replacement is smaller than parent
        siftDown(index);    // In case replacement is larger than children
    }

    /**
     * updateKey — Replaces the element at 'index' with a new value,
     * then restores the heap property.
     *
     * Used for priority changes (increase-key / decrease-key).
     * Like removeAt, only one of siftUp/siftDown will do real work.
     *
     * Time: O(log n).
     */
    void updateKey(int index, const T& newValue) {
        if (index < 0 || index >= size_) {
            throw std::out_of_range("MinHeap::updateKey() — index out of range");
        }
        data_[static_cast<size_t>(index)] = newValue;
        siftUp(index);
        siftDown(index);
    }

    /**
     * heapify — Builds a valid heap from an arbitrary collection in O(n) time.
     *
     * Floyd's Algorithm:
     *   The last n/2 elements are leaves (no children) — already valid sub-heaps.
     *   Starting from the last internal node (index n/2 - 1) down to 0,
     *   call siftDown() on each. This processes sub-heaps bottom-up,
     *   giving O(n) total work (each level does less sifting as we go up).
     */
    void heapify(const std::vector<T>& arr) {
        size_ = static_cast<int>(arr.size());
        if (size_ > capacity_) {
            capacity_ = size_ * 2;
            data_.resize(static_cast<size_t>(capacity_));
        }
        // Copy elements into the internal array
        for (int i = 0; i < size_; ++i) {
            data_[static_cast<size_t>(i)] = arr[static_cast<size_t>(i)];
        }
        // Sift down every internal node from bottom to top
        for (int i = (size_ / 2) - 1; i >= 0; --i) {
            siftDown(i);
        }
    }

    /**
     * findIndex — Linear scan for a specific element by value equality.
     * Used when we have the element but need its heap position.
     * Time: O(n). Acceptable since this precedes an O(log n) removeAt/updateKey.
     *
     * @return Index if found, -1 otherwise.
     */
    int findIndex(const T& value) const {
        for (int i = 0; i < size_; ++i) {
            if (data_[static_cast<size_t>(i)] == value) return i;
        }
        return -1;
    }

    /**
     * toArray — Returns a snapshot of the heap array in heap order.
     * The array is NOT sorted; it reflects the internal structure.
     * Used by the heap visualization panel.
     */
    std::vector<T> toArray() const {
        return std::vector<T>(
            data_.begin(),
            data_.begin() + size_
        );
    }

    /** Returns the current number of elements. */
    int getSize() const { return size_; }

    /** Returns true if there are no elements. */
    bool isEmpty() const { return size_ == 0; }

    /** Removes all elements without deallocating the array. */
    void clear() { size_ = 0; }

private:
    std::vector<T> data_;   ///< Internal storage (std::vector as a plain array)
    int            size_;   ///< Logical number of elements in the heap
    int            capacity_; ///< Physical size of the allocated array
    Compare        compare_;  ///< Comparator (defines the "min" relationship)

    // ── Private Heap Operations ───────────────────────────────────────────────

    /**
     * siftUp — Bubbles element at 'index' UP to restore heap property.
     *
     * Invariant: After siftUp, every ancestor of 'index' is ≤ data_[index].
     *
     * Algorithm:
     *   while index > 0:
     *       parent = (index - 1) / 2
     *       if compare(data_[index], data_[parent]):   ← index is "smaller"
     *           swap(data_[index], data_[parent])
     *           index = parent                         ← move up
     *       else:
     *           break                                  ← property satisfied
     */
    void siftUp(int index) {
        while (index > 0) {
            int parent = (index - 1) / 2;

            // If the current element should be above its parent → swap
            if (compare_(data_[static_cast<size_t>(index)],
                          data_[static_cast<size_t>(parent)])) {
                std::swap(data_[static_cast<size_t>(index)],
                          data_[static_cast<size_t>(parent)]);
                index = parent; // Continue from parent's position
            } else {
                break; // Heap property satisfied — stop
            }
        }
    }

    /**
     * siftDown — Sinks element at 'index' DOWN to restore heap property.
     *
     * Invariant: After siftDown, every descendant of 'index' is ≥ data_[index].
     *
     * Algorithm:
     *   while true:
     *       smallest = index
     *       left  = 2 * index + 1
     *       right = 2 * index + 2
     *       if left  < size and compare(data_[left],  data_[smallest]): smallest = left
     *       if right < size and compare(data_[right], data_[smallest]): smallest = right
     *       if smallest != index:
     *           swap(data_[index], data_[smallest])
     *           index = smallest   ← continue from swapped position
     *       else:
     *           break              ← both children are ≥ current, stop
     */
    void siftDown(int index) {
        while (true) {
            int smallest = index;
            int left     = 2 * index + 1; // Left child
            int right    = 2 * index + 2; // Right child

            // Is the left child smaller than the current smallest?
            if (left < size_ &&
                compare_(data_[static_cast<size_t>(left)],
                          data_[static_cast<size_t>(smallest)])) {
                smallest = left;
            }

            // Is the right child smaller than the current smallest?
            if (right < size_ &&
                compare_(data_[static_cast<size_t>(right)],
                          data_[static_cast<size_t>(smallest)])) {
                smallest = right;
            }

            if (smallest != index) {
                // Swap with the smallest child and continue sinking
                std::swap(data_[static_cast<size_t>(index)],
                          data_[static_cast<size_t>(smallest)]);
                index = smallest;
            } else {
                break; // Heap property satisfied — stop
            }
        }
    }

    /**
     * resize — Doubles the internal array capacity.
     * Called by insert() when the array is full.
     * The vector's own growth is bypassed; we control the capacity explicitly.
     */
    void resize() {
        capacity_ = (capacity_ == 0) ? 1 : capacity_ * 2;
        data_.resize(static_cast<size_t>(capacity_));
    }
};
