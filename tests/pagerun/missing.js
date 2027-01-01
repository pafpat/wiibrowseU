// Signale ce qu'un script demande et qui n'existe pas (banc d'essai)
(() => {
  const seen = new Set(), own = console.log;
  const watch = (object, label) => {
    const below = Object.getPrototypeOf(object);
    Object.setPrototypeOf(object, new Proxy(below || {}, {
      get(t, p, r) {
        if (typeof p === 'string' && !(p in t) && !/^(on|__|_|\d)/.test(p) && !seen.has(label + p)) { seen.add(label + p); own('ABSENT ' + label + p); }
        return Reflect.get(t, p, r);
      }
    }));
  };
  for (const [o, l] of [[globalThis, ''], [document, 'document.'], [navigator, 'navigator.'], [performance, 'performance.'], [crypto.subtle, 'subtle.'], [screen, 'screen.']]) try { watch(o, l); } catch (e) { own('watch ' + l + e); }
  watch(Object.getPrototypeOf(document.createElement('div')), 'element.');
  const q = document.querySelector, g = document.getElementById;
  document.querySelector = s => { const r = q(s); if (!r) { own('NULL querySelector ' + s); const all = document.documentElement ? document.documentElement.innerHTML : ''; if (/^#_/.test(s)) { const body = document.body ? document.body.innerHTML.replace(/<script[\s\S]*?<\/script>/g, '<script/>') : '(pas de body)'; own('  corps (' + body.length + ') : ' + body.slice(0, 900)); } } return r; };
  document.getElementById = s => { const r = g(s); if (!r) own('NULL getElementById ' + s); return r; };
})();
{ // ce que le script ecrit dans la page (cadres compris)
  const h = __html;
  __html = (i, s, r) => { console.log('innerHTML <' + __tag(i) + '> ' + String(s).slice(0, 200)); h(i, s, r); console.log('   -> enfants ' + __children(i).length + ' corps ' + (document.body ? document.body.innerHTML.length : -1)); };
  const a = document.body && document.body.appendChild;
}
{
  const ins = __insert, cre = __create, mov = __move;
  let n = 0;
  __create = t => { const i = cre(t); if (n++ < 40) console.log('cree <' + t + '> ' + i); return i; };
  __insert = (c, p, b) => { if (n++ < 60) console.log('ajoute ' + c + ' <' + __tag(c) + '> dans <' + __tag(p) + '>'); ins(c, p, b); };
  __move = (c, p) => { if (n++ < 60) console.log('deplace ' + __tag(c) + ' vers ' + (p ? __tag(p) : 'rien')); mov(c, p); };
  const a = El.prototype.attachShadow;
  El.prototype.attachShadow = function (o) { console.log('attachShadow <' + __tag(this.i) + '> ' + JSON.stringify(o)); return a.call(this, o); };
}
{ // Media Source : ce que le lecteur en fait
  const sup = MediaSource.isTypeSupported, url = URL.createObjectURL, add = MediaSource.prototype.addSourceBuffer, app = SourceBuffer.prototype.appendBuffer;
  let n = 0;
  MediaSource.isTypeSupported = t => { const r = sup(t); if (n++ < 30) console.log('MSE supporte? ' + t + ' -> ' + r); return r; };
  URL.createObjectURL = o => { const u = url(o); console.log('MSE url ' + (o instanceof MediaSource) + ' [' + String(u) + '] ' + URL.createObjectURL.toString().slice(0, 60)); return u; };
  MediaSource.prototype.addSourceBuffer = function (t) { console.log('MSE tampon ' + t); return add.call(this, t); };
  SourceBuffer.prototype.appendBuffer = function (d) { console.log('MSE ajout ' + d.byteLength); return app.call(this, d); };
}
{ // comment les reponses video sont lues
  const open = XMLHttpRequest.prototype.open, send = XMLHttpRequest.prototype.send, get = fetch;
  let n = 0;
  XMLHttpRequest.prototype.send = function (b) { if (/videoplayback/.test(this.url) && n++ < 3) console.log('LECTURE xhr type=' + this.responseType + ' onprogress=' + !!this.onprogress + ' onload=' + !!this.onload + ' onrsc=' + !!this.onreadystatechange + ' onloadend=' + !!this.onloadend + ' ecouteurs=' + Object.keys(this.__l || {})); return send.call(this, b); };
  fetch = (input, o) => get(input, o).then(r => {
    if (/videoplayback/.test(String(input && input.url || input)) && n++ < 3) {
      console.log('LECTURE fetch signal=' + !!(o && o.signal));
      return new Proxy(r, {get(t, p) { if (typeof p === 'string' && p !== 'then') console.log('LECTURE champ ' + p); const v = t[p]; return typeof v === 'function' ? v.bind(t) : v; }});
    }
    return r;
  });
}
