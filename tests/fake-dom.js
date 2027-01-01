// Faux document : les fonctions natives de js.h, en JavaScript
const __out = globalThis.print;
const tree = {};
let count = 0, went = '';
const __mk = (tag, attrs, text) => { tree[++count] = {tag, kids: [], a: attrs || {}, p: 0, text: text || ''}; return count; };
const __detach = c => { const o = tree[c].p; if (o) tree[o].kids = tree[o].kids.filter(x => x !== c); tree[c].p = 0; };
var __insert = (c, p, b) => { __detach(c); const k = tree[p].kids, at = b ? k.indexOf(b) : -1; if (at < 0) k.push(c); else k.splice(at, 0, c); tree[c].p = p; };
const __walk = (i, out) => { for (const k of tree[i].kids) { out.push(k); __walk(k, out); } return out; };
const __one = (i, s) => s.split(',').some(sel => {
  const n = tree[i]; sel = sel.trim().split(/\s+/).pop();
  if (!n.tag) return false;
  if (sel[0] === '.') return (n.a.class || '').split(' ').includes(sel.slice(1));
  if (sel[0] === '[') { const m = /^\[([\w-]+)(?:="(.*)")?\]$/.exec(sel); return !!m && m[1] in n.a && (m[2] === undefined || n.a[m[1]] === m[2]); }
  const m = /^(\w+)(?:\[([\w-]+)\])?$/.exec(sel);
  return !!m && n.tag === m[1] && (!m[2] || m[2] in n.a);
});
var __find = (s, from) => (from ? __walk(from, []) : [1, ...__walk(1, [])]).filter(i => __one(i, s));
var __text = i => tree[i].tag ? tree[i].kids.map(__text).join('') : tree[i].text;
var __html = (i, h, replace) => {
  if (replace) for (const k of tree[i].kids.slice()) __detach(k);
  const plain = String(h).replace(/<[^>]*>/g, '').replace(/&lt;/g, '<').replace(/&amp;/g, '&');
  if (plain) __insert(__mk('', null, plain), i, 0);
};
var __attr = (i, n, v) => { if (v === undefined) return n in tree[i].a ? tree[i].a[n] : null; tree[i].a[n] = v; };
var __create = t => __mk(t.toLowerCase()), __newtext = t => __mk('', null, t);
var __move = (c, p) => { if (p) __insert(c, p, 0); else __detach(c); };
var __parent = i => tree[i].p, __nodes = i => tree[i].kids.slice(), __children = i => tree[i].kids.filter(k => tree[k].tag), __tag = i => tree[i].tag;
var __names = i => Object.keys(tree[i].a), __remattr = (i, n) => { delete tree[i].a[n]; }, __rect = () => [1, 2, 30, 40];
var __dialog = () => true;
const asked = [];
let videoNow = [0, 1, 0, 0, 0];
var __video = (op, url) => asked.push([op, url]);
var __videostate = () => videoNow;
// canvas, images, connexions et workers : on note les appels
const calls = [];
var __cvnew = () => 1;
var __cv = (id, op, ...a) => { calls.push([op, ...a]); if (op === 'measureText') return 42; if (op === 'getImageData') return new ArrayBuffer(a[2] * a[3] * 4); if (op === 'set') return a[1] !== 'nimporte'; if (op === 'getTransform') return [1, 0, 0, 1, 5, 6]; };
var __image = url => url.includes('absente') ? null : [8, 4];
let wsSent = [], wsClosed = null, posted = [], stopped = 0;
var __wsopen = url => url.includes('refuse') ? 0 : 1;
var __wssend = (id, d, binary) => wsSent.push([d, binary]);
var __wsclose = (id, code, reason) => { wsClosed = [code, reason]; };
var __wkstart = (url, code) => { posted.push([url, code]); return 1; };
var __wkpost = (id, d) => posted.push(d);
var __wkstop = () => { stopped++; };
var __go = u => { went = u; }, __getcookie = () => '', __setcookie = () => {};
var __fetch = () => '{"a":1}', __inner = i => __text(i), __outer = i => '<' + tree[i].tag + '>';
let sent = null;
var __request = (method, url, body, type) => { sent = {method, url, body, type}; return url.includes('absent') ? null : [url.includes('404') ? 404 : 200, 'application/json', '{"a":1}']; };
const __stores = [{}, {}];
var __store = (a, kind, k, v) => { const m = __stores[kind]; if (a === 0) return k in m ? m[k] : null; if (a === 1) { m[k] = v; return true; }
  if (a === 2) delete m[k]; if (a === 3) for (const x in m) delete m[x]; if (a === 4) return Object.keys(m); };
const __root = __mk('html'), __head = __mk('head'), __body = __mk('body');
__insert(__head, __root, 0); __insert(__body, __root, 0);
