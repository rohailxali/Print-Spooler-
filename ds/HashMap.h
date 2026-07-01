#pragma once
/**
 * ds/HashMap.h — Custom Hash Map with Separate Chaining collision resolution.
 *
 * ════════════════════════════════════════════════════════════════════════════
 * COLLISION RESOLUTION STRATEGY: SEPARATE CHAINING
 * ════════════════════════════════════════════════════════════════════════════
 *
 * Each slot in the bucket array is the HEAD of a singly-linked list (chain).
 * When two keys hash to the same bucket index, they are stored as consecutive
 * nodes in that bucket's chain.
 *
 * Why Separate Chaining over Open Addressing?
 *   - Simpler deletion: no "tombstone" sentinel values needed.
 *   - Degrades gracefully under high load (chains grow linearly).
 *   - Better worst-case behavior for string keys with similar hash prefixes.
 *   - No clustering effects (primary or secondary).
 *   - Load factor can exceed 1.0 without catastrophic failure (though we
 *     rehash at 0.75 to maintain O(1) average-case performance).
 *
 * HASH FUNCTION: FNV-1a (Fowler–Noll–Vo, 32-bit)
 *   Selected for: fast computation, excellent distribution for string keys,
 *   and simplicity of implementation (no external dependencies).
 *   The template Hash parameter allows custom hash functions for non-string keys.
 *
 * LOAD FACTOR THRESHOLD: 0.75
 *   Industry-standard value (used in Java's HashMap). When size/capacity > 0.75,
 *   the table is rehashed into a new array of capacity * 2, and all entries are
 *   re-inserted. This keeps average chain length below 1 element.
 *
 * TIME COMPLEXITY (average case, with good hash distribution):
 *   insert:  O(1) amortized (O(n) for occasional rehash, amortized O(1))
 *   get:     O(1)
 *   remove:  O(1)
 *   rehash:  O(n) — triggered automatically
 *
 * STL MAPS ARE NOT USED ANYWHERE IN THIS FILE.
 * (std::unordered_map, std::map, std::multimap are all absent.)
 * ════════════════════════════════════════════════════════════════════════════
 */

#include <vector>
#include <string>
#include <stdexcept>
#include <cstdint>

// ── Default Hash: FNV-1a for std::string ─────────────────────────────────────

/**
 * StringHash — FNV-1a (32-bit) hash function for std::string keys.
 *
 * Algorithm:
 *   hash = 2166136261  (FNV offset basis)
 *   for each byte b in key:
 *       hash = hash XOR b
 *       hash = hash * 16777619  (FNV prime)
 *   return hash
 *
 * Properties: fast, simple, good avalanche effect, no external dependencies.
 */
struct StringHash {
    std::size_t operator()(const std::string& key) const noexcept {
        constexpr uint32_t FNV_PRIME        = 16777619u;
        constexpr uint32_t FNV_OFFSET_BASIS = 2166136261u;

        uint32_t hash = FNV_OFFSET_BASIS;
        for (unsigned char c : key) {
            hash ^= static_cast<uint32_t>(c); // XOR with byte
            hash *= FNV_PRIME;                 // Multiply by prime
        }
        return static_cast<std::size_t>(hash);
    }
};

// ── HashMap Template ─────────────────────────────────────────────────────────

/**
 * HashMap<K, V, Hash> — O(1) average-case key-value store.
 *
 * Template parameters:
 *   K    — Key type (must support operator==)
 *   V    — Value type
 *   Hash — Callable: Hash()(key) → std::size_t
 *          Defaults to StringHash for std::string keys.
 */
template<typename K, typename V, typename Hash = StringHash>
class HashMap {
public:
    // ── Internal Node (chain link) ────────────────────────────────────────────

    /**
     * Entry — One key-value pair stored in a bucket's linked list chain.
     * Raw pointer to next node; memory managed manually by HashMap.
     */
    struct Entry {
        K       key;    ///< Lookup key
        V       value;  ///< Associated value
        Entry*  next;   ///< Next node in chain (nullptr if last)

        Entry(const K& k, const V& v)
            : key(k), value(v), next(nullptr) {}
    };

