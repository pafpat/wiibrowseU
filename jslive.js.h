// Troisieme partie du DOM : canvas 2D, images, WebSocket, Web Workers, Blob et MutationObserver.
// Teste sur PC avec le vrai moteur : sh tests/make-qjs-test.sh
static const char *PRELUDE_LIVE = R"JS(
// --- canvas 2D : le dessin est fait en C++ (canvas.h), ici il n'y a que l'interface
var CanvasGradient = class {
  constructor(g) { this.g = g; this.stops = []; }
  addColorStop(offset, color) { this.stops.push(+offset, String(color)); }
};
var ImageData = class {
  constructor(a, b, c) {
    if (typeof a === 'number') { this.width = a | 0; this.height = b | 0; this.data = new Uint8ClampedArray(this.width * this.height * 4); }
    else { this.data = a; this.width = b | 0; this.height = c || a.length / 4 / b; }
  }
};
var DOMMatrix = class { constructor(m) { [this.a, this.b, this.c, this.d, this.e, this.f] = m || [1, 0, 0, 1, 0, 0]; } };
var Path2D = class { constructor() { this.ops = []; } };
for (const op of ['moveTo', 'lineTo', 'closePath', 'rect', 'arc', 'ellipse', 'arcTo', 'bezierCurveTo', 'quadraticCurveTo', 'roundRect'])
  Path2D.prototype[op] = function (...a) { this.ops.push([op, a]); };
var CanvasRenderingContext2D = class {
  constructor(el, id) {
    this.canvas = el; this.__id = id; this.__stack = [];
    this.__s = {fillStyle: '#000000', strokeStyle: '#000000', lineWidth: 1, globalAlpha: 1, font: '10px sans-serif', textAlign: 'start',
      textBaseline: 'alphabetic', globalCompositeOperation: 'source-over', lineCap: 'butt', lineJoin: 'miter', miterLimit: 10,
      shadowBlur: 0, shadowColor: 'rgba(0, 0, 0, 0)', shadowOffsetX: 0, shadowOffsetY: 0, imageSmoothingEnabled: true};
  }
  __apply(which) { // un degrade recoit souvent ses couleurs apres avoir ete choisi : on l'envoie au moment de dessiner
    const g = this.__s[which];
    if (g instanceof CanvasGradient) __cv(this.__id, 'gradient', which, ...g.g, ...g.stops);
  }
  __path(p) { if (p instanceof Path2D) { __cv(this.__id, 'beginPath'); for (const [op, a] of p.ops) this[op](...a); return true; } return false; }
  save() { this.__stack.push({...this.__s}); __cv(this.__id, 'save'); }
  restore() { if (this.__stack.length) { this.__s = this.__stack.pop(); __cv(this.__id, 'restore'); } }
  fill(a, b) { const own = this.__path(a); this.__apply('fillStyle'); __cv(this.__id, 'fill', (own ? b : a) === 'evenodd'); }
  stroke(p) { this.__path(p); this.__apply('strokeStyle'); __cv(this.__id, 'stroke'); }
  clip(a, b) { const own = this.__path(a); __cv(this.__id, 'clip', (own ? b : a) === 'evenodd'); }
  roundRect(x, y, w, h, r) { __cv(this.__id, 'roundRect', x, y, w, h, Array.isArray(r) ? +r[0] || 0 : typeof r === 'object' && r ? r.x || 0 : +r || 0); }
  fillRect(x, y, w, h) { this.__apply('fillStyle'); __cv(this.__id, 'fillRect', x, y, w, h); }
  strokeRect(x, y, w, h) { this.__apply('strokeStyle'); __cv(this.__id, 'strokeRect', x, y, w, h); }
  fillText(t, x, y, max) { this.__apply('fillStyle'); __cv(this.__id, 'fillText', String(t), x, y, max || 0); }
  strokeText(t, x, y, max) { this.__apply('strokeStyle'); __cv(this.__id, 'strokeText', String(t), x, y, max || 0); }
  measureText(t) {
    const width = __cv(this.__id, 'measureText', String(t)) || 0, size = parseFloat((/([\d.]+)px/.exec(this.__s.font) || [0, 10])[1]);
    return {width, actualBoundingBoxAscent: size * 0.8, actualBoundingBoxDescent: size * 0.2, actualBoundingBoxLeft: 0, actualBoundingBoxRight: width, fontBoundingBoxAscent: size * 0.9, fontBoundingBoxDescent: size * 0.25};
  }
  setTransform(a, b, c, d, e, f) {
    if (typeof a === 'object' && a) ({a, b, c, d, e, f} = a);
    __cv(this.__id, 'setTransform', a ?? 1, b ?? 0, c ?? 0, d ?? 1, e ?? 0, f ?? 0);
  }
  resetTransform() { this.setTransform(1, 0, 0, 1, 0, 0); }
  getTransform() { return new DOMMatrix(__cv(this.__id, 'getTransform')); }
  drawImage(image, ...a) {
    if (!image) return;
    if (image.__cvid) __cv(this.__id, 'drawCanvas', image.__cvid, ...a);
    else if (image.tagName === 'CANVAS') return;
    else if (image.src) __cv(this.__id, 'drawImage', new URL(image.src, location.href).href, ...a);
  }
  createLinearGradient(x0, y0, x1, y1) { return new CanvasGradient([1, x0, y0, x1, y1, 0, 0]); }
  createRadialGradient(x0, y0, r0, x1, y1, r1) { return new CanvasGradient([2, x0, y0, r0, x1, y1, r1]); }
  createConicGradient(angle, x, y) { return new CanvasGradient([3, angle, x, y, 0, 0, 0]); }
  createPattern() { return null; }
  getImageData(x, y, w, h) {
    w = Math.abs(w | 0) || 1; h = Math.abs(h | 0) || 1;
    const buffer = __cv(this.__id, 'getImageData', x | 0, y | 0, w, h);
    return buffer ? new ImageData(new Uint8ClampedArray(buffer), w, h) : new ImageData(w, h);
  }
  createImageData(w, h) { return typeof w === 'object' ? new ImageData(w.width, w.height) : new ImageData(Math.abs(w), Math.abs(h)); }
  putImageData(d, x, y) { __cv(this.__id, 'putImageData', d.data, d.width, d.height, x | 0, y | 0); }
  setLineDash() {} getLineDash() { return []; } isPointInPath() { return false; } isPointInStroke() { return false; }
  getContextAttributes() { return {alpha: true}; } drawFocusIfNeeded() {} reset() { __cv(this.__id, 'reset'); }
};
for (const op of ['beginPath', 'closePath', 'moveTo', 'lineTo', 'rect', 'arc', 'ellipse', 'arcTo', 'bezierCurveTo', 'quadraticCurveTo', 'clearRect', 'translate', 'rotate', 'scale', 'transform'])
  CanvasRenderingContext2D.prototype[op] = function (...a) { __cv(this.__id, op, ...a); };
