# Genere tests/prelude-test.html : la partie JavaScript de js.h avec un faux DOM. Ouvrir la page dans un navigateur.
cd "$(dirname "$0")" || exit 1
{
cat <<'HTML'
<!DOCTYPE html><meta charset=utf-8><title>Test du DOM de wwwiiu</title><pre id=out></pre><script>
const src =
HTML
printf 'String.raw`'; sed -n '/R"JS(/,/^)JS";/p' ../js.h | sed '1d;$d' | sed 's/`/${"`"}/g'; echo '`;'
cat <<'HTML'
const tree = {1: {tag: 'html', kids: [2], a: {}}, 2: {tag: 'body', kids: [3, 4], a: {}},
  3: {tag: 'a', kids: [], a: {id: 'lien', href: '/x'}, p: 2}, 4: {tag: 'div', kids: [], a: {class: 'menu', onclick: 'window.inline = 1'}, p: 2}};
tree[2].p = 1;
let next = 5, went = '';
const all = () => Object.keys(tree).map(Number);
const env = {
  __find: (s) => all().filter(i => s[0] === '.' ? (tree[i].a.class || '').split(' ').includes(s.slice(1))
    : s.startsWith('[id=') ? tree[i].a.id === s.slice(5, -2) : tree[i].tag === s),
  __text: i => tree[i].text || '', __html: (i, h, r) => { tree[i].text = h; },
  __attr: (i, n, v) => { if (v === undefined) return n in tree[i].a ? tree[i].a[n] : null; tree[i].a[n] = v; },
  __create: t => { tree[next] = {tag: t, kids: [], a: {}}; return next++; },
  __move: (c, p) => { const o = tree[c].p; if (o) tree[o].kids = tree[o].kids.filter(x => x !== c); tree[c].p = p; if (p) tree[p].kids.push(c); },
  __parent: i => tree[i].p || 0, __children: i => tree[i].kids.slice(), __tag: i => tree[i].tag,
  __go: u => { went = u; }, __fetch: () => '{"a":1}', __getcookie: () => '', __setcookie: () => {},
  __inner: i => tree[i].text || '', __outer: i => '<' + tree[i].tag + '>',
  __store: (a, kind, k, v) => { const m = stores[kind]; if (a === 0) return k in m ? m[k] : null; if (a === 1) { m[k] = v; return true; }
    if (a === 2) delete m[k]; if (a === 3) for (const x in m) delete m[x]; if (a === 4) return Object.keys(m); }
};
const stores = [{}, {}];
const unused = {
};
const test = `
const results = [];
const check = (name, ok) => results.push((ok ? 'OK   ' : 'ECHEC ') + name);
__location('https://exemple.test/dir/page?q=1#h');
check('location', location.hostname === 'exemple.test' && location.pathname === '/dir/page' && location.search === '?q=1');
let n = 0, dom = 0;
document.addEventListener('DOMContentLoaded', () => dom++);
setTimeout(x => { n += x; }, 0, 5);
const rep = setInterval(() => {}, 1);
__ready();
check('DOMContentLoaded et setTimeout', dom === 1 && n === 5);
clearInterval(rep);
check('clearInterval', __queue.length === 0);
const d = document.createElement('p');
document.body.appendChild(d);
d.className = 'neuf';
check('createElement + appendChild', document.querySelector('.neuf') === d && d.parentElement === document.body && document.body.children.length === 3);
d.remove();
check('remove', document.body.children.length === 2);
d.style.backgroundColor = 'red'; d.style.display = 'none';
check('style', d.getAttribute('style') === 'background-color: red; display: none' && d.style.backgroundColor === 'red' && d.hidden);
const a = document.getElementById('lien');
let seen = [];
a.addEventListener('click', e => { seen.push('a'); e.preventDefault(); });
document.body.addEventListener('click', () => seen.push('body'));
document.addEventListener('click', () => seen.push('doc'));
check('clic, remontee, preventDefault', __dispatch(a.i, 'click') === true && seen.join() === 'a,body,doc');
const m = document.querySelector('.menu');
check('onclick dans le HTML', __dispatch(m.i, 'click') === false && Function('return window.inline')() === 1);
m.classList.toggle('open');
check('classList', m.classList.contains('open') && m.closest('body') === document.body);
let typed = '';
m.addEventListener('input', e => { typed = e.target.value; });
__value(m.i, 'salut');
check('saisie', typed === 'salut');
check('base64', btoa('Wii U!') === 'V2lpIFUh' && atob('V2lpIFUh') === 'Wii U!' && atob(btoa('ab')) === 'ab');
check('URLSearchParams', new URLSearchParams('?a=1&b=x+y').get('b') === 'x y');
let got = '';
const x = new XMLHttpRequest(); x.onload = () => { got = x.responseText; }; x.open('get', '/d'); x.send(); __tick();
check('XMLHttpRequest', got === '{"a":1}' && x.status === 200);
const h = document.documentElement; h.className = 'no-js'; __hasjs();
check('no-js', h.className === 'js');
localStorage.setItem('a', 1); localStorage.b = 'x';
check('localStorage', localStorage.getItem('a') === '1' && localStorage.b === 'x' && localStorage.length === 2 && sessionStorage.length === 0 && Object.keys(localStorage).join() === 'a,b');
delete localStorage.a; localStorage.clear();
check('localStorage vide', localStorage.getItem('a') === null && localStorage.length === 0);
location.href = '/suite';
return results.join('\\n');`;
let out;
const names = Object.keys(env);
try {
  out = new Function('globalThis', ...names, src + '\nwith (globalThis) { return (() => {' + test + '})(); }')({}, ...names.map(k => env[k]));
} catch (e) { out = 'ECHEC ' + e.stack; }
document.getElementById('out').textContent = out + (went === '/suite' ? '\nOK   location.href' : '\nECHEC location.href');
</script>
HTML
} > prelude-test.html
