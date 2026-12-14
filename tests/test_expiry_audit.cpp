// Audit / regression tests for ExpiryHeap and ExpirationManager (owner: Youanes),
// plus TTL interaction tests through CacheManager (found by this audit; any
// failure there belongs to the CacheManager owner).
#include "../src/cache/cache_manager.hpp"
#include "../src/cache/lru_cache.h"
#include "../src/cache/lfu_cache.hpp"
#include "../src/app/clock.hpp"
#include "../src/structures/indexed_min_heap.hpp"   // deliberately included after expiration_manager.hpp: guards must work
#include <cstdio>
#include <cstdlib>
#include <map>
#include <vector>
using namespace std;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

struct Collect : ExpiryListener { vector<string> keys; void onExpired(const string &k) { keys.push_back(k); } };

static void testRegressionRemoveAliasedKey() {
    // Bug found by audit: remove(peek().key) passed a reference into the heap's
    // own array; swapEntries() overwrote it and corrupted the index map (null deref).
    ExpiryHeap h;
    h.upsert("a", 5); h.upsert("b", 6); h.upsert("c", 7);
    CHECK(h.remove(h.peek().key));
    CHECK(h.validate() && h.size() == 2 && !h.contains("a") && h.contains("b") && h.contains("c"));
    ExpirationManager m;
    m.setExpiry("x", 1); m.setExpiry("y", 2); m.setExpiry("z", 3);
    for (int i = 0; i < 3; ++i) m.cancel(m.heap().at(0).key);
    CHECK(m.size() == 0 && m.validate());
    ExpiryHeap h2; h2.upsert("only", 9);
    CHECK(h2.remove(h2.at(0).key) && h2.empty() && h2.validate());
}

static void testEmptyAndSingle() {
    ExpirationManager m; Collect c; uint64_t t = 99;
    CHECK(m.size() == 0 && !m.nextExpiry(t) && t == 99);
    bool threw = false; try { m.nextExpiry(); } catch (const runtime_error &) { threw = true; }
    CHECK(threw);
    CHECK(m.sweep(1000, &c) == 0 && c.keys.empty());
    m.cancel("nothing");                                   // cancelling a missing key is a no-op
    CHECK(m.validate());
    m.setExpiry("a", 10);
    CHECK(m.nextExpiry(t) && t == 10 && m.contains("a") && m.expiryOf("a") == 10);
    CHECK(m.sweep(9, &c) == 0);                             // strictly before deadline
    CHECK(m.sweep(10, &c) == 1 && c.keys.size() == 1);      // deadline is inclusive (matches isExpired)
    CHECK(m.size() == 0 && m.validate());
    ExpiryHeap h; threw = false;
    try { h.expiryOf("missing"); } catch (const runtime_error &) { threw = true; }
    CHECK(threw);
    threw = false; try { h.at(0); } catch (const out_of_range &) { threw = true; }
    CHECK(threw);
}

static void testRepeatedTtlUpdates() {
    ExpirationManager m; Collect c;
    m.setExpiry("a", 50); m.setExpiry("b", 60); m.setExpiry("c", 70);
    for (int i = 0; i < 200; ++i) { m.setExpiry("a", 50 + (i * 37) % 100); CHECK(m.validate()); CHECK(m.size() == 3); }
    m.setExpiry("a", 5);  CHECK(m.nextExpiry() == 5);       // pulled to root
    m.setExpiry("a", 500); CHECK(m.nextExpiry() == 60);     // pushed to leaf
    m.setExpiry("c", 1);  CHECK(m.nextExpiry() == 1 && m.validate());
    CHECK(m.sweep(65, &c) == 2 && c.keys[0] == "c" && c.keys[1] == "b");
    CHECK(m.size() == 1 && m.contains("a") && m.expiryOf("a") == 500);
}

static void testSweepOrderAndClear() {
    ExpirationManager m; Collect c;
    for (int i = 20; i >= 1; --i) m.setExpiry("k" + to_string(i), i * 10);
    CHECK(m.sweep(100, &c) == 10);
    for (size_t i = 0; i < c.keys.size(); ++i) CHECK(c.keys[i] == "k" + to_string(i + 1));  // ascending deadlines
    m.clear(); CHECK(m.size() == 0 && m.validate());
    m.setExpiry("again", 3); CHECK(m.size() == 1 && m.validate());   // reusable after clear
    CHECK(m.sweep(5, 0) == 1);                                        // null listener is tolerated
}