for (const name of ['fillStyle', 'strokeStyle', 'lineWidth', 'globalAlpha', 'font', 'textAlign', 'textBaseline', 'globalCompositeOperation', 'lineCap', 'lineJoin', 'miterLimit', 'shadowBlur', 'shadowColor', 'shadowOffsetX', 'shadowOffsetY', 'imageSmoothingEnabled'])
  Object.defineProperty(CanvasRenderingContext2D.prototype, name, {configurable: true,
    get() { return this.__s[name]; },
    set(v) { // une valeur refusee (couleur inconnue) laisse l'ancienne, comme dans un navigateur
      if (v instanceof CanvasGradient || __cv(this.__id, 'set', name, v) !== false) this.__s[name] = v;
    }});
E.getContext = function (type) {
  if (__tag(this.i) !== 'canvas' || type !== '2d') return null;
  if (!this.__ctx) {
    const id = __cvnew(this.i);
    if (!id) return null;
    this.__cvid = id;
    this.__ctx = new CanvasRenderingContext2D(this, id);
  }
  return this.__ctx;
};
E.toDataURL = function () { return 'data:,'; };
const __dimension = (name, standard, box) => __def(E, {[name]: __gs(function () {
  const a = parseInt(__attr(this.i, name));
  if (__tag(this.i) === 'canvas') return a >= 0 ? a : standard;
  return a >= 0 ? a : __rect(this.i)[box] || (__tag(this.i) === 'img' && this.naturalWidth ? this['natural' + name[0].toUpperCase() + name.slice(1)] : 0);
}, function (v) {
  __attr(this.i, name, String(v | 0));
  if (this.__cvid) __cv(this.__cvid, 'size', this.width, this.height);
})});
__dimension('width', 300, 2);
__dimension('height', 150, 3);
// --- objets standards que les scripts attendent
var NodeFilter = {SHOW_ALL: 0xFFFFFFFF, SHOW_ELEMENT: 1, SHOW_TEXT: 4, SHOW_COMMENT: 128, FILTER_ACCEPT: 1, FILTER_REJECT: 2, FILTER_SKIP: 3};
const __walker = (root, what = 0xFFFFFFFF, filter = null) => {
  const accept = n => {
    const bit = n.nodeType === 1 ? 1 : n.nodeType === 3 ? 4 : 128;
    if (!(what & bit)) return 3;
    if (!filter) return 1;
    return typeof filter === 'function' ? filter(n) : filter.acceptNode(n);
  };
  let list = null;
  const items = () => {
    if (list) return list;
    list = [];
    const walk = (n, depth) => { if (depth > 200) return; for (const c of n.childNodes) { const r = accept(c); if (r === 1) list.push(c); if (r !== 2) walk(c, depth + 1); } };
    walk(root === document ? document.documentElement : root, 0);
    return list;
  };
  return {root, whatToShow: what, filter, currentNode: root, referenceNode: root,
    nextNode() { const l = items(), i = l.indexOf(this.currentNode), n = l[i + 1]; if (!n) return null; this.referenceNode = n; return this.currentNode = n; },
    previousNode() { const l = items(), i = l.indexOf(this.currentNode); if (i <= 0) return null; return this.currentNode = l[i - 1]; },
    parentNode() { const p = this.currentNode !== root && this.currentNode.parentElement; return p ? this.currentNode = p : null; },
    firstChild() { const c = this.currentNode.childNodes.find(n => accept(n) === 1); return c ? this.currentNode = c : null; },
    nextSibling() { let n = this.currentNode.nextSibling; while (n && accept(n) !== 1) n = n.nextSibling; return n ? this.currentNode = n : null; }};
};
document.createTreeWalker = __walker;
document.createNodeIterator = __walker;
var DOMException = class extends Error { constructor(message = '', name = 'Error') { super(message); this.name = name; } };
var PerformanceEntry = class {}, PerformanceResourceTiming = class extends PerformanceEntry {};
var crypto = globalThis.crypto || {};
crypto.subtle = {
  digest(algorithm, data) {
    const name = (typeof algorithm === 'string' ? algorithm : algorithm && algorithm.name || '').toUpperCase();
    const out = __digest(name, ArrayBuffer.isView(data) ? data : new Uint8Array(data));
    return out ? Promise.resolve(out) : Promise.reject(new DOMException('Unrecognized name.', 'NotSupportedError'));
  }
};
Object.defineProperty(globalThis, 'isSecureContext', {configurable: true, get: () => location.protocol === 'https:'});
Object.defineProperty(globalThis, 'origin', {configurable: true, get: () => location.origin});
var CSS = {supports: () => false, escape: s => String(s).replace(/[^\w-]/g, c => '\\' + c)};
document.elementFromPoint = () => document.body;
document.elementsFromPoint = () => [document.body];
var visualViewport = {width: innerWidth, height: innerHeight, scale: 1, offsetTop: 0, offsetLeft: 0, pageTop: 0, pageLeft: 0, addEventListener() {}, removeEventListener() {}};
screen.orientation = {type: 'landscape-primary', angle: 0, addEventListener() {}};
var DOMParser = class { parseFromString(s) { const box = document.createElement('div'); box.innerHTML = String(s); box.body = box; box.documentElement = box; return box; } };
var NodeList = Array, HTMLCollection = Array;
__def(document, {styleSheets: __g(() => __q('style, link[rel="stylesheet"]'))});
var Audio = class { constructor(src) { this.src = src || ''; } play() { return Promise.resolve(); } pause() {} load() {} canPlayType() { return ''; } addEventListener() {} removeEventListener() {} };
// classes que les scripts examinent (prototype) meme sans s'en servir
var EventTarget = class { constructor() {} };
EventTarget.prototype.addEventListener = function (t, f, o) { __options(this, t, f, o); };
EventTarget.prototype.removeEventListener = function (t, f) { __unlisten(this, t, f); };
EventTarget.prototype.dispatchEvent = function (ev) { if (!ev.target) ev.target = this; __fire(this, ev.type, ev); return !ev.defaultPrevented; };
var ReadableStream = class {}, WritableStream = class {}, TransformStream = class {}, MessagePort = class extends EventTarget {}, BroadcastChannel = class extends EventTarget { postMessage() {} close() {} },
  ServiceWorker = class extends EventTarget {}, Client = class {}, FileReader = class extends EventTarget {};
