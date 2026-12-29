#!/bin/sh
# Construit tests/beta-test.html : verification des cles avec un faux stockage KV. A ouvrir dans un navigateur.
cd "$(dirname "$0")/.." || exit 1
{
  echo '<!DOCTYPE html><meta charset="utf-8"><title>Test des cles beta</title><pre id="o"></pre><script>'
  sed '/^export default/,$d' beta-server/site/worker/index.js
  sed -n '/^const ABC/,/^function make/p' beta-server/generateur.html | sed '$d'
  cat <<'JS'
const store = new Map([['file:version.txt', '45'], ['file:name.txt', '45 b0.042-3'], ['file:wwwiiu.wuhb', 'WUHB']]);
const env = { BETA: { get: async k => store.has(k) ? store.get(k) : null, put: async (k, v) => { store.set(k, v); } } };
const A = 'a'.repeat(64), B = 'b'.repeat(64);
async function ask(key, device, file = 'version.txt') {
  const r = await onRequest({ request: new Request('https://x/beta/' + file, { headers: { 'X-Beta-Key': key, 'X-Beta-Device': device } }), env, params: { file } });
  return r.status + ' ' + (await r.text()).trim();
}
(async () => {
  const k = newKey(), out = [];
  const check = (name, got, want) => out.push((got === want ? 'OK   ' : 'ECHEC ' + got + ' : ') + name);
  check('forme de la cle', String(/^[0-9A-Z]{64}$/.test(k) && normalizeKey(k) === k), 'true');
  check('1000 cles differentes', String(new Set(Array.from({length: 1000}, newKey)).size), '1000');
  check('cle non enregistree', await ask(k, A), '403 unknown');
  store.set('key:' + k, 'ami');
  check('premiere activation', await ask(k, A), '200 45');
  check('meme console', await ask(k, A), '200 45');
  check('autre console', await ask(k, B), '403 used');
  check('minuscules acceptees', await ask(k.toLowerCase(), A), '200 45');
  check('cle incomplete refusee', await ask(k.slice(1), A), '403 invalid');
  check('fichier wuhb', await ask(k, A, 'wwwiiu.wuhb'), '200 WUHB');
  check('fichier du nom', await ask(k, A, 'name.txt'), '200 45 b0.042-3');
  check('fichier interdit', await ask(k, A, 'key:' + k), '404 file');
  check('empreinte invalide', await ask(k, 'abc'), '403 invalid');
  store.delete('bound:' + k);
  check('cle liberee', await ask(k, B), '200 45');
  store.delete('key:' + k);
  check('cle desactivee', await ask(k, B), '403 unknown');
  document.getElementById('o').textContent = out.join('\n');
})();
</script>
JS
} > tests/beta-test.html
echo "ouvre tests/beta-test.html"
