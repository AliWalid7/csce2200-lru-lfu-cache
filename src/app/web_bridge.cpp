/*
    web_bridge: line-oriented JSON front door to the real cache engine.

    This is the integration contract for the browser UI (see docs/frontend.md).
    It is NOT a second cache implementation: it builds exactly the same pieces
    as main.cpp (CacheManager + LRUCache/LFUCache + ExpirationManager +
    BackingStore) and stays alive between requests, so cache state persists.

    Protocol: one request per stdin line, one JSON object per stdout line.
      Request grammar = the CLI grammar from cli.h (SET/GET/DEL/POLICY/SWEEP/
      ADVANCE/STATS), parsed by the same parseLine(), plus:
        SNAPSHOT                          state only, no operation
        REPLAY <capacity> <key> <key>...  run one key sequence through fresh
                                          LRU and LFU caches (identical input)
      RUN and EXIT-from-browser are refused on purpose.
    Response: {"event":{...},"state":{...}}  (REPLAY: {"event":{...},"replay":{...},"state":{...}})

    Everything in "state" is read from the live engine objects. Two things the
    engine does not expose are derived here and flagged as such:
      * the NAME of an evicted key (CacheManager only counts evictions): found
        by diffing ICache::contains() over the keys this session has touched;
      * per-policy counters: engine counters are cumulative, so each delta is
        attributed to whichever policy was active when it happened.
*/
#include "cli.h"
#include "clock.hpp"
#include "../cache/cache_manager.hpp"
#include "../cache/lru_cache.h"
#include "../cache/lfu_cache.hpp"
#include "../storage/backing_store.h"

#include <cstdio>
#include <iostream>
#include <set>
#include <sstream>
#include <vector>
using namespace std;

