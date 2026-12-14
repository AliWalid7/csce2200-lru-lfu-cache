#!/usr/bin/env python3
"""Local web adapter for the cache engine (Python standard library only).

  browser  --HTTP/JSON-->  server.py  --stdin/stdout lines-->  bin/web_bridge (C++)

The C++ process is started once and kept alive, so cache state persists across
requests. Every number the UI shows comes back from that process, except:
  * the activity log (timestamps + the events the engine returned), and
  * the benchmark tab, which parses data/results/workload_results.csv as written
    by `make benchmark`.
See docs/frontend.md for the full contract.
"""
import argparse
import csv
import json
import os
import re
import select
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlparse

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
STATIC = HERE / "static"
MAX_BODY = 1_000_000
MAX_KEY = 1024
MAX_VALUE = 4096          # UI limit only; the store allows far more
READ_TIMEOUT = 10.0


class EngineError(Exception):
    pass


class Engine:
    """Owns the persistent C++ bridge process and serialises access to it."""

    def __init__(self, binary, capacity, policy, db, fake_clock):
        self.binary, self.capacity, self.policy, self.db, self.fake = binary, capacity, policy, db, fake_clock
        self.lock = threading.Lock()
        self.proc = None
        self.restarts = 0
        self.started_at = None
        self.activity = []
        self.seq = 0
        self._start()

    def _argv(self):
        a = [str(self.binary), "--policy", self.policy, "--capacity", str(self.capacity), "--db", str(self.db)]
        if self.fake:
            a.append("--fake-clock")
        return a

    def _start(self):
        self.proc = subprocess.Popen(self._argv(), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.PIPE, cwd=str(ROOT), bufsize=0)
        self.started_at = time.time()
        first = self._readline()
        try:
            msg = json.loads(first)
        except Exception:
            raise EngineError("engine did not start: %r" % first[:200])
        if "fatal" in msg:
            raise EngineError("engine refused to start: %s" % msg["fatal"])

    def _readline(self):
        buf = b""
        deadline = time.time() + READ_TIMEOUT
        while not buf.endswith(b"\n"):
            left = deadline - time.time()
            if left <= 0:
                raise EngineError("engine timed out")
            r, _, _ = select.select([self.proc.stdout], [], [], left)
            if not r:
                raise EngineError("engine timed out")
            chunk = os.read(self.proc.stdout.fileno(), 65536)
            if not chunk:
                raise EngineError("engine process exited")
            buf += chunk
        return buf.decode("utf-8", errors="replace").strip()

    def request(self, line):
        """Send one protocol line, return the parsed JSON reply. Restarts a dead engine once."""
        with self.lock:
            for attempt in (0, 1):
                try:
                    if self.proc.poll() is not None:
                        raise EngineError("engine process exited")
                    self.proc.stdin.write((line + "\n").encode("utf-8"))
                    reply = json.loads(self._readline())
                    return reply
                except (EngineError, BrokenPipeError, json.JSONDecodeError) as e:
                    if attempt == 1:
                        raise EngineError(str(e))
                    # the persistent store survives; in-memory cache state does not
                    try:
                        self.proc.kill()
                    except Exception:
                        pass
                    self.restarts += 1
                    self._start()

    def log(self, reply, summary):
        ev = reply.get("event", {})
        self.seq += 1
        entry = {"seq": self.seq, "t": time.time(), "summary": summary, **ev}
        self.activity.append(entry)
        del self.activity[:-300]
        return entry

    def info(self):
        return {"pid": self.proc.pid, "restarts": self.restarts, "startedAt": self.started_at,
                "capacity": self.capacity, "initialPolicy": self.policy, "db": str(self.db),
                "fakeClock": self.fake}

    def close(self):
        try:
            self.proc.stdin.write(b"EXIT\n")
            self.proc.wait(timeout=2)
        except Exception:
            self.proc.kill()


# ------------------------------------------------------------------ validation
class BadRequest(Exception):
    pass


def _key(k):
    if not isinstance(k, str) or not k:
        raise BadRequest("Key is required.")
    if len(k.encode()) > MAX_KEY:
        raise BadRequest("Key is longer than %d bytes." % MAX_KEY)
    if re.search(r'\s|"', k):
        raise BadRequest("Keys cannot contain spaces or double quotes (CLI grammar: one token).")
    if not k.isprintable():
        raise BadRequest("Key contains control characters.")
    return k


def _value(v):
    if not isinstance(v, str):
        raise BadRequest("Value must be text.")
    if v == "":
        raise BadRequest("Value is required (empty values are not accepted by the CLI grammar).")
    if len(v.encode()) > MAX_VALUE:
        raise BadRequest("Value is longer than %d bytes (UI limit)." % MAX_VALUE)
    if '"' in v or "\n" in v or "\r" in v:
        raise BadRequest('Values cannot contain double quotes or line breaks (CLI grammar has no escape).')
    return '"%s"' % v if re.search(r"\s", v) else v


