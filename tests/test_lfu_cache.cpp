#include "../src/cache/lfu_cache.hpp"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

using namespace std;

static void testEmptyAndZeroCapacity()
{
    LFUCache cache(3);
    string value = "unchanged";

    assert(cache.size() == 0);
    assert(cache.capacity() == 3);
    assert(cache.minFrequency() == 0);
    assert(!cache.contains("missing"));
    assert(!cache.get("missing", value));
    assert(value == "unchanged");
    assert(cache.frequencyOf("missing") == 0);
    assert(cache.validate());

    // Empty key and empty value are valid entries.
    cache.put("", "");
    value = "not empty";
    assert(cache.get("", value));
    assert(value.empty());
    assert(cache.frequencyOf("") == 2);
    assert(cache.validate());

    // Zero-capacity cache ignores inserts and clears evictedKey.
    LFUCache zero(0);
    string evictedKey = "stale";
    zero.put("A", "Apple", &evictedKey);
    assert(evictedKey.empty());
    assert(zero.size() == 0);
    assert(zero.capacity() == 0);
    assert(zero.minFrequency() == 0);
    assert(!zero.contains("A"));
    assert(!zero.get("A", value));
    assert(!zero.remove("A"));
    assert(zero.validate());
}

static void testFrequencyPromotionAndBucketLifecycle()
{
    LFUCache cache(4);
    string value;

    cache.put("A", "1");
    cache.put("B", "2");
    cache.put("C", "3");
    assert(cache.minFrequency() == 1);
    assert(cache.frequencyOf("A") == 1);
    assert(cache.validate());

    // Promote A twice: creates bucket 2, then moves A to bucket 3 and deletes empty bucket 2.
    assert(cache.get("A", value) && value == "1");
    assert(cache.frequencyOf("A") == 2);
    assert(cache.minFrequency() == 1);
    assert(cache.validate());

    assert(cache.get("A", value));
    assert(cache.frequencyOf("A") == 3);
    assert(cache.validate());

    // Promote B once: inserts a new bucket 2 in the gap between buckets 1 and 3.
    assert(cache.get("B", value));
    assert(cache.frequencyOf("B") == 2);
    assert(cache.validate());

    // Promote B again: merges into bucket 3 and deletes empty bucket 2.
    assert(cache.get("B", value));
    assert(cache.frequencyOf("B") == 3);
    assert(cache.validate());

    // Promote C: empties bucket 1, advancing minFrequency to 2.
    assert(cache.get("C", value));
    assert(cache.frequencyOf("C") == 2);
    assert(cache.minFrequency() == 2);
    assert(cache.validate());

    // New key D prepends a fresh bucket 1 before bucket 2.
    cache.put("D", "4");
    assert(cache.frequencyOf("D") == 1);
    assert(cache.minFrequency() == 1);
    assert(cache.validate());
}

static void testLRUTieBreakingWithinEqualFrequency()
{
    LFUCache cache(3);
    string value;
    string evictedKey;

    // Insertion order in bucket 1: C (MRU) <-> B <-> A (LRU).
    cache.put("A", "1");
    cache.put("B", "2");
    cache.put("C", "3");

    // Read-only queries and missed gets must not alter frequency or tie order.
    string untouched = "unchanged";
    assert(cache.contains("A"));
    assert(cache.frequencyOf("A") == 1);
    assert(!cache.get("missing", untouched) && untouched == "unchanged");

    cache.put("D", "4", &evictedKey);
    assert(evictedKey == "A");
    assert(!cache.contains("A"));
    assert(cache.validate());

    // Promote B, D, C to frequency 2 via mixed put-update and get calls.
    // Order inside bucket 2 becomes: C (MRU) <-> D <-> B (LRU).
    cache.put("B", "2-updated");
    assert(cache.get("D", value) && value == "4");
    cache.put("C", "3-updated");
    assert(cache.minFrequency() == 2);
    assert(cache.validate());

    cache.put("E", "5", &evictedKey);
    assert(evictedKey == "B");
    assert(!cache.contains("B"));
    assert(cache.contains("C") && cache.contains("D") && cache.contains("E"));
    assert(cache.validate());
}

