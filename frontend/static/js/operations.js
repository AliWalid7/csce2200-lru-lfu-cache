import { h, clear, S, run, refresh, nf, fmtUntil, eventTags, RESULT_LABEL } from './lib.js';

const DEMOS = [
  { id: 'lru', title: 'LRU eviction order', needs: null,
    blurb: 'Fills the cache, touches the oldest key, then overflows it. The key evicted is not the oldest inserted — it is the least recently used.',
    steps: (cap) => [...Array.from({ length: cap }, (_, i) => ({ op: 'SET', key: 'k' + (i + 1), value: 'v' + (i + 1) })), { op: 'GET', key: 'k1' }, { op: 'SET', key: 'new', value: 'overflow' }] },
  { id: 'scan', title: 'Hot key vs. one-time scan', needs: null,
    blurb: 'A hot key is read three times, then a scan of cold keys fills the cache, then the hot key is read again. LRU loses it; LFU keeps it. Run once per policy (switching policy empties the cache).',
    steps: (cap) => [{ op: 'SET', key: 'hot', value: 'important' }, { op: 'GET', key: 'hot' }, { op: 'GET', key: 'hot' }, { op: 'GET', key: 'hot' },
      ...Array.from({ length: cap }, (_, i) => ({ op: 'SET', key: 'scan' + (i + 1), value: 'once' })), { op: 'GET', key: 'hot' }] },
  { id: 'ttl', title: 'TTL expiry', needs: 'fake',
    blurb: 'Stores a key with a 10-second TTL, moves the manual clock past it, and reads it back. Requires the manual clock (make web-demo).',
    steps: () => [{ op: 'SET', key: 'session', value: 'token', ttl: 10 }, { op: 'GET', key: 'session' }, { op: 'ADVANCE', seconds: 11 }, { op: 'GET', key: 'session' }] },
];