def _uint(x, name):
    if isinstance(x, bool) or not isinstance(x, (int, str)) or (isinstance(x, str) and not re.fullmatch(r"\d+", x.strip())):
        raise BadRequest("%s must be a whole number." % name)
    n = int(x)
    if n < 0 or n > 10**12:
        raise BadRequest("%s is out of range." % name)
    return n


def build_line(body):
    op = str(body.get("op", "")).upper()
    if op == "SET":
        line = "SET %s %s" % (_key(body.get("key")), _value(body.get("value")))
        ttl = body.get("ttl")
        if ttl not in (None, ""):
            n = _uint(ttl, "TTL")
            if n < 1:
                raise BadRequest("TTL must be at least 1 second (leave blank for no expiry).")
            line += " TTL %d" % n
        return op, line
    if op in ("GET", "DEL"):
        return op, "%s %s" % (op, _key(body.get("key")))
    if op == "POLICY":
        p = str(body.get("policy", "")).lower()
        if p not in ("lru", "lfu"):
            raise BadRequest("Policy must be lru or lfu.")
        return op, "POLICY " + p
    if op == "ADVANCE":
        return op, "ADVANCE %d" % _uint(body.get("seconds"), "Seconds")
    if op in ("SWEEP", "SNAPSHOT"):
        return op, op
    raise BadRequest("Unknown operation %r." % op)


def summarise(op, body, ev):
    r, err = ev.get("result"), ev.get("error")
    if err:
        return "%s failed: %s" % (op, err)
    key = body.get("key", "")
    if op == "SET":
        s = "SET %s" % key + (" (ttl %ss)" % ev["ttl"] if ev.get("ttl") else "")
        if ev.get("evictedKeys"):
            s += " -> evicted " + ", ".join(ev["evictedKeys"])
        return s
    if op == "GET":
        return "GET %s -> %s" % (key, {"HIT": "hit", "MISS_STORE": "miss, served from store", "NOT_FOUND": "not found"}.get(r, r)) + (" (expired)" if ev.get("expirationCount") else "")
    if op == "DEL":
        return "DEL %s -> %s" % (key, "deleted" if r == "DELETED" else "not found")
    if op == "POLICY":
        return "Policy -> %s" % body.get("policy")
    if op == "SWEEP":
        return "SWEEP -> %s expired" % ev.get("count", 0)
    if op == "ADVANCE":
        return "Clock +%ss" % body.get("seconds")
    return op


# ------------------------------------------------------------------ benchmark
BENCH_REQUIRED = ["policy", "workload", "operations", "hits", "hit_rate", "elapsed_ms", "operations_per_second"]
BENCH_OPTIONAL = {"capacity": ["capacity"], "repetitions": ["repetition", "repetitions", "run"], "seed": ["seed"]}


def read_benchmark(path):
    if not path.exists():
        return {"available": False, "reason": "No benchmark file at %s. Run `make benchmark`." % path.relative_to(ROOT)}
    rows = []
    with open(path, newline="") as f:
        rd = csv.DictReader(f)
        cols = rd.fieldnames or []
        missing = [c for c in BENCH_REQUIRED if c not in cols]
        if missing:
            return {"available": False, "reason": "Benchmark CSV is missing required columns: " + ", ".join(missing), "columns": cols}
        for r in rd:
            row = {}
            for c in cols:
                v = r[c]
                try:
                    row[c] = int(v) if re.fullmatch(r"-?\d+", v) else float(v)
                except (TypeError, ValueError):
                    row[c] = v
            rows.append(row)
    return {"available": True, "file": str(path.relative_to(ROOT)), "modified": path.stat().st_mtime, "columns": cols,
            "rows": rows, "absent": [name for name, alts in BENCH_OPTIONAL.items() if not any(a in cols for a in alts)]}


