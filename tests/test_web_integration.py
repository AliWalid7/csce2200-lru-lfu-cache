"""Integration tests: browser adapter <-> real C++ engine (bin/web_bridge).

Run:  make test-web      (builds bin/web_bridge first)
Each test class starts its own server + engine on a free port with a throw-away
database, so nothing touches data/ or other tests.
"""
import json
import os
import random
import re
import signal
import subprocess
import sys
import tempfile
import time
import unittest
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BRIDGE = ROOT / "bin" / "web_bridge"


class Server:
    def __init__(self, capacity=4, policy="lru", fake=True, db=None):
        self.tmp = tempfile.TemporaryDirectory()
        self.db = db or os.path.join(self.tmp.name, "t.db")
        args = [sys.executable, "-u", str(ROOT / "frontend" / "server.py"), "--port", "0", "--capacity", str(capacity),
                "--policy", policy, "--db", self.db]
        if fake:
            args.append("--fake-clock")
        env = dict(os.environ, CACHEUI_QUIET="1")
        self.proc = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, text=True)
        line = self.proc.stdout.readline()
        m = re.search(r"http://127\.0\.0\.1:(\d+)", line)
        if not m:
            raise RuntimeError("server did not start: " + line)
        self.base = "http://127.0.0.1:" + m.group(1)

    def call(self, path, body=None, headers=None, raw=False):
        req = urllib.request.Request(self.base + path, data=None if body is None else json.dumps(body).encode(),
                                     headers=dict({"Content-Type": "application/json"}, **(headers or {})))
        try:
            with urllib.request.urlopen(req, timeout=15) as r:
                data = r.read()
                return r.status, (data if raw else json.loads(data))
        except urllib.error.HTTPError as e:
            return e.code, json.loads(e.read() or b"{}")

    def op(self, **kw):
        code, r = self.call("/api/op", kw)
        return code, r

    def ev(self, **kw):
        code, r = self.op(**kw)
        assert code == 200, (code, r)
        return r["event"], r["state"]

    def stop(self):
        self.proc.send_signal(signal.SIGINT)
        try:
            self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.proc.kill()
        self.proc.stdout.close()
        self.tmp.cleanup()