    // ── Constructor / Destructor ─────────────────────────────────────────────

    /**
     * @param initialCapacity  Number of buckets to allocate initially.
     *                         Should be a power of 2 for best modulo distribution.
     * @param loadFactor       Rehash when (size / capacity) exceeds this value.
     */
    explicit HashMap(int initialCapacity = 16, float loadFactor = 0.75f)
        : buckets_(static_cast<size_t>(initialCapacity), nullptr),
          size_(0),
          capacity_(initialCapacity),
          loadFactorThreshold_(loadFactor) {}

    /**
     * Destructor — walks every chain and frees all Entry nodes.
     * Time: O(n + capacity).
     */
    ~HashMap() {
        freeAll();
    }

    // Non-copyable: deep copy would be expensive and rarely needed.
    HashMap(const HashMap&) = delete;
    HashMap& operator=(const HashMap&) = delete;

    // ── Public API ────────────────────────────────────────────────────────────

    /**
     * insert — Inserts or updates a key-value pair.
     *
     * Algorithm:
     *   1. Rehash if load factor threshold exceeded.
     *   2. Compute bucket index: h = hash(key) % capacity.
     *   3. Walk the chain at buckets[h]:
     *      a. If key found → update value in place. Return.
     *      b. If not found → prepend a new Entry at chain head. Increment size.
     *
     * Prepending (not appending) to the chain is O(1) and avoids a full traversal.
     * Time: O(1) average.
     */
    void insert(const K& key, const V& value) {
        // Trigger rehash before insertion if load factor is exceeded
        if (static_cast<float>(size_) / static_cast<float>(capacity_)
                > loadFactorThreshold_) {
            rehash();
        }

        int idx = bucketIndex(key);

        // Walk the chain to check for an existing key (update in place)
        for (Entry* curr = buckets_[static_cast<size_t>(idx)];
             curr != nullptr; curr = curr->next)
        {
            if (curr->key == key) {
                curr->value = value; // Key exists — update
                return;
            }
        }

        // Key not found — prepend a new node at the head of this bucket's chain
        Entry* newNode       = new Entry(key, value);
        newNode->next        = buckets_[static_cast<size_t>(idx)];
        buckets_[static_cast<size_t>(idx)] = newNode;
        ++size_;
    }

    /**
     * get — Returns a pointer to the value for the given key.
     * Returns nullptr if the key is not found (avoids exception overhead
     * on hot lookup paths).
     * Time: O(1) average.
     */
    V* get(const K& key) {
        int idx = bucketIndex(key);
        for (Entry* curr = buckets_[static_cast<size_t>(idx)];
             curr != nullptr; curr = curr->next)
        {
            if (curr->key == key) return &curr->value;
        }
        return nullptr;
    }

    /** Const overload of get(). */
    const V* get(const K& key) const {
        int idx = bucketIndex(key);
        for (Entry* curr = buckets_[static_cast<size_t>(idx)];
             curr != nullptr; curr = curr->next)
        {
            if (curr->key == key) return &curr->value;
        }
        return nullptr;
    }

    /**
     * remove — Deletes the entry for a key, freeing the node.
     *
     * Algorithm:
     *   1. Compute bucket index.
     *   2. Walk the chain with a trailing 'prev' pointer.
     *   3. When key found: unlink the node (prev->next = curr->next) and delete it.
     *
     * @return true if the key existed and was removed; false if not found.
     * Time: O(1) average.
     */
    bool remove(const K& key) {
        int idx = bucketIndex(key);
        Entry* curr = buckets_[static_cast<size_t>(idx)];
        Entry* prev = nullptr;

        while (curr != nullptr) {
            if (curr->key == key) {
                // Unlink from chain
                if (prev == nullptr) {
                    buckets_[static_cast<size_t>(idx)] = curr->next; // Was head
                } else {
                    prev->next = curr->next; // Was mid/tail
                }
                delete curr;
                --size_;
                return true;
            }
            prev = curr;
            curr = curr->next;
        }
        return false; // Not found
    }

