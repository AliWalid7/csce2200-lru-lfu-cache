import { h, clear, S, refresh } from './lib.js';
import * as overview from './overview.js';
import * as operations from './operations.js';
import * as policies from './policies.js';
import * as structures from './structures.js';
import * as benchmarks from './benchmarks.js';
import * as activity from './activity.js';

const PAGES = [['overview', 'Overview', overview], ['operations', 'Operations', operations], ['policies', 'Policies', policies],
  ['structures', 'Data structures', structures], ['benchmarks', 'Benchmark lab', benchmarks], ['activity', 'Activity & storage', activity]];
const view = document.getElementById('view'), nav = document.getElementById('nav'), foot = document.getElementById('engine-foot');
let current = null, updater = null, toast = null;

function route() {
  const id = (location.hash || '#overview').slice(1), page = PAGES.find((p) => p[0] === id) || PAGES[0];
  current = page[0];
  clear(nav).append(...PAGES.map((p) => h('a', { href: '#' + p[0], 'aria-current': p[0] === current ? 'page' : null }, p[1])));
  clear(view); updater = page[2].mount(view); document.title = page[1] + ' — Cache Console';
  if (S.state) updater();
}
function paint() {
  if (S.state && updater) updater();
  clear(foot);
  if (S.error) foot.append(h('span', { class: 'dot bad' }), 'engine unreachable');
  else if (S.state) {
    foot.append(h('div', null, h('span', { class: 'dot' }), 'engine pid ' + S.engine.pid), h('div', null, 'cap ' + S.state.capacity + ' · ' + S.state.policy.toUpperCase()));
    if (S.engine.restarts) foot.append(h('div', null, 'restarted ×' + S.engine.restarts + ' (cache state reset)'));
  }
  if (toast) { toast.remove(); toast = null; }
  if (S.error) { toast = h('div', { class: 'toast', role: 'alert' }, S.error); document.body.append(toast); }
}
S.subs.add(paint);
window.addEventListener('hashchange', route);
route();
refresh();
setInterval(() => { if (document.visibilityState === 'visible') refresh(); }, 4000);