@unittest.skipUnless(BRIDGE.exists(), "run `make web-bridge` first")
class EngineBehaviour(unittest.TestCase):
    def setUp(self):
        self.s = Server(capacity=3)

    def tearDown(self):
        self.s.stop()

    def test_state_persists_between_requests(self):
        self.s.ev(op="SET", key="a", value="1")
        ev, st = self.s.ev(op="GET", key="a")          # a separate HTTP request
        self.assertEqual(ev["result"], "HIT")
        self.assertEqual(ev["value"], "1")
        self.assertEqual(st["stats"]["hits"], 1)
        self.assertEqual([e["key"] for e in st["entries"]], ["a"])

    def test_lru_order_and_named_eviction(self):
        for k in "abc":
            self.s.ev(op="SET", key=k, value=k.upper())
        self.s.ev(op="GET", key="a")                    # a is now MRU, b is LRU
        ev, st = self.s.ev(op="SET", key="d", value="D")
        self.assertEqual(ev["evictedKeys"], ["b"])
        self.assertEqual(ev["evictionCount"], 1)
        self.assertEqual([e["key"] for e in st["entries"]], ["d", "a", "c"])
        self.assertTrue(st["lru"]["valid"])
        self.assertEqual(st["stats"]["evictions"], 1)

    def test_miss_served_from_store_after_eviction(self):
        for k in "abcd":
            self.s.ev(op="SET", key=k, value=k)         # a evicted
        ev, st = self.s.ev(op="GET", key="a")
        self.assertEqual(ev["result"], "MISS_STORE")
        self.assertEqual(ev["value"], "a")
        self.assertEqual(st["stats"]["misses"], 1)
        ev, _ = self.s.ev(op="GET", key="nope")
        self.assertEqual(ev["result"], "NOT_FOUND")

    def test_values_with_spaces_roundtrip(self):
        self.s.ev(op="SET", key="greeting", value="hello big world")
        ev, _ = self.s.ev(op="GET", key="greeting")
        self.assertEqual(ev["value"], "hello big world")

    def test_delete(self):
        self.s.ev(op="SET", key="a", value="1", ttl=50)
        ev, st = self.s.ev(op="DEL", key="a")
        self.assertEqual(ev["result"], "DELETED")
        self.assertEqual(st["entries"], [])
        self.assertEqual(st["heap"]["nodes"], [])        # TTL cancelled with the key
        ev, _ = self.s.ev(op="DEL", key="a")
        self.assertEqual(ev["result"], "NOT_FOUND")
        ev, _ = self.s.ev(op="GET", key="a")
        self.assertEqual(ev["result"], "NOT_FOUND")

    def test_ttl_expiry_lazy_on_get_and_sweep(self):
        self.s.ev(op="SET", key="x", value="1", ttl=10)
        self.s.ev(op="SET", key="y", value="2", ttl=20)
        _, st = self.s.ev(op="ADVANCE", seconds=10)
        self.assertEqual(st["clock"]["now"], 1010)
        ev, st = self.s.ev(op="GET", key="x")            # deadline inclusive
        self.assertEqual(ev["result"], "NOT_FOUND")
        self.assertEqual(ev["expiredKeys"], ["x"])
        self.assertEqual(st["stats"]["expirations"], 1)
        self.s.ev(op="ADVANCE", seconds=10)
        ev, st = self.s.ev(op="SWEEP")
        self.assertEqual(ev["count"], 1)
        self.assertEqual(ev["expiredKeys"], ["y"])
        self.assertEqual(st["entries"], [])
        self.assertTrue(st["heap"]["valid"])

    def test_ttl_update_and_removal_reflected_in_heap(self):
        self.s.ev(op="SET", key="k", value="1", ttl=10)
        _, st = self.s.ev(op="SET", key="k", value="2", ttl=100)
        self.assertEqual([(n["key"], n["expiry"]) for n in st["heap"]["nodes"]], [("k", 1100)])
        _, st = self.s.ev(op="SET", key="k", value="3")  # no TTL: must leave the heap
        self.assertEqual(st["heap"]["nodes"], [])
        self.s.ev(op="ADVANCE", seconds=500)
        ev, _ = self.s.ev(op="GET", key="k")
        self.assertEqual(ev["result"], "HIT")

    def test_evicted_key_leaves_expiry_heap(self):
        self.s.ev(op="SET", key="a", value="1", ttl=100)
        for k in "bcd":
            self.s.ev(op="SET", key=k, value=k, ttl=100)
        _, st = self.s.ev(op="SNAPSHOT")
        self.assertNotIn("a", [n["key"] for n in st["heap"]["nodes"]])
        self.assertEqual(len(st["heap"]["nodes"]), 3)

    def test_policy_switch(self):
        self.s.ev(op="SET", key="a", value="1", ttl=100)
        self.s.ev(op="GET", key="a")
        ev, st = self.s.ev(op="POLICY", policy="lfu")
        self.assertEqual(st["policy"], "lfu")
        self.assertEqual(st["entries"], [])              # new empty cache
        self.assertEqual(st["heap"]["nodes"], [])        # engine clears the heap on switch
        self.assertIsNotNone(st["lfu"])
        ev, st = self.s.ev(op="GET", key="a")            # refilled from store, TTL re-armed
        self.assertEqual(ev["result"], "MISS_STORE")
        self.assertEqual([n["key"] for n in st["heap"]["nodes"]], ["a"])
        self.assertEqual(st["entries"][0]["freq"], 1)
        self.assertEqual(st["perPolicy"]["lru"]["hits"], 1)
        self.assertEqual(st["perPolicy"]["lfu"]["misses"], 1)
        self.assertEqual(st["stats"]["hits"], 1)         # cumulative engine total = sum of tallies

    def test_lfu_eviction_is_named_and_frequency_based(self):
        self.s.ev(op="POLICY", policy="lfu")
        for k in "abc":
            self.s.ev(op="SET", key=k, value=k)
        for _ in range(3):
            self.s.ev(op="GET", key="a")
        self.s.ev(op="GET", key="b")
        ev, st = self.s.ev(op="SET", key="d", value="d")
        self.assertEqual(ev["evictedKeys"], ["c"])       # lowest frequency
        self.assertTrue(st["lfu"]["valid"])

    def test_bad_requests_are_rejected_with_messages(self):
        for body in [dict(op="SET", key="has space", value="v"), dict(op="SET", key='q"uote', value="v"), dict(op="SET", key="", value="v"),
                     dict(op="SET", key="k", value=""), dict(op="SET", key="k", value='a"b'), dict(op="SET", key="k", value="v", ttl="-3"),
                     dict(op="SET", key="k", value="v", ttl=0), dict(op="SET", key="k", value="v", ttl="abc"), dict(op="NUKE"),
                     dict(op="POLICY", policy="fifo"), dict(op="ADVANCE", seconds="x"), dict(op="GET", key="x" * 2000)]:
            code, r = self.s.op(**body)
            self.assertEqual(code, 400, body)
            self.assertTrue(r["message"], body)
        _, st = self.s.ev(op="SNAPSHOT")
        self.assertEqual(st["entries"], [])              # nothing leaked through

    def test_non_json_body_and_unknown_route(self):
        req = urllib.request.Request(self.s.base + "/api/op", data=b"{nope", headers={"Content-Type": "application/json"})
        with self.assertRaises(urllib.error.HTTPError) as c:
            urllib.request.urlopen(req)
        self.assertEqual(c.exception.code, 400)
        self.assertEqual(self.s.call("/api/nothing")[0], 404)

    def test_cross_origin_post_refused_and_traversal_blocked(self):
        code, _ = self.s.call("/api/op", dict(op="SET", key="a", value="1"), headers={"Origin": "http://evil.example"})
        self.assertEqual(code, 403)
        self.assertEqual(self.s.call("/../server.py", raw=True)[0], 404)
        self.assertEqual(self.s.call("/%2e%2e/server.py", raw=True)[0], 404)
        self.assertEqual(self.s.call("/", raw=True)[0], 200)

    def test_advance_refused_with_real_clock(self):
        s2 = Server(fake=False)
        try:
            ev, st = s2.ev(op="ADVANCE", seconds=5)
            self.assertFalse(ev["ok"])
            self.assertEqual(ev["error"], "NotFakeClock")
            self.assertEqual(st["clock"]["mode"], "system")
        finally:
            s2.stop()

    def test_replay_is_deterministic_and_identical_input(self):
        body = dict(capacity=8, workload="zipf", operations=2000, universe=40, seed=7)
        c1, r1 = self.s.call("/api/replay", body)
        c2, r2 = self.s.call("/api/replay", body)
        self.assertEqual((c1, c2), (200, 200))
        self.assertEqual(r1["replay"], r2["replay"])
        for p in ("lru", "lfu"):
            x = r1["replay"][p]
            self.assertEqual(x["hits"] + x["misses"], 2000)
        c, r = self.s.call("/api/replay", dict(capacity=2, keys=["a", "b", "a", "c", "a"]))
        self.assertEqual(r["replay"]["lru"]["trace"], "MMHMH")
        self.assertEqual(self.s.call("/api/replay", dict(capacity=0, keys=["a"]))[0], 400)
        self.assertEqual(self.s.call("/api/replay", dict(capacity=4, workload="bogus"))[0], 400)

    def test_replay_does_not_touch_live_cache(self):
        self.s.ev(op="SET", key="a", value="1")
        _, before = self.s.ev(op="SNAPSHOT")
        self.s.call("/api/replay", dict(capacity=4, workload="random", operations=500))
        _, after = self.s.ev(op="SNAPSHOT")
        self.assertEqual(before["stats"], after["stats"])
        self.assertEqual(before["entries"], after["entries"])


