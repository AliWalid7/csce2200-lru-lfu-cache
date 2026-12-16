#include "../src/cache/cache_manager.hpp"
#include "../src/app/clock.hpp"
#include "../src/cache/lfu_cache.hpp"
#include "../src/cache/lru_cache.h"

#include <cassert>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

using namespace std;

struct Operation
{
    enum Type
    {
        Put,
        Get,
        Remove
    };

    Type type;
    string key;
    string value;

    Operation(Type opType, const string &opKey, const string &opValue = "")
        : type(opType), key(opKey), value(opValue) {}
};

static vector<string> runScript(ICache *cache, const vector<Operation> &script)
{
    assert(cache != nullptr);
    vector<string> results;

    for (size_t i = 0; i < script.size(); ++i)
    {
        const Operation &op = script[i];
        if (op.type == Operation::Put)
        {
            string evictedKey;
            cache->put(op.key, op.value, &evictedKey);
            results.push_back("PUT:" + evictedKey);
        }
        else if (op.type == Operation::Get)
        {
            string value;
            results.push_back(cache->get(op.key, value) ? ("HIT:" + value) : "MISS");
        }
        else
        {
            results.push_back(cache->remove(op.key) ? "REMOVED" : "ABSENT");
        }
    }

    return results;
}

static void testIdenticalScriptThroughICache()
{
    const vector<Operation> script = {
        Operation(Operation::Put, "A", "Apple"),
        Operation(Operation::Put, "B", "Banana"),
        Operation(Operation::Get, "A"),
        Operation(Operation::Put, "B", "Blueberry"),
        Operation(Operation::Get, "B"),
        Operation(Operation::Get, "missing"),
        Operation(Operation::Remove, "A"),
        Operation(Operation::Get, "A"),
        Operation(Operation::Put, "C", "Cherry"),
        Operation(Operation::Get, "C"),
        Operation(Operation::Remove, "missing")
    };

    LRUCache lru(5);
    LFUCache lfu(5);

    const vector<string> lruResults = runScript(&lru, script);
    const vector<string> lfuResults = runScript(&lfu, script);

    assert(lruResults == lfuResults);
    assert(lru.size() == lfu.size());

    const vector<string> expected = {
        "PUT:", "PUT:", "HIT:Apple", "PUT:", "HIT:Blueberry",
        "MISS", "REMOVED", "MISS", "PUT:", "HIT:Cherry", "ABSENT"
    };
    assert(lruResults == expected);
}

static void testZeroAndOneCapacityParity()
{
    LRUCache zeroLru(0);
    LFUCache zeroLfu(0);
    ICache *zeroCaches[] = {&zeroLru, &zeroLfu};

    for (size_t i = 0; i < 2; ++i)
    {
        string evictedKey = "stale";
        zeroCaches[i]->put("A", "Apple", &evictedKey);
        assert(evictedKey.empty());
        assert(zeroCaches[i]->size() == 0 && zeroCaches[i]->capacity() == 0);
        assert(!zeroCaches[i]->contains("A"));

        string value = "unchanged";
        assert(!zeroCaches[i]->get("A", value) && value == "unchanged");
        assert(!zeroCaches[i]->remove("A"));
    }

    LRUCache oneLru(1);
    LFUCache oneLfu(1);
    ICache *oneCaches[] = {&oneLru, &oneLfu};

    for (size_t i = 0; i < 2; ++i)
    {
        string evictedKey = "stale";
        oneCaches[i]->put("A", "Apple", &evictedKey);
        assert(evictedKey.empty() && oneCaches[i]->size() == 1);

        // Updating the sole key must not evict it.
        evictedKey = "stale";
        oneCaches[i]->put("A", "Apricot", &evictedKey);
        assert(evictedKey.empty() && oneCaches[i]->size() == 1);

        oneCaches[i]->put("B", "Banana", &evictedKey);
        assert(evictedKey == "A");
        assert(!oneCaches[i]->contains("A") && oneCaches[i]->contains("B"));

        string value;
        assert(oneCaches[i]->get("B", value) && value == "Banana");
        assert(oneCaches[i]->remove("B") && oneCaches[i]->size() == 0);
    }
}

static void testRepeatedUpdatesAndReinsertionParity()
{
    LRUCache lru(2);
    LFUCache lfu(2);
    ICache *caches[] = {&lru, &lfu};

    for (size_t i = 0; i < 2; ++i)
    {
        caches[i]->put("A", "v0");
        caches[i]->put("B", "keep");

        string evictedKey;
        for (int step = 1; step <= 10; ++step)
        {
            evictedKey = "stale";
            caches[i]->put("A", "v" + to_string(step), &evictedKey);
            assert(evictedKey.empty() && caches[i]->size() == 2);
        }

        string value;
        assert(caches[i]->get("A", value) && value == "v10");

        assert(caches[i]->remove("A"));
        assert(!caches[i]->contains("A") && !caches[i]->remove("A"));

        caches[i]->put("A", "reborn");
        assert(caches[i]->get("A", value) && value == "reborn");
        assert(caches[i]->size() == 2);
    }
}

