import { h, clear, S, fmtTime, eventTags, fmtBytes, nf } from './lib.js';

export function mount(root) {
  const log = h('div', null), store = h('div', null);
  root.append(h('div', { class: 'pagehead' }, h('h1', null, 'Activity & storage')),
    h('div', { class: 'grid2' }, h('section', null, h('h2', null, 'Operation log'), log), h('section', null, h('h2', null, 'Backing store'), store)));
  return function update() {
    const s = S.state, st = s.store;
    clear(log);
    const ev = [...S.activity].reverse();
    if (!ev.length) log.append(h('div', { class: 'empty' }, 'No operations yet. The log covers this UI server session (last 300 events).'));
    else log.append(h('table', null, h('thead', null, h('tr', null, ['Time', 'Operation', 'Outcome'].map((x) => h('th', null, x)))),
      h('tbody', null, ev.map((e) => h('tr', null, h('td', { class: 'mono muted' }, fmtTime(e.t)), h('td', null, e.summary), h('td', null, eventTags(e)))))));
    clear(store).append(h('table', null, h('tbody', null,
      kv('File', st.path), kv('Open status', st.openStatus + (st.openStatus === 'Recovered' ? ' (damaged tail discarded)' : '')), kv('Live records', nf(st.records)), kv('File size', fmtBytes(st.fileSize)),
      kv('Bytes discarded on open', nf(st.discardedBytes)), kv('Disk reads (this run)', nf(s.stats.storeReads)), kv('Disk writes (this run)', nf(s.stats.storeWrites)),
      kv('Evictions', nf(s.stats.evictions)), kv('Expirations', nf(s.stats.expirations)))),
      h('div', { class: 'note' }, 'The store is an append-only log: every SET appends a record, so file size grows with repeated updates while live records stays flat. Entries evicted from the cache remain here and are reloaded on the next GET. Recovery and corruption handling belong to the persistence module; this page only reports what it exposes.'));
  };
}
const kv = (a, b) => h('tr', null, h('td', { class: 'muted' }, a), h('td', { class: 'num', style: 'text-align:right;word-break:break-all' }, b));
