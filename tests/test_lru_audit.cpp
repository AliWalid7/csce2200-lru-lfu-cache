// Audit / regression tests for LRUCache (owner: Youanes).
// Randomised model check against a trivially-correct reference (a vector kept
// in MRU-first order) plus targeted boundary cases. Test-only use of std::vector.
#include "../src/cache/lru_cache.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
using namespace std;

static int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static vector<string> order(const LRUCache &c) {
    vector<string> v;
    for (DoublyLinkedList::Node *n = c.order().head(); n; n = n->next) v.push_back(n->key);
    return v;
}

static void testOrderAfterGetSetUpdate() {
    LRUCache c(3); string v;
    c.put("a", "1"); c.put("b", "2"); c.put("c", "3");
    CHECK((order(c) == vector<string>{"c", "b", "a"}));
    CHECK(c.get("a", v) && v == "1");                      // GET promotes
    CHECK((order(c) == vector<string>{"a", "c", "b"}));
    c.put("b", "22");                                      // update promotes + replaces value
    CHECK((order(c) == vector<string>{"b", "a", "c"}));
    CHECK(c.get("b", v) && v == "22");
    CHECK(!c.get("zzz", v));                               // miss must not reorder
    CHECK((order(c) == vector<string>{"b", "a", "c"}));
    CHECK(c.contains("c"));                                // contains must not reorder
    CHECK((order(c) == vector<string>{"b", "a", "c"}));
    CHECK(c.validate());
}

static void testEvictsExactlyLeastRecent() {
    LRUCache c(3); string v, ev;
    c.put("a", "1"); c.put("b", "2"); c.put("c", "3");
    c.get("a", v);                                          // LRU is now b
    c.put("d", "4", &ev);
    CHECK(ev == "b");
    CHECK(!c.contains("b") && c.contains("a") && c.contains("c") && c.contains("d"));
    c.put("a", "x", &ev);                                   // update at capacity: no eviction
    CHECK(ev.empty() && c.size() == 3);
    c.put("e", "5", &ev);                                   // LRU is c
    CHECK(ev == "c");
    CHECK(c.validate());
}

static void testEvictedKeyOutputIsResetEveryCall() {
    LRUCache c(1); string ev = "stale";
    c.put("a", "1", &ev); CHECK(ev.empty());                // insert w/o eviction clears out-param
    c.put("b", "2", &ev); CHECK(ev == "a");
    c.put("b", "3", &ev); CHECK(ev.empty());                // update clears it too
    LRUCache z(0); ev = "stale";
    z.put("a", "1", &ev); CHECK(ev.empty() && z.size() == 0);
}

static void testDeletionAtEveryPosition() {
    for (int pos = 0; pos < 4; ++pos) {
        LRUCache c(4); string v;
        const char *keys[] = {"a", "b", "c", "d"};
        for (int i = 0; i < 4; ++i) c.put(keys[i], "v");    // order d c b a
        string victim = order(c)[pos];
        CHECK(c.remove(victim));
        CHECK(!c.remove(victim));                           // second delete is a clean miss
        CHECK(!c.contains(victim) && c.size() == 3 && c.validate());
        c.put("n1", "v"); CHECK(c.size() == 4 && c.validate());
        string ev; c.put("n2", "v", &ev);
        CHECK(!ev.empty() && c.validate());                 // list tail still correct
    }
    LRUCache one(1); one.put("a", "1");
    CHECK(one.remove("a") && one.size() == 0 && one.order().head() == 0 && one.order().tail() == 0);
    one.put("b", "2"); CHECK(one.validate() && one.contains("b"));
}

static void testCapacityBoundaries() {
    LRUCache one(1); string v, ev;
    one.put("a", "1"); one.put("b", "2", &ev);
    CHECK(ev == "a" && one.size() == 1 && one.contains("b") && one.validate());
    CHECK(one.get("b", v) && v == "2");
    one.put("b", "3", &ev); CHECK(ev.empty() && one.get("b", v) && v == "3");
    LRUCache zero(0);
    zero.put("a", "1"); CHECK(!zero.contains("a") && zero.size() == 0 && !zero.get("a", v) && zero.validate());
    CHECK(!zero.remove("a"));
    LRUCache c(2); c.put("a", "1"); c.put("b", "2"); c.clear();
    CHECK(c.size() == 0 && c.validate() && !c.contains("a"));
    c.put("x", "1"); c.put("y", "2"); c.put("z", "3", &ev);
    CHECK(ev == "x" && c.validate());                       // fully reusable after clear()
}

static void testEmptyKeyAndValue() {
    LRUCache c(2); string v;
    c.put("", "empty-key"); CHECK(c.get("", v) && v == "empty-key");
    c.put("k", ""); CHECK(c.get("k", v) && v.empty());
    CHECK(c.validate());
}

// Reference model: vector<pair<key,val>> in MRU-first order.
struct Model {
    size_t cap; vector<pair<string, string> > items;
    explicit Model(size_t c) : cap(c) {}
    int find(const string &k) const { for (size_t i = 0; i < items.size(); ++i) if (items[i].first == k) return (int)i; return -1; }
    bool get(const string &k, string &v) { int i = find(k); if (i < 0) return false; pair<string,string> p = items[i]; items.erase(items.begin() + i); items.insert(items.begin(), p); v = p.second; return true; }
    string put(const string &k, const string &v) {
        string ev; if (cap == 0) return ev;
        int i = find(k);
        if (i >= 0) items.erase(items.begin() + i);
        else if (items.size() == cap) { ev = items.back().first; items.pop_back(); }
        items.insert(items.begin(), make_pair(k, v)); return ev;
    }
    bool remove(const string &k) { int i = find(k); if (i < 0) return false; items.erase(items.begin() + i); return true; }
};

static void testRandomisedAgainstModel() {
    const size_t caps[] = {0, 1, 2, 3, 7, 32};
    for (size_t ci = 0; ci < sizeof(caps) / sizeof(caps[0]); ++ci) {
        for (unsigned seed = 1; seed <= 20; ++seed) {
            srand(seed * 7919 + (unsigned)ci);
            LRUCache c(caps[ci]); Model m(caps[ci]);
            for (int step = 0; step < 1500; ++step) {
                string k = "k" + to_string(rand() % (int)(caps[ci] * 2 + 3));
                int op = rand() % 10; string v1, v2;
                if (op < 4) { string val = "v" + to_string(step); string ev; c.put(k, val, &ev); string mev = m.put(k, val); CHECK(ev == mev); }
                else if (op < 8) { bool a = c.get(k, v1), b = m.get(k, v2); CHECK(a == b && (!a || v1 == v2)); }
                else if (op < 9) { CHECK(c.remove(k) == m.remove(k)); }
                else { CHECK(c.contains(k) == (m.find(k) >= 0)); }
                if (!c.validate()) { CHECK(false); return; }
                vector<string> o = order(c);
                bool same = o.size() == m.items.size();
                for (size_t i = 0; same && i < o.size(); ++i) same = (o[i] == m.items[i].first);
                if (!same) { CHECK(false); printf("  order diverged cap=%zu seed=%u step=%d\n", caps[ci], seed, step); return; }
            }
        }
    }
    CHECK(true);
}

int main() {
    testOrderAfterGetSetUpdate();
    testEvictsExactlyLeastRecent();
    testEvictedKeyOutputIsResetEveryCall();
    testDeletionAtEveryPosition();
    testCapacityBoundaries();
    testEmptyKeyAndValue();
    testRandomisedAgainstModel();
    printf("test_lru_audit: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
