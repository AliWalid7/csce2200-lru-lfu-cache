# Browser UI integration

How the browser talks to the C++ cache engine.

## The three pieces

```
browser  ──HTTP/JSON──►  server.py  ──one text line──►  bin/web_bridge  ──►  engine
         ◄─────────────             ◄──one JSON line──
```

| piece | file | job |
|---|---|---|
| frontend | `frontend/static/` | the pages |
| server | `frontend/server.py` | serves the pages, owns the bridge process |
| bridge | `src/app/web_bridge.cpp` | wraps the engine, speaks JSON |

The bridge compiles from the same engine files as the command line program.

## One long-running process

A cache lives in memory. Starting a fresh process per request would mean an
empty cache every time — every request a miss, nothing ever evicted.

So `server.py` starts **one** bridge process at boot and keeps it alive:

```python
self.proc = subprocess.Popen(argv, stdin=subprocess.PIPE,
                             stdout=subprocess.PIPE, ...)
```

Each request writes a line to it and reads a line back. The cache, expiry heap
and counters survive between requests. A lock keeps requests from overlapping,
and a dead engine is restarted once.

## Protocol

**Request** — one line, same grammar as the CLI:

```
SET apple red TTL 30
```

**Reply** — one line of JSON:

```json
{"event": {...this operation...}, "state": {...the whole engine...}}
```

`state` is a full snapshot, so the page redraws without follow-up requests.

### event

| field | meaning |
|---|---|
| `op` | the command: `SET`, `GET`, … |
| `ok` | did it succeed |
| `result` | `OK`, `HIT`, `MISS_STORE`, `NOT_FOUND`, `DELETED`, `ERROR` |
| `key`, `value`, `ttl` | what was asked for |
| `evictedKeys`, `evictionCount` | thrown out to make room |
| `expiredKeys`, `expirationCount` | removed because the TTL ran out |
| `error` | error name when `ok` is false |
| `clock` | engine time in seconds |

### state

| field | meaning |
|---|---|
| `policy`, `capacity`, `size` | active policy and how full it is |
| `clock` | `real` or `fake`, and the time now |
| `stats` | hits, misses, hit rate, evictions, expirations, store reads/writes |
| `perPolicy` | the same counters split between `lru` and `lfu` |
| `store` | file path, open status, records, file size |
| `entries` | what is cached now, in policy order |
| `lru`, `lfu`, `heap` | each structure's `validate()` result |

### Commands

`SET` `GET` `DEL` `POLICY` `STATS` `SWEEP` `ADVANCE` `RUN` `SNAPSHOT` `HELP` `EXIT`

`SNAPSHOT` changes nothing and returns the current `state`, so a page can
refresh itself. The CLI has no equivalent.

### Startup

The bridge prints one line before accepting input:

```json
{"ready":true}
```

or `{"fatal":"ErrOpenFailed"}` if it could not start. The server waits for that
line. A bad command returns `ok:false` with an error name; the process stays up.

## Running it

```
make ui        build the bridge and open the interface at 127.0.0.1:8080
make build     compile every program, run nothing
make web-demo  same as ui, with a manual clock for TTL demos
```

Options: `make ui PORT=9000 CAP=16`

## The CLI is independent

Two front ends over one engine:

```
bin/cache       text in, text out
bin/web_bridge  text in, JSON out
```

`make run` starts the CLI with no server, no Python and no browser.