static void testEvictionOrderAndEvictedKeyReporting()
{
    LFUCache cache(4);
    string value;
    string evictedKey = "stale";

    cache.put("hot", "important", &evictedKey);
    assert(evictedKey.empty());

    for (int i = 0; i < 10; ++i)
        assert(cache.get("hot", value) && value == "important");
    assert(cache.frequencyOf("hot") == 11);

    // Cold scan should evict only low-frequency scan keys, never "hot".
    for (int i = 0; i < 40; ++i)
    {
        evictedKey = "stale";
        cache.put("scan-" + to_string(i), "cold", &evictedKey);
        if (i < 3)
            assert(evictedKey.empty());
        else
            assert(evictedKey == "scan-" + to_string(i - 3));
    }

    assert(cache.contains("hot"));
    assert(cache.frequencyOf("hot") == 11);
    assert(cache.size() == 4);
    assert(cache.validate());
}

static void testRepeatedUpdatesOnFullCacheNeverEvict()
{
    LFUCache cache(2);
    cache.put("A", "v0");
    cache.put("B", "keep");

    string evictedKey;
    for (int i = 1; i <= 30; ++i)
    {
        evictedKey = "stale";
        cache.put("A", "v" + to_string(i), &evictedKey);
        assert(evictedKey.empty());
        assert(cache.size() == 2);
        assert(cache.contains("B"));
        assert(cache.frequencyOf("A") == static_cast<size_t>(1 + i));
        assert(cache.minFrequency() == 1);
        assert(cache.validate());
    }

    string value;
    assert(cache.get("A", value) && value == "v30");
    assert(cache.frequencyOf("A") == 32);
    assert(cache.validate());
}

static void testCapacityOneEdgeCases()
{
    LFUCache cache(1);
    string evictedKey = "stale";
    string value;

    cache.put("A", "v0", &evictedKey);
    assert(evictedKey.empty());

    for (int i = 1; i <= 5; ++i)
    {
        evictedKey = "stale";
        cache.put("A", "v" + to_string(i), &evictedKey);
        assert(evictedKey.empty());
        assert(cache.size() == 1);
        assert(cache.frequencyOf("A") == static_cast<size_t>(1 + i));
        assert(cache.validate());
    }

    cache.put("B", "new", &evictedKey);
    assert(evictedKey == "A");
    assert(!cache.contains("A") && cache.contains("B"));
    assert(cache.frequencyOf("B") == 1);
    assert(cache.minFrequency() == 1);
    assert(cache.validate());

    assert(cache.remove("B"));
    assert(cache.size() == 0 && cache.minFrequency() == 0);
    assert(cache.validate());

    evictedKey = "stale";
    cache.put("C", "fresh", &evictedKey);
    assert(evictedKey.empty());
    assert(cache.get("C", value) && value == "fresh");
    assert(cache.validate());
}

static void testRemovalMinFrequencyAndReinsertion()
{
    LFUCache cache(3);
    string value;

    cache.put("A", "Apple");
    cache.put("B", "Banana");
    cache.put("C", "Cherry");

    assert(cache.get("A", value));
    assert(cache.get("A", value)); // freq 3
    assert(cache.get("B", value)); // freq 2

    // Removing the only entry in bucket 1 advances minFrequency to 2.
    assert(cache.remove("C"));
    assert(!cache.remove("C"));
    assert(cache.minFrequency() == 2);
    assert(cache.validate());

    // Removing bucket 2 advances minFrequency to 3.
    assert(cache.remove("B"));
    assert(cache.minFrequency() == 3);
    assert(cache.validate());

    // Reinserting a previously high-frequency key starts fresh at frequency 1.
    assert(cache.remove("A"));
    assert(cache.size() == 0 && cache.minFrequency() == 0);
    cache.put("A", "Apple-again");
    assert(cache.frequencyOf("A") == 1);
    assert(cache.minFrequency() == 1);
    assert(cache.validate());

    // Clear resets state completely and allows reuse.
    cache.clear();
    assert(cache.size() == 0 && cache.minFrequency() == 0);
    assert(cache.validate());

    cache.put("D", "Durian");
    assert(cache.get("D", value) && value == "Durian");
    assert(cache.frequencyOf("D") == 2);
    assert(cache.validate());
}