@unittest.skipUnless(BRIDGE.exists(), "run `make web-bridge` first")
class RandomModelCheck(unittest.TestCase):
    """Drive the live engine with random ops; compare against a Python LRU reference model."""

    def test_lru_matches_reference_model(self):
        cap = 5
        s = Server(capacity=cap)
        try:
            rnd = random.Random(2024)
            model = []                                    # MRU first
            vals = {}
            for step in range(400):
                k = "k%d" % rnd.randrange(9)
                r = rnd.random()
                if r < 0.5:
                    v = "v%d" % step
                    ev, st = s.ev(op="SET", key=k, value=v)
                    expect_ev = None
                    if k in model:
                        model.remove(k)
                    elif len(model) == cap:
                        expect_ev = model.pop()
                    model.insert(0, k)
                    vals[k] = v
                    self.assertEqual(ev["evictedKeys"], [expect_ev] if expect_ev else [], "step %d" % step)
                elif r < 0.85:
                    ev, st = s.ev(op="GET", key=k)
                    if k in model:
                        self.assertEqual(ev["result"], "HIT")
                        model.remove(k)
                        model.insert(0, k)
                    elif k in vals:
                        self.assertEqual(ev["result"], "MISS_STORE")   # on disk, not cached
                        if len(model) == cap:
                            model.pop()
                        model.insert(0, k)
                    else:
                        self.assertEqual(ev["result"], "NOT_FOUND")
                    if k in vals:
                        self.assertEqual(ev["value"], vals[k])
                else:
                    ev, st = s.ev(op="DEL", key=k)
                    if k in model:
                        model.remove(k)
                    vals.pop(k, None)
                self.assertEqual([e["key"] for e in st["entries"]], model, "order diverged at step %d" % step)
                self.assertTrue(st["lru"]["valid"])
                self.assertTrue(st["heap"]["valid"])
        finally:
            s.stop()