performance.getEntries = () => [];

// --- Media Source : la page donne elle-meme les morceaux de sa video (mse.h les decoupe)
const __ranges = list => ({length: list.length, start: i => list[i][0], end: i => list[i][1]});
var SourceBuffer = class extends EventTarget {
  constructor(parent, id) { super(); this.__parent = parent; this.__id = id; this.updating = false; this.mode = 'segments'; this.__offset = 0;
    this.appendWindowStart = 0; this.appendWindowEnd = Infinity; }
  get buffered() { const r = __mse('range', this.__id); return __ranges(r ? [r] : []); }
  get timestampOffset() { return this.__offset; }
  set timestampOffset(v) { this.__offset = +v; __mse('offset', this.__id, +v); }
  __done(ok) {
    __schedule(() => {
      this.updating = false;
      for (const type of ok ? ['update', 'updateend'] : ['error', 'updateend']) { const ev = new Event(type); ev.target = this; ev.isTrusted = true; __fire(this, type, ev); }
    }, 0);
  }
  appendBuffer(data) {
    if (this.updating) throw new DOMException('updating', 'InvalidStateError');
    this.updating = true;
    const ev = new Event('updatestart'); ev.target = this; __fire(this, 'updatestart', ev);
    this.__done(__mse('append', this.__id, data));
  }
  remove() { this.updating = true; this.__done(true); }
  abort() {}
  changeType() {}
};
var MediaSource = class extends EventTarget {
  constructor() { super(); this.readyState = 'closed'; this.sourceBuffers = []; this.activeSourceBuffers = this.sourceBuffers; this.__duration = NaN; }
  static isTypeSupported(type) { return !!__mse('supported', 0, String(type)); }
  get duration() { return this.__duration; }
  set duration(v) { this.__duration = +v; }
  addSourceBuffer(type) {
    if (!MediaSource.isTypeSupported(type)) throw new DOMException('type', 'NotSupportedError');
    const id = __mse('add');
    if (!id) throw new DOMException('quota', 'QuotaExceededError');
    const buffer = new SourceBuffer(this, id);
    this.sourceBuffers.push(buffer);
    return buffer;
  }
  removeSourceBuffer(b) { const i = this.sourceBuffers.indexOf(b); if (i >= 0) this.sourceBuffers.splice(i, 1); }
  endOfStream() { this.readyState = 'ended'; __mse('end'); }
  setLiveSeekableRange() {} clearLiveSeekableRange() {}
  __open() {
    __schedule(() => { this.readyState = 'open'; const ev = new Event('sourceopen'); ev.target = this; ev.isTrusted = true; __fire(this, 'sourceopen', ev); }, 0);
  }
};
const __sources = {};
let __sourceId = 0, __attached = null;
const __sourceUrl = o => { const u = 'blob:wwwiiu-mse/' + (++__sourceId); __sources[u] = o; return u; };
const __attach = (video, url) => {
  const source = __sources[url];
  if (!source || __attached === source) return;
  __mse('reset');
  __attached = source;
  video.__mse = source;
  source.__open();
};
// une balise <source> avec l'adresse blob: ou le src de la video
const __srcBefore = Object.getOwnPropertyDescriptor(E, 'src');
Object.defineProperty(E, 'src', {configurable: true, get: __srcBefore.get, set(v) {
  __srcBefore.set.call(this, v);
  if (String(v).startsWith('blob:wwwiiu-mse/')) __attach(__tag(this.i) === 'source' ? this.parentElement : this, String(v));
}});
__def(E, {
  buffered: __g(function () {
    if (!this.__mse) return __ranges([]);
    let start = -1, end = -1;
    for (const b of this.__mse.sourceBuffers) { const r = __mse('range', b.__id); if (!r) return __ranges([]); start = Math.max(start, r[0]); end = end < 0 ? r[1] : Math.min(end, r[1]); }
    return __ranges(end >= 0 ? [[Math.max(start, 0), end]] : []);
  }),
  seekable: __g(function () { return this.buffered; }),
  networkState: __g(() => 1), error: __g(() => null), seeking: __g(() => false),
  playbackRate: __gs(function () { return 1; }, function () {}), defaultPlaybackRate: __gs(function () { return 1; }, function () {}),
  autoplay: __gs(function () { return this.hasAttribute('autoplay'); }, function (v) { this.toggleAttribute('autoplay', !!v); }),
  controls: __gs(function () { return this.hasAttribute('controls'); }, function (v) { this.toggleAttribute('controls', !!v); }),
  loop: __gs(function () { return this.hasAttribute('loop'); }, function (v) { this.toggleAttribute('loop', !!v); }),
  preload: __gs(function () { return this.getAttribute('preload') || 'auto'; }, function (v) { this.setAttribute('preload', v); }),
  getVideoPlaybackQuality: __m(() => ({totalVideoFrames: 0, droppedVideoFrames: 0})),
  addTextTrack: __m(() => ({mode: 'disabled', addCue() {}, removeCue() {}, cues: []})),
  textTracks: __g(() => Object.assign([], {addEventListener() {}, removeEventListener() {}})),
  nonce: __gs(function () { return this.getAttribute('nonce') || ''; }, function (v) { this.setAttribute('nonce', v); })
});
// AbortSignal : les signaux des AbortController en sont, et la classe offre abort(), timeout(), any()
var AbortSignal = class extends EventTarget {
  constructor() { super(); this.aborted = false; this.reason = undefined; this.onabort = null; }
  throwIfAborted() { if (this.aborted) throw this.reason; }
  static abort(reason) { const s = new AbortSignal(); s.aborted = true; s.reason = reason || new DOMException('aborted', 'AbortError'); return s; }
  static timeout(ms) { const s = new AbortSignal(); __schedule(() => __abortSignal(s, new DOMException('timeout', 'TimeoutError')), ms); return s; }
  static any(list) { const s = new AbortSignal(); for (const o of list) { if (o.aborted) { __abortSignal(s, o.reason); break; } o.addEventListener('abort', () => __abortSignal(s, o.reason)); } return s; }
};
const __abortSignal = (s, reason) => { if (s.aborted) return; s.aborted = true; s.reason = reason; const ev = new Event('abort'); ev.target = s; ev.isTrusted = true; __fire(s, 'abort', ev); };
AbortController = class {
  constructor() { this.signal = new AbortSignal(); }
  abort(reason) { __abortSignal(this.signal, reason || new DOMException('aborted', 'AbortError')); }
};