# ------------------------------------------------------------------ replay workloads
def make_workload(kind, n, universe, seed):
    state = seed & 0xFFFFFFFF

    def rnd():
        nonlocal state
        state = (state * 1664525 + 1013904223) & 0xFFFFFFFF
        return state >> 8

    keys = []
    for i in range(n):
        if kind == "sequential":
            k = i % universe
        elif kind == "random":
            k = rnd() % universe
        elif kind == "zipf":
            k = min(rnd() % universe, rnd() % universe, rnd() % universe)
        elif kind == "scan":     # hot set of universe/8 keys, with a long one-time scan every 400 ops
            hot = max(1, universe // 8)
            k = (rnd() % hot) if (i % 400) < 300 else (universe + i)
        else:
            raise BadRequest("Unknown workload %r." % kind)
        keys.append("k%d" % k)
    return keys


# ------------------------------------------------------------------ HTTP
class Handler(BaseHTTPRequestHandler):
    engine = None
    bench_path = None
    server_version = "CacheUI/1.0"

    def log_message(self, fmt, *args):
        if os.environ.get("CACHEUI_QUIET") != "1":
            sys.stderr.write("[ui] " + fmt % args + "\n")

    def _send(self, code, obj, ctype="application/json"):
        data = obj if isinstance(obj, bytes) else json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def _body(self):
        n = int(self.headers.get("Content-Length") or 0)
        if n > MAX_BODY:
            raise BadRequest("Request body too large.")
        try:
            return json.loads(self.rfile.read(n) or b"{}")
        except json.JSONDecodeError:
            raise BadRequest("Body is not valid JSON.")

    def _same_origin(self):
        origin = self.headers.get("Origin")
        return origin is None or urlparse(origin).netloc == self.headers.get("Host")

    def do_GET(self):
        path = urlparse(self.path).path
        try:
            if path == "/api/state":
                reply = self.engine.request("SNAPSHOT")
                self._send(200, {"state": reply["state"], "activity": self.engine.activity[-100:], "engine": self.engine.info()})
            elif path == "/api/benchmark":
                self._send(200, read_benchmark(self.bench_path))
            elif path == "/api/health":
                self._send(200, {"ok": self.engine.proc.poll() is None})
            else:
                self._static(path)
        except EngineError as e:
            self._send(503, {"error": "engine_unavailable", "message": str(e)})

    def _static(self, path):
        rel = "index.html" if path in ("/", "") else path.lstrip("/")
        f = (STATIC / rel).resolve()
        if STATIC.resolve() not in f.parents and f != STATIC.resolve() or not f.is_file():
            return self._send(404, {"error": "not_found"})
        ctype = {".html": "text/html; charset=utf-8", ".css": "text/css", ".js": "text/javascript", ".svg": "image/svg+xml"}.get(f.suffix, "application/octet-stream")
        self._send(200, f.read_bytes(), ctype)

    def do_POST(self):
        path = urlparse(self.path).path
        if not self._same_origin():
            return self._send(403, {"error": "forbidden_origin", "message": "Cross-origin requests are refused."})
        try:
            body = self._body()
            if path == "/api/op":
                op, line = build_line(body)
                reply = self.engine.request(line)
                ev = reply.get("event", {})
                entry = self.engine.log(reply, summarise(op, body, ev))
                self._send(200, {"event": entry, "state": reply["state"]})
            elif path == "/api/replay":
                cap = _uint(body.get("capacity"), "Capacity")
                if body.get("keys"):
                    keys = [_key(k) for k in body["keys"]][:50000]
                    label = "custom sequence"
                else:
                    n = _uint(body.get("operations", 5000), "Operations")
                    uni = _uint(body.get("universe", cap * 4), "Key universe")
                    if not (1 <= n <= 50000) or uni < 1:
                        raise BadRequest("Operations must be 1..50000 and universe at least 1.")
                    keys = make_workload(str(body.get("workload", "zipf")), n, uni, _uint(body.get("seed", 42), "Seed"))
                    label = "%s workload, %d ops, %d distinct keys possible, seed %s" % (body.get("workload", "zipf"), n, uni, body.get("seed", 42))
                reply = self.engine.request("REPLAY %d %s" % (cap, " ".join(keys)))
                ev = reply.get("event", {})
                if not ev.get("ok"):
                    raise BadRequest("Replay failed: %s" % ev.get("error"))
                rp = reply["replay"]
                rp["label"] = label
                self.engine.log(reply, "REPLAY %s, capacity %d" % (label, cap))
                self._send(200, {"replay": rp, "state": reply["state"]})
            else:
                self._send(404, {"error": "not_found"})
        except BadRequest as e:
            self._send(400, {"error": "bad_request", "message": str(e)})
        except EngineError as e:
            self._send(503, {"error": "engine_unavailable", "message": str(e)})


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--bridge", default=str(ROOT / "bin" / "web_bridge"))
    ap.add_argument("--capacity", type=int, default=8)
    ap.add_argument("--policy", choices=("lru", "lfu"), default="lru")
    ap.add_argument("--db", default=str(ROOT / "data" / "webui.db"))
    ap.add_argument("--fake-clock", action="store_true", help="manual clock: enables the 'advance time' control for TTL demos")
    ap.add_argument("--benchmark-csv", default=str(ROOT / "data" / "results" / "workload_results.csv"))
    a = ap.parse_args()
    if not Path(a.bridge).exists():
        sys.exit("Bridge binary not found at %s. Run `make web-bridge` first." % a.bridge)
    Path(a.db).parent.mkdir(parents=True, exist_ok=True)
    Handler.engine = Engine(a.bridge, a.capacity, a.policy, a.db, a.fake_clock)
    Handler.bench_path = Path(a.benchmark_csv)
    srv = ThreadingHTTPServer((a.host, a.port), Handler)
    print("Cache UI on http://%s:%d  (engine pid %d, capacity %d, policy %s, %s clock)" %
          (a.host, srv.server_address[1], Handler.engine.proc.pid, a.capacity, a.policy, "fake" if a.fake_clock else "system"))
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        Handler.engine.close()


if __name__ == "__main__":
    main()