@unittest.skipUnless(BRIDGE.exists(), "run `make web-bridge` first")
class Resilience(unittest.TestCase):
    def test_engine_crash_restarts_and_store_survives(self):
        s = Server(capacity=3)
        try:
            s.ev(op="SET", key="durable", value="on-disk")
            _, state = s.call("/api/state")[0], s.call("/api/state")[1]
            os.kill(state["engine"]["pid"], signal.SIGKILL)
            time.sleep(0.3)
            ev, st = s.ev(op="GET", key="durable")
            self.assertEqual(ev["result"], "MISS_STORE")  # cache was lost, store was not
            self.assertEqual(ev["value"], "on-disk")
            code, full = s.call("/api/state")
            self.assertEqual(full["engine"]["restarts"], 1)
            self.assertNotEqual(full["engine"]["pid"], state["engine"]["pid"])
        finally:
            s.stop()

    def test_state_survives_server_restart_via_store(self):
        tmp = tempfile.TemporaryDirectory()
        db = os.path.join(tmp.name, "p.db")
        a = Server(db=db)
        a.ev(op="SET", key="persist", value="me")
        a.stop()
        b = Server(db=db)
        try:
            ev, st = b.ev(op="GET", key="persist")
            self.assertEqual(ev["result"], "MISS_STORE")
            self.assertEqual(ev["value"], "me")
            self.assertGreaterEqual(st["store"]["records"], 1)
        finally:
            b.stop()
            tmp.cleanup()


class Benchmark(unittest.TestCase):
    def test_benchmark_endpoint_matches_csv(self):
        csv_path = ROOT / "data" / "results" / "workload_results.csv"
        if not csv_path.exists():
            self.skipTest("no benchmark CSV; run make benchmark")
        s = Server()
        try:
            code, d = s.call("/api/benchmark")
            self.assertEqual(code, 200)
            self.assertTrue(d["available"])
            lines = [l for l in csv_path.read_text().splitlines() if l.strip()]
            self.assertEqual(len(d["rows"]), len(lines) - 1)
            first = lines[1].split(",")
            self.assertEqual(d["rows"][0]["policy"], first[0])
            self.assertEqual(d["rows"][0]["hits"], int(first[3]))
            self.assertAlmostEqual(d["rows"][0]["hit_rate"], float(first[4]))
        finally:
            s.stop()

    def test_malformed_csv_reported_not_crashed(self):
        sys.path.insert(0, str(ROOT / "frontend"))
        import server  # noqa
        with tempfile.TemporaryDirectory() as t:
            p = Path(t) / "x.csv"
            p.write_text("policy,workload\nLRU,zipf\n")
            # read_benchmark relativises paths against ROOT; patch for a temp file
            server.ROOT = Path(t)
            d = server.read_benchmark(p)
            self.assertFalse(d["available"])
            self.assertIn("missing required columns", d["reason"])
            self.assertFalse(server.read_benchmark(Path(t) / "none.csv")["available"])


if __name__ == "__main__":
    unittest.main()