navigator.mediaCapabilities = {decodingInfo: c => {
  const video = c && c.video, ok = !video || (MediaSource.isTypeSupported(video.contentType) && video.width <= 1280 && video.height <= 720);
  return Promise.resolve({supported: ok, smooth: ok, powerEfficient: ok});
}};

// --- cadres avec scripts : postMessage entre la page et ses cadres (les documents restent separes)
const __windows = {};
const __frameWindow = i => __windows[i] || (__windows[i] = {postMessage: (d, o) => __toFrame(i, d, String(o === undefined ? '/' : typeof o === 'object' ? o.targetOrigin || '/' : o)),
  focus() {}, blur() {}, closed: false, addEventListener() {}, removeEventListener() {}});
function __framed() {
  __def(E, {
    contentWindow: __g(function () { return __tag(this.i) === 'iframe' && this.isConnected ? __frameWindow(this.i) : null; }),
    contentDocument: __g(() => null)
  });
}
function __enframe() {
  __framed();
  const up = {postMessage: (d, o) => __toParent(d, String(o === undefined ? '/' : typeof o === 'object' ? o.targetOrigin || '/' : o)),
    focus() {}, blur() {}, closed: false, length: 1, addEventListener() {}, removeEventListener() {}};
  up.parent = up.top = up.self = up.window = up.frames = up;
  globalThis.parent = up;
  globalThis.top = up;
  globalThis.frameElement = null;
  document.referrer = __referrer;
}
function __incoming(data, origin, node) {
  const ev = new Event('message');
  ev.data = data; ev.origin = origin; ev.source = node ? __frameWindow(node) : window.parent; ev.ports = []; ev.target = window;
  ev.isTrusted = true;
  __fire(window, 'message', ev);
}
const __ran = new Set();
const __runAdded = i => {
  if (__ran.has(i)) return;
  const el = __el(i);
  if (!el || __tag(i) !== 'script' || !el.isConnected) return;
  const type = (__attr(i, 'type') || '').toLowerCase(), src = __attr(i, 'src');
  if (type && !type.includes('javascript') && type !== 'module') return;
  if (!src && !__text(i)) return;
  __ran.add(i);
  __schedule(() => {
    let ok = true;
    const before = document.currentScript;
    document.currentScript = el;
    if (src) {
      let url = '';
      try { url = new URL(src, location.href).href; } catch (e) {}
      ok = !!url && __runScript(url, null);
    } else __runScript(null, __text(i));
    document.currentScript = before;
    const ev = new Event(ok ? 'load' : 'error');
    ev.target = el;
    __fire(el, ev.type, ev);
    if (ok && el.onreadystatechange) { el.readyState = 'complete'; el.onreadystatechange(); }
  }, 0);
};
const __connected = i => {
  if (__tag(i) === 'script') __runAdded(i);
  else for (const c of __find('script', i)) __runAdded(c);
};
{
  const insert = __insert, move = __move, attr = __attr;
  __insert = (c, p, b) => { insert(c, p, b); __connected(c); };
  __move = (c, p) => { move(c, p); if (p) __connected(c); };
  __attr = function (i, n, v) {
    if (arguments.length < 3) return attr(i, n);
    attr(i, n, v);
    if (n === 'src' && __tag(i) === 'script') __runAdded(i);
  };
}
const __isVideo = el => __tag(el.i) === 'video';
const __source = v => {
  if (v.__mse) return 'mse:';
  const own = __attr(v.i, 'src'), child = own ? null : v.querySelector('source');
  const src = own || (child && __attr(child.i, 'src')) || '';
  if (!src || src.startsWith('blob:')) return '';
  try { return new URL(src, location.href).href; } catch (e) { return ''; }
};
E.play = function () { if (__isVideo(this)) __video('play', __source(this)); return Promise.resolve(); };
E.pause = function () { if (__isVideo(this)) __video('pause', ''); };
E.canPlayType = function (type) { return /video\/mp4|mpegurl|dash\+xml|audio\/(mpeg|mp4|ogg|aac)/i.test(String(type)) ? 'maybe' : ''; };
__def(E, {
  paused: __g(function () { const s = __videostate(); return !s[0] || !!s[1]; }),
  currentTime: __gs(function () { return __videostate()[3]; }, function () {}),
  duration: __g(function () { return (this.__mse ? this.__mse.duration : __videostate()[4]) || NaN; }),
  ended: __g(() => false), readyState: __g(function () { return __videostate()[0] ? 4 : 0; }),
  videoWidth: __g(function () { return __isVideo(this) ? __rect(this.i)[2] : 0; }), videoHeight: __g(function () { return __isVideo(this) ? __rect(this.i)[3] : 0; }),
  currentSrc: __g(function () { return __source(this); }),
  volume: __gs(function () { return this.__volume ?? 1; }, function (v) { this.__volume = +v; }),
  muted: __gs(function () { return !!this.__muted; }, function (v) { this.__muted = !!v; })
});
let __fullElement = null;
const __fullEvents = () => {
  for (const name of ['fullscreenchange', 'webkitfullscreenchange']) { const ev = new Event(name, {bubbles: true}); ev.target = __fullElement || document.body; __fire(document, name, ev); if (__fullElement) __fire(__fullElement, name, ev); }
};
E.requestFullscreen = function () {
  const v = __isVideo(this) ? this : this.querySelector('video');
  if (!v) return Promise.reject(new TypeError('fullscreen'));
  __fullElement = this;
  __video('full', __source(v));
  return Promise.resolve();
};
E.webkitRequestFullscreen = E.webkitRequestFullScreen = E.mozRequestFullScreen = E.msRequestFullscreen = E.webkitEnterFullscreen = E.requestFullscreen;
const __exitFull = () => { __video('exit', ''); return Promise.resolve(); };
document.exitFullscreen = document.webkitExitFullscreen = document.webkitCancelFullScreen = document.mozCancelFullScreen = __exitFull;
E.webkitExitFullscreen = E.exitFullscreen = __exitFull;
__def(document, {
  fullscreenElement: __g(() => __videostate()[2] ? __fullElement : null),
  webkitFullscreenElement: __g(() => __videostate()[2] ? __fullElement : null),
  fullscreenEnabled: __g(() => true), webkitFullscreenEnabled: __g(() => true)
});
function __videoEvent(name) {
  if (name === 'fullscreenchange') { __fullEvents(); return; }
  for (const v of __q('video')) { const ev = new Event(name); ev.target = v; __fire(v, name, ev); }
}
// une adresse donnee par le script a la balise <video> (lecteurs HLS) : c'est la video de la page
const __videoSrc = Object.getOwnPropertyDescriptor(E, 'src');
Object.defineProperty(E, 'src', {configurable: true, get: __videoSrc.get, set(v) {
  __videoSrc.set.call(this, v);
  if (__isVideo(this)) __video('source', __source(this));
}});
// --- images : chargees pour etre dessinees dans un canvas
const __load = (target, src) => __schedule(() => {
  const size = __image(new URL(src, location.href).href);
  if (size) {
    target.naturalWidth = size[0]; target.naturalHeight = size[1];
    if (target instanceof Image) { target.width = target.width || size[0]; target.height = target.height || size[1]; }
  }
  target.complete = true;
  const ev = new Event(size ? 'load' : 'error');
  ev.target = target;
  __fire(target, ev.type, ev);
}, 0);
var Image = class {
  constructor(w, h) { this.width = w || 0; this.height = h || 0; this.naturalWidth = 0; this.naturalHeight = 0; this.complete = false; this.__src = ''; }
  get src() { return this.__src; }
  set src(v) {
    this.__src = String(v);
    __schedule(() => { __load(this, this.__src); }, 0);
  }
  addEventListener(t, f) { __listen(this, t, f); }
  removeEventListener(t, f) { __unlisten(this, t, f); }
  decode() { return Promise.resolve(); }
};
// les <img> et ceux de createElement('img') previennent aussi quand l'image est prete
const __srcProperty = Object.getOwnPropertyDescriptor(E, 'src');
Object.defineProperty(E, 'src', {configurable: true, get: __srcProperty.get, set(v) {
  __srcProperty.set.call(this, v);
  if (__tag(this.i) === 'img') { this.complete = false; __schedule(() => { if (this.onload || this.onerror || (this.__l && this.__l.load)) __load(this, this.src); }, 0); }
}});
// --- Blob (surtout pour creer des workers a partir d'un texte)
const __blobs = {};
let __blobId = 0;
var Blob = class {
  constructor(parts = [], o = {}) { // garde les octets tels quels : un fichier binaire n'est pas du texte
    const list = Array.from(parts, p => p instanceof Blob ? p.__bytes : p instanceof ArrayBuffer ? new Uint8Array(p)
      : ArrayBuffer.isView(p) ? new Uint8Array(p.buffer, p.byteOffset, p.byteLength) : new TextEncoder().encode(String(p)));
    const bytes = new Uint8Array(list.reduce((n, p) => n + p.length, 0));
    let at = 0;
    for (const p of list) { bytes.set(p, at); at += p.length; }
    this.__bytes = bytes;
    this.type = o.type || '';
  }
  get __data() { return new TextDecoder().decode(this.__bytes); }
  get size() { return this.__bytes.length; }
  text() { return Promise.resolve(this.__data); }
  arrayBuffer() { return Promise.resolve(this.__bytes.slice().buffer); }
  slice(a, b, type) { return new Blob([this.__bytes.slice(a, b)], {type}); }
};
var File = class extends Blob { constructor(p, name, o) { super(p, o); this.name = name; this.lastModified = Date.now(); } };
URL.createObjectURL = blob => { if (blob instanceof MediaSource) return __sourceUrl(blob); if (!(blob instanceof Blob) || __blobId >= 200) return ''; const u = 'blob:wwwiiu/' + (++__blobId); __blobs[u] = blob; return u; };
URL.revokeObjectURL = u => { delete __blobs[u]; };
// --- WebSocket
const __sockets = {};
var WebSocket = class {
  constructor(url, protocols) {
    const u = new URL(url, location.href);
    if (u.protocol === 'http:') u.protocol = 'ws:'; else if (u.protocol === 'https:') u.protocol = 'wss:';
    this.url = u.href; this.readyState = 0; this.bufferedAmount = 0; this.protocol = ''; this.extensions = ''; this.binaryType = 'blob';
    this.__id = __wsopen(this.url, protocols ? [].concat(protocols).join(', ') : '');
    if (this.__id) __sockets[this.__id] = this;
    else __schedule(() => { this.__event(3, ''); this.__event(2, '', 1006); }, 0);
  }
  send(data) {
    if (this.readyState === 0) throw new Error('InvalidStateError');
    if (this.readyState !== 1) return;
    if (typeof data === 'string') __wssend(this.__id, data, false);
    else if (data instanceof Blob) __wssend(this.__id, data.__bytes, true);
    else __wssend(this.__id, ArrayBuffer.isView(data) ? data : new Uint8Array(data), true);
  }
  close(code = 1000, reason = '') {
    if (this.readyState >= 2) return;
    this.readyState = 2;
    __wsclose(this.__id, code, String(reason));
  }
  addEventListener(t, f) { __listen(this, t, f); }
  removeEventListener(t, f) { __unlisten(this, t, f); }
  __event(type, data, code) { // 0 ouvert, 1 message, 2 ferme, 3 erreur
    let ev;
    if (type === 0) { if (this.readyState !== 0) return; this.readyState = 1; ev = new Event('open'); }
    else if (type === 1) {
      if (this.readyState !== 1) return;
      ev = new Event('message');
      ev.data = typeof data === 'string' ? data : this.binaryType === 'arraybuffer' ? data : new Blob([new Uint8Array(data)]);
      ev.origin = new URL(this.url).href; ev.lastEventId = ''; ev.ports = [];
    } else if (type === 3) ev = new Event('error');
    else { this.readyState = 3; ev = new Event('close'); ev.code = code; ev.reason = data; ev.wasClean = code !== 1006; delete __sockets[this.__id]; }
    ev.target = this; ev.isTrusted = true;
    __fire(this, ev.type, ev);
  }
};
for (const [name, value] of [['CONNECTING', 0], ['OPEN', 1], ['CLOSING', 2], ['CLOSED', 3]]) { WebSocket[name] = value; WebSocket.prototype[name] = value; }
function __wsevent(id, type, data, code) { const s = __sockets[id]; if (s) s.__event(type, data, code); }
// --- Web Workers
const __workers = {};
var Worker = class {
  constructor(url, options) {
    const s = String(url);
    const blob = s.startsWith('blob:') ? __blobs[s] : null;
    const address = blob ? location.href : new URL(s, location.href).href;
    this.__id = __wkstart(address, blob ? blob.__data : null, !!(options && options.type === 'module'));
    if (this.__id) __workers[this.__id] = this;
    else __schedule(() => this.__event(1, 'Worker'), 0);
  }
  postMessage(data) { if (this.__id) __wkpost(this.__id, data); }
  terminate() { if (this.__id) __wkstop(this.__id); delete __workers[this.__id]; this.__id = 0; }
  addEventListener(t, f) { __listen(this, t, f); }
  removeEventListener(t, f) { __unlisten(this, t, f); }
  __event(type, data) { // 0 message, 1 erreur
    const ev = new Event(type ? 'error' : 'message');
    if (type) ev.message = data; else { ev.data = data; ev.ports = []; }
    ev.target = this; ev.isTrusted = true;
    __fire(this, ev.type, ev);
  }
};
function __wkevent(id, type, data) { const w = __workers[id]; if (w) w.__event(type, data); }
// --- MutationObserver : les fonctions natives qui changent la page previennent les observateurs
const __observers = [];
let __waking = false;
const __wake = () => {
  if (__waking) return;
  __waking = true;
  Promise.resolve().then(() => {
    __waking = false;
    for (const o of __observers.slice()) {
      const records = o.__queue.splice(0);
      if (records.length) try { o.__cb.call(o, records, o); } catch (e) { __report(e); }
    }
  });
};
const __record = (id, type, more) => {
  const target = __el(id);
  if (!target) return;
  for (const o of __observers) for (const [node, opt] of o.__targets) {
    let inside = node === target;
    if (!inside && opt.subtree) for (let e = target.parentElement; e && !inside; e = e.parentElement) inside = e === node;
    if (!inside) continue;
    if (type === 'attributes' && !(opt.attributes ?? (opt.attributeFilter || opt.attributeOldValue))) continue;
    if (type === 'attributes' && opt.attributeFilter && !opt.attributeFilter.includes(more.attributeName)) continue;
    if (type === 'childList' && !opt.childList) continue;
    const r = {type, target, attributeName: null, oldValue: null, addedNodes: [], removedNodes: [], previousSibling: null, nextSibling: null, ...more};
    if (type === 'attributes' && !opt.attributeOldValue) r.oldValue = null;
    o.__queue.push(r);
    __wake();
    break;
  }
};
var MutationObserver = class {
  constructor(cb) { this.__cb = cb; this.__targets = []; this.__queue = []; }
  observe(target, options) {
    const node = target === document ? document.documentElement : target;
    if (!node) return;
    this.__targets = this.__targets.filter(x => x[0] !== node);
    this.__targets.push([node, options || {}]);
    if (!__observers.includes(this)) __observers.push(this);
  }
  disconnect() { this.__targets = []; this.__queue = []; const i = __observers.indexOf(this); if (i >= 0) __observers.splice(i, 1); }
  takeRecords() { return this.__queue.splice(0); }
};
{
  const attr = __attr, html = __html, insert = __insert, move = __move, remattr = __remattr;
  __attr = function (i, n, v) {
    if (arguments.length < 3) return attr(i, n);
    if (!__observers.length) return attr(i, n, v);
    const old = attr(i, n);
    attr(i, n, v);
    if (old !== v) __record(i, 'attributes', {attributeName: n, oldValue: old});
  };
  __remattr = (i, n) => {
    const old = __observers.length ? attr(i, n) : null;
    remattr(i, n);
    if (old !== null) __record(i, 'attributes', {attributeName: n, oldValue: old});
  };
  __html = (i, h, replace) => {
    if (!__observers.length) return html(i, h, replace);
    const before = __nodes(i);
    html(i, h, replace);
    const after = __nodes(i);
    __record(i, 'childList', {addedNodes: after.filter(x => !before.includes(x)).map(__el), removedNodes: before.filter(x => !after.includes(x)).map(__el)});
  };
  __insert = (c, p, b) => {
    const old = __observers.length ? __parent(c) : 0;
    insert(c, p, b);
    if (!__observers.length) return;
    if (old) __record(old, 'childList', {removedNodes: [__el(c)]});
    __record(p, 'childList', {addedNodes: [__el(c)]});
  };
  __move = (c, p) => {
    const old = __observers.length ? __parent(c) : 0;
    move(c, p);
    if (!__observers.length) return;
    if (old) __record(old, 'childList', {removedNodes: [__el(c)]});
    if (p) __record(p, 'childList', {addedNodes: [__el(c)]});
  };
}
)JS";
