// Shared helpers: DOM builder, API client, and the single client-side store.
export function h(tag, attrs, ...kids) {
  const el = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs || {})) {
    if (v == null || v === false) continue;
    if (k === 'class') el.className = v;
    else if (k.startsWith('on')) el.addEventListener(k.slice(2), v);
    else if (k === 'text') el.textContent = v;
    else el.setAttribute(k, v === true ? '' : v);
  }
  for (const kid of kids.flat(Infinity)) {
    if (kid == null || kid === false) continue;
    el.append(kid instanceof Node ? kid : document.createTextNode(String(kid)));   // text nodes only: user data is never parsed as HTML
  }
  return el;
}
export const svg = (tag, attrs, ...kids) => {
  const el = document.createElementNS('http://www.w3.org/2000/svg', tag);
  for (const [k, v] of Object.entries(attrs || {})) if (v != null) el.setAttribute(k, v);
  for (const kid of kids.flat()) if (kid != null) el.append(kid instanceof Node ? kid : document.createTextNode(String(kid)));
  return el;
};
export const clear = (el) => { while (el.firstChild) el.removeChild(el.firstChild); return el; };

async function call(path, body) {
  let res;
  try {
    res = await fetch(path, body === undefined ? {} : { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) });
  } catch (e) { throw new Error('Cannot reach the UI server. Is it still running?'); }
  let data = {};
  try { data = await res.json(); } catch (e) { /* non-JSON error */ }
  if (!res.ok) throw new Error(data.message || ('Request failed (' + res.status + ')'));
  return data;
}
export const api = {
  state: () => call('/api/state'),
  op: (body) => call('/api/op', body),
  replay: (body) => call('/api/replay', body),
  benchmark: () => call('/api/benchmark'),
};

// ---- store ---------------------------------------------------------------
export const S = { state: null, activity: [], engine: null, fetchedAt: 0, lastEvent: null, error: null, subs: new Set() };
export function publish() { S.subs.forEach((f) => f()); }
export function applyFull(r) { S.state = r.state; S.activity = r.activity; S.engine = r.engine; S.fetchedAt = Date.now(); S.error = null; publish(); }
export async function refresh() { try { applyFull(await api.state()); } catch (e) { S.error = e.message; publish(); } }
export async function run(body) {
  const r = await api.op(body);
  S.state = r.state; S.fetchedAt = Date.now(); S.lastEvent = r.event; S.activity.push(r.event); S.activity = S.activity.slice(-300); S.error = null;
  publish();
  return r.event;
}

// Current engine time in seconds. With the real clock we extrapolate from the last fetch; a fake clock only moves on ADVANCE.
export function nowEst() {
  const c = S.state.clock;
  return c.mode === 'system' ? c.now + Math.floor((Date.now() - S.fetchedAt) / 1000) : c.now;
}
export function until(expiry) {
  if (expiry == null) return null;
  return expiry - nowEst();
}
export function fmtUntil(expiry) {
  const d = until(expiry);
  if (d == null) return '—';
  if (d <= 0) return 'due';
  if (d < 120) return d + 's';
  if (d < 7200) return Math.round(d / 60) + 'm';
  return Math.round(d / 3600) + 'h';
}
export const pct = (x) => (x * 100).toFixed(1) + '%';
export const fmtBytes = (n) => n < 1024 ? n + ' B' : n < 1048576 ? (n / 1024).toFixed(1) + ' KiB' : (n / 1048576).toFixed(2) + ' MiB';
export const fmtTime = (t) => new Date(t * 1000).toLocaleTimeString([], { hour12: false });
export const nf = (n) => Number(n).toLocaleString('en-US');

export const RESULT_LABEL = { HIT: 'cache hit', MISS_STORE: 'cache miss · served from store', NOT_FOUND: 'not found', OK: 'stored', DELETED: 'deleted', POLICY: 'policy switched', EXPIRED: 'swept', TIME: 'clock advanced', ERROR: 'error' };

export function eventTags(e) {
  const t = [];
  if (e.error) t.push(h('span', { class: 'tag err' }, 'error'));
  if (e.result === 'HIT') t.push(h('span', { class: 'tag hit' }, 'hit'));
  if (e.result === 'MISS_STORE') t.push(h('span', { class: 'tag' }, 'miss → store'));
  if (e.result === 'NOT_FOUND') t.push(h('span', { class: 'tag' }, 'not found'));
  if (e.evictionCount > 0) t.push(h('span', { class: 'tag evict' }, 'evicted ' + ((e.evictedKeys || []).join(', ') || e.evictionCount)));
  if (e.expirationCount > 0) t.push(h('span', { class: 'tag ttl' }, 'expired ' + ((e.expiredKeys || []).join(', ') || e.expirationCount)));
  return t;
}

export function statFigure(n, label, sub) {
  return h('div', { class: 'fig' }, h('div', { class: 'n' }, n), h('div', { class: 'l' }, label), sub ? h('div', { class: 's' }, sub) : null);
}
