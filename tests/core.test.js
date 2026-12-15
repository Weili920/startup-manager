// Checks the pure functions of src/ui.html: the code between its "core" and "page" marker lines.
// Run: node tests/core.test.js
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const assert = require('assert/strict');

const html = fs.readFileSync(path.join(__dirname, '..', 'src', 'ui.html'), 'utf8');
const from = html.indexOf('// ---------- core (pure: no DOM) ----------');
const to = html.indexOf('// ---------- page ----------');
assert.ok(from > 0 && to > from, 'marker lines not found in src/ui.html');
const ctx = vm.createContext({});
vm.runInContext(html.slice(from, to), ctx);
const get = name => vm.runInContext(name, ctx);
// Arrays made in the context aren't this realm's: compare plain copies.
const plain = v => JSON.parse(JSON.stringify(v));
const same = (actual, expected, msg) => assert.deepEqual(plain(actual), expected, msg);

let failed = 0, passed = 0;
function test(name, fn) {
  try {
    fn();
    passed++;
  } catch (e) {
    failed++;
    console.log(`FAIL ${name}\n  ${e.message.split('\n').join('\n  ')}`);
  }
}

// ---- settings ----
const cleanSettings = get('cleanSettings'), DEFAULTS = get('DEFAULTS');
test('settings: missing or broken ones are the defaults', () => {
  same(cleanSettings(null), plain(DEFAULTS));
  same(cleanSettings('x'), plain(DEFAULTS));
  same(cleanSettings({ theme: 'pink', lang: 'fr', showWindows: 'yes' }), plain(DEFAULTS));
  same(cleanSettings({ lang: 'constructor' }).lang, 'auto');
});
test('settings: good ones are kept, unknown ones dropped', () => {
  const s = { theme: 'light', lang: 'zh-TW', showWindows: true };
  same(cleanSettings({ ...s, old: 1 }), s);
});

// ---- words ----
const WORDS = get('WORDS'), LANGS = get('LANGS'), setLanguage = get('setLanguage'), tr = get('tr');
function inLang(lang, fn) {
  setLanguage(lang);
  try { fn(); } finally { setLanguage('en'); }
}
test('every language has the words English has, of the same kind', () => {
  const shape = v => typeof v === 'object' ? Object.fromEntries(Object.entries(v).map(([k, x]) => [k, shape(x)])) : typeof v;
  for (const lang of Object.keys(WORDS)) same(shape(WORDS[lang]), shape(WORDS.en), lang);
  same(Object.keys(LANGS), Object.keys(WORDS));
});
test('every word the markup names exists', () => {
  const keys = [...html.matchAll(/data-(?:t|tip|ph)="([^"]+)"/g)].map(m => m[1]);
  assert.ok(keys.length > 5);
  for (const lang of Object.keys(WORDS)) inLang(lang, () => {
    for (const k of keys) assert.equal(typeof tr(k), 'string', `${lang} ${k}`);
  });
});
test('every kind and filter has its words', () => {
  for (const lang of Object.keys(WORDS)) {
    for (const k of get('KINDS')) assert.ok(WORDS[lang].kinds[k] && WORDS[lang].kindNotes[k], `${lang} ${k}`);
    for (const f of get('FILTERS')) assert.ok(WORDS[lang].filters[f] && WORDS[lang].filterTips[f], `${lang} ${f}`);
  }
});
test('words with something in them', () => {
  assert.equal(tr('showWindows', 39), 'Show Windows tasks (39)');
  assert.equal(tr('failed.off', 'Steam', 'Access is denied.'), 'Couldn’t turn off “Steam”: Access is denied.');
  assert.equal(tr('date', new Date(2026, 11, 3)), 'Dec 3, 2026');
  inLang('zh-TW', () => {
    assert.equal(tr('date', new Date(2026, 11, 3)), '2026/12/3');
    assert.equal(tr('deleteTitle', 'Steam'), '刪除「Steam」？');
  });
});
test('an unknown language is English', () => {
  inLang('fr', () => assert.equal(tr('appName'), 'Startup Manager'));
});

// ---- items ----
const kindOf = get('kindOf'), shown = get('shown'), inFilter = get('inFilter'), matches = get('matches');
const counts = get('counts'), arrange = get('arrange'), scopeText = get('scopeText'), commandText = get('commandText');
const locationText = get('locationText'), userName = get('userName');

const item = (src, title, o = {}) => ({ id: `${src}:${title}`, src, name: title, title, cmd: '', com: false, file: '', missing: false,
  on: true, lock: false, since: 0, loc: '', pub: '', desc: '', icon: -1, ...o });