static void testClearAndReuseParity()
{
    LRUCache lru(3);
    LFUCache lfu(3);
    ICache *caches[] = {&lru, &lfu};

    for (size_t i = 0; i < 2; ++i)
    {
        caches[i]->put("A", "1");
        caches[i]->put("B", "2");
        caches[i]->clear();

        assert(caches[i]->size() == 0);
        assert(!caches[i]->contains("A") && !caches[i]->contains("B"));

        string value = "unchanged";
        assert(!caches[i]->get("A", value) && value == "unchanged");

        caches[i]->put("C", "3");
        assert(caches[i]->size() == 1);
        assert(caches[i]->get("C", value) && value == "3");
    }
}

static void testDifferentEvictionVictims()
{
    LRUCache lru(3);
    LFUCache lfu(3);
    string value;

    lru.put("A", "Apple");
    lfu.put("A", "Apple");
    lru.put("B", "Banana");
    lfu.put("B", "Banana");

    for (int i = 0; i < 3; ++i)
    {
        assert(lru.get("A", value));
        assert(lfu.get("A", value));
    }
    assert(lru.get("B", value));
    assert(lfu.get("B", value));

    lru.put("C", "Cherry");
    lfu.put("C", "Cherry");

    // A has highest frequency (4) but oldest recency; C has lowest frequency (1)
    // and newest recency. LRU must evict A while LFU must evict C.
    string lruVictim;
    string lfuVictim;
    lru.put("D", "Durian", &lruVictim);
    lfu.put("D", "Durian", &lfuVictim);

    assert(lruVictim == "A");
    assert(lfuVictim == "C");
    assert(!lru.contains("A") && lru.contains("C"));
    assert(lfu.contains("A") && !lfu.contains("C"));
}

static void testScanResistanceDivergence()
{
    LRUCache lru(4);
    LFUCache lfu(4);
    ICache *caches[] = {&lru, &lfu};
    string value;

    for (size_t i = 0; i < 2; ++i)
    {
        caches[i]->put("hot1", "v1");
        caches[i]->put("hot2", "v2");
        for (int pass = 0; pass < 5; ++pass)
        {
            assert(caches[i]->get("hot1", value));
            assert(caches[i]->get("hot2", value));
        }
    }

    for (int k = 0; k < 10; ++k)
    {
        const string scanKey = "scan_" + to_string(k);
        lru.put(scanKey, "cold");
        lfu.put(scanKey, "cold");
    }

    assert(!lru.contains("hot1") && !lru.contains("hot2"));
    assert(lfu.contains("hot1") && lfu.contains("hot2"));
}

// Minimal check that LRUCache and LFUCache are interchangeable inside CacheManager.
// TTL and persistence regression tests belong to the CacheManager test suite.
static void testCacheManagerPolicyInterchangeability()
{
    const char *dbPath = "test_policy_parity.db";
    remove(dbPath);

    storage::BackingStore store;
    assert(store.open(dbPath) == storage::Status::Ok);
    ExpirationManager expiry;
    FakeClock clock(1000);

    CacheManager manager(new LRUCache(2), store, expiry, clock);
    assert(manager.set("k1", "v1", 0) == storage::Status::Ok);
    assert(manager.set("k2", "v2", 0) == storage::Status::Ok);
    assert(manager.set("k3", "v3", 0) == storage::Status::Ok);
    assert(manager.stats().evictions == 1);

    manager.switchPolicy(new LFUCache(2));
    assert(manager.policy()->size() == 0);

    string out;
    assert(manager.get("k1", out) == storage::Status::Ok && out == "v1");
    assert(manager.get("k3", out) == storage::Status::Ok && out == "v3");

    manager.switchPolicy(new LRUCache(2));
    assert(manager.get("k2", out) == storage::Status::Ok && out == "v2");

    store.close();
    remove(dbPath);
}

int main()
{
    testIdenticalScriptThroughICache();
    testZeroAndOneCapacityParity();
    testRepeatedUpdatesAndReinsertionParity();
    testClearAndReuseParity();
    testDifferentEvictionVictims();
    testScanResistanceDivergence();
    testCacheManagerPolicyInterchangeability();

    cout << "All cache policy parity tests passed!" << endl;
    return 0;
}