static void testHashIndexGrowthKeepsEntriesReachable()
{
    LFUCache cache(64);
    for (int i = 0; i < 40; ++i)
        cache.put("key-" + to_string(i), "value-" + to_string(i));

    assert(cache.size() == 40);
    assert(cache.validate());

    string value;
    for (int i = 0; i < 40; i += 3)
    {
        assert(cache.get("key-" + to_string(i), value));
        assert(value == "value-" + to_string(i));
    }
    assert(cache.validate());
}

// Independent, intentionally simple O(n) reference oracle for LFU with LRU tie-breaking.
struct ReferenceLFU
{
    struct Entry
    {
        string key;
        string value;
        size_t frequency;
        uint64_t lastUsed;
    };

    size_t capacity;
    uint64_t tick;
    vector<Entry> entries;

    explicit ReferenceLFU(size_t cap) : capacity(cap), tick(0), entries() {}

    int findIndex(const string &key) const
    {
        for (size_t i = 0; i < entries.size(); ++i)
        {
            if (entries[i].key == key)
                return static_cast<int>(i);
        }
        return -1;
    }

    bool get(const string &key, string &value)
    {
        int index = findIndex(key);
        if (index < 0)
            return false;

        Entry &entry = entries[static_cast<size_t>(index)];
        ++entry.frequency;
        entry.lastUsed = ++tick;
        value = entry.value;
        return true;
    }

    string put(const string &key, const string &value)
    {
        if (capacity == 0)
            return "";

        int index = findIndex(key);
        if (index >= 0)
        {
            Entry &entry = entries[static_cast<size_t>(index)];
            entry.value = value;
            ++entry.frequency;
            entry.lastUsed = ++tick;
            return "";
        }

        string evictedKey;
        if (entries.size() == capacity)
        {
            size_t victim = 0;
            for (size_t i = 1; i < entries.size(); ++i)
            {
                if (entries[i].frequency < entries[victim].frequency ||
                    (entries[i].frequency == entries[victim].frequency &&
                     entries[i].lastUsed < entries[victim].lastUsed))
                {
                    victim = i;
                }
            }
            evictedKey = entries[victim].key;
            entries.erase(entries.begin() + static_cast<ptrdiff_t>(victim));
        }

        Entry fresh = {key, value, 1, ++tick};
        entries.push_back(fresh);
        return evictedKey;
    }

    bool remove(const string &key)
    {
        int index = findIndex(key);
        if (index < 0)
            return false;
        entries.erase(entries.begin() + index);
        return true;
    }

    void clear()
    {
        entries.clear();
    }

    size_t minFrequency() const
    {
        if (entries.empty())
            return 0;

        size_t minimum = entries[0].frequency;
        for (size_t i = 1; i < entries.size(); ++i)
        {
            if (entries[i].frequency < minimum)
                minimum = entries[i].frequency;
        }
        return minimum;
    }

    size_t frequencyOf(const string &key) const
    {
        int index = findIndex(key);
        return (index < 0) ? 0 : entries[static_cast<size_t>(index)].frequency;
    }
};

static uint32_t nextRandom(uint32_t &state)
{
    state = state * 1664525u + 1013904223u;
    return state;
}