const ITEMS = [
  item('run-user', 'Steam', { on: false, cmd: '"C:\\Steam\\steam.exe" -silent', pub: 'Valve Corporation' }),
  item('run-user', 'discord', { cmd: '"C:\\Discord\\Update.exe" --processStart Discord.exe' }),
  item('run-machine', 'SecurityHealth', { lock: true, desc: 'Windows Security notification icon' }),
  item('run-machine32', 'Radmin', {}),
  item('folder-user', 'Notes.lnk', { title: 'Notes', missing: true }),
  item('folder-common', 'Tool.lnk', { title: 'Tool' }),
  item('task', '\\Vendor\\Update2', { title: 'Update2', trigger: 'boot', windows: false }),
  item('task', '\\Vendor\\Update10', { title: 'Update10', trigger: 'logon', user: 'PC\\me', windows: false }),
  item('task', '\\Microsoft\\Windows\\X', { title: 'X', trigger: 'logon', user: '', windows: true, missing: true, on: false }),
];
const ALL = { showWindows: true }, MINE = { showWindows: false };

test('kinds', () => {
  same(ITEMS.map(kindOf), ['run', 'run', 'run', 'run', 'folder', 'folder', 'task', 'task', 'task']);
});
test('Windows tasks are shown only when asked for', () => {
  assert.equal(shown(ITEMS, ALL).length, 9);
  assert.equal(shown(ITEMS, MINE).length, 8);
});
test('filters', () => {
  assert.equal(ITEMS.filter(i => inFilter(i, 'all')).length, 9);
  same(ITEMS.filter(i => inFilter(i, 'off')).map(i => i.title), ['Steam', 'X']);
  same(ITEMS.filter(i => inFilter(i, 'missing')).map(i => i.title), ['Notes', 'X']);
  same(counts(ITEMS, MINE), { all: 8, on: 7, off: 1, missing: 1 });
  same(counts(ITEMS, ALL), { all: 9, on: 7, off: 2, missing: 2 });
});
test('search: every word, anywhere, any case', () => {
  assert.ok(matches(ITEMS[0], ''));
  assert.ok(matches(ITEMS[0], '  '));
  assert.ok(matches(ITEMS[0], 'valve'));
  assert.ok(matches(ITEMS[0], 'STEAM silent'));
  assert.ok(!matches(ITEMS[0], 'steam discord'));
  assert.ok(matches(ITEMS[2], 'security icon'));
  assert.ok(matches(ITEMS[4], 'notes.lnk'));
});
test('arrange: groups in order, sorted by name (case and numbers as people read them)', () => {
  const g = arrange(ITEMS, ALL, 'all', '');
  same(g.map(x => x.kind), ['run', 'folder', 'task']);
  same(g[0].items.map(i => i.title), ['discord', 'Radmin', 'SecurityHealth', 'Steam']);
  same(g[1].items.map(i => i.title), ['Notes', 'Tool']);
  same(g[2].items.map(i => i.title), ['Update2', 'Update10', 'X']);
});
test('arrange: filtered and searched, groups stay (empty)', () => {
  const g = arrange(ITEMS, MINE, 'missing', '');
  same(g.map(x => x.items.map(i => i.title)), [[], ['Notes'], []]);
  same(arrange(ITEMS, ALL, 'all', 'vendor').map(x => x.items.length), [0, 0, 2]);
  same(arrange(ITEMS, ALL, 'all', 'update').map(x => x.items.length), [1, 0, 2], "Discord's Update.exe too");
});
test('scope: whose it is, or when it runs', () => {
  same(ITEMS.map(scopeText), ['This user', 'This user', 'All users', 'All users, 32-bit', 'This user', 'All users',
    'At startup', 'At me’s sign-in', 'At sign-in']);
  inLang('zh-TW', () => assert.equal(scopeText(ITEMS[7]), 'me 登入時'));
});
test('user names lose their domain', () => {
  assert.equal(userName('PC\\me'), 'me');
  assert.equal(userName('me'), 'me');
  assert.equal(userName(''), '');
});
test('commands and locations', () => {
  assert.equal(commandText(ITEMS[0]), '"C:\\Steam\\steam.exe" -silent');
  assert.equal(commandText(item('task', 'C', { com: true, cmd: '{1234}' })), 'COM handler {1234}');
  assert.equal(locationText(item('task', 'T', { loc: '\\Vendor' })), 'Task Scheduler › \\Vendor');
  assert.equal(locationText(item('run-user', 'R', { loc: 'HKEY_CURRENT_USER\\Run' })), 'HKEY_CURRENT_USER\\Run');
});

console.log(`${passed} passed, ${failed} failed`);
process.exit(failed ? 1 : 0);