export function mount(root) {
  let mode = 'SET';
  const f = { key: h('input', { type: 'text', id: 'f-key', autocomplete: 'off', spellcheck: 'false', placeholder: 'user:42' }),
    value: h('input', { type: 'text', id: 'f-value', autocomplete: 'off', placeholder: 'any text' }),
    ttl: h('input', { type: 'number', id: 'f-ttl', min: '1', placeholder: 'blank = never expires' }) };
  const seg = h('div', { class: 'seg', role: 'group', 'aria-label': 'Operation' });
  const valueField = h('div', { class: 'field' }, h('label', { for: 'f-value' }, 'Value'), f.value);
  const ttlField = h('div', { class: 'field' }, h('label', { for: 'f-ttl' }, 'TTL (seconds)'), f.ttl);
  const go = h('button', { class: 'btn primary', type: 'submit' }, 'SET');
  const resultBox = h('div', { 'aria-live': 'polite' });
  const table = h('div', null);
  const extras = h('div', null);
  const demoBox = h('div', null);
  const demoOut = h('div', null);

  const setMode = (m) => {
    mode = m; go.textContent = m;
    valueField.style.display = ttlField.style.display = m === 'SET' ? '' : 'none';
    clear(seg).append(...['SET', 'GET', 'DEL'].map((x) => h('button', { type: 'button', 'aria-pressed': String(x === m), onclick: () => setMode(x) }, x)));
  };

  const form = h('form', { onsubmit: async (e) => {
    e.preventDefault(); go.disabled = true;
    try {
      const ev = await run({ op: mode, key: f.key.value.trim(), value: f.value.value, ttl: f.ttl.value });
      showResult(ev);
      if (mode === 'SET' && ev.ok) f.value.select();
    } catch (err) { showResult(null, err.message); }
    go.disabled = false;
  } }, h('div', { class: 'field' }, h('label', null, 'Operation'), seg),
  h('div', { class: 'field' }, h('label', { for: 'f-key' }, 'Key'), f.key), valueField, ttlField, h('div', { class: 'btns' }, go));

  function showResult(ev, err) {
    clear(resultBox);
    if (err) { resultBox.append(h('div', { class: 'result bad' }, h('div', { class: 't' }, 'Rejected'), err)); return; }
    const cls = ev.error ? 'bad' : (ev.evictionCount || ev.expirationCount || ev.result === 'MISS_STORE' || ev.result === 'NOT_FOUND') ? 'warn' : 'ok';
    const lines = [];
    if (ev.op === 'GET' && ev.value != null) lines.push(h('div', null, 'value  ', h('span', { class: 'mono' }, ev.value)));
    if (ev.result === 'MISS_STORE') lines.push(h('div', { class: 'muted' }, 'Not in the cache, so the engine read it from the backing store and re-admitted it. Counted as a miss.'));
    if (ev.evictionCount) lines.push(h('div', null, 'Cache was full: evicted ', h('span', { class: 'mono' }, (ev.evictedKeys || []).join(', ') || '(key not identified)'), ' (still on disk in the store).'));
    if (ev.expirationCount) lines.push(h('div', null, 'TTL elapsed: removed ', h('span', { class: 'mono' }, (ev.expiredKeys || []).join(', ') || ev.expirationCount + ' entry'), ' from cache and store.'));
    if (ev.error) lines.push(h('div', null, 'Engine returned error ', h('code', null, ev.error)));
    resultBox.append(h('div', { class: 'result ' + cls }, h('div', { class: 't' }, ev.op + ' · ' + (RESULT_LABEL[ev.result] || ev.result)), ...lines));
  }

  async function runDemo(d) {
    clear(demoOut);
    const cap = Math.min(S.state.capacity, 16);
    const list = h('table', null); demoOut.append(list);
    for (const step of d.steps(cap)) {
      try {
        const ev = await run(step);
        list.append(h('tr', null, h('td', { class: 'mono' }, step.op + ' ' + (step.key || step.seconds || '')), h('td', null, RESULT_LABEL[ev.result] || ev.result), h('td', null, eventTags(ev))));
      } catch (err) { list.append(h('tr', null, h('td', { colspan: 3, class: 'tag err' }, err.message))); break; }
    }
  }

  const fakeBtns = h('div', null);
  const actions = h('div', { class: 'btns' },
    h('button', { class: 'btn', type: 'button', onclick: async () => { try { showResult(await run({ op: 'SWEEP' })); } catch (e) { showResult(null, e.message); } } }, 'Sweep expired'));

  root.append(
    h('div', { class: 'pagehead' }, h('h1', null, 'Operations')),
    h('p', { class: 'lede' }, 'Send commands to the engine and see exactly what it did. Keys are single tokens; values with spaces are fine, but neither can contain double quotes (limit of the CLI grammar the engine parses).'),
    h('div', { class: 'grid2' },
      h('section', null, h('h2', null, 'Command'), form, resultBox, h('div', { style: 'margin-top:18px' }, actions, fakeBtns)),
      h('section', null, h('h2', null, 'Cache contents'), table, extras)),
    h('section', null, h('h2', null, 'Guided demonstrations'), h('p', { class: 'lede' }, 'Each step is a real engine call; results below are the engine’s own responses.'), demoBox, demoOut));
  setMode('SET');

  return function update() {
    const s = S.state;
    clear(table);
    if (!s.entries.length) table.append(h('div', { class: 'empty' }, 'The cache is empty. Entries still on disk will be reloaded on GET.'));
    else {
      const lru = s.policy === 'lru';
      table.append(h('table', null,
        h('thead', null, h('tr', null, h('th', null, lru ? 'Recency' : 'Freq'), h('th', null, 'Key'), h('th', null, 'Value'), h('th', null, 'Expires'))),
        h('tbody', null, s.entries.map((e) => h('tr', { class: S.lastEvent && S.lastEvent.key === e.key ? 'touched' : '' },
          h('td', { class: 'mono muted' }, lru ? (e.rank === 0 ? 'MRU' : e.rank === s.entries.length - 1 ? 'LRU' : '#' + (e.rank + 1)) : '×' + e.freq),
          h('td', { class: 'mono' }, e.key), h('td', { class: 'mono' }, e.value == null ? '—' : e.value),
          h('td', { class: 'mono' }, fmtUntil(e.expiry)))))));
      clear(extras).append(h('div', { class: 'legend' }, s.size + ' of ' + s.capacity + ' slots · ' + (lru ? 'ordered most- to least-recently used' : 'LFU does not expose values without counting a hit, so they are not shown')));
    }
    clear(fakeBtns);
    if (s.clock.mode === 'fake') {
      fakeBtns.append(h('div', { class: 'btns', style: 'margin-top:10px' }, h('span', { class: 'mono muted', style: 'align-self:center' }, 'manual clock t=' + s.clock.now),
        ...[5, 30, 60].map((n) => h('button', { class: 'btn', type: 'button', onclick: async () => { try { showResult(await run({ op: 'ADVANCE', seconds: n })); } catch (e) { showResult(null, e.message); } } }, '+' + n + 's'))));
    }
    clear(demoBox).append(h('div', { class: 'grid2 even' }, DEMOS.map((d) => {
      const blocked = d.needs === 'fake' && s.clock.mode !== 'fake';
      return h('div', null, h('h3', null, d.title), h('div', { class: 'note' }, d.blurb),
        h('button', { class: 'btn', type: 'button', disabled: blocked, onclick: () => runDemo(d) }, blocked ? 'Needs manual clock' : 'Run on ' + s.policy.toUpperCase()));
    })));
  };
}
