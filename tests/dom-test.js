let bad = 0;
const check = (name, ok) => { __out((ok ? 'OK    ' : 'ECHEC ') + name); if (!ok) bad++; };
const main = async () => {
  __location('https://exemple.test/dir/page?q=1#h');
  __ready();
  const box = document.createElement('div'); document.body.appendChild(box);
  const a = document.createElement('p'), b = document.createElement('p'), c = document.createElement('p');
  box.append(a, c); box.insertBefore(b, c);
  check('insertBefore', box.children[1] === b && box.children.length === 3 && a.nextSibling === b && c.previousElementSibling === b);
  const t = document.createTextNode('salut le monde'); a.appendChild(t);
  check('texte', t.nodeType === 3 && a.firstChild === t && a.textContent === 'salut le monde' && a.childNodes.length === 1);
  t.nodeValue = 'autre'; check('modifier un texte', a.textContent === 'autre');
  a.dataset.userId = '7'; check('dataset', a.getAttribute('data-user-id') === '7' && a.dataset.userId === '7' && Object.keys(a.dataset).join() === 'userId');
  a.removeAttribute('data-user-id'); check('removeAttribute', !a.hasAttribute('data-user-id'));
  a.className = 'x'; a.classList.replace('x', 'y'); check('classList', a.className === 'y' && a.classList.length === 1);
  const d = a.cloneNode(true); check('cloneNode', d !== a && d.className === 'y' && d.textContent === 'autre');
  b.replaceWith(d); check('replaceWith', box.children[1] === d);
  const f = document.createDocumentFragment(); f.append(document.createElement('i'), document.createElement('i')); box.appendChild(f);
  check('fragment', box.children.length === 5);
  let n = 0; a.addEventListener('ping', () => n++, {once: true}); a.dispatchEvent(new CustomEvent('ping')); a.dispatchEvent(new Event('ping'));
  check('once', n === 1);
  const form = document.createElement('form'); form.setAttribute('action', '/envoi');
  const field = document.createElement('input'); field.setAttribute('name', 'q'); field.value = 'wii u';
  const button = document.createElement('button'); form.append(field, button); box.appendChild(form);
  let submitted = 0; form.addEventListener('submit', e => { submitted++; e.preventDefault(); });
  check('envoi de formulaire', __dispatch(button.i, 'click') === true && submitted === 1);
  form.submit(); check('form.submit', went === 'https://exemple.test/envoi?q=wii+u');
  const link = document.createElement('a'); link.setAttribute('href', '../x?y=1'); box.appendChild(link);
  check('lien absolu', link.href === 'https://exemple.test/x?y=1');
  const u = new URL('/a/./b/../c?k=v&k=w#z', 'http://Hote.test:80/d');
  check('URL', u.href === 'http://hote.test/a/c?k=v&k=w#z' && u.searchParams.getAll('k').join() === 'v,w' && u.origin === 'http://hote.test');
  u.searchParams.set('k', '2'); check('searchParams', u.search === '?k=2');
  history.pushState({p: 2}, '', '/autre?z=1'); check('pushState', location.pathname === '/autre' && location.search === '?z=1');
  check('mesures', a.offsetWidth === 30 && a.getBoundingClientRect().bottom === 42);
  check('matchMedia', matchMedia('(min-width: 800px)').matches && !matchMedia('(max-width: 600px)').matches);
  check('Intl', typeof new Intl.NumberFormat('fr').format(1234.5) === 'string' && new Intl.DateTimeFormat('fr').format(new Date(2026, 0, 5)).includes('05'));
  check('TextEncoder', new TextDecoder().decode(new TextEncoder().encode('é€😀')) === 'é€😀');
  const o = {a: [1, {b: new Map([[1, 2]])}]}; o.self = o; const copy = structuredClone(o);
  check('structuredClone', copy !== o && copy.self === copy && copy.a[1].b.get(1) === 2);
  check('FormData', [...new FormData(form)].join() === 'q,wii u');
  // les promesses et les minuteurs
  const drive = async p => { let done = false, value, error; p.then(v => { done = true; value = v; }, e => { done = true; error = e; });
    for (let k = 0; k < 20 && !done; k++) { await null; __queue.forEach(x => x.at = 0); __tick(); await null; } if (error) throw error; return value; };
  const r = await drive(fetch('/api', {method: 'POST', body: new URLSearchParams({a: '1'})}));
  check('fetch POST', r.ok && r.status === 200 && sent.method === 'POST' && sent.body === 'a=1' && sent.type.startsWith('application/x-www-form') && sent.url === 'https://exemple.test/api');
  check('json', (await drive(r.json())).a === 1 && r.headers.get('Content-Type') === 'application/json');
  const nf = await drive(fetch('/404')); check('fetch 404', !nf.ok && nf.status === 404);
  let failed = false; try { await drive(fetch('/absent')); } catch (e) { failed = true; } check('fetch refuse', failed);
  const x = new XMLHttpRequest(); let got; x.responseType = 'json'; x.onload = () => { got = x.response; }; x.open('get', 'd'); x.send(); __queue.forEach(q => q.at = 0); __tick();
  check('XMLHttpRequest', got && got.a === 1 && x.status === 200 && x.readyState === 4);
  // MutationObserver
  const seen = [], obs = new MutationObserver(records => seen.push(...records));
  const root = document.createElement('div'); document.body.appendChild(root);
  obs.observe(root, {childList: true, attributes: true, subtree: true, attributeOldValue: true});
  const kid = document.createElement('p'); root.appendChild(kid); kid.setAttribute('class', 'a'); kid.classList.add('b'); kid.remove();
  for (let k = 0; k < 4; k++) await null;
  check('MutationObserver', seen.length === 4 && seen[0].type === 'childList' && seen[0].addedNodes[0] === kid && seen[1].attributeName === 'class' && seen[2].oldValue === 'a' && seen[3].removedNodes[0] === kid);
  obs.disconnect(); root.appendChild(kid); await null; await null;
  check('disconnect', seen.length === 4);
  // canvas
  const cv = document.createElement('canvas'); cv.width = 200; document.body.appendChild(cv);
  const g = cv.getContext('2d');
  check('contexte', g && cv.getContext('2d') === g && g.canvas === cv && cv.width === 200 && cv.height === 150 && cv.getContext('webgl') === null);
  calls.length = 0;
  const grad = g.createLinearGradient(0, 0, 10, 0); g.fillStyle = grad; grad.addColorStop(0, 'red'); grad.addColorStop(1, 'blue'); g.fillRect(1, 2, 3, 4);
  check('degrade envoye au dessin', calls[0][0] === 'gradient' && calls[0].includes('blue') && calls[1][0] === 'fillRect' && g.fillStyle === grad);
  g.fillStyle = '#fff'; g.save(); g.fillStyle = '#000'; g.restore();
  check('save et restore', g.fillStyle === '#fff'); g.strokeStyle = 'nimporte';
  check('couleur refusee', g.strokeStyle === '#000000');
  g.font = '20px serif';
  check('mesure et image', g.measureText('abc').width === 42 && g.getImageData(0, 0, 2, 3).data.length === 24 && g.getTransform().e === 5);
  // images
  const img = new Image(); let loaded = 0; img.onload = () => loaded++; img.src = 'a.png';
  const bad2 = new Image(); let failed2 = 0; bad2.onerror = () => failed2++; bad2.src = 'absente.png';
  for (let k = 0; k < 6; k++) { __queue.forEach(x => x.at = 0); __tick(); }
  check('images chargees', loaded === 1 && failed2 === 1 && img.naturalWidth === 8 && img.height === 4);
  calls.length = 0; g.drawImage(img, 0, 0);
  check('drawImage', calls[0][0] === 'drawImage' && calls[0][1] === 'https://exemple.test/a.png');
  // WebSocket
  const events = [], sock = new WebSocket('/direct');
  sock.onopen = () => events.push('open'); sock.onmessage = e => events.push(e.data); sock.addEventListener('close', e => events.push('close ' + e.code));
  check('adresse wss', sock.url === 'wss://exemple.test/direct' && sock.readyState === WebSocket.CONNECTING);
  let threw = false; try { sock.send('trop tot'); } catch (e) { threw = true; }
  __wsevent(1, 0); sock.send('salut'); sock.send(new Uint8Array([1])); __wsevent(1, 1, 'recu'); sock.close(); __wsevent(1, 2, '', 1000);
  check('WebSocket', threw && events.join() === 'open,recu,close 1000' && wsSent[0][0] === 'salut' && wsSent[1][1] === true && wsClosed[0] === 1000 && sock.readyState === 3);
  const no = new WebSocket('wss://refuse.test/'); let closed = false; no.onclose = () => { closed = true; };
  __queue.forEach(x => x.at = 0); __tick();
  check('connexion refusee', closed);
  // Worker, y compris depuis un Blob
  const w = new Worker(URL.createObjectURL(new Blob(['postMessage(1)']))); let got2; w.onmessage = e => { got2 = e.data; };
  w.postMessage({a: 1}); __wkevent(1, 0, 'ok'); w.terminate();
  check('Worker', posted[0][1] === 'postMessage(1)' && posted[1].a === 1 && got2 === 'ok' && stopped === 1);
  // lecteurs video des sites
  const holder = document.createElement('div'); document.body.appendChild(holder);
  const video = document.createElement('video'); video.setAttribute('src', 'film.mp4'); holder.appendChild(video);
  asked.length = 0; video.play(); video.pause();
  check('video : play et pause', asked[0][0] === 'play' && asked[0][1] === 'https://exemple.test/film.mp4' && asked[1][0] === 'pause' && video.paused === true);
  let fulls = 0; document.addEventListener('fullscreenchange', () => fulls++);
  holder.requestFullscreen(); videoNow = [1, 0, 1, 12.5, 90]; __videoEvent('fullscreenchange');
  check('plein ecran par le bouton du site', asked[2][0] === 'full' && document.fullscreenElement === holder && fulls === 1 && video.paused === false && video.currentTime === 12.5 && video.duration === 90);
  let ticks = 0; video.addEventListener('timeupdate', () => ticks++); __videoEvent('timeupdate');
  document.exitFullscreen(); videoNow = [1, 0, 0, 13, 90];
  check('sortie et avancement', ticks === 1 && asked[3][0] === 'exit' && document.fullscreenElement === null);
  asked.length = 0; video.src = 'direct.m3u8';
  check('adresse donnee par script', asked[0][0] === 'source' && asked[0][1].endsWith('/direct.m3u8') && video.canPlayType('application/vnd.apple.mpegurl') === 'maybe');
  __out(bad + ' echec(s)');
};
main().catch(e => __out('ECHEC ' + e + '\n' + e.stack));
