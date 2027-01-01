(() => {
  const p = document.getElementById('movie_player'), v = document.querySelector('video'), text = s => { const e = document.querySelector(s); return e ? e.textContent.trim().slice(0, 200) : ''; };
  const call = n => { try { return p && p[n] ? JSON.stringify(p[n]()) : '-'; } catch (e) { return 'err ' + e; } };
  return ['classes=' + (p ? p.className : 'pas de lecteur'), 'erreur=' + text('.ytp-error-content') + ' | ' + text('.ytp-error'), 'etat=' + call('getPlayerState'), 'ms=' + [...Object.values(__sources)].map(s => s.readyState + ':' + s.sourceBuffers.length).join(),
    'qualites=' + call('getAvailableQualityLevels'), 'donnees=' + call('getVideoData').slice(0, 200), 'video=' + (v ? v.getAttribute('src') + ' mse=' + !!v.__mse : 'aucune')].join(' ;; ');
})()