static void testRandomisedAgainstModel() {
    for (unsigned seed = 1; seed <= 40; ++seed) {
        srand(seed); ExpirationManager m; map<string, uint64_t> model; Collect c;
        for (int step = 0; step < 800; ++step) {
            string k = "k" + to_string(rand() % 25); int op = rand() % 10;
            if (op < 5) { uint64_t t = 1 + rand() % 200; m.setExpiry(k, t); model[k] = t; }
            else if (op < 8) { m.cancel(k); model.erase(k); }
            else if (op < 9) {
                uint64_t now = rand() % 200; c.keys.clear(); size_t n = m.sweep(now, &c);
                size_t expect = 0; for (map<string,uint64_t>::iterator it = model.begin(); it != model.end();) { if (it->second <= now) { ++expect; model.erase(it++); } else ++it; }
                CHECK(n == expect && c.keys.size() == expect);
            } else { CHECK(m.contains(k) == (model.count(k) > 0)); if (model.count(k)) CHECK(m.expiryOf(k) == model[k]); }
            if (!m.validate() || m.size() != model.size()) { CHECK(false); return; }
            uint64_t t; bool has = m.nextExpiry(t);
            CHECK(has == !model.empty());
            if (has) { uint64_t mn = ~(uint64_t)0; for (map<string,uint64_t>::iterator it = model.begin(); it != model.end(); ++it) if (it->second < mn) mn = it->second; CHECK(t == mn); }
        }
    }
}

// ---- TTL behaviour through the real CacheManager (fake clock) ----
struct Rig {
    FakeClock clock; storage::BackingStore store; ExpirationManager exp; CacheManager *mgr; string path;
    Rig(ICache *policy, const char *name) : clock(1000), path(name) { remove(path.c_str()); store.open(path.c_str()); mgr = new CacheManager(policy, store, exp, clock); }
    ~Rig() { delete mgr; store.close(); remove(path.c_str()); }
};

static void testTtlLifecycleThroughManager() {
    Rig r(new LRUCache(4), "audit_ttl.db"); string v;
    CHECK(r.mgr->set("a", "1", 10) == storage::Status::Ok);
    CHECK(r.exp.contains("a") && r.exp.expiryOf("a") == 1010);
    r.mgr->set("a", "2", 30);                                  // TTL extended
    CHECK(r.exp.expiryOf("a") == 1030 && r.exp.size() == 1);
    r.clock.advance(15); CHECK(r.mgr->sweep() == 0);
    CHECK(r.mgr->get("a", v) == storage::Status::Ok && v == "2");
    r.mgr->set("a", "3");                                      // TTL removed
    CHECK(!r.exp.contains("a") && r.exp.size() == 0);
    r.clock.advance(1000); CHECK(r.mgr->sweep() == 0);
    CHECK(r.mgr->get("a", v) == storage::Status::Ok && v == "3");
    r.mgr->set("b", "x", 5); CHECK(r.mgr->del("b") == storage::Status::Ok);
    CHECK(!r.exp.contains("b")); r.clock.advance(10); CHECK(r.mgr->sweep() == 0);
    r.mgr->set("c", "x", 5); r.clock.advance(5);
    CHECK(r.mgr->get("c", v) == storage::Status::NotFound);    // lazy expiry on GET at the deadline
    CHECK(!r.exp.contains("c") && r.mgr->stats().expirations == 1);
    CHECK(r.exp.validate());
}

static void testEvictionCancelsExpiryEntry() {
    Rig r(new LRUCache(2), "audit_evict.db"); string v;
    r.mgr->set("a", "1", 100); r.mgr->set("b", "2", 100); r.mgr->set("c", "3", 100);   // evicts a
    CHECK(!r.exp.contains("a") && r.exp.contains("b") && r.exp.contains("c") && r.exp.size() == 2);
    r.clock.advance(100);
    CHECK(r.mgr->get("a", v) == storage::Status::NotFound);    // store copy still enforces its TTL
    CHECK(r.exp.validate());
}

static void testPolicySwitchDropsExpiryButStoreStillEnforcesTtl() {
    Rig r(new LRUCache(4), "audit_switch.db"); string v;
    r.mgr->set("a", "1", 10);
    r.mgr->switchPolicy(new LFUCache(4));
    CHECK(r.exp.size() == 0);                                  // documented: switchPolicy clears the heap
    CHECK(r.mgr->get("a", v) == storage::Status::Ok && v == "1");   // refilled from store
    CHECK(r.exp.contains("a") && r.exp.expiryOf("a") == 1010);       // TTL re-armed from the stored record
    r.clock.advance(10); CHECK(r.mgr->sweep() == 1);
    CHECK(r.mgr->get("a", v) == storage::Status::NotFound);
    r.mgr->set("b", "1", 10); r.mgr->switchPolicy(new LRUCache(4)); r.clock.advance(20);
    CHECK(r.mgr->get("b", v) == storage::Status::NotFound);          // expired while heap was empty: lazy path
    CHECK(r.exp.validate());
}

int main() {
    testRegressionRemoveAliasedKey();
    testEmptyAndSingle();
    testRepeatedTtlUpdates();
    testSweepOrderAndClear();
    testRandomisedAgainstModel();
    testTtlLifecycleThroughManager();
    testEvictionCancelsExpiryEntry();
    testPolicySwitchDropsExpiryButStoreStillEnforcesTtl();
    printf("test_expiry_audit: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