// ---------------------------------------------------------------- JSON out
static string jstr(const string &s)
{
    string o = "\"";
    for (size_t i = 0; i < s.size(); ++i)
    {
        unsigned char c = (unsigned char)s[i];
        if (c == '"') o += "\\\"";
        else if (c == '\\') o += "\\\\";
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else if (c == '\t') o += "\\t";
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o + "\"";
}
static string jnum(uint64_t v) { return to_string((unsigned long long)v); }
static string jdbl(double v) { char b[32]; snprintf(b, sizeof b, "%.6f", v); return b; }
static string jbool(bool b) { return b ? "true" : "false"; }

// ---------------------------------------------------------------- bridge
struct Tally { uint64_t hits, misses, evictions, expirations; Tally() : hits(0), misses(0), evictions(0), expirations(0) {} };

class Bridge
{
public:
    Bridge(const Options &o, storage::BackingStore &store, storage::Status opened, Clock &clock, FakeClock *fake)
        : opts_(o), store_(store), opened_(opened), clock_(clock), fake_(fake), policyName_(o.policy),
          manager_(makeCache(o.policy, o.capacity), store, expiry_, clock)
    {
        last_ = manager_.stats();
    }

    // Returns false when the bridge should stop.
    bool handle(const string &line, string &out)
    {
        size_t b = line.find_first_not_of(" \t\r\n");
        if (b == string::npos) return true;
        string trimmed = line.substr(b);
        while (!trimmed.empty() && (trimmed[trimmed.size() - 1] == '\r' || trimmed[trimmed.size() - 1] == ' ')) trimmed.erase(trimmed.size() - 1);

        if (trimmed == "SNAPSHOT") { out = "{\"event\":{\"op\":\"SNAPSHOT\",\"ok\":true,\"result\":\"SNAPSHOT\"},\"state\":" + state() + "}"; return true; }
        if (trimmed.compare(0, 7, "REPLAY ") == 0) { out = replay(trimmed.substr(7)); return true; }

        Command c = parseLine(trimmed);
        if (c.type == CommandType::Empty) return true;
        if (c.type == CommandType::Exit) { out = "{\"event\":{\"op\":\"EXIT\",\"ok\":true,\"result\":\"BYE\"},\"state\":" + state() + "}"; return false; }
        out = execute(c);
        return true;
    }

private:
    Options opts_;
    storage::BackingStore &store_;
    storage::Status opened_;
    Clock &clock_;
    FakeClock *fake_;
    string policyName_;
    ExpirationManager expiry_;
    CacheManager manager_;
    set<string> known_;       // keys touched this session (superset of cache contents)
    CacheStats last_;         // counters at the previous operation
    Tally tally_[2];          // [0]=lru [1]=lfu, deltas attributed to the active policy

    static ICache *makeCache(const string &p, size_t cap)
    {
        if (p == "lfu") return new LFUCache(cap);
        return new LRUCache(cap);
    }

    set<string> cachedKeys() const
    {
        set<string> r;
        const ICache *p = manager_.policy();
        for (set<string>::const_iterator it = known_.begin(); it != known_.end(); ++it)
            if (p && p->contains(*it)) r.insert(*it);
        return r;
    }

    set<string> scheduledKeys() const
    {
        set<string> r;
        const ExpiryHeap &h = expiry_.heap();
        for (size_t i = 0; i < h.size(); ++i) r.insert(h.at(i).key);
        return r;
    }

    string execute(const Command &c)
    {
        const set<string> before = cachedKeys();
        const set<string> schedBefore = scheduledKeys();
        const CacheStats s0 = manager_.stats();
        string op, result = "OK", err, value, errName;
        bool ok = true;
        bool hasValue = false;
        uint64_t sweepCount = 0;

        switch (c.type)
        {
        case CommandType::Set:
        {
            op = "SET"; known_.insert(c.key);
            storage::Status st = manager_.set(c.key, c.value, c.hasTtl ? c.ttl : 0);
            if (st != storage::Status::Ok) { ok = false; errName = storage::statusName(st); result = "ERROR"; }
            break;
        }
        case CommandType::Get:
        {
            op = "GET"; known_.insert(c.key);
            string v;
            storage::Status st = manager_.get(c.key, v);
            if (st == storage::Status::Ok)
            {
                hasValue = true; value = v;
                result = (manager_.stats().hits > s0.hits) ? "HIT" : "MISS_STORE";
            }
            else if (st == storage::Status::NotFound) result = "NOT_FOUND";
            else { ok = false; errName = storage::statusName(st); result = "ERROR"; }
            break;
        }
        case CommandType::Del:
        {
            op = "DEL";
            storage::Status st = manager_.del(c.key);
            if (st == storage::Status::Ok) result = "DELETED";
            else if (st == storage::Status::NotFound) result = "NOT_FOUND";
            else { ok = false; errName = storage::statusName(st); result = "ERROR"; }
            break;
        }
        case CommandType::Policy:
            op = "POLICY"; manager_.switchPolicy(makeCache(c.policy, opts_.capacity)); policyName_ = c.policy;
            result = "POLICY"; known_.clear(); value = c.policy; hasValue = true;
            break;
        case CommandType::Sweep:
            op = "SWEEP"; sweepCount = manager_.sweep(); result = "EXPIRED"; break;
        case CommandType::Advance:
            op = "ADVANCE";
            if (!fake_) { ok = false; errName = "NotFakeClock"; result = "ERROR"; }
            else { fake_->advance(c.seconds); result = "TIME"; }
            break;
        case CommandType::Stats:
            op = "STATS"; result = "STATS"; break;
        case CommandType::Run:
            op = "RUN"; ok = false; errName = "RunNotSupportedInBridge"; result = "ERROR"; break;
        case CommandType::Help:
            op = "HELP"; result = "HELP"; break;
        case CommandType::Invalid:
            op = "INVALID"; ok = false; errName = c.errorName; result = "ERROR"; break;
        default: break;
        }

        // Attribute counter deltas to the policy that was active during this op.
        const CacheStats s1 = manager_.stats();
        Tally &t = tally_[(policyName_ == "lfu") ? 1 : 0];
        if (c.type == CommandType::Policy) { /* counters unchanged by a switch */ }
        t.hits += s1.hits - s0.hits; t.misses += s1.misses - s0.misses;
        t.evictions += s1.evictions - s0.evictions; t.expirations += s1.expirations - s0.expirations;

        // Name evicted / expired keys by diffing observable engine state.
        const set<string> after = cachedKeys();
        vector<string> evicted;
        if (s1.evictions > s0.evictions && c.type != CommandType::Policy)
            for (set<string>::const_iterator it = before.begin(); it != before.end(); ++it)
                if (!after.count(*it) && !(c.type == CommandType::Del && *it == c.key) && !(c.type == CommandType::Get && *it == c.key)) evicted.push_back(*it);
        vector<string> expired;
        if (s1.expirations > s0.expirations)
        {
            const set<string> schedAfter = scheduledKeys();
            for (set<string>::const_iterator it = before.begin(); it != before.end(); ++it)
                if (!after.count(*it) && c.type != CommandType::Del) { bool isEv = false; for (size_t i = 0; i < evicted.size(); ++i) if (evicted[i] == *it) isEv = true; if (!isEv) expired.push_back(*it); }
            for (set<string>::const_iterator it = schedBefore.begin(); it != schedBefore.end(); ++it)
                if (!schedAfter.count(*it) && !after.count(*it)) { bool dup = false; for (size_t i = 0; i < expired.size(); ++i) if (expired[i] == *it) dup = true; for (size_t i = 0; i < evicted.size(); ++i) if (evicted[i] == *it) dup = true; if (!dup && !(c.type == CommandType::Set || c.type == CommandType::Del) ) expired.push_back(*it); }
        }
        // prune keys that are no longer cached (SET/GET re-add them)
        known_ = after;

        ostringstream e;
        e << "{\"op\":" << jstr(op) << ",\"ok\":" << jbool(ok) << ",\"result\":" << jstr(result);
        if (c.type == CommandType::Set || c.type == CommandType::Get || c.type == CommandType::Del) e << ",\"key\":" << jstr(c.key);
        if (c.type == CommandType::Set) e << ",\"value\":" << jstr(c.value) << ",\"ttl\":" << (c.hasTtl ? jnum(c.ttl) : string("null"));
        if (c.type == CommandType::Get || c.type == CommandType::Policy) e << ",\"value\":" << (hasValue ? jstr(value) : string("null"));
        if (c.type == CommandType::Sweep) e << ",\"count\":" << jnum(sweepCount);
        e << ",\"evictedKeys\":[";
        for (size_t i = 0; i < evicted.size(); ++i) e << (i ? "," : "") << jstr(evicted[i]);
        e << "],\"evictionCount\":" << jnum(s1.evictions - s0.evictions);
        e << ",\"expiredKeys\":[";
        for (size_t i = 0; i < expired.size(); ++i) e << (i ? "," : "") << jstr(expired[i]);
        e << "],\"expirationCount\":" << jnum(s1.expirations - s0.expirations);
        e << ",\"error\":" << (ok ? string("null") : jstr(errName));
        e << ",\"clock\":" << jnum(clock_.now()) << "}";
        return "{\"event\":" + e.str() + ",\"state\":" + state() + "}";
    }

    string state()
    {
        const ICache *p = manager_.policy();
        const CacheStats &s = manager_.stats();
        const LRUCache *lru = dynamic_cast<const LRUCache *>(p);
        const LFUCache *lfu = dynamic_cast<const LFUCache *>(p);
        ostringstream o;
        o << "{\"policy\":" << jstr(policyName_) << ",\"capacity\":" << jnum(p->capacity()) << ",\"size\":" << jnum(p->size());
        o << ",\"clock\":{\"mode\":" << jstr(fake_ ? "fake" : "system") << ",\"now\":" << jnum(clock_.now()) << "}";
        o << ",\"stats\":{\"hits\":" << jnum(s.hits) << ",\"misses\":" << jnum(s.misses) << ",\"hitRate\":" << jdbl(s.hitRate())
          << ",\"evictions\":" << jnum(s.evictions) << ",\"expirations\":" << jnum(s.expirations)
          << ",\"storeReads\":" << jnum(store_.diskReads()) << ",\"storeWrites\":" << jnum(store_.diskWrites()) << "}";
        o << ",\"perPolicy\":{";
        for (int i = 0; i < 2; ++i)
        {
            const Tally &t = tally_[i]; uint64_t tot = t.hits + t.misses;
            o << (i ? "," : "") << (i ? "\"lfu\"" : "\"lru\"") << ":{\"hits\":" << jnum(t.hits) << ",\"misses\":" << jnum(t.misses)
              << ",\"hitRate\":" << jdbl(tot ? (double)t.hits / tot : 0.0) << ",\"evictions\":" << jnum(t.evictions) << ",\"expirations\":" << jnum(t.expirations) << "}";
        }
        o << "}";
        o << ",\"store\":{\"path\":" << jstr(opts_.dbPath) << ",\"openStatus\":" << jstr(storage::statusName(opened_))
          << ",\"records\":" << jnum(store_.count()) << ",\"fileSize\":" << jnum(store_.fileSize()) << ",\"discardedBytes\":" << jnum(store_.discardedBytes()) << "}";

        // entries: real order for LRU (MRU first); real frequencies for LFU
        o << ",\"entries\":[";
        bool first = true;
        if (lru)
        {
            size_t rank = 0;
            for (DoublyLinkedList::Node *n = lru->order().head(); n; n = n->next, ++rank)
            {
                o << (first ? "" : ",") << "{\"key\":" << jstr(n->key) << ",\"value\":" << jstr(n->data) << ",\"rank\":" << rank
                  << ",\"expiry\":" << (expiry_.contains(n->key) ? jnum(expiry_.expiryOf(n->key)) : string("null")) << "}";
                first = false;
            }
        }
        else
        {
            for (set<string>::const_iterator it = known_.begin(); it != known_.end(); ++it)
            {
                if (!p->contains(*it)) continue;
                o << (first ? "" : ",") << "{\"key\":" << jstr(*it) << ",\"value\":null,\"freq\":" << jnum(lfu ? lfu->frequencyOf(*it) : 0)
                  << ",\"expiry\":" << (expiry_.contains(*it) ? jnum(expiry_.expiryOf(*it)) : string("null")) << "}";
                first = false;
            }
        }
        o << "]";
        o << ",\"lru\":" << (lru ? "{\"valid\":" + jbool(lru->validate()) + "}" : string("null"));
        o << ",\"lfu\":" << (lfu ? "{\"valid\":" + jbool(lfu->validate()) + ",\"minFrequency\":" + jnum(lfu->minFrequency()) + "}" : string("null"));

        const ExpiryHeap &h = expiry_.heap();
        o << ",\"heap\":{\"valid\":" << jbool(expiry_.validate()) << ",\"size\":" << jnum(h.size()) << ",\"nodes\":[";
        for (size_t i = 0; i < h.size(); ++i)
            o << (i ? "," : "") << "{\"index\":" << i << ",\"key\":" << jstr(h.at(i).key) << ",\"expiry\":" << jnum(h.at(i).expiry) << "}";
        o << "]}}";
        return o.str();
    }

    template <typename C>
    static void runReplay(size_t cap, const vector<string> &keys, ostringstream &o)
    {
        C cache(cap); string v, ev; uint64_t hits = 0, evictions = 0; string trace;
        for (size_t i = 0; i < keys.size(); ++i)
        {
            if (cache.get(keys[i], v)) { ++hits; if (trace.size() < 400) trace += 'H'; }
            else { ev.clear(); cache.put(keys[i], "v", &ev); if (!ev.empty()) ++evictions; if (trace.size() < 400) trace += 'M'; }
        }
        o << "{\"hits\":" << jnum(hits) << ",\"misses\":" << jnum(keys.size() - hits) << ",\"hitRate\":" << jdbl(keys.empty() ? 0.0 : (double)hits / keys.size())
          << ",\"evictions\":" << jnum(evictions) << ",\"finalSize\":" << jnum(cache.size()) << ",\"trace\":" << jstr(trace) << "}";
    }

    string replay(const string &args)
    {
        istringstream in(args); size_t cap = 0; string tok; vector<string> keys;
        if (!(in >> cap) || cap == 0 || cap > 100000)
            return "{\"event\":{\"op\":\"REPLAY\",\"ok\":false,\"result\":\"ERROR\",\"error\":\"BadReplayCapacity\"},\"state\":" + state() + "}";
        while (in >> tok) { keys.push_back(tok); if (keys.size() > 50000) break; }
        if (keys.empty())
            return "{\"event\":{\"op\":\"REPLAY\",\"ok\":false,\"result\":\"ERROR\",\"error\":\"EmptyReplay\"},\"state\":" + state() + "}";
        ostringstream o;
        o << "{\"event\":{\"op\":\"REPLAY\",\"ok\":true,\"result\":\"REPLAY\",\"error\":null},\"replay\":{\"capacity\":" << jnum(cap) << ",\"operations\":" << jnum(keys.size()) << ",\"lru\":";
        runReplay<LRUCache>(cap, keys, o); o << ",\"lfu\":"; runReplay<LFUCache>(cap, keys, o);
        o << "},\"state\":" << state() << "}";
        return o.str();
    }
};

int main(int argc, char **argv)
{
    Options options = parseArgs(argc, argv);
    if (!options.ok)
    {
        cout << "{\"fatal\":" << jstr(options.errorName) << "}" << endl;
        return 1;
    }
    if (options.capacity == 0 || options.capacity > 1000000)
    {
        cout << "{\"fatal\":\"CapacityOutOfRange\"}" << endl;
        return 1;
    }
    storage::BackingStore store;
    storage::Status opened = store.open(options.dbPath.c_str());
    if (opened != storage::Status::Ok && opened != storage::Status::Recovered)
    {
        cout << "{\"fatal\":" << jstr(storage::statusName(opened)) << "}" << endl;
        return 1;
    }
    SystemClock systemClock; FakeClock fakeClock(1000);
    Clock *clock = options.fakeClock ? (Clock *)&fakeClock : (Clock *)&systemClock;
    FakeClock *fake = options.fakeClock ? &fakeClock : 0;
    Bridge bridge(options, store, opened, *clock, fake);

    cout << "{\"ready\":true}" << endl;
    string line, out;
    while (getline(cin, line))
    {
        out.clear();
        bool keepGoing = bridge.handle(line, out);
        if (!out.empty()) cout << out << endl;
        if (!keepGoing) break;
    }
    store.close();
    return 0;
}