    /**
     * contains — Returns true if the key exists in the map.
     * Time: O(1) average.
     */
    bool contains(const K& key) const {
        return get(key) != nullptr;
    }

    /** Returns the number of key-value pairs currently stored. */
    int getSize() const { return size_; }

    /** Returns true if the map is empty. */
    bool isEmpty() const { return size_ == 0; }

    /**
     * clear — Removes all entries and resets size to 0.
     * Does NOT shrink the bucket array.
     * Time: O(n + capacity).
     */
    void clear() {
        freeAll();
        size_ = 0;
    }

    /**
     * getAllValues — Collects all stored values into a vector.
     * Order is implementation-defined (bucket + chain order).
     * Time: O(n + capacity).
     */
    std::vector<V> getAllValues() const {
        std::vector<V> result;
        result.reserve(static_cast<size_t>(size_));
        for (int i = 0; i < capacity_; ++i) {
            for (Entry* curr = buckets_[static_cast<size_t>(i)];
                 curr != nullptr; curr = curr->next)
            {
                result.push_back(curr->value);
            }
        }
        return result;
    }

    /**
     * getAllKeys — Collects all stored keys into a vector.
     * Time: O(n + capacity).
     */
    std::vector<K> getAllKeys() const {
        std::vector<K> result;
        result.reserve(static_cast<size_t>(size_));
        for (int i = 0; i < capacity_; ++i) {
            for (Entry* curr = buckets_[static_cast<size_t>(i)];
                 curr != nullptr; curr = curr->next)
            {
                result.push_back(curr->key);
            }
        }
        return result;
    }

private:
    std::vector<Entry*> buckets_;          ///< Array of chain-head pointers
    int                 size_;             ///< Total number of stored entries
    int                 capacity_;         ///< Number of buckets (array size)
    float               loadFactorThreshold_; ///< Rehash trigger ratio
    Hash                hasher_;           ///< Hash function instance

    // ── Private Helpers ───────────────────────────────────────────────────────

    /**
     * bucketIndex — Maps a key to a bucket index in [0, capacity_).
     * Uses modulo (%) on the hash value. Since capacity_ is generally a power
     * of 2, this is very fast in practice.
     */
    int bucketIndex(const K& key) const {
        std::size_t h = hasher_(key);
        return static_cast<int>(h % static_cast<std::size_t>(capacity_));
    }

    /**
     * rehash — Doubles the bucket array and re-distributes all entries.
     *
     * Algorithm:
     *   1. Create a new bucket array of size capacity * 2.
     *   2. For each existing Entry* node (not copied, just re-linked):
     *      a. Compute its new bucket index.
     *      b. Prepend to the new bucket's chain.
     *   3. Replace old bucket array with new one.
     *
     * Nodes are re-linked (not re-allocated) — O(n) time, no extra allocations.
     */
    void rehash() {
        int newCapacity = capacity_ * 2;
        std::vector<Entry*> newBuckets(static_cast<size_t>(newCapacity), nullptr);

        // Re-link every entry into the new bucket array
        for (int i = 0; i < capacity_; ++i) {
            Entry* curr = buckets_[static_cast<size_t>(i)];
            while (curr != nullptr) {
                Entry* next = curr->next; // Save before relinking

                // Compute new index with expanded capacity
                std::size_t h  = hasher_(curr->key);
                int newIdx     = static_cast<int>(
                    h % static_cast<std::size_t>(newCapacity));

                // Prepend to new bucket chain
                curr->next = newBuckets[static_cast<size_t>(newIdx)];
                newBuckets[static_cast<size_t>(newIdx)] = curr;

                curr = next;
            }
        }

        buckets_  = std::move(newBuckets);
        capacity_ = newCapacity;
    }

    /**
     * freeAll — Deletes every Entry node in every chain.
     * Called by destructor and clear(). Leaves bucket array intact.
     */
    void freeAll() {
        for (int i = 0; i < capacity_; ++i) {
            Entry* curr = buckets_[static_cast<size_t>(i)];
            while (curr != nullptr) {
                Entry* next = curr->next;
                delete curr;
                curr = next;
            }
            buckets_[static_cast<size_t>(i)] = nullptr;
        }
    }
};
