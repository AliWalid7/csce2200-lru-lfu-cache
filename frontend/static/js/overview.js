import { h, clear, S, pct, nf, statFigure, fmtUntil, eventTags, fmtTime, until } from './lib.js';

export function mount(root) {
  const body = h('div', null);
  root.append(
    h('div', { class: 'pagehead' }, h('h1', null, 'Overview'), h('div', { class: 'chips', id: 'ov-chips' })),
    h('p', { class: 'lede' }, 'Live readout of the running C++ cache engine. Nothing on this page is sampled or simulated; every figure is read from the engine after each operation.'),
    body);
  return function update() {
    const s = S.state;
    clear(body);
    const chips = root.querySelector('#ov-chips'); clear(chips);
    chips.append(
      h('span', { class: 'chip' }, 'policy ', h('b', null, s.policy.toUpperCase())),
      h('span', { class: 'chip' }, 'clock ', h('b', null, s.clock.mode === 'fake' ? 'manual' : 'system')));

    const total = s.stats.hits + s.stats.misses;
    body.append(
      h('section', null,
        h('div', { class: 'figures' },
          statFigure(s.size + ' / ' + s.capacity, 'Entries', 'cache usage ' + pct(s.capacity ? s.size / s.capacity : 0)),
          statFigure(nf(s.stats.hits), 'Hits'),
          statFigure(nf(s.stats.misses), 'Misses', 'includes store-served'),
          statFigure(total ? pct(s.stats.hitRate) : '—', 'Hit rate', total + ' lookups'),
          statFigure(nf(s.stats.evictions), 'Evictions'),
          statFigure(nf(s.stats.expirations), 'Expirations')),
        h('div', { class: 'slots', 'aria-label': s.size + ' of ' + s.capacity + ' slots used' },
          Array.from({ length: Math.min(s.capacity, 200) }, (_, i) => h('div', { class: 'slot' + (i < s.size ? ' on' : '') }))),
        s.capacity > 200 ? h('div', { class: 'muted mono' }, 'showing first 200 of ' + s.capacity + ' slots') : null),

      h('div', { class: 'grid2' },
        h('section', null, h('h2', null, 'Recent operations'), recent()),
        h('section', null,
          h('h2', null, 'Expiration'),
          expiryBlock(s),
          h('h2', { style: 'margin-top:26px' }, 'Persistent store'),
          h('table', null, h('tbody', null,
            row('Records on disk', nf(s.store.records)), row('Disk reads', nf(s.stats.storeReads)), row('Disk writes', nf(s.stats.storeWrites)),
            row('Open status', s.store.openStatus))))));
  };
}
const row = (a, b) => h('tr', null, h('td', { class: 'muted' }, a), h('td', { class: 'num' }, b));

function recent() {
  const ev = S.activity.slice(-8).reverse();
  if (!ev.length) return h('div', { class: 'empty' }, 'No operations yet in this server session. Use Operations to SET and GET a key.');
  return h('table', null, h('tbody', null, ev.map((e) => h('tr', null,
    h('td', { class: 'mono muted' }, fmtTime(e.t)), h('td', null, e.summary), h('td', null, eventTags(e))))));
}

function expiryBlock(s) {
  const nodes = s.heap.nodes;
  if (!nodes.length) return h('div', { class: 'empty' }, 'No entries have a TTL scheduled in the expiration heap. Add one with SET … TTL.');
  const next = nodes[0];
  const due = nodes.filter((n) => until(n.expiry) <= 0).length;
  return h('div', null,
    h('table', null, h('tbody', null,
      row('Scheduled in heap', nodes.length), row('Next deadline', next.key + ' · ' + fmtUntil(next.expiry)), row('Due but not yet swept', due),
      row('Heap invariants', s.heap.valid ? 'valid' : 'VIOLATED'))),
    s.clock.mode === 'system' && due ? h('div', { class: 'note warn' }, 'Entries are removed lazily: on GET, or when SWEEP runs. The engine has no background timer.') : null);
}
