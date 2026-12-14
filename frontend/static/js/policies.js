import { h, clear, S, run, api, pct, nf } from './lib.js';

export function mount(root) {
  const switcher = h('div', null), tally = h('div', null), replayOut = h('div', null), msg = h('div', null);
  const wl = h('select', { id: 'r-wl' }, ['zipf', 'random', 'sequential', 'scan'].map((x) => h('option', { value: x }, x)));
  const cap = h('input', { type: 'number', id: 'r-cap', min: '1', max: '100000', value: '16' });
  const ops = h('input', { type: 'number', id: 'r-ops', min: '1', max: '50000', value: '5000' });
  const uni = h('input', { type: 'number', id: 'r-uni', min: '1', value: '64' });
  const seed = h('input', { type: 'number', id: 'r-seed', min: '0', value: '42' });
  const runBtn = h('button', { class: 'btn primary', type: 'button' }, 'Run replay');
  runBtn.onclick = async () => {
    runBtn.disabled = true; clear(replayOut);
    try {
      const r = await api.replay({ workload: wl.value, capacity: cap.value, operations: ops.value, universe: uni.value, seed: seed.value });
      S.state = r.state; drawReplay(r.replay);
    } catch (e) { replayOut.append(h('div', { class: 'result bad' }, e.message)); }
    runBtn.disabled = false;
  };

  function drawReplay(r) {
    clear(replayOut);
    const row = (name, cls, x) => [h('div', null, name), h('div', { class: 'bar' }, h('i', { class: cls, style: 'width:' + (x.hitRate * 100) + '%' })), h('div', { style: 'text-align:right' }, pct(x.hitRate))];
    replayOut.append(
      h('div', { class: 'bars' }, row('LRU', 'lruc', r.lru), row('LFU', 'lfuc', r.lfu)),
      h('table', { style: 'margin-top:16px' }, h('thead', null, h('tr', null, ['', 'Hits', 'Misses', 'Evictions', 'Final size'].map((x, i) => h('th', { class: i ? 'num' : '' }, x)))),
        h('tbody', null, ['lru', 'lfu'].map((p) => h('tr', null, h('td', { class: 'mono' }, p.toUpperCase()),
          [r[p].hits, r[p].misses, r[p].evictions, r[p].finalSize].map((v) => h('td', { class: 'num' }, nf(v))))))),
      h('div', { class: 'note' }, 'Input: ' + r.label + ' · capacity ' + r.capacity + '. Both policies received the identical key sequence in fresh, empty in-memory caches (get; on miss, put) — the same method as the benchmark, but run live. No backing store or TTL involved.'),
      h('h2', { style: 'margin-top:18px' }, 'Hit / miss trace (first ' + r.lru.trace.length + ' ops)'),
      ...['lru', 'lfu'].map((p) => h('div', { style: 'margin-bottom:8px' }, h('div', { class: 'mono muted' }, p.toUpperCase()), h('div', { class: 'trace' }, [...r[p].trace].map((c) => h('span', { class: c }, c === 'H' ? '■' : '□'))))),
      h('div', { class: 'legend' }, '■ hit  □ miss'));
  }

  root.append(
    h('div', { class: 'pagehead' }, h('h1', null, 'Policies')),
    h('div', { class: 'grid2' },
      h('section', null, h('h2', null, 'Active policy'), switcher, msg,
        h('div', { class: 'note warn' }, 'Switching builds a new empty cache of the same capacity and clears the in-memory expiration heap (engine behaviour in CacheManager::switchPolicy). Values stay in the backing store and TTLs are re-armed when a key is next read.'),
        h('h2', { style: 'margin-top:26px' }, 'Counted by the engine, split by policy'), tally),
      h('section', null,
        h('h2', null, 'How they decide'),
        h('h3', null, 'LRU — least recently used'), h('p', { class: 'note' }, 'Evicts the entry untouched for longest. Implementation: hash table + doubly linked list, O(1) get/put. Adapts instantly to shifting access patterns but a one-time scan can flush the hot set.'),
        h('h3', null, 'LFU — least frequently used'), h('p', { class: 'note' }, 'Evicts the entry with the fewest accesses; ties go to the least recently used among them. Frequency buckets give O(1) operations. Protects popular keys from scans but is slow to forget keys that were popular long ago.'))),
    h('section', null, h('h2', null, 'Controlled comparison (replay)'),
      h('p', { class: 'lede' }, 'The live counters above depend on whatever you happened to do under each policy, so they are not directly comparable. This replay is: one generated key sequence, two fresh caches, nothing else varying.'),
      h('div', { class: 'grid2' },
        h('div', null, h('div', { class: 'row' }, h('div', { class: 'field' }, h('label', { for: 'r-wl' }, 'Workload'), wl), h('div', { class: 'field' }, h('label', { for: 'r-cap' }, 'Capacity'), cap)),
          h('div', { class: 'row' }, h('div', { class: 'field' }, h('label', { for: 'r-ops' }, 'Operations'), ops), h('div', { class: 'field' }, h('label', { for: 'r-uni' }, 'Key universe'), uni), h('div', { class: 'field' }, h('label', { for: 'r-seed' }, 'Seed'), seed)),
          runBtn),
        replayOut)));

  return function update() {
    const s = S.state;
    clear(switcher).append(h('div', { class: 'seg', role: 'group', 'aria-label': 'Eviction policy' }, ['lru', 'lfu'].map((p) => h('button', { type: 'button', 'aria-pressed': String(s.policy === p),
      onclick: async () => { if (s.policy === p) return; clear(msg); try { await run({ op: 'POLICY', policy: p }); } catch (e) { msg.append(h('div', { class: 'result bad' }, e.message)); } } }, p.toUpperCase()))));
    clear(tally).append(h('table', null,
      h('thead', null, h('tr', null, ['Policy', 'Hits', 'Misses', 'Hit rate', 'Evictions'].map((x, i) => h('th', { class: i ? 'num' : '' }, x)))),
      h('tbody', null, ['lru', 'lfu'].map((p) => { const t = s.perPolicy[p]; const none = t.hits + t.misses === 0;
        return h('tr', null, h('td', { class: 'mono' }, p.toUpperCase() + (s.policy === p ? ' ●' : '')), h('td', { class: 'num' }, nf(t.hits)), h('td', { class: 'num' }, nf(t.misses)),
          h('td', { class: 'num' }, none ? '—' : pct(t.hitRate)), h('td', { class: 'num' }, nf(t.evictions))); }))),
      h('div', { class: 'note' }, 'Engine counters are cumulative, so each operation’s delta is attributed to the policy active at that moment. Counts since the UI server started; the two rows may reflect very different workloads.'));
  };
}