static void verifyAgainstReference(LFUCache &cache, ReferenceLFU &model,
                                   size_t keySpace, bool verifyValues)
{
    assert(cache.validate());
    assert(cache.size() == model.entries.size());
    assert(cache.minFrequency() == model.minFrequency());

    // Check every key in the universe for exact membership and frequency match.
    for (size_t k = 0; k < keySpace; ++k)
    {
        const string key = "k" + to_string(k);
        const int idx = model.findIndex(key);
        if (idx >= 0)
        {
            assert(cache.contains(key));
            assert(cache.frequencyOf(key) == model.entries[static_cast<size_t>(idx)].frequency);
        }
        else
        {
            assert(!cache.contains(key));
            assert(cache.frequencyOf(key) == 0);
        }
    }

    // Verify all resident values in lockstep so both models stay synchronized.
    if (verifyValues)
    {
        vector<string> residentKeys;
        residentKeys.reserve(model.entries.size());
        for (size_t i = 0; i < model.entries.size(); ++i)
            residentKeys.push_back(model.entries[i].key);

        for (size_t i = 0; i < residentKeys.size(); ++i)
        {
            string actualVal;
            string expectedVal;
            const bool actualHit = cache.get(residentKeys[i], actualVal);
            const bool expectedHit = model.get(residentKeys[i], expectedVal);
            assert(actualHit && expectedHit);
            assert(actualVal == expectedVal);
            assert(cache.frequencyOf(residentKeys[i]) == model.frequencyOf(residentKeys[i]));
        }
        assert(cache.validate());
    }
}

static void testRandomizedAgainstReferenceModel()
{
    const size_t capacities[] = {0, 1, 2, 3, 5, 16};
    const size_t capacityCount = sizeof(capacities) / sizeof(capacities[0]);

    for (size_t c = 0; c < capacityCount; ++c)
    {
        const size_t cap = capacities[c];
        const size_t keySpace = cap * 2 + 4;

        for (uint32_t seed = 1; seed <= 10; ++seed)
        {
            uint32_t state = seed * 2654435761u + static_cast<uint32_t>(cap) * 97u;
            LFUCache cache(cap);
            ReferenceLFU model(cap);

            for (int step = 1; step <= 600; ++step)
            {
                const string key = "k" + to_string((nextRandom(state) >> 8) % keySpace);
                const uint32_t op = (nextRandom(state) >> 8) % 20;

                if (op < 8)
                {
                    const string value = "v" + to_string(step);
                    string actualEvicted = "stale";
                    cache.put(key, value, &actualEvicted);
                    const string expectedEvicted = model.put(key, value);
                    assert(actualEvicted == expectedEvicted);
                }
                else if (op < 16)
                {
                    string actualValue = "unchanged";
                    string expectedValue = "unchanged";
                    const bool actualHit = cache.get(key, actualValue);
                    const bool expectedHit = model.get(key, expectedValue);
                    assert(actualHit == expectedHit);
                    assert(actualValue == expectedValue);
                }
                else if (op < 19)
                {
                    assert(cache.remove(key) == model.remove(key));
                }
                else if (step % 200 == 0)
                {
                    cache.clear();
                    model.clear();
                }

                verifyAgainstReference(cache, model, keySpace, (step % 150 == 0));
            }

            verifyAgainstReference(cache, model, keySpace, true);
        }
    }
}

int main()
{
    testEmptyAndZeroCapacity();
    testFrequencyPromotionAndBucketLifecycle();
    testLRUTieBreakingWithinEqualFrequency();
    testEvictionOrderAndEvictedKeyReporting();
    testRepeatedUpdatesOnFullCacheNeverEvict();
    testCapacityOneEdgeCases();
    testRemovalMinFrequencyAndReinsertion();
    testHashIndexGrowthKeepsEntriesReachable();
    testRandomizedAgainstReferenceModel();

    cout << "All LFU tests passed!" << endl;
    return 0;
}

