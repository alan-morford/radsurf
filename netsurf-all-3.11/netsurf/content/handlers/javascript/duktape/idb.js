/* IndexedDB for NetSurf (QuickJS build).  Loaded on first use of
 * window.indexedDB via __nsmodule('idb'); evaluates to a factory taking
 * (win, env) where env carries helpers from modern.js.
 *
 * Databases are kept in memory per page and written through to the
 * per-site store (__nsstore_*) when a read-write transaction commits.
 * Values are stored in an encoded, JSON-safe form, which also gives the
 * structured-clone copy semantics IndexedDB requires.
 */
(function (win, env) {
  'use strict';
  var Blob = win.Blob, File = win.File;

  function domError(name, msg) { if (typeof win.DOMException === 'function') return new win.DOMException(msg || name, name); var e = new Error(msg || name); e.name = name; return e; }

  /* ---------------- value encoding (structured clone) ---------------- */
  var TAG = '\u0001t';
  var TYPED = ['Int8Array', 'Uint8Array', 'Uint8ClampedArray', 'Int16Array', 'Uint16Array',
    'Int32Array', 'Uint32Array', 'Float32Array', 'Float64Array'];
  function b64e(u8) { var s = '', i, CH = 8192; for (i = 0; i < u8.length; i += CH) s += String.fromCharCode.apply(null, u8.subarray(i, i + CH)); return win.btoa(s); }
  function b64d(s) { var t = win.atob(s), u = new Uint8Array(t.length); for (var i = 0; i < t.length; i++) u[i] = t.charCodeAt(i); return u; }
  function enc(v, seen) {
    if (v === null || typeof v === 'boolean' || typeof v === 'string') return v;
    if (typeof v === 'number') return isFinite(v) && !(v === 0 && 1 / v < 0) ? v : { '\u0001t': 'n', v: String(v === 0 ? '-0' : v) };
    if (v === undefined) { var u = {}; u[TAG] = 'u'; return u; }
    if (typeof v === 'bigint') return { '\u0001t': 'bi', v: v.toString() };
    if (typeof v === 'function' || typeof v === 'symbol') throw domError('DataCloneError', 'The object could not be cloned.');
    seen = seen || [];
    if (seen.indexOf(v) >= 0) throw domError('DataCloneError', 'Cyclic structures are not supported.');
    var o = {};
    if (v instanceof Date) { o[TAG] = 'd'; o.v = v.getTime(); return o; }
    if (v instanceof RegExp) { o[TAG] = 're'; o.s = v.source; o.f = v.flags; return o; }
    if (v instanceof ArrayBuffer) { o[TAG] = 'ab'; o.v = b64e(new Uint8Array(v)); return o; }
    if (ArrayBuffer.isView(v)) {
      var tn = Object.prototype.toString.call(v).slice(8, -1);
      o[TAG] = tn === 'DataView' ? 'dv' : 'ta'; o.c = tn;
      o.v = b64e(new Uint8Array(v.buffer, v.byteOffset, v.byteLength)); return o;
    }
    if (Blob && v instanceof Blob) {
      o[TAG] = File && v instanceof File ? 'file' : 'blob'; o.v = b64e(v._b); o.type = v.type;
      if (o[TAG] === 'file') { o.name = v.name; o.lm = v.lastModified; }
      return o;
    }
    if (v instanceof Error) { o[TAG] = 'err'; o.n = v.name; o.m = v.message; return o; }
    seen.push(v);
    try {
      if (v instanceof Map) { o[TAG] = 'map'; o.v = []; v.forEach(function (val, k) { o.v.push([enc(k, seen), enc(val, seen)]); }); return o; }
      if (v instanceof Set) { o[TAG] = 'set'; o.v = []; v.forEach(function (val) { o.v.push(enc(val, seen)); }); return o; }
      if (Array.isArray(v)) {
        var a = new Array(v.length), i;
        for (i = 0; i < v.length; i++) a[i] = i in v ? enc(v[i], seen) : (function () { var h = {}; h[TAG] = 'hole'; return h; })();
        return a;
      }
      if (v.nodeType !== undefined && typeof v.cloneNode === 'function') throw domError('DataCloneError', 'DOM nodes could not be cloned.');
      var r = {}, ks = Object.keys(v);
      for (i = 0; i < ks.length; i++) r[ks[i]] = enc(v[ks[i]], seen);
      if (r[TAG] !== undefined) { o[TAG] = 'obj'; o.v = r; return o; }
      return r;
    } finally { seen.pop(); }
  }
  function dec(v) {
    if (v === null || typeof v !== 'object') return v;
    if (Array.isArray(v)) {
      var a = new Array(v.length);
      for (var i = 0; i < v.length; i++) { if (!(v[i] && v[i][TAG] === 'hole')) a[i] = dec(v[i]); }
      return a;
    }
    var t = v[TAG], k, r;
    if (t === undefined) { r = {}; for (k in v) r[k] = dec(v[k]); return r; }
    switch (t) {
      case 'u': return undefined;
      case 'n': return v.v === '-0' ? -0 : Number(v.v);
      case 'bi': return BigInt(v.v);
      case 'd': return new Date(v.v);
      case 're': return new RegExp(v.s, v.f);
      case 'ab': return b64d(v.v).buffer;
      case 'ta': { var b = b64d(v.v), C = win[v.c] || Uint8Array; return new C(b.buffer, 0, b.byteLength / (C.BYTES_PER_ELEMENT || 1)); }
      case 'dv': return new DataView(b64d(v.v).buffer);
      case 'blob': return new Blob([b64d(v.v)], { type: v.type });
      case 'file': return new File([b64d(v.v)], v.name, { type: v.type, lastModified: v.lm });
      case 'err': { var e = new Error(v.m); e.name = v.n; return e; }
      case 'map': r = new Map(); v.v.forEach(function (p) { r.set(dec(p[0]), dec(p[1])); }); return r;
      case 'set': r = new Set(); v.v.forEach(function (p) { r.add(dec(p)); }); return r;
      case 'obj': r = {}; for (k in v.v) r[k] = dec(v.v[k]); return r;
    }
    return v;
  }

  /* ---------------- keys ---------------- */
  /* type rank: number 1, date 2, string 3, binary 4, array 5 */
  function keyType(k) {
    if (typeof k === 'number') return isNaN(k) ? 0 : 1;
    if (k instanceof Date) return isNaN(k.getTime()) ? 0 : 2;
    if (typeof k === 'string') return 3;
    if (k instanceof ArrayBuffer || ArrayBuffer.isView(k)) return 4;
    if (Array.isArray(k)) return 5;
    return 0;
  }
  /* validate and copy a key; returns undefined when invalid */
  function toKey(k, seen) {
    var t = keyType(k);
    if (t === 1 || t === 3) return k;
    if (t === 2) return new Date(k.getTime());
    if (t === 4) return k instanceof ArrayBuffer ? k.slice(0) : k.buffer.slice(k.byteOffset, k.byteOffset + k.byteLength);
    if (t === 5) {
      seen = seen || [];
      if (seen.indexOf(k) >= 0) return undefined;
      seen.push(k);
      var r = [];
      for (var i = 0; i < k.length; i++) { var x = toKey(k[i], seen); if (x === undefined) return undefined; r.push(x); }
      seen.pop();
      return r;
    }
    return undefined;
  }
  function needKey(k) {
    var r = toKey(k);
    if (r === undefined) throw domError('DataError', 'The parameter is not a valid key.');
    return r;
  }
  function cmp(a, b) {
    var ta = keyType(a), tb = keyType(b);
    if (ta !== tb) return ta < tb ? -1 : 1;
    switch (ta) {
      case 1: return a < b ? -1 : a > b ? 1 : 0;
      case 2: return cmp(a.getTime(), b.getTime());
      case 3: return a < b ? -1 : a > b ? 1 : 0;
      case 4: {
        var x = new Uint8Array(a instanceof ArrayBuffer ? a : a.buffer), y = new Uint8Array(b instanceof ArrayBuffer ? b : b.buffer);
        for (var i = 0; i < x.length && i < y.length; i++) if (x[i] !== y[i]) return x[i] < y[i] ? -1 : 1;
        return x.length === y.length ? 0 : x.length < y.length ? -1 : 1;
      }
      case 5: {
        for (var j = 0; j < a.length && j < b.length; j++) { var c = cmp(a[j], b[j]); if (c) return c; }
        return a.length === b.length ? 0 : a.length < b.length ? -1 : 1;
      }
    }
    return 0;
  }
  function encKey(k) { return enc(k); }
  function decKey(k) { return dec(k); }

  /* key paths */
  function validKeyPath(p) {
    if (typeof p === 'string') return p === '' || p.split('.').every(function (s) { return /^[A-Za-z_$][\w$]*$/.test(s); });
    return Array.isArray(p) && p.length > 0 && p.every(function (s) { return typeof s === 'string' && validKeyPath(s); });
  }
  function evalPath(v, p) {
    if (Array.isArray(p)) {
      var r = [];
      for (var i = 0; i < p.length; i++) { var x = evalPath(v, p[i]); if (x === undefined) return undefined; r.push(x); }
      return r;
    }
    if (p === '') return v;
    var parts = p.split('.');
    for (var j = 0; j < parts.length; j++) {
      if (v === null || v === undefined) return undefined;
      if (typeof v === 'string' && parts[j] === 'length') { v = v.length; continue; }
      if (Blob && v instanceof Blob && (parts[j] === 'size' || parts[j] === 'type')) { v = v[parts[j]]; continue; }
      if (typeof v !== 'object' || !Object.prototype.hasOwnProperty.call(v, parts[j])) {
        if (Array.isArray(v) && parts[j] === 'length') { v = v.length; continue; }
        return undefined;
      }
      v = v[parts[j]];
    }
    return v;
  }
  function injectKey(v, p, key) {
    var parts = p.split('.'), o = v;
    for (var i = 0; i < parts.length - 1; i++) {
      if (o[parts[i]] === undefined) o[parts[i]] = {};
      o = o[parts[i]];
      if (o === null || typeof o !== 'object') throw domError('DataError', 'Cannot inject the key into the value.');
    }
    o[parts[parts.length - 1]] = key;
  }

  /* ---------------- IDBKeyRange ---------------- */
  function IDBKeyRange(lower, upper, lo, uo) { this.lower = lower; this.upper = upper; this.lowerOpen = !!lo; this.upperOpen = !!uo; }
  IDBKeyRange.only = function (v) { v = needKey(v); return new IDBKeyRange(v, v, false, false); };
  IDBKeyRange.lowerBound = function (v, o) { return new IDBKeyRange(needKey(v), undefined, o, true); };
  IDBKeyRange.upperBound = function (v, o) { return new IDBKeyRange(undefined, needKey(v), true, o); };
  IDBKeyRange.bound = function (l, u, lo, uo) {
    l = needKey(l); u = needKey(u);
    var c = cmp(l, u);
    if (c > 0 || (c === 0 && (lo || uo))) throw domError('DataError', 'The lower key is greater than the upper key.');
    return new IDBKeyRange(l, u, lo, uo);
  };
  IDBKeyRange.prototype.includes = function (k) {
    k = needKey(k);
    if (this.lower !== undefined) { var c = cmp(k, this.lower); if (c < 0 || (c === 0 && this.lowerOpen)) return false; }
    if (this.upper !== undefined) { var d = cmp(k, this.upper); if (d > 0 || (d === 0 && this.upperOpen)) return false; }
    return true;
  };
  function toRange(q, nullOk) {
    if (q instanceof IDBKeyRange) return q;
    if (q === undefined || q === null) { if (nullOk) return null; throw domError('DataError', 'No key or key range specified.'); }
    return IDBKeyRange.only(q);
  }
  function inRange(r, k) { return !r || r.includes(k); }

  /* ---------------- events ---------------- */
  function Target() {}
  Target.prototype = {
    addEventListener: function (t, f) { if (!f) return; var l = this._ls || (this._ls = {}); (l[t] = l[t] || []).push(f); },
    removeEventListener: function (t, f) { var l = this._ls && this._ls[t]; if (l) { var i = l.indexOf(f); if (i >= 0) l.splice(i, 1); } },
    dispatchEvent: function (e) { return fireOn([this], e); }
  };
  function mkEvent(type, opts) {
    var e;
    try { e = new win.Event(type, opts); } catch (x) { e = { type: type, bubbles: !!(opts && opts.bubbles), cancelable: !!(opts && opts.cancelable) }; }
    var prevented = false, stopped = false;
    var pd = e.preventDefault;
    Object.defineProperty(e, 'preventDefault', { configurable: true, value: function () { prevented = true; if (pd) try { pd.call(e); } catch (x) {} } });
    Object.defineProperty(e, 'stopPropagation', { configurable: true, value: function () { stopped = true; } });
    Object.defineProperty(e, 'stopImmediatePropagation', { configurable: true, value: function () { stopped = true; } });
    Object.defineProperty(e, '_prevented', { get: function () { return prevented; } });
    Object.defineProperty(e, '_stopped', { get: function () { return stopped; } });
    Object.defineProperty(e, 'defaultPrevented', { configurable: true, get: function () { return prevented; } });
    return e;
  }
  /* path[0] is the target; others get the event when it bubbles */
  function fireOn(path, e) {
    var target = path[0];
    try { Object.defineProperty(e, 'target', { configurable: true, value: target }); } catch (x) {}
    for (var i = 0; i < path.length; i++) {
      if (i > 0 && !e.bubbles) break;
      var node = path[i];
      try { Object.defineProperty(e, 'currentTarget', { configurable: true, value: node }); } catch (x) {}
      var fns = (node._ls && node._ls[e.type] ? node._ls[e.type].slice() : []);
      var h = node['on' + e.type];
      if (typeof h === 'function') fns.unshift(h);
      for (var j = 0; j < fns.length; j++) {
        try { typeof fns[j] === 'function' ? fns[j].call(node, e) : fns[j].handleEvent(e); }
        catch (x) { if (win.console) console.error('IndexedDB handler: ' + (x && x.stack || x)); e._threw = true; }
      }
      if (e._stopped) break;
    }
    return !e._prevented;
  }

  /* ---------------- storage of databases ---------------- */
  var origin = env.origin;
  var live = {}; /* name -> shared db data within this page */
  function storeKey(name) { return origin ? origin + '|idb|' + name : null; }
  function namesKey() { return origin ? origin + '|idb-names' : null; }
  function loadNames() {
    var k = namesKey(); if (!k || typeof win.__nsstore_read !== 'function') return [];
    try { return JSON.parse(win.__nsstore_read(k) || '[]'); } catch (e) { return []; }
  }
  function saveNames(list) { var k = namesKey(); if (k && typeof win.__nsstore_write === 'function') win.__nsstore_write(k, list.length ? JSON.stringify(list) : null); }
  /* data: { name, version, stores: { sname: { keyPath, autoIncrement, gen, recs: [{k, v}], idx: { iname: {keyPath, unique, multiEntry} } } } } */
  function loadDB(name) {
    if (live[name]) return live[name];
    var d = null, k = storeKey(name);
    if (k && typeof win.__nsstore_read === 'function') {
      try {
        var raw = win.__nsstore_read(k);
        if (raw) {
          d = JSON.parse(raw);
          for (var s in d.stores) d.stores[s].recs = d.stores[s].recs.map(function (r) { return { k: decKey(r.k), v: r.v }; });
        }
      } catch (e) { d = null; }
    }
    if (!d) d = { name: name, version: 0, stores: {}, fresh: true };
    d.conns = [];
    d.queue = []; d.running = null;
    live[name] = d;
    return d;
  }
  function persist(d) {
    var k = storeKey(d.name);
    if (!k || typeof win.__nsstore_write !== 'function') return;
    var o = { name: d.name, version: d.version, stores: {} };
    for (var s in d.stores) {
      var st = d.stores[s];
      o.stores[s] = { keyPath: st.keyPath, autoIncrement: st.autoIncrement, gen: st.gen, idx: st.idx,
        recs: st.recs.map(function (r) { return { k: encKey(r.k), v: r.v }; }) };
    }
    if (!win.__nsstore_write(k, JSON.stringify(o)) && win.console) console.warn('IndexedDB: could not save ' + d.name);
    var names = loadNames();
    if (names.indexOf(d.name) < 0) { names.push(d.name); saveNames(names); }
  }
  /* binary search for key in sorted records */
  function find(recs, k) {
    var lo = 0, hi = recs.length;
    while (lo < hi) { var m = lo + hi >> 1, c = cmp(recs[m].k, k); if (c < 0) lo = m + 1; else if (c > 0) hi = m; else return { i: m, hit: true }; }
    return { i: lo, hit: false };
  }
  function snapshot(d, names) {
    var s = {};
    names.forEach(function (n) { var st = d.stores[n]; if (st) s[n] = { recs: st.recs.slice(), gen: st.gen }; });
    return s;
  }
  function deepMeta(d) {
    var m = { version: d.version, stores: {} };
    for (var n in d.stores) {
      var st = d.stores[n], idx = {};
      for (var i in st.idx) idx[i] = st.idx[i];
      m.stores[n] = { keyPath: st.keyPath, autoIncrement: st.autoIncrement, gen: st.gen, idx: idx, recs: st.recs.slice() };
    }
    return m;
  }

  /* ---------------- DOMStringList ---------------- */
  function strList(arr) {
    var a = arr.slice().sort();
    a.item = function (i) { return this[i] === undefined ? null : this[i]; };
    a.contains = function (s) { return this.indexOf(String(s)) >= 0; };
    return a;
  }

  /* ---------------- requests ---------------- */
  function IDBRequest() { this._ready = false; this._result = undefined; this._error = null; this.source = null; this.transaction = null; this.onsuccess = null; this.onerror = null; }
  IDBRequest.prototype = Object.create(Target.prototype);
  IDBRequest.prototype.constructor = IDBRequest;
  Object.defineProperties(IDBRequest.prototype, {
    result: { get: function () { if (!this._ready) throw domError('InvalidStateError', 'The request has not finished.'); return this._result; }, configurable: true },
    error: { get: function () { if (!this._ready) throw domError('InvalidStateError', 'The request has not finished.'); return this._error; }, configurable: true },
    readyState: { get: function () { return this._ready ? 'done' : 'pending'; }, configurable: true }
  });
  function IDBOpenDBRequest() { IDBRequest.call(this); this.onupgradeneeded = null; this.onblocked = null; }
  IDBOpenDBRequest.prototype = Object.create(IDBRequest.prototype);
  IDBOpenDBRequest.prototype.constructor = IDBOpenDBRequest;
  function IDBVersionChangeEvent(type, init) {
    var e = mkEvent(type, init);
    e.oldVersion = init && init.oldVersion || 0;
    e.newVersion = init && init.newVersion !== undefined ? init.newVersion : null;
    return e;
  }

  /* ---------------- transactions ---------------- */
  function IDBTransaction(db, names, mode) {
    this.db = db; this.mode = mode; this._names = names;
    this._ops = []; this._active = false; this._done = false; this._started = false; this._pending = 0;
    this.error = null; this.oncomplete = null; this.onerror = null; this.onabort = null;
    this.durability = 'default';
    this._snap = mode === 'versionchange' ? deepMeta(db._d) : mode === 'readwrite' ? snapshot(db._d, names) : null;
    this._stores = {};
  }
  IDBTransaction.prototype = Object.create(Target.prototype);
  IDBTransaction.prototype.constructor = IDBTransaction;
  Object.defineProperty(IDBTransaction.prototype, 'objectStoreNames', { get: function () { return strList(this.mode === 'versionchange' ? Object.keys(this.db._d.stores) : this._names); } , configurable: true });
  IDBTransaction.prototype.objectStore = function (name) {
    if (this._done) throw domError('InvalidStateError', 'The transaction has finished.');
    name = String(name);
    if ((this.mode !== 'versionchange' && this._names.indexOf(name) < 0) || !this.db._d.stores[name])
      throw domError('NotFoundError', "Failed to execute 'objectStore' on 'IDBTransaction': The specified object store was not found.");
    return this._stores[name] || (this._stores[name] = new IDBObjectStore(this, name));
  };
  IDBTransaction.prototype.abort = function () {
    if (this._done) throw domError('InvalidStateError', 'The transaction has finished.');
    this._abort(null);
  };
  IDBTransaction.prototype.commit = function () {
    if (this._done) throw domError('InvalidStateError', 'The transaction has finished.');
    this._active = false;
    this._maybeFinish();
  };
  IDBTransaction.prototype._check = function (write) {
    if (this._done || !this._active) throw domError('TransactionInactiveError', 'The transaction is not active.');
    if (write && this.mode === 'readonly') throw domError('ReadOnlyError', 'The transaction is read-only.');
  };
  /* queue a request: fn() returns the result or throws */
  IDBTransaction.prototype._req = function (source, fn, req) {
    var r = req || new IDBRequest();
    r.source = source; r.transaction = this; r._ready = false;
    this._ops.push({ r: r, fn: fn });
    this._pending++;
    this._kick();
    return r;
  };
  IDBTransaction.prototype._kick = function () {
    var tx = this;
    if (tx._sched || !tx._started) return;
    tx._sched = true;
    setTimeout(function () { tx._sched = false; tx._run(); }, 0);
  };
  IDBTransaction.prototype._run = function () {
    if (this._done) return;
    var op = this._ops.shift();
    if (!op) { this._maybeFinish(); return; }
    var r = op.r, res, err = null;
    try { res = op.fn(); } catch (e) { err = e; }
    this._pending--;
    r._ready = true;
    this._active = true;
    if (err) {
      r._result = undefined; r._error = err;
      var ev = mkEvent('error', { bubbles: true, cancelable: true });
      var ok = fireOn([r, this, this.db], ev);
      if (this._done) { this._active = false; return; }
      if (ok || ev._threw) { this._abort(err); return; }
    } else {
      r._result = res; r._error = null;
      var sv = mkEvent('success');
      fireOn([r], sv);
      if (this._done) { this._active = false; return; }
      if (sv._threw) { this._abort(domError('AbortError', 'An exception was thrown in an event handler.')); return; }
    }
    /* it stays active for the promise jobs the event started ("await
     * store.get(a); store.put(b)"): they are done when a timer runs */
    var tx = this;
    setTimeout(function () { tx._active = false; tx._maybeFinish(); }, 0);
  };
  IDBTransaction.prototype._maybeFinish = function () {
    if (this._done || this._active || this._ops.length || this._pending) { if (this._ops.length) this._kick(); return; }
    this._done = true;
    var d = this.db._d;
    if (this.mode !== 'readonly') persist(d);
    if (this.mode === 'versionchange') this.db._upgrading = null;
    fireOn([this], mkEvent('complete'));
    if (this._after) this._after(true);
    nextTx(d);
  };
  IDBTransaction.prototype._abort = function (err) {
    if (this._done) return;
    this._done = true; this._active = false;
    this.error = err;
    var d = this.db._d, s;
    if (this.mode === 'versionchange' && this._snap) {
      d.version = this._snap.version;
      d.stores = this._snap.stores;
      this.db.version = d.version;
    } else if (this._snap) {
      for (s in this._snap) if (d.stores[s]) { d.stores[s].recs = this._snap[s].recs; d.stores[s].gen = this._snap[s].gen; }
    }
    var ops = this._ops; this._ops = []; this._pending = 0;
    ops.forEach(function (op) {
      op.r._ready = true; op.r._result = undefined; op.r._error = domError('AbortError', 'The transaction was aborted.');
      fireOn([op.r, op.r.transaction, op.r.transaction.db], mkEvent('error', { bubbles: true, cancelable: true }));
    });
    var tx = this;
    setTimeout(function () {
      fireOn([tx, tx.db], mkEvent('abort', { bubbles: true }));
      if (tx._after) tx._after(false);
      nextTx(d);
    }, 0);
  };
  function startTx(d, tx) {
    d.queue.push(tx);
    if (!d.running) nextTx(d);
  }
  function nextTx(d) {
    if (d.running && !d.running._done) return;
    d.running = d.queue.shift() || null;
    if (!d.running) return;
    var tx = d.running;
    tx._started = true;
    if (tx._ops.length) tx._kick();
    else setTimeout(function () { tx._maybeFinish(); }, 0);
  }

  /* ---------------- object stores ---------------- */
  function IDBObjectStore(tx, name) { this.transaction = tx; this._name = name; this._idx = {}; }
  IDBObjectStore.prototype = {
    constructor: IDBObjectStore,
    get _s() {
      var s = this.transaction.db._d.stores[this._name];
      if (!s) throw domError('InvalidStateError', 'The object store has been deleted.');
      return s;
    },
    get name() { return this._name; },
    set name(n) {
      var tx = this.transaction; n = String(n);
      if (tx.mode !== 'versionchange') throw domError('InvalidStateError', 'Not in a versionchange transaction.');
      tx._check(false);
      if (n === this._name) return;
      var stores = tx.db._d.stores;
      if (stores[n]) throw domError('ConstraintError', 'An object store with that name already exists.');
      stores[n] = stores[this._name]; delete stores[this._name];
      tx._stores[n] = this; delete tx._stores[this._name]; this._name = n;
    },
    get keyPath() { var k = this._s.keyPath; return Array.isArray(k) ? k.slice() : k; },
    get autoIncrement() { return !!this._s.autoIncrement; },
    get indexNames() { return strList(Object.keys(this._s.idx)); },
    _put: function (value, key, add) {
      var tx = this.transaction; tx._check(true);
      var s = this._s, kp = s.keyPath, v = enc(value), copy = null, k;
      if (kp !== null && kp !== undefined) {
        if (key !== undefined) throw domError('DataError', 'The object store uses in-line keys and the key parameter was provided.');
        copy = dec(v);
        k = evalPath(copy, kp);
        if (k === undefined) {
          if (!s.autoIncrement) throw domError('DataError', 'Evaluating the object store\'s key path did not yield a value.');
          if (typeof kp !== 'string' || (copy === null || typeof copy !== 'object')) throw domError('DataError', 'The key cannot be injected into the value.');
        } else k = needKey(k);
      } else if (key !== undefined) k = needKey(key);
      else if (!s.autoIncrement) throw domError('DataError', 'The object store uses out-of-line keys and has no key generator and the key parameter was not provided.');
      var self = this;
      return tx._req(this, function () {
        var kk = k, vv = v;
        if (kk === undefined) {
          if (s.gen >= 9007199254740992) throw domError('ConstraintError', 'The key generator has reached its maximum value.');
          kk = ++s.gen;
          if (kp !== null && kp !== undefined) { var c = dec(v); injectKey(c, kp, kk); vv = enc(c); }
        } else if (s.autoIncrement && typeof kk === 'number' && kk > s.gen) s.gen = Math.floor(Math.min(kk, 9007199254740992));
        var f = find(s.recs, kk);
        if (f.hit && add) throw domError('ConstraintError', 'Key already exists in the object store.');
        /* unique index checks */
        var obj = dec(vv);
        for (var iname in s.idx) {
          var ix = s.idx[iname];
          if (!ix.unique) continue;
          var ks = indexKeys(obj, ix);
          for (var j = 0; j < ks.length; j++) {
            for (var q = 0; q < s.recs.length; q++) {
              if (f.hit && q === f.i) continue;
              var other = indexKeys(dec(s.recs[q].v), ix);
              for (var w = 0; w < other.length; w++) if (cmp(other[w], ks[j]) === 0) throw domError('ConstraintError', "Unable to add key to index '" + iname + "': at least one key does not satisfy the uniqueness requirements.");
            }
          }
        }
        if (f.hit) s.recs[f.i] = { k: kk, v: vv }; else s.recs.splice(f.i, 0, { k: kk, v: vv });
        return decKey(encKey(kk));
      });
    },
    put: function (v, k) { return this._put(v, k, false); },
    add: function (v, k) { return this._put(v, k, true); },
    get: function (q) {
      this.transaction._check(false); var r = toRange(q), s = this._s;
      return this.transaction._req(this, function () {
        for (var i = 0; i < s.recs.length; i++) if (inRange(r, s.recs[i].k)) return dec(s.recs[i].v);
        return undefined;
      });
    },
    getKey: function (q) {
      this.transaction._check(false); var r = toRange(q), s = this._s;
      return this.transaction._req(this, function () {
        for (var i = 0; i < s.recs.length; i++) if (inRange(r, s.recs[i].k)) return decKey(encKey(s.recs[i].k));
        return undefined;
      });
    },
    getAll: function (q, n) { return this._getAll(q, n, false); },
    getAllKeys: function (q, n) { return this._getAll(q, n, true); },
    _getAll: function (q, n, keys) {
      this.transaction._check(false); var r = toRange(q, true), s = this._s;
      n = n === undefined || n === 0 ? Infinity : n >>> 0;
      return this.transaction._req(this, function () {
        var out = [];
        for (var i = 0; i < s.recs.length && out.length < n; i++) if (inRange(r, s.recs[i].k)) out.push(keys ? decKey(encKey(s.recs[i].k)) : dec(s.recs[i].v));
        return out;
      });
    },
    count: function (q) {
      this.transaction._check(false); var r = toRange(q, true), s = this._s;
      return this.transaction._req(this, function () { var c = 0; s.recs.forEach(function (x) { if (inRange(r, x.k)) c++; }); return c; });
    },
    delete: function (q) {
      this.transaction._check(true); var r = toRange(q), s = this._s;
      return this.transaction._req(this, function () { s.recs = s.recs.filter(function (x) { return !inRange(r, x.k); }); return undefined; });
    },
    clear: function () {
      this.transaction._check(true); var s = this._s;
      return this.transaction._req(this, function () { s.recs = []; return undefined; });
    },
    openCursor: function (q, dir) { return openCursor(this, null, q, dir, false); },
    openKeyCursor: function (q, dir) { return openCursor(this, null, q, dir, true); },
    index: function (name) {
      if (this.transaction._done) throw domError('InvalidStateError', 'The transaction has finished.');
      name = String(name);
      if (!this._s.idx[name]) throw domError('NotFoundError', "Failed to execute 'index' on 'IDBObjectStore': The specified index was not found.");
      return this._idx[name] || (this._idx[name] = new IDBIndex(this, name));
    },
    createIndex: function (name, keyPath, opts) {
      var tx = this.transaction; name = String(name);
      if (tx.mode !== 'versionchange') throw domError('InvalidStateError', 'Not in a versionchange transaction.');
      tx._check(false);
      var s = this._s;
      if (s.idx[name]) throw domError('ConstraintError', 'An index with the specified name already exists.');
      if (!validKeyPath(keyPath)) throw domError('SyntaxError', 'The keyPath argument contains an invalid key path.');
      if (Array.isArray(keyPath) && opts && opts.multiEntry) throw domError('InvalidAccessError', 'The keyPath argument was an array and the multiEntry option is true.');
      var ix = { keyPath: Array.isArray(keyPath) ? keyPath.slice() : String(keyPath), unique: !!(opts && opts.unique), multiEntry: !!(opts && opts.multiEntry) };
      if (ix.unique) {
        var seen = [];
        s.recs.forEach(function (r) {
          indexKeys(dec(r.v), ix).forEach(function (k) {
            if (seen.some(function (x) { return cmp(x, k) === 0; })) tx._abort(domError('ConstraintError', 'Index uniqueness violated by existing data.'));
            seen.push(k);
          });
        });
      }
      s.idx[name] = ix;
      return this.index(name);
    },
    deleteIndex: function (name) {
      var tx = this.transaction; name = String(name);
      if (tx.mode !== 'versionchange') throw domError('InvalidStateError', 'Not in a versionchange transaction.');
      tx._check(false);
      if (!this._s.idx[name]) throw domError('NotFoundError', 'The specified index was not found.');
      delete this._s.idx[name]; delete this._idx[name];
    }
  };
  function indexKeys(obj, ix) {
    var k = evalPath(obj, ix.keyPath);
    if (k === undefined) return [];
    if (ix.multiEntry && Array.isArray(k)) {
      var out = [];
      k.forEach(function (x) { var y = toKey(x); if (y !== undefined && !out.some(function (z) { return cmp(z, y) === 0; })) out.push(y); });
      return out;
    }
    k = toKey(k);
    return k === undefined ? [] : [k];
  }
  /* index entries sorted by (index key, primary key) */
  function indexEntries(s, ix) {
    var out = [];
    s.recs.forEach(function (r) { var obj = dec(r.v); indexKeys(obj, ix).forEach(function (k) { out.push({ k: k, pk: r.k, v: r.v }); }); });
    out.sort(function (a, b) { return cmp(a.k, b.k) || cmp(a.pk, b.pk); });
    return out;
  }

  /* ---------------- indexes ---------------- */
  function IDBIndex(store, name) { this.objectStore = store; this._name = name; }
  IDBIndex.prototype = {
    constructor: IDBIndex,
    get _ix() { var i = this.objectStore._s.idx[this._name]; if (!i) throw domError('InvalidStateError', 'The index has been deleted.'); return i; },
    get name() { return this._name; },
    set name(n) {
      var st = this.objectStore, tx = st.transaction; n = String(n);
      if (tx.mode !== 'versionchange') throw domError('InvalidStateError', 'Not in a versionchange transaction.');
      if (n === this._name) return;
      var idx = st._s.idx;
      if (idx[n]) throw domError('ConstraintError', 'An index with that name already exists.');
      idx[n] = idx[this._name]; delete idx[this._name];
      st._idx[n] = this; delete st._idx[this._name]; this._name = n;
    },
    get keyPath() { var k = this._ix.keyPath; return Array.isArray(k) ? k.slice() : k; },
    get unique() { return this._ix.unique; },
    get multiEntry() { return this._ix.multiEntry; },
    _q: function (q, nullOk, fn) {
      var st = this.objectStore, tx = st.transaction; tx._check(false);
      var r = toRange(q, nullOk), s = st._s, ix = this._ix;
      return tx._req(this, function () { return fn(indexEntries(s, ix).filter(function (e) { return inRange(r, e.k); })); });
    },
    get: function (q) { return this._q(q, false, function (es) { return es.length ? dec(es[0].v) : undefined; }); },
    getKey: function (q) { return this._q(q, false, function (es) { return es.length ? decKey(encKey(es[0].pk)) : undefined; }); },
    getAll: function (q, n) { n = n ? n >>> 0 : Infinity; return this._q(q, true, function (es) { return es.slice(0, n).map(function (e) { return dec(e.v); }); }); },
    getAllKeys: function (q, n) { n = n ? n >>> 0 : Infinity; return this._q(q, true, function (es) { return es.slice(0, n).map(function (e) { return decKey(encKey(e.pk)); }); }); },
    count: function (q) { return this._q(q, true, function (es) { return es.length; }); },
    openCursor: function (q, dir) { return openCursor(this.objectStore, this, q, dir, false); },
    openKeyCursor: function (q, dir) { return openCursor(this.objectStore, this, q, dir, true); }
  };

  /* ---------------- cursors ---------------- */
  function IDBCursor() {}
  IDBCursor.prototype = {
    constructor: IDBCursor,
    get key() { return this._cur ? decKey(encKey(this._cur.k)) : undefined; },
    get primaryKey() { return this._cur ? decKey(encKey(this._cur.pk)) : undefined; },
    get request() { return this._req; },
    advance: function (n) {
      n = Number(n);
      if (!(n > 0)) throw new TypeError("Failed to execute 'advance' on 'IDBCursor': A count argument with value 0 (zero) was supplied, must be greater than 0.");
      this._step(n, undefined, undefined);
    },
    continue: function (key) { this._step(1, key === undefined ? undefined : needKey(key), undefined); },
    continuePrimaryKey: function (key, pk) { this._step(1, needKey(key), needKey(pk)); },
    update: function (value) {
      var st = this._store, tx = st.transaction; tx._check(true);
      if (!this._got || this._keyOnly) throw domError('InvalidStateError', 'The cursor is not positioned on a value.');
      var s = st._s, pk = this._cur.pk, v = enc(value);
      if (s.keyPath !== null && s.keyPath !== undefined) {
        var k = evalPath(dec(v), s.keyPath);
        if (k === undefined || cmp(needKey(k), pk) !== 0) throw domError('DataError', 'The effective key does not match the cursor\'s primary key.');
      }
      return tx._req(this, function () { var f = find(s.recs, pk); if (f.hit) s.recs[f.i] = { k: pk, v: v }; else s.recs.splice(f.i, 0, { k: pk, v: v }); return decKey(encKey(pk)); });
    },
    delete: function () {
      var st = this._store, tx = st.transaction; tx._check(true);
      if (!this._got || this._keyOnly) throw domError('InvalidStateError', 'The cursor is not positioned on a value.');
      var s = st._s, pk = this._cur.pk;
      return tx._req(this, function () { var f = find(s.recs, pk); if (f.hit) s.recs.splice(f.i, 1); return undefined; });
    },
    _step: function (n, key, pk) {
      var tx = this._store.transaction; tx._check(false);
      if (!this._got) throw domError('InvalidStateError', 'The cursor is being iterated or has iterated past its end.');
      this._got = false;
      var c = this;
      tx._req(this._source, function () { return c._move(n, key, pk); }, this._req);
    },
    _list: function () {
      var s = this._store._s, r = this._range, es;
      if (this._index) es = indexEntries(s, this._index._ix).filter(function (e) { return inRange(r, e.k); });
      else es = s.recs.filter(function (x) { return inRange(r, x.k); }).map(function (x) { return { k: x.k, pk: x.k, v: x.v }; });
      if (/^prev/.test(this.direction)) es.reverse();
      if (/unique$/.test(this.direction)) {
        var out = [];
        es.forEach(function (e) {
          var last = out[out.length - 1];
          if (last && cmp(last.k, e.k) === 0) { if (/^prev/.test(this.direction)) out[out.length - 1] = e; return; }
          out.push(e);
        }, this);
        es = out;
      }
      return es;
    },
    _move: function (n, key, pk) {
      var es = this._list(), prev = /^prev/.test(this.direction), cur = this._cur, i;
      function after(e) {
        if (!cur) return true;
        var c = cmp(e.k, cur.k);
        if (prev) c = -c;
        if (c > 0) return true;
        if (c < 0) return false;
        if (/unique$/.test(this.direction)) return false;
        var d = cmp(e.pk, cur.pk);
        return prev ? d < 0 : d > 0;
      }
      for (i = 0; i < es.length; i++) {
        var e = es[i];
        if (!after.call(this, e)) continue;
        if (key !== undefined) {
          var ck = cmp(e.k, key); if (prev ? ck > 0 : ck < 0) continue;
          if (pk !== undefined && ck === 0) { var cp = cmp(e.pk, pk); if (prev ? cp > 0 : cp < 0) continue; }
        }
        if (--n > 0) { cur = e; continue; }
        this._cur = e; this._got = true;
        if (!this._keyOnly) this.value = dec(e.v);
        return this;
      }
      this._cur = null; this._got = false; this.value = undefined;
      return null;
    }
  };
  function IDBCursorWithValue() {}
  IDBCursorWithValue.prototype = Object.create(IDBCursor.prototype);
  IDBCursorWithValue.prototype.constructor = IDBCursorWithValue;
  function openCursor(store, index, q, dir, keyOnly) {
    var tx = store.transaction; tx._check(false);
    dir = dir === undefined ? 'next' : String(dir);
    if (['next', 'nextunique', 'prev', 'prevunique'].indexOf(dir) < 0) throw new TypeError("The provided value '" + dir + "' is not a valid enum value of type IDBCursorDirection.");
    var c = Object.create(keyOnly ? IDBCursor.prototype : IDBCursorWithValue.prototype);
    c._store = store; c._index = index; c._range = toRange(q, true); c.direction = dir;
    c._keyOnly = keyOnly; c._cur = null; c._got = true; c.source = index || store; c._source = index || store;
    var req = new IDBRequest();
    c._req = req;
    tx._req(index || store, function () { c._got = true; return c._move(1); }, req);
    return req;
  }

  /* ---------------- databases ---------------- */
  function IDBDatabase(d) {
    this._d = d; this.name = d.name; this.version = d.version; this._closed = false;
    this.onabort = null; this.onclose = null; this.onerror = null; this.onversionchange = null;
    d.conns.push(this);
  }
  IDBDatabase.prototype = Object.create(Target.prototype);
  IDBDatabase.prototype.constructor = IDBDatabase;
  Object.defineProperty(IDBDatabase.prototype, 'objectStoreNames', { get: function () { return strList(Object.keys(this._d.stores)); } , configurable: true });
  IDBDatabase.prototype.createObjectStore = function (name, opts) {
    var tx = this._upgrading;
    if (!tx) throw domError('InvalidStateError', 'Not in a versionchange transaction.');
    tx._check(false);
    name = String(name);
    var kp = opts && opts.keyPath !== undefined ? opts.keyPath : null, ai = !!(opts && opts.autoIncrement);
    if (kp !== null && !validKeyPath(kp)) throw domError('SyntaxError', 'The keyPath option is not a valid key path.');
    if (this._d.stores[name]) throw domError('ConstraintError', 'An object store with the specified name already exists.');
    if (ai && (kp === '' || Array.isArray(kp))) throw domError('InvalidAccessError', 'The autoIncrement option was set but the keyPath option was empty or an array.');
    this._d.stores[name] = { keyPath: kp === null ? null : Array.isArray(kp) ? kp.slice() : String(kp), autoIncrement: ai, gen: 0, recs: [], idx: {} };
    return tx.objectStore(name);
  };
  IDBDatabase.prototype.deleteObjectStore = function (name) {
    var tx = this._upgrading;
    if (!tx) throw domError('InvalidStateError', 'Not in a versionchange transaction.');
    tx._check(false);
    name = String(name);
    if (!this._d.stores[name]) throw domError('NotFoundError', 'The specified object store was not found.');
    delete this._d.stores[name]; delete tx._stores[name];
  };
  IDBDatabase.prototype.transaction = function (names, mode, opts) {
    if (this._closed) throw domError('InvalidStateError', 'The database connection is closing.');
    if (this._upgrading && !this._upgrading._done) throw domError('InvalidStateError', 'A version change transaction is running.');
    names = typeof names === 'string' ? [names] : Array.prototype.slice.call(names || []).map(String);
    names = names.filter(function (n, i) { return names.indexOf(n) === i; });
    if (!names.length) throw domError('InvalidAccessError', 'The storeNames parameter was empty.');
    var self = this;
    names.forEach(function (n) { if (!self._d.stores[n]) throw domError('NotFoundError', "Failed to execute 'transaction' on 'IDBDatabase': One of the specified object stores was not found."); });
    mode = mode === undefined ? 'readonly' : String(mode);
    if (mode !== 'readonly' && mode !== 'readwrite') throw new TypeError("The provided value '" + mode + "' is not a valid enum value of type IDBTransactionMode.");
    var tx = new IDBTransaction(this, names, mode);
    if (opts && opts.durability) tx.durability = opts.durability;
    tx._active = true;
    /* the transaction is active until the current task ends */
    setTimeout(function () { tx._active = false; if (!tx._ops.length && tx._started) tx._maybeFinish(); }, 0);
    startTx(this._d, tx);
    return tx;
  };
  IDBDatabase.prototype.close = function () {
    if (this._closed) return;
    this._closed = true;
    var i = this._d.conns.indexOf(this);
    if (i >= 0) this._d.conns.splice(i, 1);
  };

  /* ---------------- factory ---------------- */
  function IDBFactory() {}
  IDBFactory.prototype = {
    constructor: IDBFactory,
    open: function (name, version) {
      if (arguments.length === 0) throw new TypeError("Failed to execute 'open' on 'IDBFactory': 1 argument required, but only 0 present.");
      name = String(name);
      if (version !== undefined) {
        version = Number(version);
        if (!(version >= 1) || version > 9007199254740991 || version !== Math.floor(version)) throw new TypeError("Failed to execute 'open' on 'IDBFactory': The optional version provided (" + arguments[1] + ") is not a valid integer version.");
      }
      if (!origin) throw domError('SecurityError', 'Access to the IndexedDB API is denied in this context.');
      var req = new IDBOpenDBRequest();
      setTimeout(function () {
        var d = loadDB(name), old = d.version, want = version === undefined ? (old || 1) : version;
        if (want < old) {
          req._ready = true; req._error = domError('VersionError', 'The requested version (' + want + ') is less than the existing version (' + old + ').');
          fireOn([req], mkEvent('error', { bubbles: true, cancelable: true }));
          return;
        }
        var db = new IDBDatabase(d);
        if (want === old) {
          req._ready = true; req._result = db;
          fireOn([req], mkEvent('success'));
          return;
        }
        /* version change: tell other connections, then upgrade */
        d.conns.forEach(function (c) { if (c !== db) fireOn([c], IDBVersionChangeEvent('versionchange', { oldVersion: old, newVersion: want })); });
        var tx = new IDBTransaction(db, [], 'versionchange');
        db._upgrading = tx;
        d.version = want; db.version = want;
        req.transaction = tx; req._ready = true; req._result = db; req.source = null;
        tx._after = function (ok) {
          req.transaction = null;
          if (ok) {
            delete d.fresh;
            fireOn([req], mkEvent('success'));
          } else {
            db.close();
            db.version = old;
            if (d.fresh) { delete live[name]; }
            req._result = undefined; req._error = domError('AbortError', 'Version change transaction was aborted in upgradeneeded event handler.');
            fireOn([req], mkEvent('error', { bubbles: true, cancelable: true }));
          }
        };
        /* run the upgrade before any other transaction */
        d.queue.unshift(tx);
        if (d.running && !d.running._done) { /* waits for the running one */ }
        else { d.running = null; nextTx(d); }
        tx._active = true;
        fireOn([req], IDBVersionChangeEvent('upgradeneeded', { oldVersion: old, newVersion: want }));
        tx._active = false;
        if (!tx._done && !tx._ops.length) setTimeout(function () { tx._maybeFinish(); }, 0);
      }, 0);
      return req;
    },
    deleteDatabase: function (name) {
      name = String(name);
      if (!origin) throw domError('SecurityError', 'Access to the IndexedDB API is denied in this context.');
      var req = new IDBOpenDBRequest();
      setTimeout(function () {
        var d = live[name] || loadDB(name), old = d.version;
        d.conns.slice().forEach(function (c) { fireOn([c], IDBVersionChangeEvent('versionchange', { oldVersion: old, newVersion: null })); c.close(); });
        delete live[name];
        var k = storeKey(name);
        if (k && typeof win.__nsstore_write === 'function') win.__nsstore_write(k, null);
        var names = loadNames(), i = names.indexOf(name);
        if (i >= 0) { names.splice(i, 1); saveNames(names); }
        req._ready = true; req._result = undefined;
        fireOn([req], IDBVersionChangeEvent('success', { oldVersion: old, newVersion: null }));
      }, 0);
      return req;
    },
    databases: function () {
      return Promise.resolve(loadNames().map(function (n) { return { name: n, version: loadDB(n).version }; }));
    },
    cmp: function (a, b) { return cmp(needKey(a), needKey(b)); }
  };

  return {
    indexedDB: new IDBFactory(),
    IDBFactory: IDBFactory, IDBDatabase: IDBDatabase, IDBTransaction: IDBTransaction,
    IDBObjectStore: IDBObjectStore, IDBIndex: IDBIndex, IDBCursor: IDBCursor,
    IDBCursorWithValue: IDBCursorWithValue, IDBKeyRange: IDBKeyRange, IDBRequest: IDBRequest,
    IDBOpenDBRequest: IDBOpenDBRequest, IDBVersionChangeEvent: IDBVersionChangeEvent
  };
})
