/* Modern web API layer for NetSurf (QuickJS engine build).
 *
 * Fills gaps in NetSurf's DOM bindings with small JavaScript versions:
 * fetch / XMLHttpRequest (on the native __nsfetch), querySelector(All),
 * matches, closest, dataset, localStorage/sessionStorage, matchMedia,
 * IntersectionObserver, ResizeObserver, requestIdleCallback and friends.
 * Loaded once per page, after polyfill.js and generics.js.
 */
(function (win) {
  'use strict';
  var doc = win.document;
  /* the real timers, whatever a page puts in their place: Facebook's own
   * setTimeout waits for a MessageChannel, and that is made with ours */
  var setTimeout = win.setTimeout, clearTimeout = win.clearTimeout;
  /* a property that sets an attribute does not go through the page's own
   * setAttribute: cookie banners (Osano) replace that with one that sets
   * the property, and the two would call each other for ever */
  var ownSet = null, ownRem = null;
  function setA(e, n, v) { return ownSet && e.nodeType === 1 ? ownSet.call(e, n, v) : e.setAttribute(n, v); }
  function remA(e, n) { return ownRem && e.nodeType === 1 ? ownRem.call(e, n) : e.removeAttribute(n); }
  /* the platform's functions are named after the property they are
   * installed as ("fetch", "get innerWidth"), as in browsers */
  function nm(f, n) {
    if (typeof f === 'function' && f.name === '' && typeof n === 'string')
      try { Object.defineProperty(f, 'name', { value: n, configurable: true }); } catch (e) { /* ignore */ }
    return f;
  }
  function def(obj, name, val) {
    if (obj && !(name in obj))
      Object.defineProperty(obj, name, { value: nm(val, name), writable: true, configurable: true });
  }
  /* replace even if present: for names NetSurf declares but leaves
   * unimplemented (they return undefined) */
  function force(obj, name, val) {
    if (obj) Object.defineProperty(obj, name, { value: nm(val, name), writable: true, configurable: true });
  }
  function forceGetter(obj, name, fn) {
    if (obj) Object.defineProperty(obj, name, { get: nm(fn, 'get ' + name), configurable: true });
  }
  function getter(obj, name, fn) {
    if (obj && !(name in obj))
      Object.defineProperty(obj, name, { get: nm(fn, 'get ' + name), configurable: true });
  }
  function protoWith(o, own) {
    while (o && !Object.prototype.hasOwnProperty.call(o, own)) o = Object.getPrototypeOf(o);
    return o;
  }

  /* DOMException: the error type DOM APIs throw (name + legacy code) */
  if (typeof win.DOMException !== 'function') (function () {
    var CODES = { IndexSizeError: 1, HierarchyRequestError: 3, WrongDocumentError: 4, InvalidCharacterError: 5,
      NoModificationAllowedError: 7, NotFoundError: 8, NotSupportedError: 9, InvalidStateError: 11, SyntaxError: 12,
      InvalidModificationError: 13, NamespaceError: 14, InvalidAccessError: 15, TypeMismatchError: 17, SecurityError: 18,
      NetworkError: 19, AbortError: 20, URLMismatchError: 21, QuotaExceededError: 22, TimeoutError: 23,
      InvalidNodeTypeError: 24, DataCloneError: 25 };
    var CONST = ['INDEX_SIZE_ERR', 'DOMSTRING_SIZE_ERR', 'HIERARCHY_REQUEST_ERR', 'WRONG_DOCUMENT_ERR', 'INVALID_CHARACTER_ERR',
      'NO_DATA_ALLOWED_ERR', 'NO_MODIFICATION_ALLOWED_ERR', 'NOT_FOUND_ERR', 'NOT_SUPPORTED_ERR', 'INUSE_ATTRIBUTE_ERR',
      'INVALID_STATE_ERR', 'SYNTAX_ERR', 'INVALID_MODIFICATION_ERR', 'NAMESPACE_ERR', 'INVALID_ACCESS_ERR', 'VALIDATION_ERR',
      'TYPE_MISMATCH_ERR', 'SECURITY_ERR', 'NETWORK_ERR', 'ABORT_ERR', 'URL_MISMATCH_ERR', 'QUOTA_EXCEEDED_ERR',
      'TIMEOUT_ERR', 'INVALID_NODE_TYPE_ERR', 'DATA_CLONE_ERR'];
    function DOMException(message, name) {
      if (!(this instanceof DOMException)) throw new TypeError("Failed to construct 'DOMException': Please use the 'new' operator");
      var e = new Error(message === undefined ? '' : String(message));
      Object.defineProperty(this, 'message', { value: e.message, configurable: true, writable: true });
      Object.defineProperty(this, 'name', { value: name === undefined ? 'Error' : String(name), configurable: true, writable: true });
      Object.defineProperty(this, 'stack', { value: e.stack, configurable: true, writable: true });
    }
    DOMException.prototype = Object.create(Error.prototype, {
      constructor: { value: DOMException, configurable: true, writable: true },
      code: { get: function () { return CODES[this.name] || 0; }, configurable: true }
    });
    CONST.forEach(function (c, i) {
      Object.defineProperty(DOMException, c, { value: i + 1, enumerable: true });
      Object.defineProperty(DOMException.prototype, c, { value: i + 1, enumerable: true });
    });
    force(win, 'DOMException', DOMException);
  })();
  /* event wrapper map: after a dispatch keep the wrapper only weakly.
   * (No FinalizationRegistry: its callbacks can outlive the page's
   * context.)  Dead entries are swept now and then. */
  (function () {
    /* sweep when the map has doubled since the last sweep, so the cost
     * per event stays constant however big the map gets */
    var n = 0, next = 256;
    def(win, '__nsEvRel', function (m, k) {
      var v = m[k];
      if (!v || typeof v !== 'object' || v.__w) return false;
      if (typeof WeakRef !== 'function') { delete m[k]; return true; }
      m[k] = { __w: new WeakRef(v) };
      if (++n >= next) {
        var live = 0;
        for (var key in m) { var e = m[key]; if (e && e.__w && e.__w.deref() === undefined) delete m[key]; else live++; }
        n = live; next = live * 2 < 256 ? 256 : live * 2;
      }
      return true;
    });
  })();
  def(win, '__nsDOMErr', function (name) { return new win.DOMException('Failed to execute DOM operation: ' + name, name); });

  force(win, 'self', win);
  def(win, 'window', win);
  if (!win.parent || typeof win.parent !== 'object') force(win, 'parent', win);
  if (!win.top || typeof win.top !== 'object') force(win, 'top', win);
  def(win, 'devicePixelRatio', 1);
  def(win, 'innerWidth', 1024);
  def(win, 'innerHeight', 680);
  def(win, 'outerWidth', 1024);
  def(win, 'outerHeight', 740);
  def(win, 'scrollX', 0);
  def(win, 'scrollY', 0);
  def(win, 'pageXOffset', 0);
  def(win, 'pageYOffset', 0);
  def(win, 'scrollTo', function () {});
  def(win, 'scrollBy', function () {});
  def(win, 'scroll', function () {});
  def(win, 'requestIdleCallback', function (cb) {
    return setTimeout(function () { cb({ didTimeout: false, timeRemaining: function () { return 10; } }); }, 1);
  });
  def(win, 'cancelIdleCallback', function (h) { clearTimeout(h); });
  def(win, 'queueMicrotask', function (f) { Promise.resolve().then(f); });

  /* console's functions work on their own too: var log = console.log */
  (function () {
    var c = win.console;
    if (!c) return;
    ['log', 'info', 'debug', 'error', 'warn', 'dir', 'group', 'groupCollapsed', 'groupEnd', 'time', 'timeEnd', 'trace'].forEach(function (k) {
      var f = c[k], b = typeof f === 'function' ? f.bind(c) : function () {};
      Object.defineProperty(b, 'name', { value: k, configurable: true });
      Object.defineProperty(c, k, { configurable: true, enumerable: true, writable: true, value: b });
    });
    var n = {};
    function add(k, f) { if (typeof c[k] !== 'function') Object.defineProperty(c, k, { configurable: true, enumerable: true, writable: true, value: f }); }
    add('assert', function (ok) { if (!ok) c.error.apply(c, ['Assertion failed:'].concat([].slice.call(arguments, 1))); });
    add('count', function (l) { l = l === undefined ? 'default' : String(l); n[l] = (n[l] || 0) + 1; c.log(l + ': ' + n[l]); });
    add('countReset', function (l) { n[l === undefined ? 'default' : String(l)] = 0; });
    add('table', function (v) { c.log(v); });
    add('dirxml', function (v) { c.log(v); });
    ['clear', 'timeLog', 'timeStamp', 'profile', 'profileEnd'].forEach(function (k) { add(k, function () {}); });
  })();

  /* ---------------- selectors ---------------- */
  var EP = doc && doc.documentElement ? protoWith(doc.documentElement, 'getAttribute') : null;
  var DP = doc ? protoWith(doc, 'getElementById') : null;

  /* CSS escapes in a quoted value: \31 (hex, one optional space) and \. */
  function cssUnescape(v) {
    if (v.indexOf('\\') < 0) return v;
    return v.replace(/\\([0-9a-fA-F]{1,6})[ \t\n]?|\\([\s\S])/g, function (m, h, c) {
      if (h) { var cp = parseInt(h, 16); return cp === 0 || cp > 0x10FFFF ? '\uFFFD' : String.fromCodePoint(cp); }
      return c;
    });
  }
  /* pseudo-classes known here; any other makes the selector invalid (an
   * error, which jQuery needs to see to use its own for :visible, :eq()) */
  var PSEUDO = new Set(('first-child last-child only-child first-of-type last-of-type only-of-type nth-child nth-last-child nth-of-type ' +
    'nth-last-of-type not is where matches has root scope empty checked disabled enabled required optional read-only read-write ' +
    'placeholder-shown indeterminate default valid invalid in-range out-of-range user-valid user-invalid link any-link visited target ' +
    'target-within hover active focus focus-visible focus-within popover-open open modal defined fullscreen autofill lang dir host ' +
    'host-context state playing paused muted picture-in-picture before after first-line first-letter').split(' '));
  function badSelector(sel) {
    var m = "'" + sel + "' is not a valid selector.";
    return typeof win.DOMException === 'function' ? new win.DOMException(m, 'SyntaxError') : new SyntaxError(m);
  }
  function parseSelector(sel, relative) {
    /* -> [ [ {comb, tag, id, cls[], attrs[], pseudos[]} ... ], ... ] */
    var groups = [], cur = [], i = 0, n = sel.length, comb = ' ', dangling = false;
    function ident() {
      var s = i, esc = false;
      while (i < n) {
        if (sel[i] === '\\' && i + 1 < n) {
          /* an escape: \= or hex \31 (and one optional space) */
          esc = true; i++;
          if (/[0-9a-fA-F]/.test(sel[i])) {
            var h = 0;
            while (h < 6 && i < n && /[0-9a-fA-F]/.test(sel[i])) { i++; h++; }
            if (sel[i] === ' ') i++;
          } else i++;
        } else if (/[\w\- -￿]/.test(sel[i])) i++;
        else break;
      }
      return esc ? cssUnescape(sel.slice(s, i)) : sel.slice(s, i);
    }
    function compound() {
      var c = { comb: comb, tag: null, id: null, cls: [], attrs: [], pseudos: [] };
      var any = false;
      for (;;) {
        var ch = sel[i];
        if (ch === '*') { i++; any = true; }
        else if (ch === '#') { i++; c.id = ident(); any = true; }
        else if (ch === '.') { i++; c.cls.push(ident()); any = true; }
        else if (ch === '[') {
          i++;
          while (sel[i] === ' ') i++;
          var name = ident(), op = null, val = null, ci = false;
          if (!name) throw badSelector(sel);
          while (sel[i] === ' ') i++;
          if (sel[i] !== ']') {
            op = sel[i] === '=' ? '=' : sel.substr(i, 2);
            if (!/^[~|^$*]?=$/.test(op)) throw badSelector(sel);
            i += op.length;
            while (sel[i] === ' ') i++;
            if (sel[i] === '"' || sel[i] === "'") {
              var q = sel[i++], s = i;
              while (i < n && sel[i] !== q) i++;
              val = cssUnescape(sel.slice(s, i)); i++;
            } else if (!(val = ident())) throw badSelector(sel);
            while (sel[i] === ' ') i++;
            if (/[is]/i.test(sel[i] || '')) { ci = /i/i.test(sel[i]); i++; while (sel[i] === ' ') i++; }
            if (sel[i] !== ']') throw badSelector(sel);
          }
          i++;
          /* [id="x"]: the same as #x, which is found without a walk */
          if (op === '=' && val && !ci && !c.id && name.toLowerCase() === 'id') c.id = val;
          else c.attrs.push({ name: name, op: op, val: ci ? val.toLowerCase() : val, ci: ci });
          any = true;
        } else if (ch === ':') {
          i++;
          var pel = sel[i] === ':';
          if (pel) i++;
          var pn = ident().toLowerCase(), arg = null;
          if (!pn || (!pel && !PSEUDO.has(pn) && pn.indexOf('-webkit-') !== 0)) throw badSelector(sel);
          if (sel[i] === '(') {
            var depth = 1, s2 = ++i;
            while (i < n && depth) { if (sel[i] === '(') depth++; else if (sel[i] === ')') depth--; i++; }
            arg = sel.slice(s2, i - 1).trim();
          }
          if (pn === 'not') compile(arg || '');
          var nth = !pel && pn.indexOf('nth-') === 0 ? parseNth(pn, arg || '') : null;
          if (nth === false) throw badSelector(sel);
          c.pseudos.push({ name: pel ? '::' : pn, arg: arg, nth: nth, rel: pn === 'has' ? parseSelector(arg || '', true) : null });
          any = true;
        } else if (/[\w\-]/.test(ch || '')) { c.tag = ident().toLowerCase(); any = true; }
        else break;
      }
      if (!any) throw badSelector(sel);
      return c;
    }
    while (i < n) {
      while (sel[i] === ' ' || sel[i] === '\n' || sel[i] === '\t') i++;
      if (i >= n) break;
      var ch = sel[i];
      if (ch === ',') { if (!cur.length || dangling) throw badSelector(sel); groups.push(cur); cur = []; comb = ' '; i++; continue; }
      if (ch === '>' || ch === '+' || ch === '~') {
        if (dangling || (!cur.length && !relative)) throw badSelector(sel);
        dangling = true; comb = ch; i++; continue;
      }
      cur.push(compound());
      comb = ' '; dangling = false;
    }
    if (!cur.length || dangling) throw badSelector(sel);
    groups.push(cur);
    return groups;
  }
  /* a Map: selectors such as "constructor" must not find Object.prototype */
  var selCache = new Map();
  function compile(sel) {
    sel = String(sel);
    var c = selCache.get(sel);
    if (!c) {
      c = parseSelector(sel.trim());
      if (selCache.size > 2000) selCache.clear();
      selCache.set(sel, c);
    }
    return c;
  }
  function elementChildren(el) {
    var r = [], c = el.firstChild;
    while (c) { if (c.nodeType === 1) r.push(c); c = c.nextSibling; }
    return r;
  }
  function prevEl(el) { var p = el.previousSibling; while (p && p.nodeType !== 1) p = p.previousSibling; return p; }
  function nextEl(el) { var p = el.nextSibling; while (p && p.nodeType !== 1) p = p.nextSibling; return p; }
  /* per-query caches: parents, class strings and partial chain matches
   * (DOM access goes through native bindings, so it is the cost) */
  var Q_PARENT = null, Q_CLASS = null, Q_MATCH = null, Q_SCOPE = null, Q_NTH = null, chainIds = 0;
  function qBegin() { Q_PARENT = new Map(); Q_CLASS = new Map(); Q_MATCH = new Map(); Q_NTH = new Map(); }
  function qEnd() { Q_PARENT = Q_CLASS = Q_MATCH = Q_NTH = null; }
  function parentEl(el) {
    if (Q_PARENT) {
      var c = Q_PARENT.get(el);
      if (c !== undefined) return c;
    }
    var p = el.parentNode;
    p = p && p.nodeType === 1 ? p : null;
    if (Q_PARENT) Q_PARENT.set(el, p);
    return p;
  }
  function classOf(el) {
    if (Q_CLASS) {
      var c = Q_CLASS.get(el);
      if (c !== undefined) return c;
    }
    var v = el.getAttribute('class');
    v = v ? ' ' + String(v).replace(/[\t\n\f\r ]+/g, ' ') + ' ' : '';
    if (Q_CLASS) Q_CLASS.set(el, v);
    return v;
  }
  function hasClass(el, c) {
    var v = classOf(el);
    return v !== '' && v.indexOf(' ' + c + ' ') >= 0;
  }
  function decodeHash(h) { h = h.slice(1); try { return decodeURIComponent(h); } catch (e) { return h; } }
  /* An+B [of S], or false: not valid (n+-1), which scripts count on being
   * an error (CNN's menu ends its loop with it) */
  function parseNth(kind, arg) {
    var of = null, m = /^([\s\S]*?)\s+of\s+([\s\S]+)$/i.exec(arg), last = kind.indexOf('last') > 0, type = kind.indexOf('type') > 0;
    if (m) { if (type) return false; arg = m[1]; of = m[2]; compile(of); }
    arg = arg.trim().toLowerCase();
    if (arg === 'odd') arg = '2n+1'; else if (arg === 'even') arg = '2n';
    if (/^[+-]?\d+$/.test(arg)) return { a: 0, b: +arg, of: of, last: last, type: type };
    m = /^([+-]?\d*)n(?:\s*([+-])\s*(\d+))?$/.exec(arg);
    if (!m) return false;
    return { a: m[1] === '' || m[1] === '+' ? 1 : m[1] === '-' ? -1 : +m[1], b: m[3] ? +(m[2] + m[3]) : 0, of: of, last: last, type: type };
  }
  var NTH_FIRST = parseNth('nth-of-type', '1'), NTH_LAST = parseNth('nth-last-of-type', '1');
  /* the places of an element's siblings, counted once in a query */
  function nthPlace(el, t) {
    var par = Q_NTH && !t.of ? el.parentNode : null, key = (t.last ? 'l' : 'f') + (t.type ? 't' : ''), e, map, q, n, idx = 1;
    if (par) {
      e = Q_NTH.get(par);
      if (!e) Q_NTH.set(par, e = {});
      map = e[key];
      if (!map) {
        map = e[key] = new Map(); n = {};
        for (q = t.last ? par.lastChild : par.firstChild; q; q = t.last ? q.previousSibling : q.nextSibling)
          if (q.nodeType === 1) { var k = t.type ? '$' + q.nodeName : '$'; map.set(q, n[k] = (n[k] || 0) + 1); }
      }
      idx = map.get(el);
      if (idx !== undefined) return idx;
      idx = 1;
    }
    var nm = t.type ? el.nodeName : null;
    for (q = el; (q = t.last ? nextEl(q) : prevEl(q));) if ((!nm || q.nodeName === nm) && (!t.of || matches(q, t.of))) idx++;
    return idx;
  }
  function nthMatch(el, t) {
    if (t.of && !matches(el, t.of)) return false;
    /* (the first and last are seen without counting) */
    if (t.a === 0 && t.b === 1 && !t.type && !t.of) return !(t.last ? nextEl(el) : prevEl(el));
    if (t.a === 0 && t.b < 1) return false;
    var d = nthPlace(el, t) - t.b;
    return t.a === 0 ? d === 0 : d / t.a >= 0 && d % t.a === 0;
  }
  /* :has(): groups relative to the element */
  function relMatch(x, g, k, top) {
    if (!matchCompound(x, g[k])) return false;
    var c = g[k].comb, up = c === '>' || c === ' ' ? parentEl : prevEl;
    for (var p = up(x); p; p = up(p)) {
      if (k === 0 ? p === top : relMatch(p, g, k - 1, top)) return true;
      if (c === '>' || c === '+') break;
    }
    return false;
  }
  function hasMatch(el, groups) {
    for (var i = 0; i < groups.length; i++) {
      var g = groups[i], f = function (x) { return relMatch(x, g, g.length - 1, el); };
      if (g[0].comb === ' ' || g[0].comb === '>') { if (walk(el, f)) return true; continue; }
      for (var n = nextEl(el); n; n = nextEl(n)) if (f(n) || walk(n, f)) return true;
    }
    return false;
  }
  function matchCompound(el, c) {
    if (c.tag && c.tag !== '*' && String(el.nodeName).toLowerCase() !== c.tag) return false;
    if (c.id && el.getAttribute('id') !== c.id) return false;
    for (var i = 0; i < c.cls.length; i++) if (!hasClass(el, c.cls[i])) return false;
    for (i = 0; i < c.attrs.length; i++) {
      var a = c.attrs[i], v = el.getAttribute(a.name);
      if (v === null || v === undefined) return false;
      if (a.op === null) continue;
      if (a.ci) v = v.toLowerCase();
      if (a.val === '' && /[~^$*]/.test(a.op)) return false;
      switch (a.op) {
        case '=': if (v !== a.val) return false; break;
        case '~=': if ((' ' + v + ' ').indexOf(' ' + a.val + ' ') < 0) return false; break;
        case '|=': if (v !== a.val && v.indexOf(a.val + '-') !== 0) return false; break;
        case '^=': if (v.indexOf(a.val) !== 0) return false; break;
        case '$=': if (v.slice(-a.val.length) !== a.val) return false; break;
        case '*=': if (v.indexOf(a.val) < 0) return false; break;
        default: return false;
      }
    }
    for (i = 0; i < c.pseudos.length; i++) {
      var p = c.pseudos[i];
      switch (p.name) {
        case 'first-child': if (prevEl(el)) return false; break;
        case 'last-child': if (nextEl(el)) return false; break;
        case 'only-child': if (prevEl(el) || nextEl(el)) return false; break;
        case 'not': if (matches(el, p.arg)) return false; break;
        case 'is': case 'where': case 'matches': { var im = false; try { im = matches(el, p.arg); } catch (e) {} if (!im) return false; } break;
        case 'root': { var rp = el.parentNode; if (!rp || rp.nodeType !== 9) return false; } break;
        case 'scope': if (el !== (Q_SCOPE && Q_SCOPE.nodeType === 1 ? Q_SCOPE : doc.documentElement)) return false; break;
        case 'empty': if (el.firstChild) return false; break;
        case 'checked': if (!(el.nodeName.toLowerCase() === 'option' ? el.selected : el.checked)) return false; break;
        case 'disabled': if (!el.disabled) return false; break;
        case 'enabled': if (el.disabled || !/^(input|button|select|textarea|option|optgroup|fieldset)$/i.test(el.nodeName)) return false; break;
        case 'nth-child': case 'nth-last-child': case 'nth-of-type': case 'nth-last-of-type':
          if (!nthMatch(el, p.nth)) return false; break;
        case 'first-of-type': if (!nthMatch(el, NTH_FIRST)) return false; break;
        case 'last-of-type': if (!nthMatch(el, NTH_LAST)) return false; break;
        case 'only-of-type': if (!nthMatch(el, NTH_FIRST) || !nthMatch(el, NTH_LAST)) return false; break;
        case 'has': if (!hasMatch(el, p.rel)) return false; break;
        case 'link': case 'any-link': case '-webkit-any-link': if (!/^(a|area)$/i.test(el.nodeName) || !el.hasAttribute('href')) return false; break;
        case 'required': if (!el.required) return false; break;
        case 'optional': if (el.required || !/^(input|select|textarea)$/i.test(el.nodeName)) return false; break;
        case 'read-write': case 'read-only': {
          var rw = /^(input|textarea)$/i.test(el.nodeName) ? !el.readOnly && !el.disabled && !/^(checkbox|radio|button|submit|reset|image|file|color|range|hidden)$/i.test(el.type || '') : !!el.isContentEditable;
          if (rw !== (p.name === 'read-write')) return false;
          break;
        }
        case 'placeholder-shown': if (!/^(input|textarea)$/i.test(el.nodeName) || !el.getAttribute('placeholder') || el.value) return false; break;
        case 'indeterminate': if (!el.indeterminate) return false; break;
        case 'default': if (!el.hasAttribute('checked') && !el.hasAttribute('selected')) return false; break;
        case 'valid': case 'invalid': case 'user-valid': case 'user-invalid': case 'in-range': case 'out-of-range':
          if (!el.validity || el.validity.valid !== /^(user-valid|valid|in-range)$/.test(p.name)) return false; break;
        case 'target': if (!win.location || win.location.hash.length < 2 || el.id !== decodeHash(win.location.hash)) return false; break;
        case 'fullscreen': if (doc.fullscreenElement !== el) return false; break;
        case 'lang': { var lg = el.closest('[lang]'), lv = lg ? lg.getAttribute('lang').toLowerCase() : '', lw = (p.arg || '').replace(/["']/g, '').toLowerCase(); if (lv !== lw && lv.indexOf(lw + '-') !== 0) return false; } break;
        case 'dir': { var de = el.closest('[dir]'); if ((de && /^rtl$/i.test(de.getAttribute('dir')) ? 'rtl' : 'ltr') !== (p.arg || '').toLowerCase()) return false; } break;
        case 'popover-open': if (!el.hasAttribute('data-ns-popover-open')) return false; break;
        case 'open': if (!/^(details|dialog)$/i.test(el.nodeName) || !el.hasAttribute('open')) return false; break;
        case 'modal': if (!el.hasAttribute('data-ns-modal')) return false; break;
        case 'defined': { var dn = String(el.localName || '').toLowerCase(); if (dn.indexOf('-') >= 0 && !(win.customElements && win.customElements.get(dn))) return false; } break;
        case 'focus': case 'focus-visible': {
          var fa = typeof win.__nsactive === 'function' ? win.__nsactive() : null;
          if (fa !== el) return false;
          break;
        }
        case 'focus-within': {
          var fw = typeof win.__nsactive === 'function' ? win.__nsactive() : null;
          if (!fw || !(fw === el || el.contains(fw))) return false;
          break;
        }
        default: return false; /* hover, active, visited, pseudo-elements... */
      }
    }
    return true;
  }
  function matchChain(el, chain, k) {
    if (Q_MATCH) {
      if (chain.__id === undefined) chain.__id = ++chainIds;
      var key = chain.__id * 64 + k, m = Q_MATCH.get(el);
      if (m === undefined) { m = {}; Q_MATCH.set(el, m); }
      var r = m[key];
      if (r === undefined) { r = matchChain0(el, chain, k); m[key] = r; }
      return r;
    }
    return matchChain0(el, chain, k);
  }
  function matchChain0(el, chain, k) {
    if (!matchCompound(el, chain[k])) return false;
    if (k === 0) return true;
    var comb = chain[k].comb, p;
    if (comb === '>') { p = parentEl(el); return !!p && matchChain(p, chain, k - 1); }
    if (comb === '+') { p = prevEl(el); return !!p && matchChain(p, chain, k - 1); }
    if (comb === '~') { for (p = prevEl(el); p; p = prevEl(p)) if (matchChain(p, chain, k - 1)) return true; return false; }
    for (p = parentEl(el); p; p = parentEl(p)) if (matchChain(p, chain, k - 1)) return true;
    return false;
  }
  /* the parsed selector for the native matcher (selector matching in
   * ns_web.c), or null; .p: it has pseudo-classes, which are to be checked
   * here on what the matcher finds */
  function specOf(groups) {
    if (groups.__s !== undefined) return groups.__s;
    var s = '', p = false, ok = typeof win.__nsqsa === 'function' && groups.length > 0;
    for (var g = 0; ok && g < groups.length; g++) {
      if (!groups[g].length) continue;
      for (var i = 0; i < groups[g].length; i++) {
        var c = groups[g][i];
        if (c.pseudos.length || c.attrs.some(function (a) { return a.ci; })) p = true;
        s += c.comb + '\x02' + (c.tag && c.tag !== '*' ? c.tag : '') + '\x02' + (c.id || '') + '\x02' + c.cls.join('\x03') + '\x02' +
          c.attrs.map(function (a) { return a.name + '\x04' + (a.ci ? '' : a.op || '') + '\x04' + (a.ci ? '' : a.val || ''); }).join('\x03') + '\x01';
        if (c.cls.length > 8 || c.attrs.length > 6) ok = false;
      }
      s += '\x05';
    }
    /* (the separators themselves in a name or value) */
    if (ok && (s.match(/[\x01-\x05]/g).length !== groups.reduce(function (n, g) { return n + (g.length ? 1 : 0) + g.reduce(function (m, c) { return m + 5 + Math.max(0, c.cls.length - 1) + c.attrs.length * 2 + Math.max(0, c.attrs.length - 1); }, 0); }, 0))) ok = false;
    groups.__s = ok ? { s: s, p: p } : null;
    return groups.__s;
  }
  /* a query done natively, or undefined */
  function nativeQuery(root, groups, limit) {
    var sp = specOf(groups), g = groups[0], r = root;
    if (sp === null) return undefined;
    if (groups.length === 1) {
      if (classAbsent(g)) return [];
      r = narrowRoot(root, g);
      if (r === null) return [];
    }
    if (!sp.p) return win.__nsqsa(r, sp.s, limit);
    var all = win.__nsqsa(r, sp.s, 0), out = [];
    if (!all) return undefined;
    for (var i = 0; i < all.length; i++)
      for (var k = 0; k < groups.length; k++)
        if (groups[k].length && matchChain(all[i], groups[k], groups[k].length - 1)) { out.push(all[i]); if (limit && out.length >= limit) return out; break; }
    return out;
  }
  function matches(el, sel) {
    var groups = compile(sel), sp = specOf(groups);
    if (sp !== null) {
      var m = win.__nsmatch(el, sp.s);
      if (m === false || (m === true && !sp.p)) return m;
    }
    for (var g = 0; g < groups.length; g++)
      if (groups[g].length && matchChain(el, groups[g], groups[g].length - 1)) return true;
    return false;
  }
  /* Shadow trees: real document fragments held by their hosts, laid out
   * and styled by the engine (html/shadow.c).  __nsflat(op, node):
   * 0 assigned slot, 1 assigned nodes, 2 connected (also through hosts),
   * 3 shadow roots in and below node, 4 in the document's own tree,
   * 5 composed path, 6 shadow root, 7 host, 8 template to root,
   * 9 elements in and below node, shadow trees too, called name (3rd
   * argument; '': custom elements) */
  var NSFLAT = typeof win.__nsflat === 'function' ? win.__nsflat : function (op, n) {
    if (op === 1 || op === 3 || op === 9) return [];
    if (op !== 2 && op !== 4) return null;
    while (n.parentNode) n = n.parentNode;
    return n.nodeType === 9;
  };
  function connected(n) { return NSFLAT(2, n); }
  /* the innermost target of an event (target is the host, outside) */
  function origin(e) { return (typeof win.__nsevent === 'function' && win.__nsevent(e)) || e.target; }
  /* up from a node, through slots and hosts */
  function flatUp(n) { return (n.nodeType === 11 ? NSFLAT(7, n) : NSFLAT(0, n)) || n.parentNode; }
  /* a node as seen from the tree of root: the host it is in there */
  function retarget(n, root) {
    while (n) {
      var t = n.getRootNode();
      if (t === root || t.nodeType !== 11 || !t.host) return n;
      if (root.nodeType !== 9) { for (var x = root; x && x !== t; x = x.host && x.host.getRootNode()); if (x === t) return n; }
      n = t.host;
    }
    return n;
  }
  function walk(root, fn) {
    /* document order, elements only; fn returns true to stop */
    var stack = [], c = root.firstChild;
    while (c) {
      if (c.nodeType === 1) {
        if (fn(c)) return true;
        if (c.firstChild) { stack.push(c); c = c.firstChild; continue; }
      }
      while (c && !c.nextSibling) c = stack.pop();
      if (c) c = c.nextSibling;
    }
    return false;
  }
  /* candidates for the rightmost compound of a selector chain, found by
   * a native tree walk (window.__nsfind) that pre-filters on tag, the
   * first class and the id; falls back to a JavaScript walk */
  function candidates(root, c, limit) {
    if (typeof win.__nsfind === 'function')
      return win.__nsfind(root, c ? c.tag : null, c && c.cls && c.cls.length ? c.cls[0] : null,
        c && c.id ? c.id : null, limit || 0, c && c.attrs && c.attrs.length ? c.attrs[0].name : null);
    var out = [];
    walk(root, function (el) { if (!c || matchCompound(el, c)) out.push(el); return limit && out.length >= limit; });
    return out;
  }
  /* a chain whose first compound has an id and continues with descendant
   * or child combinators can only match inside that element */
  /* getElementById only sees the live document: detached elements and
   * fragments (templates, Lit/React render trees) must be walked */
  function docRooted(r) { return r.nodeType === 9 || (r.nodeType === 1 && NSFLAT(4, r)); }
  function narrowRoot(root, g) {
    if (g.length < 2 || !g[0].id || !doc.getElementById || !docRooted(root)) return root;
    for (var i = 1; i < g.length; i++) if (g[i].comb !== ' ' && g[i].comb !== '>') return root;
    var e = doc.getElementById(g[0].id);
    if (!e) return null;
    if (root.nodeType !== 9 && root !== e && !contains(root, e)) return null;
    return e;
  }
  /* for a document-wide query whose chain uses only descendant/child
   * combinators and starts with a selective compound (class or
   * attribute), the matches lie inside elements matching that first
   * compound: find those natively first.  None means no match at all,
   * which is what element pollers (waitForElement) see on almost every
   * tick; a few means only their subtrees are searched. */
  function anchorRoots(root, g) {
    if (root.nodeType !== 9 || g.length < 2) return null;
    var c0 = g[0];
    if (!c0.cls.length && !c0.attrs.length) return null;
    for (var i = 1; i < g.length; i++) if (g[i].comb !== ' ' && g[i].comb !== '>') return null;
    var a = candidates(root, c0), kept = [];
    for (i = 0; i < a.length; i++) {
      if (!matchCompound(a[i], c0)) continue;
      /* document order: skip anchors nested in the previous kept one */
      if (kept.length && contains(kept[kept.length - 1], a[i])) continue;
      kept.push(a[i]);
      if (kept.length > 16) return null;
    }
    return kept;
  }
  /* true when some class the chain needs is on no element at all (exact,
   * from libdom's live class counts): no walk needed */
  function classAbsent(g) {
    if (typeof win.__nsclasslive !== 'function') return false;
    for (var i = 0; i < g.length; i++)
      for (var j = 0; j < g[i].cls.length; j++)
        if (win.__nsclasslive(g[i].cls[j]) === 0) return true;
    return false;
  }
  function chainMatches(root, g, limit) {
    if (classAbsent(g)) return [];
    var r = narrowRoot(root, g), out = [];
    if (r === null) return out;
    if (isSimple(g)) return candidates(r, g[0], limit);
    var anchors = anchorRoots(r, g);
    if (anchors) {
      for (var j = 0; j < anchors.length; j++) {
        var ac = candidates(anchors[j], g[g.length - 1]);
        for (var i2 = 0; i2 < ac.length; i2++)
          if (matchChain(ac[i2], g, g.length - 1)) { out.push(ac[i2]); if (limit && out.length >= limit) return out; }
      }
      return out;
    }
    var cand = candidates(r, g[g.length - 1]);
    for (var i = 0; i < cand.length; i++)
      if (matchChain(cand[i], g, g.length - 1)) { out.push(cand[i]); if (limit && out.length >= limit) break; }
    return out;
  }
  /* document order of nodes, using cached parents */
  function docPath(n) {
    var p = [];
    while (n) {
      var i = 0, s = n.previousSibling;
      while (s) { i++; s = s.previousSibling; }
      p.unshift(i);
      var up = Q_PARENT && Q_PARENT.has(n) ? Q_PARENT.get(n) : n.parentNode;
      n = up && up.nodeType !== 9 ? up : null;
    }
    return p;
  }
  function sortDocOrder(arr) {
    if (arr.length < 2) return arr;
    var keyed = arr.map(function (n) { return { n: n, p: docPath(n) }; });
    keyed.sort(function (a, b) {
      for (var i = 0; i < a.p.length && i < b.p.length; i++) if (a.p[i] !== b.p[i]) return a.p[i] - b.p[i];
      return a.p.length - b.p.length;
    });
    return keyed.map(function (k) { return k.n; });
  }
  function isSimple(g) {
    var c = g[0];
    return g.length === 1 && c.cls.length <= 1 && !c.attrs.length && !c.pseudos.length;
  }
  /* document-level query results, valid while the page's mutation counter
   * (__nsmut: insertions, removals, attribute changes) is unchanged.
   * Element pollers (waitForElement) repeat the same query every few ms;
   * on a big page each walk costs milliseconds.  Selectors with state
   * pseudo-classes (not reflected in the DOM) are never cached. */
  var QC = null, QC_DOC = null, QC_GEN = -1;
  var QC_STATE = /:(checked|disabled|enabled|focus|hover|active|target|visited|indeterminate|default|required|optional|valid|invalid|read-|placeholder|fullscreen|in-range|out-of-|user-)/;
  function qcGet(root, key) {
    if (root.nodeType !== 9 || typeof win.__nsmut !== 'function') return undefined;
    var g = win.__nsmut(root);
    if (g === undefined) return undefined;
    if (QC_DOC !== root || QC_GEN !== g) { QC = new Map(); QC_DOC = root; QC_GEN = g; }
    return QC.get(key);
  }
  function qcPut(root, key, v) {
    if (QC !== null && QC_DOC === root && QC.size < 256) QC.set(key, v);
  }
  function qsa(root, sel) {
    if (Q_MATCH) return qsa0(root, sel);
    sel = String(sel);
    var cacheable = !QC_STATE.test(sel), key = 'A' + sel, hit;
    if (cacheable && (hit = qcGet(root, key)) !== undefined) return hit.slice();
    qBegin();
    var r;
    try { r = qsa0(root, sel); } finally { qEnd(); }
    if (cacheable) qcPut(root, key, r.slice());
    return r;
  }
  function qsa0(root, sel) {
    var groups = compile(sel), i, k;
    Q_SCOPE = root;
    /* fast path: plain #id */
    if (groups.length === 1 && groups[0].length === 1 && groups[0][0].id && !groups[0][0].tag &&
        !groups[0][0].cls.length && !groups[0][0].attrs.length && !groups[0][0].pseudos.length && doc.getElementById && docRooted(root)) {
      var e = doc.getElementById(groups[0][0].id), o = [];
      if (e && (root.nodeType === 9 || (root !== e && contains(root, e)))) o.push(e);
      return o;
    }
    var nq = nativeQuery(root, groups, 0);
    if (nq !== undefined) return nq;
    if (groups.length === 1) return chainMatches(root, groups[0], 0);
    var seen = new Set(), all = [], nonEmpty = 0;
    for (k = 0; k < groups.length; k++) {
      if (!groups[k].length) continue;
      var r = chainMatches(root, groups[k], 0);
      if (r.length) nonEmpty++;
      for (i = 0; i < r.length; i++) if (!seen.has(r[i])) { seen.add(r[i]); all.push(r[i]); }
    }
    return nonEmpty > 1 ? sortDocOrder(all) : all;
  }
  function qs(root, sel) {
    if (Q_MATCH) return qs0(root, sel);
    sel = String(sel);
    var cacheable = !QC_STATE.test(sel), key = 'S' + sel, hit;
    if (cacheable && (hit = qcGet(root, key)) !== undefined) return hit;
    qBegin();
    var r;
    try { r = qs0(root, sel); } finally { qEnd(); }
    if (cacheable) qcPut(root, key, r);
    return r;
  }
  function qs0(root, sel) {
    var groups = compile(sel);
    Q_SCOPE = root;
    var nq = nativeQuery(root, groups, 1);
    if (nq !== undefined) return nq[0] || null;
    if (groups.length === 1) return chainMatches(root, groups[0], 1)[0] || null;
    var r = qsa0(root, sel);
    return r.length ? r[0] : null;
  }
  function contains(a, b) { while (b) { if (b === a) return true; b = b.parentNode; } return false; }
  function nodeList(arr) {
    arr.item = function (i) { return this[i] || null; };
    return arr;
  }
  function byClass(root, want) {
    if (!want.length) return [];
    if (typeof win.__nsclasslive === 'function')
      for (var w = 0; w < want.length; w++) if (win.__nsclasslive(want[w]) === 0) return [];
    var cand = candidates(root, { tag: null, id: null, cls: [want[0]], attrs: [], pseudos: [] });
    if (want.length === 1) return cand;
    return cand.filter(function (el) { for (var i = 1; i < want.length; i++) if (!hasClass(el, want[i])) return false; return true; });
  }
  /* getElementsByClassName and children: live collections, as the DOM has it.  Scripts
   * empty one with "while (l.length) l[0].remove()" (the focus trap of
   * GitHub's menus), which never ended on a list that stayed as it was.
   * Looked up again only when the page has changed since. */
  var LIVE = {
    _a: function (t) {
      var g = typeof win.__nsmut === 'function' ? win.__nsmut(t._root) : undefined;
      if (t._l === null || g === undefined || g !== t._g) { t._l = t._f(t._root, t._want); t._g = g; }
      return t._l;
    },
    get: function (t, k) {
      if (k === 'length') return LIVE._a(t).length;
      if (typeof k === 'string') {
        var c = k.charCodeAt(0);
        if (c >= 48 && c <= 57 && /^\d+$/.test(k)) return LIVE._a(t)[k];
        if (k === 'item') return function (i) { return LIVE._a(t)[i >>> 0] || null; };
        if (k === 'namedItem') return function (n) { return LIVE._n(t, String(n)); };
        if (k in t.__proto__) return t.__proto__[k];
        return k === 'then' || k === 'toJSON' || k === '' ? undefined : LIVE._n(t, k) || undefined;
      }
      if (k === Symbol.iterator) return function () { var i = 0; return { next: function () { var a = LIVE._a(t); return i < a.length ? { value: a[i++], done: false } : { value: undefined, done: true }; } }; };
      return t.__proto__[k];
    },
    _n: function (t, n) {
      var a = LIVE._a(t);
      if (n !== '') for (var i = 0; i < a.length; i++) if (a[i].id === n || a[i].getAttribute('name') === n) return a[i];
      return null;
    },
    has: function (t, k) {
      if (typeof k === 'string' && /^\d+$/.test(k)) return +k < LIVE._a(t).length;
      return k === 'length' || k === 'item' || k === 'namedItem' || k in t.__proto__;
    },
    set: function () { return true; },
    ownKeys: function (t) { return LIVE._a(t).map(function (e, i) { return String(i); }); },
    getOwnPropertyDescriptor: function (t, k) {
      var e = typeof k === 'string' && /^\d+$/.test(k) ? LIVE._a(t)[k] : undefined;
      return e ? { value: e, enumerable: true, configurable: true, writable: false } : undefined;
    },
    getPrototypeOf: function (t) { return t.__proto__; }
  };
  function liveClass(root, want) { return liveList(root, byClass, want); }
  function liveList(root, f, want) {
    var t = Object.create(null);
    t._root = root; t._f = f; t._want = want; t._l = null; t._g = undefined;
    t.__proto__ = win.HTMLCollection ? win.HTMLCollection.prototype : Object.prototype;
    return new Proxy(t, LIVE);
  }
  [EP, DP].forEach(function (P) {
    if (!P) return;
    force(P, 'querySelector', function (s) { return qs(this, s); });
    force(P, 'querySelectorAll', function (s) { return nodeList(qsa(this, s)); });
    force(P, 'getElementsByClassName', function (c) { return liveClass(this, String(c).trim().split(/\s+/).filter(Boolean)); });
  });
  if (EP) {
    force(EP, 'matches', function (s) { return matches(this, s); });
    def(EP, 'webkitMatchesSelector', function (s) { return matches(this, s); });
    force(EP, 'closest', function (s) {
      var sp = specOf(compile(s));
      if (sp !== null && !sp.p) { var r = win.__nsclosest(this, sp.s); if (r !== undefined) return r; }
      for (var e = this; e && e.nodeType === 1; e = e.parentNode) if (matches(e, s)) return e; return null;
    });
    forceGetter(protoWith(doc.documentElement, 'dataset') || EP, 'dataset', function () {
      var el = this;
      function attr(k) { return 'data-' + String(k).replace(/[A-Z]/g, function (m) { return '-' + m.toLowerCase(); }); }
      return new Proxy({}, {
        get: function (t, k) { if (typeof k !== 'string') return undefined; var v = el.getAttribute(attr(k)); return v === null ? undefined : v; },
        set: function (t, k, v) { el.setAttribute(attr(k), String(v)); return true; },
        has: function (t, k) { return el.getAttribute(attr(k)) !== null; },
        deleteProperty: function (t, k) { el.removeAttribute(attr(k)); return true; }
      });
    });
    /* geometry from the current layout (__nsrect/__nsoffset/__nsview);
     * an element without a box (display: none, not inserted, or not laid
     * out yet) measures 0 */
    var R = typeof win.__nsrect === 'function', VIEW0 = [1024, 680, 0, 0, 1024, 680];
    function view(fresh) { var v = typeof win.__nsview === 'function' ? win.__nsview(doc, fresh) : null; return v || VIEW0; }
    /* an element not laid out yet (the page still parsing, or just
     * inserted) is placed by estimate, as browsers would lay it out:
     * under its last laid out earlier sibling in its nearest laid out
     * ancestor, a block as wide as that ancestor's content; display:none
     * (itself or an ancestor not laid out) still measures nothing.
     * Only when the page could not be laid out for the script, as __nsrect
     * does within a time limit */
    var EST = new WeakMap(), BLOCKY = /^(block|flex|grid|list-item|table|flow-root)$/;
    /* before the style sheets are in, computed styles are not to be
     * trusted (a div reports inline): go by the tag and inline style */
    var BLOCKTAG = /^(ADDRESS|ARTICLE|ASIDE|BLOCKQUOTE|BODY|DD|DETAILS|DIALOG|DIV|DL|DT|FIELDSET|FIGCAPTION|FIGURE|FOOTER|FORM|H[1-6]|HEADER|HGROUP|HR|HTML|LI|MAIN|MENU|NAV|OL|P|PRE|SECTION|SUMMARY|TABLE|UL)$/;
    var NOSHOW = /^(HEAD|SCRIPT|STYLE|TEMPLATE|TITLE|META|LINK|NOSCRIPT)$/;
    function styled() {
      try { var cs = win.getComputedStyle(doc.documentElement); return !!cs && cs.display === 'block'; } catch (x) { return false; }
    }
    function dispOf(e, st) {
      if (st) { try { var cs = win.getComputedStyle(e); if (cs) return cs.display; } catch (x) {} }
      if (e.hasAttribute && e.hasAttribute('hidden')) return 'none';
      var d = e.style && e.style.display;
      if (d) return d;
      return NOSHOW.test(e.tagName) ? 'none' : BLOCKTAG.test(e.tagName) ? 'block' : 'inline';
    }
    /* is it as wide as its contents: an item of a flex row with nothing
     * else to go by (not "flex: 1")? Google's bar measures its logo so and
     * keeps the answer as a min-width; the page's width pushed all else off
     * the screen. (Styles cost time before the first layout: not for long) */
    var fitSpent = 0;
    function fits(el) {
      var p = el.parentElement, t = Date.now(), r = false, cs, ps;
      if (!p || fitSpent > 150) return false;
      try {
        ps = win.getComputedStyle(p);
        if (/^(inline-)?flex$/.test(ps.display) && !/^column/.test(ps.flexDirection)) {
          cs = win.getComputedStyle(el);
          r = /^(auto|content)?$/.test(cs.flexBasis || '') && !/[\d.]+%/.test((el.style && el.style.width) || '') &&
            (!(parseFloat(cs.flexGrow) > 0) || p.childElementCount > 1);
        }
      } catch (x) {}
      fitSpent += Date.now() - t;
      return r;
    }
    function est(el) {
      if (!el || el.nodeType !== 1 || !el.isConnected) return null;
      var now = Date.now(), c = EST.get(el);
      if (c && now - c.t < 200) return c.v;
      var v = null, top = el, a = null, e, n = 0, st = false, d0 = null;
      for (e = el; e && e.nodeType === 1; e = e.parentNode) {
        if (e !== el && (a = win.__nsrect(e))) break;
        var d = dispOf(e, st);
        if (e === el) d0 = d;
        if (++n > 12 || d === 'none') { a = null; e = null; break; }
        top = e;
      }
      if (e !== null) {
        var blocky = BLOCKY.test(d0);
        var x, y, w;
        if (a) {
          x = a[0] + a[4]; y = a[1] + a[5]; w = a[2] - a[4] - a[6];
          for (var p = top.previousSibling; p; p = p.previousSibling) {
            var pr = p.nodeType === 1 ? win.__nsrect(p) : null;
            if (pr) { y = pr[1] + pr[3]; break; }
          }
        } else {
          var vw = view(); x = -vw[2]; y = -vw[3]; w = vw[0];
        }
        if (!blocky) w = 0;
        var h = 0, sw = el.style && /^[\d.]+px$/.test(el.style.width) ? parseFloat(el.style.width) : -1;
        if (sw >= 0 && (blocky || /inline-|^inline-block/.test(d0))) w = sw;
        if (el.style && /^[\d.]+px$/.test(el.style.height)) h = parseFloat(el.style.height);
        if (blocky && sw < 0 && w > 0 && !win.__nsrect(doc.documentElement) && fits(el)) { w = 0; againLater(); }
        v = [x, y, w, h, 0, 0, 0, 0, w, h, blocky ? 0 : 1];
      }
      EST.set(el, { t: now, v: v });
      return v;
    }
    function rect(el) {
      if (!R) return null;
      /* (true: with the changes made so far laid out) */
      var a = win.__nsrect(el, true);
      if (a === false) return null; /* (known not to be displayed) */
      /* (only before the first layout: after it, an element without a
       * box is almost always display:none, and checking cost too much) */
      return a || (win.__nsrect(doc.documentElement) ? null : est(el));
    }
    /* how much an element contains cannot be estimated. A script that asked
     * before the first layout (does this menu fit?) is told once there is
     * one, by the event such scripts listen for to measure again */
    var askedEarly = false;
    function contentRect(el) {
      var a = rect(el);
      if (a && !win.__nsrect(doc.documentElement)) againLater();
      return a;
    }
    function againLater() {
      if (askedEarly) return;
      askedEarly = true;
      var tries = 0, wait = function () {
        if (win.__nsrect(doc.documentElement)) {
          try { win.dispatchEvent(new win.Event('resize')); } catch (x) {}
        } else if (++tries < 300) setTimeout(wait, 100);
      };
      setTimeout(wait, 50);
    }
    /* elementFromPoint: the tap hit test on the current layout */
    if (DP && typeof win.__nselementFromPoint === 'function') {
      def(DP, 'elementFromPoint', function (x, y) {
        x = +x; y = +y;
        var v = view();
        if (!(x >= 0 && y >= 0 && x < v[0] && y < v[1])) return null;
        var hit = win.__nselementFromPoint(this, x, y);
        return (hit && retarget(hit, this)) || this.documentElement || null;
      });
      def(DP, 'elementsFromPoint', function (x, y) {
        var out = [];
        for (var e = this.elementFromPoint(x, y); e && e.nodeType === 1; e = e.parentNode) out.push(e);
        return out;
      });
    }
    function DOMRectRO(x, y, w, h) {
      this.x = x; this.y = y; this.width = w; this.height = h;
      this.left = w < 0 ? x + w : x; this.right = w < 0 ? x : x + w;
      this.top = h < 0 ? y + h : y; this.bottom = h < 0 ? y : y + h;
    }
    DOMRectRO.prototype.toJSON = function () { return { x: this.x, y: this.y, width: this.width, height: this.height, top: this.top, right: this.right, bottom: this.bottom, left: this.left }; };
    if (typeof win.DOMRect !== 'function' || !win.DOMRect.fromRect) {
      var DOMRect = function DOMRect(x, y, w, h) { DOMRectRO.call(this, +x || 0, +y || 0, +w || 0, +h || 0); };
      DOMRect.prototype = DOMRectRO.prototype;
      DOMRect.fromRect = function (o) { o = o || {}; return new DOMRect(o.x, o.y, o.width, o.height); };
      force(win, 'DOMRect', DOMRect);
      force(win, 'DOMRectReadOnly', DOMRect);
    }
    function isRoot(el) { return el === doc.documentElement || (el === doc.body && doc.compatMode === 'BackCompat'); }
    force(EP, 'getBoundingClientRect', function () {
      READ(this);
      var a = rect(this);
      return a ? new DOMRectRO(a[0], a[1], a[2], a[3]) : new DOMRectRO(0, 0, 0, 0);
    });
    force(EP, 'getClientRects', function () {
      var a = rect(this);
      var l = a ? [new DOMRectRO(a[0], a[1], a[2], a[3])] : [];
      l.item = function (i) { return l[i] || null; };
      return l;
    });
    force(EP, 'scrollIntoView', function (arg) {
      var a = rect(this), v = view();
      if (!a || !win.__nsscrollto) return;
      /* what scrolls around it first, from the inside out */
      var how = arg === false ? 'end' : (arg && arg.block) || 'start', side = (arg && arg.inline) || 'nearest';
      var need = function (p0, p1, e0, e1, h) {
        if (h === 'start') return e0 - p0;
        if (h === 'end') return e1 - p1;
        if (h === 'center') return (e0 + e1 - p0 - p1) / 2;
        return e0 < p0 && e1 > p1 ? 0 : e0 < p0 || e1 - e0 > p1 - p0 ? e0 - p0 : e1 > p1 ? e1 - p1 : 0;
      };
      /* (what is fixed to the screen moves with neither the page nor the
       * boxes its element is in: Spotify's player bar) */
      var fixed = function (e) { return win.getComputedStyle(e).position === 'fixed'; }, stay = fixed(this);
      for (var up = this.parentElement; !stay && up && !winScrolls(up); up = up.parentElement) {
        stay = fixed(up);
        var at = elScroll(up), b;
        if (!at || !(b = rect(up))) continue;
        var dy = need(b[1] + b[5], b[1] + b[3] - b[7], a[1], a[1] + a[3], how), dx = need(b[0] + b[4], b[0] + b[2] - b[6], a[0], a[0] + a[2], side);
        if (dx || dy) { elScroll(up, at[0] + dx, at[1] + dy); a = rect(this) || a; }
      }
      if (stay) return;
      if (how === 'nearest') {
        var ny = need(0, v[1], a[1], a[1] + a[3], how);
        if (ny) win.__nsscrollto(doc, v[2], Math.max(0, v[3] + ny));
        return;
      }
      var top = arg === false || (arg && arg.block === 'end') ? a[1] + a[3] - v[1] : arg && arg.block === 'center' ? a[1] + a[3] / 2 - v[1] / 2 : a[1];
      win.__nsscrollto(doc, v[2], Math.max(0, v[3] + top));
    });
    var READ = function () {};   /* (a layout read of an element: see CSS transition events) */
  function forceGet(obj, name, get, set) { Object.defineProperty(obj, name, { configurable: true, get: nm(get, 'get ' + name), set: set && nm(set, 'set ' + name) }); }
    forceGet(EP, 'offsetWidth', function () { READ(this); var a = rect(this); return a ? a[2] : 0; });
    forceGet(EP, 'offsetHeight', function () { READ(this); var a = rect(this); return a ? a[3] : 0; });
    forceGet(EP, 'offsetParent', function () { var o = R && win.__nsoffset(this, true); return o ? o[0] : null; });
    forceGet(EP, 'offsetLeft', function () { var o = R && win.__nsoffset(this, true); return o ? o[1] : 0; });
    forceGet(EP, 'offsetTop', function () { var o = R && win.__nsoffset(this, true); return o ? o[2] : 0; });
    forceGet(EP, 'clientWidth', function () {
      if (isRoot(this)) return view()[0];
      var a = rect(this); return a && !a[10] ? a[2] - a[4] - a[6] : 0;
    });
    forceGet(EP, 'clientHeight', function () {
      if (isRoot(this)) return view()[1];
      var a = rect(this); return a && !a[10] ? a[3] - a[5] - a[7] : 0;
    });
    forceGet(EP, 'clientLeft', function () { var a = rect(this); return a ? a[4] : 0; });
    forceGet(EP, 'clientTop', function () { var a = rect(this); return a ? a[5] : 0; });
    forceGet(EP, 'scrollWidth', function () {
      if (isRoot(this)) { var v = view(true); return Math.max(v[0], v[4]); }
      var a = contentRect(this); return a ? a[8] : 0;
    });
    forceGet(EP, 'scrollHeight', function () {
      if (isRoot(this)) { var v = view(true); return Math.max(v[1], v[5]); }
      var a = contentRect(this); return a ? a[9] : 0;
    });
    /* an element that scrolls does so for real; for others (and before the
     * first layout) what was set is remembered */
    function elScroll(el, x, y) { return typeof win.__nselscroll === 'function' && el.isConnected ? win.__nselscroll(el, x, y) : null; }
    function winScrolls(el) { return isRoot(el) || el === doc.body; }
    forceGet(EP, 'scrollTop', function () { if (winScrolls(this)) return view()[3]; var p = elScroll(this); return p ? p[1] : (this.__nsST || 0); },
      function (y) { y = +y || 0; if (winScrolls(this)) win.scrollTo(win.scrollX, y); else if (!elScroll(this, undefined, y)) this.__nsST = y; });
    forceGet(EP, 'scrollLeft', function () { if (winScrolls(this)) return view()[2]; var p = elScroll(this); return p ? p[0] : (this.__nsSL || 0); },
      function (x) { x = +x || 0; if (winScrolls(this)) win.scrollTo(x, win.scrollY); else if (!elScroll(this, x, undefined)) this.__nsSL = x; });
    force(EP, 'scrollTo', function (x, y) {
      if (x && typeof x === 'object') { y = x.top; x = x.left; }
      if (winScrolls(this)) win.scrollTo(x === undefined ? win.scrollX : x, y === undefined ? win.scrollY : y);
      else if (x !== undefined || y !== undefined) elScroll(this, x === undefined ? x : +x || 0, y === undefined ? y : +y || 0);
    });
    force(EP, 'scroll', EP.scrollTo);
    force(EP, 'scrollBy', function (x, y) {
      if (x && typeof x === 'object') { y = x.top; x = x.left; }
      if (winScrolls(this)) { win.scrollBy(x, y); return; }
      var p = elScroll(this);
      if (p) elScroll(this, p[0] + (+x || 0), p[1] + (+y || 0));
    });
    /* the window */
    forceGet(win, 'innerWidth', function () { return view()[0]; });
    forceGet(win, 'innerHeight', function () { return view()[1]; });
    forceGet(win, 'outerWidth', function () { return view()[0]; });
    forceGet(win, 'outerHeight', function () { return view()[1]; });
    forceGet(win, 'scrollX', function () { return view()[2]; });
    forceGet(win, 'scrollY', function () { return view()[3]; });
    forceGet(win, 'pageXOffset', function () { return view()[2]; });
    forceGet(win, 'pageYOffset', function () { return view()[3]; });
    if (win.__nsscrollto) {
      force(win, 'scrollTo', function (x, y) {
        if (x && typeof x === 'object') { y = x.top; x = x.left; }
        var v = view();
        win.__nsscrollto(doc, x === undefined || isNaN(+x) ? v[2] : +x, y === undefined || isNaN(+y) ? v[3] : +y);
      });
      force(win, 'scroll', win.scrollTo);
      force(win, 'scrollBy', function (x, y) {
        if (x && typeof x === 'object') { y = x.top; x = x.left; }
        var v = view();
        win.__nsscrollto(doc, v[2] + (+x || 0), v[3] + (+y || 0));
      });
    }
    /* focus: the element becomes document.activeElement and gets
     * focus/focusin (a text control the caret and keys too, when a user
     * action asked); blur gives focus back to the body */
    function focusable(el) {
      if (!el || el.nodeType !== 1 || !el.isConnected) return false;
      var t = el.nodeName.toLowerCase();
      if (el.disabled && /^(input|select|textarea|button|fieldset)$/.test(t)) return false;
      if (t === 'input') return (el.getAttribute('type') || '').toLowerCase() !== 'hidden';
      if (/^(select|textarea|button|iframe|summary)$/.test(t)) return true;
      if ((t === 'a' || t === 'area') && el.hasAttribute('href')) return true;
      if ((t === 'audio' || t === 'video') && el.hasAttribute('controls')) return true;
      if (el.hasAttribute('tabindex')) return true;
      var ce = el.getAttribute('contenteditable');
      return ce !== null && ce !== 'false';
    }
    /* (HTMLElement has its own, unimplemented ones) */
    var FOP = protoWith(doc.createElement('div'), 'focus') || EP;
    force(FOP, 'focus', function () {
      if (typeof win.__nsfocus === 'function' && focusable(this)) win.__nsfocus(this, true);
    });
    force(FOP, 'blur', function () {
      if (typeof win.__nsfocus === 'function') win.__nsfocus(this, false);
    });
    getter(EP, 'isConnected', function () { return connected(this); });
    /* innerText: the text as rendered, more or less (ns_web.c) */
    if (!('innerText' in EP)) {
      var innerTextOf = function (el) { return !connected(el) ? el.textContent : win.__nsinnertext(el, String(el.nodeName).toUpperCase() === 'PRE'); };
      var setInnerText = function (v) {
        v = v == null ? '' : String(v);
        while (this.firstChild) this.removeChild(this.firstChild);
        var parts = v.split(/\r\n|\r|\n/);
        for (var i = 0; i < parts.length; i++) {
          if (i) this.appendChild(doc.createElement('br'));
          if (parts[i]) this.appendChild(doc.createTextNode(parts[i]));
        }
      };
      Object.defineProperty(EP, 'innerText', { configurable: true, enumerable: true, get: function () { return innerTextOf(this); }, set: setInnerText });
      Object.defineProperty(EP, 'outerText', { configurable: true, enumerable: true, get: function () { return innerTextOf(this); },
        set: function (v) { var p = this.parentNode; if (!p) return; var t = doc.createTextNode(v == null ? '' : String(v)); p.replaceChild(t, this); } });
    }
  }
  /* getRootNode: the document, a shadow root, or the top of a detached
   * subtree; { composed: true } goes on from shadow roots */
  (function () {
    var NP = win.Node && win.Node.prototype;
    var getRoot = function (o) {
      for (var n = this; ;) {
        while (n.parentNode) n = n.parentNode;
        if (!(o && o.composed && n.nodeType === 11 && n.host)) return n;
        n = n.host;
      }
    };
    if (NP && typeof NP.getRootNode !== 'function') def(NP, 'getRootNode', getRoot);
    else if (EP && typeof EP.getRootNode !== 'function') def(EP, 'getRootNode', getRoot);
  })();
  if (DP) {
    getter(DP, 'visibilityState', function () { return 'visible'; });
    def(DP, 'hidden', false);
    force(DP, 'hasFocus', function () { return true; });
  }

  /* ---------------- DOM methods NetSurf declares but leaves empty ---------------- */
  var NP = doc && doc.documentElement ? protoWith(doc.documentElement, 'appendChild') : null;
  function toNode(v) { return v !== null && typeof v === 'object' && 'nodeType' in v ? v : doc.createTextNode(String(v)); }
  function frag(args) {
    if (args.length === 1) return toNode(args[0]);
    var f = doc.createDocumentFragment();
    for (var i = 0; i < args.length; i++) f.appendChild(toNode(args[i]));
    return f;
  }
  function elementsOf(node) {
    var r = elementChildren(node);
    r.item = function (i) { return this[i] || null; };
    r.namedItem = function (n) { for (var i = 0; i < this.length; i++) if (this[i].getAttribute('id') === n || this[i].getAttribute('name') === n) return this[i]; return null; };
    return r;
  }
  var childNodeMethods = {
    remove: function () { if (this.parentNode) this.parentNode.removeChild(this); },
    before: function () { var p = this.parentNode; if (p) p.insertBefore(frag(arguments), this); },
    after: function () { var p = this.parentNode; if (p) p.insertBefore(frag(arguments), this.nextSibling); },
    replaceWith: function () { var p = this.parentNode; if (p) p.replaceChild(frag(arguments), this); }
  };
  var parentNodeMethods = {
    append: function () { this.appendChild(frag(arguments)); },
    prepend: function () { this.insertBefore(frag(arguments), this.firstChild); },
    replaceChildren: function () { while (this.firstChild) this.removeChild(this.firstChild); if (arguments.length) this.appendChild(frag(arguments)); }
  };
  Object.keys(childNodeMethods).forEach(function (k) { def(NP, k, childNodeMethods[k]); force(EP, k, childNodeMethods[k]); });
  Object.keys(parentNodeMethods).forEach(function (k) { force(EP, k, parentNodeMethods[k]); force(DP, k, parentNodeMethods[k]); });
  var FP = doc && doc.createDocumentFragment ? protoWith(doc.createDocumentFragment(), 'querySelectorAll') : null;
  if (FP) {
    Object.keys(parentNodeMethods).forEach(function (k) { force(FP, k, parentNodeMethods[k]); });
    force(FP, 'querySelector', function (s) { return qs(this, s); });
    force(FP, 'querySelectorAll', function (s) { return nodeList(qsa(this, s)); });
    force(FP, 'getElementById', function (id) {
      var r = null; id = String(id);
      if (id) walk(this, function (el) { if (el.getAttribute('id') === id) { r = el; return true; } return false; });
      return r;
    });
    forceGetter(FP, 'children', function () { return liveList(this, elementsOf); });
    forceGetter(FP, 'firstElementChild', function () { for (var c = this.firstChild; c; c = c.nextSibling) if (c.nodeType === 1) return c; return null; });
    forceGetter(FP, 'lastElementChild', function () { for (var c = this.lastChild; c; c = c.previousSibling) if (c.nodeType === 1) return c; return null; });
    forceGetter(FP, 'childElementCount', function () { return elementChildren(this).length; });
  }
  var CDP = doc ? protoWith(doc.createTextNode(''), 'data') : null;
  if (CDP) Object.keys(childNodeMethods).forEach(function (k) { force(CDP, k, childNodeMethods[k]); });
  if (CDP) {
    Object.defineProperty(CDP, 'data', { configurable: true,
      get: function () { var v = this.nodeValue; return v === null || v === undefined ? '' : String(v); },
      set: function (v) { this.nodeValue = v === null ? '' : String(v); } });
    forceGetter(CDP, 'length', function () { return this.data.length; });
    force(CDP, 'appendData', function (d) { this.data = this.data + String(d); });
    force(CDP, 'insertData', function (o, d) { var t = this.data; this.data = t.slice(0, o) + String(d) + t.slice(o); });
    force(CDP, 'deleteData', function (o, n) { var t = this.data; this.data = t.slice(0, o) + t.slice(o + n); });
    force(CDP, 'replaceData', function (o, n, d) { var t = this.data; this.data = t.slice(0, o) + String(d) + t.slice(o + n); });
    force(CDP, 'substringData', function (o, n) { return this.data.substr(o, n); });
    var TXP = protoWith(doc.createTextNode(''), 'splitText');
    if (TXP) {
      forceGetter(TXP, 'wholeText', function () {
        var s = this.data, p;
        for (p = this.previousSibling; p && p.nodeType === 3; p = p.previousSibling) s = p.data + s;
        for (p = this.nextSibling; p && p.nodeType === 3; p = p.nextSibling) s += p.data;
        return s;
      });
      force(TXP, 'splitText', function (o) {
        var t = this.data, n = doc.createTextNode(t.slice(o));
        this.data = t.slice(0, o);
        if (this.parentNode) this.parentNode.insertBefore(n, this.nextSibling);
        return n;
      });
    }
  }
  function htmlNodes(html, ctx) {
    var t = doc.createElement(ctx && /^(table|tbody|thead|tfoot|tr|colgroup|select)$/i.test(ctx.nodeName) ? String(ctx.nodeName).toLowerCase() : 'div');
    t.innerHTML = html;
    var f = doc.createDocumentFragment();
    while (t.firstChild) f.appendChild(t.firstChild);
    return f;
  }
  if (EP) {
    forceGetter(EP, 'children', function () { return liveList(this, elementsOf); });
    /* <template>.content: the parser leaves template children in place;
     * move them into a fragment on first use, as browsers keep them */
    (function () {
      var tpl = doc.createElement('template');
      var owner = protoWith(tpl, 'content') || EP;
      var od = Object.getOwnPropertyDescriptor(owner, 'content');
      Object.defineProperty(owner, 'content', { configurable: true, get: function () {
        if (String(this.nodeName).toUpperCase() !== 'TEMPLATE')
          return od && od.get ? od.get.call(this) : (od ? od.value : undefined);
        var f = this.__tplContent;
        if (!f) {
          f = doc.createDocumentFragment();
          Object.defineProperty(this, '__tplContent', { value: f, configurable: true });
        }
        var kids = [];
        for (var k = this.firstChild; k; k = k.nextSibling) kids.push(k);
        /* new children (innerHTML set again) replace the content, as
         * browsers do: a reused parsing template would otherwise pile
         * every earlier result into the next */
        if (kids.length) while (f.firstChild) f.removeChild(f.firstChild);
        for (var i = 0; i < kids.length; i++) f.appendChild(kids[i]);
        return f;
      } });
    })();
    Object.defineProperty(EP, 'outerHTML', { configurable: true,
      get: function () { var d = doc.createElement('div'); d.appendChild(this.cloneNode(true)); return d.innerHTML; },
      set: function (v) { if (this.parentNode) { this.parentNode.insertBefore(htmlNodes(v), this); this.parentNode.removeChild(this); } } });
    force(EP, 'insertAdjacentHTML', function (pos, html) {
      var p = this.parentNode, f = htmlNodes(html, /^(beforebegin|afterend)$/i.test(pos) ? p : this);
      switch (String(pos).toLowerCase()) {
        case 'beforebegin': if (p) p.insertBefore(f, this); break;
        case 'afterbegin': this.insertBefore(f, this.firstChild); break;
        case 'beforeend': this.appendChild(f); break;
        case 'afterend': if (p) p.insertBefore(f, this.nextSibling); break;
      }
    });
    def(EP, 'insertAdjacentElement', function (pos, el) {
      var p = this.parentNode;
      switch (String(pos).toLowerCase()) {
        case 'beforebegin': if (p) p.insertBefore(el, this); break;
        case 'afterbegin': this.insertBefore(el, this.firstChild); break;
        case 'beforeend': this.appendChild(el); break;
        case 'afterend': if (p) p.insertBefore(el, this.nextSibling); break;
      }
      return el;
    });
    def(EP, 'insertAdjacentText', function (pos, t) { this.insertAdjacentElement(pos, doc.createTextNode(String(t))); });
    force(EP, 'hasAttributes', function () { return this.attributes ? this.attributes.length > 0 : false; });
    /* Attr: NetSurf's attribute nodes have nodeName/value only.  Their
     * prototype may be shared with other nodes: only nodeType 2 changes */
    (function () {
      var t = doc.createElement('div'); t.setAttribute('x', '1');
      var a = t.attributes && t.attributes.item(0), AP = a && Object.getPrototypeOf(a);
      if (!AP) return;
      function chain(k, fn) {
        var prev = null;
        for (var o = AP; o && !prev; o = Object.getPrototypeOf(o)) prev = Object.getOwnPropertyDescriptor(o, k);
        Object.defineProperty(AP, k, { configurable: true, enumerable: prev ? prev.enumerable : false,
          get: function () { if (this.nodeType === 2) return fn.call(this); return prev ? (prev.get ? prev.get.call(this) : prev.value) : undefined; },
          set: function (v) { if (this.nodeType === 2 && k === 'value') { this.nodeValue = String(v); return; } if (prev && prev.set) prev.set.call(this, v); } });
      }
      if (a.name !== 'x') chain('name', function () { return this.nodeName; });
      if (a.localName !== 'x') chain('localName', function () { var n = String(this.nodeName), i = n.indexOf(':'); return i < 0 ? n : n.slice(i + 1); });
      if (a.specified !== true) chain('specified', function () { return true; });
      if (a.value !== '1') chain('value', function () { return this.nodeValue; });
      if (a.ownerElement !== t) chain('ownerElement', function () { return win.__nsAttrOwner ? win.__nsAttrOwner(this) : null; });
    })();
    /* attribute nodes: NetSurf has these only as stubs that do nothing.
     * React 19 clears html, head and body with
     *   while (attributes.length) removeAttributeNode(attributes[0]) */
    (function () {
      function isAttr(a) { return a !== null && typeof a === 'object' && a.nodeType === 2; }
      function need(f, a) { if (!isAttr(a)) throw new TypeError("Failed to execute '" + f + "': parameter 1 is not of type 'Attr'."); }
      function get(el, n) {
        n = String(n);
        if (el.namespaceURI === 'http://www.w3.org/1999/xhtml') n = n.toLowerCase();
        return (el.attributes && el.attributes.getNamedItem(n)) || null;
      }
      function take(el, a) {
        if (a.ownerElement !== el) throw win.__nsDOMErr('NotFoundError');
        if (!win.__nsAttrRemove(el, a)) el.removeAttribute(a.name);
        return a;
      }
      function put(el, a) {
        var o = a.ownerElement, old;
        if (o === el) return a;
        if (o) throw win.__nsDOMErr('InUseAttributeError');
        old = el.attributes.getNamedItem(a.name) || null;
        if (old) el.removeAttribute(a.name);
        el.setAttribute(a.name, a.value);
        return old;
      }
      force(EP, 'getAttributeNode', function (n) { return get(this, n); });
      force(EP, 'getAttributeNodeNS', function (ns, n) { return get(this, n); });
      force(EP, 'removeAttributeNode', function (a) { need('removeAttributeNode', a); return take(this, a); });
      force(EP, 'setAttributeNode', function (a) { need('setAttributeNode', a); return put(this, a); });
      force(EP, 'setAttributeNodeNS', function (a) { need('setAttributeNodeNS', a); return put(this, a); });
      if (DP) {
        /* a real attribute node, taken off the element it was made on */
        force(DP, 'createAttribute', function (n) {
          var t = this.createElement('div');
          t.setAttribute(n, '');
          var a = t.attributes.item(0);
          t.removeAttribute(a.name);
          return a;
        });
        force(DP, 'createAttributeNS', function (ns, n) { return this.createAttribute(String(n).replace(/^.*:/, '')); });
      }
    })();
    def(EP, 'getAttributeNames', function () { var a = this.attributes, r = []; if (a) for (var i = 0; i < a.length; i++) r.push(a.item(i).nodeName); return r; });
    def(EP, 'toggleAttribute', function (n, f) {
      var has = this.hasAttribute(n);
      if (f === undefined) f = !has;
      if (f && !has) setA(this, n, ''); else if (!f && has) remA(this, n);
      return !!f;
    });
    force(EP, 'getAttributeNS', function (ns, n) { return this.getAttribute(n); });
    force(EP, 'setAttributeNS', function (ns, n, v) { setA(this, String(n).replace(/^.*:/, ''), v); });
    force(EP, 'removeAttributeNS', function (ns, n) { remA(this, n); });
    force(EP, 'hasAttributeNS', function (ns, n) { return this.hasAttribute(n); });
    getter(EP, 'childElementCount', function () { return elementChildren(this).length; });
  }
  if (DP) {
    var readyState = 'loading';
    forceGetter(DP, 'readyState', function () { return readyState; });
    forceGetter(DP, 'children', function () { return liveList(this, elementsOf); });
    forceGetter(DP, 'firstElementChild', function () { return this.documentElement; });
    forceGetter(DP, 'lastElementChild', function () { return this.documentElement; });
    forceGetter(DP, 'childElementCount', function () { return 1; });
    /* (a frame's document has the address of the frame) */
    var urlOf = function () {
      var el = this === doc ? null : win.__nsframeof && win.__nsframeof(this);
      return el ? win.__nsframeurl && win.__nsframeurl(el) || 'about:blank' : String(win.location.href);
    };
    forceGetter(DP, 'URL', urlOf);
    forceGetter(DP, 'documentURI', urlOf);
    /* the first <base href> in tree order; read on every URL resolution,
     * so cached until the DOM changes (and the cached element is checked
     * still to be in place, as removals from <head> do not count) */
    var baseCache = null;
    forceGetter(DP, 'baseURI', function () {
      var gen = typeof win.__nsgen === 'function' ? win.__nsgen(this) : undefined, c = baseCache;
      if (c && c.doc === this && gen !== undefined && c.gen === gen &&
          (!c.el || (c.el.isConnected && c.el.getAttribute('href') === c.href))) return c.val;
      var bs = this.getElementsByTagName('base'), el = null, href = null;
      for (var i = 0; i < bs.length; i++) { var h = bs[i].getAttribute('href'); if (h !== null) { el = bs[i]; href = h; break; } }
      var val = String(win.location.href);
      if (el) { try { val = new URL(href, val).href; } catch (e) { /* unusable: the document's own */ } }
      baseCache = { doc: this, gen: gen, el: el, href: href, val: val };
      return val;
    });
    forceGetter(DP, 'origin', function () { return new URL(String(win.location.href)).origin; });
    forceGetter(DP, 'domain', function () { return String(win.location.hostname); });
    forceGetter(DP, 'characterSet', function () { return 'UTF-8'; });
    forceGetter(DP, 'charset', function () { return 'UTF-8'; });
    forceGetter(DP, 'inputEncoding', function () { return 'UTF-8'; });
    forceGetter(DP, 'compatMode', function () { return win.__nsquirks && win.__nsquirks(this) === 2 ? 'BackCompat' : 'CSS1Compat'; });
    forceGetter(DP, 'contentType', function () { return 'text/html'; });
    /* a frame's: the page around it, of another site only which one */
    var referrer;
    forceGetter(DP, 'referrer', function () {
      if (this !== doc) return '';
      if (referrer !== undefined) return referrer;
      var i = typeof win.__nsframeinfo === 'function' ? win.__nsframeinfo() : [0], u;
      referrer = '';
      if (i[0] > 0 && /^https?:/.test(i[1])) {
        u = new win.URL(i[1]);
        if (!(u.protocol === 'https:' && win.location.protocol === 'http:'))
          referrer = u.origin === win.location.origin ? u.href.replace(/#.*/, '') : u.origin + '/';
      }
      return referrer;
    });
    forceGetter(DP, 'lastModified', function () { return new Date().toLocaleString(); });
    forceGetter(DP, 'defaultView', function () { return win; });
    forceGetter(DP, 'activeElement', function () {
      var a = typeof win.__nsactive === 'function' ? win.__nsactive() : null;
      if (a && a.ownerDocument === this && a.isConnected) return retarget(a, this);
      return this.body || this.documentElement;
    });
    forceGetter(DP, 'forms', function () { return this.getElementsByTagName('form'); });
    forceGetter(DP, 'images', function () { return this.getElementsByTagName('img'); });
    forceGetter(DP, 'scripts', function () { return this.getElementsByTagName('script'); });
    forceGetter(DP, 'links', function () { return nodeList(qsa(this, 'a[href],area[href]')); });
    forceGetter(DP, 'anchors', function () { return nodeList(qsa(this, 'a[name]')); });
    forceGetter(DP, 'embeds', function () { return this.getElementsByTagName('embed'); });
    forceGetter(DP, 'plugins', function () { return this.getElementsByTagName('embed'); });
    /* NetSurf runs scripts as the parser reaches them, so the last
     * script element in the tree is the one running now */
    /* the classic script running (set natively around each one), else null */
    forceGetter(DP, 'currentScript', function () { var s = win.__nsCurScript; return s && this === win.document ? s : null; });
    Object.defineProperty(DP, 'title', { configurable: true,
      get: function () { var t = this.getElementsByTagName('title').item(0); return t ? String(t.textContent).replace(/\s+/g, ' ').trim() : ''; },
      set: function (v) { var t = this.getElementsByTagName('title').item(0); if (!t && this.head) { t = this.createElement('title'); this.head.appendChild(t); } if (t) t.textContent = String(v); } });
    force(DP, 'createComment', function (data) {
      /* NetSurf cannot create comments directly: let the HTML parser */
      var t = this.createElement('div');
      t.innerHTML = 'a<!--x-->';
      var c = t.lastChild;
      if (c && c.nodeType === 8) {
        t.removeChild(c);
        try { c.nodeValue = data === undefined ? '' : String(data); } catch (e) { /* ignore */ }
        return c;
      }
      return this.createTextNode('');
    });
    (function () {
      var nativeNS = DP.createElementNS;
      /* XML Name production (ASCII-strict, non-ASCII allowed) */
      var NAME_RE = /^[A-Za-z_:\u00C0-\uFFFF][A-Za-z0-9_:.\-\u00B7\u00C0-\uFFFF]*$/;
      function badChar() { return win.__nsDOMErr('InvalidCharacterError'); }
      force(DP, 'createElementNS', function (ns, name) {
        name = String(name);
        if (!NAME_RE.test(name)) throw badChar();
        ns = ns === undefined || ns === null || ns === '' ? null : String(ns);
        var c = name.indexOf(':');
        if (c >= 0 && (c === 0 || c === name.length - 1 || name.indexOf(':', c + 1) >= 0 || ns === null ||
            (name.substring(0, c) === 'xml' && ns !== 'http://www.w3.org/XML/1998/namespace') ||
            ((name === 'xmlns' || name.substring(0, c) === 'xmlns') !== (ns === 'http://www.w3.org/2000/xmlns/'))))
          throw win.__nsDOMErr('NamespaceError');
        if (c < 0 && (name === 'xmlns') !== (ns === 'http://www.w3.org/2000/xmlns/')) throw win.__nsDOMErr('NamespaceError');
        if (ns === null || ns === 'http://www.w3.org/1999/xhtml')
          return c < 0 ? nativeCE.call(this, name) : nativeNS.call(this, 'http://www.w3.org/1999/xhtml', name);
        return nativeNS.call(this, ns, name);
      });
      var nativeCE = DP.createElement;
      /* createElement(name, options): NetSurf takes only the name */
      force(DP, 'createElement', function (name) {
        name = String(name);
        if (!NAME_RE.test(name)) throw badChar();
        return nativeCE.call(this, name);
      });
    })();
    force(DP, 'getElementsByName', function (n) { return nodeList(qsa(this, '[name="' + String(n).replace(/"/g, '\\"') + '"]')); });
    force(DP, 'importNode', function (n, deep) { n = n.cloneNode(!!deep); win.__nsadoptnode(this, n); return n; });
    force(DP, 'adoptNode', function (n) { if (n.nodeType === 9) throw win.__nsDOMErr('NotSupportedError'); if (n.parentNode) n.parentNode.removeChild(n); win.__nsadoptnode(this, n); return n; });
    force(DP, 'execCommand', function () { return false; });
    force(DP, 'queryCommandSupported', function () { return false; });
    /* document.open/write/close on a finished document (iframe documents
     * written by script): writes are collected and parsed as a whole new
     * document at close() (or the next microtask if close never comes).
     * While NetSurf is still parsing, write goes to its parser.  Writes to
     * the page's own finished document without open() are ignored, as
     * browsers do for async scripts. */
    (function () {
      var nWrite = DP.write, nWriteln = DP.writeln, open = new WeakMap();
      function parsing(d) { return !!(win.__nsparsing && win.__nsparsing(d)); }
      function flush(d) {
        var st = open.get(d);
        if (!st || !win.__nsdocwrite) return;
        win.__nsdocwrite(d, st.buf);
        st.done = st.buf.length;
      }
      function begin(d) {
        var st = { buf: '', done: -1, q: false };
        open.set(d, st);
        return st;
      }
      function add(d, s, args, nat) {
        var st = open.get(d);
        if (!st) {
          if (parsing(d) || !win.__nsdocwrite) return nat && nat.apply(d, args);
          if (d === doc) return;
          st = begin(d);
        }
        st.buf += s;
        if (!st.q) { st.q = true; Promise.resolve().then(function () { st.q = false; if (open.get(d) === st && st.done !== st.buf.length) flush(d); }); }
      }
      force(DP, 'open', function () {
        if (parsing(this)) return this;
        begin(this);
        return this;
      });
      force(DP, 'close', function () {
        var st = open.get(this);
        if (!st) return;
        if (st.done !== st.buf.length) flush(this);
        open.delete(this);
      });
      force(DP, 'write', function () {
        var s = Array.prototype.map.call(arguments, String).join('');
        return add(this, s, arguments, nWrite);
      });
      force(DP, 'writeln', function () {
        var s = Array.prototype.map.call(arguments, String).join('') + '\n';
        return add(this, s, arguments, nWriteln);
      });
    })();
    /* ---- DOM traversal (NodeIterator, TreeWalker) and Range, per the DOM
     * standard; live objects follow mutations made through the wrapped
     * Node / CharacterData methods below ---- */
    (function () {
      function domErr(name) { return new win.DOMException('Failed to execute DOM operation: ' + name, name); }
      function nlen(n) { var t = n.nodeType; return t === 3 || t === 4 || t === 7 || t === 8 ? (n.data !== undefined ? String(n.data) : String(n.nodeValue || '')).length : n.childNodes.length; }
      var nIdx = typeof win.__nsidx === 'function' ? win.__nsidx : null, nIncl = typeof win.__nsincl === 'function' ? win.__nsincl : null;
      function idx(n) { if (nIdx) return nIdx(n); var i = 0; while ((n = n.previousSibling)) i++; return i; }
      function rootOf(n) { while (n.parentNode) n = n.parentNode; return n; }
      function incl(a, n) { if (a === n) return true; if (nIncl) return nIncl(a, n); while (n) { if (n === a) return true; n = n.parentNode; } return false; }
      function chain(n) { var c = []; while (n) { c.unshift(n); n = n.parentNode; } return c; }
      /* -1 if a precedes b in tree order, 1 if follows, 0 same */
      function order(a, b) {
        if (a === b) return 0;
        var ca = chain(a), cb = chain(b), i = 0;
        while (i < ca.length && i < cb.length && ca[i] === cb[i]) i++;
        if (i === ca.length) return -1;  /* a is an ancestor of b */
        if (i === cb.length) return 1;
        for (var s = ca[i]; s; s = s.nextSibling) if (s === cb[i]) return -1;
        return 1;
      }
      function cmpPt(na, oa, nb, ob) {
        if (na === nb) return oa === ob ? 0 : oa < ob ? -1 : 1;
        if (order(na, nb) > 0) return -cmpPt(nb, ob, na, oa);
        if (incl(na, nb)) {
          var c = nb;
          while (c.parentNode !== na) c = c.parentNode;
          if (idx(c) < oa) return 1;
        }
        return -1;
      }
      function following(n, root) {
        if (n.firstChild) return n.firstChild;
        for (; n && n !== root; n = n.parentNode) if (n.nextSibling) return n.nextSibling;
        return null;
      }
      function preceding(n, root) {
        if (n === root) return null;
        var p = n.previousSibling;
        if (!p) return n.parentNode;
        while (p.lastChild) p = p.lastChild;
        return p;
      }
      /* live iterators and ranges, held weakly where the engine can
       * (refcounting frees one as soon as the page drops it); otherwise
       * the most recent 64 */
      var WR = typeof WeakRef === 'function' ? WeakRef : null;
      var refs = [], live = [];
      function track(o) {
        refs.push(WR ? new WR(o) : o);
        if (refs.length > 64) refs.shift();
      }
      function untrack(o) {
        for (var i = 0; i < refs.length; i++) if ((WR ? refs[i].deref() : refs[i]) === o) { refs.splice(i, 1); return; }
      }
      /* the objects still alive, pruning the dead */
      function liveNow() {
        if (!refs.length) return (live = []);
        if (!WR) return (live = refs);
        var out = [], keep = [];
        for (var i = 0; i < refs.length; i++) { var o = refs[i].deref(); if (o) { out.push(o); keep.push(refs[i]); } }
        refs = keep;
        return (live = out);
      }

      function filterNode(o, n) {
        if (o._active) throw domErr('InvalidStateError');
        var bit = 1 << (n.nodeType - 1);
        if (!(o.whatToShow & bit)) return 3;
        var f = o.filter;
        if (f === null || f === undefined) return 1;
        o._active = true;
        try {
          return Number(typeof f === 'function' ? f.call(null, n) : f.acceptNode(n));
        } finally { o._active = false; }
      }

      function NodeIterator(root, what, filter) {
        this.root = root; this.whatToShow = what >>> 0; this.filter = filter === undefined ? null : filter;
        this.referenceNode = root; this.pointerBeforeReferenceNode = true; this._active = false;
        track(this);
      }
      NodeIterator.prototype._trav = function (next) {
        /* the candidate moves like the reference if a filter removes it */
        var c = this._cand = { node: this.referenceNode, before: this.pointerBeforeReferenceNode }, got;
        try {
          for (;;) {
            if (next) {
              if (!c.before) { c.node = following(c.node, this.root); if (!c.node) return null; } else c.before = false;
            } else {
              if (c.before) { c.node = preceding(c.node, this.root); if (!c.node) return null; } else c.before = true;
            }
            got = c.node;
            if (filterNode(this, got) === 1) break;
          }
        } finally { this._cand = null; }
        /* a node the filter removed but accepted is still returned; the
         * reference stays where the removal moved it */
        this.referenceNode = c.node; this.pointerBeforeReferenceNode = c.before;
        return got;
      };
      NodeIterator.prototype.nextNode = function () { return this._trav(true); };
      NodeIterator.prototype.previousNode = function () { return this._trav(false); };
      NodeIterator.prototype.detach = function () {};
      /* pre-removing steps for one (node, pointer-before) position */
      function niMove(it, pos, n) {
        if (n === it.root || !incl(n, pos.node) || !incl(it.root, n)) return;
        if (pos.before) {
          var nx = n;
          while (nx && nx !== it.root && !nx.nextSibling) nx = nx.parentNode;
          nx = nx && nx !== it.root ? nx.nextSibling : null;
          if (nx) { pos.node = nx; return; }
          pos.before = false;
        }
        var p = n.previousSibling;
        if (!p) { pos.node = n.parentNode; return; }
        while (p.lastChild) p = p.lastChild;
        pos.node = p;
      }
      NodeIterator.prototype._removing = function (n) {
        var r = { node: this.referenceNode, before: this.pointerBeforeReferenceNode };
        niMove(this, r, n);
        this.referenceNode = r.node; this.pointerBeforeReferenceNode = r.before;
        if (this._cand) niMove(this, this._cand, n);
      };
      function TreeWalker(root, what, filter) {
        this.root = root; this.whatToShow = what >>> 0; this.filter = filter === undefined ? null : filter;
        this.currentNode = root; this._active = false;
      }
      var TW = TreeWalker.prototype;
      TW.parentNode = function () {
        var n = this.currentNode;
        while (n && n !== this.root) {
          n = n.parentNode;
          if (n && filterNode(this, n) === 1) { this.currentNode = n; return n; }
        }
        return null;
      };
      TW._children = function (first) {
        var n = first ? this.currentNode.firstChild : this.currentNode.lastChild;
        while (n) {
          var r = filterNode(this, n);
          if (r === 1) { this.currentNode = n; return n; }
          if (r === 3) { var c = first ? n.firstChild : n.lastChild; if (c) { n = c; continue; } }
          for (;;) {
            var s = first ? n.nextSibling : n.previousSibling;
            if (s) { n = s; break; }
            var p = n.parentNode;
            if (!p || p === this.root || p === this.currentNode) return null;
            n = p;
          }
        }
        return null;
      };
      TW.firstChild = function () { return this._children(true); };
      TW.lastChild = function () { return this._children(false); };
      TW._siblings = function (next) {
        var n = this.currentNode;
        if (n === this.root) return null;
        for (;;) {
          var s = next ? n.nextSibling : n.previousSibling;
          while (s) {
            n = s;
            var r = filterNode(this, n);
            if (r === 1) { this.currentNode = n; return n; }
            s = next ? n.firstChild : n.lastChild;
            if (r === 2 || !s) s = next ? n.nextSibling : n.previousSibling;
          }
          n = n.parentNode;
          if (!n || n === this.root) return null;
          if (filterNode(this, n) === 1) return null;
        }
      };
      TW.nextSibling = function () { return this._siblings(true); };
      TW.previousSibling = function () { return this._siblings(false); };
      TW.previousNode = function () {
        var n = this.currentNode;
        while (n !== this.root) {
          var s = n.previousSibling;
          while (s) {
            n = s;
            var r = filterNode(this, n);
            while (r !== 2 && n.lastChild) { n = n.lastChild; r = filterNode(this, n); }
            if (r === 1) { this.currentNode = n; return n; }
            s = n.previousSibling;
          }
          if (n === this.root || !n.parentNode) return null;
          n = n.parentNode;
          if (filterNode(this, n) === 1) { this.currentNode = n; return n; }
        }
        return null;
      };
      TW.nextNode = function () {
        var n = this.currentNode, r = 1;
        for (;;) {
          while (r !== 2 && n.firstChild) {
            n = n.firstChild; r = filterNode(this, n);
            if (r === 1) { this.currentNode = n; return n; }
          }
          var s = null, t = n;
          while (t) {
            if (t === this.root) return null;
            s = t.nextSibling;
            if (s) { n = s; break; }
            t = t.parentNode;
          }
          if (!s) return null;
          r = filterNode(this, n);
          if (r === 1) { this.currentNode = n; return n; }
        }
      };

      function checkRoot(root) { if (!root || typeof root.nodeType !== 'number') throw new TypeError('parameter 1 is not of type Node'); }
      force(DP, 'createNodeIterator', function (root, what, filter) {
        checkRoot(root); return new NodeIterator(root, what === undefined ? 0xFFFFFFFF : what, filter);
      });
      force(DP, 'createTreeWalker', function (root, what, filter) {
        checkRoot(root); return new TreeWalker(root, what === undefined ? 0xFFFFFFFF : what, filter);
      });
      def(win, 'NodeIterator', NodeIterator);
      def(win, 'TreeWalker', TreeWalker);
      def(win, 'NodeFilter', { FILTER_ACCEPT: 1, FILTER_REJECT: 2, FILTER_SKIP: 3, SHOW_ALL: 0xFFFFFFFF, SHOW_ELEMENT: 1,
        SHOW_ATTRIBUTE: 2, SHOW_TEXT: 4, SHOW_CDATA_SECTION: 8, SHOW_PROCESSING_INSTRUCTION: 64, SHOW_COMMENT: 128,
        SHOW_DOCUMENT: 256, SHOW_DOCUMENT_TYPE: 512, SHOW_DOCUMENT_FRAGMENT: 1024 });

      /* ---------------- Range ---------------- */
      function isText(n) { return n.nodeType === 3 || n.nodeType === 4 || n.nodeType === 8 || n.nodeType === 7; }
      function txt(n) { return n.data !== undefined ? String(n.data) : String(n.nodeValue || ''); }
      function Range(d) {
        this.startContainer = this.endContainer = d; this.startOffset = this.endOffset = 0;
        track(this);
      }
      var RP = Range.prototype;
      ['START_TO_START', 'START_TO_END', 'END_TO_END', 'END_TO_START'].forEach(function (k, i) { RP[k] = i; Range[k] = i; });
      Object.defineProperty(RP, 'collapsed', { get: function () { return this.startContainer === this.endContainer && this.startOffset === this.endOffset; }, configurable: true });
      Object.defineProperty(RP, 'commonAncestorContainer', { get: function () {
        var c = this.startContainer;
        while (!incl(c, this.endContainer)) c = c.parentNode;
        return c;
      }, configurable: true });
      RP._set = function (start, n, o) {
        if (!n || typeof n.nodeType !== 'number') throw new TypeError('parameter 1 is not of type Node');
        if (n.nodeType === 10) throw domErr('InvalidNodeTypeError');
        o = o >>> 0;
        if (o > nlen(n)) throw domErr('IndexSizeError');
        if (start) {
          if (rootOf(n) !== rootOf(this.endContainer) || cmpPt(n, o, this.endContainer, this.endOffset) > 0) { this.endContainer = n; this.endOffset = o; }
          this.startContainer = n; this.startOffset = o;
        } else {
          if (rootOf(n) !== rootOf(this.startContainer) || cmpPt(n, o, this.startContainer, this.startOffset) < 0) { this.startContainer = n; this.startOffset = o; }
          this.endContainer = n; this.endOffset = o;
        }
      };
      function parentOf(n) { var p = n && n.parentNode; if (!p) throw domErr('InvalidNodeTypeError'); return p; }
      RP.setStart = function (n, o) { this._set(true, n, o); };
      RP.setEnd = function (n, o) { this._set(false, n, o); };
      RP.setStartBefore = function (n) { this._set(true, parentOf(n), idx(n)); };
      RP.setStartAfter = function (n) { this._set(true, parentOf(n), idx(n) + 1); };
      RP.setEndBefore = function (n) { this._set(false, parentOf(n), idx(n)); };
      RP.setEndAfter = function (n) { this._set(false, parentOf(n), idx(n) + 1); };
      RP.collapse = function (toStart) {
        if (toStart) { this.endContainer = this.startContainer; this.endOffset = this.startOffset; }
        else { this.startContainer = this.endContainer; this.startOffset = this.endOffset; }
      };
      RP.selectNode = function (n) {
        var p = parentOf(n), i = idx(n);
        this.startContainer = this.endContainer = p; this.startOffset = i; this.endOffset = i + 1;
      };
      RP.selectNodeContents = function (n) {
        if (n.nodeType === 10) throw domErr('InvalidNodeTypeError');
        this.startContainer = this.endContainer = n; this.startOffset = 0; this.endOffset = nlen(n);
      };
      RP.compareBoundaryPoints = function (how, src) {
        if (how > 3 || how < 0) throw domErr('NotSupportedError');
        if (rootOf(this.startContainer) !== rootOf(src.startContainer)) throw domErr('WrongDocumentError');
        switch (how) {
        case 0: return cmpPt(this.startContainer, this.startOffset, src.startContainer, src.startOffset);
        case 1: return cmpPt(this.endContainer, this.endOffset, src.startContainer, src.startOffset);
        case 2: return cmpPt(this.endContainer, this.endOffset, src.endContainer, src.endOffset);
        default: return cmpPt(this.startContainer, this.startOffset, src.endContainer, src.endOffset);
        }
      };
      RP.comparePoint = function (n, o) {
        if (rootOf(n) !== rootOf(this.startContainer)) throw domErr('WrongDocumentError');
        if (n.nodeType === 10) throw domErr('InvalidNodeTypeError');
        if (o > nlen(n)) throw domErr('IndexSizeError');
        if (cmpPt(n, o, this.startContainer, this.startOffset) < 0) return -1;
        if (cmpPt(n, o, this.endContainer, this.endOffset) > 0) return 1;
        return 0;
      };
      RP.isPointInRange = function (n, o) {
        if (rootOf(n) !== rootOf(this.startContainer)) return false;
        return this.comparePoint(n, o) === 0;
      };
      RP.intersectsNode = function (n) {
        if (rootOf(n) !== rootOf(this.startContainer)) return false;
        var p = n.parentNode;
        if (!p) return true;
        var i = idx(n);
        return cmpPt(p, i, this.endContainer, this.endOffset) < 0 && cmpPt(p, i + 1, this.startContainer, this.startOffset) > 0;
      };
      RP._contained = function (n) {
        return rootOf(n) === rootOf(this.startContainer) &&
          cmpPt(n, 0, this.startContainer, this.startOffset) > 0 && cmpPt(n, nlen(n), this.endContainer, this.endOffset) < 0;
      };
      RP._partial = function (n) { return incl(n, this.startContainer) !== incl(n, this.endContainer); };
      function afterSubtree(n) { while (n && !n.nextSibling) n = n.parentNode; return n ? n.nextSibling : null; }
      RP.toString = function () {
        var sc = this.startContainer, ec = this.endContainer, s = '', n;
        if (sc === ec && sc.nodeType === 3) return txt(sc).substring(this.startOffset, this.endOffset);
        if (sc.nodeType === 3) { s += txt(sc).substring(this.startOffset); n = afterSubtree(sc); }
        else if (isText(sc)) n = afterSubtree(sc);
        else n = sc.childNodes[this.startOffset] || afterSubtree(sc);
        for (; n && n !== ec && cmpPt(n, 0, ec, this.endOffset) < 0; n = following(n, null))
          if (n.nodeType === 3) s += txt(n);
        if (ec.nodeType === 3 && ec !== sc) s += txt(ec).substring(0, this.endOffset);
        return s;
      };
      RP.cloneRange = function () {
        var r = new Range(this.startContainer.nodeType === 9 ? this.startContainer : this.startContainer.ownerDocument);
        r.startContainer = this.startContainer; r.startOffset = this.startOffset;
        r.endContainer = this.endContainer; r.endOffset = this.endOffset;
        return r;
      };
      RP.detach = function () { untrack(this); };
      function ownerDoc(n) { return n.nodeType === 9 ? n : n.ownerDocument; }
      function replaceData(n, o, c, d) { n.replaceData ? n.replaceData(o, c, d) : (n.nodeValue = txt(n).slice(0, o) + d + txt(n).slice(o + c)); }
      /* extract (clone=false) or clone the range's contents into a fragment */
      RP._take = function (clone) {
        var d = ownerDoc(this.startContainer), f = d.createDocumentFragment();
        if (this.collapsed) return f;
        var sc = this.startContainer, so = this.startOffset, ec = this.endContainer, eo = this.endOffset, c;
        if (sc === ec && isText(sc)) {
          c = sc.cloneNode(false); c.data = txt(sc).substring(so, eo); f.appendChild(c);
          if (!clone) replaceData(sc, so, eo - so, '');
          return f;
        }
        var common = sc;
        while (!incl(common, ec)) common = common.parentNode;
        var first = null, last = null, kids = [], i, ch;
        if (!incl(sc, ec)) for (ch = common.firstChild; ch; ch = ch.nextSibling) if (this._partial(ch)) { first = ch; break; }
        if (!incl(ec, sc)) for (ch = common.lastChild; ch; ch = ch.previousSibling) if (this._partial(ch)) { last = ch; break; }
        for (ch = common.firstChild; ch; ch = ch.nextSibling) if (this._contained(ch)) kids.push(ch);
        for (i = 0; i < kids.length; i++) if (kids[i].nodeType === 10) throw domErr('HierarchyRequestError');
        var nn, no;
        if (clone) { nn = null; } else if (incl(sc, ec)) { nn = sc; no = so; }
        else { var ref = sc; while (ref.parentNode && !incl(ref.parentNode, ec)) ref = ref.parentNode; nn = ref.parentNode; no = idx(ref) + 1; }
        var sub;
        if (first) {
          if (isText(first)) {
            c = first.cloneNode(false); c.data = txt(sc).substring(so); f.appendChild(c);
            if (!clone) replaceData(sc, so, nlen(sc) - so, '');
          } else {
            c = first.cloneNode(false); f.appendChild(c);
            sub = new Range(d); sub.startContainer = sc; sub.startOffset = so; sub.endContainer = first; sub.endOffset = nlen(first); untrack(sub);
            c.appendChild(sub._take(clone));
          }
        }
        for (i = 0; i < kids.length; i++) f.appendChild(clone ? kids[i].cloneNode(true) : kids[i]);
        if (last) {
          if (isText(last)) {
            c = last.cloneNode(false); c.data = txt(ec).substring(0, eo); f.appendChild(c);
            if (!clone) replaceData(ec, 0, eo, '');
          } else {
            c = last.cloneNode(false); f.appendChild(c);
            sub = new Range(d); sub.startContainer = last; sub.startOffset = 0; sub.endContainer = ec; sub.endOffset = eo; untrack(sub);
            c.appendChild(sub._take(clone));
          }
        }
        if (!clone) { this.startContainer = this.endContainer = nn; this.startOffset = this.endOffset = no; }
        return f;
      };
      RP.cloneContents = function () { return this._take(true); };
      RP.extractContents = function () { return this._take(false); };
      RP.deleteContents = function () { this._take(false); };
      RP.insertNode = function (node) {
        var sc = this.startContainer, so = this.startOffset;
        if (sc.nodeType === 7 || sc.nodeType === 8 || (sc.nodeType === 3 && !sc.parentNode) || sc === node) throw domErr('HierarchyRequestError');
        var ref = null, parent;
        if (sc.nodeType === 3) ref = sc; else ref = sc.childNodes[so] || null;
        parent = ref ? ref.parentNode : sc;
        if (sc.nodeType === 3) ref = sc.splitText(so);
        if (node === ref) ref = ref.nextSibling;
        if (node.parentNode) node.parentNode.removeChild(node);
        var no = ref ? idx(ref) : parent.childNodes.length;
        no += node.nodeType === 11 ? node.childNodes.length : 1;
        parent.insertBefore(node, ref);
        if (this.collapsed) { this.endContainer = parent; this.endOffset = no; }
      };
      RP.surroundContents = function (np) {
        var sc = this.startContainer, ec = this.endContainer;
        var n;
        for (n = sc; n; n = n.parentNode) if (n.nodeType !== 3 && this._partial(n)) throw domErr('InvalidStateError');
        for (n = ec; n; n = n.parentNode) if (n.nodeType !== 3 && this._partial(n)) throw domErr('InvalidStateError');
        if (np.nodeType === 9 || np.nodeType === 10 || np.nodeType === 11) throw domErr('InvalidNodeTypeError');
        var f = this.extractContents();
        while (np.firstChild) np.removeChild(np.firstChild);
        this.insertNode(np);
        np.appendChild(f);
        this.selectNode(np);
      };
      RP.getBoundingClientRect = function () {
        var n = this.startContainer.nodeType === 1 ? this.startContainer : this.startContainer.parentNode;
        return n && n.getBoundingClientRect ? n.getBoundingClientRect() : { top: 0, left: 0, right: 0, bottom: 0, width: 0, height: 0, x: 0, y: 0 };
      };
      RP.getClientRects = function () { return []; };
      RP.createContextualFragment = function (h) { return htmlNodes(h); };
      force(DP, 'createRange', function () { return new Range(this); });
      force(win, 'Range', Range);

      /* ---- mutation hooks: keep live iterators and ranges in step ---- */
      function removing(n) {
        if (!refs.length || !liveNow().length) return;
        var p = n.parentNode;
        if (!p) return;
        var i = -1, k, o;
        for (k = 0; k < live.length; k++) {
          o = live[k];
          if (o instanceof NodeIterator) { o._removing(n); continue; }
          if (incl(n, o.startContainer)) { if (i < 0) i = idx(n); o.startContainer = p; o.startOffset = i; }
          if (incl(n, o.endContainer)) { if (i < 0) i = idx(n); o.endContainer = p; o.endOffset = i; }
          if (o.startContainer === p) { if (i < 0) i = idx(n); if (o.startOffset > i) o.startOffset--; }
          if (o.endContainer === p) { if (i < 0) i = idx(n); if (o.endOffset > i) o.endOffset--; }
        }
      }
      function inserted(p, i, count) {
        if (!refs.length) return;
        liveNow();
        for (var k = 0; k < live.length; k++) {
          var o = live[k];
          if (o instanceof NodeIterator) continue;
          if (o.startContainer === p && o.startOffset > i) o.startOffset += count;
          if (o.endContainer === p && o.endOffset > i) o.endOffset += count;
        }
      }
      function dataChanged(n, off, count, len) {
        if (!refs.length) return;
        liveNow();
        for (var k = 0; k < live.length; k++) {
          var o = live[k];
          if (o instanceof NodeIterator) continue;
          if (o.startContainer === n) { if (o.startOffset > off + count) o.startOffset += len - count; else if (o.startOffset > off) o.startOffset = off; }
          if (o.endContainer === n) { if (o.endOffset > off + count) o.endOffset += len - count; else if (o.endOffset > off) o.endOffset = off; }
        }
      }
      var nRemove = NP.removeChild, nInsert = NP.insertBefore, nAppend = NP.appendChild, nReplace = NP.replaceChild;
      function preInsert(p, node, ref) {
        if (!refs.length || !liveNow().length) return null;
        if (node.parentNode) removing(node);
        if (node.nodeType === 11) for (var c = node.firstChild; c; c = c.nextSibling) removing(c);
        /* offsets only move in ranges with a boundary in p */
        var k, any = false;
        for (k = 0; k < live.length; k++) if (live[k].startContainer === p || live[k].endContainer === p) { any = true; break; }
        if (!any) return null;
        var i = ref ? idx(ref) : p.childNodes.length;
        if (node.parentNode === p && ref && idx(node) < i) i--;
        if (node.parentNode === p && !ref) i--;
        return [i, node.nodeType === 11 ? node.childNodes.length : 1];
      }
      force(NP, 'removeChild', function (c) {
        if (refs.length && c && c.parentNode === this) removing(c);
        return nRemove.call(this, c);
      });
      force(NP, 'insertBefore', function (node, ref) {
        var at = node && typeof node.nodeType === 'number' ? preInsert(this, node, ref || null) : null;
        var r = nInsert.call(this, node, ref === undefined ? null : ref);
        if (at) inserted(this, at[0], at[1]);
        return r;
      });
      force(NP, 'appendChild', function (node) {
        var at = node && typeof node.nodeType === 'number' ? preInsert(this, node, null) : null;
        var r = nAppend.call(this, node);
        if (at) inserted(this, at[0], at[1]);
        return r;
      });
      force(NP, 'replaceChild', function (node, old) {
        if (refs.length && old && old.parentNode === this && node !== old) {
          var at = preInsert(this, node, old.nextSibling);
          removing(old);
          var r = nReplace.call(this, node, old);
          if (at) inserted(this, at[0] - 1, at[1]);
          return r;
        }
        return nReplace.call(this, node, old);
      });
      if (CDP) {
        Object.defineProperty(CDP, 'data', { configurable: true,
          get: function () { var v = this.nodeValue; return v === null || v === undefined ? '' : String(v); },
          set: function (v) { v = v === null ? '' : String(v); if (refs.length) dataChanged(this, 0, txt(this).length, v.length); this.nodeValue = v; } });
        var rd = function (n, o, c, d) {
          var t = txt(n);
          o = o >>> 0;
          if (o > t.length) throw domErr('IndexSizeError');
          c = c >>> 0;
          if (o + c > t.length) c = t.length - o;
          d = String(d);
          if (refs.length) dataChanged(n, o, c, d.length);
          n.nodeValue = t.slice(0, o) + d + t.slice(o + c);
        };
        force(CDP, 'replaceData', function (o, c, d) { rd(this, o, c, d); });
        force(CDP, 'insertData', function (o, d) { rd(this, o, 0, d); });
        force(CDP, 'deleteData', function (o, c) { rd(this, o, c, ''); });
        force(CDP, 'appendData', function (d) { rd(this, txt(this).length, 0, d); });
        force(CDP, 'substringData', function (o, c) { var t = txt(this); if (o > t.length) throw domErr('IndexSizeError'); return t.substr(o, c); });
        force(protoWith(doc.createTextNode(''), 'splitText') || CDP, 'splitText', function (o) {
          var t = txt(this);
          o = o >>> 0;
          if (o > t.length) throw domErr('IndexSizeError');
          var nn = this.cloneNode(false), p = this.parentNode;
          nn.nodeValue = t.substring(o);
          if (p) {
            var i = idx(this);
            nInsert.call(p, nn, this.nextSibling);
            inserted(p, i + 1, 1);
            for (var k = 0; k < live.length; k++) {
              var r = live[k];
              if (r instanceof NodeIterator) continue;
              if (r.startContainer === this && r.startOffset > o) { r.startContainer = nn; r.startOffset -= o; }
              if (r.endContainer === this && r.endOffset > o) { r.endContainer = nn; r.endOffset -= o; }
              if (r.startContainer === p && r.startOffset === i + 1) r.startOffset++;
              if (r.endContainer === p && r.endOffset === i + 1) r.endOffset++;
            }
          }
          rd(this, o, t.length - o, '');
          return nn;
        });
      }
    })();
    /* NetSurf's window has no working event listeners and it never
     * fires DOMContentLoaded: keep window listeners here, and let the
     * native load step call __nsFireLoad (window.onload runs after) */
    var wls = {}, fwd = {};
    /* events that only window gets; the rest bubble up from the document */
    var WIN_ONLY = /^(load|unload|beforeunload|pageshow|pagehide|resize|scroll|popstate|hashchange|message|messageerror|storage|online|offline|DOMContentLoaded|readystatechange|error|focus|blur|orientationchange|languagechange|visibilitychange|rejectionhandled|unhandledrejection|beforeprint|afterprint|devicemotion|deviceorientation)$/;
    function capOf(o) { return typeof o === 'object' && o !== null ? !!o.capture : !!o; }
    force(win, 'addEventListener', function (t, f, o) {
      if (!f) return;
      t = String(t);
      if (t.length > 8 && dragType.test(t)) wantsDrag(win, t, o);
      var cap = capOf(o), l = wls[t] = wls[t] || [];
      for (var i = 0; i < l.length; i++) if (l[i].f === f && l[i].cap === cap) return;
      var r = { f: f, cap: cap, once: !!(o && typeof o === 'object' && o.once) };
      l.push(r);
      if (o && typeof o === 'object' && o.signal && typeof o.signal.addEventListener === 'function')
        o.signal.addEventListener('abort', function () { win.removeEventListener(t, f, cap); });
      /* window is above the document: forward events that bubble */
      var k = t + (cap ? '/c' : '/b');
      if (!fwd[k] && doc && !WIN_ONLY.test(t)) {
        fwd[k] = true;
        doc.addEventListener(t, function (e) {
          if (cap || e.bubbles !== false) runWin(e, false, cap);
        }, cap);
      }
    });
    force(win, 'removeEventListener', function (t, f, o) {
      var l = wls[t], cap = capOf(o); if (!l) return;
      for (var i = 0; i < l.length; i++) if (l[i].f === f && l[i].cap === cap) { l.splice(i, 1); return; }
    });
    function runWin(e, onToo, phase) {
      var l = wls[e.type];
      if (l) l.slice().forEach(function (r) {
        if (phase !== undefined && r.cap !== phase) return;
        if (l.indexOf(r) < 0) return;
        if (r.once) win.removeEventListener(e.type, r.f, r.cap);
        try { typeof r.f === 'function' ? r.f.call(win, e) : r.f.handleEvent(e); }
        catch (ex) { if (win.console) console.log('window ' + e.type + ' listener: ' + ex + (ex && ex.stack ? '\n' + ex.stack : '')); }
      });
      if (onToo) {
        var h = win['on' + e.type];
        if (typeof h === 'function') { try { h.call(win, e); } catch (ex2) { if (win.console) console.log('window on' + e.type + ': ' + ex2); } }
      }
      return !e.defaultPrevented;
    }
    function dirtyScroll() { if (win.__nsIOMoved) win.__nsIOMoved(); }
    force(win, 'dispatchEvent', function (e) { return runWin(e, e.type !== 'load'); });
    var fired = false, readyDone = false, loadQueued = false;
    /* the page has been scrolled, and come to rest */
    Object.defineProperty(win, '__nsFireScroll', { configurable: true, value: function (el) {
      if (el) {
        /* a scrolling element's own events do not bubble */
        dirtyScroll();
        ['scroll', 'scrollend'].forEach(function (t) {
          try { el.dispatchEvent(new win.Event(t, { bubbles: false })); } catch (ex) { /* ignore */ }
        });
        return;
      }
      ['scroll', 'scrollend'].forEach(function (t) {
        try { doc.dispatchEvent(new win.Event(t, { bubbles: true })); } catch (ex) { /* ignore */ }
        try { runWin(new win.Event(t, { bubbles: true }), true); } catch (ex) { /* ignore */ }
      });
    } });
    /* the view has another size: the card turned, a frame was resized */
    Object.defineProperty(win, '__nsFireResize', { configurable: true, value: function () {
      dirtyScroll();
      try { runWin(new win.Event('resize'), true); } catch (ex) { /* ignore */ }
    } });
    /* parsing finished: DOMContentLoaded (native calls this first) */
    Object.defineProperty(win, '__nsFireReady', { configurable: true, value: function () {
      if (readyDone) return;
      readyDone = true;
      readyState = 'interactive';
      var e;
      try { doc.dispatchEvent(new win.Event('readystatechange')); } catch (ex) { /* ignore */ }
      /* autofocus: the first such element takes focus (no keyboard) */
      try {
        var af = doc.querySelector('[autofocus]');
        if (af && doc.activeElement === doc.body && typeof af.focus === 'function') af.focus();
      } catch (ex) { /* ignore */ }
      try { e = new win.Event('DOMContentLoaded', { bubbles: true }); doc.dispatchEvent(e); } catch (ex) { if (win.console) console.log('DOMContentLoaded: ' + ex); }
      try { runWin(new win.Event('DOMContentLoaded', { bubbles: true }), false); } catch (ex) { /* ignore */ }
      if (loadQueued) { loadQueued = false; win.__nsFireLoad(); }
    } });
    /* everything loaded, iframes included: load */
    Object.defineProperty(win, '__nsFireLoad', { configurable: true, value: function () {
      if (fired) return;
      if (!readyDone) {
        loadQueued = true;
        win.__nsFireReady();
        return;		/* ready runs load when it is done */
      }
      fired = true;
      readyState = 'complete';
      try { doc.dispatchEvent(new win.Event('readystatechange')); } catch (ex) { /* ignore */ }
      try { runWin(new win.Event('load'), false); } catch (ex) { /* ignore */ }
      try { runWin(new win.Event('pageshow'), true); } catch (ex) { /* ignore */ }
      /* developer hook: /media/internal/.netsurf/debug.js */
      try {
        var dbg = typeof win.__nsdebug_script === 'function' ? win.__nsdebug_script() : null;
        if (dbg) (0, eval)(dbg);
      } catch (ex) { if (win.console) console.log('debug.js: ' + ex); }
    } });
  }

  /* a script that listens for a finger moving: the engine then asks
   * __nsTouch who a drag is for (on window, document and body such
   * listeners are passive unless they say otherwise) */
  var dragType = /^(touchstart|touchmove|pointermove)$/;
  function wantsDrag(t, type, o) {
    if (!win.__nstouchy || win.__nsTouchy) return;
    var p = o !== null && typeof o === 'object' ? o.passive : undefined;
    if (type !== 'pointermove' && (p === true || (p !== false && (t === win || !t || t.nodeType === 9 || /^(html|body)$/i.test(t.nodeName))))) return;
    Object.defineProperty(win, '__nsTouchy', { value: true });
    win.__nstouchy();
  }
  /* addEventListener(type, fn, options): NetSurf only takes a boolean
   * capture flag and a function; translate options and listener objects */
  (function () {
    var ETP = doc ? protoWith(doc, 'addEventListener') : null;
    if (!ETP) return;
    var nAdd = ETP.addEventListener, nRemove = ETP.removeEventListener;
    var wraps = new WeakMap();
    function capOf(o) { return typeof o === 'object' && o !== null ? !!o.capture : !!o; }
    function wrapperFor(target, type, f, cap, make) {
      var m = wraps.get(f);
      if (!m) { if (!make) return null; m = []; wraps.set(f, m); }
      for (var i = 0; i < m.length; i++) if (m[i].t === target && m[i].type === type && m[i].cap === cap) return m[i];
      if (!make) return null;
      var r = { t: target, type: type, cap: cap, w: null };
      m.push(r);
      return r;
    }
    force(ETP, 'addEventListener', function (type, f, o) {
      if (f === null || f === undefined) return;
      if (typeof type === 'string' && type.length > 12 && type.slice(0, 10) === 'transition' && win.__nstransitions) win.__nstransitions(this, type);
      if (typeof type === 'string' && type.length > 11 && type.slice(0, 9) === 'animation' && win.__nsanimations) win.__nsanimations(this, type);
      if (typeof type === 'string' && type.length > 8 && dragType.test(type)) wantsDrag(this, type, o);
      var cap = capOf(o), once = typeof o === 'object' && o !== null && !!o.once;
      var plain = typeof f === 'function' && !once;
      if (plain) return nAdd.call(this, String(type), f, cap);
      var rec = wrapperFor(this, String(type), f, cap, true);
      if (rec.w) return;
      var target = this;
      rec.w = function (e) {
        if (once) target.removeEventListener(type, f, cap);
        return typeof f === 'function' ? f.call(this, e) : (f && typeof f.handleEvent === 'function' ? f.handleEvent(e) : undefined);
      };
      if (o && o.signal && typeof o.signal.addEventListener === 'function')
        o.signal.addEventListener('abort', function () { target.removeEventListener(type, f, cap); });
      return nAdd.call(this, String(type), rec.w, cap);
    });
    force(ETP, 'removeEventListener', function (type, f, o) {
      if (f === null || f === undefined) return;
      var cap = capOf(o);
      var rec = (typeof f === 'function' || typeof f === 'object') ? wrapperFor(this, String(type), f, cap, false) : null;
      if (rec && rec.w) {
        nRemove.call(this, String(type), rec.w, cap);
        var m = wraps.get(f); m.splice(m.indexOf(rec), 1);
        return;
      }
      if (typeof f === 'function') return nRemove.call(this, String(type), f, cap);
    });
  })();

  /* ---------------- collections: [i], for...of, forEach ---------------- */
  var ITER = function () {
    var t = this, i = 0;
    return { next: function () { return i < t.length ? { value: t.item(i++), done: false } : { value: undefined, done: true }; },
      [Symbol.iterator]: function () { return this; } };
  };
  var COLL = {
    get: function (t, k) {
      if (typeof k === 'string') {
        var c = k.charCodeAt(0);
        if (c >= 48 && c <= 57 && /^\d+$/.test(k)) { var r = t.item(+k); return r === null ? undefined : r; }
      } else if (k === Symbol.iterator) return function () { return ITER.call(t); };
      var v = Reflect.get(t, k, t);
      if (typeof v === 'function' && k !== 'constructor') return function () { return v.apply(t, arguments); };
      if (v === undefined && typeof k === 'string' && typeof t.namedItem === 'function' && k !== 'then' && k !== 'toJSON') {
        try { var n = t.namedItem(k); if (n !== null && n !== undefined) return n; } catch (e) { /* ignore */ }
      }
      return v;
    },
    has: function (t, k) {
      if (typeof k === 'string' && /^\d+$/.test(k)) return +k < t.length;
      return Reflect.has(t, k);
    },
    set: function (t, k, v) { return Reflect.set(t, k, v, t); },
    getPrototypeOf: function (t) { return Object.getPrototypeOf(t); }
  };
  function wrapColl(c) {
    return c !== null && typeof c === 'object' && typeof c.item === 'function' && typeof c.length === 'number' ? new Proxy(c, COLL) : c;
  }
  function ifaceProto(name) { var C = win[name]; return C && C.prototype ? C.prototype : null; }
  function owner(P, name) { return P ? protoWith(P, name) : null; }
  function wrapGetter(P, name) {
    P = owner(P, name);
    var d = P && Object.getOwnPropertyDescriptor(P, name);
    if (!d || !d.get) return;
    Object.defineProperty(P, name, { configurable: true, enumerable: d.enumerable,
      get: function () { return wrapColl(d.get.call(this)); }, set: d.set });
  }
  ['NodeList', 'HTMLCollection', 'NamedNodeMap', 'DOMTokenList', 'HTMLOptionsCollection', 'HTMLFormControlsCollection'].forEach(function (n) {
    var P = ifaceProto(n);
    if (!P) return;
    def(P, Symbol.iterator, ITER);
    def(P, 'forEach', function (f, t) { for (var i = 0; i < this.length; i++) f.call(t, this.item(i), i, this); });
    def(P, 'entries', function () { var a = []; for (var i = 0; i < this.length; i++) a.push([i, this.item(i)]); return a[Symbol.iterator](); });
    def(P, 'keys', function () { var a = []; for (var i = 0; i < this.length; i++) a.push(i); return a[Symbol.iterator](); });
    def(P, 'values', function () { return ITER.call(this); });
  });
  /* (the interface had this name for a while, and the bindings still do) */
  if (ifaceProto('DOMSettableTokenList')) Object.defineProperty(ifaceProto('DOMSettableTokenList'), Symbol.toStringTag, { value: 'DOMTokenList', configurable: true });
  /* attribute-backed token lists other than classList: iframe.sandbox,
   * a/area/link/form.relList, output.htmlFor */
  (function () {
    var TLP = ifaceProto('DOMTokenList');
    function toks(el, a) { var v = el.getAttribute(a); return v ? v.trim().split(/[ \t\n\f\r]+/).filter(Boolean) : []; }
    function chk(t) {
      t = String(t);
      if (t === '') throw win.__nsDOMErr('SyntaxError');
      if (/[ \t\n\f\r]/.test(t)) throw win.__nsDOMErr('InvalidCharacterError');
      return t;
    }
    function uniq(a) { var o = []; a.forEach(function (x) { if (o.indexOf(x) < 0) o.push(x); }); return o; }
    function AttrTL(el, a) {
      var self = Object.create(TLP || Object.prototype), set = function (arr) { el.setAttribute(a, arr.join(' ')); };
      var m = {
        item: function (i) { var t = toks(el, a); i = i >>> 0; return i < t.length ? t[i] : null; },
        contains: function (t) { return toks(el, a).indexOf(String(t)) >= 0; },
        add: function () { var t = uniq(toks(el, a)); for (var i = 0; i < arguments.length; i++) { var x = chk(arguments[i]); if (t.indexOf(x) < 0) t.push(x); } set(t); },
        remove: function () { var r = [].map.call(arguments, chk), t = uniq(toks(el, a)).filter(function (x) { return r.indexOf(x) < 0; }); set(t); },
        toggle: function (t, f) { t = chk(t); var has = this.contains(t); if (f === undefined ? has : !f) { if (has) this.remove(t); return false; } if (!has) this.add(t); return true; },
        replace: function (o, n) { o = chk(o); n = chk(n); var t = uniq(toks(el, a)), i = t.indexOf(o); if (i < 0) return false; t[i] = n; set(uniq(t)); return true; },
        supports: function () { return true; },
        toString: function () { return el.getAttribute(a) || ''; },
        forEach: function (f, th) { var t = toks(el, a); for (var i = 0; i < t.length; i++) f.call(th, t[i], i, this); },
        keys: function () { return toks(el, a).keys(); },
        values: function () { return toks(el, a)[Symbol.iterator](); },
        entries: function () { return toks(el, a).entries(); }
      };
      Object.keys(m).forEach(function (k) { Object.defineProperty(self, k, { value: m[k], configurable: true, writable: true }); });
      Object.defineProperty(self, Symbol.iterator, { value: m.values, configurable: true, writable: true });
      Object.defineProperty(self, 'length', { get: function () { return toks(el, a).length; }, configurable: true });
      Object.defineProperty(self, 'value', { get: function () { return el.getAttribute(a) || ''; }, set: function (v) { el.setAttribute(a, String(v)); }, configurable: true });
      return self;
    }
    function tl(iface, tagn, prop, attr) {
      var P = ifaceProto(iface);
      if (!P) return;
      /* the generated bindings have unimplemented getters that give undefined */
      try { var probe = doc.createElement(tagn)[prop]; if (probe && typeof probe.contains === 'function') return; } catch (x) {}
      Object.defineProperty(P, prop, { configurable: true, enumerable: true,
        get: function () { var k = '__nsTL_' + prop; if (!this[k]) Object.defineProperty(this, k, { value: AttrTL(this, attr), configurable: true }); return this[k]; },
        set: function (v) { setA(this, attr, String(v)); } });
    }
    tl('Element', 'div', 'part', 'part');
    tl('HTMLIFrameElement', 'iframe', 'sandbox', 'sandbox');
    tl('HTMLAnchorElement', 'a', 'relList', 'rel');
    tl('HTMLAreaElement', 'area', 'relList', 'rel');
    tl('HTMLLinkElement', 'link', 'relList', 'rel');
    tl('HTMLFormElement', 'form', 'relList', 'rel');
    tl('HTMLOutputElement', 'output', 'htmlFor', 'for');
  })();
  /* (the lists made in C have [i] themselves: duk_qjs_push_collection) */
  [['HTMLSelectElement', 'options'], ['HTMLSelectElement', 'selectedOptions'], ['HTMLFormElement', 'elements'],
   ['HTMLTableElement', 'rows'], ['HTMLTableElement', 'tBodies'], ['HTMLTableSectionElement', 'rows'],
   ['HTMLTableRowElement', 'cells'], ['HTMLMapElement', 'areas'], ['HTMLDataListElement', 'options']].forEach(function (p) {
    wrapGetter(ifaceProto(p[0]), p[1]);
  });

  /* DOMImplementation.createDocument: qualifiedName is
   * [TreatNullAs=EmptyString], which the generated binding ignores */
  (function () {
    var impl = doc && doc.implementation, IP = impl && Object.getPrototypeOf(impl);
    if (!IP || typeof IP.createDocument !== 'function') return;
    var nativeCD = IP.createDocument;
    force(IP, 'createDocument', function (ns, q, dt) {
      return nativeCD.call(this, ns === undefined ? null : ns, q === null || q === undefined ? '' : q, dt === undefined ? null : dt);
    });
  })();

  /* ---------------- HTML table, form and select APIs ---------------- */
  (function () {
    if (!doc) return;
    function ln(n) { return n && n.nodeType === 1 ? String(n.localName || n.nodeName).toLowerCase() : ''; }
    function kids(el, names) { var r = [], c; for (c = el.firstChild; c; c = c.nextSibling) if (names.test(ln(c))) r.push(c); return r; }
    function first(el, names) { for (var c = el.firstChild; c; c = c.nextSibling) if (names.test(ln(c))) return c; return null; }
    function domErr(name) { return win.__nsDOMErr(name); }
    /* array-like collection with item(), namedItem() and named access */
    function coll(arr, named) {
      arr.item = function (i) { return this[i >>> 0] || null; };
      arr.namedItem = function (k) {
        for (var i = 0; i < this.length; i++) if (this[i].id === k || (named && this[i].getAttribute('name') === k)) return this[i];
        return null;
      };
      for (var i = arr.length - 1; i >= 0; i--) {
        var e = arr[i], keys = [e.id];
        if (named) keys.push(e.getAttribute('name'));
        keys.forEach(function (k) {
          if (!k || /^\d+$/.test(k) || k in arr) return;
          arr[k] = e;
        });
      }
      return arr;
    }
    var TABLE = ifaceProto('HTMLTableElement'), SECTION = ifaceProto('HTMLTableSectionElement'),
      ROW = ifaceProto('HTMLTableRowElement'), FORM = ifaceProto('HTMLFormElement'),
      SELECT = ifaceProto('HTMLSelectElement'), INPUT = ifaceProto('HTMLInputElement'),
      BUTTON = ifaceProto('HTMLButtonElement');
    var R_TR = /^tr$/, R_CELL = /^(td|th)$/, R_TBODY = /^tbody$/;
    function sectionRows(s) { return kids(s, R_TR); }
    function tableRows(t) {
      var head = [], body = [], foot = [], c;
      for (c = t.firstChild; c; c = c.nextSibling) {
        var n = ln(c);
        if (n === 'thead') head = head.concat(sectionRows(c));
        else if (n === 'tfoot') foot = foot.concat(sectionRows(c));
        else if (n === 'tbody') body = body.concat(sectionRows(c));
        else if (n === 'tr') body.push(c);
      }
      return head.concat(body, foot);
    }
    function insertRowIn(parent, rows, i, d) {
      i = i === undefined ? -1 : i | 0;
      if (i < -1 || i > rows.length) throw domErr('IndexSizeError');
      var tr = d.createElement('tr');
      if (i === -1 || i === rows.length) parent.appendChild(tr);
      else rows[i].parentNode.insertBefore(tr, rows[i]);
      return tr;
    }
    function delRow(rows, i) {
      i = i | 0;
      if (i === -1) { if (rows.length) rows[rows.length - 1].parentNode.removeChild(rows[rows.length - 1]); return; }
      if (i < 0 || i >= rows.length) throw domErr('IndexSizeError');
      rows[i].parentNode.removeChild(rows[i]);
    }
    if (TABLE) {
      var secAccessor = function (name, re, place) {
        Object.defineProperty(TABLE, name, { configurable: true,
          get: function () { return first(this, re); },
          set: function (v) {
            var old = first(this, re);
            if (old === v) return;
            if (v !== null && v !== undefined && !re.test(ln(v))) throw domErr('HierarchyRequestError');
            if (old) this.removeChild(old);
            if (v) place(this, v);
          } });
      };
      var afterCaption = function (t, v) {
        var c = t.firstChild;
        while (c && (c.nodeType !== 1 || /^(caption|colgroup)$/.test(ln(c)))) c = c.nextSibling;
        t.insertBefore(v, c);
      };
      secAccessor('caption', /^caption$/, function (t, v) { t.insertBefore(v, t.firstChild); });
      secAccessor('tHead', /^thead$/, afterCaption);
      secAccessor('tFoot', /^tfoot$/, function (t, v) { t.appendChild(v); });
      var creator = function (prop, tag) {
        return function () {
          var e = this[prop];
          if (e) return e;
          e = this.ownerDocument.createElement(tag);
          this[prop] = e;
          return e;
        };
      };
      force(TABLE, 'createCaption', creator('caption', 'caption'));
      force(TABLE, 'createTHead', creator('tHead', 'thead'));
      force(TABLE, 'createTFoot', creator('tFoot', 'tfoot'));
      force(TABLE, 'deleteCaption', function () { var e = this.caption; if (e) this.removeChild(e); });
      force(TABLE, 'deleteTHead', function () { var e = this.tHead; if (e) this.removeChild(e); });
      force(TABLE, 'deleteTFoot', function () { var e = this.tFoot; if (e) this.removeChild(e); });
      force(TABLE, 'createTBody', function () {
        var b = this.ownerDocument.createElement('tbody'), all = kids(this, R_TBODY);
        this.insertBefore(b, all.length ? all[all.length - 1].nextSibling : null);
        return b;
      });
      forceGetter(TABLE, 'tBodies', function () { return coll(kids(this, R_TBODY)); });
      forceGetter(TABLE, 'rows', function () { return coll(tableRows(this)); });
      force(TABLE, 'insertRow', function (i) {
        var rows = tableRows(this), d = this.ownerDocument;
        i = i === undefined ? -1 : i | 0;
        if (i < -1 || i > rows.length) throw domErr('IndexSizeError');
        var bodies = kids(this, R_TBODY), tr;
        if (!rows.length && !bodies.length) {
          var b = d.createElement('tbody'); tr = d.createElement('tr');
          b.appendChild(tr); this.appendChild(b); return tr;
        }
        if (!rows.length) { tr = d.createElement('tr'); bodies[bodies.length - 1].appendChild(tr); return tr; }
        if (i === -1 || i === rows.length) { tr = d.createElement('tr'); rows[rows.length - 1].parentNode.appendChild(tr); return tr; }
        return insertRowIn(this, rows, i, d);
      });
      force(TABLE, 'deleteRow', function (i) { delRow(tableRows(this), i); });
    }
    if (SECTION) {
      forceGetter(SECTION, 'rows', function () { return coll(sectionRows(this)); });
      force(SECTION, 'insertRow', function (i) { return insertRowIn(this, sectionRows(this), i, this.ownerDocument); });
      force(SECTION, 'deleteRow', function (i) { delRow(sectionRows(this), i); });
    }
    if (ROW) {
      forceGetter(ROW, 'cells', function () { return coll(kids(this, R_CELL)); });
      forceGetter(ROW, 'rowIndex', function () {
        var p = this.parentNode, t = p && ln(p) === 'table' ? p : p && p.parentNode && /^(thead|tbody|tfoot)$/.test(ln(p)) && ln(p.parentNode) === 'table' ? p.parentNode : null;
        return t ? tableRows(t).indexOf(this) : -1;
      });
      forceGetter(ROW, 'sectionRowIndex', function () {
        var p = this.parentNode;
        if (!p) return -1;
        return (ln(p) === 'table' ? tableRows(p) : sectionRows(p)).indexOf(this);
      });
      force(ROW, 'insertCell', function (i) {
        var cells = kids(this, R_CELL), td = this.ownerDocument.createElement('td');
        i = i === undefined ? -1 : i | 0;
        if (i < -1 || i > cells.length) throw domErr('IndexSizeError');
        this.insertBefore(td, i === -1 || i === cells.length ? null : cells[i]);
        return td;
      });
      force(ROW, 'deleteCell', function (i) { delRow(kids(this, R_CELL), i); });
    }

    /* forms: listed controls are the form's descendants of these kinds */
    var LISTED = /^(button|fieldset|input|object|output|select|textarea)$/;
    function controls(f) {
      var r = [], n = f.firstChild;
      while (n && n !== f) {
        if (n.nodeType === 1 && LISTED.test(ln(n)) && !(ln(n) === 'input' && String(n.getAttribute('type')).toLowerCase() === 'image')) r.push(n);
        if (n.firstChild) { n = n.firstChild; continue; }
        while (n && n !== f && !n.nextSibling) n = n.parentNode;
        if (n && n !== f) n = n.nextSibling;
      }
      /* those elsewhere in the page with form="its id" */
      var id = f.getAttribute('id'), l = id && f.isConnected ? qsa(f.ownerDocument, '[form]') : [];
      for (var i = 0; i < l.length; i++) if (l[i].getAttribute('form') === id && LISTED.test(ln(l[i])) && r.indexOf(l[i]) < 0) r.push(l[i]);
      return r;
    }
    function formColl(arr) {
      coll(arr, true);
      /* a name shared by several controls (radio groups) gives a list */
      var seen = {};
      arr.forEach(function (e) { var k = e.getAttribute('name'); if (k) seen[k] = (seen[k] || 0) + 1; });
      Object.keys(seen).forEach(function (k) {
        if (seen[k] > 1 && !/^\d+$/.test(k)) {
          var l = nodeList(arr.filter(function (e) { return e.getAttribute('name') === k; }));
          Object.defineProperty(l, 'value', { get: function () { for (var i = 0; i < l.length; i++) if (l[i].checked) return l[i].value; return ''; } });
          arr[k] = l;
        }
      });
      return arr;
    }
    if (FORM) {
      forceGetter(FORM, 'elements', function () { return formColl(controls(this)); });
      forceGetter(FORM, 'length', function () { return controls(this).length; });
    }
    forceGetter(DP, 'forms', function () { return coll(qsa(this, 'form'), true); });
    function formOf(el) { var p = el.parentNode; while (p && ln(p) !== 'form') p = p.parentNode; return p; }

    var INPUT_TYPES = /^(hidden|text|search|tel|url|email|password|date|month|week|time|datetime-local|number|range|color|checkbox|radio|file|submit|image|reset|button)$/;
    if (INPUT) {
      Object.defineProperty(INPUT, 'type', { configurable: true,
        get: function () { var t = String(this.getAttribute('type') || '').toLowerCase(); return INPUT_TYPES.test(t) ? t : 'text'; },
        set: function (v) { setA(this, 'type', String(v)); } });
      /* checking a radio button unchecks the rest of its group */
      var CK = Object.getOwnPropertyDescriptor(protoWith(INPUT, 'checked') || INPUT, 'checked');
      if (CK && CK.set) {
        Object.defineProperty(INPUT, 'checked', { configurable: true, get: CK.get,
          set: function (v) {
            CK.set.call(this, v);
            var name = this.getAttribute('name');
            if (!v || this.type !== 'radio' || !name) return;
            var f = formOf(this), scope = f || this.ownerDocument, all = qsa(scope, 'input'), i;
            for (i = 0; i < all.length; i++) {
              var o = all[i];
              if (o !== this && o.getAttribute('name') === name && o.type === 'radio' && formOf(o) === f && CK.get.call(o)) CK.set.call(o, false);
            }
          } });
      }
      forceGetter(INPUT, 'form', function () { return formOf(this); });
    }
    if (BUTTON) {
      Object.defineProperty(BUTTON, 'type', { configurable: true,
        get: function () { var t = String(this.getAttribute('type') || '').toLowerCase(); return /^(submit|reset|button)$/.test(t) ? t : 'submit'; },
        set: function (v) { setA(this, 'type', String(v)); } });
      forceGetter(BUTTON, 'form', function () { return formOf(this); });
    }
    var OPTION = ifaceProto('HTMLOptionElement');
    if (OPTION) Object.defineProperty(OPTION, 'defaultSelected', { configurable: true,
      get: function () { return this.hasAttribute('selected'); },
      set: function (v) { if (v) setA(this, 'selected', ''); else remA(this, 'selected'); } });
    if (SELECT) {
      var opts = function (s) { return qsa(s, 'option'); };
      forceGetter(SELECT, 'options', function () {
        var s = this, o = coll(opts(this), true);
        o.add = function (e, b) { s.add(e, b); };
        o.remove = function (i) { s.remove(i); };
        Object.defineProperty(o, 'selectedIndex', { get: function () { return s.selectedIndex; }, set: function (v) { s.selectedIndex = v; } });
        return o;
      });
      forceGetter(SELECT, 'length', function () { return opts(this).length; });
      force(SELECT, 'item', function (i) { return opts(this)[i] || null; });
      force(SELECT, 'namedItem', function (k) { return this.options.namedItem(k); });
      force(SELECT, 'add', function (e, before) {
        if (typeof before === 'number') before = opts(this)[before] || null;
        if (before && before.parentNode) before.parentNode.insertBefore(e, before);
        else this.appendChild(e);
      });
      var nativeRemove = SELECT.remove;
      force(SELECT, 'remove', function (i) {
        if (arguments.length === 0) { if (this.parentNode) this.parentNode.removeChild(this); return; }
        if (typeof i === 'number') { var o = opts(this)[i]; if (o) o.parentNode.removeChild(o); return; }
        if (nativeRemove) return nativeRemove.apply(this, arguments);
      });
      var NONE = new WeakSet();   /* set to nothing by a script */
      Object.defineProperty(SELECT, 'selectedIndex', { configurable: true,
        get: function () {
          var o = opts(this), i;
          for (i = 0; i < o.length; i++) if (o[i].selected) return i;
          return !this.multiple && o.length && !(this.size > 1) && !NONE.has(this) ? 0 : -1;
        },
        set: function (v) {
          var o = opts(this), i;
          for (i = 0; i < o.length; i++) o[i].selected = i === (v | 0);
          if ((v | 0) < 0 || (v | 0) >= o.length) NONE.add(this); else NONE.delete(this);
        } });
      forceGetter(SELECT, 'selectedOptions', function () {
        var l = opts(this), r = l.filter(function (o) { return o.selected; }), i = r.length ? -1 : this.selectedIndex;
        return coll(i >= 0 ? [l[i]] : r);
      });
      /* (the native one knows only what is laid out) */
      Object.defineProperty(SELECT, 'value', { configurable: true, enumerable: true,
        get: function () { var i = this.selectedIndex; return i < 0 ? '' : opts(this)[i].value; },
        set: function (v) {
          var o = opts(this), at = -1, i;
          v = String(v);
          for (i = 0; i < o.length && at < 0; i++) if (o[i].value === v) at = i;
          this.selectedIndex = at;
        } });
      forceGetter(SELECT, 'form', function () { return formOf(this); });
    }
  })();

  /* URL-valued attributes read back as absolute URLs */
  (function () {
    var list = [['HTMLObjectElement', 'data'], ['HTMLObjectElement', 'codeBase'], ['HTMLEmbedElement', 'src'],
      ['HTMLIFrameElement', 'src'], ['HTMLFrameElement', 'src'], ['HTMLScriptElement', 'src'], ['HTMLImageElement', 'src'],
      ['HTMLInputElement', 'src'], ['HTMLLinkElement', 'href'], ['HTMLSourceElement', 'src'], ['HTMLMediaElement', 'src'],
      ['HTMLAnchorElement', 'href'], ['HTMLAreaElement', 'href'], ['HTMLFormElement', 'action'], ['HTMLBaseElement', 'href']];
    var ATTR = { codeBase: 'codebase' };
    list.forEach(function (e) {
      var C = win[e[0]], P = C && C.prototype, name = e[1];
      if (!P) return;
      var d = Object.getOwnPropertyDescriptor(protoWith(P, name) || P, name);
      var attr = ATTR[name] || name;
      Object.defineProperty(P, name, { configurable: true, enumerable: true,
        get: function () {
          var v = d && d.get ? d.get.call(this) : this.getAttribute(attr);
          if (v == null) v = this.getAttribute(attr);
          if (v == null) return name === 'action' ? String(this.ownerDocument && this.ownerDocument.URL || '') : '';
          v = String(v);
          if (v === '' && attr !== 'action' && e[0] !== 'HTMLAnchorElement' && e[0] !== 'HTMLAreaElement') return '';
          if (/^[a-z][a-z0-9+.\-]*:/i.test(v)) return v;
          try { return new URL(v, (this.ownerDocument || doc).baseURI || win.location.href).href; } catch (x) { return v; }
        },
        /* reflected: some generated native setters are empty stubs */
        set: function (v) { setA(this, attr, String(v)); } });
    });
    /* a link as text is its address */
    ['HTMLAnchorElement', 'HTMLAreaElement'].forEach(function (k) {
      if (win[k] && win[k].prototype) Object.defineProperty(win[k].prototype, 'toString', { configurable: true, enumerable: true, writable: true, value: function toString() { return this.href; } });
    });
  })();

  /* innerHTML: NetSurf's getter always returns "" */
  var VOID_EL = /^(area|base|br|col|embed|hr|img|input|link|meta|param|source|track|wbr)$/;
  var RAW_EL = /^(script|style|xmp|iframe|noembed|noframes|plaintext|noscript)$/;
  function escText(s) { return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/ /g, '&nbsp;'); }
  function escAttr(s) { return String(s).replace(/&/g, '&amp;').replace(/"/g, '&quot;').replace(/ /g, '&nbsp;'); }
  function serialize(n, raw) {
    switch (n.nodeType) {
      case 1: {
        var tag = String(n.nodeName).toLowerCase(), s = '<' + tag, a = n.attributes;
        if (a) for (var i = 0; i < a.length; i++) { var at = a.item(i); s += ' ' + (at.name || at.nodeName) + '="' + escAttr(at.value !== undefined ? at.value : at.nodeValue) + '"'; }
        s += '>';
        if (VOID_EL.test(tag)) return s;
        return s + serializeChildren(n, RAW_EL.test(tag)) + '</' + tag + '>';
      }
      case 3: { var t = n.nodeValue; return raw ? String(t) : escText(t); }
      case 8: return '<!--' + n.nodeValue + '-->';
      case 11: return serializeChildren(n, false);
      default: return '';
    }
  }
  function serializeChildren(n, raw) {
    /* native walk of the whole subtree when there is one */
    if (typeof win.__nsserialize === 'function') {
      var r = win.__nsserialize(n, !!raw);
      if (typeof r === 'string') return r;
    }
    var s = '';
    for (var c = n.firstChild; c; c = c.nextSibling) s += serialize(c, raw);
    return s;
  }
  (function () {
    var CTX = { table: ['table'], tbody: ['table', 'tbody'], thead: ['table', 'thead'], tfoot: ['table', 'tfoot'], colgroup: ['table', 'colgroup'],
      tr: ['table', 'tbody', 'tr'], select: ['select'] };
    var NEEDS = { tr: 'tbody', td: 'tr', th: 'tr', tbody: 'table', thead: 'table', tfoot: 'table', col: 'colgroup', colgroup: 'table', caption: 'table' };
    var P = owner(EP, 'innerHTML');
    var d = P && Object.getOwnPropertyDescriptor(P, 'innerHTML');
    if (!d) return;
    Object.defineProperty(P, 'innerHTML', { configurable: true, enumerable: d.enumerable,
      get: function () { return serializeChildren(this, RAW_EL.test(String(this.nodeName).toLowerCase())); },
      set: function (v) {
        v = v === null || v === undefined ? '' : String(v);
        /* script, style...: the fragment parser's context is their raw
         * text, kept as is ("a<b" in code is not a tag) */
        if (RAW_EL.test(String(this.nodeName).toLowerCase())) { this.textContent = v; return; }
        /* rows, cells and options are only kept inside their parents: the
         * text is parsed there (a <template> takes what its text needs) */
        var nm = String(this.nodeName).toLowerCase(), w = CTX[nm], m;
        if (nm === 'template' && (m = /^(?:\s|<!--[\s\S]*?-->)*<(tr|t[dh]|tbody|thead|tfoot|col|colgroup|caption)\b/i.exec(v))) w = CTX[NEEDS[m[1].toLowerCase()]];
        if (w && v.indexOf('<') >= 0) {
          var box = (this.ownerDocument || doc).createElement('div'), n = w.length;
          d.set.call(box, '<' + w.join('><') + '>' + v);
          for (; box && n > 0; n--) { for (box = box.firstChild; box && box.nodeType !== 1; box = box.nextSibling); }
          d.set.call(this, '');
          /* (what follows a closed <tbody> in the text is beside it) */
          while (box && box.firstChild) this.appendChild(box.firstChild);
          return;
        }
        /* the fragment parser drops comments, whitespace and what goes
         * in a <head> (style, link...) before any
         * content (browsers keep both: jQuery tests for the whitespace):
         * lead with a marker character and strip it again */
        if (!/^(\s|<[!?]|<(style|link|meta|script|title|base|template|noscript)\b)/i.test(v)) { d.set.call(this, v); return; }
        d.set.call(this, '\u2060' + v);
        var f = this.firstChild;
        if (f && f.nodeType === 3) {
          var t = String(f.nodeValue);
          if (t === '\u2060') this.removeChild(f);
          else if (t.charAt(0) === '\u2060') f.nodeValue = t.slice(1);
        }
      } });
  })();
  Object.defineProperty(EP, 'outerHTML', { configurable: true,
    get: function () { return serialize(this, false); },
    set: function (v) { if (this.parentNode) { this.parentNode.insertBefore(htmlNodes(v, this.parentNode), this); this.parentNode.removeChild(this); } } });

  /* MutationObserver on top of libdom's mutation events */
  (function () {
    function MO(cb) {
      if (typeof cb !== 'function') throw new TypeError("MutationObserver: callback must be a function");
      this._cb = cb; this._q = []; this._t = []; this._sched = false;
    }
    MO.prototype._push = function (rec) {
      var self = this;
      this._q.push(rec);
      if (this._sched) return;
      this._sched = true;
      Promise.resolve().then(function () {
        self._sched = false;
        var q = self._q; self._q = [];
        if (!q.length) return;
        try { self._cb(q, self); } catch (e) { if (win.console) console.log('MutationObserver callback: ' + e + (e && e.stack ? '\n' + e.stack : '')); }
      });
    };
    function rec(type, target, o) {
      return { type: type, target: target, addedNodes: o.added || [], removedNodes: o.removed || [],
        previousSibling: o.prev || null, nextSibling: o.next || null,
        attributeName: o.attr === undefined ? null : o.attr, attributeNamespace: null, oldValue: o.old === undefined ? null : o.old };
    }
    /* One capture listener per observed node and mutation event type,
     * added once and kept: observe() and disconnect() only edit the
     * node's observer list (pages that disconnect and re-observe on every
     * callback were adding and removing listeners constantly).  A capture
     * listener on the node only hears events at or below it, so subtree
     * observers need no ancestor walk. */
    var REG = new WeakMap();
    function regOf(target) {
      var r = REG.get(target);
      if (!r) { r = { obs: [], on: {} }; REG.set(target, r); }
      return r;
    }
    function listen(target, r, type) {
      if (r.on[type]) return;
      r.on[type] = true;
      var h = function (e) {
        var obs = r.obs;
        if (!obs.length) return;
        var n = e.target;
        if (!n) return;
        /* (events in shadow trees below come by too) */
        if (n !== target && target.nodeType !== 9 ? !target.contains(n) : n.nodeType !== 9 && n.getRootNode() !== target && target.nodeType === 9) return;
        for (var i = 0; i < obs.length; i++) {
          var o = obs[i].o, mo = obs[i].mo, sub = !!o.subtree;
          if (type === 'DOMNodeInserted' || type === 'DOMNodeRemoved') {
            if (!o.childList || n === target) continue;
            var p = n.parentNode;
            if (!p || (!sub && p !== target)) continue;
            mo._push(rec('childList', p, type === 'DOMNodeInserted' ?
              { added: [n], prev: n.previousSibling, next: n.nextSibling } :
              { removed: [n], prev: n.previousSibling, next: n.nextSibling }));
          } else if (type === 'DOMAttrModified') {
            if (!o.attributes || (!sub && n !== target)) continue;
            var a = e.attrName;
            if (o.attributeFilter && o.attributeFilter.indexOf(a) < 0) continue;
            mo._push(rec('attributes', n, { attr: a, old: o.attributeOldValue ? e.prevValue : null }));
          } else {
            if (!o.characterData || (!sub && n !== target)) continue;
            mo._push(rec('characterData', n, { old: o.characterDataOldValue ? e.prevValue : null }));
          }
        }
      };
      try { target.addEventListener(type, h, true); } catch (e) { /* ignore */ }
    }
    MO.prototype.observe = function (target, opts) {
      opts = opts || {};
      var o = {};
      for (var k in opts) o[k] = opts[k];
      if (o.attributeFilter || o.attributeOldValue) o.attributes = o.attributes !== false;
      if (o.characterDataOldValue) o.characterData = o.characterData !== false;
      var r = regOf(target), i;
      for (i = 0; i < r.obs.length; i++) if (r.obs[i].mo === this) break;
      if (i < r.obs.length) r.obs[i].o = o;
      else { r.obs = r.obs.concat([{ mo: this, o: o }]); this._t.push(target); }
      if (o.childList) { listen(target, r, 'DOMNodeInserted'); listen(target, r, 'DOMNodeRemoved'); }
      if (o.attributes) listen(target, r, 'DOMAttrModified');
      if (o.characterData) listen(target, r, 'DOMCharacterDataModified');
    };
    MO.prototype.disconnect = function () {
      var self = this;
      this._t.forEach(function (t) {
        var r = REG.get(t);
        if (r) r.obs = r.obs.filter(function (x) { return x.mo !== self; });
      });
      this._t = []; this._q = [];
    };
    MO.prototype.takeRecords = function () { var q = this._q; this._q = []; return q; };
    force(win, 'MutationObserver', MO);
    force(win, 'WebKitMutationObserver', MO);
  })();

  /* ---------------- constructors NetSurf cannot `new` ---------------- */
  function eventCtor(name, extra) {
    var Old = win[name];
    var C = function (type, init) {
      if (type === undefined) throw new TypeError(name + ': type required');
      init = init || {};
      var e = doc.createEvent('Event');
      e.initEvent(String(type), !!init.bubbles, !!init.cancelable);
      if (win.__nsevent) win.__nsevent(e, !!init.composed);
      if (extra) extra(e, init);
      /* a subclass (class X extends Event) gets its own prototype */
      var nt = new.target, want = nt && nt !== C ? nt.prototype : (name !== 'Event' ? C.prototype : null);
      if (want && Object.getPrototypeOf(e) !== want) {
        try { Object.setPrototypeOf(e, want); } catch (ex) { /* ignore */ }
      }
      return e;
    };
    if (Old && Old.prototype) C.prototype = Old.prototype;
    else if (name !== 'Event' && win.Event) {
      var Up = /^(Pointer|Wheel|Drag)Event$/.test(name) && win.MouseEvent || /^(Focus|Input|Composition)Event$/.test(name) && win.UIEvent || win.Event;
      C.prototype = Object.create(Up.prototype);
    }
    try { Object.defineProperty(C.prototype, 'constructor', { value: C, writable: true, configurable: true }); } catch (e) { /* ignore */ }
    try { Object.defineProperty(C, 'name', { value: name }); } catch (e) { /* ignore */ }
    force(win, name, C);
  }
  /* composedPath(): the innermost target and what the event visits, up to
   * the window; empty outside dispatch.  composed: does it leave shadow
   * trees (closed ones are not hidden) */
  (function () {
    var EvP = doc ? protoWith(doc.createEvent('Event'), 'preventDefault') : null;
    if (!EvP) return;
    if (typeof win.__nscomposed === 'function') forceGetter(EvP, 'composed', function () { return win.__nscomposed(this); });
    force(EvP, 'composedPath', function () {
      if (!this.target || this.eventPhase === 0) return [];
      if (this.target === win) return [win];
      var t = origin(this), p = NSFLAT(5, t);
      if (!p) for (p = []; t; t = t.parentNode) p.push(t);
      else if (!this.composed) {
        var top = t.getRootNode();
        if (top.nodeType === 11) p = p.slice(0, p.indexOf(top) + 1);
      }
      if (p[p.length - 1].nodeType === 9) p.push(win);
      return p;
    });
  })();
  /* members left out of an event's init dictionary: null, or these */
  var INIT0 = { width: 1, height: 1 };
  'clientX clientY screenX screenY button buttons pointerId pressure deltaX deltaY deltaZ deltaMode keyCode charCode location lineno colno'.split(' ').forEach(function (k) { INIT0[k] = 0; });
  'ctrlKey shiftKey altKey metaKey repeat isComposing isPrimary'.split(' ').forEach(function (k) { INIT0[k] = false; });
  'code pointerType inputType message filename origin lastEventId oldURL newURL url'.split(' ').forEach(function (k) { INIT0[k] = ''; });
  var MOUSE = ['clientX', 'clientY', 'screenX', 'screenY', 'button', 'buttons', 'ctrlKey', 'shiftKey', 'altKey', 'metaKey', 'relatedTarget', 'detail', 'view'];
  function copyInit(keys, more) {
    return function (e, init) {
      keys.forEach(function (k) {
        var v = init[k];
        if (v === undefined) v = more && k in more ? more[k] : k in INIT0 ? INIT0[k] : null;
        try { Object.defineProperty(e, k, { value: v, configurable: true }); } catch (ex) { /* ignore */ }
      });
    };
  }
  if (doc && doc.createEvent) {
    eventCtor('Event');
    eventCtor('CustomEvent', copyInit(['detail']));
    eventCtor('UIEvent', copyInit(['detail', 'view'], { detail: 0 }));
    eventCtor('MouseEvent', copyInit(MOUSE, { detail: 0 }));
    eventCtor('PointerEvent', copyInit(MOUSE.concat(['pointerId', 'pointerType', 'isPrimary', 'width', 'height', 'pressure']), { detail: 0 }));
    var keyInit = copyInit(['key', 'code', 'location', 'keyCode', 'which', 'ctrlKey', 'shiftKey', 'altKey', 'metaKey', 'repeat', 'isComposing', 'detail', 'view'], { key: '', detail: 0 });
    eventCtor('KeyboardEvent', function (e, init) {
      keyInit(e, init);
      if (init.which === undefined) Object.defineProperty(e, 'which', { value: init.keyCode || 0, configurable: true });
    });
    /* the button pressed, from 1 (scripts older than "button" use it) */
    if (win.MouseEvent) Object.defineProperty(win.MouseEvent.prototype, 'which', { configurable: true, enumerable: true, get: function () { var b = this.button; return typeof b === 'number' ? b + 1 : 0; } });
    /* the legacy keyCode/charCode/which of a key the user pressed */
    (function () {
      var KP = win.KeyboardEvent && win.KeyboardEvent.prototype;
      /* (NetSurf declares them but they return undefined) */
      if (!KP) return;
      var NAMED = { Backspace: 8, Tab: 9, Enter: 13, Shift: 16, Control: 17, Alt: 18, Escape: 27,
        ' ': 32, PageUp: 33, PageDown: 34, End: 35, Home: 36, ArrowLeft: 37, ArrowUp: 38,
        ArrowRight: 39, ArrowDown: 40, Delete: 46,
        ';': 186, '=': 187, ',': 188, '-': 189, '.': 190, '/': 191, '`': 192,
        '[': 219, '\\': 220, ']': 221, "'": 222 };
      function key(e) { try { return e.key || ''; } catch (x) { return ''; } }
      function code(e) {
        var k = key(e);
        if (e.type === 'keypress') return k.length === 1 ? k.charCodeAt(0) : (k === 'Enter' ? 13 : 0);
        if (k.length === 1) {
          var c = k.toUpperCase().charCodeAt(0);
          if ((c >= 65 && c <= 90) || (c >= 48 && c <= 57)) return c;
        }
        return NAMED[k] || 0;
      }
      Object.defineProperty(KP, 'keyCode', { configurable: true, get: function () { return code(this); } });
      Object.defineProperty(KP, 'charCode', { configurable: true, get: function () {
        var k = key(this);
        return this.type === 'keypress' && k.length === 1 ? k.charCodeAt(0) : (this.type === 'keypress' && k === 'Enter' ? 13 : 0);
      } });
      Object.defineProperty(KP, 'which', { configurable: true, get: function () { return code(this); } });
    })();
    eventCtor('FocusEvent', copyInit(['relatedTarget']));
    eventCtor('InputEvent', copyInit(['data', 'inputType']));
    eventCtor('MessageEvent', copyInit(['data', 'origin', 'source', 'lastEventId']));
    eventCtor('ErrorEvent', copyInit(['message', 'filename', 'lineno', 'colno', 'error']));
    eventCtor('PopStateEvent', copyInit(['state']));
    eventCtor('HashChangeEvent', copyInit(['oldURL', 'newURL']));
    eventCtor('StorageEvent', copyInit(['key', 'oldValue', 'newValue', 'url']));
    eventCtor('WheelEvent', copyInit(MOUSE.concat(['deltaX', 'deltaY', 'deltaZ', 'deltaMode']), { detail: 0 }));
    eventCtor('CompositionEvent', copyInit(['data']));
    eventCtor('DragEvent', copyInit(MOUSE.concat(['dataTransfer']), { detail: 0 }));
    eventCtor('PageTransitionEvent', copyInit(['persisted']));
    eventCtor('CloseEvent', copyInit(['code', 'reason', 'wasClean']));
    eventCtor('ToggleEvent', copyInit(['oldState', 'newState', 'source']));
    eventCtor('SubmitEvent', copyInit(['submitter']));
    eventCtor('ClipboardEvent', copyInit(['clipboardData']));
    eventCtor('TrackEvent', copyInit(['track']));
    function animInit(nameKey) {
      return function (e, init) {
        [[nameKey, init[nameKey] === undefined ? '' : String(init[nameKey])], ['elapsedTime', +init.elapsedTime || 0],
         ['pseudoElement', init.pseudoElement === undefined ? '' : String(init.pseudoElement)]].forEach(function (kv) {
          try { Object.defineProperty(e, kv[0], { value: kv[1], configurable: true }); } catch (ex) { /* ignore */ }
        });
      };
    }
    eventCtor('AnimationEvent', animInit('animationName'));
    eventCtor('TransitionEvent', animInit('propertyName'));
    eventCtor('ProgressEvent', function (e, init) {
      [['lengthComputable', !!init.lengthComputable], ['loaded', +init.loaded || 0], ['total', +init.total || 0]].forEach(function (kv) {
        try { Object.defineProperty(e, kv[0], { value: kv[1], configurable: true }); } catch (ex) { /* ignore */ }
      });
    });

    /* legacy createEvent(interface) + init*Event().  Script events are all plain
     * libdom events, so the native init*Event methods (which expect the
     * bigger UI/mouse event structs) are replaced, not just filled in */
    (function () {
      function setv(e, k, v) { try { Object.defineProperty(e, k, { value: v, configurable: true }); } catch (x) { /* ignore */ } }
      function proto(n) { return win[n] && win[n].prototype; }
      var UP = proto('UIEvent'), MP = proto('MouseEvent'), KP = proto('KeyboardEvent'), CP = proto('CustomEvent');
      if (UP) force(UP, 'initUIEvent', function (type, b, c, view, detail) {
        this.initEvent(String(type), !!b, !!c); setv(this, 'view', view === undefined ? null : view); setv(this, 'detail', detail | 0);
      });
      if (MP) force(MP, 'initMouseEvent', function (type, b, c, view, detail, sx, sy, cx, cy, ctrl, alt, shift, meta, button, rel) {
        this.initEvent(String(type), !!b, !!c); setv(this, 'view', view === undefined ? null : view); setv(this, 'detail', detail | 0);
        setv(this, 'screenX', sx | 0); setv(this, 'screenY', sy | 0); setv(this, 'clientX', cx | 0); setv(this, 'clientY', cy | 0);
        setv(this, 'ctrlKey', !!ctrl); setv(this, 'altKey', !!alt); setv(this, 'shiftKey', !!shift); setv(this, 'metaKey', !!meta);
        setv(this, 'button', button | 0); setv(this, 'relatedTarget', rel === undefined ? null : rel);
      });
      if (MP && UP && MP !== UP && Object.getPrototypeOf(MP) !== UP) { try { Object.setPrototypeOf(MP, UP); } catch (x) { /* ignore */ } }
      if (KP) force(KP, 'initKeyboardEvent', function (type, b, c, view, key) {
        this.initEvent(String(type), !!b, !!c); setv(this, 'view', view === undefined ? null : view); setv(this, 'key', key == null ? '' : String(key));
      });
      if (CP) force(CP, 'initCustomEvent', function (type, b, c, detail) {
        this.initEvent(String(type), !!b, !!c); setv(this, 'detail', detail === undefined ? null : detail);
      });
      var MAP = { event: 'Event', events: 'Event', htmlevents: 'Event', svgevents: 'Event', uievent: 'UIEvent', uievents: 'UIEvent',
        mouseevent: 'MouseEvent', mouseevents: 'MouseEvent', keyboardevent: 'KeyboardEvent', keyevents: 'KeyboardEvent',
        customevent: 'CustomEvent', focusevent: 'FocusEvent', messageevent: 'MessageEvent', errorevent: 'ErrorEvent',
        hashchangeevent: 'HashChangeEvent', popstateevent: 'PopStateEvent', storageevent: 'StorageEvent', touchevent: 'UIEvent',
        textevent: 'UIEvent', compositionevent: 'UIEvent', inputevent: 'InputEvent', pointerevent: 'PointerEvent', wheelevent: 'MouseEvent',
        dragevent: 'MouseEvent', progressevent: 'ProgressEvent', pagetransitionevent: 'Event', beforeunloadevent: 'Event', animationevent: 'AnimationEvent', transitionevent: 'TransitionEvent' };
      var DPx = protoWith(doc, 'createEvent'), CE = DPx && DPx.createEvent;
      if (!CE) return;
      force(DPx, 'createEvent', function (iface) {
        var n = MAP[String(iface).toLowerCase()];
        if (!n) throw win.__nsDOMErr('NotSupportedError');
        var e = CE.call(this, 'Event'), P = proto(n);
        if (n !== 'Event' && P && Object.getPrototypeOf(e) !== P) { try { Object.setPrototypeOf(e, P); } catch (x) { /* ignore */ } }
        return e;
      });
    })();
  }
  /* EventTarget as a base class for page objects */
  (function () {
    var Old = win.EventTarget;
    function ET() { Object.defineProperty(this, '__ls', { value: {}, configurable: true }); }
    ET.prototype.addEventListener = function (t, f) { if (!this.__ls) ET.call(this); if (!f) return; (this.__ls[t] = this.__ls[t] || []).push(f); };
    ET.prototype.removeEventListener = function (t, f) { var l = this.__ls && this.__ls[t]; if (l) { var i = l.indexOf(f); if (i >= 0) l.splice(i, 1); } };
    ET.prototype.dispatchEvent = function (e) {
      var l = this.__ls && this.__ls[e.type];
      if (l) l.slice().forEach(function (f) { try { typeof f === 'function' ? f.call(this, e) : f.handleEvent(e); } catch (ex) { if (win.console) console.log('listener: ' + ex); } }, this);
      var h = this['on' + e.type]; if (typeof h === 'function') h.call(this, e);
      return !e.defaultPrevented;
    };
    /* EventTarget.prototype must be the one windows, documents and
     * elements inherit (polyfills patch and read it): use the native
     * prototype, with methods that take the script version for plain
     * objects (new EventTarget(), subclasses) */
    var P = Old && Old.prototype;
    if (P && typeof P.addEventListener === 'function') {
      var js = ET.prototype, own = Object.prototype.hasOwnProperty;
      var isNative = function (o) { return o === win || (o !== null && typeof o === 'object' && !own.call(o, '__ls') && typeof o.nodeType === 'number'); };
      ['addEventListener', 'removeEventListener', 'dispatchEvent'].forEach(function (m) {
        var nat = P[m], scr = js[m];
        Object.defineProperty(P, m, { configurable: true, writable: true, enumerable: true,
          value: function () { return isNative(this) ? nat.apply(this, arguments) : scr.apply(this, arguments); } });
      });
      ET.prototype = P;
      try { Object.defineProperty(P, 'constructor', { value: ET, configurable: true, writable: true }); } catch (e) { /* ignore */ }
    } else if (P) Object.setPrototypeOf(ET.prototype, P);
    force(win, 'EventTarget', ET);
  })();
  /* ---- constructors pages feature-detect and then `new` ----
   * NetSurf exposes every WebIDL interface it knows as a function that
   * cannot be constructed, so `typeof X === 'function'` passes and
   * `new X()` throws (React's scheduler does this with MessageChannel).
   * Implement the useful ones; remove the ones with nothing behind them
   * so pages take their fallback path. */
  (function () {
    var ET = win.EventTarget;
    function sub(C) { C.prototype = Object.create(ET.prototype); C.prototype.constructor = C; return C; }
    function msgEvent(data, target, extra) {
      var e;
      try { e = new win.MessageEvent('message', { data: data }); } catch (x) { e = { type: 'message', data: data }; }
      try { Object.defineProperty(e, 'target', { value: target, configurable: true }); Object.defineProperty(e, 'currentTarget', { value: target, configurable: true }); } catch (x) { /* ignore */ }
      try { Object.defineProperty(e, 'ports', { value: [], configurable: true }); } catch (x) { /* ignore */ }
      try { Object.defineProperty(e, 'isTrusted', { value: true, configurable: true, enumerable: true }); } catch (x) { /* ignore */ }
      if (extra) for (var k in extra) try { Object.defineProperty(e, k, { value: extra[k], configurable: true }); } catch (x) { /* ignore */ }
      return e;
    }
    function clone(v) {
      if (v === null || typeof v !== 'object') return v;
      try { return win.structuredClone ? win.structuredClone(v) : v; } catch (e) { return v; }
    }
    /* the MessagePorts in a postMessage transfer list (or options) */
    function xferPorts(t) {
      var out = [];
      if (t && !Array.isArray(t) && t.transfer) t = t.transfer;
      if (t && typeof t.length === 'number') for (var i = 0; i < t.length; i++) if (t[i] && typeof t[i].postMessage === 'function' && typeof t[i].start === 'function') out.push(t[i]);
      return out;
    }
    /* WebSocket (WHATWG WebSockets): the connection lives in ns_web.c
     * (libcurl); it calls __nsws_ev(id, type, a, b, c) */
    if (typeof win.__nsws_open === 'function') (function () {
      var socks = {}, nextId = 1, enc = null;
      function blen(str) { if (!enc) enc = new win.TextEncoder(); return enc.encode(str).length; }
      function domErr(name, msg) { return new win.DOMException(msg, name); }
      var WebSocket = sub(function WebSocket(url, protocols) {
        if (!(this instanceof WebSocket)) throw new TypeError("Failed to construct 'WebSocket': Please use the 'new' operator");
        if (arguments.length < 1) throw new TypeError("Failed to construct 'WebSocket': 1 argument required, but only 0 present.");
        ET.call(this);
        var u;
        try { u = new win.URL(String(url), doc.baseURI || win.location.href); } catch (e) {
          throw domErr('SyntaxError', "Failed to construct 'WebSocket': The URL '" + url + "' is invalid.");
        }
        if (u.protocol === 'http:') u.protocol = 'ws:';
        else if (u.protocol === 'https:') u.protocol = 'wss:';
        if (u.protocol !== 'ws:' && u.protocol !== 'wss:')
          throw domErr('SyntaxError', "Failed to construct 'WebSocket': The URL's scheme must be either 'http', 'https', 'ws', or 'wss'. '" + u.protocol + "' is not allowed.");
        if (u.hash) throw domErr('SyntaxError', "Failed to construct 'WebSocket': The URL contains a fragment identifier ('" + u.hash + "'). Fragment identifiers are not allowed in WebSocket URLs.");
        if (protocols === undefined) protocols = [];
        else if (typeof protocols === 'string' || !protocols || typeof protocols[Symbol.iterator] !== 'function') protocols = [String(protocols)];
        else protocols = Array.from(protocols, String);
        var seen = {};
        protocols.forEach(function (p) {
          if (!/^[!#$%&'*+\-.^_`|~0-9A-Za-z]+$/.test(p)) throw domErr('SyntaxError', "Failed to construct 'WebSocket': The subprotocol '" + p + "' is invalid.");
          if (seen[p.toLowerCase()]) throw domErr('SyntaxError', "Failed to construct 'WebSocket': The subprotocol '" + p + "' is duplicated.");
          seen[p.toLowerCase()] = 1;
        });
        if (win.location.protocol === 'https:' && u.protocol === 'ws:' && !/^(localhost|127\.0\.0\.1|\[::1\])$/.test(u.hostname))
          throw domErr('SecurityError', "Failed to construct 'WebSocket': An insecure WebSocket connection may not be initiated from a page loaded over HTTPS.");
        var id = nextId++, self = this;
        Object.defineProperty(this, '_ws', { value: { id: id, url: u.href, state: 0, protocol: '', binaryType: 'blob' } });
        socks[id] = this;
        if (!win.__nsws_open(id, u.href, protocols.join(', '))) {
          /* blocked host or no resources: fail as a network error */
          setTimeout(function () { ev(id, 'error'); ev(id, 'close', '', 1006, false); }, 0);
        }
      });
      ['CONNECTING', 'OPEN', 'CLOSING', 'CLOSED'].forEach(function (k, i) {
        Object.defineProperty(WebSocket, k, { value: i, enumerable: true });
        Object.defineProperty(WebSocket.prototype, k, { value: i, enumerable: true });
      });
      function S(t) { if (!t || !t._ws) throw new TypeError('Illegal invocation'); return t._ws; }
      Object.defineProperty(WebSocket.prototype, 'url', { configurable: true, enumerable: true, get: function () { return S(this).url; } });
      Object.defineProperty(WebSocket.prototype, 'readyState', { configurable: true, enumerable: true, get: function () { return S(this).state; } });
      Object.defineProperty(WebSocket.prototype, 'protocol', { configurable: true, enumerable: true, get: function () { return S(this).protocol; } });
      Object.defineProperty(WebSocket.prototype, 'extensions', { configurable: true, enumerable: true, get: function () { S(this); return ''; } });
      Object.defineProperty(WebSocket.prototype, 'bufferedAmount', { configurable: true, enumerable: true, get: function () { var w = S(this); return w.state === 3 ? (w.buffered || 0) : win.__nsws_buffered(w.id); } });
      Object.defineProperty(WebSocket.prototype, 'binaryType', { configurable: true, enumerable: true,
        get: function () { return S(this).binaryType; },
        set: function (v) { v = String(v); if (v === 'blob' || v === 'arraybuffer') S(this).binaryType = v; } });
      ['open', 'message', 'error', 'close'].forEach(function (t) {
        var k = '_on' + t;
        Object.defineProperty(WebSocket.prototype, 'on' + t, { configurable: true, enumerable: true,
          get: function () { return this[k] || null; },
          set: function (f) { Object.defineProperty(this, k, { value: typeof f === 'function' || (f && typeof f === 'object') ? f : null, writable: true, configurable: true }); } });
      });
      WebSocket.prototype.send = function (data) {
        var w = S(this);
        if (arguments.length < 1) throw new TypeError("Failed to execute 'send' on 'WebSocket': 1 argument required, but only 0 present.");
        if (w.state === 0) throw domErr('InvalidStateError', "Failed to execute 'send' on 'WebSocket': Still in CONNECTING state.");
        var bin = false, n;
        if (data instanceof ArrayBuffer) { bin = true; n = data.byteLength; }
        else if (ArrayBuffer.isView(data)) { bin = true; n = data.byteLength; }
        else if (win.Blob && data instanceof win.Blob) { bin = true; data = data._b; n = data.length; }
        else { data = String(data); n = blen(data); }
        if (w.state !== 1) { w.buffered = (w.buffered || 0) + n; return; }
        win.__nsws_send(w.id, data, bin);
      };
      WebSocket.prototype.close = function (code, reason) {
        var w = S(this);
        if (code !== undefined) {
          code = Number(code) & 0xffff;
          if (code !== 1000 && (code < 3000 || code > 4999))
            throw domErr('InvalidAccessError', "Failed to execute 'close' on 'WebSocket': The close code must be either 1000, or between 3000 and 4999. " + code + ' is neither.');
        }
        reason = reason === undefined ? '' : String(reason);
        if (blen(reason) > 123)
          throw domErr('SyntaxError', "Failed to execute 'close' on 'WebSocket': The close reason must not be greater than 123 UTF-8 bytes.");
        if (w.state >= 2) return;
        if (w.state === 0) {
          w.state = 2;
          win.__nsws_close(w.id, 0, '');	/* fails the connection: error + close 1006 */
          return;
        }
        w.state = 2;
        win.__nsws_close(w.id, code === undefined ? (reason ? 1000 : 0) : code, reason);
      };
      Object.defineProperty(WebSocket.prototype, Symbol.toStringTag, { value: 'WebSocket', configurable: true });
      function fire(t, e) {
        try { Object.defineProperty(e, 'isTrusted', { value: true, configurable: true, enumerable: true }); } catch (x) { /* ignore */ }
        try { Object.defineProperty(e, 'target', { value: t, configurable: true }); Object.defineProperty(e, 'currentTarget', { value: t, configurable: true }); } catch (x) { /* ignore */ }
        t.dispatchEvent(e);
      }
      function ev(id, type, a, b, c) {
        var t = socks[id], w, e, d;
        if (!t) return;
        w = t._ws;
        if (type === 'open') {
          if (w.state !== 0) return;
          w.state = 1; w.protocol = a || '';
          fire(t, new win.Event('open'));
        } else if (type === 'message') {
          if (w.state !== 1) return;
          d = a;
          if (b) d = w.binaryType === 'arraybuffer' ? a : new win.Blob([a]);
          e = msgEvent(d, t, { origin: new win.URL(w.url).origin, lastEventId: '' });
          fire(t, e);
        } else if (type === 'error') {
          fire(t, new win.Event('error'));
        } else if (type === 'close') {
          w.state = 3;
          delete socks[id];
          e = new win.CloseEvent('close', { code: b, reason: a || '', wasClean: !!c });
          fire(t, e);
        }
      }
      def(win, '__nsws_ev', ev);
      force(win, 'WebSocket', WebSocket);
    })();
    /* MessageChannel / MessagePort: delivery is a task, as in browsers */
    var MessagePort = sub(function MessagePort() { ET.call(this); this._other = null; this._open = false; this._q = []; this._closed = false; });
    MessagePort.prototype.postMessage = function (data, transfer) {
      var o = this._other, ports = [];
      if (!o || this._closed || o._closed) return;
      if (transfer && !Array.isArray(transfer) && transfer.transfer) transfer = transfer.transfer;
      if (transfer && typeof transfer.length === 'number') for (var i = 0; i < transfer.length; i++) if (transfer[i] instanceof MessagePort) ports.push(transfer[i]);
      o._q.push([clone(data), ports]);
      o._kick();
    };
    MessagePort.prototype._kick = function () {
      var self = this;
      if (!this._open || this._sched || !this._q.length) return;
      this._sched = true;
      setTimeout(function () {
        self._sched = false;
        var q = self._q; self._q = [];
        q.forEach(function (d) { if (!self._closed) self.dispatchEvent(msgEvent(d[0], self, { ports: d[1] || [] })); });
      }, 0);
    };
    MessagePort.prototype.start = function () { this._open = true; this._kick(); };
    MessagePort.prototype.close = function () { this._closed = true; };
    Object.defineProperty(MessagePort.prototype, 'onmessage', { configurable: true,
      get: function () { return this._onm || null; },
      set: function (f) { this._onm = f; this.start(); } });
    /* ET.dispatchEvent calls this['on' + type]: route it to _onm */
    MessagePort.prototype.dispatchEvent = function (e) {
      var l = this.__ls && this.__ls[e.type], self = this;
      if (l) l.slice().forEach(function (f) { try { typeof f === 'function' ? f.call(self, e) : f.handleEvent(e); } catch (ex) { if (win.console) console.log('listener: ' + ex); } });
      if (e.type === 'message' && typeof this._onm === 'function') try { this._onm.call(this, e); } catch (ex) { if (win.console) console.log('onmessage: ' + ex); }
      return true;
    };
    function MessageChannel() {
      if (!(this instanceof MessageChannel)) throw new TypeError("Failed to construct 'MessageChannel': Please use the 'new' operator");
      var a = new MessagePort(), b = new MessagePort();
      a._other = b; b._other = a;
      Object.defineProperty(this, 'port1', { value: a, enumerable: true });
      Object.defineProperty(this, 'port2', { value: b, enumerable: true });
    }
    force(win, 'MessagePort', MessagePort);
    force(win, 'MessageChannel', MessageChannel);
    /* ---- other frames: each page has its own script engine, so a
     * frame's window is a stand-in whose postMessage goes through the
     * browser (__nsframepost) as JSON; MessagePorts sent along keep
     * working across pages by id (__nsportown/__nsportpost) */
    (function () {
      var hasX = typeof win.__nsframepost === 'function';
      var portsById = Object.create(null);
      function newId() { return Math.floor(Math.random() * 9007199254740991) + 1; }
      function own(p) {
        if (!p._id) p._id = newId();
        portsById[p._id] = p;
        if (hasX) win.__nsportown(p._id, true);
        return p._id;
      }
      /* the transferable ports in a transfer list */
      function portList(t) {
        var out = [];
        if (t && typeof t.length === 'number') for (var i = 0; i < t.length; i++) if (t[i] instanceof MessagePort) out.push(t[i]);
        return out;
      }
      /* a port leaves this page: its peer here talks to it by id */
      function sendPort(p) {
        var peer;
        if (p._other) { var q = p._other; q._other = null; q._rid = own(p); peer = own(q); p._other = null; }
        else { peer = p._rid || 0; if (!p._id) p._id = newId(); }
        if (p._id) { delete portsById[p._id]; if (hasX) win.__nsportown(p._id, false); }
        p._closed = true;
        var q = []; p._q.splice(0).forEach(function (m) { try { q.push(enc(m[0], [], [])); } catch (e) { /* drop */ } });
        return { id: p._id, peer: peer, q: q };
      }
      function adopt(d) {
        var p = new MessagePort();
        p._id = d.id; p._rid = d.peer || 0;
        own(p);
        if (d.q && d.q.length) d.q.forEach(function (m) { p._q.push([dec(m, []), []]); });
        return p;
      }
      var TA = ['Int8Array', 'Uint8Array', 'Uint8ClampedArray', 'Int16Array', 'Uint16Array', 'Int32Array', 'Uint32Array', 'Float32Array', 'Float64Array', 'DataView'];
      function enc(v, ports, seen) {
        if (v === undefined) return { '\u0001u': 1 };
        if (v === null || typeof v !== 'object') {
          if (typeof v === 'function' || typeof v === 'symbol') throw new win.DOMException('could not be cloned', 'DataCloneError');
          if (typeof v === 'number' && !isFinite(v)) return { '\u0001n': String(v) };
          if (typeof v === 'bigint') return { '\u0001b': String(v) };
          return v;
        }
        if (v instanceof MessagePort) { var i = ports.indexOf(v); if (i < 0) throw new win.DOMException('port not in transfer list', 'DataCloneError'); return { '\u0001p': i }; }
        if (seen.indexOf(v) >= 0) throw new win.DOMException('cyclic data', 'DataCloneError');
        if (v instanceof Date) return { '\u0001d': v.getTime() };
        if (v instanceof RegExp) return { '\u0001r': [v.source, v.flags] };
        if (v instanceof ArrayBuffer) return { '\u0001a': Array.prototype.slice.call(new Uint8Array(v)) };
        if (ArrayBuffer.isView(v)) {
          var nm = v instanceof DataView ? 'DataView' : v.constructor.name;
          return { '\u0001t': nm, v: Array.prototype.slice.call(new Uint8Array(v.buffer, v.byteOffset, v.byteLength)) };
        }
        if (v.nodeType !== undefined && typeof v.cloneNode === 'function') throw new win.DOMException('could not be cloned', 'DataCloneError');
        seen.push(v);
        var o;
        if (v instanceof Map) { o = { '\u0001m': [] }; v.forEach(function (x, k) { o['\u0001m'].push([enc(k, ports, seen), enc(x, ports, seen)]); }); }
        else if (v instanceof Set) { o = { '\u0001s': [] }; v.forEach(function (x) { o['\u0001s'].push(enc(x, ports, seen)); }); }
        else if (Array.isArray(v)) { o = []; for (var j = 0; j < v.length; j++) o.push(enc(v[j], ports, seen)); }
        else if (v instanceof Error) o = { '\u0001e': [v.name, v.message] };
        else { o = {}; for (var k in v) if (Object.prototype.hasOwnProperty.call(v, k)) { var x = v[k]; if (typeof x !== 'function') o[k] = enc(x, ports, seen); } }
        seen.pop();
        return o;
      }
      function dec(v, ports) {
        if (v === null || typeof v !== 'object') return v;
        if (Array.isArray(v)) return v.map(function (x) { return dec(x, ports); });
        if ('\u0001u' in v) return undefined;
        if ('\u0001n' in v) return Number(v['\u0001n']);
        if ('\u0001b' in v) return typeof BigInt === 'function' ? BigInt(v['\u0001b']) : 0;
        if ('\u0001p' in v) return ports[v['\u0001p']];
        if ('\u0001d' in v) return new Date(v['\u0001d']);
        if ('\u0001r' in v) return new RegExp(v['\u0001r'][0], v['\u0001r'][1]);
        if ('\u0001a' in v) return new Uint8Array(v['\u0001a']).buffer;
        if ('\u0001t' in v) { var b = new Uint8Array(v.v).buffer, C = win[v['\u0001t']] || Uint8Array; return C === DataView ? new DataView(b) : new C(b); }
        if ('\u0001m' in v) { var m = new Map(); v['\u0001m'].forEach(function (e) { m.set(dec(e[0], ports), dec(e[1], ports)); }); return m; }
        if ('\u0001s' in v) { var s = new Set(); v['\u0001s'].forEach(function (e) { s.add(dec(e, ports)); }); return s; }
        if ('\u0001e' in v) { var E = win[v['\u0001e'][0]]; var er = typeof E === 'function' ? new E(v['\u0001e'][1]) : new Error(v['\u0001e'][1]); return er; }
        var o = {};
        for (var k in v) o[k] = dec(v[k], ports);
        return o;
      }
      function pack(data, transfer) {
        var ports = portList(transfer);
        var d = enc(data, ports, []);
        return JSON.stringify({ d: d, p: ports.map(sendPort) });
      }
      function unpack(text) {
        var m = JSON.parse(text), ports = (m.p || []).map(adopt);
        return [dec(m.d, ports), ports];
      }
      /* a port whose peer is on another page */
      var localPost = MessagePort.prototype.postMessage;
      MessagePort.prototype.postMessage = function (data, transfer) {
        if (transfer && !Array.isArray(transfer) && transfer.transfer) transfer = transfer.transfer;
        if (this._rid && hasX) {
          if (this._closed) return;
          win.__nsportpost(this._rid, pack(data, transfer));
          return;
        }
        return localPost.call(this, data, transfer);
      };
      var localClose = MessagePort.prototype.close;
      MessagePort.prototype.close = function () {
        if (this._id) { delete portsById[this._id]; if (hasX) win.__nsportown(this._id, false); }
        return localClose.call(this);
      };
      var myOrigin;
      function originOf(u) { try { return String(new URL(u, win.location.href).origin).replace(/^(https:\/\/[^\/]*):443$|^(http:\/\/[^\/]*):80$/, '$1$2'); } catch (e) { return ''; } }
      myOrigin = originOf(String(win.location.href)) || String(win.location.origin || '');
      function secErr() { return new win.DOMException('Blocked a frame from accessing a cross-origin frame.', 'SecurityError'); }
      var info = hasX ? win.__nsframeinfo() : [0, '', '', 0];
      /* a window in another frame */
      function Remote(to, el, url, parent, top) { this._to = to; this._el = el; this._url = url; this._p = parent; this._t = top; }
      var RP = Remote.prototype;
      RP.postMessage = function (data, a, b) {
        var torigin = '*', transfer = b;
        if (a && typeof a === 'object' && !Array.isArray(a)) { torigin = a.targetOrigin || '/'; transfer = a.transfer; }
        else if (a !== undefined) torigin = String(a);
        if (arguments.length < 2) throw new TypeError("Failed to execute 'postMessage' on 'Window': 2 arguments required");
        if (torigin !== '*' && torigin !== '/' && !originOf(torigin)) throw new win.DOMException("Invalid target origin '" + torigin + "'", 'SyntaxError');
        var text = pack(data, transfer);
        if (hasX && this._to >= 0) win.__nsframepost(this._to, this._to === 3 ? this._id : this._el, text, myOrigin, torigin);
      };
      function url(r) { return typeof r._url === 'function' ? r._url() : r._url; }
      Object.defineProperties(RP, {
        window: { get: function () { return this; } },
        self: { get: function () { return this; } },
        frames: { get: function () { return this; } },
        parent: { get: function () { return this._p ? this._p() : this; } },
        top: { get: function () { return this._t ? this._t() : this; } },
        opener: { get: function () { return null; } },
        closed: { get: function () { return this._el ? !this._el.isConnected : false; } },
        length: { get: function () { return (hasX && this._to >= 0 && win.__nsframefind(this._to, this._to === 3 ? this._id : this._el)) || 0; } },
        frameElement: { get: function () { return null; } },
        document: { get: function () {
          var d = this._el && this._el.contentDocument;
          if (d) return d;
          if (this._el && !this._el.isConnected) return null;
          throw secErr();
        } },
        location: { get: function () {
          return this._loc || (this._loc = new FrameLocation(this));
        }, set: function (v) { go(this, v); } }
      });
      /* its address.  A page can send its own frames elsewhere, but not
       * the window it is in (frame-busting scripts): ignored */
      function go(r, v) {
        var u;
        if (r._to !== 2 || !r._el.isConnected) return;
        try { u = new win.URL(String(v), doc.baseURI || win.location.href).href; }
        catch (e) { throw new win.DOMException("'" + v + "' is not a valid URL.", 'SyntaxError'); }
        if (/^javascript:/i.test(u)) return;
        /* (one that is blank has no window yet) */
        if (!win.__nsformnav(u, false, null, '', r._el)) r._el.src = u;
      }
      function FrameLocation(r) { Object.defineProperty(this, '_r', { value: r }); }
      Object.defineProperty(FrameLocation.prototype, 'href', { configurable: true, enumerable: true,
        get: function () { var r = this._r, u = url(r); if (!sameOrigin(r)) throw secErr(); return u || 'about:blank'; },
        set: function (v) { go(this._r, v); } });
      ['protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash', 'origin'].forEach(function (k) {
        Object.defineProperty(FrameLocation.prototype, k, { configurable: true, enumerable: true,
          get: function () { return new win.URL(this.href)[k]; },
          set: k === 'origin' ? undefined : function (v) { var u = new win.URL(this.href); u[k] = v; go(this._r, u.href); } });
      });
      def(FrameLocation.prototype, 'replace', function (v) { go(this._r, v); });
      def(FrameLocation.prototype, 'assign', function (v) { go(this._r, v); });
      def(FrameLocation.prototype, 'reload', function () { go(this._r, this.href); });
      force(FrameLocation.prototype, 'toString', function () { return this.href; });
      RP.focus = RP.blur = RP.close = function () {};
      /* frames of another window, by name or number: parent.frames['x'].
       * What the stand-in does not have is asked for here */
      var numbered = Object.create(null), noFrame = /^(then|constructor|toJSON|nodeType|_\w+)$/;
      function byNumber(id, url, up) {
        var r = numbered[id];
        if (!r) {
          r = numbered[id] = new Remote(3, null, url, up, function () { return win.top; });
          r._id = id;
        } else if (url) r._url = url;
        return r;
      }
      if (hasX && typeof Proxy === 'function') Object.setPrototypeOf(RP, new Proxy(Object.prototype, {
        get: function (t, k, r) {
          if (k in t) return Reflect.get(t, k, r);
          if (typeof k !== 'string' || !(r instanceof Remote) || !(r._to >= 0) || noFrame.test(k)) return undefined;
          var f = win.__nsframefind(r._to, r._to === 3 ? r._id : r._el, k);
          return f ? byNumber(f[0], f[1], function () { return r; }) : undefined;
        }
      }));
      /* a same-origin (or blank) frame's language builtins: pages take
       * pristine JSON, Array... from a fresh iframe; here they are this
       * page's own */
      function sameOrigin(r) {
        var u = r._to === 2 && win.__nsframeurl ? win.__nsframeurl(r._el) : undefined;
        if (u !== undefined) return u !== false;
        u = String(url(r) || ''); return !u || /^(about|javascript):/i.test(u) || originOf(u) === myOrigin;
      }
      ['Object', 'Function', 'Array', 'Number', 'Boolean', 'String', 'Symbol', 'Date', 'Promise', 'RegExp', 'Error', 'TypeError',
        'RangeError', 'SyntaxError', 'ReferenceError', 'EvalError', 'URIError', 'JSON', 'Math', 'Intl', 'Reflect', 'Proxy', 'Map', 'Set',
        'WeakMap', 'WeakSet', 'ArrayBuffer', 'DataView', 'Int8Array', 'Uint8Array', 'Uint8ClampedArray', 'Int16Array', 'Uint16Array',
        'Int32Array', 'Uint32Array', 'Float32Array', 'Float64Array', 'BigInt', 'BigInt64Array', 'BigUint64Array', 'parseInt', 'parseFloat',
        'isNaN', 'isFinite', 'encodeURIComponent', 'decodeURIComponent', 'encodeURI', 'decodeURI', 'escape', 'unescape', 'eval',
        'console', 'setTimeout', 'clearTimeout', 'setInterval', 'clearInterval', 'navigator', 'URL', 'URLSearchParams', 'TextEncoder',
        'TextDecoder', 'Blob', 'crypto', 'performance', 'atob', 'btoa', 'fetch', 'XMLHttpRequest', 'Event', 'CustomEvent', 'Image',
        'Node', 'Element', 'HTMLElement', 'Document', 'getComputedStyle', 'requestAnimationFrame', 'cancelAnimationFrame',
        'CSSStyleDeclaration', 'EventTarget', 'MutationObserver', 'DOMParser', 'HTMLIFrameElement', 'HTMLScriptElement', 'screen',
        'localStorage', 'sessionStorage', 'matchMedia', 'innerWidth', 'innerHeight', 'requestIdleCallback'].forEach(function (k) {
        if (!(k in globalThis) && !(k in win)) return;
        Object.defineProperty(RP, k, { configurable: true, get: function () {
          if (!sameOrigin(this)) throw secErr();
          return k in win ? win[k] : globalThis[k];
        } });
      });
      var parentW = null, topW = null;
      if (info[0] > 0) {
        topW = new Remote(1, null, info[2], null, null);
        parentW = info[0] === 1 ? topW : new Remote(0, null, info[1], function () { return topW; }, function () { return topW; });
        force(win, 'parent', parentW);
        force(win, 'top', topW);
      }
      /* A frame without an address is about:blank: the page that made it may
       * write a document into it and load scripts there.  NetSurf opens no
       * window for it; it gets a document of its own here (not shown), and
       * its scripts run with the frame's window as theirs. */
      var blanks = new WeakMap();
      function isBlank(el) {
        if (!el.isConnected || !/^(about:blank([?#].*)?|javascript:.*)?$/i.test(String(el.getAttribute('src') || '').trim())) return false;
        var sb = el.getAttribute('sandbox');
        return sb === null || /(^|\s)allow-same-origin(\s|$)/i.test(sb);
      }
      function runIn(w, d, code, src) {
        try { (new Function('__w', 'document', 'with(__w){(function(){' + code + '\n}).call(__w)}' + (src ? '\n//# sourceURL=' + src : '')))(w, d); }
        catch (e) { if (win.console) console.error(String(e && e.stack ? e + '\n' + e.stack : e)); }
      }
      function blankDoc(el) {
        if (!isBlank(el)) { blanks.delete(el); return null; }
        var d = blanks.get(el);
        if (d) return d;
        var html = el.getAttribute('srcdoc');
        d = html === null ? doc.implementation.createHTMLDocument('') : new win.DOMParser().parseFromString(html, 'text/html');
        blanks.set(el, d);
        var w = el.contentWindow, seen = new WeakSet();
        var sb = el.getAttribute('sandbox'), quiet = sb !== null && !/(^|\s)allow-scripts(\s|$)/i.test(sb);
        function run(sc) {
          var t = sc.getAttribute('type'), src = sc.getAttribute('src');
          if (quiet) return;
          if (t && !/^\s*((text|application)\/(x-)?(java|ecma)script)?\s*$/i.test(t)) return;
          if (src === null) { runIn(w, d, sc.textContent); return; }
          function done(ok) { sc.dispatchEvent(new win.Event(ok ? 'load' : 'error')); }
          var u;
          try { u = new win.URL(src, doc.baseURI || win.location.href).href; } catch (e) { setTimeout(done, 0, false); return; }
          win.fetch(u, { mode: 'no-cors' }).then(function (r) { if (!r.ok) throw r; return r.text(); }).then(function (code) {
            if (!el.isConnected) return;
            runIn(w, d, code, u);
            done(true);
          }, function () { if (el.isConnected) done(false); });
        }
        function scan() {
          var l = Array.prototype.slice.call(d.getElementsByTagName('script'));
          for (var i = 0; i < l.length; i++) {
            /* (one without source or text yet is looked at again) */
            if (seen.has(l[i]) || (!l[i].hasAttribute('src') && !l[i].textContent)) continue;
            seen.add(l[i]);
            run(l[i]);
          }
        }
        var close = d.close;
        d.close = function () { close.call(d); scan(); };
        Object.defineProperty(d, 'defaultView', { configurable: true, get: function () { return el.isConnected ? w : null; } });
        new win.MutationObserver(scan).observe(d, { childList: true, subtree: true });
        if (html !== null) scan();
        return d;
      }
      /* srcdoc: the document a frame without an address starts with (its
       * load event comes from html_frame_inserted) */
      if (win.HTMLIFrameElement) Object.defineProperty(win.HTMLIFrameElement.prototype, 'srcdoc', { configurable: true, enumerable: true,
        get: function () { return this.getAttribute('srcdoc') || ''; },
        set: function (v) {
          var el = this;
          el.setAttribute('srcdoc', String(v));
          blanks.delete(el);
          if (isBlank(el)) setTimeout(function () { if (isBlank(el)) el.dispatchEvent(new win.Event('load')); }, 0);
        } });
      if (doc) doc.addEventListener('load', function (e) {
        var el = e.target;
        if (el && el.localName === 'iframe' && el.hasAttribute('srcdoc')) blankDoc(el);
      }, true);
      win.__nsblankdoc = blankDoc;
      Object.defineProperty(win, '__nsblankdoc', { enumerable: false });
      /* events on such a window stay with it */
      ['addEventListener', 'removeEventListener', 'dispatchEvent'].forEach(function (k) {
        Object.defineProperty(RP, k, { configurable: true, get: function () {
          var self = this;
          if (!sameOrigin(this)) throw secErr();
          return function () { var t = self._ev || (self._ev = new win.EventTarget()); return t[k].apply(t, arguments); };
        } });
      });
      /* an iframe's window */
      var cw = new WeakMap();
      var IF = win.HTMLIFrameElement && win.HTMLIFrameElement.prototype;
      if (IF) Object.defineProperty(IF, 'contentWindow', { configurable: true, enumerable: true, get: function () {
        if (!this.isConnected) return null;
        var r = cw.get(this), el = this;
        if (!r) {
          r = new Remote(2, el, function () { return win.__nsframeurl && win.__nsframeurl(el) || el.src || 'about:blank'; }, function () { return win; }, function () { return win.top; });
          cw.set(this, r);
        }
        return r;
      } });
      /* window.frames: the window itself, with its iframes by name and
       * number.  (Not on the window: every global a script looks for would
       * be asked about.) */
      force(win, 'frames', typeof Proxy !== 'function' || !doc ? win : new Proxy(win, {
        get: function (t, k) {
          if (typeof k === 'string') {
            var l = null, e;
            if (/^\d+$/.test(k)) { l = doc.getElementsByTagName('iframe'); return l[k] ? l[k].contentWindow : undefined; }
            if (k === 'length') return doc.getElementsByTagName('iframe').length;
            if (!(k in t) && k) {
              l = doc.getElementsByTagName('iframe');
              for (var i = 0; i < l.length; i++) { e = l[i]; if (e.getAttribute('name') === k) return e.contentWindow; }
              return undefined;
            }
          }
          return t[k];
        },
        set: function (t, k, v) { t[k] = v; return true; }
      }));
      if (doc) forceGetter(win, 'length', function () { return doc.getElementsByTagName('iframe').length; });
      /* windows this page opened, and the one that opened it: over there
       * is another engine too (__nspopup in ns_web.c) */
      var popups = Object.create(null), named = Object.create(null), openerW = null;
      function Popup(id) { this._id = id; this._shut = false; }
      var PP = Popup.prototype = Object.create(RP);
      function there(p) { return p._id === null ? undefined : win.__nspopup(2, p._id); }
      function goTo(p, v) {
        var u;
        try { u = new win.URL(String(v), win.document.baseURI || win.location.href).href; } catch (e) { throw new win.DOMException("'" + v + "' is not a valid URL.", 'SyntaxError'); }
        if (/^(javascript|about|data):/i.test(u) || p._shut) return;
        if (p._id === null) {
          var id = win.__nspopup(1, 0, u);
          if (id) { p._id = id; popups[id] = p; } else p._shut = true;
        } else win.__nspopup(3, p._id, u);
      }
      /* its url: '' while it is blank; another origin's is not to be seen */
      function urlOf(p) { var u = there(p); if (u === false) throw secErr(); return u || 'about:blank'; }
      PP.postMessage = function (data, a, b) {
        var torigin = '/', transfer = b;
        if (a && typeof a === 'object' && !Array.isArray(a)) { torigin = a.targetOrigin || '/'; transfer = a.transfer; }
        else if (a !== undefined) torigin = String(a);
        if (torigin !== '*' && torigin !== '/' && !originOf(torigin)) throw new win.DOMException("Invalid target origin '" + torigin + "'", 'SyntaxError');
        var text = pack(data, transfer);
        if (this._id !== null) win.__nspopup(5, this._id, text, torigin);
      };
      PP.close = function () { this._shut = true; if (this._id) win.__nspopup(4, this._id); };
      PP.focus = PP.blur = PP.print = PP.stop = PP.moveTo = PP.moveBy = PP.resizeTo = PP.resizeBy = function () {};
      Object.defineProperties(PP, {
        _url: { get: function () { return there(this) === false ? 'x:' : there(this) || ''; } },
        closed: { get: function () { return this._shut || (this._id !== null && there(this) === null); } },
        parent: { get: function () { return this; } },
        top: { get: function () { return this; } },
        opener: { get: function () { return this._id === 0 ? null : win; } },
        document: { get: function () {
          urlOf(this);
          /* (what is written into a blank window is not shown) */
          if (!this._doc) { this._doc = doc.implementation.createHTMLDocument(''); this._doc.write = this._doc.writeln = this._doc.close = this._doc.open = function () {}; }
          return this._doc;
        } },
        location: { configurable: true, get: function () {
          var p = this, l = {
            replace: function (v) { goTo(p, v); }, assign: function (v) { goTo(p, v); },
            reload: function () { goTo(p, urlOf(p)); }, toString: function () { return urlOf(p); }
          };
          Object.defineProperty(l, 'href', { enumerable: true, get: function () { return urlOf(p); }, set: function (v) { goTo(p, v); } });
          ['protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash', 'origin'].forEach(function (k) {
            Object.defineProperty(l, k, { enumerable: true, get: function () { var u = urlOf(p); return u === 'about:blank' ? (k === 'protocol' ? 'about:' : k === 'origin' ? 'null' : k === 'pathname' ? 'blank' : '') : new win.URL(u)[k]; } });
          });
          return l;
        }, set: function (v) { goTo(this, v); } }
      });
      if (typeof win.__nspopup === 'function') {
        if (info[0] === 0 && win.__nspopup(2, 0) !== null) openerW = new Popup(0);
        force(win, '__nsopenw', function (url, name, feat) {
          name = name === undefined || name === null ? '' : String(name);
          var old = name && named[name];
          if (old && !old.closed) { if (url) goTo(old, url); return old; }
          var may = win.__nspopup(0, 0);
          if (may !== 1) return may;
          var p = new Popup(null);
          if (url) goTo(p, url);
          if (p._shut) return 0;
          if (name && !/^_/.test(name)) named[name] = p;
          return p;
        });
        force(win, '__nsopener', openerW);
      }
      function windowEvent(data, origin, source, ports) {
        var e = new win.MessageEvent('message', { data: data, origin: origin, source: source });
        try { Object.defineProperty(e, 'ports', { value: ports || [], configurable: true }); } catch (x) { /* ignore */ }
        /* the browser delivers it: a trusted event (DOM 2.2; Turnstile
         * ignores untrusted messages from its frame) */
        try { Object.defineProperty(e, 'isTrusted', { value: true, configurable: true, enumerable: true }); } catch (x) { /* ignore */ }
        win.dispatchEvent(e);
      }
      force(win, '__nsframemsg', function (kind, text, origin, torigin, srcEl, portId) {
        var r;
        try { r = unpack(text); } catch (e) { if (win.console) console.log('message: ' + e); return; }
        if (kind === 3) {
          var p = portsById[portId];
          if (p && !p._closed) { p._q.push([r[0], r[1]]); p._kick(); }
          return;
        }
        if (torigin === '/' ? origin !== myOrigin : (torigin !== '*' && originOf(torigin) !== myOrigin)) return;
        var src = kind === 0 ? (srcEl ? srcEl.contentWindow : null) : kind === 1 ? parentW : kind === 2 && portId ? byNumber(portId, origin, function () { return win.top; }) : kind === 4 ? popups[portId] || null : kind === 5 ? openerW : null;
        windowEvent(r[0], origin, src, r[1]);
      });
      Object.defineProperty(win, '__nsframemsg', { enumerable: false });
      force(win, 'postMessage', function (data, a, b) {
        var transfer = b;
        if (a && typeof a === 'object' && !Array.isArray(a)) transfer = a.transfer;
        var ports = portList(transfer), v = clone(data);
        setTimeout(function () {
          try { windowEvent(v, myOrigin, win, ports); } catch (ex) { if (win.console) console.log('postMessage: ' + ex); }
        }, 0);
      });
    })();
    /* Worker: its script runs on this thread, as a function whose locals
     * are the worker globals (self, postMessage, importScripts...), so it
     * does not touch the page's globals.  Messages are cloned tasks both
     * ways, as in browsers.  importScripts is synchronous: the literal
     * URLs in the source are fetched before it runs. */
    (function () {
      function loadText(url, cb) {
        if (/^blob:/i.test(url)) {
          var b = blobs[url];
          setTimeout(function () { if (b && b._b) cb(null, utf8dec(b._b)); else cb(new Error('cannot load ' + url)); }, 0);
          return;
        }
        win.fetch(url).then(function (r) {
          if (!r.ok) throw new Error('HTTP ' + r.status + ' loading ' + url);
          return r.text();
        }).then(function (t) { cb(null, t); }, function (e) { cb(e); });
      }
      function abs(u, base) { try { return new win.URL(String(u), base).href; } catch (e) { return String(u); } }
      function errEvent(w, ex) {
        var e = { type: 'error', message: String(ex && ex.message || ex), error: ex, filename: w._url, lineno: 0, colno: 0,
          defaultPrevented: false, preventDefault: function () { this.defaultPrevented = true; } };
        if (win.console) console.log('Worker ' + w._url.slice(0, 120) + ': ' + (ex && ex.stack ? ex + ' @ ' + String(ex.stack).replace(/\n/g, ' | ').slice(0, 300) : ex));
        w.dispatchEvent(e);
      }
      var GLOBALS = ['self', 'globalThis', 'window', 'document', 'parent', 'top', 'frames', 'opener', 'postMessage', 'close',
        'importScripts', 'addEventListener', 'removeEventListener', 'dispatchEvent', 'location', 'name',
        'WorkerGlobalScope', 'DedicatedWorkerGlobalScope', 'onmessage', 'onerror', 'localStorage', 'sessionStorage', 'onmessageerror'];
      var NOWORKER = /^(document|alert|confirm|prompt|print|open|history|localStorage|sessionStorage|frameElement|customElements|getComputedStyle|scroll|scrollTo|scrollBy|innerWidth|innerHeight|outerWidth|outerHeight|screen|screenX|screenY|scrollX|scrollY|pageXOffset|pageYOffset|devicePixelRatio|visualViewport|matchMedia|getSelection|requestAnimationFrame|cancelAnimationFrame|HTML\w*Element|Document|Node|Element|Text|Comment|Window)$/;
      function WorkerGlobalScope() { throw new TypeError('Illegal constructor'); }
      WorkerGlobalScope.prototype = Object.create(ET.prototype);
      function DedicatedWorkerGlobalScope() { throw new TypeError('Illegal constructor'); }
      DedicatedWorkerGlobalScope.prototype = Object.create(WorkerGlobalScope.prototype);
      Object.defineProperty(DedicatedWorkerGlobalScope.prototype, 'onmessage', { configurable: true,
        get: function () { return this._onm || null; }, set: function (f) { this._onm = f; } });
      DedicatedWorkerGlobalScope.prototype.dispatchEvent = function (e) {
        var l = this.__ls && this.__ls[e.type], self = this;
        if (l) l.slice().forEach(function (f) { typeof f === 'function' ? f.call(self, e) : f.handleEvent(e); });
        if (e.type === 'message' && typeof this._onm === 'function') this._onm.call(this, e);
        return true;
      };

      function start(w, code) {
        var g = Object.create(DedicatedWorkerGlobalScope.prototype), scripts = {};
        ET.call(g);
        w._g = g;
        var loc = new win.URL(/^blob:/i.test(w._url) ? String(win.location.href) : w._url);
        g.postMessage = function (data, transfer) {
          if (w._dead) return;
          var d = clone(data), ports = xferPorts(transfer);
          setTimeout(function () { if (!w._dead) w._toPage(msgEvent(d, w, { ports: ports })); }, 0);
        };
        /* the language and web APIs a worker has (not the page's DOM) */
        var objs = [];
        [win, globalThis].forEach(function (r) { for (var o = r; o && o !== Object.prototype; o = Object.getPrototypeOf(o)) if (objs.indexOf(o) < 0) objs.push(o); });
        objs.forEach(function (o) {
          Object.getOwnPropertyNames(o).forEach(function (k) {
            if (k in g || GLOBALS.indexOf(k) >= 0 || /^(__|on)/.test(k) || NOWORKER.test(k)) return;
            var v;
            try { v = k in win ? win[k] : globalThis[k]; Object.defineProperty(g, k, { value: v, writable: true, configurable: true }); } catch (e) { /* ignore */ }
          });
        });
        g.close = function () { w._dead = true; };
        g.importScripts = function () {
          for (var i = 0; i < arguments.length; i++) {
            var u = abs(arguments[i], w._base);
            if (!(u in scripts)) throw new (win.DOMException || Error)("Failed to execute 'importScripts': '" + u + "' could not be loaded.", 'NetworkError');
            run(scripts[u]);
          }
        };
        g.location = { href: loc.href, protocol: loc.protocol, host: loc.host, hostname: loc.hostname, port: loc.port,
          pathname: loc.pathname, search: loc.search, hash: loc.hash, origin: loc.origin, toString: function () { return this.href; } };
        g.name = w._name;
        g.onerror = null; g.onmessageerror = null;
        var env = {
          self: g, globalThis: g, window: undefined, document: undefined, parent: undefined, top: undefined, frames: undefined, opener: undefined,
          postMessage: g.postMessage, close: g.close, importScripts: g.importScripts,
          addEventListener: function (t, f, o) { return g.addEventListener(t, f, o); },
          removeEventListener: function (t, f, o) { return g.removeEventListener(t, f, o); },
          dispatchEvent: function (e) { return g.dispatchEvent(e); },
          location: g.location, name: g.name, WorkerGlobalScope: WorkerGlobalScope, DedicatedWorkerGlobalScope: DedicatedWorkerGlobalScope,
          onmessage: undefined, onerror: undefined, onmessageerror: null, localStorage: undefined, sessionStorage: undefined
        };
        function run(src) {
          /* a bare `onmessage = f` at the top level lands on the page's
           * window: move it to the worker scope */
          var wm = win.onmessage, we = win.onerror;
          var f = new Function(GLOBALS.join(','), src + '\n;return [typeof onmessage === "function" ? onmessage : undefined];');
          var r = f.apply(g, GLOBALS.map(function (k) { return env[k]; }));
          if (win.onmessage !== wm) { if (typeof win.onmessage === 'function') g.onmessage = win.onmessage; win.onmessage = wm; }
          if (win.onerror !== we) { g.onerror = win.onerror; win.onerror = we; }
          if (r && typeof r[0] === 'function' && !g._onm) g.onmessage = r[0];
        }
        /* fetch the importScripts URLs written as literals */
        var re = /importScripts\s*\(([^)]*)\)/g, m, want = [];
        while ((m = re.exec(code))) {
          var lit = /(["'`])((?:(?!\1)[^\\]|\\.)*)\1/g, q;
          while ((q = lit.exec(m[1]))) want.push(abs(q[2], w._base));
        }
        var left = want.length;
        function go() {
          if (w._dead) return;
          /* an importScripts statement with literal URLs is replaced by
           * the scripts themselves, so their globals share one scope */
          code = code.replace(/(^|[;{}\n]\s*)importScripts\s*\(([^()]*)\)\s*;?/g, function (all, pre, args) {
            var lit = /(["'`])((?:(?!\1)[^\\]|\\.)*)\1\s*(,|$)/g, q, out = [], rest = args.replace(/\s+/g, '');
            while ((q = lit.exec(args))) { var u = abs(q[2], w._base); if (!(u in scripts)) return all; out.push(scripts[u]); }
            if (!out.length || rest.replace(/(["'`])((?:(?!\1)[^\\]|\\.)*)\1,?/g, '') !== '') return all;
            return pre + '\n;' + out.join('\n;') + '\n;';
          });
          try { run(code); } catch (ex) { w._dead = true; errEvent(w, ex); return; }
          w._ready = true;
          var q = w._q; w._q = [];
          q.forEach(function (d) { deliver(w, d); });
        }
        if (!left) { go(); return; }
        want.forEach(function (u) {
          loadText(u, function (e, t) { if (!e) scripts[u] = t; if (--left === 0) go(); });
        });
      }
      function deliver(w, d) {
        setTimeout(function () {
          if (w._dead) return;
          try { w._g.dispatchEvent(msgEvent(d[0], w._g, { ports: d[1] })); } catch (ex) {
            var h = w._g.onerror;
            if (typeof h === 'function') try { if (h.call(w._g, String(ex && ex.message || ex), w._url, 0, 0, ex) === true) return; } catch (x) { /* ignore */ }
            errEvent(w, ex);
          }
        }, 0);
      }
      var Worker = sub(function Worker(url, opts) {
        if (!(this instanceof Worker)) throw new TypeError("Failed to construct 'Worker': Please use the 'new' operator");
        ET.call(this);
        var w = this;
        this._url = abs(url, win.location.href);
        this._base = /^blob:/i.test(this._url) ? String(win.location.href) : this._url;
        this._name = opts && opts.name ? String(opts.name) : '';
        this._q = []; this._ready = false; this._dead = false;
        this.onmessage = null; this.onerror = null; this.onmessageerror = null;
        loadText(this._url, function (e, code) {
          if (w._dead) return;
          if (!e && opts && opts.type === 'module') {
            /* a module that is one file (bundlers make those) is a strict script */
            if (/(^|[;}\n])\s*(import\s*["'{*\w]|export\s*[{*\w])|\bimport\.meta\b/.test(code)) e = new SyntaxError('module workers with imports are not supported');
            else code = '"use strict";' + code;
          }
          if (e) { w._dead = true; errEvent(w, e); return; }
          start(w, code);
        });
      });
      Worker.prototype.postMessage = function (data, transfer) {
        if (this._dead) return;
        var d = [clone(data), xferPorts(transfer)];
        if (this._ready) deliver(this, d); else this._q.push(d);
      };
      Worker.prototype.terminate = function () { this._dead = true; this._q = []; };
      /* a worker here starts at once, so its first messages can come
       * before the page listens: keep them until it does */
      Worker.prototype._toPage = function (e) {
        var l = this.__ls && this.__ls.message;
        if ((!l || !l.length) && !this._onm) { if (!this._early) this._early = []; if (this._early.length < 100) this._early.push(e); return; }
        this.dispatchEvent(e);
      };
      Worker.prototype._flushEarly = function () {
        var q = this._early, self = this;
        if (!q || !q.length) return;
        this._early = null;
        setTimeout(function () { q.forEach(function (e) { if (!self._dead) self.dispatchEvent(e); }); }, 0);
      };
      Object.defineProperty(Worker.prototype, 'onmessage', { configurable: true,
        get: function () { return this._onm || null; },
        set: function (f) { this._onm = typeof f === 'function' ? f : null; if (this._onm) this._flushEarly(); } });
      Worker.prototype.addEventListener = function (t, f, o) {
        ET.prototype.addEventListener.call(this, t, f, o);
        if (t === 'message') this._flushEarly();
      };
      force(win, 'Worker', Worker);
    })();
    /* BroadcastChannel: between channels of one name in this page */
    var chans = {};
    var BroadcastChannel = sub(function BroadcastChannel(name) {
      if (!(this instanceof BroadcastChannel)) throw new TypeError("Failed to construct 'BroadcastChannel': Please use the 'new' operator");
      ET.call(this);
      Object.defineProperty(this, 'name', { value: String(name), enumerable: true });
      this._closed = false;
      (chans[this.name] = chans[this.name] || []).push(this);
    });
    BroadcastChannel.prototype.postMessage = function (data) {
      if (this._closed) throw win.__nsDOMErr('InvalidStateError');
      var self = this, list = (chans[this.name] || []).filter(function (c) { return c !== self && !c._closed; });
      setTimeout(function () { list.forEach(function (c) { if (!c._closed) c.dispatchEvent(msgEvent(clone(data), c)); }); }, 0);
    };
    BroadcastChannel.prototype.close = function () {
      this._closed = true;
      var l = chans[this.name]; if (l) { var i = l.indexOf(this); if (i >= 0) l.splice(i, 1); }
    };
    force(win, 'BroadcastChannel', BroadcastChannel);
    /* DOMParser: HTML (XML types are parsed as HTML: no XML parser) */
    force(win, 'DOMParser', function DOMParser() {
      if (!(this instanceof DOMParser)) throw new TypeError("Failed to construct 'DOMParser': Please use the 'new' operator");
    });
    win.DOMParser.prototype.parseFromString = function (str, type) {
      type = String(type);
      if (!/^(text\/html|text\/xml|application\/xml|application\/xhtml\+xml|image\/svg\+xml)$/.test(type)) throw new TypeError("Failed to execute 'parseFromString' on 'DOMParser': The provided value '" + type + "' is not a valid enum value of type SupportedType.");
      var d = doc.implementation.createHTMLDocument('');
      if (win.__nsdocwrite) win.__nsdocwrite(d, String(str));
      return d;
    };
    /* XMLSerializer */
    function esc(t, attr) { t = String(t).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;'); return attr ? t.replace(/"/g, '&quot;') : t; }
    function ser(n) {
      switch (n.nodeType) {
        case 1: return n.outerHTML;
        case 3: return esc(n.data);
        case 4: return '<![CDATA[' + n.data + ']]>';
        case 7: return '<?' + n.target + ' ' + n.data + '?>';
        case 8: return '<!--' + n.data + '-->';
        case 9: case 11: var r = ''; for (var c = n.firstChild; c; c = c.nextSibling) r += ser(c); return r;
        case 10: return '<!DOCTYPE ' + n.name + (n.publicId ? ' PUBLIC "' + n.publicId + '"' : '') + (n.systemId ? (n.publicId ? '' : ' SYSTEM') + ' "' + n.systemId + '"' : '') + '>';
      }
      return '';
    }
    force(win, 'XMLSerializer', function XMLSerializer() {
      if (!(this instanceof XMLSerializer)) throw new TypeError("Failed to construct 'XMLSerializer': Please use the 'new' operator");
    });
    win.XMLSerializer.prototype.serializeToString = function (n) {
      if (!n || typeof n.nodeType !== 'number') throw new TypeError("Failed to execute 'serializeToString' on 'XMLSerializer': parameter 1 is not of type 'Node'.");
      return ser(n);
    };
    /* node constructors: new Text(), new Comment(), new DocumentFragment() */
    function nodeCtor(name, make) {
      var Old = win[name], P = Old && Old.prototype;
      var C = function (a) { return make(a === undefined ? '' : String(a)); };
      if (P) { C.prototype = P; try { Object.defineProperty(P, 'constructor', { value: C, configurable: true, writable: true }); } catch (e) { /* ignore */ } }
      try { Object.defineProperty(C, 'name', { value: name }); } catch (e) { /* ignore */ }
      force(win, name, C);
    }
    nodeCtor('Text', function (d) { return doc.createTextNode(d); });
    nodeCtor('Comment', function (d) { return doc.createComment(d); });
    nodeCtor('DocumentFragment', function () { return doc.createDocumentFragment(); });
    /* ImageData(width, height) / (data, width[, height]) */
    force(win, 'ImageData', function ImageData(a, b, c) {
      var w, h, data;
      if (typeof a === 'number') { w = a >>> 0; h = b >>> 0; data = new Uint8ClampedArray(w * h * 4); }
      else { data = a; w = b >>> 0; h = c === undefined ? (data.length / 4 / w) >>> 0 : c >>> 0; }
      if (!w || !h) throw win.__nsDOMErr('IndexSizeError');
      Object.defineProperty(this, 'width', { value: w, enumerable: true });
      Object.defineProperty(this, 'height', { value: h, enumerable: true });
      Object.defineProperty(this, 'data', { value: data, enumerable: true });
    });
    /* what getImageData returns is one of these too */
    try {
      var idp = Object.getPrototypeOf(doc.createElement('canvas').getContext('2d').createImageData(1, 1));
      win.ImageData.prototype = idp;
      Object.defineProperty(idp, 'constructor', { value: win.ImageData, configurable: true, writable: true });
      Object.defineProperty(idp, Symbol.toStringTag, { value: 'ImageData', configurable: true });
    } catch (e) { /* ignore */ }
    /* nothing behind these: let feature detection see that */
    ['SharedWorker'].concat(typeof win.__nsws_open === 'function' ? [] : ['WebSocket']).concat(['EventSource', 'WorkerGlobalScope', 'DedicatedWorkerGlobalScope',
     'SharedWorkerGlobalScope', 'WorkerLocation', 'WorkerNavigator', 'ApplicationCache', 'MediaController']).forEach(function (k) {
      for (var o = win; o; o = Object.getPrototypeOf(o)) {
        if (Object.prototype.hasOwnProperty.call(o, k)) { try { delete o[k]; } catch (e) { /* ignore */ } }
      }
    });
  })();
  /* <slot>, ShadowRoot, attachShadow */
  (function () {
    var HE = win.HTMLElement;
    if (typeof HE !== 'function' || win.HTMLSlotElement) return;
    function isSlot(el) { return !!el && el.nodeType === 1 && String(el.localName || el.nodeName).toLowerCase() === 'slot'; }
    function HTMLSlotElement() { throw new TypeError('Illegal constructor'); }
    HTMLSlotElement.prototype = Object.create(HE.prototype);
    Object.defineProperty(HTMLSlotElement, Symbol.hasInstance, { value: isSlot });
    function assigned(slot, o) {
      var a = NSFLAT(1, slot) || [], out = [], k;
      if (!(o && o.flatten)) return a;
      if (!a.length) { if (!NSFLAT(2, slot) || slot.getRootNode().nodeType !== 11) return a; for (k = slot.firstChild; k; k = k.nextSibling) if (k.nodeType === 1 || k.nodeType === 3) a.push(k); }
      a.forEach(function (n) { if (isSlot(n) && n.getRootNode().nodeType === 11) out.push.apply(out, assigned(n, o)); else out.push(n); });
      return out;
    }
    var SP = HTMLSlotElement.prototype;
    SP.assignedNodes = function (o) { return assigned(this, o); };
    SP.assignedElements = function (o) { return assigned(this, o).filter(function (n) { return n.nodeType === 1; }); };
    SP.assign = function () {};
    /* parsed <slot>s are not instances of this prototype: give every
     * element the methods (non-slots assign nothing) */
    if (EP) ['assignedNodes', 'assignedElements', 'assign'].forEach(function (m) {
      if (!(m in EP)) Object.defineProperty(EP, m, { configurable: true, writable: true,
        value: function () { return isSlot(this) ? SP[m].apply(this, arguments) : (m === 'assign' ? undefined : []); } });
    });
    def(win, 'HTMLSlotElement', HTMLSlotElement);
    /* CDATASection (only in XML documents, but the interface exists) */
    if (!win.CDATASection && win.Text) {
      var CDS = function CDATASection() { throw new TypeError('Illegal constructor'); };
      CDS.prototype = Object.create(win.Text.prototype, { constructor: { value: CDS, configurable: true, writable: true } });
      Object.defineProperty(CDS, Symbol.hasInstance, { value: function (o) { return !!o && o.nodeType === 4; } });
      def(win, 'CDATASection', CDS);
    }
    var SR = function ShadowRoot() { throw new TypeError('Illegal constructor'); };
    var FPr = doc ? Object.getPrototypeOf(doc.createDocumentFragment()) : Object.prototype;
    var SRP = SR.prototype = Object.create(FPr);
    Object.defineProperty(SRP, 'constructor', { value: SR, configurable: true, writable: true });
    def(win, 'ShadowRoot', SR);
    if (!EP || typeof win.__nsshadow !== 'function') return;
    /* the engine gives roots it made itself (<template shadowrootmode>)
     * this prototype */
    Object.defineProperty(win, '__nsShadowProto', { value: SRP });
    var opts = new WeakMap(), NAMES = /^(article|aside|blockquote|body|div|footer|h[1-6]|header|main|nav|p|section|span)$/;
    function err(n, m) { return win.DOMException ? new win.DOMException(m, n) : new Error(m); }
    force(EP, 'attachShadow', function (init) {
      var nm = String(this.localName || this.nodeName).toLowerCase(), mode = init && init.mode, had = NSFLAT(6, this);
      if (mode !== 'open' && mode !== 'closed') throw new TypeError("Failed to execute 'attachShadow' on 'Element': The provided value is not a valid enum value of type ShadowRootMode.");
      if (nm.indexOf('-') < 0 && !NAMES.test(nm)) throw err('NotSupportedError', "Failed to execute 'attachShadow' on 'Element': This element does not support attachShadow");
      if (had) {
        /* the page's <template shadowrootmode> made it: taken over, empty */
        if (opts.has(had)) throw err('NotSupportedError', "Failed to execute 'attachShadow' on 'Element': Shadow root cannot be created on a host which already hosts a shadow tree.");
        while (had.firstChild) had.removeChild(had.firstChild);
        opts.set(had, init);
        return had;
      }
      var f = (this.ownerDocument || doc).createDocumentFragment();
      Object.setPrototypeOf(f, SRP);
      opts.set(f, init);
      if (!win.__nsshadow(this, f)) throw err('NotSupportedError', "Failed to execute 'attachShadow' on 'Element'");
      return f;
    });
    forceGetter(EP, 'shadowRoot', function () { var f = NSFLAT(6, this); return f && f.mode === 'open' ? f : null; });
    forceGetter(EP, 'assignedSlot', function () { var x = NSFLAT(0, this); return x && x.getRootNode().mode === 'open' ? x : null; });
    var TP = protoWith(doc.createTextNode(''), 'splitText');
    if (TP) forceGetter(TP, 'assignedSlot', function () { var x = NSFLAT(0, this); return x && x.getRootNode().mode === 'open' ? x : null; });
    forceGetter(SRP, 'host', function () { return NSFLAT(7, this); });
    forceGetter(SRP, 'mode', function () { var o = opts.get(this); return o && o.mode === 'closed' ? 'closed' : 'open'; });
    forceGetter(SRP, 'delegatesFocus', function () { var o = opts.get(this); return !!(o && o.delegatesFocus); });
    forceGetter(SRP, 'slotAssignment', function () { return 'named'; });
    ['clonable', 'serializable'].forEach(function (k) { forceGetter(SRP, k, function () { var o = opts.get(this); return !!(o && o[k]); }); });
    forceGetter(SRP, 'activeElement', function () {
      var a = typeof win.__nsactive === 'function' ? win.__nsactive() : null;
      a = a && a.isConnected ? retarget(a, this) : null;
      return a && a.getRootNode() === this ? a : null;
    });
    force(SRP, 'elementFromPoint', function (x, y) {
      var v = win.__nselementFromPoint && +x >= 0 && +y >= 0 ? win.__nselementFromPoint(this.ownerDocument || doc, +x, +y) : null;
      return v && retarget(v, this);
    });
    force(SRP, 'elementsFromPoint', function (x, y) { var e = this.elementFromPoint(x, y); return e ? [e] : []; });
    force(SRP, 'getSelection', function () { return win.getSelection(); });
    force(SRP, 'getAnimations', function () { return []; });
    force(SRP, 'cloneNode', function () { throw err('NotSupportedError', "Failed to execute 'cloneNode' on 'Node': ShadowRoot nodes are not clonable."); });
    Object.defineProperty(SRP, 'innerHTML', { configurable: true, enumerable: true,
      get: function () { return serializeChildren(this, false); },
      set: function (v) { var f = htmlNodes(v === null ? '' : String(v)); while (this.firstChild) this.removeChild(this.firstChild); this.appendChild(f); } });
    force(SRP, 'getHTML', function () { return this.innerHTML; });
    /* setHTMLUnsafe: as innerHTML, but <template shadowrootmode> makes
     * shadow roots */
    function unsafe(v) {
      this.innerHTML = v;
      var l = this.querySelectorAll('template[shadowrootmode]');
      for (var i = 0; i < l.length; i++) NSFLAT(8, l[i]);
    }
    force(SRP, 'setHTMLUnsafe', unsafe);
    Object.defineProperty(EP, 'nonce', { configurable: true, enumerable: true,
      get: function () { return this.__nsNonce !== undefined ? this.__nsNonce : this.getAttribute('nonce') || ''; },
      set: function (v) { Object.defineProperty(this, '__nsNonce', { configurable: true, writable: true, value: String(v) }); } });
    Object.defineProperty(EP, 'slot', { configurable: true, enumerable: true,
      get: function () { return this.getAttribute('slot') || ''; }, set: function (v) { setA(this, 'slot', String(v)); } });
    force(EP, 'setHTMLUnsafe', unsafe);
    if (win.HTMLTemplateElement && win.HTMLTemplateElement.prototype)
      forceGetter(win.HTMLTemplateElement.prototype, 'shadowRootMode', function () { var m = String(this.getAttribute('shadowrootmode') || '').toLowerCase(); return m === 'open' || m === 'closed' ? m : ''; });
    forceGetter(SRP, 'styleSheets', function () {
      var a = [];
      this.querySelectorAll('style, link[rel]').forEach(function (e) { if (e.sheet) a.push(e.sheet); });
      a.item = function (i) { return a[i] || null; };
      return a;
    });
    /* a click on a host that delegates focus */
    var FOP = protoWith(doc.createElement('div'), 'focus') || EP, foc = FOP.focus;
    force(FOP, 'focus', function (o) {
      var f = NSFLAT(6, this), t;
      if (f && f.delegatesFocus && (t = f.querySelector('input:not([disabled]),textarea:not([disabled]),select:not([disabled]),button:not([disabled]),a[href],[tabindex]'))) return t.focus(o);
      return foc.apply(this, arguments);
    });
    /* slotchange: worked out only where something listens for it */
    var watched = new WeakMap();
    function watch(root) {
      if (watched.has(root)) return;
      var w = { last: new WeakMap() };
      watched.set(root, w);
      function check() {
        root.querySelectorAll('slot').forEach(function (s) {
          var a = assigned(s), b = w.last.get(s) || [], same = a.length === b.length;
          for (var i = 0; same && i < a.length; i++) same = a[i] === b[i];
          if (same) return;
          w.last.set(s, a);
          s.dispatchEvent(new win.Event('slotchange', { bubbles: true }));
        });
      }
      Promise.resolve().then(check);
      var mo = new win.MutationObserver(check);
      if (root.host) mo.observe(root.host, { childList: true });
      mo.observe(root, { childList: true, subtree: true, attributes: true, attributeFilter: ['name', 'slot'] });
    }
    function watchFor(n) {
      Promise.resolve().then(function () { var t = n.getRootNode(); if (t.nodeType === 11 && t.host) watch(t); });
    }
    var ETP = protoWith(EP, 'addEventListener');
    if (ETP) {
      var oadd = ETP.addEventListener;
      force(ETP, 'addEventListener', function (type) {
        if (type === 'slotchange' && this && this.nodeType) watchFor(this);
        return oadd.apply(this, arguments);
      });
    }
    Object.defineProperty(EP, 'onslotchange', { configurable: true,
      get: function () { return this.__nsOnSlot || null; },
      set: function (f) {
        if (this.__nsOnSlot) this.removeEventListener('slotchange', this.__nsOnSlot);
        Object.defineProperty(this, '__nsOnSlot', { value: typeof f === 'function' ? f : null, configurable: true });
        if (typeof f === 'function') this.addEventListener('slotchange', f);
      } });
  })();
  /* named access on the window: the engine asks here for a global that
   * does not exist, instead of a ReferenceError.  (Not for window.x or
   * typeof x, which pages use to look for features.) */
  Object.defineProperty(win, '__nsNamed', { configurable: true, value: function (name) {
    if (!doc || !name) return undefined;
    var e = doc.getElementById(name);
    if (!e && /^[\w$-]+$/.test(name)) {
      var l = qsa(doc, '[name="' + name + '"]');
      for (var i = 0; i < l.length && !e; i++) if (/^(embed|form|iframe|img|object)$/i.test(l[i].localName)) e = l[i];
      if (e && /^iframe$/i.test(e.localName)) return e.contentWindow || undefined;
    }
    return e || undefined;
  } });
  force(win, 'Image', function (w, h) {
    var i = doc.createElement('img');
    if (w !== undefined) i.setAttribute('width', w);
    if (h !== undefined) i.setAttribute('height', h);
    return i;
  });
  force(win, 'Option', function (text, value) {
    var o = doc.createElement('option');
    if (text !== undefined) o.textContent = text;
    if (value !== undefined) o.setAttribute('value', value);
    return o;
  });

  /* URL and URLSearchParams */
  var DEFPORT = { 'http:': '80', 'https:': '443', 'ws:': '80', 'wss:': '443', 'ftp:': '21' };
  var URL_RE = /^([a-zA-Z][a-zA-Z0-9+.\-]*:)(\/\/(?:([^:@\/?#]*)(?::([^@\/?#]*))?@)?(\[[^\]]*\]|[^:\/?#]*)(?::(\d*))?)?([^?#]*)(\?[^#]*)?(#[\s\S]*)?$/;
  function dotSegments(path) {
    var out = [], parts = path.split('/');
    for (var i = 0; i < parts.length; i++) {
      var p = parts[i];
      if (p === '..') { if (out.length > 1) out.pop(); if (i === parts.length - 1) out.push(''); }
      else if (p === '.') { if (i === parts.length - 1) out.push(''); }
      else out.push(p);
    }
    var r = out.join('/');
    return r.charAt(0) === '/' ? r : '/' + r;
  }
  function URLSearchParams(init) {
    this._l = [];
    if (init === undefined || init === null) return;
    if (typeof init === 'object') {
      if (init instanceof URLSearchParams) this._l = init._l.slice();
      else if (Array.isArray(init) || typeof init[Symbol.iterator] === 'function') { var a = Array.from(init); for (var j = 0; j < a.length; j++) this._l.push([String(a[j][0]), String(a[j][1])]); }
      else for (var k in init) this._l.push([k, String(init[k])]);
      return;
    }
    var s = String(init);
    if (s.charAt(0) === '?') s = s.slice(1);
    var self = this;
    s.split('&').forEach(function (kv) {
      if (!kv) return;
      var i = kv.indexOf('='), key = i < 0 ? kv : kv.slice(0, i), val = i < 0 ? '' : kv.slice(i + 1);
      function dec(x) { try { return decodeURIComponent(x.replace(/\+/g, ' ')); } catch (e) { return x; } }
      self._l.push([dec(key), dec(val)]);
    });
  }
  function encQ(s) { return encodeURIComponent(s).replace(/%20/g, '+').replace(/[!'()~]/g, function (c) { return '%' + c.charCodeAt(0).toString(16).toUpperCase(); }); }
  URLSearchParams.prototype = {
    constructor: URLSearchParams,
    _upd: function () { if (this._url) { var q = this.toString(); this._url._search = q ? '?' + q : ''; } },
    append: function (k, v) { this._l.push([String(k), String(v)]); this._upd(); },
    delete: function (k, v) { k = String(k); var any = arguments.length > 1 && v !== undefined; if (any) v = String(v); this._l = this._l.filter(function (e) { return e[0] !== k || (any && e[1] !== v); }); this._upd(); },
    get: function (k) { k = String(k); for (var i = 0; i < this._l.length; i++) if (this._l[i][0] === k) return this._l[i][1]; return null; },
    getAll: function (k) { k = String(k); return this._l.filter(function (e) { return e[0] === k; }).map(function (e) { return e[1]; }); },
    has: function (k, v) {
      k = String(k); var any = arguments.length > 1 && v !== undefined; if (any) v = String(v);
      for (var i = 0; i < this._l.length; i++) if (this._l[i][0] === k && (!any || this._l[i][1] === v)) return true;
      return false;
    },
    set: function (k, v) {
      k = String(k); v = String(v);
      var done = false;
      this._l = this._l.filter(function (e) { if (e[0] !== k) return true; if (done) return false; e[1] = v; done = true; return true; });
      if (!done) this._l.push([k, v]);
      this._upd();
    },
    sort: function () { this._l.sort(function (a, b) { return a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0; }); this._upd(); },
    /* the live list, as browsers walk it (deletes during the walk count) */
    forEach: function (f, t) { for (var i = 0; i < this._l.length; i++) { var e = this._l[i]; f.call(t, e[1], e[0], this); } },
    keys: function () { return this._l.map(function (e) { return e[0]; })[Symbol.iterator](); },
    values: function () { return this._l.map(function (e) { return e[1]; })[Symbol.iterator](); },
    entries: function () { return this._l.map(function (e) { return [e[0], e[1]]; })[Symbol.iterator](); },
    toString: function () { return this._l.map(function (e) { return encQ(e[0]) + '=' + encQ(e[1]); }).join('&'); },
    get size() { return this._l.length; }
  };
  URLSearchParams.prototype[Symbol.iterator] = URLSearchParams.prototype.entries;
  /* host names: Unicode labels to punycode (xn--), as URL does */
  function puny(label) {
    var cps = Array.from(label).map(function (c) { return c.codePointAt(0); });
    var out = cps.filter(function (c) { return c < 128; }).map(function (c) { return String.fromCharCode(c); }).join('');
    var b = out.length, h = b, n = 128, delta = 0, bias = 72;
    function digit(d) { return String.fromCharCode(d < 26 ? 97 + d : 22 + d); }
    function adapt(dl, np, first) { dl = first ? Math.floor(dl / 700) : dl >> 1; dl += Math.floor(dl / np); var k = 0; while (dl > 455) { dl = Math.floor(dl / 35); k += 36; } return k + Math.floor(36 * dl / (dl + 38)); }
    if (b) out += '-';
    while (h < cps.length) {
      var m = Infinity; cps.forEach(function (c) { if (c >= n && c < m) m = c; });
      delta += (m - n) * (h + 1); n = m;
      for (var j = 0; j < cps.length; j++) {
        var c = cps[j];
        if (c < n) delta++;
        if (c === n) {
          var q = delta;
          for (var k = 36; ; k += 36) { var t = k <= bias ? 1 : k >= bias + 26 ? 26 : k - bias; if (q < t) break; out += digit(t + (q - t) % (36 - t)); q = Math.floor((q - t) / (36 - t)); }
          out += digit(q); bias = adapt(delta, h + 1, h === b); delta = 0; h++;
        }
      }
      delta++; n++;
    }
    return 'xn--' + out;
  }
  function asciiHost(h) {
    h = String(h).toLowerCase();
    if (!/[^\x00-\x7f]/.test(h)) return h;
    try { h = h.normalize('NFC'); } catch (e) { /* ignore */ }
    return h.split(/[.\u3002\uff0e\uff61]/).map(function (l) { return /[^\x00-\x7f]/.test(l) ? puny(l) : l; }).join('.');
  }
  /* fragment percent-encode set: controls, space, " < > ` and non-ASCII */
  function encFrag(v) { return v.replace(/[\x00-\x20"<>`\x7f-\uffff]+/g, function (m) { try { return encodeURI(m); } catch (e) { return m; } }); }
  function URLc(input, base) {
    if (!(this instanceof URLc)) throw new TypeError("Failed to construct 'URL': Please use the 'new' operator");
    input = String(input).trim();
    var m = URL_RE.exec(input);
    if (!m || (!m[2] && DEFPORT[m[1].toLowerCase()] !== undefined && !/^[a-z]+:\//i.test(input))) {
      if (base === undefined) throw new TypeError("Failed to construct 'URL': Invalid URL " + input);
      var b = base instanceof URLc ? base : new URLc(String(base));
      var bhost = b.protocol + '//' + (b.username ? b.username + (b.password ? ':' + b.password : '') + '@' : '') + b.host;
      if (input.slice(0, 2) === '//') input = b.protocol + input;
      else if (input.charAt(0) === '/') input = bhost + input;
      else if (input === '') input = bhost + b.pathname + b.search;
      else if (input.charAt(0) === '?') input = bhost + b.pathname + input;
      else if (input.charAt(0) === '#') input = bhost + b.pathname + b.search + input;
      else {
        var dir = b.pathname.slice(0, b.pathname.lastIndexOf('/') + 1);
        if (m && m[1]) input = input.slice(m[1].length);
        input = bhost + dir + input;
      }
      m = URL_RE.exec(input);
      if (!m) throw new TypeError("Failed to construct 'URL': Invalid URL " + input + ' base ' + String(base));
    }
    this._protocol = m[1].toLowerCase();
    var special = DEFPORT[this._protocol] !== undefined || this._protocol === 'file:';
    this.username = m[3] || '';
    this.password = m[4] || '';
    this._hostname = asciiHost(m[5] || '');
    this._port = m[6] && m[6] !== DEFPORT[this._protocol] ? m[6] : '';
    var path = m[7] || '';
    if (m[2] !== undefined && m[2] !== '' || special) path = dotSegments(path || '/');
    this._pathname = path.replace(/ /g, '%20');
    this._search = m[8] && m[8] !== '?' ? m[8].replace(/ /g, '%20') : '';
    this._hash = m[9] ? encFrag(m[9]) : '';	/* "#": an empty fragment, kept in href */
    this._hasAuthority = m[2] !== undefined && m[2] !== '';
    var sp = new URLSearchParams(this._search);
    Object.defineProperty(sp, '_url', { value: this });
    Object.defineProperty(this, 'searchParams', { value: sp, enumerable: true });
  }
  function urlProp(name, get, set) { Object.defineProperty(URLc.prototype, name, { get: get, set: set, enumerable: true, configurable: true }); }
  urlProp('protocol', function () { return this._protocol; }, function (v) { v = String(v); this._protocol = (v.slice(-1) === ':' ? v : v + ':').toLowerCase(); });
  urlProp('hostname', function () { return this._hostname; }, function (v) { this._hostname = asciiHost(v); });
  urlProp('port', function () { return this._port; }, function (v) { v = String(v); this._port = v === DEFPORT[this._protocol] ? '' : v; });
  urlProp('host', function () { return this._hostname + (this._port ? ':' + this._port : ''); },
    function (v) { var i = String(v).lastIndexOf(':'); if (i > 0 && String(v).indexOf(']', i) < 0) { this.hostname = v.slice(0, i); this.port = v.slice(i + 1); } else { this.hostname = v; this._port = ''; } });
  urlProp('origin', function () { return this._hasAuthority && this._protocol !== 'file:' ? this._protocol + '//' + this.host : 'null'; });
  urlProp('pathname', function () { return this._pathname; }, function (v) { v = String(v); this._pathname = v.charAt(0) === '/' || !this._hasAuthority ? v : '/' + v; });
  urlProp('search', function () { return this._search; }, function (v) {
    v = String(v); this._search = v === '' || v === '?' ? '' : (v.charAt(0) === '?' ? v : '?' + v);
    this.searchParams._l = new URLSearchParams(this._search)._l;
  });
  urlProp('hash', function () { return this._hash === '#' ? '' : this._hash; }, function (v) { v = String(v); this._hash = v === '' ? '' : encFrag(v.charAt(0) === '#' ? v : '#' + v); });
  urlProp('href', function () {
    var auth = this.username ? this.username + (this.password ? ':' + this.password : '') + '@' : '';
    return this._protocol + (this._hasAuthority ? '//' + auth + this.host : '') + this._pathname + this._search + this._hash;
  }, function (v) { var u = new URLc(v); for (var k in u) if (k !== 'searchParams') this[k] = u[k]; this.search = u._search; });
  URLc.prototype.toString = function () { return this.href; };
  URLc.prototype.toJSON = function () { return this.href; };
  URLc.canParse = function (u, b) { try { new URLc(u, b); return true; } catch (e) { return false; } };
  URLc.parse = function (u, b) { try { return new URLc(u, b); } catch (e) { return null; } };
  var blobs = {}, blobN = 0;
  /* blob URL = "blob:" origin "/" UUID (File API 8.3) */
  URLc.createObjectURL = function (b) {
    var u;
    try { u = win.crypto.randomUUID(); } catch (e) { u = null; }
    if (!u) u = '00000000-0000-4000-8000-' + ('00000000000' + (++blobN).toString(16)).slice(-12);
    var id = 'blob:' + String(win.location.origin || 'null') + '/' + u;
    blobs[id] = b;
    /* pictures: for <img> and the like to load */
    if (b instanceof Blob && /^image\//.test(b.type) && win.__nsbloburl) {
      if (b._d) win.__nsbloburl(id, b.type, b._d.id, b._d.a, b._d.e); else win.__nsbloburl(id, b.type, b._b);
    }
    return id;
  };
  /* <a download> was followed: save where it points (HTML "download the
   * hyperlink").  False: an ordinary link after all, as one to another
   * site is */
  var SAVEEXT = { 'image/png': 'png', 'image/jpeg': 'jpg', 'image/webp': 'webp', 'image/gif': 'gif', 'image/svg+xml': 'svg',
    'application/pdf': 'pdf', 'application/zip': 'zip', 'application/json': 'json', 'text/plain': 'txt', 'text/csv': 'csv', 'text/html': 'html',
    'audio/mpeg': 'mp3', 'video/mp4': 'mp4' };
  function saveLink(a, href) {
    var name = a.getAttribute('download'), type = '', b, id, m;
    if (name === null || !win.__nsdownload) return false;
    if (/^blob:/i.test(href)) {
      b = blobs[href.replace(/#.*$/, '')];
      if (!(b instanceof Blob)) return true;
      type = b.type;
      if (!name && b.name) name = b.name;
      /* the page may take its address back at once: one of our own */
      id = href.replace(/#.*$/, '') + '-save' + (++blobN);
      if (b._d) win.__nsbloburl(id, type || 'application/octet-stream', b._d.id, b._d.a, b._d.e);
      else win.__nsbloburl(id, type || 'application/octet-stream', b._b);
      href = id;
      setTimeout(function () { win.__nsbloburl(id); }, 30000);
    } else if ((m = /^data:([^;,]*)/i.exec(href))) type = m[1];
    else {
      try { if (new URLc(href).origin !== win.location.origin) return false; } catch (e) { return false; }
      win.__nsdownload(href, name);
      return true;
    }
    type = type.toLowerCase().replace(/\s*;.*$/, '');
    if (!name) name = 'download';
    if (!/\.[a-z0-9]{1,8}$/i.test(name) && SAVEEXT[type]) name += '.' + SAVEEXT[type];
    win.__nsdownload(href, name);
    return true;
  }
  Object.defineProperty(win, '__nsSaveLink', { configurable: true, value: function (a) {
    try { return saveLink(a, new URLc(a.getAttribute('href'), doc.baseURI || String(win.location.href)).href); } catch (e) { return false; }
  } });
  URLc.revokeObjectURL = function (id) { delete blobs[id]; if (win.__nsbloburl) win.__nsbloburl(String(id)); };
  try { Object.defineProperty(URLc, 'name', { value: 'URL' }); } catch (e) { /* ignore */ }
  force(win, 'URL', URLc);
  force(win, 'webkitURL', URLc);
  force(win, 'URLSearchParams', URLSearchParams);

  /* text, binary and form helpers */
  function utf8enc(s) {
    s = String(s);
    if (typeof win.__nsencode === 'function') return new Uint8Array(win.__nsencode(s));
    var out = [];
    for (var i = 0; i < s.length; i++) {
      var c = s.charCodeAt(i);
      if (c >= 0xD800 && c < 0xDC00 && i + 1 < s.length) { var d = s.charCodeAt(i + 1); if (d >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); i++; } }
      if (c < 0x80) out.push(c);
      else if (c < 0x800) out.push(0xC0 | c >> 6, 0x80 | c & 63);
      else if (c < 0x10000) out.push(0xE0 | c >> 12, 0x80 | c >> 6 & 63, 0x80 | c & 63);
      else out.push(0xF0 | c >> 18, 0x80 | c >> 12 & 63, 0x80 | c >> 6 & 63, 0x80 | c & 63);
    }
    return new Uint8Array(out);
  }
  function utf8dec(b) {
    if (typeof win.__nsdecode === 'function' && (b instanceof ArrayBuffer || ArrayBuffer.isView(b))) return win.__nsdecode(b);
    var a = b instanceof ArrayBuffer ? new Uint8Array(b) : (ArrayBuffer.isView(b) ? new Uint8Array(b.buffer, b.byteOffset, b.byteLength) : new Uint8Array(0));
    var s = '', i = 0;
    while (i < a.length) {
      var c = a[i++];
      if (c >= 0xF0 && i + 2 < a.length + 0) { c = (c & 7) << 18 | (a[i++] & 63) << 12 | (a[i++] & 63) << 6 | a[i++] & 63; c -= 0x10000; s += String.fromCharCode(0xD800 + (c >> 10), 0xDC00 + (c & 1023)); continue; }
      if (c >= 0xE0) c = (c & 15) << 12 | (a[i++] & 63) << 6 | a[i++] & 63;
      else if (c >= 0xC0) c = (c & 31) << 6 | a[i++] & 63;
      s += String.fromCharCode(c);
    }
    return s;
  }
  function TextEncoder() { this.encoding = 'utf-8'; }
  TextEncoder.prototype.encode = function (s) {
    s = s === undefined ? '' : String(s);
    return typeof win.__nsencode === 'function' ? new Uint8Array(win.__nsencode(s)) : utf8enc(s);
  };
  TextEncoder.prototype.encodeInto = function (s, dst) { var b = this.encode(s), n = Math.min(b.length, dst.length); dst.set(b.subarray(0, n)); return { read: n === b.length ? String(s).length : n, written: n }; };
  /* other encodings: [WHATWG name, iconv name, label regex], the ones
   * the system's converters cover */
  var TD_ENCS = [
    ['utf-16le', 'UTF-16LE', /^(utf-16(le)?|ucs-2|unicode(feff)?|iso-10646-ucs-2|csunicode)$/i],
    ['utf-16be', 'UTF-16BE', /^(utf-16be|unicodefffe)$/i],
    ['windows-1252', 'CP1252', /^(windows-1252|cp1252|x-cp1252|iso-?8859-1|iso8859-1|iso_8859-1(:1987)?|latin1|l1|ascii|us-ascii|cp819|ibm819|iso-ir-100|csisolatin1|ansi_x3\.4-1968)$/i],
    ['iso-8859-2', 'ISO-8859-2', /^(iso-?8859-2|iso_8859-2(:1987)?|latin2|l2|csisolatin2|iso-ir-101)$/i],
    ['iso-8859-3', 'ISO-8859-3', /^(iso-?8859-3|iso_8859-3(:1988)?|latin3|l3|csisolatin3)$/i],
    ['iso-8859-4', 'ISO-8859-4', /^(iso-?8859-4|iso_8859-4(:1988)?|latin4|l4|csisolatin4)$/i],
    ['iso-8859-5', 'ISO-8859-5', /^(iso-?8859-5|iso_8859-5(:1988)?|cyrillic|csisolatincyrillic)$/i],
    ['iso-8859-7', 'ISO-8859-7', /^(iso-?8859-7|iso_8859-7(:1987)?|greek8?|elot_928|ecma-118|csisolatingreek)$/i],
    ['windows-1254', 'CP1254', /^(windows-1254|cp1254|x-cp1254|iso-?8859-9|iso_8859-9(:1989)?|latin5|l5|csisolatin5)$/i],
    ['iso-8859-15', 'ISO-8859-15', /^(iso-?8859-15|iso_8859-15|l9|latin-?9|csisolatin9)$/i],
    ['windows-1250', 'CP1250', /^(windows-1250|cp1250|x-cp1250)$/i],
    ['windows-1251', 'CP1251', /^(windows-1251|cp1251|x-cp1251)$/i],
    ['windows-1253', 'CP1253', /^(windows-1253|cp1253|x-cp1253)$/i],
    ['windows-1257', 'CP1257', /^(windows-1257|cp1257|x-cp1257)$/i],
    ['shift_jis', 'CP932', /^(shift[_-]jis|sjis|ms_?kanji|x-sjis|csshiftjis|windows-31j|ms932|cp932)$/i],
    ['euc-jp', 'EUC-JP', /^(euc-jp|x-euc-jp|cseucpkdfmtjapanese)$/i],
    ['gbk', 'GBK', /^(gbk|gb2312|chinese|csgb2312|csiso58gb231280|gb_2312(-80)?|iso-ir-58|x-gbk)$/i],
    ['gb18030', 'GB18030', /^gb18030$/i],
    ['big5', 'BIG5HKSCS', /^(big5(-hkscs)?|cn-big5|csbig5|x-x-big5)$/i],
    ['euc-kr', 'UHC', /^(euc-kr|cseuckr|csksc56011987|iso-ir-149|korean|ks_c_5601-19(87|89)|ksc_?5601|windows-949)$/i]
  ];
  function TextDecoder(label, opts) {
    /* regexes, not toLowerCase/trim: pages replace String methods */
    var l = String(label === undefined ? 'utf-8' : label).replace(/^\s+|\s+$/g, '');
    this.encoding = 'utf-8'; this._iconv = null;
    if (!/^(utf-?8|unicode-1-1-utf-8|unicode11utf8|unicode20utf8|x-unicode20utf8)$/i.test(l)) {
      var hit = null;
      if (typeof win.__nsdecode_enc === 'function')
        for (var i = 0; i < TD_ENCS.length && !hit; i++) if (TD_ENCS[i][2].test(l)) hit = TD_ENCS[i];
      if (!hit) throw new RangeError("The encoding label provided ('" + label + "') is invalid.");
      this.encoding = hit[0]; this._iconv = hit[1];
    }
    this.fatal = !!(opts && opts.fatal); this.ignoreBOM = !!(opts && opts.ignoreBOM);
  }
  TextDecoder.prototype.decode = function (b) {
    if (b === undefined || b === null) return '';
    if (this._iconv) {
      var r = win.__nsdecode_enc(b, this._iconv);
      if (r === null) {
        if (this.fatal) throw new TypeError('The encoded data was not valid for encoding ' + this.encoding);
        return '';
      }
      if (!this.ignoreBOM && r.charCodeAt(0) === 0xFEFF) r = r.slice(1);
      return r;
    }
    if (typeof win.__nsdecode === 'function') return win.__nsdecode(b);
    return utf8dec(b);
  };
  force(win, 'TextEncoder', TextEncoder);
  force(win, 'TextDecoder', TextDecoder);
  /* Blob/File hold bytes (Uint8Array) */
  function toBytes(p) {
    if (p instanceof Blob) return p._b;
    if (p instanceof ArrayBuffer) return new Uint8Array(p.slice(0));
    if (ArrayBuffer.isView(p)) return new Uint8Array(p.buffer.slice(p.byteOffset, p.byteOffset + p.byteLength));
    return utf8enc(String(p));
  }
  function Blob(parts, opts) {
    var chunks = (parts || []).map(toBytes), n = 0, i, b;
    for (i = 0; i < chunks.length; i++) n += chunks[i].length;
    b = new Uint8Array(n); n = 0;
    for (i = 0; i < chunks.length; i++) { b.set(chunks[i], n); n += chunks[i].length; }
    Object.defineProperty(this, '_b', { value: b });
    this.type = opts && opts.type ? String(opts.type).toLowerCase() : '';
    this.size = b.length;
  }
  Blob.prototype.text = function () { return Promise.resolve(utf8dec(this._b)); };
  Blob.prototype.arrayBuffer = function () { return Promise.resolve(this._b.slice().buffer); };
  Blob.prototype.bytes = function () { return Promise.resolve(this._b.slice()); };
  Blob.prototype.slice = function (a, e, t) {
    var n = this._b.length;
    a = a === undefined ? 0 : a < 0 ? Math.max(n + a, 0) : Math.min(a, n);
    e = e === undefined ? n : e < 0 ? Math.max(n + e, 0) : Math.min(e, n);
    return new Blob([this._b.subarray(a, Math.max(a, e))], { type: t || '' });
  };
  Blob.prototype.stream = function () {
    var b = this._b;
    return win.ReadableStream ? new win.ReadableStream({ start: function (c) { c.enqueue(b.slice()); c.close(); } }) : undefined;
  };
  Object.defineProperty(Blob.prototype, Symbol.toStringTag, { value: 'Blob', configurable: true });
  force(win, 'Blob', Blob);
  function File(parts, name, opts) {
    Blob.call(this, parts, opts);
    this.name = String(name);
    this.lastModified = opts && opts.lastModified !== undefined ? Number(opts.lastModified) : Date.now();
  }
  File.prototype = Object.create(Blob.prototype);
  File.prototype.constructor = File;
  Object.defineProperty(File.prototype, Symbol.toStringTag, { value: 'File', configurable: true });
  force(win, 'File', File);
  /* a file the user picked (or a piece of it) stays on disk: _d is its
   * number and range, and its bytes are read when asked for */
  function diskBlob(proto, d, type) {
    var o = Object.create(proto);
    Object.defineProperty(o, '_d', { value: d });
    Object.defineProperty(o, '_b', { get: function () {
      var b = win.__nsfileread(d.id, d.a, d.e);
      if (!b) throw new DOMException('The requested file could not be read.', 'NotReadableError');
      return b instanceof ArrayBuffer ? new Uint8Array(b) : b;
    } });
    o.type = type; o.size = d.e - d.a;
    return o;
  }
  var blobSlice = Blob.prototype.slice;
  Blob.prototype.slice = function (a, e, t) {
    if (!this._d) return blobSlice.call(this, a, e, t);
    var n = this.size, d = this._d;
    a = a === undefined ? 0 : Math.trunc(a) || 0; e = e === undefined ? n : Math.trunc(e) || 0;
    a = a < 0 ? Math.max(n + a, 0) : Math.min(a, n);
    e = e < 0 ? Math.max(n + e, 0) : Math.min(e, n);
    return diskBlob(Blob.prototype, { id: d.id, a: d.a + a, e: d.a + Math.max(a, e) }, t ? String(t).toLowerCase() : '');
  };
  /* input.files */
  function FileList(l) {
    for (var i = 0; i < l.length; i++) Object.defineProperty(this, i, { value: l[i], enumerable: true });
    Object.defineProperty(this, 'length', { value: l.length });
  }
  FileList.prototype.item = function (i) { return this[i] || null; };
  FileList.prototype[Symbol.iterator] = Array.prototype[Symbol.iterator];
  Object.defineProperty(FileList.prototype, Symbol.toStringTag, { value: 'FileList', configurable: true });
  force(win, 'FileList', FileList);
  var fileLists = new WeakMap();
  function isFileInput(el) { return String(el.getAttribute('type') || '').toLowerCase() === 'file'; }
  function inputFiles(el) {
    var l = win.__nsfiles(el), key = l.map(function (f) { return f.join('/'); }).join('|'), c = fileLists.get(el);
    if (!c || c.key !== key) {
      c = { key: key, list: new FileList(l.map(function (f) {
        var o = diskBlob(File.prototype, { id: f[0], a: 0, e: f[2], full: true }, f[4]);
        o.name = f[1]; o.lastModified = f[3];
        return o;
      })) };
      fileLists.set(el, c);
    }
    return c.list;
  }
  function setInputFiles(el, list) {
    var a = Array.prototype.slice.call(list), ids = a.filter(function (f) { return f._d; }).map(function (f) { return f._d.id; });
    win.__nssetfiles(el, ids);
    inputFiles(el);
    /* files made by script: only scripts can send those */
    if (ids.length !== a.length) fileLists.get(el).list = new FileList(a);
  }
  (function () {
    var IP = win.HTMLInputElement && win.HTMLInputElement.prototype;
    if (!IP || typeof win.__nsfiles !== 'function') return;
    Object.defineProperty(IP, 'files', { configurable: true, enumerable: true,
      get: function () { return isFileInput(this) ? inputFiles(this) : null; },
      set: function (v) { if (isFileInput(this) && v instanceof FileList) setInputFiles(this, v); } });
    var P = IP, V;
    while (P && !(V = Object.getOwnPropertyDescriptor(P, 'value'))) P = Object.getPrototypeOf(P);
    if (V && V.get && V.set) Object.defineProperty(IP, 'value', { configurable: true, enumerable: true,
      get: function () {
        if (!isFileInput(this)) {
          var r = V.get.call(this);
          /* a checkbox or radio button without the attribute is "on" */
          return r || !/^(checkbox|radio)$/i.test(this.getAttribute('type') || '') || this.hasAttribute('value') ? r : 'on';
        }
        var l = inputFiles(this);
        return l.length ? 'C:\\fakepath\\' + l[0].name : '';
      },
      set: function (v) {
        if (!isFileInput(this)) { V.set.call(this, v); return; }
        if (v !== null && String(v) !== '')
          throw new DOMException("Failed to set the 'value' property on 'HTMLInputElement': This input element accepts a filename, which may only be programmatically set to the empty string.", 'InvalidStateError');
        if (inputFiles(this).length) setInputFiles(this, []);
      } });
    var FP = win.HTMLFormElement && win.HTMLFormElement.prototype, R = FP && FP.reset;
    if (typeof R === 'function') force(FP, 'reset', function () {
      R.call(this);
      var l = this.getElementsByTagName('input');
      for (var i = 0; i < l.length; i++) if (isFileInput(l[i]) && inputFiles(l[i]).length) setInputFiles(l[i], []);
    });
  })();
  function b64(bytes) {
    var s = '', i, CH = 8192;
    for (i = 0; i < bytes.length; i += CH) s += String.fromCharCode.apply(null, bytes.subarray(i, i + CH));
    return win.btoa(s);
  }
  /* FileReader */
  function FileReader() { this.readyState = 0; this.result = null; this.error = null; this._ls = {}; }
  FileReader.EMPTY = 0; FileReader.LOADING = 1; FileReader.DONE = 2;
  FileReader.prototype = {
    constructor: FileReader, EMPTY: 0, LOADING: 1, DONE: 2,
    addEventListener: function (t, f) { (this._ls[t] = this._ls[t] || []).push(f); },
    removeEventListener: function (t, f) { var l = this._ls[t]; if (l) { var i = l.indexOf(f); if (i >= 0) l.splice(i, 1); } },
    dispatchEvent: function (e) {
      var self = this, l = (this._ls[e.type] || []).slice();
      try { Object.defineProperty(e, 'target', { value: this, configurable: true }); } catch (x) {}
      if (typeof this['on' + e.type] === 'function') l.unshift(this['on' + e.type]);
      l.forEach(function (f) { try { f.call(self, e); } catch (x) { if (win.console) console.error(String(x)); } });
      return true;
    },
    _read: function (blob, how, enc) {
      if (this.readyState === 1) throw new Error('InvalidStateError');
      if (!(blob instanceof Blob)) throw new TypeError("Failed to execute 'read' on 'FileReader': parameter 1 is not of type 'Blob'.");
      var self = this; this.readyState = 1; this.result = null; this._abort = false;
      setTimeout(function () {
        if (self._abort) return;
        self.dispatchEvent(new Event('loadstart'));
        var b;
        try { b = blob._b; } catch (x) {
          self.error = x; self.readyState = 2;
          self.dispatchEvent(new Event('error')); self.dispatchEvent(new Event('loadend'));
          return;
        }
        if (how === 'text') self.result = utf8dec(b);
        else if (how === 'url') self.result = 'data:' + (blob.type || 'application/octet-stream') + ';base64,' + b64(b);
        else if (how === 'binary') { var s = ''; for (var i = 0; i < b.length; i++) s += String.fromCharCode(b[i]); self.result = s; }
        else self.result = b.slice().buffer;
        self.readyState = 2;
        var pe = new Event('progress'); pe.loaded = pe.total = b.length; pe.lengthComputable = true;
        self.dispatchEvent(pe);
        self.dispatchEvent(new Event('load'));
        self.dispatchEvent(new Event('loadend'));
      }, 0);
    },
    readAsText: function (b, e) { this._read(b, 'text', e); },
    readAsDataURL: function (b) { this._read(b, 'url'); },
    readAsArrayBuffer: function (b) { this._read(b, 'buf'); },
    readAsBinaryString: function (b) { this._read(b, 'binary'); },
    abort: function () { if (this.readyState === 1) { this._abort = true; this.readyState = 2; this.result = null; this.dispatchEvent(new Event('abort')); this.dispatchEvent(new Event('loadend')); } }
  };
  force(win, 'FileReader', FileReader);
  /* what a file input sends: its files, or an empty one */
  function fileValues(el) {
    var l = el.files;
    return l && l.length ? Array.prototype.slice.call(l) : [new File([], '', { type: 'application/octet-stream' })];
  }
  /* a form field for the native side: files on disk are sent from there */
  function formItem(e) {
    var v = e[1], crlf = function (s) { return String(s).replace(/\r?\n|\r/g, '\r\n'); };
    if (!(v instanceof Blob)) return [String(e[0]), crlf(v)];
    return [String(e[0]), v._d && v._d.full ? v._d.id : v._b, String(v.name), v.type || 'application/octet-stream'];
  }
  function FormData(form, by) {
    this._l = [];
    if (form && form.getElementsByTagName) {
      /* the form's controls in tree order (those elsewhere with
       * form="id" too), as HTML's "entry list" has it */
      for (var els = form.elements || form.querySelectorAll('input,select,textarea,button'), i = 0; i < els.length; i++) {
        var e = els[i], t = String(e.nodeName).toLowerCase(), n = e.getAttribute('name');
        if (!n || !/^(input|select|textarea|button)$/.test(t) || e.disabled) continue;
        var ty = t === 'input' || t === 'button' ? String(e.type || '').toLowerCase() : '';
        if (t === 'button' || ty === 'submit' || ty === 'button' || ty === 'image' || ty === 'reset') { if (e !== by || ty === 'button' || ty === 'reset') continue; }
        if ((ty === 'checkbox' || ty === 'radio') && !e.checked) continue;
        if (ty === 'file') { fileValues(e).forEach(function (f) { this._l.push([n, f]); }, this); continue; }
        if (t === 'select' && e.multiple) {
          for (var o = e.selectedOptions, k = 0; k < o.length; k++) if (!o[k].disabled) this._l.push([n, String(o[k].value)]);
          continue;
        }
        var v = e.value;
        this._l.push([n, String(v === undefined || v === null ? (e.getAttribute('value') || (ty === 'checkbox' || ty === 'radio' ? 'on' : '')) : v)]);
      }
    }
  }
  FormData.prototype = Object.create(URLSearchParams.prototype);
  FormData.prototype.constructor = FormData;
  FormData.prototype._upd = function () {};
  /* values may be Blobs/Files (kept as is); sent as multipart/form-data
   * like browsers do (AWS WAF's challenge server rejects anything else) */
  function fdVal(v, fn) {
    if (v instanceof Blob) {
      if (v._d && (fn !== undefined || !(v instanceof File))) {
        var f = diskBlob(File.prototype, v._d, v.type);
        f.name = fn !== undefined ? String(fn) : 'blob'; f.lastModified = v.lastModified || Date.now();
        return f;
      }
      if (fn !== undefined || !(v instanceof File)) v = new File([v], fn !== undefined ? String(fn) : (v instanceof File ? v.name : 'blob'), { type: v.type });
      return v;
    }
    return String(v);
  }
  FormData.prototype.append = function (k, v, fn) { this._l.push([String(k), fdVal(v, fn)]); };
  FormData.prototype.set = function (k, v, fn) {
    k = String(k); v = fdVal(v, fn);
    var i = -1, l = this._l.filter(function (e, j) { if (e[0] !== k) return true; if (i < 0) { i = j; return true; } return false; });
    if (i < 0) l.push([k, v]); else l[i] = [k, v];
    this._l = l;
  };
  FormData.prototype._boundary = function () {
    if (!this.__b) Object.defineProperty(this, '__b', { value: '----NetSurfFormBoundary' + Math.random().toString(36).slice(2) + Math.random().toString(36).slice(2) });
    return this.__b;
  };
  /* as text, or as bytes when there are files in it */
  FormData.prototype._multipart = function () {
    var b = this._boundary(), out = [], bin = false;
    function q(s) { return String(s).replace(/\r?\n|\r/g, '%0D%0A').replace(/"/g, '%22'); }
    this._l.forEach(function (e) {
      out.push('--' + b + '\r\nContent-Disposition: form-data; name="' + q(e[0]) + '"');
      if (e[1] instanceof Blob) { bin = true; out.push('; filename="' + q(e[1].name) + '"\r\nContent-Type: ' + (e[1].type || 'application/octet-stream') + '\r\n\r\n', e[1], '\r\n'); }
      else out.push('\r\n\r\n' + String(e[1]).replace(/\r?\n|\r/g, '\r\n') + '\r\n');
    });
    out.push('--' + b + '--\r\n');
    return bin ? new Blob(out)._b : out.join('');
  };
  def(win, 'FormData', FormData);

  /* window methods NetSurf leaves empty */
  /* animation frames: what is asked for before a frame runs in it, all with
   * one time (on performance.now()'s clock).  The next frame starts 16 ms
   * after the last, or as long after its end as it took: a page whose frames
   * are slow keeps half of the time at most, the rest is for scrolling,
   * loading and drawing */
  (function () {
    var q = new Map(), id = 0, timer = 0, next = 0, clock = function () { return performance.now(); };
    function frame() {
      var run = q, t = clock();
      timer = -1; q = new Map();
      frame.run = run;
      run.forEach(function (cb) {
        try { cb.call(win, t); } catch (e) {
          if (typeof win.reportError === 'function') win.reportError(e); else console.error(e);
        }
      });
      var e = clock();
      next = Math.max(t + 16, e + Math.min(e - t, 1000));
      timer = 0;
      if (q.size) plan();
    }
    function plan() { timer = setTimeout(frame, Math.max(1, next - clock(), 0)); }
    force(win, 'requestAnimationFrame', function (cb) {
      if (typeof cb !== 'function') throw new TypeError("Failed to execute 'requestAnimationFrame' on 'Window': parameter 1 is not of type 'Function'.");
      q.set(++id, cb);
      if (!timer) { if (next < clock()) next = clock() + 16; plan(); }
      return id;
    });
    force(win, 'cancelAnimationFrame', function (h) { q.delete(+h); if (frame.run) frame.run.delete(+h); });
  })();
  /* getComputedStyle: the real cascade, from __nscomputed (libcss), in the
   * forms browsers report: lengths in px, colours as rgb()/rgba() */
  function csFallback(el) {
    var st = el && el.style;
    var DEF = { display: el && /^(span|a|b|i|em|strong|img|label|code|small|abbr|input|button|select)$/i.test(el.nodeName) ? 'inline' : 'block',
      visibility: 'visible', opacity: '1', position: 'static', overflow: 'visible', 'float': 'none', direction: 'ltr', width: 'auto', height: 'auto' };
    return function (k) {
      var v = st ? st[csCamel(k)] : undefined;
      if (v) return v;
      return DEF[k] || '';
    };
  }
  function csCamel(k) { return String(k).replace(/-([a-z])/g, function (m, c) { return c.toUpperCase(); }); }
  function csKebab(k) {
    k = String(k);
    if (k === 'cssFloat') return 'float';
    return k.replace(/[A-Z]/g, function (c) { return '-' + c.toLowerCase(); }).replace(/^webkit-/, '-webkit-');
  }
  function csNum(n) {
    n = Math.round(n * 1000) / 1000;
    return String(n);
  }
  var CS_RGBA = /#([0-9a-f]{2})([0-9a-f]{2})([0-9a-f]{2})([0-9a-f]{2})\b/gi;
  var CS_LEN = /(^|[\s(,])(-?\d+(?:\.\d+)?)(px|pt|pc|in|cm|mm|q|em|rem|ex|ch|vw|vh)\b/g;
  var CS_FIX = /(^|[\s(,])(-?\d+)\.(\d{3})\b(?![\w%])/g;
  var CS_PX = { px: 1, pt: 96 / 72, pc: 16, 'in': 96, cm: 96 / 2.54, mm: 96 / 25.4, q: 96 / 101.6 };
  /* 1rem in px */
  function csRootSize() {
    var m = /^([\d.]+)px$/.exec(doc.documentElement ? win.getComputedStyle(doc.documentElement).fontSize : '');
    return m ? parseFloat(m[1]) : 16;
  }
  /* a computed style's dump text, read one property at a time */
  function CsDump(txt) {
    /* custom properties follow the dump: \x01--name\x02value ... */
    var ci = txt.indexOf('\x01');
    this.cu = ci >= 0 ? txt.substring(ci) : '';
    if (ci >= 0) txt = txt.substring(0, ci);
    this.t = ' ' + txt.replace(/^\s*\{\s*/, '').replace(/\s*\}\s*$/, '') + ' '; this.c = {}; this.fs = 0;
  }
  CsDump.prototype.custom = function (k) {
    var i = this.cu.indexOf('\x01' + k + '\x02');
    if (i < 0) return '';
    i += k.length + 2;
    var e = this.cu.indexOf('\x01', i);
    return (e < 0 ? this.cu.substring(i) : this.cu.substring(i, e)).trim();
  };
  CsDump.prototype.raw = function (k) {
    if (k === 'caption-side') k = 'side';
    var t = this.t, key = ' ' + k + ': ', i = t.indexOf(key);
    if (i < 0) return undefined;
    i += key.length;
    var rest = t.substring(i), m = /\s[a-z_-]+: /.exec(rest);
    return (m ? rest.substring(0, m.index) : rest).trim();
  };
  CsDump.prototype.get = function (k) {
    if (Object.prototype.hasOwnProperty.call(this.c, k)) return this.c[k];
    var v = this.raw(k);
    if (v !== undefined) {
      var self = this;
      v = v.replace(CS_RGBA, function (all, a, r, g, b) {
        a = parseInt(a, 16); r = parseInt(r, 16); g = parseInt(g, 16); b = parseInt(b, 16);
        return a === 255 ? 'rgb(' + r + ', ' + g + ', ' + b + ')' :
          'rgba(' + r + ', ' + g + ', ' + b + ', ' + csNum(a / 255) + ')';
      });
      v = v.replace(CS_LEN, function (all, pre, n, u) {
        var f = CS_PX[u];
        if (f === undefined) {
          if (u === 'vw') f = (win.innerWidth || 1024) / 100;
          else if (u === 'vh') f = (win.innerHeight || 768) / 100;
          else if (u === 'rem') f = csRootSize();
          else {
            if (!self.fs) { var fsv = /^(-?[\d.]+)px$/.exec(self.raw('font-size') || ''); self.fs = fsv ? parseFloat(fsv[1]) : 16; }
            f = u === 'em' ? self.fs : self.fs / 2;
          }
        }
        return pre + csNum(parseFloat(n) * f) + 'px';
      });
      v = v.replace(CS_FIX, function (all, pre, i, f) { return pre + csNum(parseFloat(i + '.' + f)); });
    }
    /* visible in one direction only computes to auto */
    if (v === 'visible' && (k === 'overflow-x' || k === 'overflow-y') &&
        this.raw(k === 'overflow-x' ? 'overflow-y' : 'overflow-x') !== 'visible') v = 'auto';
    this.c[k] = v;
    return v;
  };
  CsDump.prototype.names = function () {
    if (!this.n) {
      var re = /\s([a-z_-]+): /g, m, n = [];
      while ((m = re.exec(this.t))) n.push(m[1] === 'side' ? 'caption-side' : m[1]);
      this.n = n;
    }
    return this.n;
  };
  /* what a property not in the dump computes to: its initial value.  Popup
   * libraries take anything but "none" for a transform, filter... as a
   * containing block, so "" is no answer */
  var CS_INIT = {};
  ('perspective filter backdrop-filter -webkit-backdrop-filter translate scale rotate contain transform box-shadow text-shadow animation animation-name clip-path mask mask-image -webkit-mask-image resize appearance -webkit-appearance scroll-snap-type grid-template-columns grid-template-rows grid-template-areas stroke -webkit-line-clamp container-name offset-path text-decoration-line column-span shape-outside float font-feature-settings=normal:' +
   'normal container-type gap row-gap column-gap mix-blend-mode background-blend-mode color-scheme align-content justify-content align-items justify-items line-break overscroll:' +
   'auto will-change isolation user-select -webkit-user-select pointer-events scroll-behavior overflow-anchor touch-action aspect-ratio align-self justify-self grid-area grid-row grid-column grid-row-start grid-row-end grid-column-start grid-column-end grid-auto-columns grid-auto-rows accent-color column-count column-width flex-basis cursor scroll-snap-stop overscroll-behavior overscroll-behavior-x overscroll-behavior-y scroll-padding scroll-padding-top scroll-padding-bottom scroll-padding-left scroll-padding-right scrollbar-width scrollbar-color scrollbar-gutter top right bottom left image-rendering content-visibility:' +
   '0s transition-duration transition-delay animation-duration animation-delay:0px scroll-margin scroll-margin-top scroll-margin-bottom scroll-margin-left scroll-margin-right outline-offset:' +
   '0 order flex-grow:1 flex-shrink animation-iteration-count zoom fill-opacity stroke-opacity:' +
   'all transition transition-property:ease transition-timing-function animation-timing-function:running animation-play-state:' +
   'row flex-direction grid-auto-flow:nowrap flex-wrap:content-box box-sizing:border-box background-origin background-clip:fill object-fit:50% 50% object-position:' +
   'flat transform-style:visible backface-visibility:manual hyphens:8 tab-size:horizontal-tb writing-mode:solid text-decoration-style:row column-rule:static position').split(':').forEach(function (g, i) {
    var w = g.split(' '), v = i ? w.shift() : 'none';
    if (v === '50%') v += ' ' + w.shift();
    w.forEach(function (n) { CS_INIT[n.replace(/=.*/, '')] = v; });
  });
  var CS_MORE = /^(transform|align-(content|items|self)|justify-(content|items|self)|flex-(direction|wrap|grow|shrink|basis)|object-fit|writing-mode|container-type|cursor|box-sizing|pointer-events|scrollbar-width|color-scheme|row-gap|column-gap|order|column-count|aspect-ratio|-webkit-line-clamp|grid-template-(columns|rows))$/;
  var CS_ALIAS = { 'grid-gap': 'gap', 'grid-row-gap': 'row-gap', 'grid-column-gap': 'column-gap', 'word-wrap': 'overflow-wrap',
    '-webkit-transform': 'transform', '-webkit-box-sizing': 'box-sizing', '-webkit-filter': 'filter', 'inset-block-start': 'top', 'inset-block-end': 'bottom', 'inset-inline-start': 'left', 'inset-inline-end': 'right',
    'inline-size': 'width', 'block-size': 'height', 'line-clamp': '-webkit-line-clamp', 'text-decoration-color': 'color', 'caret-color': 'color', '-webkit-text-fill-color': 'color',
    'padding-inline-start': 'padding-left', 'padding-inline-end': 'padding-right', 'margin-inline-start': 'margin-left', 'margin-inline-end': 'margin-right',
    'padding-block-start': 'padding-top', 'padding-block-end': 'padding-bottom', 'margin-block-start': 'margin-top', 'margin-block-end': 'margin-bottom' };
  var CS_SIDES = ['top', 'right', 'bottom', 'left'];
  function csFour(a) {
    return a[1] !== a[3] ? a.join(' ') : a[0] !== a[2] ? a[0] + ' ' + a[1] + ' ' + a[2] : a[0] !== a[1] ? a[0] + ' ' + a[1] : a[0];
  }
  /* shorthands, of what get() says their parts are; undefined: not one */
  function csShort(k, get) {
    var m, a;
    if (k === 'margin' || k === 'padding' || k === 'inset')
      return csFour(CS_SIDES.map(function (s) { return get(k === 'inset' ? s : k + '-' + s); }));
    if ((m = /^border-(width|style|color)$/.exec(k)))
      return csFour(CS_SIDES.map(function (s) { return get('border-' + s + '-' + m[1]); }));
    if ((m = /^border-(top|right|bottom|left)$/.exec(k)))
      return get(k + '-width') + ' ' + get(k + '-style') + ' ' + get(k + '-color');
    if (/^border-(top|bottom)-(left|right)-radius$/.test(k)) {
      a = String(get('border-radius') || '0px').split(' ');
      var i = { 'border-top-left-radius': 0, 'border-top-right-radius': 1, 'border-bottom-right-radius': 2, 'border-bottom-left-radius': 3 }[k];
      return a[i] || (i === 3 ? a[1] : a[i - 2]) || a[0];
    }
    switch (k) {
    case 'border':
      a = CS_SIDES.map(function (s) { return get('border-' + s); });
      return a[0] === a[1] && a[1] === a[2] && a[2] === a[3] ? a[0] : '';
    case 'overflow': a = [get('overflow-x'), get('overflow-y')]; return a[0] === a[1] ? a[0] : a.join(' ');
    case 'gap': a = [get('row-gap'), get('column-gap')]; return a[0] === a[1] ? a[0] : a.join(' ');
    case 'flex': return get('flex-grow') + ' ' + get('flex-shrink') + ' ' + get('flex-basis');
    case 'flex-flow': return get('flex-direction') + ' ' + get('flex-wrap');
    case 'outline': return get('outline-color') + ' ' + get('outline-style') + ' ' + get('outline-width');
    case 'list-style': return get('list-style-position') + ' ' + get('list-style-image') + ' ' + get('list-style-type');
    case 'background': return get('background-color') + ' ' + get('background-image') + ' ' + get('background-repeat') + ' ' + get('background-attachment') + ' ' +
      get('background-position') + ' / ' + (get('background-size') || 'auto') + ' padding-box border-box';
    case 'font':
      a = get('font-style'); m = get('font-weight');
      return (a && a !== 'normal' ? a + ' ' : '') + (m && m !== '400' ? m + ' ' : '') + get('font-size') +
        (get('line-height') !== 'normal' ? ' / ' + get('line-height') : '') + ' ' + get('font-family');
    case 'transform-origin': a = get('width'); m = get('height');
      return /px$/.test(a) && /px$/.test(m) ? parseFloat(a) / 2 + 'px ' + parseFloat(m) / 2 + 'px' : '50% 50%';
    case 'fill': return 'rgb(0, 0, 0)';
    }
    return undefined;
  }
  /* a dumped value in the form browsers report it */
  function csForm(k, v, get) {
    if (k === 'line-height') {
      if (v === '1.33') return 'normal';
      return /^[\d.]+$/.test(v) ? csNum(parseFloat(v) * (parseFloat(get('font-size')) || 16)) + 'px' : v;
    }
    if (k === 'font-weight') return v === 'normal' ? '400' : v === 'bold' ? '700' : v;
    if (/^(border-\w+|outline)-width$/.test(k)) return /none|hidden/.test(get(k.replace('width', 'style'))) ? '0px' : v;
    if (k === 'text-align') return v === 'default' ? 'start' : v;
    if (k === 'background-size' || k === 'border-spacing') { var p = v.split(' '); return p.length === 2 && p[0] === p[1] ? p[0] : v; }
    return v;
  }
  /* ---------------- CSSOM: element.sheet, document.styleSheets ----------------
   * A <style> sheet's rules live in its text, which NetSurf parses: rule
   * edits are written back (batched to one write per microtask, flushed
   * early by cssRules and getComputedStyle). <link> sheets have no rules. */
  var flushSheets = (function () {
    var dirty = [], queued = false;
    function splitTop(t) {
      /* top-level statements: [prelude, body-or-null] */
      var out = [], i = 0, n = t.length, start = 0, depth = 0, pre = null, bs = 0, q = null;
      for (; i < n; i++) {
        var c = t[i];
        if (q) { if (c === '\\') i++; else if (c === q) q = null; continue; }
        if (c === '"' || c === "'") { q = c; continue; }
        if (c === '/' && t[i + 1] === '*') { var e = t.indexOf('*/', i + 2); i = e < 0 ? n : e + 1; continue; }
        if (c === '{') { if (depth++ === 0) { pre = t.slice(start, i); bs = i + 1; } }
        else if (c === '}') { if (depth > 0 && --depth === 0) { out.push([pre.trim(), t.slice(bs, i)]); start = i + 1; } }
        else if (c === ';' && depth === 0) { var st = t.slice(start, i).trim(); if (st) out.push([st, null]); start = i + 1; }
      }
      return out;
    }
    function stripComments(t) { return t.replace(/\/\*[\s\S]*?\*\//g, ''); }
    function decls(body) {
      var r = [], parts = body.split(';');
      for (var i = 0; i < parts.length; i++) {
        var p = parts[i], c = p.indexOf(':');
        if (c < 0) continue;
        var name = p.slice(0, c).trim(), v = p.slice(c + 1).trim(), imp = '';
        if (!name) continue;
        var m = /\s*!\s*important\s*$/i.exec(v);
        if (m) { imp = 'important'; v = v.slice(0, m.index).trim(); }
        if (name.slice(0, 2) !== '--') name = name.toLowerCase();
        r.push([name, v, imp]);
      }
      return r;
    }
    function camel(k) { return k.replace(/-([a-z])/g, function (a, b) { return b.toUpperCase(); }); }
    function kebab(k) { return k === 'cssFloat' ? 'float' : k.replace(/[A-Z]/g, function (a) { return '-' + a.toLowerCase(); }); }
    function RuleStyle(rule, body) {
      this._r = rule; this._d = decls(stripComments(body || ''));
    }
    RuleStyle.prototype = {
      get cssText() { return this._d.map(function (d) { return d[0] + ': ' + d[1] + (d[2] ? ' !important' : '') + ';'; }).join(' '); },
      set cssText(v) { this._d = decls(stripComments(String(v))); this._ch(); },
      get length() { return this._d.length; },
      item: function (i) { return this._d[i] ? this._d[i][0] : ''; },
      getPropertyValue: function (k) { k = String(k); for (var i = 0; i < this._d.length; i++) if (this._d[i][0] === k) return this._d[i][1]; return ''; },
      getPropertyPriority: function (k) { k = String(k); for (var i = 0; i < this._d.length; i++) if (this._d[i][0] === k) return this._d[i][2]; return ''; },
      setProperty: function (k, v, pri) {
        k = String(k); if (k.slice(0, 2) !== '--') k = k.toLowerCase();
        if (v === null || v === undefined || String(v) === '') return this.removeProperty(k);
        for (var i = 0; i < this._d.length; i++) if (this._d[i][0] === k) { this._d[i][1] = String(v); this._d[i][2] = pri ? 'important' : ''; this._ch(); return; }
        this._d.push([k, String(v), pri ? 'important' : '']); this._ch();
      },
      removeProperty: function (k) {
        k = String(k);
        for (var i = 0; i < this._d.length; i++) if (this._d[i][0] === k) { var v = this._d[i][1]; this._d.splice(i, 1); this._ch(); return v; }
        return '';
      },
      _ch: function () { var r = this._r; while (r && !r._sheet) r = r.parentRule; if (r) touch(r._sheet); }
    };
    function styleProxy(rs) {
      return new Proxy(rs, {
        get: function (t, k) { if (typeof k !== 'string' || k in t) return t[k]; return t.getPropertyValue(kebab(k)); },
        set: function (t, k, v) { if (typeof k !== 'string' || k in t) { t[k] = v; return true; } t.setProperty(kebab(k), v); return true; }
      });
    }
    var TYPES = { charset: 2, 'import': 3, media: 4, 'font-face': 5, page: 6, keyframes: 7, '-webkit-keyframes': 7, namespace: 10, supports: 12 };
    function makeRule(pre, body, sheet, parent) {
      var r = { parentStyleSheet: sheet, parentRule: parent || null };
      if (pre[0] === '@') {
        var at = /^@([-\w]+)\s*([\s\S]*)$/.exec(pre), kw = at ? at[1].toLowerCase() : '', rest = at ? at[2].trim() : '';
        r.type = TYPES[kw] || 0;
        if (kw === 'media' || kw === 'supports') {
          r.conditionText = rest; r.media = { mediaText: rest, length: rest ? rest.split(',').length : 0 };
          r._kids = []; r.cssRules = mkList(function () { return r._kids; }, sheet, r);
          splitTop(body).forEach(function (x) { r._kids.push(new Lazy(null, x)); });
          r.insertRule = function (t, i) { t = quickCheck(t); i = i === undefined ? 0 : i >>> 0; if (i > r._kids.length) throw win.__nsDOMErr('IndexSizeError'); r._kids.splice(i, 0, new Lazy(t)); touch(sheet); return i; };
          r.deleteRule = function (i) { i = i >>> 0; if (i >= r._kids.length) throw win.__nsDOMErr('IndexSizeError'); r._kids.splice(i, 1); touch(sheet); };
          Object.defineProperty(r, 'cssText', { get: function () { return '@' + kw + ' ' + rest + ' { ' + r._kids.map(function (k) { return k.cssText; }).join(' ') + ' }'; } });
        } else if (kw === 'import') {
          var u = /^(?:url\(\s*)?["']?([^"')\s]+)/.exec(rest);
          r.href = u ? u[1] : ''; r.media = { mediaText: '' }; r.styleSheet = null;
          Object.defineProperty(r, 'cssText', { value: pre + ';' });
        } else if (body !== null && (kw === 'font-face' || kw === 'page')) {
          var st = new RuleStyle(r, body); r.style = styleProxy(st);
          Object.defineProperty(r, 'cssText', { get: function () { return '@' + kw + (rest ? ' ' + rest : '') + ' { ' + st.cssText + ' }'; } });
        } else {
          if (r.type === 7) r.name = rest;
          var raw = body === null ? pre + ';' : pre + ' {' + body + '}';
          Object.defineProperty(r, 'cssText', { value: raw });
        }
      } else {
        r.type = 1;
        var sel = pre, st2 = new RuleStyle(r, body);
        r.style = styleProxy(st2);
        Object.defineProperty(r, 'selectorText', { get: function () { return sel; }, set: function (v) { sel = String(v); touch(sheet); } });
        Object.defineProperty(r, 'cssText', { get: function () { return sel + ' { ' + st2.cssText + ' }'; } });
      }
      return r;
    }
    function parseOne(t) {
      var x = splitTop(String(t));
      if (x.length !== 1 || (x[0][1] === null && x[0][0][0] !== '@') || !x[0][0]) throw win.__nsDOMErr('SyntaxError');
      return x[0];
    }
    /* rules are kept as text until a script reads them: styled-components
     * and friends insertRule() thousands of rules and never look at them */
    function Lazy(raw, x) { this._raw = raw; this._x = x || null; }
    Object.defineProperty(Lazy.prototype, 'cssText', { get: function () {
      if (this._raw === null) { var x = this._x; this._raw = x[1] === null ? x[0] + ';' : x[0] + ' {' + x[1] + '}'; }
      return this._raw;
    } });
    function realize(a, i, sheet, parent) {
      var r = a[i];
      if (!(r instanceof Lazy)) return r;
      var x = r._x || splitTop(r._raw)[0] || [r._raw, ''];
      return (a[i] = makeRule(x[0], x[1], sheet, parent));
    }
    function quickCheck(t) {
      t = String(t).trim();
      if (!t || (t[0] !== '@' && t.indexOf('{') < 0) || (t.indexOf('{') >= 0 && t[t.length - 1] !== '}')) throw win.__nsDOMErr('SyntaxError');
      return t;
    }
    function mkList(get, sheet, parent) {
      var l = Object.create(win.CSSRuleList ? win.CSSRuleList.prototype : Object.prototype);
      function at(i) { var a = get(); i = +i; return i >= 0 && i < a.length ? realize(a, i, sheet || null, parent || null) : undefined; }
      Object.defineProperty(l, 'length', { get: function () { return get().length; } });
      Object.defineProperty(l, 'item', { value: function (i) { return at(i >>> 0) || null; } });
      Object.defineProperty(l, '_get', { value: function () { var a = get(); for (var i = 0; i < a.length; i++) realize(a, i, sheet || null, parent || null); return a; } });
      return new Proxy(l, { get: function (t, k) {
        if (typeof k === 'string' && /^\d+$/.test(k)) return at(k);
        return t[k];
      }, has: function (t, k) {	/* ([].map and the like ask) */
        return typeof k === 'string' && /^\d+$/.test(k) ? +k < t.length : k in t;
      } });
    }
    function Sheet(el) {
      this.ownerNode = el; this._el = el; this._text = null; this._rules = [];
      var self = this;
      this._list = mkList(function () { self._load(); return self._rules; }, this, null);
    }
    Sheet.prototype = {
      get type() { return 'text/css'; },
      get href() { return this._el && tag(this._el) === 'link' ? this._el.href : null; },
      get title() { return this._el ? this._el.getAttribute('title') : null; },
      get media() { var m = this._el ? this._el.getAttribute('media') || '' : this._media || ''; return { mediaText: m, length: m ? m.split(',').length : 0, toString: function () { return m; } }; },
      get disabled() { return this._el ? !!this._el.__nsDisabled : !!this._dis; },
      set disabled(v) { if (this._el) this._el.__nsDisabled = !!v; else { this._dis = !!v; touch(this); } },
      get parentStyleSheet() { return null; },
      get ownerRule() { return null; },
      get cssRules() { return this._list; },
      get rules() { return this._list; },
      _load: function () {
        if (this._pend !== undefined) {
          var me = this, p = this._pend; this._pend = undefined;
          splitTop(p).forEach(function (x) { if (x[0].slice(0, 7).toLowerCase() !== '@import') me._rules.push(new Lazy(null, x)); });
        }
        if (!this._el || tag(this._el) !== 'style') return;
        /* the text can only have changed if the document did: scripts
         * walking cssRules[i] would otherwise copy it per rule */
        var g = sheetGen(this._el);
        if (g >= 0 && g === this._gen) return;
        var t = this._el.textContent;
        this._gen = g;
        if (t !== this._text) {
          var self = this; this._text = t; this._rules = [];
          splitTop(t).forEach(function (x) { self._rules.push(new Lazy(null, x)); });
        }
      },
      insertRule: function (t, i) {
        this._load();
        t = quickCheck(t); i = i === undefined ? 0 : i >>> 0;
        if (i > this._rules.length) throw win.__nsDOMErr('IndexSizeError');
        this._rules.splice(i, 0, new Lazy(t)); touch(this);
        return i;
      },
      deleteRule: function (i) {
        this._load(); i = i >>> 0;
        if (i >= this._rules.length) throw win.__nsDOMErr('IndexSizeError');
        this._rules.splice(i, 1); touch(this);
      },
      addRule: function (sel, body, i) { return this.insertRule(sel + ' { ' + (body || '') + ' }', i === undefined ? this.cssRules.length : i), -1; },
      removeRule: function (i) { this.deleteRule(i === undefined ? 0 : i); },
      replaceSync: function (t) {
        if (this._el) { this._el.textContent = String(t); return; }
        /* split into rules only if the page looks at them */
        this._rules = []; this._pend = String(t);
        touch(this);
        this._raw = this._pend; this._rawV = this._ver;
      },
      replace: function (t) { this.replaceSync(t); return Promise.resolve(this); }
    };
    function sheetGen(el) {
      try { return win.__nsmut ? win.__nsmut(el.ownerDocument || document) : -1; } catch (e) { return -1; }
    }
    function touch(sh) {
      sh._ver = (sh._ver || 0) + 1;
      if (dirty.indexOf(sh) < 0) dirty.push(sh);
      if (!queued) { queued = true; Promise.resolve().then(flush); }
    }
    function flush() {
      queued = false;
      var d = dirty; dirty = [];
      var adopted = [];
      d.forEach(function (sh) {
        if (!sh._el) { adopted.push(sh); return; }
        if (tag(sh._el) !== 'style') return;
        var t = sh._rules.map(function (r) { return r.cssText; }).join('\n');
        sh._text = t;
        /* one text node keeps NetSurf's re-parse to a single change */
        var el = sh._el;
        if (el.childNodes.length === 1 && el.firstChild.nodeType === 3) el.firstChild.data = t;
        else el.textContent = t;
        sh._text = el.textContent;
        sh._gen = sheetGen(el);
      });
      if (adopted.length) adoptedChanged(adopted);
    }
    /* adoptedStyleSheets.  A shadow root's go to the engine as they are
     * (__nssheet, __nsadopt: parsed when used, and once for equal texts);
     * the document's become <style>s at the end of <head>. */
    var owners = new Set();
    /* a sheet's text, kept per version */
    function rawOf(sh) {
      var v = sh._ver || 0;
      if (sh._rawV !== v || sh._raw === undefined) { sh._load(); sh._raw = sh._rules.map(function (r) { return r.cssText; }).join('\n'); sh._rawV = v; }
      return sh._raw;
    }
    function adoptIn(root) {
      var ids = [];
      (root.__nsAdopted || []).forEach(function (sh) {
        if (sh._dis) return;
        var v = sh._ver || 0;
        if (sh._idV !== v || !sh._id) {
          var t = rawOf(sh), m = sh.media.mediaText;
          sh._id = win.__nssheet(root, m && m !== 'all' ? '@media ' + m + '{' + t + '}' : t); sh._idV = v;
        }
        if (sh._id) ids.push(sh._id);
      });
      win.__nsadopt(root, ids);
    }
    var adoptQueued = false, docEls = [];
    function refreshAdopted() {
      if (adoptQueued) return;
      adoptQueued = true;
      Promise.resolve().then(function () { adoptQueued = false; refreshAdoptedNow(); });
    }
    /* only changed positions are made again, so that NetSurf parses each
     * new sheet once */
    function refreshAdoptedNow() {
      var want = (doc && doc.__nsAdopted || []).filter(function (sh) { return !sh._dis; }), i = 0;
      while (i < want.length && i < docEls.length && docEls[i].sh === want[i] && docEls[i].v === (want[i]._ver || 0)) i++;
      docEls.splice(i).forEach(function (e) { if (e.el.parentNode) e.el.parentNode.removeChild(e.el); });
      for (; i < want.length; i++) {
        var st = doc.createElement('style');
        st.setAttribute('data-ns-adopted', '');
        st.textContent = rawOf(want[i]);
        (doc.head || doc.documentElement).appendChild(st);
        docEls.push({ sh: want[i], v: want[i]._ver || 0, el: st });
      }
    }
    /* sheets changed after they were adopted */
    function adoptedChanged(list) {
      owners.forEach(function (o) {
        if (!o.__nsAdopted.some(function (sh) { return list.indexOf(sh) >= 0; })) return;
        if (o.nodeType === 11) adoptIn(o); else refreshAdopted();
      });
    }
    function adoptProp(P) {
      if (!P) return;
      function set(o, a) {
        a.forEach(function (sh) { if (!(sh instanceof Sheet) || sh._el) throw win.__nsDOMErr('NotAllowedError'); });
        Object.defineProperty(o, '__nsAdopted', { value: a, configurable: true, writable: true });
        owners.add(o);
        if (o.nodeType === 11) { if (o.host) adoptIn(o); } else refreshAdopted();
      }
      Object.defineProperty(P, 'adoptedStyleSheets', { configurable: true,
        get: function () {
          /* root.adoptedStyleSheets.push(sheet) works too */
          var o = this, a = o.__nsAdopted ? o.__nsAdopted.slice() : [];
          ['push', 'pop', 'shift', 'unshift', 'splice', 'reverse', 'sort'].forEach(function (k) {
            Object.defineProperty(a, k, { value: function () { var r = Array.prototype[k].apply(a, arguments); set(o, a.slice()); return r; } });
          });
          return a;
        },
        set: function (v) { set(this, Array.prototype.slice.call(v || [])); } });
    }
    adoptProp(DP); adoptProp(win.ShadowRoot && win.ShadowRoot.prototype);
    function tag(e) { return e && e.nodeName ? String(e.nodeName).toLowerCase() : ''; }
    function sheetOf(el) {
      var t = tag(el);
      if (t === 'link' && !/(^|\s)stylesheet(\s|$)/i.test(el.getAttribute('rel') || '')) return null;
      if (!el.__nsSheet) Object.defineProperty(el, '__nsSheet', { value: new Sheet(el), configurable: true });
      return el.__nsSheet;
    }
    /* constructable stylesheets: new CSSStyleSheet() + replaceSync */
    force(win, 'CSSStyleSheet', function CSSStyleSheet(opts) {
      if (!(this instanceof CSSStyleSheet)) throw new TypeError("Failed to construct 'CSSStyleSheet': Please use the 'new' operator");
      Sheet.call(this, null);
      this._media = opts && opts.media ? String(opts.media.mediaText || opts.media) : '';
      this._dis = !!(opts && opts.disabled);
    });
    win.CSSStyleSheet.prototype = Sheet.prototype;
    Sheet.prototype.constructor = win.CSSStyleSheet;
    if (!win.CSSRuleList) def(win, 'CSSRuleList', function CSSRuleList() { throw new TypeError('Illegal constructor'); });
    if (!win.CSSRule) def(win, 'CSSRule', { STYLE_RULE: 1, CHARSET_RULE: 2, IMPORT_RULE: 3, MEDIA_RULE: 4, FONT_FACE_RULE: 5, PAGE_RULE: 6, KEYFRAMES_RULE: 7, NAMESPACE_RULE: 10, SUPPORTS_RULE: 12 });
    ['HTMLStyleElement', 'HTMLLinkElement'].forEach(function (n) {
      var P = win[n] && win[n].prototype;
      if (P) forceGetter(P, 'sheet', function () { return this.isConnected === false ? null : sheetOf(this); });
    });
    if (DP) forceGetter(DP, 'styleSheets', function () {
      var els = this.querySelectorAll('style, link[rel]'), a = [];
      for (var i = 0; i < els.length; i++) { if (els[i].hasAttribute('data-ns-adopted')) continue; var sh = sheetOf(els[i]); if (sh) a.push(sh); }
      a.item = function (i) { return a[i] || null; };
      return a;
    });
    return function () { if (dirty.length) flush(); };
  })();

  /* an element in an iframe's document: its media queries see the frame's
   * current size (the frame may have been resized since its last layout) */
  var frameOf = new WeakMap();
  function frameViewport(d) {
    var f = frameOf.get(d);
    if (!f || f.contentDocument !== d) {
      f = null;
      var list = doc.getElementsByTagName('iframe');
      for (var i = 0; i < list.length && !f; i++) { try { if (list[i].contentDocument === d) f = list[i]; } catch (e) { /* ignore */ } }
      if (!f) return null;
      frameOf.set(d, f);
    }
    var cs = win.getComputedStyle(f), w = /^([\d.]+)px$/.exec(cs.width), h = /^([\d.]+)px$/.exec(cs.height);
    return w && h ? [parseFloat(w[1]), parseFloat(h[1])] : null;
  }
  /* is there such a CSS property here?  What "'x' in element.style" says,
   * and pages choose by it (GitHub leaves placing its menus to CSS anchor
   * positioning where anchorName is one).  Yes for what libcss takes, and
   * for the long established properties that only refine looks */
  var CSP_OLD = /^(transition|transform|mask|text|font|border|background|scroll-(behavior|margin|padding|snap)|overscroll|column|break|page|counter|animation-(name|duration|delay|direction|fill-mode|iteration-count|play-state|timing-function)$|overflow|outline|image|shape|fill|stroke|line|list|unicode-bidi|perspective|backface-visibility|(backdrop-)?filter|object|will-change|resize|contain$|content-visibility|touch-action|user-select|appearance|(accent|caret)-color|color-scheme|(mix-blend|background-blend)-mode|isolation|hyphens|tab-size|zoom|all|box|flex|pointer-events|ruby|hanging|marker|paint-order|(dominant|alignment|baseline)-(baseline|shift))(?![a-z])/;
  var CSP = Object.create(null);
  win.__nsCssProp = function (k) {
    var r = CSP[k], given = k;
    if (r !== undefined) return r;
    k = k === 'cssFloat' ? 'float' : csKebab(k);
    r = CSP[k];
    if (r !== undefined) return r;
    if (!/^[a-z-]+$/.test(k)) return CSP[k] = false;
    if (k.slice(0, 2) === '--') return false;
    var n = k.replace(/^-webkit-/, '');
    r = CSP_OLD.test(n) || CS_INIT[n] !== undefined || !!CS_ALIAS[n];
    if (/^text-(box|wrap-)|^-(moz|ms|o)-/.test(n)) r = false;
    if (!r && typeof win.__nscss_supports === 'function') r = !!win.__nscss_supports(k + ':inherit') || !!win.__nscss_supports(n + ':inherit');
    return CSP[given] = CSP[k] = r;
  };
  force(win, 'getComputedStyle', function (el, pseudo) {
    var txt = '';
    if (!pseudo && el) READ(el);
    flushSheets();
    if (el && typeof win.__nscomputed === 'function') {
      var vp = null;
      if (el.ownerDocument && el.ownerDocument !== doc) { try { vp = frameViewport(el.ownerDocument); } catch (e) { vp = null; } }
      try { txt = vp ? win.__nscomputed(el, pseudo ? String(pseudo) : null, vp[0], vp[1]) : win.__nscomputed(el, pseudo ? String(pseudo) : null); } catch (e) { txt = ''; }
    }
    var fb = csFallback(el);
    var d = txt ? new CsDump(txt) : null, more = null, box;
    function val(k) {
      if (typeof k === 'string' && k.charAt(0) === '-' && k.charAt(1) === '-') {
        if (!d || typeof win.__nscomputed !== 'function') return '';
        try { return String(win.__nscomputed(el, pseudo ? String(pseudo) : null, vp ? vp[0] : undefined, vp ? vp[1] : undefined, k)).trim(); } catch (e) { return ''; }
      }
      k = csKebab(k);
      if (CS_ALIAS[k]) k = CS_ALIAS[k];
      if (!d) {
        if (pseudo) return k === 'content' ? 'none' : k === 'display' ? 'inline' : '';
        return fb(k) || CS_INIT[k] || '';
      }
      var v = d.get(k);
      if (v === undefined && CS_MORE.test(k)) {
        if (!more) {
          try { v = String(vp ? win.__nscomputed(el, pseudo ? String(pseudo) : null, vp[0], vp[1], true) : win.__nscomputed(el, pseudo ? String(pseudo) : null, undefined, undefined, true)); } catch (e) { v = ''; }
          more = new CsDump(v);
        }
        v = more.get(k);
      }
      if (v !== undefined) {
        if (pseudo) return k === 'content' && v === 'normal' ? 'none' : csForm(k, v, val);
        var u = used(k, v);
        return u !== undefined ? u : csForm(k, v, val);
      }
      v = csShort(k, val);
      if (v !== undefined) return v;
      return (!pseudo && el && el.style && el.style[csCamel(k)]) || CS_INIT[k] || '';
    }
    /* sizes, padding, margins and offsets are reported as laid out */
    function used(k, v) {
      var m, pos;
      if (vp || typeof win.__nsused !== 'function') return undefined;
      if (k === 'width' || k === 'height') {
        /* (px as given is right already, except in a flex container or
         * beside a limit, when the box is up to date) */
        if (/^(none|inline|contents)$/.test(d.get('display'))) return undefined;
        if (box === undefined) box = win.__nsused(el) || null;
        if (!box || box[12] || (!box[11] && /px$/.test(v))) return undefined;
        var h = k === 'height', n = box[h ? 1 : 0];
        if (/px$/.test(v) && Math.abs(parseFloat(v) - (box[10] ? n + edge(h) : n)) < 1) return undefined;
        return csNum(box[10] ? n + edge(h) : n) + 'px';
      }
      if ((m = /^(padding|margin)-(top|right|bottom|left)$/.exec(k))) {
        if (!/%|auto|calc/.test(v)) return undefined;
        if (box === undefined) box = win.__nsused(el) || null;
        return box ? box[(m[1] === 'margin' ? 6 : 2) + CS_SIDES.indexOf(m[2])] + 'px' : undefined;
      }
      if ((k === 'left' || k === 'top') && !/px$/.test(v)) {
        pos = d.get('position');
        if (pos === 'relative' && v === 'auto') return '0px';
        if (pos !== 'absolute' && pos !== 'fixed') return undefined;
        if (box === undefined) box = win.__nsused(el) || null;
        if (!box) return undefined;
        return (k === 'left' ? el.offsetLeft - box[9] : el.offsetTop - box[6]) + 'px';
      }
      return undefined;
    }
    function edge(h) {
      var a = h ? ['top', 'bottom'] : ['left', 'right'];
      return (h ? box[2] + box[4] : box[3] + box[5]) + (parseFloat(val('border-' + a[0] + '-width')) || 0) + (parseFloat(val('border-' + a[1] + '-width')) || 0);
    }
    return new Proxy({}, { get: function (t, k) {
      if (k === 'getPropertyValue') return val;
      if (k === 'getPropertyPriority') return function () { return ''; };
      if (k === 'item') return function (i) { return d ? d.names()[i] || '' : ''; };
      if (k === 'length') return d ? d.names().length : 0;
      if (k === 'cssText') return '';
      if (k === 'parentRule') return null;
      if (typeof k !== 'string') return undefined;
      if (/^\d+$/.test(k)) return d ? d.names()[+k] : undefined;
      var v = val(k);
      return v === '' && !win.__nsCssProp(k) ? undefined : v;
    }, has: function (t, k) { return typeof k === 'string' && (/^(getPropertyValue|getPropertyPriority|item|length|cssText|parentRule|setProperty|removeProperty)$/.test(k) || win.__nsCssProp(k)); },
      getPrototypeOf: function () { return win.CSSStyleDeclaration ? win.CSSStyleDeclaration.prototype : Object.prototype; } });
  });
  /* history.pushState/replaceState change the document's URL (what
   * location reports and the address bar shows) without a load */
  function histURL(u) {
    if (u === undefined || u === null) return;
    var l = win.location, abs;
    try { abs = new URL(String(u), String(l.href)).href; } catch (e) { throw new DOMException('Invalid URL', 'SecurityError'); }
    var o1 = new URL(abs).origin, o0 = String(l.origin || '');
    if (o1 !== o0 && o0 !== 'null' && o1 !== 'null') throw new DOMException('Cross-origin URL', 'SecurityError');
    if (typeof l.nsSetURL === 'function') l.nsSetURL(abs, false);
  }
  /* the page's own entries (pushState) are kept here: back/forward move
   * through them first (changing the URL and firing popstate, as browsers
   * do), and step the window's real history beyond them */
  var hEnt = [{ url: null, state: null }], hIdx = 0;
  function hTell() {
    var l = win.location;
    if (typeof l.nsHistState === 'function') l.nsHistState(hIdx, hEnt.length - 1 - hIdx);
  }
  function hMove(n) {
    var to = hIdx + n;
    if (to >= 0 && to < hEnt.length) {
      hIdx = to;
      var e = hEnt[to], l = win.location;
      if (e.url === null) e.url = String(l.href);
      if (typeof l.nsSetURL === 'function') l.nsSetURL(e.url, false);
      hist.state = e.state;
      hTell();
      setTimeout(function () {
        var ev;
        try { ev = new PopStateEvent('popstate', { state: e.state }); } catch (x) { ev = new Event('popstate'); ev.state = e.state; }
        win.dispatchEvent(ev);
      }, 0);
      return;
    }
    var l2 = win.location;
    if (typeof l2.nsHistory === 'function') l2.nsHistory(to < 0 ? to : to - (hEnt.length - 1));
  }
  var hist = { length: 1, state: null, scrollRestoration: 'auto',
    pushState: function (s, t, u) {
      var st = s === undefined ? null : s;
      if (hEnt[hIdx].url === null) hEnt[hIdx].url = String(win.location.href);
      histURL(u);
      hEnt.length = hIdx + 1;
      hEnt.push({ url: String(win.location.href), state: st });
      hIdx++;
      hTell();
      this.state = st; this.length++;
    },
    replaceState: function (s, t, u) {
      var st = s === undefined ? null : s;
      histURL(u);
      hEnt[hIdx] = { url: String(win.location.href), state: st };
      this.state = st;
    },
    back: function () { hMove(-1); }, forward: function () { hMove(1); },
    go: function (n) { n = +n || 0; if (n === 0) win.location.reload(); else hMove(n); } };
  force(win, 'history', hist);
  /* alert/confirm/prompt: shown by the webOS app as a modal dialog */
  (function () {
    var nativeAlert = win.alert;
    function show(kind, msg, def) {
      if (typeof win.__nsdialog !== 'function') return undefined;
      return win.__nsdialog(kind, msg === undefined ? '' : String(msg), def === undefined || def === null ? '' : String(def));
    }
    force(win, 'alert', function (msg) {
      var r = show('alert', msg);
      if (r === undefined && typeof nativeAlert === 'function') nativeAlert.call(win, msg === undefined ? '' : String(msg));
    });
    force(win, 'confirm', function (msg) { var r = show('confirm', msg); return r === true; });
    force(win, 'prompt', function (msg, def) { var r = show('prompt', msg, def); return typeof r === 'string' ? r : null; });
  })();
  /* window.open: a window over this one, after a tap or key; closing it, or
   * going back, returns here.  Without a link between the two (noopener), or
   * with too little memory for a second page, this one goes there */
  (function () {
    var openW = win.__nsopenw, opener = win.__nsopener || null;
    delete win.__nsopenw; delete win.__nsopener;
    force(win, 'open', function (url, name, feat) {
      url = url === undefined || url === null ? '' : String(url);
      name = name === undefined || name === null ? '' : String(name);
      feat = feat === undefined || feat === null ? '' : String(feat);
      var abs = '';
      if (url !== '' && !/^about:blank$/i.test(url)) {
        try { abs = new win.URL(url, win.document.baseURI || win.location.href).href; } catch (e) { throw new win.DOMException("Unable to open a window with invalid URL '" + url + "'.", 'SyntaxError'); }
        if (/^javascript:/i.test(abs)) return null;
      }
      var here = /^_(self|parent|top)$/i.test(name), no = /(^|[\s,])no(opener|referrer)(?!\s*=\s*(0|no|false))/i.test(feat);
      if (!here && !no && openW) {
        var p = openW(abs, /^_blank$/i.test(name) ? '' : name, feat);
        if (p && typeof p === 'object') return p;
        if (p === 0) return null;	/* not asked for by the user */
      }
      if (!abs) return here ? win : null;
      setTimeout(function () { win.location.assign(abs); }, 0);
      return no ? null : win;
    });
    force(win, 'close', function () { if (win.__nspopup) win.__nspopup(4, 0); });
    force(win, 'opener', opener);
  })();
  /* window.event: the event being dispatched (the engine keeps it in
   * __nsCurEvent), undefined otherwise; replaceable */
  if (!Object.prototype.hasOwnProperty.call(win, 'event'))
    try {
      Object.defineProperty(win, 'event', { configurable: true, enumerable: false,
        get: function () { var e = win.__nsCurEvent; return e === null ? undefined : e; },
        set: function (v) { Object.defineProperty(win, 'event', { value: v, writable: true, configurable: true, enumerable: true }); } });
    } catch (e) { /* ignore */ }
  force(win, 'focus', function () {});
  force(win, 'blur', function () {});
  force(win, 'print', function () {});
  force(win, 'stop', function () {});
  force(win, 'closed', false);
  force(win, 'frameElement', null);
  force(win, 'length', 0);
  if (win.navigator) {
    /* no plugins and no PDF viewer: empty PluginArray / MimeTypeArray */
    (function () {
      function mk(cname) {
        var C = win[cname];
        if (typeof C !== 'function' || !C.prototype) {
          C = { [cname]: function () { throw new TypeError('Illegal constructor'); } }[cname];
          Object.defineProperty(win, cname, { value: C, writable: true, configurable: true });
        }
        if (typeof C.prototype.item !== 'function' || typeof Object.create(C.prototype).length !== 'number') {
          var P = C.prototype;
          Object.defineProperty(P, 'length', { get: Object.getOwnPropertyDescriptor({ get length() { return 0; } }, 'length').get, configurable: true, enumerable: true });
          P.item = { item: function (i) { return null; } }.item;
          P.namedItem = { namedItem: function (n) { return null; } }.namedItem;
          if (cname === 'PluginArray') P.refresh = { refresh: function () {} }.refresh;
          P[Symbol.iterator] = { values: function () { return [][Symbol.iterator](); } }.values;
          Object.defineProperty(P, Symbol.toStringTag, { value: cname, configurable: true });
        }
        return Object.create(C.prototype);
      }
      force(win.navigator, 'plugins', mk('PluginArray'));
      force(win.navigator, 'mimeTypes', mk('MimeTypeArray'));
      force(win.navigator, 'pdfViewerEnabled', false);
    })();
  }

  /* ---------------- storage ---------------- */
  /* site origin used to key persistent storage (null for opaque origins) */
  function storeOrigin() {
    var l = win.location, p = String(l && l.protocol || '');
    if (p === 'http:' || p === 'https:') return p + '//' + String(l.host).toLowerCase();
    if (p === 'file:') return 'file://';
    return null;
  }
  var STORE_QUOTA = 5 * 1024 * 1024;
  function quotaError() { return new DOMException("Failed to execute 'setItem' on 'Storage': Setting the value exceeded the quota.", 'QuotaExceededError'); }
  /* Storage: plain map, optionally backed by a file (localStorage) */
  function StorageImpl(key) {
    this.d = null; this.key = key; this.size = 0; this.dirty = false;
  }
  StorageImpl.prototype.map = function () {
    if (this.d) return this.d;
    this.d = new Map();
    if (this.key && typeof win.__nsstore_read === 'function') {
      try {
        var raw = win.__nsstore_read(this.key);
        if (raw) { var o = JSON.parse(raw); for (var k in o) { this.d.set(k, String(o[k])); this.size += k.length + String(o[k]).length; } }
      } catch (e) {}
    }
    return this.d;
  };
  StorageImpl.prototype.save = function () {
    if (!this.key || this.dirty || typeof win.__nsstore_write !== 'function') return;
    this.dirty = true;
    var self = this;
    Promise.resolve().then(function () {
      self.dirty = false;
      var o = {};
      self.d.forEach(function (v, k) { o[k] = v; });
      win.__nsstore_write(self.key, self.d.size ? JSON.stringify(o) : null);
    });
  };
  var storageImpl = new WeakMap();
  function Storage() { throw new TypeError('Illegal constructor'); }
  Storage.prototype = {
    getItem: function (k) { var m = storageImpl.get(this).map(); k = String(k); return m.has(k) ? m.get(k) : null; },
    setItem: function (k, v) {
      var s = storageImpl.get(this), m = s.map(); k = String(k); v = String(v);
      var old = m.has(k) ? k.length + m.get(k).length : 0, nw = s.size - old + k.length + v.length;
      if (nw > STORE_QUOTA) throw quotaError();
      if (m.get(k) === v) return;
      m.set(k, v); s.size = nw; s.save();
    },
    removeItem: function (k) {
      var s = storageImpl.get(this), m = s.map(); k = String(k);
      if (!m.has(k)) return;
      s.size -= k.length + m.get(k).length; m.delete(k); s.save();
    },
    clear: function () { var s = storageImpl.get(this), m = s.map(); if (!m.size) return; m.clear(); s.size = 0; s.save(); },
    key: function (i) { var ks = Array.from(storageImpl.get(this).map().keys()); i = Number(i) | 0; return i >= 0 && i < ks.length ? ks[i] : null; },
    get length() { return storageImpl.get(this).map().size; }
  };
  Object.defineProperty(Storage.prototype, Symbol.toStringTag, { value: 'Storage', configurable: true });
  function makeStorage(key) {
    var target = Object.create(Storage.prototype);
    storageImpl.set(target, new StorageImpl(key));
    var P = Storage.prototype;
    /* property access maps to items, like browsers do */
    var px = new Proxy(target, {
      get: function (t, k) {
        if (k === 'length') return storageImpl.get(t).map().size;
        if (typeof k === 'symbol' || k in P) { var v = P[k]; return typeof v === 'function' ? v.bind(px) : v; }
        return t.getItem(k) === null ? undefined : t.getItem(k);
      },
      set: function (t, k, v) { if (typeof k === 'symbol' || k in P) return false; t.setItem(k, v); return true; },
      has: function (t, k) { return typeof k !== 'symbol' && (k in P || t.getItem(k) !== null); },
      deleteProperty: function (t, k) { t.removeItem(k); return true; },
      ownKeys: function (t) { return Array.from(storageImpl.get(t).map().keys()); },
      getOwnPropertyDescriptor: function (t, k) {
        var v = typeof k === 'string' ? t.getItem(k) : null;
        return v === null ? undefined : { value: v, writable: true, enumerable: true, configurable: true };
      },
      getPrototypeOf: function () { return P; }
    });
    storageImpl.set(px, storageImpl.get(target));
    return px;
  }
  force(win, 'Storage', Storage);
  (function () {
    var o = storeOrigin(), ls = null, ss = null;
    forceGetter(win, 'localStorage', function () { return ls || (ls = makeStorage(o ? o + '|ls' : null)); });
    forceGetter(win, 'sessionStorage', function () { return ss || (ss = makeStorage(null)); });
  })();

  /* ---------------- media queries ----------------
   * the CSS engine decides (__nsmedia), so scripts and @media agree */
  (function () {
    var impl = new WeakMap(), live = [], hooked = false, native = win.__nsmedia;
    function test(q) { return typeof native === 'function' && !!native(doc, q); }
    function recheck() {
      live.slice().forEach(function (l) {
        var s = impl.get(l), now = test(s.q);
        if (now === s.last) return;
        s.last = now;
        var e = new win.Event('change');
        Object.defineProperty(e, 'matches', { value: now, enumerable: true });
        Object.defineProperty(e, 'media', { value: s.q, enumerable: true });
        l.dispatchEvent(e);
      });
    }
    function watch(l) {
      var s = impl.get(l);
      if (live.indexOf(l) < 0) { s.last = test(s.q); live.push(l); }
      if (!hooked) { hooked = true; win.addEventListener('resize', recheck); }
    }
    function MediaQueryList() { throw new TypeError('Illegal constructor'); }
    MediaQueryList.prototype = {
      get matches() { return test(impl.get(this).q); },
      get media() { return impl.get(this).q; },
      get onchange() { return impl.get(this).on; },
      set onchange(f) { impl.get(this).on = typeof f === 'function' ? f : null; if (f) watch(this); },
      addEventListener: function (t, f) {
        var s = impl.get(this);
        if (t !== 'change' || !f) return;
        if (s.fns.indexOf(f) < 0) s.fns.push(f);
        watch(this);
      },
      removeEventListener: function (t, f) {
        var s = impl.get(this), i = t === 'change' ? s.fns.indexOf(f) : -1;
        if (i >= 0) s.fns.splice(i, 1);
        if (!s.fns.length && !s.on && (i = live.indexOf(this)) >= 0) live.splice(i, 1);
      },
      addListener: function (f) { this.addEventListener('change', f); },
      removeListener: function (f) { this.removeEventListener('change', f); },
      dispatchEvent: function (e) {
        var s = impl.get(this), l = this;
        s.fns.concat(s.on ? [s.on] : []).forEach(function (f) {
          try { if (typeof f === 'function') f.call(l, e); else f.handleEvent(e); }
          catch (x) { if (win.console) console.error(x); }
        });
        return true;
      }
    };
    Object.defineProperty(MediaQueryList.prototype, 'constructor', { value: MediaQueryList, writable: true, configurable: true });
    Object.defineProperty(MediaQueryList.prototype, Symbol.toStringTag, { value: 'MediaQueryList', configurable: true });
    def(win, 'MediaQueryList', MediaQueryList);
    def(win, 'matchMedia', function (q) {
      var l = Object.create(MediaQueryList.prototype);
      impl.set(l, { q: String(q).trim(), fns: [], on: null, last: false });
      return l;
    });
  })();

  /* ---------------- observers ---------------- */
  /* IntersectionObserver measured against the current layout (__nsrect,
   * __nsview).  Callbacks run only when a target's state changes, as in
   * real browsers: reporting everything as visible made pages that react
   * to visibility (preloaders, lazy loaders) do all their work at once and
   * again on every change.  One shared checker serves all observers: it
   * runs soon after observe(), when the scroll position, viewport or
   * document size changes (polled cheaply), and every few seconds for
   * other layout shifts, and only while something is observed. */
  (function () {
    var later = setTimeout, all = [], timer = null, lastView = '', lastFull = 0, dirty = false;
    Object.defineProperty(win, '__nsIOMoved', { configurable: true, value: function () { dirty = true; } });
    var POLL = 250, FULL = 5000;	/* the view key includes the document size, so most layout changes are seen at once */
    function view() { var v = typeof win.__nsview === 'function' ? win.__nsview(doc) : null; return v || [1024, 680, 0, 0, 1024, 680]; }
    function margins(m) {
      var p = String(m == null ? '0px' : m).trim().split(/\s+/), out = [];
      if (p.length > 4 || p[0] === '') p = ['0px'];
      for (var i = 0; i < p.length; i++) {
        var mm = /^(-?\d*\.?\d+)(px|%)?$/.exec(p[i]);
        if (!mm || (!mm[2] && +mm[1] !== 0)) throw new SyntaxError("Failed to construct 'IntersectionObserver': rootMargin must be specified in pixels or percent.");
        out.push([+mm[1], mm[2] === '%']);
      }
      while (out.length < 4) out.push(out.length === 3 ? out[1] : out[out.length === 1 ? 0 : out.length - 2]);
      return out;	/* top right bottom left */
    }
    function thresholds(t) {
      var l = t === undefined ? [0] : Array.isArray(t) ? t.slice() : [t];
      for (var i = 0; i < l.length; i++) {
        l[i] = +l[i];
        if (!(l[i] >= 0 && l[i] <= 1)) throw new RangeError('Threshold values must be numbers between 0 and 1');
      }
      return l.length ? l.sort(function (a, b) { return a - b; }) : [0];
    }
    function nowMs() { try { return win.performance.now(); } catch (e) { return Date.now(); } }
    function DOMRectLike(x, y, w, h) { return { x: x, y: y, width: w, height: h, top: y, left: x, right: x + w, bottom: y + h }; }
    function measure(o, el, v) {
      var rr, a = typeof win.__nsrect === 'function' ? win.__nsrect(el) : null, m = o._m;
      if (o.root && o.root.nodeType === 1) {
        var ra = win.__nsrect(o.root);
        rr = ra ? [ra[0], ra[1], ra[2], ra[3]] : null;
      } else rr = [0, 0, v[0], v[1]];
      var tr = a ? [a[0], a[1], a[2], a[3]] : [0, 0, 0, 0];
      if (!rr || !a) return { hit: false, ratio: 0, t: tr, r: rr || [0, 0, 0, 0], i: [0, 0, 0, 0] };
      var mt = m[0][1] ? m[0][0] * rr[3] / 100 : m[0][0], mr = m[1][1] ? m[1][0] * rr[2] / 100 : m[1][0];
      var mb = m[2][1] ? m[2][0] * rr[3] / 100 : m[2][0], ml = m[3][1] ? m[3][0] * rr[2] / 100 : m[3][0];
      var rx0 = rr[0] - ml, ry0 = rr[1] - mt, rx1 = rr[0] + rr[2] + mr, ry1 = rr[1] + rr[3] + mb;
      var x0 = Math.max(tr[0], rx0), y0 = Math.max(tr[1], ry0);
      var x1 = Math.min(tr[0] + tr[2], rx1), y1 = Math.min(tr[1] + tr[3], ry1);
      var hit = x1 >= x0 && y1 >= y0;	/* a detached element has no box */
      var area = tr[2] * tr[3], ia = hit ? (x1 - x0) * (y1 - y0) : 0;
      var ratio = hit ? (area > 0 ? ia / area : 1) : 0;
      return { hit: hit, ratio: ratio, t: tr, r: [rx0, ry0, rx1 - rx0, ry1 - ry0], i: hit ? [x0, y0, x1 - x0, y1 - y0] : [0, 0, 0, 0] };
    }
    function band(o, ms) {
      if (!ms.hit) return -1;
      var b = 0;
      for (var i = 0; i < o._th.length; i++) if (ms.ratio >= o._th[i]) b = i + 1;
      return b;
    }
    function check(full) {
      timer = null;
      var v = view(), key = v.join(',');
      var moved = key !== lastView, t = nowMs();
      if (moved || full || dirty || t - lastFull >= FULL) {
        lastView = key; lastFull = t; dirty = false;
        var obs = all.slice();
        for (var k = 0; k < obs.length; k++) {
          var o = obs[k];
          for (var j = 0; j < o._t.length; j++) {
            var tg = o._t[j], ms = measure(o, tg.el, v), b = band(o, ms);
            if (b === tg.b) continue;
            /* no box yet while the page is still loading: not laid out,
             * so wait rather than report it hidden and then shown */
            if (tg.b === -2 && !ms.hit && !ms.t[2] && !ms.t[3] && doc.readyState !== 'complete') continue;
            tg.b = b;
            var en = Object.create(IOE.prototype);
            en.target = tg.el; en.time = t; en.isIntersecting = ms.hit; en.isVisible = false; en.intersectionRatio = ms.ratio;
            en.boundingClientRect = DOMRectLike(ms.t[0], ms.t[1], ms.t[2], ms.t[3]);
            en.intersectionRect = DOMRectLike(ms.i[0], ms.i[1], ms.i[2], ms.i[3]);
            en.rootBounds = DOMRectLike(ms.r[0], ms.r[1], ms.r[2], ms.r[3]);
            o._q.push(en);
          }
        }
        pump();
      }
      arm(POLL);
    }
    /* deliver queued entries for at most ~50 ms per task, the rest in
     * later tasks, so input and drawing are handled in between */
    var pumping = false;
    function pump() {
      if (pumping) return;
      var t0 = nowMs(), more = false;
      pumping = true;
      try {
        for (var k = 0; k < all.length; k++) {
          var o = all[k];
          if (!o._q.length) continue;
          if (nowMs() - t0 > 50) { more = true; break; }
          deliver(o);
          if (o._q.length) more = true;
        }
      } finally { pumping = false; }
      if (more) later(pump, 0);
    }
    /* entries go to the callback in batches: a page whose callback is slow
     * per entry (route matching per link, say) gets them a few at a time
     * with the browser free in between, instead of one long freeze */
    function deliver(o) {
      if (!o._q.length || o._busy) return;
      var n = o._batch || 4, q = o._q.slice(0, n);
      o._q = o._q.slice(n);
      var t0 = nowMs();
      o._busy = true;
      try { o._cb.call(o, q, o); }
      catch (e) { if (win.console) console.error(e); }
      o._busy = false;
      var took = nowMs() - t0;
      o._batch = took > 50 ? 1 : took < 10 ? Math.min(64, n * 2) : n;
    }
    function arm(ms) {
      if (timer !== null) return;
      for (var i = 0; i < all.length; i++) if (all[i]._t.length) { timer = later(check, ms); return; }
    }
    function soon() {
      /* a new target is reported promptly, in its own task */
      dirty = true;
      if (timer !== null) return;
      timer = later(function () { check(true); }, 0);
    }
    /* entries are real IntersectionObserverEntry objects: feature checks
     * look for its prototype's fields (else sites load a JS polyfill) */
    function IOE() { throw new TypeError('Illegal constructor'); }
    [['target', null], ['time', 0], ['isIntersecting', false], ['isVisible', false], ['intersectionRatio', 0],
     ['boundingClientRect', null], ['intersectionRect', null], ['rootBounds', null]].forEach(function (kv) {
      Object.defineProperty(IOE.prototype, kv[0], { value: kv[1], writable: true, enumerable: true, configurable: true });
    });
    function IntersectionObserver(cb, opt) {
      if (typeof cb !== 'function') throw new TypeError("Failed to construct 'IntersectionObserver': parameter 1 is not of type 'Function'.");
      opt = opt || {};
      this._cb = cb; this._t = []; this._q = [];
      this._m = margins(opt.rootMargin);
      this._th = thresholds(opt.threshold);
      this.root = opt.root || null;
      this.rootMargin = this._m.map(function (x) { return x[0] + (x[1] ? '%' : 'px'); }).join(' ');
      this.thresholds = Object.freeze(this._th.slice());
      this.scrollMargin = '0px 0px 0px 0px';
      this.delay = 0; this.trackVisibility = false;
    }
    IntersectionObserver.prototype.observe = function (el) {
      if (!el || el.nodeType !== 1) throw new TypeError("Failed to execute 'observe' on 'IntersectionObserver': parameter 1 is not of type 'Element'.");
      for (var i = 0; i < this._t.length; i++) if (this._t[i].el === el) return;
      this._t.push({ el: el, b: -2 });
      if (all.indexOf(this) < 0) all.push(this);
      soon();
    };
    IntersectionObserver.prototype.unobserve = function (el) {
      for (var i = 0; i < this._t.length; i++) if (this._t[i].el === el) { this._t.splice(i, 1); break; }
      if (!this._t.length) this.disconnect();
    };
    IntersectionObserver.prototype.disconnect = function () {
      this._t = []; this._q = [];
      var i = all.indexOf(this);
      if (i >= 0) all.splice(i, 1);
    };
    IntersectionObserver.prototype.takeRecords = function () { var q = this._q; this._q = []; return q; };
    force(win, 'IntersectionObserver', IntersectionObserver);
    force(win, 'IntersectionObserverEntry', IOE);
  })();
  /* ResizeObserver: the first observation is always delivered (components
   * commonly wait for it before rendering), later ones when a target's
   * size changes.  Sizes are checked after observe(), on window resize
   * and load, and twice more (1 s and 3 s) after each of those.  Only observed elements are
   * measured, so it costs nothing on pages that do not use it. */
  (function () {
    var all = [], timer = null, quiet = 0;
    function size(el) {
      var a = typeof win.__nsrect === 'function' ? win.__nsrect(el) : null;
      if (!a) return { w: 0, h: 0, bw: 0, bh: 0, pl: 0, pt: 0 };
      /* (from the layout, not getComputedStyle: that is slow for the
       * hundreds of elements some pages watch) */
      var pl = a[11], pt = a[12], pr = a[13], pb = a[14];
      var bw = a[2], bh = a[3];
      return { bw: bw, bh: bh, pl: pl, pt: pt,
        w: Math.max(0, bw - (a[4] || 0) - (a[6] || 0) - pl - pr),
        h: Math.max(0, bh - (a[5] || 0) - (a[7] || 0) - pt - pb) };
    }
    function entry(t, z) {
      var cr = { x: z.pl, y: z.pt, width: z.w, height: z.h, top: z.pt, left: z.pl, right: z.pl + z.w, bottom: z.pt + z.h };
      cr.toJSON = function () { return { x: cr.x, y: cr.y, width: cr.width, height: cr.height, top: cr.top, left: cr.left, right: cr.right, bottom: cr.bottom }; };
      var cb = [{ inlineSize: z.w, blockSize: z.h }], bb = [{ inlineSize: z.bw, blockSize: z.bh }];
      var en = Object.create(ROE.prototype);
      en.target = t; en.contentRect = cr; en.contentBoxSize = cb; en.borderBoxSize = bb; en.devicePixelContentBoxSize = cb;
      return en;
    }
    function check() {
      timer = null;
      var changed = false, obs = all.slice();
      for (var k = 0; k < obs.length; k++) {
        var o = obs[k], list = [];
        for (var j = 0; j < o._t.length; j++) {
          var t = o._t[j], z = size(t.el);
          var w = t.box === 'border-box' ? z.bw : z.w, h = t.box === 'border-box' ? z.bh : z.h;
          if (t.w === w && t.h === h) continue;
          t.w = w; t.h = h; list.push(entry(t.el, z));
        }
        if (list.length) {
          changed = true;
          try { o._cb.call(o, list, o); } catch (e) { if (win.console) console.error(e); }
        }
      }
      /* a couple of follow-up checks, then none until the next observe()
       * or resize: each check can force a layout of a busy page */
      if (all.length && quiet < 2) timer = setTimeout(check, quiet++ ? 3000 : 1000);
    }
    function soon() {
      quiet = 0;
      if (timer) clearTimeout(timer);
      timer = setTimeout(check, 0);
    }
    function ROE() { throw new TypeError('Illegal constructor'); }
    function ResizeObserver(cb) {
      if (typeof cb !== 'function') throw new TypeError("Failed to construct 'ResizeObserver': parameter 1 is not of type 'Function'.");
      this._cb = cb; this._t = [];
    }
    ResizeObserver.prototype.observe = function (el, opt) {
      if (!el || el.nodeType !== 1) throw new TypeError("Failed to execute 'observe' on 'ResizeObserver': parameter 1 is not of type 'Element'.");
      for (var i = 0; i < this._t.length; i++) if (this._t[i].el === el) return;
      this._t.push({ el: el, w: -1, h: -1, box: opt && opt.box || 'content-box' });
      if (all.indexOf(this) < 0) all.push(this);
      soon();
    };
    ResizeObserver.prototype.unobserve = function (el) {
      for (var i = 0; i < this._t.length; i++) if (this._t[i].el === el) { this._t.splice(i, 1); break; }
      if (!this._t.length) this.disconnect();
    };
    ResizeObserver.prototype.disconnect = function () {
      this._t = [];
      var i = all.indexOf(this);
      if (i >= 0) all.splice(i, 1);
    };
    win.addEventListener('resize', function () { if (all.length) soon(); });
    win.addEventListener('load', function () { if (all.length) soon(); });
    force(win, 'ResizeObserver', ResizeObserver);
    force(win, 'ResizeObserverEntry', ROE);
  })();
  def(win, 'PerformanceObserver', function () { this.observe = function () {}; this.disconnect = function () {}; this.takeRecords = function () { return []; }; });
  /* no entry types observable: web-vitals and the like check this first */
  if (typeof win.PerformanceObserver === 'function' && !Array.isArray(win.PerformanceObserver.supportedEntryTypes))
    try { Object.defineProperty(win.PerformanceObserver, 'supportedEntryTypes', { configurable: true, get: function () { return Object.freeze([]); } }); } catch (e) { /* ignore */ }
  if (!win.performance) def(win, 'performance', { now: function () { return Date.now(); }, mark: function () {}, measure: function () {}, getEntriesByName: function () { return []; }, getEntriesByType: function () { return []; }, timing: {} });
  /* User Timing on whatever performance object there is (NetSurf's native
   * one has now() only) */
  (function () {
    var P = win.performance;
    if (!P) return;
    var t0 = Date.now(), entries = [];
    function now() { try { return P.now(); } catch (e) { return Date.now() - t0; } }
    /* the entry classes, for instanceof checks (analytics) */
    function cls(name, parent) {
      if (typeof win[name] === 'function') return win[name];
      var F = function () { throw new TypeError('Illegal constructor'); };
      if (parent) F.prototype = Object.create(parent.prototype, { constructor: { value: F, writable: true, configurable: true } });
      try { Object.defineProperty(F, 'name', { value: name }); } catch (e) { /* ignore */ }
      def(win, name, F);
      return F;
    }
    var PE = cls('PerformanceEntry'), PRT = cls('PerformanceResourceTiming', PE);
    var PROTO = { mark: cls('PerformanceMark', PE).prototype, measure: cls('PerformanceMeasure', PE).prototype,
      navigation: cls('PerformanceNavigationTiming', PRT).prototype, resource: PRT.prototype, paint: cls('PerformancePaintTiming', PE).prototype };
    cls('PerformanceObserverEntryList');
    var PNV = cls('PerformanceNavigation');
    [['TYPE_NAVIGATE', 0], ['TYPE_RELOAD', 1], ['TYPE_BACK_FORWARD', 2], ['TYPE_RESERVED', 255]].forEach(function (c) { if (!(c[0] in PNV)) PNV[c[0]] = PNV.prototype[c[0]] = c[1]; });
    cls('PerformanceTiming');
    function entry(name, type, start, dur, detail) {
      var e = Object.create(PROTO[type] || PE.prototype);
      e.name = String(name); e.entryType = type; e.startTime = start; e.duration = dur; e.detail = detail === undefined ? null : detail;
      e.toJSON = function () { return { name: this.name, entryType: this.entryType, startTime: this.startTime, duration: this.duration }; };
      return e;
    }
    function markTime(m) {
      if (m === undefined || m === null) return undefined;
      if (typeof m === 'number') return m;
      for (var i = entries.length - 1; i >= 0; i--) if (entries[i].entryType === 'mark' && entries[i].name === String(m)) return entries[i].startTime;
      /* PerformanceTiming attribute names are valid marks too */
      if (/^(navigationStart|unloadEvent(Start|End)|redirect(Start|End)|fetchStart|domainLookup(Start|End)|connect(Start|End)|secureConnectionStart|request(Start)|response(Start|End)|domLoading|domInteractive|domContentLoadedEvent(Start|End)|domComplete|loadEvent(Start|End))$/.test(String(m))) return 0;
      throw win.__nsDOMErr ? win.__nsDOMErr('SyntaxError') : new SyntaxError('no mark ' + m);
    }
    function put(k, f) { if (typeof P[k] !== 'function') { try { Object.defineProperty(P, k, { value: f, writable: true, configurable: true }); } catch (e) { /* ignore */ } } }
    put('mark', function (name, opt) {
      var e = entry(name, 'mark', opt && typeof opt.startTime === 'number' ? opt.startTime : now(), 0, opt && opt.detail);
      entries.push(e); return e;
    });
    put('measure', function (name, a, b) {
      var start, end, detail;
      if (a && typeof a === 'object') { start = markTime(a.start); end = a.end !== undefined ? markTime(a.end) : (a.duration !== undefined && start !== undefined ? start + a.duration : undefined); detail = a.detail; }
      else { start = markTime(a); end = markTime(b); }
      if (start === undefined) start = 0;
      if (end === undefined) end = now();
      var e = entry(name, 'measure', start, end - start, detail);
      entries.push(e); return e;
    });
    put('getEntries', function () { return entries.slice(); });
    put('getEntriesByType', function (t) { return entries.filter(function (e) { return e.entryType === String(t); }); });
    put('getEntriesByName', function (n, t) { return entries.filter(function (e) { return e.name === String(n) && (t === undefined || e.entryType === String(t)); }); });
    put('clearMarks', function (n) { entries = entries.filter(function (e) { return e.entryType !== 'mark' || (n !== undefined && e.name !== String(n)); }); });
    put('clearMeasures', function (n) { entries = entries.filter(function (e) { return e.entryType !== 'measure' || (n !== undefined && e.name !== String(n)); }); });
    put('clearResourceTimings', function () {});
    put('setResourceTimingBufferSize', function () {});
    put('toJSON', function () { return { timeOrigin: P.timeOrigin }; });
    if (!('timeOrigin' in P)) try { Object.defineProperty(P, 'timeOrigin', { value: t0, configurable: true }); } catch (e) { /* ignore */ }
    /* the navigation entry and PerformanceTiming: analytics read
     * getEntriesByType('navigation')[0].domContentLoadedEventStart etc.
     * Network phases are not measured here: they read as fetch start (0);
     * the document phases are filled in as they happen */
    var nav = entry(String(win.location && win.location.href || ''), 'navigation', 0, 0);
    var NAVF = ['unloadEventStart', 'unloadEventEnd', 'redirectStart', 'redirectEnd', 'workerStart', 'fetchStart', 'domainLookupStart', 'domainLookupEnd',
      'connectStart', 'connectEnd', 'secureConnectionStart', 'requestStart', 'responseStart', 'responseEnd', 'domInteractive',
      'domContentLoadedEventStart', 'domContentLoadedEventEnd', 'domComplete', 'loadEventStart', 'loadEventEnd'];
    NAVF.forEach(function (k) { nav[k] = 0; });
    nav.type = 'navigate'; nav.redirectCount = 0; nav.initiatorType = 'navigation'; nav.nextHopProtocol = 'http/1.1';
    nav.transferSize = 0; nav.encodedBodySize = 0; nav.decodedBodySize = 0; nav.serverTiming = []; nav.renderBlockingStatus = 'non-blocking';
    nav.responseStatus = 200; nav.activationStart = 0; nav.deliveryType = '';
    nav.toJSON = function () { var o = {}, self = this; Object.keys(self).forEach(function (k) { if (typeof self[k] !== 'function') o[k] = self[k]; }); return o; };
    entries.push(nav);
    var timing = { navigationStart: t0, domLoading: t0 };
    NAVF.forEach(function (k) { if (k !== 'workerStart') timing[k] = k === 'unloadEventStart' || k === 'unloadEventEnd' || k === 'redirectStart' || k === 'redirectEnd' || k === 'secureConnectionStart' || /^(domInteractive|domContentLoaded|domComplete|loadEvent)/.test(k) ? 0 : t0; });
    timing.toJSON = function () { var o = {}, self = this; Object.keys(self).forEach(function (k) { if (typeof self[k] !== 'function') o[k] = self[k]; }); return o; };
    function stamp(keys) { var r = now(); keys.forEach(function (k) { nav[k] = r; timing[k] = Math.round(t0 + r); }); return r; }
    stamp(['responseStart', 'responseEnd']);
    try {
      win.document.addEventListener('DOMContentLoaded', function () { stamp(['domInteractive', 'domContentLoadedEventStart']); setTimeout(function () { stamp(['domContentLoadedEventEnd']); }, 0); }, true);
      win.addEventListener('load', function () { stamp(['domComplete', 'loadEventStart']); setTimeout(function () { nav.duration = stamp(['loadEventEnd']); }, 0); }, true);
    } catch (e) { /* ignore */ }
    var t = P.timing;
    if (!t || typeof t !== 'object' || !('domContentLoadedEventStart' in t)) try { Object.defineProperty(P, 'timing', { value: timing, configurable: true }); } catch (e) { /* ignore */ }
    if (!('navigation' in P) || !P.navigation || P.navigation.type === undefined) try { Object.defineProperty(P, 'navigation', { value: { type: 0, redirectCount: 0, TYPE_NAVIGATE: 0, TYPE_RELOAD: 1, TYPE_BACK_FORWARD: 2 }, configurable: true }); } catch (e) { /* ignore */ }
  })();

  /* ---------------- networking ---------------- */
  var pending = {}, nextId = 1, looseImg = null;   /* <img> not laid out -> its native id */
  function absURL(u) {
    try { return new URL(String(u), (win.document && win.document.baseURI) || String(win.location.href)).href; } catch (e) { return String(u); }
  }
  Object.defineProperty(win, '__nsfetch_done', { configurable: true, value: function (id, status, text, ctype, url, raw) {
    var p = pending[id];
    delete pending[id];
    if (p) p(status, text, ctype, url, raw || '');
  } });
  /* headers: a Headers object, sent as "Name: value" lines */
  /* does a request go without cookies (Fetch: credentials mode) */
  function noCookies(url, cred) {
    if (cred === 'include') return false;
    if (cred === 'omit') return true;
    try { return new URL(absURL(url)).origin !== win.location.origin; } catch (e) { return false; }
  }
  /* a script was given an HLS playlist (see <video>, below) */
  var onPlaylist = null;
  function isPlaylist(b) {
    if (typeof b === 'string') return b.slice(0, 7) === '#EXTM3U';
    b = b instanceof ArrayBuffer ? new Uint8Array(b, 0, Math.min(7, b.byteLength)) : b;
    for (var i = 0; i < 7; i++) if (!b || b[i] !== '#EXTM3U'.charCodeAt(i)) return false;
    return true;
  }
  function nsRequest(method, url, body, done, headers, cred) {
    var id = nextId++, lines = [], fields = Array.isArray(body);
    if (headers) headers.forEach(function (v, k) { if (fields && k === 'content-type') return; if (!/^(host|content-length|connection|cookie|x-netsurf-method)$/i.test(k)) lines.push(k + ': ' + String(v).replace(/[\r\n]+/g, ' ')); });
    /* no type is given unless the page gave one */
    if (body && typeof body === 'object' && !fields && !lines.some(function (l) { return /^content-type:/i.test(l); })) lines.push('Content-Type:');
    pending[id] = !onPlaylist ? done : function (status, bytes, ctype, last) {
      if (status >= 200 && status < 300 && isPlaylist(bytes)) onPlaylist(last || absURL(url));
      done.apply(this, arguments);
    };
    if (!win.__nsfetch(id, method, absURL(url), body === undefined || body === null ? null : typeof body === 'object' ? body : String(body), lines.join('\n'), noCookies(url, cred))) {
      delete pending[id];
      setTimeout(function () { done(0, '', '', url, ''); }, 0);
    }
  }
  var STATUS_TEXT = { 200: 'OK', 201: 'Created', 202: 'Accepted', 204: 'No Content', 206: 'Partial Content', 301: 'Moved Permanently',
    302: 'Found', 303: 'See Other', 304: 'Not Modified', 307: 'Temporary Redirect', 308: 'Permanent Redirect', 400: 'Bad Request',
    401: 'Unauthorized', 403: 'Forbidden', 404: 'Not Found', 405: 'Method Not Allowed', 409: 'Conflict', 410: 'Gone',
    413: 'Payload Too Large', 415: 'Unsupported Media Type', 422: 'Unprocessable Entity', 429: 'Too Many Requests',
    500: 'Internal Server Error', 501: 'Not Implemented', 502: 'Bad Gateway', 503: 'Service Unavailable', 504: 'Gateway Timeout' };
  function parseRawHeaders(raw) {
    var h = new Headers();
    String(raw || '').split('\r\n').forEach(function (line) {
      var i = line.indexOf(':');
      if (i > 0) h.append(line.slice(0, i).trim(), line.slice(i + 1).trim());
    });
    return h;
  }
  /* the Content-Type a body implies when the page sets none */
  function bodyType(body) {
    if (body === undefined || body === null) return null;
    if (typeof body === 'string') return 'text/plain;charset=UTF-8';
    if (win.FormData && body instanceof win.FormData) return body._boundary ? 'multipart/form-data; boundary=' + body._boundary() : 'application/x-www-form-urlencoded;charset=UTF-8';
    if (win.URLSearchParams && body instanceof win.URLSearchParams) return 'application/x-www-form-urlencoded;charset=UTF-8';
    if (body instanceof Blob) return body.type || null;
    return null;
  }

  function Headers(init) {
    this._h = {};
    if (init) {
      if (init instanceof Headers) init = init._h;
      if (Array.isArray(init)) init.forEach(function (kv) { this.set(kv[0], kv[1]); }, this);
      else for (var k in init) this.set(k, init[k]);
    }
  }
  Headers.prototype = {
    get: function (k) { k = String(k).toLowerCase(); return k in this._h ? this._h[k] : null; },
    set: function (k, v) { this._h[String(k).toLowerCase()] = String(v); },
    append: function (k, v) { k = String(k).toLowerCase(); this._h[k] = k in this._h ? this._h[k] + ', ' + String(v) : String(v); },
    getSetCookie: function () { return []; },
    entries: function () { var h = this._h; return Object.keys(h).sort().map(function (k) { return [k, h[k]]; })[Symbol.iterator](); },
    keys: function () { return Object.keys(this._h).sort()[Symbol.iterator](); },
    values: function () { var h = this._h; return Object.keys(h).sort().map(function (k) { return h[k]; })[Symbol.iterator](); },
    has: function (k) { return String(k).toLowerCase() in this._h; },
    delete: function (k) { delete this._h[String(k).toLowerCase()]; },
    forEach: function (f, t) { for (var k in this._h) f.call(t, this._h[k], k, this); }
  };
  Headers.prototype[Symbol.iterator] = Headers.prototype.entries;
  /* bodies are bytes; text is decoded natively when asked for */
  function decodeBytes(b) {
    if (typeof win.__nsdecode === 'function') return win.__nsdecode(b);
    return utf8dec(b instanceof ArrayBuffer ? new Uint8Array(b) : b);
  }
  function bodyBytes(body) {
    if (body === undefined || body === null) return new Uint8Array(0);
    if (body instanceof ArrayBuffer) return new Uint8Array(body);
    if (ArrayBuffer.isView(body)) return new Uint8Array(body.buffer, body.byteOffset, body.byteLength);
    if (body instanceof Blob) return body._b;
    return utf8enc(String(body));
  }
  function Response(body, init) {
    init = init || {};
    Object.defineProperty(this, '_b', { value: bodyBytes(body), writable: true });
    this.status = init.status === undefined ? 200 : init.status;
    this.ok = this.status >= 200 && this.status < 300;
    this.statusText = init.statusText !== undefined ? String(init.statusText) : (STATUS_TEXT[this.status] || '');
    this.headers = init.headers instanceof Headers ? init.headers : new Headers(init.headers);
    if (body !== undefined && body !== null && !this.headers.get('content-type')) {
      if (typeof body === 'string') this.headers.set('content-type', 'text/plain;charset=UTF-8');
      else if (body instanceof Blob && body.type) this.headers.set('content-type', body.type);
    }
    this.url = init.url || '';
    this.redirected = false;
    this.type = 'basic';
    this.bodyUsed = false;
  }
  Response.prototype = {
    _use: function () {
      if (this.bodyUsed) return Promise.reject(new TypeError('Body has already been consumed.'));
      this.bodyUsed = true;
      return Promise.resolve(this._b);
    },
    text: function () { return this._use().then(decodeBytes); },
    json: function () { return this.text().then(JSON.parse); },
    arrayBuffer: function () { return this._use().then(function (b) { return b.slice().buffer; }); },
    bytes: function () { return this._use().then(function (b) { return b.slice(); }); },
    blob: function () { var t = this.headers.get('content-type') || ''; return this._use().then(function (b) { return new Blob([b], { type: t }); }); },
    formData: function () { return this.text().then(function (t) { var f = new FormData(); new URLSearchParams(t).forEach(function (v, k) { f.append(k, v); }); return f; }); },
    clone: function () {
      if (this.bodyUsed) throw new TypeError('Response body is already used');
      return new Response(this._b.slice(), { status: this.status, statusText: this.statusText, headers: new Headers(this.headers), url: this.url });
    }
  };
  Object.defineProperty(Response.prototype, 'body', { get: function () {
    var b = this._b, r = this;
    if (!win.ReadableStream) return null;
    return new win.ReadableStream({ start: function (c) { r.bodyUsed = true; if (b.length) c.enqueue(b.slice()); c.close(); } });
  }, configurable: true });
  Response.error = function () { var r = new Response(null, { status: 0 }); r.type = 'error'; return r; };
  Response.json = function (d, i) { i = i || {}; var h = new Headers(i.headers); h.set('content-type', 'application/json'); return new Response(JSON.stringify(d), { status: i.status, statusText: i.statusText, headers: h }); };
  Response.redirect = function (u, st) { var h = new Headers(); h.set('location', absURL(u)); return new Response(null, { status: st || 302, headers: h }); };
  /* a request's body: text, bytes, or form fields when files on disk are
   * among them (sent as they are read, not held in memory) */
  function bodyOut(body) {
    if (body instanceof Blob || body instanceof ArrayBuffer || ArrayBuffer.isView(body)) return bodyBytes(body);
    if (win.FormData && body instanceof win.FormData && body._l.some(function (e) { return e[1] instanceof Blob && e[1]._d; })) return body._l.map(formItem);
    return bodyText(body);
  }
  function bodyText(body) {
    if (body === undefined || body === null) return body;
    if (typeof body === 'string') return body;
    if (body instanceof Blob || body instanceof ArrayBuffer || ArrayBuffer.isView(body)) return decodeBytes(bodyBytes(body));
    if (win.FormData && body instanceof win.FormData && body._multipart) return body._multipart();
    return String(body);
  }
  /* Request: routers build one per navigation and read request.signal */
  function Request(input, init) {
    init = init || {};
    var src = input instanceof Request ? input : null;
    if (src && src.bodyUsed) throw new TypeError("Failed to construct 'Request': Cannot construct a Request with a Request object that has already been used.");
    var url = src ? src.url : (input && typeof input === 'object' && input.href !== undefined ? input.href : String(input));
    this.url = src ? url : absURL(url);
    var m = String(init.method || (src && src.method) || 'GET');
    this.method = /^(get|head|post|put|delete|options|patch)$/i.test(m) ? m.toUpperCase() : m;
    this.headers = new Headers(init.headers !== undefined ? init.headers : (src ? src.headers : undefined));
    var body = init.body !== undefined ? init.body : (src ? src._raw : undefined);
    if (body !== undefined && body !== null && (this.method === 'GET' || this.method === 'HEAD'))
      throw new TypeError("Failed to construct 'Request': Request with GET/HEAD method cannot have body.");
    Object.defineProperty(this, '_raw', { value: body, writable: true });
    this.body = body === undefined ? null : body;
    this.bodyUsed = false;
    var self = this;
    ['credentials', 'mode', 'cache', 'redirect', 'referrerPolicy', 'integrity', 'priority'].forEach(function (k) {
      self[k] = init[k] !== undefined ? String(init[k]) : (src ? src[k] : Request.DEFAULTS[k]);
    });
    this.referrer = init.referrer !== undefined ? String(init.referrer) : (src ? src.referrer : 'about:client');
    this.keepalive = init.keepalive !== undefined ? !!init.keepalive : (src ? src.keepalive : false);
    this.destination = '';
    this.signal = init.signal || (src && src.signal) || new AbortSignal();
    if (body !== undefined && body !== null && !this.headers.has('content-type') && bodyType(body)) this.headers.set('content-type', bodyType(body));
  }
  Request.DEFAULTS = { credentials: 'same-origin', mode: 'cors', cache: 'default', redirect: 'follow', referrerPolicy: '', integrity: '', priority: 'auto' };
  Request.prototype = {
    _use: function () {
      if (this.bodyUsed) return Promise.reject(new TypeError('Body has already been consumed.'));
      this.bodyUsed = true;
      return Promise.resolve(this._raw === undefined || this._raw === null ? new Uint8Array(0) : bodyBytes(this._raw));
    },
    text: function () { return this._use().then(decodeBytes); },
    json: function () { return this.text().then(JSON.parse); },
    arrayBuffer: function () { return this._use().then(function (b) { return b.slice().buffer; }); },
    bytes: function () { return this._use().then(function (b) { return b.slice(); }); },
    blob: function () { var t = this.headers.get('content-type') || ''; return this._use().then(function (b) { return new Blob([b], { type: t }); }); },
    formData: function () { return this.text().then(function (t) { var f = new FormData(); new URLSearchParams(t).forEach(function (v, k) { f.append(k, v); }); return f; }); },
    clone: function () {
      if (this.bodyUsed) throw new TypeError("Failed to execute 'clone' on 'Request': Request body is already used");
      return new Request(this);
    }
  };
  Object.defineProperty(Request.prototype, 'constructor', { value: Request, configurable: true, writable: true });
  def(win, 'Headers', Headers);
  def(win, 'Response', Response);
  def(win, 'Request', Request);
  def(win, 'fetch', function (input, init) {
    var req;
    try { req = new Request(input, init); } catch (e) { return Promise.reject(e); }
    var sig = req.signal;
    if (/^blob:/i.test(req.url)) {
      /* made by URL.createObjectURL here (Fetch: scheme fetch) */
      var bl = blobs[req.url.replace(/#.*/, '')];
      if (!bl || req.method !== 'GET') return Promise.reject(new TypeError('Failed to fetch'));
      return bl.arrayBuffer().then(function (b) {
        var r = new Response(b, { status: 200, statusText: 'OK', headers: { 'Content-Type': bl.type, 'Content-Length': String(bl.size) } });
        try { r.url = req.url; } catch (e) { /* ignore */ }
        return r;
      });
    }
    return new Promise(function (resolve, reject) {
      if (sig.aborted) { reject(sig.reason || new DOMException('signal is aborted without reason', 'AbortError')); return; }
      if (req.bodyUsed) { reject(new TypeError('Body has already been consumed.')); return; }
      if (req._raw !== undefined && req._raw !== null) req.bodyUsed = true;
      nsRequest(req.method, req.url, bodyOut(req._raw), function (status, bytes, ctype, url, raw) {
        if (sig.aborted) { reject(sig.reason || new DOMException('signal is aborted without reason', 'AbortError')); return; }
        if (status === 0) { reject(new TypeError('Failed to fetch')); return; }
        var h = parseRawHeaders(raw);
        if (!h.has('content-type') && ctype) h.set('content-type', ctype);
        var r = new Response(req.method === 'HEAD' ? null : bytes, { status: status, headers: h, url: url || req.url });
        r.redirected = !!url && url !== req.url;
        resolve(r);
      }, req.headers, req.credentials);
    });
  });
  function AbortSignal() { this.aborted = false; this.reason = undefined; this.onabort = null; this._l = []; }
  AbortSignal.prototype.addEventListener = function (t, f) { if (t === 'abort' && f) this._l.push(f); };
  AbortSignal.prototype.removeEventListener = function (t, f) { var i = this._l.indexOf(f); if (i >= 0) this._l.splice(i, 1); };
  AbortSignal.prototype.throwIfAborted = function () { if (this.aborted) throw this.reason; };
  AbortSignal.prototype._abort = function (reason) {
    if (this.aborted) return;
    this.aborted = true;
    this.reason = reason === undefined ? new DOMException('signal is aborted without reason', 'AbortError') : reason;
    var e = { type: 'abort', target: this };
    if (typeof this.onabort === 'function') try { this.onabort(e); } catch (x) { /* ignore */ }
    this._l.slice().forEach(function (f) { try { typeof f === 'function' ? f(e) : f.handleEvent(e); } catch (x) { /* ignore */ } });
  };
  AbortSignal.abort = function (r) { var s = new AbortSignal(); s._abort(r); return s; };
  AbortSignal.timeout = function (ms) { var s = new AbortSignal(); setTimeout(function () { s._abort(new Error('TimeoutError')); }, ms); return s; };
  def(win, 'AbortSignal', AbortSignal);
  def(win, 'AbortController', function () {
    var sig = new AbortSignal();
    this.signal = sig;
    this.abort = function (r) { sig._abort(r); };
  });

  function XMLHttpRequest() {
    this.readyState = 0; this.status = 0; this.statusText = '';
    this.responseText = ''; this.response = ''; this.responseType = '';
    this.responseURL = ''; this.timeout = 0; this.withCredentials = false;
    this._ls = {}; this._h = {};
    var u = this.upload = { __proto__: win.XMLHttpRequestUpload ? win.XMLHttpRequestUpload.prototype : Object.prototype, _ls: {},
      addEventListener: function (t, f) { (u._ls[t] = u._ls[t] || []).push(f); },
      removeEventListener: function (t, f) { var l = u._ls[t], i = l ? l.indexOf(f) : -1; if (i >= 0) l.splice(i, 1); },
      dispatchEvent: function (e) { u._fire(e.type, e.loaded || 0); return true; },
      _fire: function (t, n) {
        var h = u['on' + t], l = (typeof h === 'function' ? [h] : []).concat(u._ls[t] || []);
        if (!l.length) return;
        var ev = { type: t, target: u, currentTarget: u, loaded: n, total: n, lengthComputable: n > 0 };
        l.forEach(function (f) { try { typeof f === 'function' ? f.call(u, ev) : f.handleEvent(ev); } catch (e) { if (win.console) console.log('XHR upload ' + t + ': ' + e); } });
      } };
  }
  XMLHttpRequest.UNSENT = 0; XMLHttpRequest.OPENED = 1; XMLHttpRequest.HEADERS_RECEIVED = 2;
  XMLHttpRequest.LOADING = 3; XMLHttpRequest.DONE = 4;
  XMLHttpRequest.prototype = {
    /* feature tests look here ("withCredentials" in XMLHttpRequest.prototype = CORS support) */
    withCredentials: false, timeout: 0, responseType: '',
    open: function (m, u) { this._m = String(m).toUpperCase(); this._u = absURL(u); this._h = {}; this._rh = null; this._aborted = false; this.status = 0; this._set(1); },
    setRequestHeader: function (k, v) {
      if (this.readyState !== 1) throw new DOMException("Failed to execute 'setRequestHeader' on 'XMLHttpRequest': The object's state must be OPENED.", 'InvalidStateError');
      k = String(k); var lk = k.toLowerCase();
      this._h[lk] = lk in this._h ? this._h[lk] + ', ' + String(v) : String(v);
    },
    overrideMimeType: function () {},
    getResponseHeader: function (k) { return this._rh ? this._rh.get(k) : null; },
    getAllResponseHeaders: function () {
      var out = '';
      if (this._rh) this._rh.forEach(function (v, k) { if (k !== 'set-cookie') out += k + ': ' + v + '\r\n'; });
      return out;
    },
    abort: function () { this._aborted = true; },
    addEventListener: function (t, f) { (this._ls[t] = this._ls[t] || []).push(f); },
    removeEventListener: function (t, f) { var l = this._ls[t]; if (l) { var i = l.indexOf(f); if (i >= 0) l.splice(i, 1); } },
    dispatchEvent: function (e) { this._fire(e.type); return true; },
    _fire: function (t) {
      var n = this.response && this.response.byteLength !== undefined ? this.response.byteLength : String(this.responseText || '').length;
      var ev = null;
      /* progress-type events are ProgressEvents (pages check) */
      if (t !== 'readystatechange' && typeof win.ProgressEvent === 'function') {
        try {
          ev = new win.ProgressEvent(t, { loaded: n, total: n, lengthComputable: true });
          var me = this;
          ['target', 'currentTarget', 'srcElement'].forEach(function (k) { Object.defineProperty(ev, k, { value: me, configurable: true }); });
        } catch (e) { ev = null; }
      }
      if (!ev) ev = { type: t, target: this, currentTarget: this, loaded: n, total: n, lengthComputable: true };
      var h = this['on' + t];
      try { if (typeof h === 'function') h.call(this, ev); } catch (e) { if (win.console) console.log('XHR ' + t + ' handler: ' + e); }
      (this._ls[t] || []).slice().forEach(function (f) { try { f.call(this, ev); } catch (e) { if (win.console) console.log('XHR ' + t + ' listener: ' + e); } }, this);
    },
    _set: function (s) { this.readyState = s; this._fire('readystatechange'); },
    send: function (body) {
      var x = this;
      x._fire('loadstart');
      var hs = new Headers(x._h);
      if (!hs.has('content-type') && bodyType(body)) hs.set('content-type', bodyType(body));
      var out = bodyOut(body), sent = !out ? 0 : typeof out === 'string' ? out.length : Array.isArray(out) ?
        body._l.reduce(function (n, e) { return n + (e[1].size || e[1].length || 0); }, 0) : out.length;
      if (sent) x.upload._fire('loadstart', 0);
      nsRequest(x._m || 'GET', x._u, out, function (status, bytes, ctype, url, raw) {
        /* (told once it has all gone: there is no progress in between) */
        if (sent && status) ['progress', 'load', 'loadend'].forEach(function (t) { x.upload._fire(t, sent); });
        if (x._aborted) { x._fire('abort'); x._fire('loadend'); return; }
        x.status = status; x.statusText = STATUS_TEXT[status] || '';
        x._rh = parseRawHeaders(raw);
        if (!x._rh.has('content-type') && ctype) x._rh.set('content-type', ctype);
        x._ct = ctype; x.responseURL = url || x._u;
        var rt = x.responseType, text = rt === '' || rt === 'text' || rt === 'json' || rt === 'document' ? decodeBytes(bytes) : '';
        x.responseText = text;
        if (rt === 'json') { try { x.response = JSON.parse(text); } catch (e) { x.response = null; } }
        else if (rt === 'arraybuffer') x.response = bytes instanceof ArrayBuffer ? bytes : bodyBytes(bytes).slice().buffer;
        else if (rt === 'blob') x.response = new Blob([bytes], { type: ctype || '' });
        else if (rt === 'document') {
          x.response = null;
          try { if (win.DOMParser) x.response = new win.DOMParser().parseFromString(text, /xml/.test(ctype || '') && !/html/.test(ctype || '') ? 'application/xml' : 'text/html'); } catch (e) {}
        }
        else x.response = text;
        x._set(2); x._set(3); x._set(4);
        x._fire(status === 0 ? 'error' : 'load');
        x._fire('loadend');
      }, hs, x.withCredentials ? 'include' : 'same-origin');
    }
  };
  def(win, 'XMLHttpRequest', XMLHttpRequest);
  /* XMLHttpRequest and its upload inherit XMLHttpRequestEventTarget,
   * which inherits EventTarget (scripts patch and test each of them) */
  (function () {
    var X = win.XMLHttpRequest, own = Object.prototype.hasOwnProperty;
    if (!X || win.XMLHttpRequestEventTarget) return;
    function XMLHttpRequestEventTarget() { throw new TypeError('Illegal constructor'); }
    function XMLHttpRequestUpload() { throw new TypeError('Illegal constructor'); }
    XMLHttpRequestEventTarget.prototype = Object.create(win.EventTarget.prototype);
    Object.defineProperty(XMLHttpRequestEventTarget.prototype, 'constructor', { value: XMLHttpRequestEventTarget, configurable: true, writable: true });
    ['loadstart', 'progress', 'abort', 'error', 'load', 'timeout', 'loadend'].forEach(function (t) {
      XMLHttpRequestEventTarget.prototype['on' + t] = null;
    });
    XMLHttpRequestUpload.prototype = Object.create(XMLHttpRequestEventTarget.prototype);
    Object.defineProperty(XMLHttpRequestUpload.prototype, 'constructor', { value: XMLHttpRequestUpload, configurable: true, writable: true });
    Object.setPrototypeOf(X.prototype, XMLHttpRequestEventTarget.prototype);
    if (!own.call(X.prototype, 'constructor')) Object.defineProperty(X.prototype, 'constructor', { value: X, configurable: true, writable: true });
    if (!('onreadystatechange' in X.prototype)) X.prototype.onreadystatechange = null;
    Object.setPrototypeOf(X, XMLHttpRequestEventTarget);
    Object.setPrototypeOf(XMLHttpRequestUpload, XMLHttpRequestEventTarget);
    def(win, 'XMLHttpRequestEventTarget', XMLHttpRequestEventTarget);
    def(win, 'XMLHttpRequestUpload', XMLHttpRequestUpload);
  })();

  /* ---------------- misc ---------------- */
  if (win.navigator) {
    /* attributes are getters on Navigator.prototype (Web IDL), never
     * own properties of navigator; webdriver is false outside automation */
    (function () {
      var nav = win.navigator, NP = win.Navigator && win.Navigator.prototype;
      if (!NP || Object.getPrototypeOf(nav) !== NP) NP = Object.getPrototypeOf(nav);
      var langs = Object.freeze(['en-US', 'en']);
      var vals = { onLine: true, language: 'en-US', languages: langs, cookieEnabled: true,
        maxTouchPoints: 5, hardwareConcurrency: 2, webdriver: false };
      Object.keys(vals).forEach(function (k) {
        var v = vals[k];
        var g = Object.getOwnPropertyDescriptor({ get [k]() { return v; } }, k).get;
        try { delete nav[k]; } catch (e) { /* ignore */ }
        try { Object.defineProperty(NP, k, { get: g, configurable: true, enumerable: true }); } catch (e) { /* ignore */ }
      });
      if (typeof NP.sendBeacon !== 'function')
        Object.defineProperty(NP, 'sendBeacon', { value: { sendBeacon: function (url, data) { return true; } }.sendBeacon,
          writable: true, configurable: true, enumerable: true });
      try { delete nav.sendBeacon; } catch (e) { /* ignore */ }
    })();
  }
  /* the event of a tap at x, y of the page (dukky_push_event): pointer
   * events and click are PointerEvents, the others MouseEvents */
  Object.defineProperty(win, '__nsTapInit', { value: function (e, x, y) {
    var t = e.type, p = /^pointer|^click$/.test(t), C = (p && win.PointerEvent) || win.MouseEvent, down = /down$/.test(t);
    if (!C || !/^(pointer|mouse|click$)/.test(t)) return;
    var cx = x - Math.round(win.scrollX || 0), cy = y - Math.round(win.scrollY || 0);
    var v = { clientX: cx, clientY: cy, screenX: cx, screenY: cy, button: 0, buttons: down ? 1 : 0, detail: /^pointer/.test(t) ? 0 : 1, view: win,
      ctrlKey: false, shiftKey: false, altKey: false, metaKey: false, relatedTarget: null, isTrusted: true };
    if (p) { v.pointerId = 1; v.pointerType = 'touch'; v.isPrimary = true; v.width = v.height = 1; v.pressure = down ? 0.5 : 0; }
    Object.setPrototypeOf(e, C.prototype);
    for (var k in v) try { Object.defineProperty(e, k, { value: v[k], configurable: true, enumerable: true }); } catch (ex) { /* ignore */ }
  } });
  /* a finger moving over the page: phase 0 it starts (from fx, fy; now at
   * x, y), 1 it moves, 2 it lifts, 3 it became a scroll after all.
   * Phase 0 answers 1 when the page takes the drag, 2 when it listens but
   * leaves the scrolling to the browser. */
  (function () {
    var T = null, captured = false;
    function TouchEvent() { throw new TypeError('Illegal constructor'); }
    TouchEvent.prototype = Object.create((win.UIEvent || win.Event).prototype);
    Object.defineProperty(TouchEvent.prototype, 'constructor', { value: TouchEvent, configurable: true, writable: true });
    function list(a) { a = a.slice(); Object.defineProperty(a, 'item', { value: function (i) { return this[i] || null; } }); return a; }
    function put(e, v) { for (var k in v) try { Object.defineProperty(e, k, { value: v[k], configurable: true, enumerable: true }); } catch (x) { /* ignore */ } }
    var KEYS = { ctrlKey: false, shiftKey: false, altKey: false, metaKey: false };
    function touch(type, x, y) {
      var cx = x - Math.round(win.scrollX || 0), cy = y - Math.round(win.scrollY || 0), end = type === 'touchend' || type === 'touchcancel';
      var t = { identifier: 0, target: T.el, clientX: cx, clientY: cy, pageX: x, pageY: y, screenX: cx, screenY: cy, radiusX: 1, radiusY: 1, rotationAngle: 0, force: end ? 0 : 1 };
      var e = new win.Event(type, { bubbles: true, cancelable: type !== 'touchcancel', composed: true }), on = end ? [] : [t];
      Object.setPrototypeOf(e, TouchEvent.prototype);
      put(e, KEYS);
      put(e, { touches: list(on), targetTouches: list(on), changedTouches: list([t]), view: win, detail: 0, isTrusted: true });
      T.el.dispatchEvent(e);
      return e.defaultPrevented;
    }
    function pointer(type, x, y) {
      if (!win.PointerEvent) return false;
      var cx = x - Math.round(win.scrollX || 0), cy = y - Math.round(win.scrollY || 0), up = type === 'pointerup' || type === 'pointercancel';
      var e = new win.PointerEvent(type, { bubbles: true, cancelable: type !== 'pointercancel', composed: true, view: win, clientX: cx, clientY: cy, screenX: cx, screenY: cy,
        button: type === 'pointermove' ? -1 : 0, buttons: up ? 0 : 1, pointerId: 1, pointerType: 'touch', isPrimary: true, width: 1, height: 1, pressure: up ? 0 : 0.5 });
      put(e, { isTrusted: true });
      T.el.dispatchEvent(e);
      return e.defaultPrevented;
    }
    /* touch-action is not in the engine's CSS: an inline one counts, else
     * a script that captures the pointer or cancels its events, which are
     * the ones that need it */
    function noScroll(el) {
      for (var n = el; n && n.nodeType === 1; n = n.parentNode) if (/touch-action\s*:\s*none/i.test(n.getAttribute('style') || '')) return true;
      return false;
    }
    Object.defineProperty(win, '__nsTouch', { value: function (node, phase, x, y, fx, fy) {
      if (phase === 0) {
        if (node && node.nodeType === 3) node = node.parentNode;
        if (!node) return 0;
        T = { el: node }; captured = false;
        var mv = x !== fx || y !== fy, take = noScroll(node);
        take = pointer('pointerdown', fx, fy) || take;
        take = touch('touchstart', fx, fy) || take;
        if (mv) {
          take = pointer('pointermove', x, y) || take;
          take = touch('touchmove', x, y) || take;
        }
        return take || captured ? 1 : 2;
      }
      if (!T) return 0;
      if (phase === 1) { pointer('pointermove', x, y); touch('touchmove', x, y); return 1; }
      if (phase === 2) { pointer('pointerup', x, y); touch('touchend', x, y); } else { pointer('pointercancel', x, y); touch('touchcancel', x, y); }
      T = null; captured = false;
      return 0;
    } });
    var P = win.Element && win.Element.prototype;
    if (P && !P.setPointerCapture) {
      force(P, 'setPointerCapture', function setPointerCapture() { captured = this; });
      force(P, 'releasePointerCapture', function releasePointerCapture() { captured = false; });
      force(P, 'hasPointerCapture', function hasPointerCapture() { return captured === this; });
    }
  })();
  /* the user tapped a label: its control is focused and clicked */
  Object.defineProperty(win, '__nsLabelClick', { configurable: true, value: function (c) {
    if (c.disabled || typeof c.click !== 'function') return;
    if (/^(input|select|textarea)$/i.test(c.nodeName) && typeof c.focus === 'function' && !/^(checkbox|radio|file|hidden)$/.test(c.type)) c.focus();
    c.click();
  } });
  /* element.click(): a trusted-looking click with the element's
   * activation behaviour (links, checkboxes, submit/reset, label, summary) */
  (function () {
    var HEP = win.HTMLElement && win.HTMLElement.prototype;
    if (!HEP) return;
    var dispatch = HEP.dispatchEvent;
    function tag(el) { return String(el.localName || el.nodeName || '').toLowerCase(); }
    force(HEP, 'click', function () {
      var el = this, t = tag(el), type = String(el.type || '').toLowerCase();
      if (el.__nsClicking) return;
      if (/^(button|input|select|textarea|optgroup|option|fieldset)$/.test(t) && el.disabled) return;
      var e;
      try { e = new win.MouseEvent('click', { bubbles: true, cancelable: true, composed: true, detail: 1, view: win }); }
      catch (x) { e = doc.createEvent('Event'); e.initEvent('click', true, true); }
      activate(el, e);
    });
    /* a page's own click event does what a click does (DOM 2.9) */
    force(HEP, 'dispatchEvent', function (e) {
      if (e && e.type === 'click' && !this.__nsClicking && win.MouseEvent && e instanceof win.MouseEvent) return activate(this, e);
      return dispatch.call(this, e);
    });
    /* fire a click at el, then what it is there for; false if cancelled */
    function activate(el, e) {
      var t = tag(el), type = String(el.type || '').toLowerCase();
      if (el.disabled && /^(button|input|select|textarea)$/.test(t)) return dispatch.call(el, e);
      var chk = t === 'input' && (type === 'checkbox' || type === 'radio'), was = chk ? el.checked : null, prevRadio = null;
      if (chk) {
        if (type === 'radio') {
          if (el.name && el.form) { var g = el.form.elements; for (var i = 0; i < g.length; i++) if (g[i] !== el && g[i].type === 'radio' && g[i].name === el.name && g[i].checked) prevRadio = g[i]; }
          el.checked = true;
        } else el.checked = !was;
      }
      el.__nsClicking = true;
      var ok;
      try { ok = dispatch.call(el, e); } finally { el.__nsClicking = false; }
      if (!ok || e.defaultPrevented) {
        if (chk) { el.checked = was; if (prevRadio) prevRadio.checked = true; }
        return ok;
      }
      follow(el, e, chk, was);
      return ok;
    }
    function follow(el, e, chk, was) {
      if (chk) {
        if (was !== el.checked) {
          try { el.dispatchEvent(new win.Event('input', { bubbles: true })); el.dispatchEvent(new win.Event('change', { bubbles: true })); } catch (x) { /* ignore */ }
        }
        return;
      }
      /* activation behaviour of the nearest activatable ancestor */
      for (var n = el; n && n.nodeType !== 9; n = flatUp(n)) {
        if (n.nodeType !== 1) continue;
        var nt = tag(n), ty = String(n.type || '').toLowerCase();
        if ((nt === 'a' || nt === 'area') && n.getAttribute('href') !== null) {
          /* (n.href may lack an empty fragment: a "#" link stays on the page) */
          var href = n.getAttribute('href');
          try { href = new URL(href, doc.baseURI || String(win.location.href)).href; } catch (x) { href = n.href || href; }
          if (saveLink(n, href)) return;
          if (/^javascript:/i.test(href)) { try { (0, eval)(decodeURIComponent(href.slice(11))); } catch (x) { if (win.console) console.error(x); } }
          else if (n.getAttribute('target') === '_blank' && typeof win.open === 'function') win.open(href);
          else win.location.assign(href);
          return;
        }
        if (nt === 'button' || (nt === 'input' && /^(submit|image|reset)$/.test(ty))) {
          var f = n.form;
          if (f) {
            if (ty === 'reset') f.reset();
            else if (nt !== 'button' || ty === '' || ty === 'submit') { if (typeof f.requestSubmit === 'function') f.requestSubmit(n); else f.submit(); }
          }
          return;
        }
        if (nt === 'input' && ty === 'file') { if (!n.disabled && win.__nspickfiles) win.__nspickfiles(n); return; }
        if (nt === 'label') {
          var lf = n.getAttribute('for'), c = lf !== null ? doc.getElementById(lf) : n.querySelector('input,select,textarea,button');
          if (c && c !== el && !c.contains(el)) c.click();
          return;
        }
        if (nt === 'summary' && n.parentNode && tag(n.parentNode) === 'details') {
          var d = n.parentNode;
          if (d.hasAttribute('open')) d.removeAttribute('open'); else d.setAttribute('open', '');
          try { d.dispatchEvent(new win.Event('toggle')); } catch (x) { /* ignore */ }
          return;
        }
      }
    }
    /* showPicker(): of the kinds with one of their own only files have one
     * here; the others get the focus, and the keyboard or list with it */
    var INP = win.HTMLInputElement && win.HTMLInputElement.prototype;
    if (INP) force(INP, 'showPicker', function () {
      if (this.disabled || this.readOnly) throw win.__nsDOMErr('InvalidStateError');
      if (win.__nstapped && !win.__nstapped()) throw win.__nsDOMErr('NotAllowedError');
      if (String(this.type).toLowerCase() === 'file') { if (win.__nspickfiles) win.__nspickfiles(this); }
      else this.focus();
    });
  })();

  /* Custom elements: constructible HTMLElement (and HTML*Element), with
   * upgrades and lifecycle callbacks driven by libdom's mutation events.
   */
  (function () {
    var HE = win.HTMLElement;
    if (typeof HE !== 'function' || !HE.prototype || !doc) return;
    var reg = {}, byCtor = new Map(), waiting = {}, done = new WeakSet(), stack = [], count = 0;
    var nativeCE = doc.createElement;
    var VALID = /^[a-z][.0-9_a-z·À-￿-]*-[.0-9_a-z·À-￿-]*$/;
    var RESERVED = /^(annotation-xml|color-profile|font-face|font-face-src|font-face-uri|font-face-format|font-face-name|missing-glyph)$/;
    function report(e) { if (win.console) console.error('custom element: ' + (e && e.name ? e.name + ': ' + e.message : e) + (e && e.stack ? '\n' + e.stack : '')); }
    function call(el, name, args) {
      var f = el[name];
      if (typeof f === 'function') try { f.apply(el, args || []); } catch (e) { report(e); }
    }
    function defOf(el) {
      if (!el || el.nodeType !== 1) return null;
      var d = reg[String(el.localName || el.nodeName).toLowerCase()];
      if (d && !d.ext) return d;
      var is = el.getAttribute && el.getAttribute('is');
      d = is && reg[is];
      return d && d.ext === String(el.localName || el.nodeName).toLowerCase() ? d : null;
    }
    /* run the constructor on an existing element */
    function upgrade(el) {
      if (done.has(el)) return;
      var d = defOf(el);
      if (!d) return;
      done.add(el);
      stack.push(el);
      try { new d.ctor(); } catch (e) { report(e); stack.pop(); return; }
      stack.pop();
      if (d.observed.length && d.ctor.prototype.attributeChangedCallback)
        for (var i = 0; i < d.observed.length; i++) {
          var a = d.observed[i];
          if (el.hasAttribute(a)) call(el, 'attributeChangedCallback', [a, null, el.getAttribute(a)]);
        }
      if (el.isConnected) call(el, 'connectedCallback');
    }
    function each(root, fn, name) {
      if (!count || !root || (root.nodeType !== 1 && root.nodeType !== 9 && root.nodeType !== 11)) return;
      /* one native walk, through shadow trees; not into templates */
      var l = NSFLAT(9, root, name || '');
      for (var i = 0; i < l.length; i++) if (name || defOf(l[i])) fn(l[i]);
    }
    /* an element made by `new` or createElement: the constructor builds it */
    function makeCtor(Base, tagFor) {
      function C() {
        var nt = new.target;
        if (!nt) throw new TypeError("Failed to construct '" + (Base.name || 'HTMLElement') + "': Please use the 'new' operator");
        var el = stack.length ? stack[stack.length - 1] : null;
        if (!el) {
          var d = byCtor.get(nt);
          if (!d) throw new TypeError('Illegal constructor');
          el = nativeCE.call(doc, d.ext || d.name);
          if (d.ext) el.setAttribute('is', d.name);
          done.add(el);
        }
        if (Object.getPrototypeOf(el) !== nt.prototype) Object.setPrototypeOf(el, nt.prototype);
        return el;
      }
      C.prototype = Base.prototype;
      try { Object.defineProperty(Base.prototype, 'constructor', { configurable: true, writable: true, value: C }); } catch (e) { /* keep */ }
      try { Object.defineProperty(C, 'name', { value: Base.name || 'HTMLElement' }); } catch (e) { /* keep */ }
      return C;
    }
    var seen = {};
    for (var o = win; o && o !== Object.prototype; o = Object.getPrototypeOf(o))
      Object.getOwnPropertyNames(o).forEach(function (k) { if (/^HTML\w*Element$/.test(k)) seen[k] = 1; });
    seen.HTMLElement = 1;
    Object.keys(seen).forEach(function (k) {
      var B = win[k];
      if (typeof B !== 'function' || !B.prototype) return;
      try { force(win, k, makeCtor(B)); } catch (e) { report(e); }
    });
    var ok = false;
    function listen() {
      if (ok) return;
      ok = true;
      var added = function (t) {
        each(t, function (el) { if (done.has(el)) { if (el.isConnected) call(el, 'connectedCallback'); } else upgrade(el); });
      };
      /* (native code picks out the nodes that matter: most do not) */
      if (typeof win.__nswatchcustom === 'function' && win.__nswatchcustom()) def(win, '__nsCustomIn', added);
      else doc.addEventListener('DOMNodeInserted', function (e) { added(e.target); }, true);
      doc.addEventListener('DOMNodeRemoved', function (e) {
        each(e.target, function (el) { if (done.has(el)) call(el, 'disconnectedCallback'); });
      }, true);
      doc.addEventListener('DOMAttrModified', function (e) {
        var el = e.target, d = done.has(el) && defOf(el), a = e.attrName;
        if (!d || !a || d.observed.indexOf(a) < 0) return;
        var ch = e.attrChange;
        call(el, 'attributeChangedCallback', [a, ch === 2 ? null : e.prevValue, ch === 3 ? null : e.newValue]);
      }, true);
    }
    var CER = {
      define: function (name, ctor, opts) {
        name = String(name);
        if (typeof ctor !== 'function') throw new TypeError("Failed to execute 'define' on 'CustomElementRegistry': The provided value is not of type 'Function'.");
        if (!VALID.test(name) || RESERVED.test(name)) throw new DOMException("Failed to execute 'define' on 'CustomElementRegistry': \"" + name + '" is not a valid custom element name', 'SyntaxError');
        if (reg[name]) throw new DOMException("Failed to execute 'define' on 'CustomElementRegistry': the name \"" + name + '" has already been used with this registry', 'NotSupportedError');
        if (byCtor.has(ctor)) throw new DOMException("Failed to execute 'define' on 'CustomElementRegistry': this constructor has already been used with this registry", 'NotSupportedError');
        var obs = [];
        try { obs = ctor.observedAttributes ? Array.prototype.slice.call(ctor.observedAttributes).map(String) : []; } catch (e) { report(e); }
        var d = { name: name, ctor: ctor, observed: obs, ext: opts && opts.extends ? String(opts.extends).toLowerCase() : null };
        reg[name] = d;
        byCtor.set(ctor, d);
        count++;
        listen();
        /* only elements of this name can upgrade now */
        each(doc, upgrade, d.ext ? '' : name);
        if (waiting[name]) { waiting[name].res(ctor); delete waiting[name]; }
      },
      get: function (name) { var d = reg[String(name)]; return d ? d.ctor : undefined; },
      getName: function (ctor) { var d = byCtor.get(ctor); return d ? d.name : null; },
      whenDefined: function (name) {
        name = String(name);
        if (!VALID.test(name)) return Promise.reject(new DOMException('"' + name + '" is not a valid custom element name', 'SyntaxError'));
        if (reg[name]) return Promise.resolve(reg[name].ctor);
        if (!waiting[name]) { var w = waiting[name] = {}; w.p = new Promise(function (r) { w.res = r; }); }
        return waiting[name].p;
      },
      upgrade: function (root) { each(root, upgrade); }
    };
    function CustomElementRegistry() { throw new TypeError('Illegal constructor'); }
    CustomElementRegistry.prototype = CER;
    force(win, 'CustomElementRegistry', CustomElementRegistry);
    force(win, 'customElements', CER);
    /* createElement('x-y') constructs a defined element */
    var DPx = Object.getPrototypeOf(doc);
    while (DPx && !Object.prototype.hasOwnProperty.call(DPx, 'createElement')) DPx = Object.getPrototypeOf(DPx);
    if (DPx) {
      var ce = DPx.createElement;
      force(DPx, 'createElement', function (name, opts) {
        var n = String(name).toLowerCase(), d = reg[n];
        if (d && !d.ext && this === doc) { try { return new d.ctor(); } catch (e) { report(e); } }
        var el = ce.call(this, name);
        var is = opts && typeof opts === 'object' && opts.is;
        if (is && reg[is] && reg[is].ext === n) { el.setAttribute('is', is); upgrade(el); }
        return el;
      });
    }
  })();
  /* Selection: NetSurf has no script-visible selection; one empty object */
  (function () {
    function Selection() { throw new TypeError('Illegal constructor'); }
    var sel = Object.create(Selection.prototype), noop = function () {};
    ['anchorNode', 'focusNode'].forEach(function (k) { sel[k] = null; });
    sel.anchorOffset = sel.focusOffset = sel.rangeCount = 0;
    sel.isCollapsed = true; sel.type = 'None'; sel.direction = 'none';
    ['addRange', 'removeAllRanges', 'removeRange', 'empty', 'collapse', 'setPosition', 'collapseToStart', 'collapseToEnd',
     'extend', 'selectAllChildren', 'setBaseAndExtent', 'modify', 'deleteFromDocument'].forEach(function (k) { sel[k] = noop; });
    sel.containsNode = function () { return false; };
    sel.getRangeAt = function () { throw new DOMException("Failed to execute 'getRangeAt' on 'Selection': 0 is not a valid index.", 'IndexSizeError'); };
    sel.getComposedRanges = function () { return []; };
    sel.toString = function () { return ''; };
    def(win, 'Selection', Selection);
    force(win, 'getSelection', function () { return sel; });
    if (doc) { var DPs = Object.getPrototypeOf(doc); if (!('getSelection' in doc)) Object.defineProperty(DPs, 'getSelection', { configurable: true, writable: true, value: function () { return sel; } }); }
  })();
  /* CSS.supports: declarations through an inline style, selector() by
   * querySelector, with not / and / or */
  (function () {
    var C = win.CSS;
    if (!C) { C = {}; def(win, 'CSS', C); }
    if (typeof C.supports === 'function' || !doc) return;
    function decl(p, v) {
      p = String(p).trim(); v = String(v).trim();
      if (!p || !v) return false;
      if (p.slice(0, 2) === '--') return true;
      if (/!\s*important\s*$/i.test(v) || /[;{}]/.test(v + p)) return false;
      if (typeof win.__nscss_supports === 'function') return !!win.__nscss_supports(p + ':' + v);
      return true;
    }
    function cond(s) {
      s = s.trim();
      var m = /^not\s+([\s\S]*)$/i.exec(s);
      if (m) return !cond(m[1]);
      /* split at top-level and/or */
      var parts = [], ops = [], depth = 0, start = 0;
      for (var i = 0; i < s.length; i++) {
        var c = s.charAt(i);
        if (c === '(') depth++;
        else if (c === ')') depth--;
        else if (depth === 0 && /\s/.test(c)) {
          var w = /^\s+(and|or)\s+/i.exec(s.slice(i));
          if (w) { parts.push(s.slice(start, i)); ops.push(w[1].toLowerCase()); i += w[0].length - 1; start = i + 1; }
        }
      }
      parts.push(s.slice(start));
      if (parts.length > 1) {
        var r = one(parts[0]);
        for (var k = 1; k < parts.length; k++) r = ops[k - 1] === 'and' ? r && one(parts[k]) : r || one(parts[k]);
        return r;
      }
      return one(s);
    }
    function one(s) {
      s = s.trim();
      var m = /^selector\(([\s\S]*)\)$/i.exec(s);
      if (m) {
        if (typeof win.__nscss_supports === 'function') return !!win.__nscss_supports(m[1], true);
        try { doc.querySelector(m[1]); return true; } catch (e) { return false; }
      }
      if (s.charAt(0) === '(' && s.charAt(s.length - 1) === ')') {
        var inner = s.slice(1, -1), i = inner.indexOf(':');
        if (/^\s*(not\s|\(|selector\()/i.test(inner) || i < 0) return cond(inner);
        return decl(inner.slice(0, i), inner.slice(i + 1));
      }
      return false;
    }
    def(C, 'supports', function (a, b) {
      if (arguments.length >= 2) return decl(a, b);
      var s = String(a), i = s.indexOf(':');
      if (!/^\s*(\(|not\s|selector\()/i.test(s) && i > 0) return decl(s.slice(0, i), s.slice(i + 1));
      return cond(s);
    });
  })();
  /* CSS.escape (CSSOM): selectors built from ids and class names */
  (function () {
    var C = win.CSS;
    if (!C) { C = {}; def(win, 'CSS', C); }
    if (typeof C.escape === 'function') return;
    function esc(v) {
      if (arguments.length === 0) throw new TypeError("Failed to execute 'escape' on 'CSS': 1 argument required, but only 0 present.");
      var s = String(v), n = s.length, out = '', first = s.charCodeAt(0);
      for (var i = 0; i < n; i++) {
        var c = s.charCodeAt(i);
        if (c === 0) { out += '\uFFFD'; continue; }
        if ((c >= 1 && c <= 31) || c === 127 || (i === 0 && c >= 48 && c <= 57) || (i === 1 && c >= 48 && c <= 57 && first === 45)) { out += '\\' + c.toString(16) + ' '; continue; }
        if (i === 0 && n === 1 && c === 45) { out += '\\' + s.charAt(i); continue; }
        if (c >= 128 || c === 45 || c === 95 || (c >= 48 && c <= 57) || (c >= 65 && c <= 90) || (c >= 97 && c <= 122)) { out += s.charAt(i); continue; }
        out += '\\' + s.charAt(i);
      }
      return out;
    }
    try { Object.defineProperty(C, 'escape', { configurable: true, writable: true, value: esc }); } catch (e) { /* ignore */ }
  })();
  /* <a>/<area> URL parts (HTMLHyperlinkElementUtils), from href */
  (function () {
    var U = win.URL;
    if (typeof U !== 'function' || !doc) return;
    ['a', 'area'].forEach(function (t) {
      var el = doc.createElement(t), P = protoWith(el, 'href');
      if (!P || typeof el.hash === 'string') return;
      function url(e) { var h = e.getAttribute('href'); if (h === null) return null; try { return new U(h, doc.baseURI || win.location.href); } catch (x) { return null; } }
      ['protocol', 'username', 'password', 'host', 'hostname', 'port', 'pathname', 'search', 'hash'].forEach(function (k) {
        Object.defineProperty(P, k, { configurable: true, enumerable: true,
          get: function () { var u = url(this); return u ? u[k] : (k === 'protocol' ? ':' : ''); },
          set: function (v) { var u = url(this); if (!u) return; u[k] = v; setA(this, 'href', u.href); } });
      });
      Object.defineProperty(P, 'origin', { configurable: true, enumerable: true, get: function () { var u = url(this); return u ? u.origin : ''; } });
    });
  })();
  /* structuredClone: typed arrays, Map/Set, Date, cycles... (worker and
   * channel messages go through it) */
  force(win, 'structuredClone', function (v) {
    if (!arguments.length) throw new TypeError("Failed to execute 'structuredClone': 1 argument required, but only 0 present.");
    var seen = new Map();
    function fail(x) { return new (win.DOMException || Error)(String(x) + ' could not be cloned.', 'DataCloneError'); }
    function c(x) {
      var t = typeof x, o, k, i;
      if (t === 'symbol' || t === 'function') throw fail(t === 'function' ? 'function' : 'Symbol');
      if (x === null || t !== 'object') return x;
      if (seen.has(x)) return seen.get(x);
      var tag = Object.prototype.toString.call(x).slice(8, -1);
      if (tag === 'WebAssembly.Module') return x;   /* it never changes: shared */
      if (/^WebAssembly\./.test(tag)) throw fail(tag);
      if (x instanceof ArrayBuffer) o = x.slice(0);
      else if (ArrayBuffer.isView(x)) {
        var buf = c(x.buffer);
        o = x instanceof DataView ? new DataView(buf, x.byteOffset, x.byteLength) : new x.constructor(buf, x.byteOffset, x.length);
      } else if (x instanceof Date) o = new Date(x.getTime());
      else if (x instanceof RegExp) o = new RegExp(x.source, x.flags);
      else if (tag === 'Boolean' || tag === 'Number' || tag === 'String' || tag === 'BigInt') o = Object(x.valueOf());
      else if (x instanceof Map) { o = new Map(); seen.set(x, o); x.forEach(function (val, key) { o.set(c(key), c(val)); }); return o; }
      else if (x instanceof Set) { o = new Set(); seen.set(x, o); x.forEach(function (val) { o.add(c(val)); }); return o; }
      else if (x instanceof Error) {
        var E = win[x.name] && /Error$/.test(x.name) ? win[x.name] : Error;
        o = new E(x.message); seen.set(x, o);
        if (x.stack !== undefined) try { o.stack = String(x.stack); } catch (e) { /* ignore */ }
        if ('cause' in x) o.cause = c(x.cause);
        return o;
      }
      else if (tag === 'Blob' || tag === 'File' || tag === 'FileList' || tag === 'ImageBitmap') o = x;
      else if (win.ImageData && x instanceof win.ImageData) o = new win.ImageData(new Uint8ClampedArray(x.data), x.width, x.height);
      else if (typeof x.nodeType === 'number' || x === win || tag === 'WeakMap' || tag === 'WeakSet' || tag === 'Promise') throw fail(tag);
      else if (Array.isArray(x)) {
        o = new Array(x.length); seen.set(x, o);
        for (k in x) if (Object.prototype.hasOwnProperty.call(x, k)) o[k] = c(x[k]);
        return o;
      } else {
        o = {}; seen.set(x, o);
        var ks = Object.keys(x);
        for (i = 0; i < ks.length; i++) o[ks[i]] = c(x[ks[i]]);
        return o;
      }
      seen.set(x, o);
      return o;
    }
    return c(v);
  });
  /* ---------------- Intl (QuickJS has none) ----------------
   * English names and rules; numbers and dates follow the locale's
   * order and clock where it matters (day-first, 24 h). */
  if (typeof win.Intl === 'undefined') (function () {
    function locOf(l) {
      if (Array.isArray(l)) l = l[0];
      l = l ? String(l) : (win.navigator && navigator.language) || 'en-US';
      return l.replace(/_/g, '-');
    }
    function canon(l) {
      if (l === undefined) return [];
      return (Array.isArray(l) ? l : [l]).map(function (x) {
        var p = String(x).replace(/_/g, '-').split('-');
        if (!/^[a-z]{2,8}$/i.test(p[0])) throw new RangeError('Incorrect locale information provided');
        return p.map(function (s, i) { return i === 0 ? s.toLowerCase() : s.length === 2 ? s.toUpperCase() : s.length === 4 ? s[0].toUpperCase() + s.slice(1).toLowerCase() : s.toLowerCase(); }).join('-');
      });
    }
    var Intl = {};
    Intl.getCanonicalLocales = function (l) { return canon(l); };
    Intl.supportedValuesOf = function (k) {
      return { calendar: ['gregory'], collation: ['default'], currency: ['EUR', 'GBP', 'JPY', 'USD'], numberingSystem: ['latn'], timeZone: ['UTC'], unit: ['byte', 'day', 'hour', 'kilobyte', 'megabyte', 'minute', 'percent', 'second'] }[k] || [];
    };
    function supported(l) { return canon(l === undefined ? [] : l); }
    /* ---- numbers ---- */
    var CUR = { USD: '$', EUR: '€', GBP: '£', JPY: '¥', CNY: 'CN¥', INR: '₹', KRW: '₩', CAD: 'CA$', AUD: 'A$', BRL: 'R$', MXN: 'MX$' };
    var UNITS = { byte: 'byte', kilobyte: 'kB', megabyte: 'MB', gigabyte: 'GB', terabyte: 'TB', bit: 'bit', kilobit: 'kb', megabit: 'Mb', percent: '%', second: 'sec', minute: 'min', hour: 'hr', day: 'day', week: 'wk', month: 'mth', year: 'yr', millisecond: 'ms', meter: 'm', kilometer: 'km', centimeter: 'cm', millimeter: 'mm', mile: 'mi', foot: 'ft', inch: 'in', kilogram: 'kg', gram: 'g', pound: 'lb', celsius: '°C', fahrenheit: '°F', liter: 'L', 'kilometer-per-hour': 'km/h', 'mile-per-hour': 'mph' };
    function seps(loc) {
      var l = loc.toLowerCase();
      if (/^(de|es|it|nl|pt|da|id|tr|el)(-|$)/.test(l) && !/^es-(mx|us)/.test(l)) return ['.', ','];
      if (/^(fr|ru|pl|cs|sv|fi|nb|no|uk|hu|sk|bg)(-|$)/.test(l)) return [' ', ','];
      if (/^de-ch/.test(l)) return ['’', '.'];
      return [',', '.'];
    }
    function NumberFormat(locales, o) {
      if (!(this instanceof NumberFormat)) return new NumberFormat(locales, o);
      o = o || {};
      var loc = locOf(locales), st = o.style || 'decimal', cur = o.currency ? String(o.currency).toUpperCase() : undefined;
      if (st === 'currency' && !cur) throw new TypeError('Currency code is required with currency style.');
      var cd = st === 'currency' ? (cur === 'JPY' || cur === 'KRW' ? 0 : 2) : 0;
      var minF = o.minimumFractionDigits !== undefined ? +o.minimumFractionDigits : (st === 'currency' ? cd : 0);
      var maxF = o.maximumFractionDigits !== undefined ? +o.maximumFractionDigits : Math.max(minF, st === 'currency' ? cd : st === 'percent' ? 0 : 3);
      if (o.maximumFractionDigits !== undefined && o.minimumFractionDigits === undefined && minF > maxF) minF = maxF;
      if (minF > maxF) throw new RangeError('maximumFractionDigits value is out of range.');
      this._o = { locale: loc, numberingSystem: 'latn', style: st, currency: cur, currencyDisplay: o.currencyDisplay || 'symbol', unit: o.unit, unitDisplay: o.unitDisplay || 'short',
        minimumIntegerDigits: o.minimumIntegerDigits || 1, minimumFractionDigits: minF, maximumFractionDigits: maxF,
        minimumSignificantDigits: o.minimumSignificantDigits, maximumSignificantDigits: o.maximumSignificantDigits,
        useGrouping: o.useGrouping === undefined ? (o.notation === 'compact' ? 'min2' : 'auto') : o.useGrouping, notation: o.notation || 'standard', compactDisplay: o.compactDisplay || 'short',
        signDisplay: o.signDisplay || 'auto', roundingMode: 'halfExpand', roundingPriority: o.roundingPriority || 'auto' };
      this._fd = o.minimumFractionDigits !== undefined || o.maximumFractionDigits !== undefined;
      this._s = seps(loc);
      this._fx = o.maximumFractionDigits !== undefined || o.maximumSignificantDigits !== undefined;
      this._after = /^(de|fr|es|it|pt|pl|cs|sv|fi|nb|no|da|ru|uk|hu|sk|el|ro|bg|hr|sl|lt|lv|et|tr)(-|$)/i.test(loc) && !/^es-(mx|us)|^pt-br/i.test(loc);
    }
    NumberFormat.supportedLocalesOf = supported;
    NumberFormat.prototype.resolvedOptions = function () { var r = {}, o = this._o; for (var k in o) if (o[k] !== undefined) r[k] = o[k]; return r; };
    NumberFormat.prototype.formatToParts = function (n) {
      var o = this._o, parts = [], neg, x, suffix = '', cp = null;
      if (typeof n === 'bigint') n = Number(n);
      x = Number(n);
      if (isNaN(x)) return [{ type: 'nan', value: 'NaN' }];
      if (o.style === 'percent') x *= 100;
      neg = x < 0 || (x === 0 && 1 / x < 0);
      x = Math.abs(x);
      if (!isFinite(x)) { parts.push({ type: 'infinity', value: '∞' }); }
      else {
        var minF = o.minimumFractionDigits, maxF = o.maximumFractionDigits;
        if (o.notation === 'compact') {
          var tiers = o.compactDisplay === 'long' ? [[1e12, ' trillion'], [1e9, ' billion'], [1e6, ' million'], [1e3, ' thousand']] : [[1e12, 'T'], [1e9, 'B'], [1e6, 'M'], [1e3, 'K']];
          for (var i = 0; i < tiers.length; i++) if (x >= tiers[i][0]) { x /= tiers[i][0]; cp = tiers[i][1]; break; }
          if (!this._fx) { maxF = x < 100 ? (x < 10 ? 1 : 0) : 0; minF = 0; if (x >= 100) { x = Math.round(x); } }
        }
        /* scientific / engineering: mantissa here, exponent after */
        var ex = null;
        if ((o.notation === 'scientific' || o.notation === 'engineering') && x !== 0) {
          ex = Math.floor(Math.log10(x));
          if (o.notation === 'engineering') ex = 3 * Math.floor(ex / 3);
          x /= Math.pow(10, ex);
          if (Number(x.toFixed(maxF)) >= (o.notation === 'engineering' ? 1000 : 10)) { ex += o.notation === 'engineering' ? 3 : 1; x /= o.notation === 'engineering' ? 1000 : 10; }
        }
        var sigStr = function () {
          var r = String(Number(x.toPrecision(o.maximumSignificantDigits || 21)));
          if (/e/.test(r)) r = Number(r).toFixed(20).replace(/\.?0+$/, '');
          if (o.minimumSignificantDigits) { var digits = r.replace(/^0\.0*|\./g, '').length; if (digits < o.minimumSignificantDigits) r = Number(r).toFixed(Math.max(0, (r.split('.')[1] || '').length + o.minimumSignificantDigits - digits)); }
          return r;
        };
        var fracStr = function () {
          var r = (Math.round(x * Math.pow(10, maxF)) / Math.pow(10, maxF)).toFixed(maxF);
          if (/e/.test(r)) r = x.toFixed(maxF);
          if (maxF > minF) r = r.replace(new RegExp('(\\.\\d{' + minF + '}\\d*?)0+$'), '$1').replace(/\.$/, '');
          return r;
        };
        var str, useSig = o.maximumSignificantDigits !== undefined || o.minimumSignificantDigits !== undefined;
        if (useSig && this._fd && (o.roundingPriority === 'morePrecision' || o.roundingPriority === 'lessPrecision')) {
          /* both kinds of rounding; keep the result with more (or fewer) decimals */
          var a = sigStr(), b = fracStr(), fa = (a.split('.')[1] || '').length, fb = (b.split('.')[1] || '').length;
          str = (o.roundingPriority === 'morePrecision') === (fa >= fb) ? a : b;
        } else str = useSig ? sigStr() : fracStr();
        var ip = str.split('.')[0], fp = str.split('.')[1];
        while (ip.length < o.minimumIntegerDigits) ip = '0' + ip;
        var g = o.useGrouping, groups = [];
        if (g !== false && g !== 'false' && !(g === 'min2' && ip.length < 5)) {
          while (ip.length > 3) { groups.unshift(ip.slice(-3)); ip = ip.slice(0, -3); }
        }
        groups.unshift(ip);
        if (x === 0 && neg && o.signDisplay !== 'negative') neg = false;
        var sign = neg ? (o.signDisplay === 'never' ? '' : '-') : (o.signDisplay === 'always' || (o.signDisplay === 'exceptZero' && x !== 0) ? '+' : '');
        var cur = o.style === 'currency' ? (o.currencyDisplay === 'code' ? o.currency + ' ' : o.currencyDisplay === 'name' ? null : (CUR[o.currency] || o.currency + ' ')) : null;
        if (sign) parts.push({ type: neg ? 'minusSign' : 'plusSign', value: sign });
        if (cur && !this._after) parts.push({ type: 'currency', value: cur.replace(/ $/, '') }), cur.slice(-1) === ' ' && parts.push({ type: 'literal', value: ' ' });
        groups.forEach(function (gr, i) { if (i) parts.push({ type: 'group', value: this._s[0] }); parts.push({ type: 'integer', value: gr }); }, this);
        if (fp) { parts.push({ type: 'decimal', value: this._s[1] }); parts.push({ type: 'fraction', value: fp }); }
        if (ex !== null) {
          parts.push({ type: 'exponentSeparator', value: 'E' });
          if (ex < 0) parts.push({ type: 'exponentMinusSign', value: '-' });
          parts.push({ type: 'exponentInteger', value: String(Math.abs(ex)) });
        }
        if (cp) parts.push({ type: 'compact', value: cp.trim() }), cp[0] === ' ' && parts.splice(parts.length - 1, 0, { type: 'literal', value: ' ' });
        if (cur && this._after) parts.push({ type: 'literal', value: '\u00a0' }, { type: 'currency', value: cur.replace(/\u00a0$/, '') });
        if (o.style === 'percent') { if (this._after) parts.push({ type: 'literal', value: '\u00a0' }); parts.push({ type: 'percentSign', value: '%' }); }
        if (o.style === 'currency' && o.currencyDisplay === 'name') parts.push({ type: 'literal', value: ' ' }, { type: 'currency', value: o.currency });
        if (o.style === 'unit' && o.unit) {
          var u = o.unitDisplay === 'long' ? o.unit.replace(/-per-/, ' per ') + (Number(n) === 1 ? '' : 's') : (UNITS[o.unit] || o.unit);
          if (o.unitDisplay === 'narrow' && u.length <= 2) parts.push({ type: 'unit', value: u });
          else if (u === '%') parts.push({ type: 'unit', value: u });
          else parts.push({ type: 'literal', value: ' ' }, { type: 'unit', value: u });
        }
      }
      return parts;
    };
    NumberFormat.prototype.format = function (n) { return this.formatToParts(n).map(function (p) { return p.value; }).join(''); };
    Object.defineProperty(NumberFormat.prototype, 'format', { configurable: true, get: function () { var self = this; return function (n) { return self.formatToParts(n).map(function (p) { return p.value; }).join(''); }; } });
    NumberFormat.prototype.formatRange = function (a, b) { return this.format(a) + '–' + this.format(b); };
    Intl.NumberFormat = NumberFormat;
    /* ---- dates ---- */
    var MONTHS = ['January', 'February', 'March', 'April', 'May', 'June', 'July', 'August', 'September', 'October', 'November', 'December'];
    var DAYS = ['Sunday', 'Monday', 'Tuesday', 'Wednesday', 'Thursday', 'Friday', 'Saturday'];
    function localTZ() {
      /* the system's own zone, when it agrees with the clock's offset now */
      var sys = typeof win.__nslocaltz === 'function' ? win.__nslocaltz() : '';
      var off = -new Date().getTimezoneOffset();
      if (sys && ZONES[sys.toLowerCase()] && zoneOffset(ZONES[sys.toLowerCase()], Date.now()) === off)
        return sys;
      if (off === 0) return 'UTC';
      return 'Etc/GMT' + (off > 0 ? '-' : '+') + Math.abs(off / 60);
    }
    /* IANA zones commonly named by sites: [standard offset (minutes east),
     * DST rule, US-style names].  Times shown "in New York" must match the
     * server's text, or hydrating apps throw the page away and re-render. */
    var ZONES = {}, ZDEF = [
      [-300, 'US', 'EST', 'EDT', 'America/New_York America/Detroit America/Toronto America/Montreal America/Nassau America/Indiana/Indianapolis America/Kentucky/Louisville US/Eastern EST5EDT'],
      [-360, 'US', 'CST', 'CDT', 'America/Chicago America/Winnipeg America/Indiana/Knox America/Menominee US/Central CST6CDT'],
      [-420, 'US', 'MST', 'MDT', 'America/Denver America/Edmonton America/Boise US/Mountain MST7MDT'],
      [-420, '', 'MST', 'MST', 'America/Phoenix US/Arizona MST'],
      [-480, 'US', 'PST', 'PDT', 'America/Los_Angeles America/Vancouver America/Tijuana US/Pacific PST8PDT'],
      [-540, 'US', 'AKST', 'AKDT', 'America/Anchorage America/Juneau US/Alaska'],
      [-600, '', 'HST', 'HST', 'Pacific/Honolulu US/Hawaii HST'],
      [-240, 'US', 'AST', 'ADT', 'America/Halifax Atlantic/Bermuda'],
      [-210, 'US', '', '', 'America/St_Johns'],
      [-360, '', 'CST', 'CST', 'America/Mexico_City America/Regina America/Guatemala America/Costa_Rica'],
      [-300, '', '', '', 'America/Bogota America/Lima America/Panama America/Jamaica America/Cancun'],
      [-240, '', '', '', 'America/Caracas America/La_Paz America/Puerto_Rico America/Santo_Domingo'],
      [-180, '', '', '', 'America/Sao_Paulo America/Argentina/Buenos_Aires America/Buenos_Aires America/Montevideo'],
      [0, 'EU', '', '', 'Europe/London Europe/Dublin Europe/Lisbon Atlantic/Canary Atlantic/Reykjavik:0'],
      [60, 'EU', '', '', 'Europe/Paris Europe/Berlin Europe/Madrid Europe/Rome Europe/Amsterdam Europe/Brussels Europe/Vienna Europe/Stockholm Europe/Oslo Europe/Copenhagen Europe/Warsaw Europe/Prague Europe/Zurich Europe/Budapest Europe/Belgrade Europe/Luxembourg Europe/Monaco Europe/Malta CET'],
      [60, '', '', '', 'Africa/Lagos Africa/Algiers Africa/Casablanca'],
      [120, 'EU', '', '', 'Europe/Athens Europe/Helsinki Europe/Kiev Europe/Kyiv Europe/Bucharest Europe/Sofia Europe/Riga Europe/Tallinn Europe/Vilnius EET'],
      [120, '', '', '', 'Africa/Johannesburg Africa/Cairo Asia/Jerusalem Asia/Tel_Aviv Asia/Beirut'],
      [180, '', '', '', 'Europe/Moscow Europe/Istanbul Asia/Riyadh Asia/Baghdad Asia/Qatar Africa/Nairobi'],
      [210, '', '', '', 'Asia/Tehran'], [240, '', '', '', 'Asia/Dubai Asia/Baku'], [270, '', '', '', 'Asia/Kabul'],
      [300, '', '', '', 'Asia/Karachi Asia/Tashkent'], [330, '', '', '', 'Asia/Kolkata Asia/Calcutta Asia/Colombo'],
      [345, '', '', '', 'Asia/Kathmandu'], [360, '', '', '', 'Asia/Dhaka Asia/Almaty'],
      [420, '', '', '', 'Asia/Bangkok Asia/Jakarta Asia/Ho_Chi_Minh Asia/Saigon'],
      [480, '', '', '', 'Asia/Shanghai Asia/Hong_Kong Asia/Singapore Asia/Taipei Asia/Manila Asia/Kuala_Lumpur Australia/Perth PRC'],
      [540, '', '', '', 'Asia/Tokyo Asia/Seoul Japan'], [570, '', '', '', 'Australia/Darwin'], [570, 'AU', '', '', 'Australia/Adelaide'],
      [600, '', '', '', 'Australia/Brisbane Pacific/Guam'], [600, 'AU', '', '', 'Australia/Sydney Australia/Melbourne Australia/Canberra Australia/Hobart'],
      [720, 'NZ', '', '', 'Pacific/Auckland NZ']
    ];
    ZDEF.forEach(function (z) { z[4].split(' ').forEach(function (n) { ZONES[n.replace(/:.*/, '').toLowerCase()] = z; }); });
    function nthSun(y, m, n) { var d = new Date(Date.UTC(y, m, 1)).getUTCDay(); return 1 + (7 - d) % 7 + 7 * (n - 1); }
    function lastSun(y, m) { var last = new Date(Date.UTC(y, m + 1, 0)); return last.getUTCDate() - last.getUTCDay(); }
    function zoneOffset(z, t) {
      var std = z[0], y = new Date(t + std * 60000).getUTCFullYear(), a, b, H = 3600000, Mn = 60000;
      switch (z[1]) {
      case 'US': a = Date.UTC(y, 2, nthSun(y, 2, 2), 2) - std * Mn; b = Date.UTC(y, 10, nthSun(y, 10, 1), 2) - (std + 60) * Mn; return t >= a && t < b ? std + 60 : std;
      case 'EU': a = Date.UTC(y, 2, lastSun(y, 2), 1); b = Date.UTC(y, 9, lastSun(y, 9), 1); return t >= a && t < b ? std + 60 : std;
      case 'AU': b = Date.UTC(y, 3, nthSun(y, 3, 1), 3) - (std + 60) * Mn; a = Date.UTC(y, 9, nthSun(y, 9, 1), 2) - std * Mn; return t < b || t >= a ? std + 60 : std;
      case 'NZ': b = Date.UTC(y, 3, nthSun(y, 3, 1), 3) - (std + 60) * Mn; a = Date.UTC(y, 8, lastSun(y, 8), 2) - std * Mn; return t < b || t >= a ? std + 60 : std;
      default: return std;
      }
    }
    /* the zone named tz: { off(t), name(t) }, or null for the local zone */
    function zoneOf(tz) {
      var m = /^etc\/gmt([+-])(\d{1,2})$/i.exec(tz);
      if (m) { var f = (m[1] === '+' ? -1 : 1) * m[2] * 60; return { off: function () { return f; }, name: function () { return null; } }; }
      var z = ZONES[String(tz).toLowerCase()];
      if (!z) return null;
      return { off: function (t) { return zoneOffset(z, t); }, name: function (t) { return z[2] ? (zoneOffset(z, t) === z[0] ? z[2] : z[3]) : null; } };
    }
    function DateTimeFormat(locales, o) {
      if (!(this instanceof DateTimeFormat)) return new DateTimeFormat(locales, o);
      o = Object.assign({}, o || {});
      var loc = locOf(locales), l = loc.toLowerCase();
      var fields = ['weekday', 'era', 'year', 'month', 'day', 'dayPeriod', 'hour', 'minute', 'second', 'fractionalSecondDigits'];
      var any = fields.some(function (k) { return o[k] !== undefined; });
      if (o.dateStyle || o.timeStyle) {
        if (any) throw new TypeError("Can't set option " + fields.filter(function (k) { return o[k] !== undefined; })[0] + ' when dateStyle is used');
        var ds = o.dateStyle, ts = o.timeStyle;
        if (ds === 'full') { o.weekday = 'long'; o.year = 'numeric'; o.month = 'long'; o.day = 'numeric'; }
        else if (ds === 'long') { o.year = 'numeric'; o.month = 'long'; o.day = 'numeric'; }
        else if (ds === 'medium') { o.year = 'numeric'; o.month = 'short'; o.day = 'numeric'; }
        else if (ds === 'short') { o.year = '2-digit'; o.month = 'numeric'; o.day = 'numeric'; }
        if (ts) { o.hour = 'numeric'; o.minute = '2-digit'; if (ts !== 'short') o.second = '2-digit'; if (ts === 'full' || ts === 'long') o.timeZoneName = 'short'; }
      } else if (!any) { o.year = 'numeric'; o.month = 'numeric'; o.day = 'numeric'; }
      var tz = o.timeZone ? String(o.timeZone) : localTZ();
      var utc = /^(utc|gmt|etc\/utc|etc\/gmt|z|zulu|universal)$/i.test(tz);
      if (o.timeZone && !utc && !/^[A-Za-z_]+(\/[A-Za-z_+\-0-9]+)*$/.test(tz)) throw new RangeError('Invalid time zone specified: ' + tz);
      var h12 = o.hour12 !== undefined ? !!o.hour12 : o.hourCycle ? /h1[12]/.test(o.hourCycle) : /^en(-(us|ca|au|nz|in|ph))?$|^(hi|ar|ko)/i.test(l);
      this._o = o; this._loc = loc; this._utc = utc || (o.timeZone && !utc ? false : false); this._tz = utc ? 'UTC' : tz; this._useUTC = utc; this._h12 = h12;
      /* the local zone too when it is a known one: "PST", not "GMT-8" */
      this._zone = !utc && (o.timeZone || ZONES[tz.toLowerCase()]) ? zoneOf(tz) : null;
      if (this._zone) this._tz = ZONES[tz.toLowerCase()] ? ZONES[tz.toLowerCase()][4].split(' ').filter(function (n) { return n.toLowerCase() === tz.toLowerCase(); })[0] || tz : tz;
      this._order = /^(ja|zh|ko|hu|lt|sv|en-ca|fr-ca)/i.test(l) ? 'ymd' : /^en(-us)?$|^en-ph/i.test(l) || l === 'en' ? 'mdy' : 'dmy';
    }
    DateTimeFormat.supportedLocalesOf = supported;
    DateTimeFormat.prototype.resolvedOptions = function () {
      var r = { locale: this._loc, calendar: 'gregory', numberingSystem: 'latn', timeZone: this._tz }, o = this._o;
      ['weekday', 'era', 'year', 'month', 'day', 'hour', 'minute', 'second', 'timeZoneName', 'dateStyle', 'timeStyle', 'fractionalSecondDigits'].forEach(function (k) { if (o[k] !== undefined) r[k] = o[k]; });
      if (o.hour !== undefined) { r.hour12 = this._h12; r.hourCycle = this._h12 ? 'h12' : 'h23'; }
      return r;
    };
    DateTimeFormat.prototype.formatToParts = function (d) {
      d = d === undefined ? new Date() : new Date(typeof d === 'object' ? d.valueOf() : d);
      if (isNaN(d)) throw new RangeError('Invalid time value');
      var o = this._o, U = this._useUTC, P = [], Z = this._zone, zt = d.valueOf(), zoff = 0;
      if (Z) { zoff = Z.off(zt); d = new Date(zt + zoff * 60000); U = true; }
      var Y = U ? d.getUTCFullYear() : d.getFullYear(), M = U ? d.getUTCMonth() : d.getMonth(), D = U ? d.getUTCDate() : d.getDate(),
        W = U ? d.getUTCDay() : d.getDay(), h = U ? d.getUTCHours() : d.getHours(), mi = U ? d.getUTCMinutes() : d.getMinutes(),
        se = U ? d.getUTCSeconds() : d.getSeconds(), ms = U ? d.getUTCMilliseconds() : d.getMilliseconds();
      function two(n) { return (n < 10 ? '0' : '') + n; }
      function lit(v) { P.push({ type: 'literal', value: v }); }
      var textMonth = o.month === 'long' || o.month === 'short' || o.month === 'narrow';
      var mv = o.month === 'long' ? MONTHS[M] : o.month === 'short' ? MONTHS[M].slice(0, 3) : o.month === 'narrow' ? MONTHS[M][0] : o.month === '2-digit' ? two(M + 1) : String(M + 1);
      var dv = o.day === '2-digit' ? two(D) : String(D), yv = o.year === '2-digit' ? two(Y % 100) : String(Y);
      var wv = o.weekday === 'long' ? DAYS[W] : o.weekday === 'short' ? DAYS[W].slice(0, 3) : o.weekday === 'narrow' ? DAYS[W][0] : null;
      var date = [];
      if (o.weekday) { P.push({ type: 'weekday', value: wv }); if (o.month || o.day || o.year) lit(', '); }
      if (o.month || o.day || o.year) {
        if (textMonth) {
          var order = this._order === 'mdy' ? ['month', 'day', 'year'] : this._order === 'ymd' ? ['year', 'month', 'day'] : ['day', 'month', 'year'];
          var have = order.filter(function (k) { return o[k]; });
          have.forEach(function (k, i) {
            if (i) lit(k === 'year' ? (this._order === 'mdy' && o.day ? ', ' : ' ') : ' ');
            P.push({ type: k, value: k === 'month' ? mv : k === 'day' ? dv : yv });
          }, this);
        } else {
          var ord = this._order === 'mdy' ? ['month', 'day', 'year'] : this._order === 'ymd' ? ['year', 'month', 'day'] : ['day', 'month', 'year'];
          /* numeric dates: each locale's own separator (en-CA 2026-12-14,
           * ko 2026. 12. 14., de 14.12.2026, nl 14-12-2026, ja 2026/12/14) */
          var L = this._loc, sep = /^(en-ca|fr-ca|sv|lt|nl|fy)/i.test(L) ? '-' :
            /^(ko|hu)/i.test(L) ? '. ' :
            /^(de|ru|pl|cs|fi|nb|no|da|tr|uk|sk|ro|bg|et|lv|hr|sr|sl|is|be|kk|az|hy|ka)/i.test(L) ? '.' : '/';
          var hv = ord.filter(function (k) { return o[k]; });
          hv.forEach(function (k, i) { if (i) lit(sep); P.push({ type: k, value: k === 'month' ? mv : k === 'day' ? dv : yv }); });
          if (sep === '. ' && hv.length) lit('.');
        }
      }
      if (o.hour || o.minute || o.second) {
        if (P.length) lit(', ');
        var hh = this._h12 ? (h % 12 || 12) : h;
        if (o.hour) P.push({ type: 'hour', value: o.hour === '2-digit' || (!this._h12 && o.minute) ? two(hh) : String(hh) });
        if (o.minute) { if (o.hour) lit(':'); P.push({ type: 'minute', value: o.hour || o.minute === '2-digit' ? two(mi) : String(mi) }); }
        if (o.second) { if (o.hour || o.minute) lit(':'); P.push({ type: 'second', value: o.minute || o.second === '2-digit' ? two(se) : String(se) }); }
        if (o.fractionalSecondDigits) { lit('.'); P.push({ type: 'fractionalSecond', value: String(1000 + ms).slice(1, 1 + o.fractionalSecondDigits) }); }
        if (this._h12 && o.hour) { lit(' '); P.push({ type: 'dayPeriod', value: h < 12 ? 'AM' : 'PM' }); }
      }
      if (o.timeZoneName) {
        lit(' ');
        var off = Z ? zoff : U ? 0 : -d.getTimezoneOffset(), zn = Z && /^en/i.test(this._loc) && o.timeZoneName !== 'long' ? Z.name(zt) : null;
        if (zn) P.push({ type: 'timeZoneName', value: zn });
        else P.push({ type: 'timeZoneName', value: off === 0 ? (U && !Z ? 'UTC' : 'GMT') : 'GMT' + (off > 0 ? '+' : '-') + Math.floor(Math.abs(off) / 60) + (Math.abs(off) % 60 ? ':' + two(Math.abs(off) % 60) : '') });
      }
      return P;
    };
    Object.defineProperty(DateTimeFormat.prototype, 'format', { configurable: true, get: function () { var self = this; return function (d) { return self.formatToParts(d).map(function (p) { return p.value; }).join(''); }; } });
    DateTimeFormat.prototype.formatRange = function (a, b) { return this.format(a) + ' – ' + this.format(b); };
    DateTimeFormat.prototype.formatRangeToParts = function (a, b) { return this.formatToParts(a).concat([{ type: 'literal', value: ' – ' }], this.formatToParts(b)); };
    Intl.DateTimeFormat = DateTimeFormat;
    /* ---- collation ---- */
    function Collator(locales, o) {
      if (!(this instanceof Collator)) return new Collator(locales, o);
      o = o || {};
      this._o = { locale: locOf(locales), usage: o.usage || 'sort', sensitivity: o.sensitivity || 'variant', ignorePunctuation: !!o.ignorePunctuation, collation: 'default', numeric: !!o.numeric, caseFirst: o.caseFirst || 'false' };
    }
    Collator.supportedLocalesOf = supported;
    Collator.prototype.resolvedOptions = function () { return Object.assign({}, this._o); };
    Object.defineProperty(Collator.prototype, 'compare', { configurable: true, get: function () {
      var o = this._o;
      return function (a, b) {
        a = String(a); b = String(b);
        if (o.ignorePunctuation) { a = a.replace(/[\s\p{P}]/gu, ''); b = b.replace(/[\s\p{P}]/gu, ''); }
        if (o.sensitivity === 'base' || o.sensitivity === 'accent') {
          a = a.toLowerCase(); b = b.toLowerCase();
          if (o.sensitivity === 'base') { a = a.normalize('NFD').replace(/[̀-ͯ]/g, ''); b = b.normalize('NFD').replace(/[̀-ͯ]/g, ''); }
        }
        if (o.numeric) {
          var ra = a.match(/\d+|\D+/g) || [], rb = b.match(/\d+|\D+/g) || [];
          for (var i = 0; i < Math.min(ra.length, rb.length); i++) {
            var x = ra[i], y = rb[i];
            if (/^\d/.test(x) && /^\d/.test(y)) { var dn = Number(x) - Number(y); if (dn) return dn < 0 ? -1 : 1; }
            else if (x !== y) { var c = x.localeCompare(y); if (c) return c < 0 ? -1 : 1; }
          }
          return ra.length === rb.length ? 0 : ra.length < rb.length ? -1 : 1;
        }
        var r = a.localeCompare(b);
        return r < 0 ? -1 : r > 0 ? 1 : 0;
      };
    } });
    Intl.Collator = Collator;
    /* ---- plural rules (English) ---- */
    function PluralRules(locales, o) {
      if (!(this instanceof PluralRules)) throw new TypeError("Constructor Intl.PluralRules requires 'new'");
      o = o || {};
      var minF = o.minimumFractionDigits !== undefined ? Math.min(20, Math.max(0, Number(o.minimumFractionDigits) | 0)) : 0;
      var maxF = o.maximumFractionDigits !== undefined ? Math.min(20, Math.max(minF, Number(o.maximumFractionDigits) | 0)) : Math.max(minF, 3);
      this._o = { locale: locOf(locales), type: o.type || 'cardinal', minimumIntegerDigits: 1, minimumFractionDigits: minF, maximumFractionDigits: maxF, pluralCategories: o.type === 'ordinal' ? ['few', 'one', 'two', 'other'] : ['one', 'other'] };
    }
    PluralRules.supportedLocalesOf = supported;
    PluralRules.prototype.resolvedOptions = function () { return Object.assign({}, this._o); };
    PluralRules.prototype.select = function (n) {
      n = Number(n);
      if (this._o.type === 'ordinal') {
        var a = Math.abs(n), t = a % 10, h = a % 100;
        return t === 1 && h !== 11 ? 'one' : t === 2 && h !== 12 ? 'two' : t === 3 && h !== 13 ? 'few' : 'other';
      }
      /* English: "one" only for 1 shown without decimals ("1.00" is other) */
      if (Math.abs(n) !== 1) return 'other';
      return this._o.minimumFractionDigits > 0 ? 'other' : 'one';
    };
    PluralRules.prototype.selectRange = function (a, b) { return this.select(b); };
    Intl.PluralRules = PluralRules;
    /* ---- relative time (English) ---- */
    var RT_AUTO = { year: ['last year', 'this year', 'next year'], quarter: ['last quarter', 'this quarter', 'next quarter'], month: ['last month', 'this month', 'next month'],
      week: ['last week', 'this week', 'next week'], day: ['yesterday', 'today', 'tomorrow'], hour: [null, 'this hour', null], minute: [null, 'this minute', null], second: [null, 'now', null] };
    var RT_SHORT = { year: 'yr.', quarter: 'qtr.', month: 'mo.', week: 'wk.', day: 'day', hour: 'hr.', minute: 'min.', second: 'sec.' };
    function RelativeTimeFormat(locales, o) {
      if (!(this instanceof RelativeTimeFormat)) throw new TypeError("Constructor Intl.RelativeTimeFormat requires 'new'");
      o = o || {};
      this._o = { locale: locOf(locales), style: o.style || 'long', numeric: o.numeric || 'always', numberingSystem: 'latn' };
      this._nf = new NumberFormat(locales);
    }
    RelativeTimeFormat.supportedLocalesOf = supported;
    RelativeTimeFormat.prototype.resolvedOptions = function () { return Object.assign({}, this._o); };
    RelativeTimeFormat.prototype.formatToParts = function (v, unit) {
      v = Number(v); unit = String(unit).replace(/s$/, '');
      if (!RT_AUTO[unit]) throw new RangeError('Invalid unit argument for format() \'' + unit + '\'');
      if (this._o.numeric === 'auto' && (v === -1 || v === 0 || v === 1) && RT_AUTO[unit][v + 1]) return [{ type: 'literal', value: RT_AUTO[unit][v + 1] }];
      var a = Math.abs(v), name = this._o.style === 'long' ? unit + (a === 1 ? '' : 's') : RT_SHORT[unit];
      var num = this._nf.format(a), neg = v < 0 || (v === 0 && 1 / v < 0);
      return neg ? [{ type: 'integer', value: num, unit: unit }, { type: 'literal', value: ' ' + name + ' ago' }]
        : [{ type: 'literal', value: 'in ' }, { type: 'integer', value: num, unit: unit }, { type: 'literal', value: ' ' + name }];
    };
    RelativeTimeFormat.prototype.format = function (v, unit) { return this.formatToParts(v, unit).map(function (p) { return p.value; }).join(''); };
    Intl.RelativeTimeFormat = RelativeTimeFormat;
    /* ---- lists ---- */
    function ListFormat(locales, o) {
      if (!(this instanceof ListFormat)) throw new TypeError("Constructor Intl.ListFormat requires 'new'");
      o = o || {};
      this._o = { locale: locOf(locales), type: o.type || 'conjunction', style: o.style || 'long' };
    }
    ListFormat.supportedLocalesOf = supported;
    ListFormat.prototype.resolvedOptions = function () { return Object.assign({}, this._o); };
    ListFormat.prototype.formatToParts = function (list) {
      var a = Array.from(list || [], String), o = this._o, P = [];
      var w = o.type === 'disjunction' ? 'or' : o.type === 'unit' ? '' : o.style === 'long' ? 'and' : '&';
      a.forEach(function (x, i) {
        if (i) P.push({ type: 'literal', value: i < a.length - 1 ? ', ' : (w ? (a.length > 2 ? ', ' : ' ') + w + ' ' : ', ') });
        P.push({ type: 'element', value: x });
      });
      return P;
    };
    ListFormat.prototype.format = function (list) { return this.formatToParts(list).map(function (p) { return p.value; }).join(''); };
    Intl.ListFormat = ListFormat;
    /* ---- segmentation ---- */
    function Segmenter(locales, o) {
      if (!(this instanceof Segmenter)) throw new TypeError("Constructor Intl.Segmenter requires 'new'");
      this._o = { locale: locOf(locales), granularity: (o && o.granularity) || 'grapheme' };
    }
    Segmenter.supportedLocalesOf = supported;
    Segmenter.prototype.resolvedOptions = function () { return Object.assign({}, this._o); };
    Segmenter.prototype.segment = function (str) {
      str = String(str);
      var g = this._o.granularity, segs = [], re, m, idx = 0;
      if (g === 'word') re = /[\p{L}\p{N}_'’]+|\s+|[^\p{L}\p{N}_\s]/gu;
      else if (g === 'sentence') re = /[^.!?]+[.!?]*\s*|[.!?]+\s*/g;
      else re = /\P{M}\p{M}*(?:‍\P{M}\p{M}*)*|\p{M}+/gu;
      while ((m = re.exec(str))) {
        var seg = { segment: m[0], index: m.index, input: str };
        if (g === 'word') seg.isWordLike = /[\p{L}\p{N}]/u.test(m[0]);
        segs.push(seg);
        if (!m[0].length) re.lastIndex++;
      }
      var res = {};
      res[Symbol.iterator] = function () { return segs[Symbol.iterator](); };
      res.containing = function (i) { i = i === undefined ? 0 : i; for (var k = 0; k < segs.length; k++) if (i >= segs[k].index && i < segs[k].index + segs[k].segment.length) return segs[k]; return undefined; };
      return res;
    };
    Intl.Segmenter = Segmenter;
    /* ---- names and locales ---- */
    var LANG = { en: 'English', fr: 'French', de: 'German', es: 'Spanish', it: 'Italian', ja: 'Japanese', zh: 'Chinese', ko: 'Korean', pt: 'Portuguese', ru: 'Russian', nl: 'Dutch', sv: 'Swedish', pl: 'Polish', ar: 'Arabic', hi: 'Hindi', tr: 'Turkish' };
    var REG = { US: 'United States', GB: 'United Kingdom', DE: 'Germany', FR: 'France', ES: 'Spain', IT: 'Italy', JP: 'Japan', CN: 'China', CA: 'Canada', AU: 'Australia', IN: 'India', BR: 'Brazil', MX: 'Mexico', NL: 'Netherlands', RU: 'Russia', KR: 'South Korea' };
    var SCRIPT = { Arab: 'Arabic', Latn: 'Latin', Cyrl: 'Cyrillic', Grek: 'Greek', Hebr: 'Hebrew', Deva: 'Devanagari', Hans: 'Simplified Han', Hant: 'Traditional Han', Hani: 'Han', Jpan: 'Japanese', Kore: 'Korean', Hang: 'Hangul', Thai: 'Thai', Beng: 'Bangla', Armn: 'Armenian', Geor: 'Georgian', Ethi: 'Ethiopic' };
    function DisplayNames(locales, o) {
      if (!(this instanceof DisplayNames)) throw new TypeError("Constructor Intl.DisplayNames requires 'new'");
      if (!o || !o.type) throw new TypeError('Required option "type" is missing');
      this._o = { locale: locOf(locales), type: o.type, style: o.style || 'long', fallback: o.fallback || 'code' };
    }
    DisplayNames.supportedLocalesOf = supported;
    DisplayNames.prototype.resolvedOptions = function () { return Object.assign({}, this._o); };
    DisplayNames.prototype.of = function (c) {
      c = String(c); var t = this._o.type, r;
      if (t === 'language') { var p = c.split('-'); r = LANG[p[0].toLowerCase()]; if (r && p[1]) r += ' (' + (REG[p[1].toUpperCase()] || p[1]) + ')'; }
      else if (t === 'region') r = REG[c.toUpperCase()];
      else if (t === 'script') r = SCRIPT[c.charAt(0).toUpperCase() + c.slice(1).toLowerCase()];
      else if (t === 'currency') r = { USD: 'US Dollar', EUR: 'Euro', GBP: 'British Pound', JPY: 'Japanese Yen' }[c.toUpperCase()];
      return r || (this._o.fallback === 'none' ? undefined : c);
    };
    Intl.DisplayNames = DisplayNames;
    function Locale(tag, o) {
      if (!(this instanceof Locale)) throw new TypeError("Constructor Intl.Locale requires 'new'");
      var c = canon(String(tag))[0], p = c.split('-');
      this.language = p[0];
      this.script = p.filter(function (x, i) { return i && x.length === 4; })[0];
      this.region = (o && o.region) || p.filter(function (x, i) { return i && (x.length === 2 || /^\d{3}$/.test(x)); })[0];
      this.baseName = [this.language, this.script, this.region].filter(Boolean).join('-');
      this.calendar = o && o.calendar; this.hourCycle = o && o.hourCycle; this.numberingSystem = o && o.numberingSystem;
    }
    Locale.prototype.toString = function () { return this.baseName; };
    Locale.prototype.maximize = function () { return new Locale(this.baseName + (this.region ? '' : '-' + ({ en: 'US', ja: 'JP', zh: 'CN', ko: 'KR', de: 'DE', fr: 'FR', es: 'ES' }[this.language] || 'US'))); };
    Locale.prototype.minimize = function () { return new Locale(this.language); };
    Intl.Locale = Locale;
    def(win, 'Intl', Intl);
    /* locale methods that take options */
    var nTL = Number.prototype.toLocaleString;
    Number.prototype.toLocaleString = function (l, o) { return new NumberFormat(l, o).format(this.valueOf()); };
    if (typeof BigInt === 'function') BigInt.prototype.toLocaleString = function (l, o) { return new NumberFormat(l, o).format(this); };
    Date.prototype.toLocaleString = function (l, o) { if (isNaN(this)) return 'Invalid Date'; o = o || {}; if (!o.dateStyle && !o.timeStyle && !['weekday', 'year', 'month', 'day', 'hour', 'minute', 'second'].some(function (k) { return o[k] !== undefined; })) o = Object.assign({ year: 'numeric', month: 'numeric', day: 'numeric', hour: 'numeric', minute: '2-digit', second: '2-digit' }, o); return new DateTimeFormat(l, o).format(this); };
    Date.prototype.toLocaleDateString = function (l, o) { if (isNaN(this)) return 'Invalid Date'; o = o || {}; if (!o.dateStyle && !['weekday', 'year', 'month', 'day'].some(function (k) { return o[k] !== undefined; })) o = Object.assign({ year: 'numeric', month: 'numeric', day: 'numeric' }, o); return new DateTimeFormat(l, o).format(this); };
    Date.prototype.toLocaleTimeString = function (l, o) { if (isNaN(this)) return 'Invalid Date'; o = o || {}; if (!o.timeStyle && !['hour', 'minute', 'second'].some(function (k) { return o[k] !== undefined; })) o = Object.assign({ hour: 'numeric', minute: '2-digit', second: '2-digit' }, o); return new DateTimeFormat(l, o).format(this); };
    var nLC = String.prototype.localeCompare;
    String.prototype.localeCompare = function (b, l, o) { if (o) return new Collator(l, o).compare(this, b); return nLC.call(this, b); };
    void nTL;
  })();
  /* unhandled promise rejections: the engine calls __nsUnhandledRejection
   * once the job queue is empty for each rejection nobody handled */
  def(win, 'PromiseRejectionEvent', function PromiseRejectionEvent(type, init) {
    if (arguments.length < 2 || !init || !('promise' in init)) throw new TypeError("Failed to construct 'PromiseRejectionEvent': required member promise is undefined.");
    var ev = new win.Event(type, init);
    Object.defineProperty(ev, 'promise', { value: init.promise, enumerable: true });
    Object.defineProperty(ev, 'reason', { value: init.reason, enumerable: true });
    return ev;
  });
  Object.defineProperty(win, '__nsUnhandledRejection', { configurable: true, writable: true, enumerable: false, value: function (p, r) {
    var handled = false, ev = null;
    try { ev = new win.PromiseRejectionEvent('unhandledrejection', { promise: p, reason: r, cancelable: true }); } catch (x) { /* ignore */ }
    if (ev) { try { handled = !win.dispatchEvent(ev); } catch (x) { /* ignore */ } }
    if (!handled && win.console) console.error('Uncaught (in promise) ' + (r && r.name ? r.name + ': ' : '') + (r && r.message !== undefined ? r.message : String(r)) + (r && r.stack ? ' @ ' + String(r.stack).replace(/\n/g, ' | ').slice(0, 300) : ''));
  } });
  /* console.error(err): the log shows where an Error came from */
  (function () {
    var c = win.console, orig = c && c.error;
    if (typeof orig !== 'function') return;
    try {
      Object.defineProperty(c, 'error', { configurable: true, writable: true, enumerable: true, value: function () {
        var a = Array.prototype.slice.call(arguments);
        for (var i = 0; i < a.length; i++) {
          var e = a[i];
          if (e && typeof e === 'object' && typeof e.stack === 'string' && e.message !== undefined)
            a[i] = (e.name ? e.name + ': ' : '') + e.message + ' @ ' + e.stack.replace(/\n/g, ' | ').slice(0, 400);
        }
        return orig.apply(c, a);
      } });
    } catch (x) { /* keep the native one */ }
  })();
  /* reportError: an uncaught-error report without throwing */
  def(win, 'reportError', function (e) {
    var msg = e && e.message !== undefined ? e.message : String(e), ev;
    try { ev = new win.ErrorEvent('error', { message: msg, error: e, cancelable: true }); } catch (x) { ev = null; }
    var handled = false;
    if (ev) { try { handled = !win.dispatchEvent(ev); } catch (x) { /* ignore */ } }
    if (!handled && typeof win.onerror === 'function') { try { handled = win.onerror(msg, '', 0, 0, e) === true; } catch (x) { /* ignore */ } }
    if (!handled && win.console) console.error('Uncaught (reported) ' + (e && e.name ? e.name + ': ' : '') + msg + (e && e.stack ? ' @ ' + String(e.stack).replace(/\n/g, ' | ').slice(0, 300) : ''));
  });
  /* atob/btoa: native (bot checks decode hundreds of KB); null from the
   * native side means invalid input */
  force(win, 'atob', function (s) {
    if (arguments.length === 0) throw new TypeError("Failed to execute 'atob' on 'Window': 1 argument required, but only 0 present.");
    var r = win.__nsatob(String(s));
    if (r === null) throw new win.DOMException("Failed to execute 'atob' on 'Window': The string to be decoded is not correctly encoded.", 'InvalidCharacterError');
    return r;
  });
  force(win, 'btoa', function (s) {
    if (arguments.length === 0) throw new TypeError("Failed to execute 'btoa' on 'Window': 1 argument required, but only 0 present.");
    var r = win.__nsbtoa(String(s));
    if (r === null) throw new win.DOMException("Failed to execute 'btoa' on 'Window': The string to be encoded contains characters outside of the Latin1 range.", 'InvalidCharacterError');
    return r;
  });
  /* ---------------- canvas 2D drawing ----------------
   * The native context has only the ImageData calls; the rest of the API
   * is here: state, paths (flattened to polygons in canvas pixels, with
   * the transform applied), strokes (as polygons), styles.  The pixel work
   * is native (__nscv_*).  Not done: rotated text and images (drawn
   * unrotated at the transformed point), shadows, dashes, filters,
   * composite modes other than source-over/destination-out/copy;
   * gradients and patterns paint as their middle colour. */
  /* set up on first use (getContext, Path2D...): most pages draw nothing */
  var cvSetupDone = false;
  function cvSetup() {
    if (cvSetupDone) return;
    cvSetupDone = true;
    var C2D = win.CanvasRenderingContext2D;
    if (typeof C2D !== 'function' || typeof win.__nscv_fill !== 'function') return;
    var P = C2D.prototype;
    var NAMED = 'aliceblue:f0f8ff,antiquewhite:faebd7,aqua:00ffff,aquamarine:7fffd4,azure:f0ffff,beige:f5f5dc,bisque:ffe4c4,black:000000,blanchedalmond:ffebcd,blue:0000ff,blueviolet:8a2be2,brown:a52a2a,burlywood:deb887,cadetblue:5f9ea0,chartreuse:7fff00,chocolate:d2691e,coral:ff7f50,cornflowerblue:6495ed,cornsilk:fff8dc,crimson:dc143c,cyan:00ffff,darkblue:00008b,darkcyan:008b8b,darkgoldenrod:b8860b,darkgray:a9a9a9,darkgreen:006400,darkgrey:a9a9a9,darkkhaki:bdb76b,darkmagenta:8b008b,darkolivegreen:556b2f,darkorange:ff8c00,darkorchid:9932cc,darkred:8b0000,darksalmon:e9967a,darkseagreen:8fbc8f,darkslateblue:483d8b,darkslategray:2f4f4f,darkslategrey:2f4f4f,darkturquoise:00ced1,darkviolet:9400d3,deeppink:ff1493,deepskyblue:00bfff,dimgray:696969,dimgrey:696969,dodgerblue:1e90ff,firebrick:b22222,floralwhite:fffaf0,forestgreen:228b22,fuchsia:ff00ff,gainsboro:dcdcdc,ghostwhite:f8f8ff,gold:ffd700,goldenrod:daa520,gray:808080,green:008000,greenyellow:adff2f,grey:808080,honeydew:f0fff0,hotpink:ff69b4,indianred:cd5c5c,indigo:4b0082,ivory:fffff0,khaki:f0e68c,lavender:e6e6fa,lavenderblush:fff0f5,lawngreen:7cfc00,lemonchiffon:fffacd,lightblue:add8e6,lightcoral:f08080,lightcyan:e0ffff,lightgoldenrodyellow:fafad2,lightgray:d3d3d3,lightgreen:90ee90,lightgrey:d3d3d3,lightpink:ffb6c1,lightsalmon:ffa07a,lightseagreen:20b2aa,lightskyblue:87cefa,lightslategray:778899,lightslategrey:778899,lightsteelblue:b0c4de,lightyellow:ffffe0,lime:00ff00,limegreen:32cd32,linen:faf0e6,magenta:ff00ff,maroon:800000,mediumaquamarine:66cdaa,mediumblue:0000cd,mediumorchid:ba55d3,mediumpurple:9370db,mediumseagreen:3cb371,mediumslateblue:7b68ee,mediumspringgreen:00fa9a,mediumturquoise:48d1cc,mediumvioletred:c71585,midnightblue:191970,mintcream:f5fffa,mistyrose:ffe4e1,moccasin:ffe4b5,navajowhite:ffdead,navy:000080,oldlace:fdf5e6,olive:808000,olivedrab:6b8e23,orange:ffa500,orangered:ff4500,orchid:da70d6,palegoldenrod:eee8aa,palegreen:98fb98,paleturquoise:afeeee,palevioletred:db7093,papayawhip:ffefd5,peachpuff:ffdab9,peru:cd853f,pink:ffc0cb,plum:dda0dd,powderblue:b0e0e6,purple:800080,rebeccapurple:663399,red:ff0000,rosybrown:bc8f8f,royalblue:4169e1,saddlebrown:8b4513,salmon:fa8072,sandybrown:f4a460,seagreen:2e8b57,seashell:fff5ee,sienna:a0522d,silver:c0c0c0,skyblue:87ceeb,slateblue:6a5acd,slategray:708090,slategrey:708090,snow:fffafa,springgreen:00ff7f,steelblue:4682b4,tan:d2b48c,teal:008080,thistle:d8bfd8,tomato:ff6347,turquoise:40e0d0,violet:ee82ee,wheat:f5deb3,white:ffffff,whitesmoke:f5f5f5,yellow:ffff00,yellowgreen:9acd32';
    var named = null;
    function clamp(v, a, b) { return v < a ? a : v > b ? b : v; }
    function num(s, scale) { s = String(s).trim(); var p = /%$/.test(s); var v = parseFloat(s); if (isNaN(v)) return NaN; return p ? v * scale / 100 : v; }
    function hue(h, m1, m2) { h = ((h % 1) + 1) % 1; return h * 6 < 1 ? m1 + (m2 - m1) * h * 6 : h * 2 < 1 ? m2 : h * 3 < 2 ? m1 + (m2 - m1) * (2 / 3 - h) * 6 : m1; }
    /* [r, g, b, a(0-1)] or null */
    function parseColor(s) {
      s = String(s).trim().toLowerCase();
      var m, r;
      if (s === 'transparent') return [0, 0, 0, 0];
      if (s[0] === '#') {
        var h = s.slice(1);
        if (!/^[0-9a-f]+$/.test(h)) return null;
        if (h.length === 3 || h.length === 4) h = h.replace(/./g, '$&$&');
        if (h.length !== 6 && h.length !== 8) return null;
        return [parseInt(h.slice(0, 2), 16), parseInt(h.slice(2, 4), 16), parseInt(h.slice(4, 6), 16), h.length === 8 ? parseInt(h.slice(6), 16) / 255 : 1];
      }
      if ((m = /^(rgba?|hsla?)\(\s*([^)]*)\)$/.exec(s))) {
        var parts = m[2].split(/\s*[,\/]\s*|\s+/).filter(function (x) { return x !== ''; });
        if (parts.length < 3) return null;
        var a = parts.length > 3 ? num(parts[3], 1) : 1;
        if (m[1][0] === 'r') {
          r = [num(parts[0], 255), num(parts[1], 255), num(parts[2], 255)];
          if (r.some(isNaN) || isNaN(a)) return null;
          return [Math.round(clamp(r[0], 0, 255)), Math.round(clamp(r[1], 0, 255)), Math.round(clamp(r[2], 0, 255)), clamp(a, 0, 1)];
        }
        var hh = parseFloat(parts[0]) / 360, ss = num(parts[1], 1), ll = num(parts[2], 1);
        if (/%$/.test(parts[1])) ss = parseFloat(parts[1]) / 100;
        if (/%$/.test(parts[2])) ll = parseFloat(parts[2]) / 100;
        if (isNaN(hh) || isNaN(ss) || isNaN(ll) || isNaN(a)) return null;
        ss = clamp(ss, 0, 1); ll = clamp(ll, 0, 1);
        var m2 = ll <= 0.5 ? ll * (ss + 1) : ll + ss - ll * ss, m1 = ll * 2 - m2;
        return [Math.round(hue(hh + 1 / 3, m1, m2) * 255), Math.round(hue(hh, m1, m2) * 255), Math.round(hue(hh - 1 / 3, m1, m2) * 255), clamp(a, 0, 1)];
      }
      if (!named) { named = {}; NAMED.split(',').forEach(function (kv) { var p = kv.split(':'); named[p[0]] = p[1]; }); }
      if (named[s]) return parseColor('#' + named[s]);
      return null;
    }
    function hex2(n) { return (n < 16 ? '0' : '') + n.toString(16); }
    function colorText(c) { return c[3] >= 1 ? '#' + hex2(c[0]) + hex2(c[1]) + hex2(c[2]) : 'rgba(' + c[0] + ', ' + c[1] + ', ' + c[2] + ', ' + (+c[3].toFixed(3)) + ')'; }

    /* gradients and patterns: objects pages can keep; they paint as one colour */
    function CanvasGradient() { this._stops = []; }
    CanvasGradient.prototype.addColorStop = function (o, color) {
      o = +o;
      if (!(o >= 0 && o <= 1)) throw win.__nsDOMErr ? win.__nsDOMErr('IndexSizeError') : new RangeError('offset');
      var c = parseColor(color);
      if (!c) throw new SyntaxError('bad colour ' + color);
      this._stops.push([o, c]);
    };
    CanvasGradient.prototype._color = function () {
      var s = this._stops;
      if (!s.length) return [0, 0, 0, 0];
      if (s.length === 1) return s[0][1];
      var a = s[0][1], b = s[s.length - 1][1];
      return [Math.round((a[0] + b[0]) / 2), Math.round((a[1] + b[1]) / 2), Math.round((a[2] + b[2]) / 2), (a[3] + b[3]) / 2];
    };
    function CanvasPattern() {}
    CanvasPattern.prototype.setTransform = function () {};
    CanvasPattern.prototype._color = function () { return [128, 128, 128, 1]; };
    /* the binding's are empty stubs: these replace them */
    force(win, 'CanvasGradient', CanvasGradient);
    force(win, 'CanvasPattern', CanvasPattern);

    function TextMetrics() {}
    force(win, 'TextMetrics', TextMetrics);

    var FAM = { 'sans-serif': 0, serif: 1, monospace: 2, cursive: 3, fantasy: 4 };
    function parseFont(f) {
      var m = /^\s*((?:(?:normal|italic|oblique|small-caps|bold|bolder|lighter|[1-9]00|ultra-condensed|extra-condensed|condensed|semi-condensed|semi-expanded|expanded|extra-expanded|ultra-expanded)\s+)*)([\d.]+)(px|pt|em|rem|%|pc|in|cm|mm)(?:\s*\/\s*[^\s]+)?\s+(.+?)\s*$/i.exec(String(f));
      if (!m) return null;
      var pre = m[1].toLowerCase(), size = parseFloat(m[2]), u = m[3].toLowerCase();
      var px = u === 'px' ? size : u === 'pt' ? size * 4 / 3 : u === 'em' || u === 'rem' ? size * 16 : u === '%' ? size * 0.16 : u === 'pc' ? size * 16 : u === 'in' ? size * 96 : u === 'cm' ? size * 96 / 2.54 : size * 96 / 25.4;
      var w = /bold|bolder/.test(pre) ? 700 : /lighter/.test(pre) ? 300 : (+(/[1-9]00/.exec(pre) || [400])[0]);
      var fam = 0, fl = m[4].split(',');
      for (var i = 0; i < fl.length; i++) {
        var n = fl[i].trim().replace(/^["']|["']$/g, '').toLowerCase();
        if (n in FAM) { fam = FAM[n]; break; }
        if (/mono|courier|consol/.test(n)) { fam = 2; break; }
        if (/times|georgia|serif$|garamond|palatino/.test(n) && !/sans/.test(n)) { fam = 1; break; }
      }
      return { px: px, weight: w, italic: /italic|oblique/.test(pre), family: fam, text: (pre ? pre.trim().replace(/\s+/g, ' ') + ' ' : '') + (+px.toFixed(2)) + 'px ' + m[4].trim() };
    }

    function defaults() {
      return { fill: [0, 0, 0, 1], fillSrc: '#000000', stroke: [0, 0, 0, 1], strokeSrc: '#000000', lineWidth: 1, lineCap: 'butt', lineJoin: 'miter',
        miterLimit: 10, alpha: 1, comp: 'source-over', font: parseFont('10px sans-serif'), textAlign: 'start', textBaseline: 'alphabetic',
        direction: 'ltr', dash: [], dashOffset: 0, shadowBlur: 0, shadowColor: 'rgba(0, 0, 0, 0)', shadowOffsetX: 0, shadowOffsetY: 0,
        smoothing: true, smoothingQuality: 'low', filter: 'none', letterSpacing: '0px', wordSpacing: '0px', fontKerning: 'auto', fontStretch: 'normal',
        fontVariantCaps: 'normal', textRendering: 'auto',
        m: [1, 0, 0, 1, 0, 0], clip: null };
    }
    function st(ctx) {
      var s = ctx.__cvs;
      if (!s) { s = defaults(); Object.defineProperty(ctx, '__cvs', { value: s, writable: true, configurable: true }); Object.defineProperty(ctx, '__cvstack', { value: [], writable: true, configurable: true }); Object.defineProperty(ctx, '__cvpath', { value: new Path2D(), writable: true, configurable: true }); }
      return s;
    }
    function copyState(s) { var o = {}; for (var k in s) o[k] = s[k]; o.m = s.m.slice(); o.dash = s.dash.slice(); o.clip = s.clip ? s.clip.slice() : null; return o; }

    /* ---- Path2D: subpaths of points in canvas pixels ---- */
    function Path2D(src) {
      this._sp = []; this._cur = null;
      if (src instanceof Path2D) { this._sp = src._sp.map(function (p) { var q = p.slice(); q.closed = p.closed; return q; }); }
      else if (typeof src === 'string') parseSvgPath(this, src);
    }
    /* points go in already transformed: the context passes its matrix */
    function tx(m, x, y) { return [m[0] * x + m[2] * y + m[4], m[1] * x + m[3] * y + m[5]]; }
    var IDM = [1, 0, 0, 1, 0, 0];
    function pm(p) { return p._m || IDM; }
    function ensure(p, m, x, y) { if (!p._cur) { p._cur = [tx(m, x, y)]; p._sp.push(p._cur); p._last = [x, y]; } }
    function segs(r) { return clamp(Math.ceil(Math.sqrt(Math.abs(r)) * 3), 4, 128); }
    var PP = {
      moveTo: function (x, y) { x = +x; y = +y; if (!isFinite(x) || !isFinite(y)) return; this._cur = [tx(pm(this), x, y)]; this._sp.push(this._cur); this._last = [x, y]; this._start = [x, y]; },
      lineTo: function (x, y) { x = +x; y = +y; if (!isFinite(x) || !isFinite(y)) return; if (!this._cur) return this.moveTo(x, y); this._cur.push(tx(pm(this), x, y)); this._last = [x, y]; },
      closePath: function () { if (this._cur) { this._cur.closed = true; var s = this._start || this._last; this._cur = null; if (s) this.moveTo(s[0], s[1]); } },
      quadraticCurveTo: function (cx, cy, x, y) {
        ensure(this, pm(this), cx, cy); var l = this._last, n = segs(Math.abs(x - l[0]) + Math.abs(y - l[1]) + Math.abs(cx - l[0]) + Math.abs(cy - l[1]));
        for (var i = 1; i <= n; i++) { var t = i / n, u = 1 - t; this._cur.push(tx(pm(this), u * u * l[0] + 2 * u * t * cx + t * t * x, u * u * l[1] + 2 * u * t * cy + t * t * y)); }
        this._last = [+x, +y];
      },
      bezierCurveTo: function (c1x, c1y, c2x, c2y, x, y) {
        ensure(this, pm(this), c1x, c1y); var l = this._last, n = segs(Math.abs(c1x - l[0]) + Math.abs(c1y - l[1]) + Math.abs(c2x - c1x) + Math.abs(c2y - c1y) + Math.abs(x - c2x) + Math.abs(y - c2y));
        for (var i = 1; i <= n; i++) { var t = i / n, u = 1 - t; this._cur.push(tx(pm(this), u * u * u * l[0] + 3 * u * u * t * c1x + 3 * u * t * t * c2x + t * t * t * x, u * u * u * l[1] + 3 * u * u * t * c1y + 3 * u * t * t * c2y + t * t * t * y)); }
        this._last = [+x, +y];
      },
      ellipse: function (x, y, rx, ry, rot, a0, a1, ccw) {
        x = +x; y = +y; rx = +rx; ry = +ry; rot = +rot || 0; a0 = +a0; a1 = +a1;
        if (![x, y, rx, ry, a0, a1].every(isFinite)) return;
        if (rx < 0 || ry < 0) throw win.__nsDOMErr ? win.__nsDOMErr('IndexSizeError') : new RangeError('radius');
        var tau = Math.PI * 2, sweep;
        if (!ccw) { sweep = a1 - a0; if (sweep >= tau) sweep = tau; else { sweep = ((sweep % tau) + tau) % tau; } }
        else { sweep = a1 - a0; if (sweep <= -tau) sweep = -tau; else { sweep = -((((a0 - a1) % tau) + tau) % tau); } }
        var m = pm(this), sc = Math.sqrt(Math.abs(m[0] * m[3] - m[1] * m[2])) || 1;
        var n = clamp(Math.ceil(Math.abs(sweep) * Math.max(rx, ry) * sc / 3), 4, 256), cr = Math.cos(rot), sr = Math.sin(rot);
        for (var i = 0; i <= n; i++) {
          var a = a0 + sweep * i / n, ex = rx * Math.cos(a), ey = ry * Math.sin(a), px = x + ex * cr - ey * sr, py = y + ex * sr + ey * cr;
          if (i === 0 && !this._cur) this.moveTo(px, py); else this.lineTo(px, py);
        }
      },
      arc: function (x, y, r, a0, a1, ccw) { this.ellipse(x, y, r, r, 0, a0, a1, ccw); },
      arcTo: function (x1, y1, x2, y2, r) {
        x1 = +x1; y1 = +y1; x2 = +x2; y2 = +y2; r = +r;
        ensure(this, pm(this), x1, y1);
        var l = this._last, x0 = l[0], y0 = l[1];
        var v1x = x0 - x1, v1y = y0 - y1, v2x = x2 - x1, v2y = y2 - y1, l1 = Math.hypot(v1x, v1y), l2 = Math.hypot(v2x, v2y);
        var cross = v1x * v2y - v1y * v2x;
        if (!r || !l1 || !l2 || Math.abs(cross) < 1e-9) return this.lineTo(x1, y1);
        var ang = Math.acos(clamp((v1x * v2x + v1y * v2y) / (l1 * l2), -1, 1)), d = r / Math.tan(ang / 2);
        var t1x = x1 + v1x / l1 * d, t1y = y1 + v1y / l1 * d, t2x = x1 + v2x / l2 * d, t2y = y1 + v2y / l2 * d;
        var bx = v1x / l1 + v2x / l2, by = v1y / l1 + v2y / l2, bl = Math.hypot(bx, by), dc = r / Math.sin(ang / 2);
        var cx = x1 + bx / bl * dc, cy = y1 + by / bl * dc;
        this.lineTo(t1x, t1y);
        this.ellipse(cx, cy, r, r, 0, Math.atan2(t1y - cy, t1x - cx), Math.atan2(t2y - cy, t2x - cx), cross > 0);
      },
      rect: function (x, y, w, h) { x = +x; y = +y; w = +w; h = +h; if (![x, y, w, h].every(isFinite)) return; this.moveTo(x, y); this.lineTo(x + w, y); this.lineTo(x + w, y + h); this.lineTo(x, y + h); this.closePath(); },
      roundRect: function (x, y, w, h, radii) {
        x = +x; y = +y; w = +w; h = +h;
        var r = radii === undefined ? [0] : Array.isArray(radii) ? radii : [radii];
        r = r.map(function (v) { return typeof v === 'object' && v ? +v.x || 0 : +v || 0; });
        var tl = r[0] || 0, tr = r.length > 1 ? r[1] : tl, br = r.length > 2 ? r[2] : tl, bl = r.length > 3 ? r[3] : tr;
        if (r.length === 2) { br = tl; bl = tr; } if (r.length === 3) { bl = tr; }
        var k = Math.min(1, Math.abs(w) / ((tl + tr) || 1), Math.abs(w) / ((bl + br) || 1), Math.abs(h) / ((tl + bl) || 1), Math.abs(h) / ((tr + br) || 1));
        tl *= k; tr *= k; br *= k; bl *= k;
        this.moveTo(x + tl, y); this.lineTo(x + w - tr, y);
        if (tr) this.ellipse(x + w - tr, y + tr, tr, tr, 0, -Math.PI / 2, 0); this.lineTo(x + w, y + h - br);
        if (br) this.ellipse(x + w - br, y + h - br, br, br, 0, 0, Math.PI / 2); this.lineTo(x + bl, y + h);
        if (bl) this.ellipse(x + bl, y + h - bl, bl, bl, 0, Math.PI / 2, Math.PI); this.lineTo(x, y + tl);
        if (tl) this.ellipse(x + tl, y + tl, tl, tl, 0, Math.PI, Math.PI * 1.5);
        this.closePath();
      },
      addPath: function (p, mtx) {
        if (!(p instanceof Path2D)) return;
        var m = mtx ? [mtx.a !== undefined ? mtx.a : 1, mtx.b || 0, mtx.c || 0, mtx.d !== undefined ? mtx.d : 1, mtx.e || 0, mtx.f || 0] : null;
        var self = this;
        p._sp.forEach(function (sp) { var q = sp.map(function (pt) { return m ? tx(m, pt[0], pt[1]) : pt.slice(); }); q.closed = sp.closed; self._sp.push(q); });
        this._cur = null;
      }
    };
    Object.keys(PP).forEach(function (k) { Path2D.prototype[k] = PP[k]; });
    function parseSvgPath(p, d) {
      var toks = String(d).match(/[a-df-z]|[-+]?(?:\d*\.\d+|\d+\.?)(?:e[-+]?\d+)?/gi) || [], i = 0, cmd = '', x = 0, y = 0, sx = 0, sy = 0, lc = null;
      function n() { return +toks[i++]; }
      while (i < toks.length) {
        if (/[a-z]/i.test(toks[i])) cmd = toks[i++];
        var rel = cmd === cmd.toLowerCase(), C = cmd.toUpperCase(), ox = rel ? x : 0, oy = rel ? y : 0;
        if (C === 'M') { x = ox + n(); y = oy + n(); p.moveTo(x, y); sx = x; sy = y; cmd = rel ? 'l' : 'L'; }
        else if (C === 'L') { x = ox + n(); y = oy + n(); p.lineTo(x, y); }
        else if (C === 'H') { x = ox + n(); p.lineTo(x, y); }
        else if (C === 'V') { y = oy + n(); p.lineTo(x, y); }
        else if (C === 'C') { var a = ox + n(), b = oy + n(), c = ox + n(), e = oy + n(); x = ox + n(); y = oy + n(); p.bezierCurveTo(a, b, c, e, x, y); lc = [c, e]; continue; }
        else if (C === 'S') { var c2 = ox + n(), e2 = oy + n(), r1 = lc ? [2 * x - lc[0], 2 * y - lc[1]] : [x, y]; x = ox + n(); y = oy + n(); p.bezierCurveTo(r1[0], r1[1], c2, e2, x, y); lc = [c2, e2]; continue; }
        else if (C === 'Q') { var qa = ox + n(), qb = oy + n(); x = ox + n(); y = oy + n(); p.quadraticCurveTo(qa, qb, x, y); }
        else if (C === 'T') { x = ox + n(); y = oy + n(); p.lineTo(x, y); }
        else if (C === 'A') { n(); n(); n(); n(); n(); x = ox + n(); y = oy + n(); p.lineTo(x, y); }
        else if (C === 'Z') { p.closePath(); x = sx; y = sy; }
        else { i++; }
        lc = null;
      }
    }
    force(win, 'Path2D', Path2D);

    /* ---- geometry: polygons for the native filler ---- */
    function polysOf(sp, all) {
      var out = [];
      sp.forEach(function (p) { if (p.length >= (all ? 3 : 2)) { out.push(p.length); for (var i = 0; i < p.length; i++) out.push(p[i][0], p[i][1]); } });
      return out;
    }
    function pushPoly(out, pts) {
      /* consistent winding, so overlapping stroke pieces add up (nonzero) */
      var a = 0, n = pts.length / 2, i;
      for (i = 0; i < n; i++) { var j = (i + 1) % n; a += pts[i * 2] * pts[j * 2 + 1] - pts[j * 2] * pts[i * 2 + 1]; }
      out.push(n);
      if (a >= 0) { for (i = 0; i < pts.length; i++) out.push(pts[i]); }
      else { for (i = n - 1; i >= 0; i--) out.push(pts[i * 2], pts[i * 2 + 1]); }
    }
    function circle(out, x, y, r) { var n = clamp(Math.ceil(r * 2), 6, 48), p = []; for (var i = 0; i < n; i++) { var a = i * Math.PI * 2 / n; p.push(x + r * Math.cos(a), y + r * Math.sin(a)); } pushPoly(out, p); }
    function strokePolys(sp, s) {
      var m = s.m, sc = Math.sqrt(Math.abs(m[0] * m[3] - m[1] * m[2])) || 1, hw = Math.max(s.lineWidth * sc, 0.6) / 2, out = [];
      sp.forEach(function (p) {
        var pts = [], i;
        for (i = 0; i < p.length; i++) if (!i || p[i][0] !== p[i - 1][0] || p[i][1] !== p[i - 1][1]) pts.push(p[i]);
        var closed = p.closed && pts.length > 2;
        if (closed && pts[0][0] === pts[pts.length - 1][0] && pts[0][1] === pts[pts.length - 1][1]) pts.pop();
        if (pts.length === 1) { if (s.lineCap === 'round') circle(out, pts[0][0], pts[0][1], hw); else if (s.lineCap === 'square') pushPoly(out, [pts[0][0] - hw, pts[0][1] - hw, pts[0][0] + hw, pts[0][1] - hw, pts[0][0] + hw, pts[0][1] + hw, pts[0][0] - hw, pts[0][1] + hw]); return; }
        var nseg = closed ? pts.length : pts.length - 1, dirs = [];
        for (i = 0; i < nseg; i++) {
          var a = pts[i], b = pts[(i + 1) % pts.length], dx = b[0] - a[0], dy = b[1] - a[1], l = Math.hypot(dx, dy) || 1, ux = dx / l, uy = dy / l, nx = -uy * hw, ny = ux * hw;
          var ax = a[0], ay = a[1], bx = b[0], by = b[1];
          if (!closed && s.lineCap === 'square') { if (i === 0) { ax -= ux * hw; ay -= uy * hw; } if (i === nseg - 1) { bx += ux * hw; by += uy * hw; } }
          pushPoly(out, [ax + nx, ay + ny, bx + nx, by + ny, bx - nx, by - ny, ax - nx, ay - ny]);
          dirs.push([nx, ny, ux, uy]);
        }
        /* joins */
        for (i = closed ? 0 : 1; i < (closed ? nseg : nseg); i++) {
          var p0 = pts[i], d0 = dirs[(i - 1 + nseg) % nseg], d1 = dirs[i];
          if (s.lineJoin === 'round') { circle(out, p0[0], p0[1], hw); continue; }
          var cr = d0[2] * d1[3] - d0[3] * d1[2], sg = cr > 0 ? -1 : 1;
          var e0x = p0[0] + d0[0] * sg, e0y = p0[1] + d0[1] * sg, e1x = p0[0] + d1[0] * sg, e1y = p0[1] + d1[1] * sg;
          var join = [p0[0], p0[1], e0x, e0y];
          if (s.lineJoin === 'miter') {
            var cosT = clamp(d0[2] * d1[2] + d0[3] * d1[3], -1, 1), ml = 1 / Math.sqrt((1 + cosT) / 2 || 1e-9);
            if (ml <= s.miterLimit) { var mx = (d0[0] + d1[0]) * sg, my = (d0[1] + d1[1]) * sg, mlen = Math.hypot(mx, my) || 1; join.push(p0[0] + mx / mlen * hw * ml, p0[1] + my / mlen * hw * ml); }
          }
          join.push(e1x, e1y);
          pushPoly(out, join);
        }
        if (!closed && s.lineCap === 'round') { circle(out, pts[0][0], pts[0][1], hw); circle(out, pts[pts.length - 1][0], pts[pts.length - 1][1], hw); }
      });
      return out;
    }
    function dashed(sp, s) {
      var d = s.dash; if (!d.length) return sp;
      var m = s.m, sc = Math.sqrt(Math.abs(m[0] * m[3] - m[1] * m[2])) || 1, out = [];
      sp.forEach(function (p) {
        var pts = p.slice(); if (p.closed && pts.length > 2) pts.push(pts[0]);
        var di = 0, left = d[0] * sc, on = true, off = (s.dashOffset * sc) % (d.reduce(function (a, b) { return a + b; }, 0) * sc || 1), cur = null;
        while (off > 0) { var k = Math.min(off, left); off -= k; left -= k; if (left <= 0) { di = (di + 1) % d.length; left = d[di] * sc; on = !on; } }
        for (var i = 1; i < pts.length; i++) {
          var a = pts[i - 1], b = pts[i], L = Math.hypot(b[0] - a[0], b[1] - a[1]), t = 0;
          while (t < L) {
            var step = Math.min(left, L - t), x0 = a[0] + (b[0] - a[0]) * t / L, y0 = a[1] + (b[1] - a[1]) * t / L, t1 = t + step, x1 = a[0] + (b[0] - a[0]) * t1 / L, y1 = a[1] + (b[1] - a[1]) * t1 / L;
            if (on) { if (!cur) { cur = [[x0, y0]]; out.push(cur); } cur.push([x1, y1]); } else cur = null;
            t = t1; left -= step;
            if (left <= 1e-9) { di = (di + 1) % d.length; left = d[di] * sc || 1; on = !on; if (!on) cur = null; }
          }
        }
      });
      return out;
    }
    function paint(s, which) { var c = s[which]; return c && c._color ? c._color() : c; }
    function mode(s) { return s.comp === 'destination-out' ? 1 : s.comp === 'copy' ? 2 : 0; }
    function clipArgs(s) { return s.clip || [-1e9, -1e9, 1e9, 1e9]; }
    function fillPolys(ctx, polys, color, evenodd) {
      var s = st(ctx), c = clipArgs(s);
      if (!polys.length || !color || color[3] <= 0) return;
      win.__nscv_fill(ctx.canvas, polys, color[0], color[1], color[2], color[3] * s.alpha, !!evenodd, mode(s), c[0], c[1], c[2], c[3]);
    }
    function pathArg(ctx, a) { return a instanceof Path2D ? a : ctx.__cvpath; }
    function ruleArg(a, b) { return (a instanceof Path2D ? b : a) === 'evenodd'; }

    var M = {
      save: function () { var s = st(this); this.__cvstack.push(copyState(s)); },
      restore: function () { st(this); if (this.__cvstack.length) this.__cvs = this.__cvstack.pop(); },
      reset: function () { this.__cvs = defaults(); this.__cvstack = []; this.__cvpath = new Path2D(); this.clearRect(0, 0, this.canvas.width, this.canvas.height); },
      isContextLost: function () { return false; },
      getContextAttributes: function () { return { alpha: true, colorSpace: 'srgb', desynchronized: false, willReadFrequently: false }; },
      scale: function (x, y) { var m = st(this).m; x = +x; y = +y; if (!isFinite(x) || !isFinite(y)) return; m[0] *= x; m[1] *= x; m[2] *= y; m[3] *= y; },
      rotate: function (a) { a = +a; if (!isFinite(a)) return; var m = st(this).m, c = Math.cos(a), s = Math.sin(a), a0 = m[0], b0 = m[1], c0 = m[2], d0 = m[3]; m[0] = a0 * c + c0 * s; m[1] = b0 * c + d0 * s; m[2] = c0 * c - a0 * s; m[3] = d0 * c - b0 * s; },
      translate: function (x, y) { x = +x; y = +y; if (!isFinite(x) || !isFinite(y)) return; var m = st(this).m; m[4] += m[0] * x + m[2] * y; m[5] += m[1] * x + m[3] * y; },
      transform: function (a, b, c, d, e, f) { var m = st(this).m, n = [m[0] * a + m[2] * b, m[1] * a + m[3] * b, m[0] * c + m[2] * d, m[1] * c + m[3] * d, m[0] * e + m[2] * f + m[4], m[1] * e + m[3] * f + m[5]]; if (n.every(isFinite)) st(this).m = n; },
      setTransform: function (a, b, c, d, e, f) {
        if (a && typeof a === 'object') { var o = a; a = o.a !== undefined ? o.a : (o.m11 !== undefined ? o.m11 : 1); b = o.b || o.m12 || 0; c = o.c || o.m21 || 0; d = o.d !== undefined ? o.d : (o.m22 !== undefined ? o.m22 : 1); e = o.e || o.m41 || 0; f = o.f || o.m42 || 0; }
        else if (arguments.length === 0) { a = 1; b = 0; c = 0; d = 1; e = 0; f = 0; }
        var n = [+a, +b, +c, +d, +e, +f]; if (n.every(isFinite)) st(this).m = n;
      },
      resetTransform: function () { st(this).m = [1, 0, 0, 1, 0, 0]; },
      getTransform: function () { var m = st(this).m; return win.DOMMatrix ? new win.DOMMatrix(m.slice()) : { a: m[0], b: m[1], c: m[2], d: m[3], e: m[4], f: m[5], is2D: true, isIdentity: m.join() === '1,0,0,1,0,0' }; },
      beginPath: function () { st(this); this.__cvpath = new Path2D(); },
      fill: function (a, b) { var s = st(this), p = pathArg(this, a); fillPolys(this, polysOf(p._sp, true), paint(s, 'fill'), ruleArg(a, b)); },
      stroke: function (a) { var s = st(this), p = pathArg(this, a); if (s.lineWidth > 0) fillPolys(this, strokePolys(dashed(p._sp, s), s), paint(s, 'stroke'), false); },
      clip: function (a, b) {
        var s = st(this), p = pathArg(this, a), x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
        p._sp.forEach(function (sp) { sp.forEach(function (pt) { if (pt[0] < x0) x0 = pt[0]; if (pt[1] < y0) y0 = pt[1]; if (pt[0] > x1) x1 = pt[0]; if (pt[1] > y1) y1 = pt[1]; }); });
        if (x0 > x1) { x0 = y0 = x1 = y1 = 0; }
        var c = s.clip; s.clip = c ? [Math.max(c[0], x0), Math.max(c[1], y0), Math.min(c[2], x1), Math.min(c[3], y1)] : [x0, y0, x1, y1];
      },
      fillRect: function (x, y, w, h) { var s = st(this), p = new Path2D(); p._m = s.m; p.rect(x, y, w, h); fillPolys(this, polysOf(p._sp, true), paint(s, 'fill'), false); },
      strokeRect: function (x, y, w, h) { var s = st(this), p = new Path2D(); p._m = s.m; p.rect(x, y, w, h); if (s.lineWidth > 0) fillPolys(this, strokePolys(p._sp, s), paint(s, 'stroke'), false); },
      clearRect: function (x, y, w, h) { var s = st(this), p = new Path2D(), c = clipArgs(s); p._m = s.m; p.rect(x, y, w, h); var pl = polysOf(p._sp, true); if (pl.length) win.__nscv_fill(this.canvas, pl, 0, 0, 0, 1, false, 1, c[0], c[1], c[2], c[3]); },
      isPointInPath: function (a, b, c, d) {
        var p = a instanceof Path2D ? a : this.__cvpath || new Path2D(), x = a instanceof Path2D ? b : a, y = a instanceof Path2D ? c : b, eo = (a instanceof Path2D ? d : c) === 'evenodd', w = 0, cnt = 0;
        (p._sp || []).forEach(function (sp) { for (var i = 0, j = sp.length - 1; i < sp.length; j = i++) { var xi = sp[i][0], yi = sp[i][1], xj = sp[j][0], yj = sp[j][1]; if ((yi > y) !== (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) { cnt++; w += yj > yi ? 1 : -1; } } });
        return eo ? (cnt & 1) === 1 : w !== 0;
      },
      isPointInStroke: function () { return false; },
      createLinearGradient: function () { return new CanvasGradient(); },
      createRadialGradient: function () { return new CanvasGradient(); },
      createConicGradient: function () { return new CanvasGradient(); },
      createPattern: function () { return new CanvasPattern(); },
      setLineDash: function (d) { if (!d || typeof d.length !== 'number') return; var a = Array.prototype.map.call(d, Number); if (a.some(function (v) { return !isFinite(v) || v < 0; })) return; if (a.length & 1) a = a.concat(a); st(this).dash = a; },
      getLineDash: function () { return st(this).dash.slice(); },
      measureText: function (t) {
        var f = st(this).font, w = win.__nscv_measure(String(t), f.px, f.weight, f.italic, f.family), mt = new TextMetrics();
        var asc = f.px * 0.8, dsc = f.px * 0.2, al = st(this).textAlign, left = al === 'center' ? w / 2 : al === 'right' || al === 'end' ? w : 0;
        mt.width = w; mt.actualBoundingBoxLeft = left; mt.actualBoundingBoxRight = w - left; mt.actualBoundingBoxAscent = asc * 0.9; mt.actualBoundingBoxDescent = /[gjpqy,;]/.test(t) ? dsc : 0;
        mt.fontBoundingBoxAscent = asc * 1.1; mt.fontBoundingBoxDescent = dsc * 1.3; mt.emHeightAscent = asc; mt.emHeightDescent = dsc;
        mt.hangingBaseline = asc * 0.8; mt.alphabeticBaseline = 0; mt.ideographicBaseline = -dsc;
        return mt;
      },
      fillText: function (t, x, y, maxw) { drawText(this, t, x, y, maxw, 'fill'); },
      strokeText: function (t, x, y, maxw) { drawText(this, t, x, y, maxw, 'stroke'); },
      drawImage: function (img) {
        var s = st(this), a = arguments, sx = 0, sy = 0, sw, sh, dx, dy, dw, dh;
        if (!img) throw new TypeError('drawImage: no image');
        var iw = img.naturalWidth || img.videoWidth || img.width || 0, ih = img.naturalHeight || img.videoHeight || img.height || 0;
        if (a.length >= 9) { sx = +a[1]; sy = +a[2]; sw = +a[3]; sh = +a[4]; dx = +a[5]; dy = +a[6]; dw = +a[7]; dh = +a[8]; }
        else { sw = iw; sh = ih; dx = +a[1]; dy = +a[2]; dw = a.length >= 5 ? +a[3] : iw; dh = a.length >= 5 ? +a[4] : ih; }
        if (![sx, sy, sw, sh, dx, dy, dw, dh].every(isFinite) || !sw || !sh || !dw || !dh) return;
        if (img.__nsImageBitmapSource) img = img.__nsImageBitmapSource;
        var m = s.m, p0 = tx(m, dx, dy), p1 = tx(m, dx + dw, dy + dh), c = clipArgs(s);
        var X = Math.min(p0[0], p1[0]), Y = Math.min(p0[1], p1[1]), W = Math.abs(p1[0] - p0[0]), H = Math.abs(p1[1] - p0[1]);
        try {
          if (win.__nscv_image(this.canvas, img, sx, sy, sw, sh, X, Y, W, H, s.alpha, mode(s), c[0], c[1], c[2], c[3]) === false && looseImg && looseImg.has(img))
            win.__nscv_image(this.canvas, looseImg.get(img), sx, sy, sw, sh, X, Y, W, H, s.alpha, mode(s), c[0], c[1], c[2], c[3]);
        } catch (e) { /* not drawable */ }
      }
    };
    function drawText(ctx, t, x, y, maxw, which) {
      var s = st(ctx), f = s.font, col = paint(s, which), c = clipArgs(s);
      t = String(t).replace(/[\t\n\f\r]/g, ' ');
      x = +x; y = +y; if (!isFinite(x) || !isFinite(y) || !t || !col) return;
      var m = s.m, sc = Math.sqrt(Math.abs(m[0] * m[3] - m[1] * m[2])) || 1, px = f.px * sc;
      var w = win.__nscv_measure(t, px, f.weight, f.italic, f.family);
      if (maxw !== undefined && isFinite(+maxw) && w > maxw * sc && w > 0) { px = px * maxw * sc / w; w = maxw * sc; }
      var p = tx(m, x, y), al = s.textAlign, rtl = s.direction === 'rtl';
      if (al === 'center') p[0] -= w / 2; else if (al === 'right' || (al === 'end' && !rtl) || (al === 'start' && rtl)) p[0] -= w;
      var bl = s.textBaseline;
      if (bl === 'top' || bl === 'hanging') p[1] += px * 0.8; else if (bl === 'middle') p[1] += px * 0.3; else if (bl === 'bottom' || bl === 'ideographic') p[1] -= px * 0.2;
      win.__nscv_text(ctx.canvas, t, p[0], p[1], px, f.weight, f.italic, f.family, col[0], col[1], col[2], col[3] * s.alpha, mode(s), c[0], c[1], c[2], c[3]);
    }
    /* the path methods, on the context's current path (transform applied) */
    ['moveTo', 'lineTo', 'closePath', 'quadraticCurveTo', 'bezierCurveTo', 'ellipse', 'arc', 'arcTo', 'rect', 'roundRect'].forEach(function (k) {
      M[k] = function () { var s = st(this), p = this.__cvpath; p._m = s.m; return PP[k].apply(p, arguments); };
    });
    /* the generated binding has empty stubs for these: replace them */
    Object.keys(M).forEach(function (k) { Object.defineProperty(P, k, { value: M[k], writable: true, configurable: true }); });

    function prop(name, get, set) { Object.defineProperty(P, name, { get: function () { return get(st(this)); }, set: function (v) { set(st(this), v); }, configurable: true, enumerable: true }); }
    function styleProp(name, key) {
      prop(name, function (s) { var v = s[key]; return v && v._color ? v : s[key + 'Src']; }, function (s, v) {
        if (v instanceof CanvasGradient || v instanceof CanvasPattern) { s[key] = v; return; }
        var c = parseColor(v); if (c) { s[key] = c; s[key + 'Src'] = colorText(c); }
      });
    }
    styleProp('fillStyle', 'fill'); styleProp('strokeStyle', 'stroke');
    prop('lineWidth', function (s) { return s.lineWidth; }, function (s, v) { v = +v; if (v > 0 && isFinite(v)) s.lineWidth = v; });
    prop('lineCap', function (s) { return s.lineCap; }, function (s, v) { if (/^(butt|round|square)$/.test(v)) s.lineCap = v; });
    prop('lineJoin', function (s) { return s.lineJoin; }, function (s, v) { if (/^(miter|round|bevel)$/.test(v)) s.lineJoin = v; });
    prop('miterLimit', function (s) { return s.miterLimit; }, function (s, v) { v = +v; if (v > 0 && isFinite(v)) s.miterLimit = v; });
    prop('lineDashOffset', function (s) { return s.dashOffset; }, function (s, v) { v = +v; if (isFinite(v)) s.dashOffset = v; });
    prop('globalAlpha', function (s) { return s.alpha; }, function (s, v) { v = +v; if (v >= 0 && v <= 1) s.alpha = v; });
    prop('globalCompositeOperation', function (s) { return s.comp; }, function (s, v) { if (/^(source-over|source-in|source-out|source-atop|destination-over|destination-in|destination-out|destination-atop|lighter|copy|xor|multiply|screen|overlay|darken|lighten|color-dodge|color-burn|hard-light|soft-light|difference|exclusion|hue|saturation|color|luminosity)$/.test(v)) s.comp = v; });
    prop('font', function (s) { return s.font.text; }, function (s, v) { var f = parseFont(v); if (f) s.font = f; });
    prop('textAlign', function (s) { return s.textAlign; }, function (s, v) { if (/^(start|end|left|right|center)$/.test(v)) s.textAlign = v; });
    prop('textBaseline', function (s) { return s.textBaseline; }, function (s, v) { if (/^(top|hanging|middle|alphabetic|ideographic|bottom)$/.test(v)) s.textBaseline = v; });
    prop('direction', function (s) { return s.direction; }, function (s, v) { if (/^(ltr|rtl|inherit)$/.test(v)) s.direction = v; });
    ['shadowBlur', 'shadowOffsetX', 'shadowOffsetY'].forEach(function (k) { prop(k, function (s) { return s[k]; }, function (s, v) { v = +v; if (isFinite(v)) s[k] = v; }); });
    prop('shadowColor', function (s) { return s.shadowColor; }, function (s, v) { var c = parseColor(v); if (c) s.shadowColor = colorText(c); });
    prop('imageSmoothingEnabled', function (s) { return s.smoothing; }, function (s, v) { s.smoothing = !!v; });
    ['imageSmoothingQuality', 'filter', 'letterSpacing', 'wordSpacing', 'fontKerning', 'fontStretch', 'fontVariantCaps', 'textRendering'].forEach(function (k) {
      var key = k === 'imageSmoothingQuality' ? 'smoothingQuality' : k; prop(k, function (s) { return s[key]; }, function (s, v) { s[key] = String(v); });
    });

    /* canvas.toDataURL / toBlob: PNG of the pixels */
    var HC = win.HTMLCanvasElement && win.HTMLCanvasElement.prototype;
    if (HC) {
      Object.defineProperty(HC, 'toDataURL', { value: function () {
        if (!this.width || !this.height) return 'data:,';
        try { this.getContext('2d'); } catch (e) { /* ignore */ }
        return win.__nscv_png(this) || 'data:,';
      }, writable: true, configurable: true });
      Object.defineProperty(HC, 'toBlob', { value: function (cb, type) {
        var u = this.toDataURL(type), self = this;
        setTimeout(function () {
          if (u === 'data:,') { cb.call(self, null); return; }
          var bin = win.atob(u.slice(u.indexOf(',') + 1)), b = new Uint8Array(bin.length);
          for (var i = 0; i < bin.length; i++) b[i] = bin.charCodeAt(i);
          cb.call(self, new win.Blob([b], { type: 'image/png' }));
        }, 0);
      }, writable: true, configurable: true });
      if (typeof HC.captureStream !== 'function') Object.defineProperty(HC, 'captureStream', { value: function () { throw win.__nsDOMErr ? win.__nsDOMErr('NotSupportedError') : new Error('captureStream'); }, writable: true, configurable: true });
    }
  }
  (function () {
    var HC = win.HTMLCanvasElement && win.HTMLCanvasElement.prototype;
    if (HC && typeof HC.getContext === 'function') {
      var gc = HC.getContext;
      Object.defineProperty(HC, 'getContext', { value: function () { cvSetup(); return gc.apply(this, arguments); }, writable: true, configurable: true });
      ['toDataURL', 'toBlob'].forEach(function (k) {
        var w = function () { cvSetup(); var f = HC[k]; if (f === w) return k === 'toDataURL' ? 'data:,' : undefined; return f.apply(this, arguments); };
        Object.defineProperty(HC, k, { value: w, writable: true, configurable: true });
      });
    }
    /* the classes, made on first touch */
    ['Path2D', 'CanvasGradient', 'CanvasPattern', 'TextMetrics'].forEach(function (k) {
      try { Object.defineProperty(win, k, { get: function () { cvSetup(); return Object.getOwnPropertyDescriptor(win, k).get ? undefined : win[k]; }, set: function (v) { Object.defineProperty(win, k, { value: v, writable: true, configurable: true }); }, configurable: true }); } catch (e) { /* ignore */ }
    });
  })();

  /* HTMLDocument: same as Document here */
  if (!('HTMLDocument' in win) && win.Document) def(win, 'HTMLDocument', win.Document);
  /* a change of only the "#fragment" (location.hash, or href/assign/
   * replace to the same document) moves within the page and fires
   * hashchange, rather than loading the page again */
  try {
    (function () {
      var L = win.location, P = Object.getPrototypeOf(L);
      if (!P || typeof L.nsSetURL !== 'function') return;
      function base(h) { var i = h.indexOf('#'); return i < 0 ? h : h.slice(0, i); }
      function fire(o, n) {
        setTimeout(function () {
          var e;
          try { e = new win.HashChangeEvent('hashchange', { oldURL: o, newURL: n }); } catch (x) {
            e = doc.createEvent('Event'); e.initEvent('hashchange', false, false);
            try { Object.defineProperty(e, 'oldURL', { value: o }); Object.defineProperty(e, 'newURL', { value: n }); } catch (y) {}
          }
          try { win.dispatchEvent(e); } catch (x) {}
        }, 0);
      }
      /* true when handled here */
      function sameDoc(loc, u) {
        var o = String(loc.href), n;
        try { n = new URL(String(u), o).href; } catch (e) { return false; }
        if (n.indexOf('#') < 0 || base(n) !== base(o)) return false;
        if (n !== o) { loc.nsSetURL(n, true); fire(o, n); }
        return true;
      }
      var hd = Object.getOwnPropertyDescriptor(P, 'hash');
      if (hd && hd.get) Object.defineProperty(P, 'hash', { configurable: true, enumerable: true, get: hd.get,
        set: function (v) { v = String(v); if (v.charAt(0) === '#') v = v.slice(1); sameDoc(this, base(String(this.href)) + '#' + v); } });
      var href = Object.getOwnPropertyDescriptor(P, 'href');
      if (href && href.set) Object.defineProperty(P, 'href', { configurable: true, enumerable: true, get: href.get,
        set: function (v) { if (!sameDoc(this, v)) href.set.call(this, v); } });
      ['assign', 'replace'].forEach(function (k) {
        var f = P[k];
        if (typeof f === 'function') force(P, k, function (v) { if (!sameDoc(this, v)) return f.call(this, v); });
      });
      /* a click on an in-page "#id" link: the same, so the page's
       * location and hashchange listeners see it */
      doc.addEventListener('click', function (e) {
        if (e.defaultPrevented || e.button) return;
        var a = origin(e);
        while (a && !(a.nodeType === 1 && /^(a|area)$/i.test(a.nodeName) && a.hasAttribute('href'))) a = flatUp(a);
        if (!a || (a.getAttribute('target') && a.getAttribute('target') !== '_self') || a.hasAttribute('download')) return;
        var h = a.getAttribute('href');
        if (!h || h.indexOf('#') < 0) return;
        /* not cancelled: the engine still follows it, scrolling to the fragment */
        sameDoc(win.location, new URL(h, doc.baseURI || String(win.location.href)).href);
      }, false);
    })();
  } catch (e) {}
  /* location stringifies to its href */
  try {
    var LP = Object.getPrototypeOf(win.location);
    force(LP, 'toString', function () { return this.href; });
    force(LP, 'valueOf', function () { return this; });
    if (typeof Symbol !== 'undefined') force(LP, Symbol.toPrimitive, function () { return this.href; });
  } catch (e) {}
  /* Node.contains / compareDocumentPosition: libdom does not implement
   * compareDocumentPosition, so the native contains() is broken */
  (function () {
    var NP = win.Node && win.Node.prototype ? win.Node.prototype : protoWith(doc, 'contains');
    if (!NP) return;
    if (typeof NP.isSameNode !== 'function') force(NP, 'isSameNode', function (o) { return o === this; });
    force(NP, 'contains', function (o) { return o != null && contains(this, o); });
    function chain(n) { var a = []; while (n) { a.unshift(n); n = n.parentNode; } return a; }
    force(NP, 'compareDocumentPosition', function (o) {
      if (o === this) return 0;
      var a = chain(this), b = chain(o);
      if (a[0] !== b[0]) return 1 | 32 | 2; /* disconnected, implementation-specific, preceding */
      var i = 0;
      while (i < a.length && i < b.length && a[i] === b[i]) i++;
      if (i === a.length) return 16 | 4;  /* o is inside this: contained_by + following */
      if (i === b.length) return 8 | 2;   /* this is inside o: contains + preceding */
      for (var s = a[i].nextSibling; s; s = s.nextSibling) if (s === b[i]) return 4;
      return 2;
    });
    ['DOCUMENT_POSITION_DISCONNECTED', 'DOCUMENT_POSITION_PRECEDING', 'DOCUMENT_POSITION_FOLLOWING',
     'DOCUMENT_POSITION_CONTAINS', 'DOCUMENT_POSITION_CONTAINED_BY', 'DOCUMENT_POSITION_IMPLEMENTATION_SPECIFIC']
      .forEach(function (k, i) { def(NP, k, 1 << i); if (win.Node) def(win.Node, k, 1 << i); });
  })();
  /* screen and window metrics (TouchPad, landscape) */
  (function () {
    var W = 1024, H = 768;
    if (!win.screen || typeof win.screen !== 'object') {
      var orient = { type: 'landscape-primary', angle: 0, addEventListener: function () {}, removeEventListener: function () {},
        lock: function () { return Promise.reject(new Error('not supported')); }, unlock: function () {} };
      force(win, 'screen', { width: W, height: H, availWidth: W, availHeight: H, availLeft: 0, availTop: 0,
        colorDepth: 24, pixelDepth: 24, orientation: orient });
    }
    [['devicePixelRatio', 1], ['outerWidth', W], ['outerHeight', H], ['screenX', 0], ['screenY', 0],
     ['screenLeft', 0], ['screenTop', 0]].forEach(function (p) {
      if (typeof win[p[0]] !== 'number') force(win, p[0], p[1]);
    });
  })();
  /* constraint validation: validity, checkValidity, setCustomValidity */
  (function () {
    var custom = new WeakMap();
    var EMAIL = /^[a-zA-Z0-9.!#$%&'*+\/=?^_`{|}~-]+@[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?(?:\.[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?)*$/;
    var URLOK = /^[a-zA-Z][a-zA-Z0-9+.\-]*:\S*$/;
    function attr(el, n) { return el.getAttribute(n); }
    function typeOf(el) { return String(attr(el, 'type') || 'text').toLowerCase(); }
    function tag(el) { return String(el.nodeName).toLowerCase(); }
    function barred(el) {
      var t = tag(el);
      if (el.hasAttribute('disabled') || el.hasAttribute('readonly') && t !== 'select') return true;
      if (t === 'input' && /^(hidden|reset|button|image|submit)$/.test(typeOf(el)) && typeOf(el) !== 'submit') return true;
      if (t === 'button' || t === 'fieldset' || t === 'output' || t === 'object') return true;
      return false;
    }
    function num(v) { return v === null || v === '' ? NaN : Number(v); }
    function state(el) {
      var t = tag(el), ty = t === 'input' ? typeOf(el) : t, v = el.value == null ? '' : String(el.value);
      var r = { valueMissing: false, typeMismatch: false, patternMismatch: false, tooLong: false, tooShort: false,
        rangeUnderflow: false, rangeOverflow: false, stepMismatch: false, badInput: false, customError: !!custom.get(el) };
      if (!barred(el)) {
        if (el.hasAttribute('required')) {
          if (ty === 'checkbox' || ty === 'radio') r.valueMissing = !el.checked;
          else r.valueMissing = v === '';
        }
        if (v !== '') {
          if (ty === 'email') r.typeMismatch = !(el.hasAttribute('multiple') ? v.split(',').every(function (x) { return EMAIL.test(x.trim()); }) : EMAIL.test(v));
          if (ty === 'url') r.typeMismatch = !URLOK.test(v);
          var pat = attr(el, 'pattern');
          if (pat !== null && /^(text|search|url|tel|email|password)$/.test(ty)) {
            try { r.patternMismatch = !new RegExp('^(?:' + pat + ')$').test(v); } catch (e) {}
          }
          if (ty === 'number' || ty === 'range') {
            var n = Number(v), mn = num(attr(el, 'min')), mx = num(attr(el, 'max')), st = attr(el, 'step');
            if (isNaN(n)) r.badInput = true;
            else {
              if (!isNaN(mn) && n < mn) r.rangeUnderflow = true;
              if (!isNaN(mx) && n > mx) r.rangeOverflow = true;
              if (st !== 'any') {
                var sv = num(st); if (isNaN(sv) || sv <= 0) sv = 1;
                var base = isNaN(mn) ? 0 : mn, q = (n - base) / sv;
                if (Math.abs(q - Math.round(q)) > 1e-9) r.stepMismatch = true;
              }
            }
          }
          var ml = num(attr(el, 'maxlength')), mnl = num(attr(el, 'minlength'));
          if (!isNaN(mnl) && v.length < mnl && el.__nsDirty) r.tooShort = true;
          if (!isNaN(ml) && v.length > ml && el.__nsDirty) r.tooLong = true;
        }
      }
      var ok = true;
      for (var k in r) if (r[k]) { ok = false; break; }
      r.valid = ok;
      return r;
    }
    function VState() {}
    function validityOf(el) {
      var r = state(el), o = Object.create(win.ValidityState ? win.ValidityState.prototype : VState.prototype);
      for (var k in r) Object.defineProperty(o, k, { value: r[k], enumerable: true });
      return o;
    }
    if (!win.ValidityState) force(win, 'ValidityState', VState);
    function message(el) {
      if (barred(el)) return '';
      var r = state(el);
      if (r.customError) return custom.get(el);
      if (r.valueMissing) return 'Please fill out this field.';
      if (r.typeMismatch) return typeOf(el) === 'email' ? 'Please enter an email address.' : 'Please enter a URL.';
      if (r.patternMismatch) return 'Please match the requested format.';
      if (r.rangeUnderflow) return 'Value must be greater than or equal to ' + attr(el, 'min') + '.';
      if (r.rangeOverflow) return 'Value must be less than or equal to ' + attr(el, 'max') + '.';
      if (r.stepMismatch) return 'Please enter a valid value.';
      if (r.badInput) return 'Please enter a number.';
      if (r.tooLong || r.tooShort) return 'Please use the required number of characters.';
      return '';
    }
    function check(el) {
      if (barred(el) || state(el).valid) return true;
      try {
        var e = new Event('invalid', { cancelable: true });
        el.dispatchEvent(e);
      } catch (x) {}
      return false;
    }
    var FIELDS = ['input', 'select', 'textarea', 'button', 'fieldset', 'output', 'object'];
    FIELDS.forEach(function (t) {
      var P;
      try { P = Object.getPrototypeOf(doc.createElement(t)); } catch (e) { return; }
      if (!P) return;
      forceGetter(P, 'validity', function () { return validityOf(this); });
      forceGetter(P, 'willValidate', function () { return !barred(this); });
      forceGetter(P, 'validationMessage', function () { return message(this); });
      force(P, 'checkValidity', function () { return check(this); });
      force(P, 'reportValidity', function () { return check(this); });
      force(P, 'setCustomValidity', function (m) { custom.set(this, String(m == null ? '' : m)); });
    });
    try {
      var FP = Object.getPrototypeOf(doc.createElement('form'));
      function controls(f) { return Array.prototype.slice.call(f.querySelectorAll('input,select,textarea,button,fieldset,output,object')); }
      force(FP, 'checkValidity', function () { var ok = true; controls(this).forEach(function (c) { if (!check(c)) ok = false; }); return ok; });
      force(FP, 'reportValidity', FP.checkValidity);
      if (!('noValidate' in FP) || FP.noValidate === undefined)
        Object.defineProperty(FP, 'noValidate', { get: function () { return this.hasAttribute('novalidate'); },
          set: function (v) { if (v) setA(this, 'novalidate', ''); else remA(this, 'novalidate'); }, configurable: true });
      /* form.submit() and the submission requestSubmit() ends in (HTML
       * 4.10.21.3): the form data set from the DOM, then a GET or POST
       * navigation.  The engine's own submission (a tap on a submit
       * button) needs layout boxes, which hidden and script-made forms
       * do not have. */
      if (typeof win.__nsformnav === 'function') {
        var enc = function (v) { return encodeURIComponent(v).replace(/%20/g, '+'); };
        var dataSet = function (form, sub) {
          var out = [], list = [], i, j;
          var all = form.querySelectorAll('input,select,textarea,button');
          for (i = 0; i < all.length; i++) list.push(all[i]);
          if (form.id) {
            var ext = doc.querySelectorAll('[form]');
            for (i = 0; i < ext.length; i++) if (ext[i].getAttribute('form') === form.id && list.indexOf(ext[i]) < 0) list.push(ext[i]);
          }
          for (i = 0; i < list.length; i++) {
            var el = list[i], t = String(el.nodeName).toLowerCase(), ty = String(el.getAttribute('type') || '').toLowerCase();
            var fa = el.getAttribute('form');
            if (fa !== null && fa !== form.id) continue;
            if (fa === null) { var f = el.parentNode; while (f && String(f.nodeName).toLowerCase() !== 'form') f = f.parentNode; if (f !== form) continue; }
            if (el.disabled || el.hasAttribute('disabled')) continue;
            var dis = false;
            for (var a = el.parentNode; a && a !== form; a = a.parentNode)
              if (/^(fieldset)$/i.test(a.nodeName) && a.hasAttribute('disabled')) { dis = true; break; }
              else if (/^datalist$/i.test(a.nodeName)) { dis = true; break; }
            if (dis) continue;
            var name = el.getAttribute('name');
            if (t === 'button' || (t === 'input' && /^(submit|button|reset|image)$/.test(ty))) {
              if (el !== sub || t === 'button' && ty && ty !== 'submit') continue;
              if (ty === 'image') { var p = name ? name + '.' : ''; out.push([p + 'x', '0'], [p + 'y', '0']); continue; }
              if (!name) continue;
              out.push([name, el.value !== undefined ? String(el.value) : (el.getAttribute('value') || '')]);
              continue;
            }
            if (!name) continue;
            if (t === 'input' && (ty === 'checkbox' || ty === 'radio')) {
              if (!el.checked) continue;
              var v = el.getAttribute('value'); out.push([name, v === null ? 'on' : v]); continue;
            }
            if (t === 'input' && ty === 'file') { fileValues(el).forEach(function (f) { out.push([name, f]); }); continue; }
            if (t === 'select') {
              var opts = el.querySelectorAll('option');
              for (j = 0; j < opts.length; j++) if (opts[j].selected && !opts[j].disabled) {
                var ov = opts[j].getAttribute('value'); out.push([name, ov === null ? String(opts[j].textContent).replace(/\s+/g, ' ').trim() : ov]);
              }
              continue;
            }
            var val = el.value !== undefined && el.value !== null ? String(el.value) : (el.getAttribute('value') || '');
            if (t === 'textarea') val = val.replace(/\r?\n/g, '\r\n');
            out.push([name, val]);
            if (t === 'input' && el.hasAttribute('dirname')) out.push([el.getAttribute('dirname'), 'ltr']);
          }
          return out;
        };
        force(win, '__nsSubmitForm', function (form, sub) {
          var attr = function (fa, a, d) { var v = sub && sub.hasAttribute && sub.hasAttribute(fa) ? sub.getAttribute(fa) : form.getAttribute(a); return v === null || v === '' ? d : v; };
          var method = String(attr('formmethod', 'method', 'get')).toLowerCase();
          if (method === 'dialog') {
            for (var d = form.parentNode; d; d = d.parentNode) if (/^dialog$/i.test(d.nodeName)) { if (typeof d.close === 'function') d.close(sub && sub.value !== undefined ? sub.value : undefined); break; }
            return;
          }
          var action;
          /* a form in a frame of this page is sent by that frame */
          var od = form.ownerDocument, fr = od && od !== doc && win.__nsframeof ? win.__nsframeof(od) : null;
          var at = fr && win.__nsframeurl(fr) || null;
          if (!at) fr = null;
          try { action = new URL(attr('formaction', 'action', String(at || doc.URL || win.location.href)), at || doc.baseURI || win.location.href); } catch (x) { return; }
          var et = String(attr('formenctype', 'enctype', 'application/x-www-form-urlencoded')).toLowerCase();
          var tgt = String(attr('formtarget', 'target', ''));
          var pairs = dataSet(form, sub);
          if (/^javascript:$/i.test(action.protocol)) { try { (0, eval)(decodeURIComponent(action.href.slice(11))); } catch (x) { if (win.console) console.error(x); } return; }
          var qs = pairs.map(function (p) { return enc(p[0]) + '=' + enc(p[1] instanceof Blob ? p[1].name : p[1]); }).join('&');
          if (method !== 'post') {
            action.search = qs ? '?' + qs : '';
            if (!qs) action.href = action.href.replace(/\?$/, '');
            win.__nsformnav(action.href, false, null, tgt, fr, true);
          } else if (et === 'multipart/form-data') {
            win.__nsformnav(action.href, true, pairs.map(formItem), tgt, fr, true);
          } else if (et === 'text/plain') {
            win.__nsformnav(action.href, true, pairs.map(function (p) { return p[0] + '=' + (p[1] instanceof Blob ? p[1].name : p[1]); }).join('\r\n'), tgt, fr, true);
          } else {
            win.__nsformnav(action.href, true, qs, tgt, fr, true);
          }
        });
        force(FP, 'submit', function () { if (win.__nsloginsubmit) win.__nsloginsubmit(this); win.__nsSubmitForm(this, null); });
      }
      /* Enter in a text field (HTML 4.10.21.2, implicit submission) */
      def(win, '__nsImplicitSubmit', function (el) {
        var f = el.form, l, i, t, n = 0;
        if (!f || typeof f.requestSubmit !== 'function') return false;
        l = f.elements;
        if (!l || !l.length) return false;
        for (i = 0; i < l.length; i++) {
          t = String(l[i].type || '').toLowerCase();
          if (t === 'submit' || t === 'image') { if (!l[i].disabled) l[i].click(); return true; }
          if (/^(text|search|tel|url|email|password|date|month|week|time|datetime-local|number)$/.test(t)) n++;
        }
        if (n <= 1) f.requestSubmit();
        return true;
      });
      if (typeof win.__nssubmitter === 'function' && win.Event && !('submitter' in win.Event.prototype))
        Object.defineProperty(win.Event.prototype, 'submitter', { configurable: true, enumerable: false,
          get: function () { return this.type === 'submit' ? win.__nssubmitter() : undefined; } });
      if (typeof win.__nsSubmitForm === 'function')
        force(FP, 'requestSubmit', function (sub) {
          if (sub && sub.form !== this) throw win.__nsDOMErr ? win.__nsDOMErr('NotFoundError') : new Error('NotFoundError');
          if (this.noValidate || (sub && sub.hasAttribute && sub.hasAttribute('formnovalidate')) || this.checkValidity()) {
            if (win.__nsloginsubmit) win.__nsloginsubmit(this);
            var e = new Event('submit', { cancelable: true, bubbles: true });
            try { Object.defineProperty(e, 'submitter', { value: sub || null }); } catch (x) { /* ignore */ }
            if (this.dispatchEvent(e)) win.__nsSubmitForm(this, sub || null);
          }
        });
    } catch (e) {}
  })();
  /* on* handler properties: some native ones (onerror on elements) drop the
   * function.  Replace any that do not round-trip with listener-backed ones. */
  (function () {
    var names = ['error', 'load', 'abort', 'input', 'change', 'invalid', 'submit', 'reset', 'focus', 'blur',
      'click', 'dblclick', 'keydown', 'keyup', 'keypress', 'mousedown', 'mouseup', 'mousemove', 'mouseover',
      'mouseout', 'mouseenter', 'mouseleave', 'wheel', 'scroll', 'resize', 'select', 'toggle', 'contextmenu',
      'touchstart', 'touchmove', 'touchend', 'touchcancel', 'pointerdown', 'pointerup', 'pointermove',
      'animationend', 'transitionend', 'beforeinput', 'focusin', 'focusout', 'loadstart', 'progress', 'loadend'];
    var probe;
    try { probe = doc.createElement('div'); } catch (e) { return; }
    var store = new WeakMap();
    names.forEach(function (t) {
      var prop = 'on' + t, f = function () {}, ok = false;
      try { probe[prop] = f; ok = probe[prop] === f; probe[prop] = null; } catch (e) {}
      if (ok && t !== 'transitionend' && t !== 'animationend') return;   /* (that one is started by addEventListener) */
      /* install on the prototype that owns the broken accessor, or on the element base */
      var P = Object.getPrototypeOf(probe);
      while (P && !Object.prototype.hasOwnProperty.call(P, prop)) P = Object.getPrototypeOf(P);
      if (!P) P = EP || Object.getPrototypeOf(probe);
      Object.defineProperty(P, prop, { configurable: true, enumerable: true,
        get: function () { var m = store.get(this); return m && m[t] ? m[t].h : null; },
        set: function (h) {
          var m = store.get(this);
          if (!m) { m = {}; store.set(this, m); }
          if (!m[t]) {
            var rec = m[t] = { h: null };
            this.addEventListener(t, function (ev) {
              if (typeof rec.h === 'function') {
                var r = rec.h.call(this, ev);
                if (r === false && ev && ev.preventDefault) ev.preventDefault();
              }
            });
          }
          m[t].h = typeof h === 'function' ? h : null;
        } });
    });
  })();
  /* image loading: NetSurf only loads images in the box tree, so new Image()
   * and img.src = ... never fired load/error.  Load them natively. */
  (function () {
    if (typeof win.__nsimg !== 'function') return;
    var IP;
    try { IP = Object.getPrototypeOf(doc.createElement('img')); } catch (e) { return; }
    var d = Object.getOwnPropertyDescriptor(IP, 'src');
    if (!d || !d.set) return;
    var st = new WeakMap(), pend = {}, nextId = 1;
    looseImg = new WeakMap();
    function info(el) { var o = st.get(el); if (!o) { o = { complete: true, w: 0, h: 0, gen: 0 }; st.set(el, o); } return o; }
    /* NetSurf runs some on* handler properties on dispatch (load) but not
     * others (error): find out which, and call the rest directly */
    var viaDispatch = {};
    ['load', 'error'].forEach(function (t) {
      try {
        var p = doc.createElement('img'), hit = false;
        p['on' + t] = function () { hit = true; };
        p.dispatchEvent(new Event(t));
        p['on' + t] = null;
        viaDispatch[t] = hit;
      } catch (e) { viaDispatch[t] = true; }
    });
    function fire(el, type) {
      var ev;
      try { ev = new Event(type); el.dispatchEvent(ev); } catch (e) {}
      if (!viaDispatch[type]) {
        var h = el['on' + type];
        if (typeof h === 'function') { try { h.call(el, ev); } catch (e) { if (win.console) console.error(String(e)); } }
      }
    }
    /* script elements: the native load/error events; onerror is not run
     * by dispatch, so call it here */
    if (!viaDispatch.error) doc.addEventListener('error', function (e) {
      var t = e.target;
      if (t && t.localName === 'script' && typeof t.onerror === 'function') { try { t.onerror.call(t, e); } catch (x) { if (win.console) console.error(String(x)); } }
    }, true);
    win.__nsimg_done = function (id, ok, w, h) {
      var p = pend[id]; delete pend[id];
      if (!p) return;
      var o = info(p.el);
      if (o.gen !== p.gen) return; /* src changed since */
      o.complete = true; o.w = ok ? w : 0; o.h = ok ? h : 0;
      if (ok) looseImg.set(p.el, id);
      if (p.resolve) p.resolve.forEach(function (f) { f[ok ? 0 : 1](ok ? undefined : new Error('EncodingError')); });
      fire(p.el, ok ? 'load' : 'error');
    };
    function start(el, url) {
      var o = info(el);
      o.gen++; o.w = o.h = 0;
      looseImg.delete(el);
      if (!url) { o.complete = true; return; }
      var abs;
      try { abs = new URL(url, doc.baseURI || win.location.href).href; } catch (e) { abs = url; }
      o.complete = false;
      var id = nextId++;
      pend[id] = { el: el, gen: o.gen, resolve: o.waiters };
      o.waiters = [];
      pend[id].resolve = o.waiters;
      if (!win.__nsimg(id, abs)) {
        delete pend[id];
        o.complete = true;
        setTimeout(function () { fire(el, 'error'); }, 0);
      }
    }
    Object.defineProperty(IP, 'src', { configurable: true, get: d.get,
      set: function (v) { d.set.call(this, v); start(this, String(v)); } });
    /* an <img> from the page (src never set by script): NetSurf loads it
     * for its layout; report that load.  One not laid out (display: none)
     * is loaded here on first asking, as a browser loads it anyway. */
    var nstate = typeof win.__nsimgstate === 'function' ? win.__nsimgstate : null;
    function live(el) {
      var o = info(el);
      if (o.gen !== 0 || !nstate) return o;
      var v = nstate(el);
      if (v >= 0) return { complete: true, w: Math.floor(v / 65536), h: v % 65536 };
      if (v === -2) return { complete: false, w: 0, h: 0 };
      if (v === -3) return { complete: true, w: 0, h: 0 };
      var a = el.getAttribute('src');
      if (a && !o.asked) { o.asked = true; start(el, a); }
      return o;
    }
    forceGetter(IP, 'complete', function () { return live(this).complete; });
    forceGetter(IP, 'naturalWidth', function () { return live(this).w; });
    forceGetter(IP, 'naturalHeight', function () { return live(this).h; });
    /* width/height: the rendered size (computed px), else the attribute,
     * else the natural size */
    ['width', 'height'].forEach(function (k) {
      Object.defineProperty(IP, k, { configurable: true, enumerable: true,
        get: function () {
          if (this.isConnected !== false && win.getComputedStyle) {
            var v = String(win.getComputedStyle(this)[k] || '');
            var m = /^(-?[\d.]+)px$/.exec(v);
            if (m) return Math.round(+m[1]);
          }
          var a = this.getAttribute(k);
          if (a !== null && /^\s*\d/.test(a)) return parseInt(a, 10);
          var o = live(this);
          return (k === 'width' ? o.w : o.h) || 0;
        },
        set: function (v) { setA(this, k, String(v >>> 0)); } });
    });
    forceGetter(IP, 'currentSrc', function () { return this.src; });
    force(IP, 'decode', function () {
      var o = info(this), el = this, l = live(this);
      if (l !== o && l.complete) return l.w ? Promise.resolve() : Promise.reject(new Error('EncodingError'));
      if (l !== o) { var me = this; return new Promise(function (res, rej) { me.addEventListener('load', function () { res(); }, { once: true }); me.addEventListener('error', function () { rej(new Error('EncodingError')); }, { once: true }); }); }
      if (o.complete) return o.w ? Promise.resolve() : Promise.reject(new Error('EncodingError'));
      return new Promise(function (res, rej) { o.waiters.push([res, rej]); });
    });
    def(IP, 'loading', 'auto');
    def(IP, 'decoding', 'auto');
  })();
  /* crypto: random values from /dev/urandom (native), SHA digests */
  (function () {
    if (typeof win.__nsrandom !== 'function') return;
    function getRandomValues(a) {
      if (!ArrayBuffer.isView(a) || a instanceof Float32Array || a instanceof Float64Array)
        throw new TypeError("Failed to execute 'getRandomValues' on 'Crypto': The provided ArrayBufferView is of type 'Float', which is not an integer array type.");
      if (a.byteLength > 65536) throw new Error("QuotaExceededError: The ArrayBufferView's byte length (" + a.byteLength + ") exceeds the number of bytes of entropy available via this API (65536).");
      new Uint8Array(a.buffer, a.byteOffset, a.byteLength).set(new Uint8Array(win.__nsrandom(a.byteLength)));
      return a;
    }
    function randomUUID() {
      var b = getRandomValues(new Uint8Array(16)), h = [], i;
      b[6] = b[6] & 15 | 64; b[8] = b[8] & 63 | 128;
      for (i = 0; i < 16; i++) h.push((b[i] + 256).toString(16).slice(1));
      return h.slice(0, 4).join('') + '-' + h.slice(4, 6).join('') + '-' + h.slice(6, 8).join('') + '-' + h.slice(8, 10).join('') + '-' + h.slice(10).join('');
    }
    function rotl(x, n) { return x << n | x >>> 32 - n; }
    function pad(bytes, words) {
      var n = bytes.length, total = ((n + 9 + 63) >> 6) << 6, m = new Uint8Array(total), dv;
      m.set(bytes); m[n] = 0x80; dv = new DataView(m.buffer);
      dv.setUint32(total - 8, Math.floor(n / 0x20000000)); dv.setUint32(total - 4, n << 3 >>> 0);
      return dv;
    }
    function sha1(bytes) {
      var dv = pad(bytes), H = [0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0], w = new Array(80), o, i, a, b, c, d, e, f, k, t;
      for (o = 0; o < dv.byteLength; o += 64) {
        for (i = 0; i < 16; i++) w[i] = dv.getUint32(o + i * 4);
        for (; i < 80; i++) w[i] = rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        a = H[0]; b = H[1]; c = H[2]; d = H[3]; e = H[4];
        for (i = 0; i < 80; i++) {
          if (i < 20) { f = b & c | ~b & d; k = 0x5A827999; } else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
          else if (i < 60) { f = b & c | b & d | c & d; k = 0x8F1BBCDC; } else { f = b ^ c ^ d; k = 0xCA62C1D6; }
          t = rotl(a, 5) + f + e + k + w[i] | 0; e = d; d = c; c = rotl(b, 30); b = a; a = t;
        }
        H[0] = H[0] + a | 0; H[1] = H[1] + b | 0; H[2] = H[2] + c | 0; H[3] = H[3] + d | 0; H[4] = H[4] + e | 0;
      }
      return out(H);
    }
    var K256 = [0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2];
    function rotr(x, n) { return x >>> n | x << 32 - n; }
    function sha256(bytes) {
      var dv = pad(bytes), H = [0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19], w = new Array(64), o, i, a, b, c, d, e, f, g, h, t1, t2;
      for (o = 0; o < dv.byteLength; o += 64) {
        for (i = 0; i < 16; i++) w[i] = dv.getUint32(o + i * 4);
        for (; i < 64; i++) w[i] = (rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ w[i - 2] >>> 10) + w[i - 7] + (rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ w[i - 15] >>> 3) + w[i - 16] | 0;
        a = H[0]; b = H[1]; c = H[2]; d = H[3]; e = H[4]; f = H[5]; g = H[6]; h = H[7];
        for (i = 0; i < 64; i++) {
          t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + (e & f ^ ~e & g) + K256[i] + w[i] | 0;
          t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + (a & b ^ a & c ^ b & c) | 0;
          h = g; g = f; f = e; e = d + t1 | 0; d = c; c = b; b = a; a = t1 + t2 | 0;
        }
        H[0] = H[0] + a | 0; H[1] = H[1] + b | 0; H[2] = H[2] + c | 0; H[3] = H[3] + d | 0;
        H[4] = H[4] + e | 0; H[5] = H[5] + f | 0; H[6] = H[6] + g | 0; H[7] = H[7] + h | 0;
      }
      return out(H);
    }
    function out(H) { var r = new DataView(new ArrayBuffer(H.length * 4)); H.forEach(function (v, i) { r.setUint32(i * 4, v >>> 0); }); return r.buffer; }
    var subtle = {
      digest: function (alg, data) {
        var name = String(typeof alg === 'object' && alg ? alg.name : alg).toUpperCase().replace(/^SHA(\d)/, 'SHA-$1');
        var bytes;
        try { bytes = bodyBytes(data); } catch (e) { return Promise.reject(e); }
        var bits = { 'SHA-1': 1, 'SHA-256': 256, 'SHA-384': 384, 'SHA-512': 512 }[name];
        if (bits && typeof win.__nsdigest === 'function') return Promise.resolve(win.__nsdigest(bits, bytes));
        if (name === 'SHA-1') return Promise.resolve(sha1(bytes));
        if (name === 'SHA-256') return Promise.resolve(sha256(bytes));
        return Promise.reject(new Error('NotSupportedError: Algorithm not supported: ' + name));
      }
    };
    /* keys: the secret bytes stay in a private map */
    var secrets = new WeakMap();
    var USES = ['encrypt', 'decrypt', 'sign', 'verify', 'deriveKey', 'deriveBits', 'wrapKey', 'unwrapKey'];
    var HASHES = { 'SHA-1': [1, 20, 64], 'SHA-256': [256, 32, 64], 'SHA-384': [384, 48, 128], 'SHA-512': [512, 64, 128] };
    var NAMES = ['AES-GCM', 'AES-CBC', 'AES-CTR', 'HMAC', 'PBKDF2', 'HKDF'];
    var CAN = { AES: ['encrypt', 'decrypt', 'wrapKey', 'unwrapKey'], HMA: ['sign', 'verify'], PBK: ['deriveKey', 'deriveBits'], HKD: ['deriveKey', 'deriveBits'] };
    function fail(name, msg) { return new win.DOMException(msg || name, name); }
    function algo(a) {
      var n = String(typeof a === 'object' && a ? a.name : a).toUpperCase();
      if (NAMES.indexOf(n) < 0) throw fail('NotSupportedError', 'Unrecognized name.');
      return n;
    }
    function hashOf(h) {
      var n = String(typeof h === 'object' && h ? h.name : h).toUpperCase();
      if (!HASHES[n]) throw fail('NotSupportedError', 'Unrecognized hash name.');
      return n;
    }
    function buf(d, what) {
      if (d instanceof ArrayBuffer) return new Uint8Array(d);
      if (ArrayBuffer.isView(d)) return new Uint8Array(d.buffer, d.byteOffset, d.byteLength);
      throw new TypeError((what || 'data') + ': not of type (ArrayBuffer or ArrayBufferView)');
    }
    function CryptoKey() { throw new TypeError('Illegal constructor'); }
    ['type', 'extractable', 'algorithm', 'usages'].forEach(function (k) {
      Object.defineProperty(CryptoKey.prototype, k, { configurable: true, enumerable: true, get: function () { return secrets.get(this)[k]; } });
    });
    Object.defineProperty(CryptoKey.prototype, Symbol.toStringTag, { value: 'CryptoKey', configurable: true });
    function makeKey(alg, bytes, ext, uses) {
      var n = alg.name, u, k;
      uses = Array.from(uses);
      uses.forEach(function (x) {
        if (USES.indexOf(x) < 0) throw new TypeError("The provided value '" + x + "' is not a valid enum value of type KeyUsage.");
        if (CAN[n.slice(0, 3)].indexOf(x) < 0) throw fail('SyntaxError', 'Cannot create a key using the specified key usages.');
      });
      u = USES.filter(function (x) { return uses.indexOf(x) >= 0; });
      if (!u.length) throw fail('SyntaxError', 'Usages cannot be empty when creating a key.');
      k = Object.create(CryptoKey.prototype);
      secrets.set(k, { type: 'secret', extractable: !!ext, algorithm: alg, usages: u, raw: new Uint8Array(bytes) });
      return k;
    }
    function secret(key, n, use) {
      var s = key && typeof key === 'object' && secrets.get(key);
      if (!s) throw new TypeError("parameter is not of type 'CryptoKey'.");
      if (n && s.algorithm.name !== n) throw fail('InvalidAccessError', 'key.algorithm does not match that of operation');
      if (use && s.usages.indexOf(use) < 0) throw fail('InvalidAccessError', 'key.usages does not permit this operation');
      return s;
    }
    function aes(enc, a, key, data, use) {
      var n = algo(a), s, r, iv, tag, d = buf(data);
      if (n.slice(0, 3) !== 'AES') throw fail('NotSupportedError', n + ' cannot do this');
      s = secret(key, n, use);
      if (n === 'AES-GCM') {
        tag = a.tagLength === undefined ? 128 : +a.tagLength;
        if ([32, 64, 96, 104, 112, 120, 128].indexOf(tag) < 0) throw fail('OperationError', 'The tag length is invalid');
        r = win.__nsaes(enc, 'gcm', s.raw, buf(a.iv, 'iv'), d, a.additionalData === undefined ? null : buf(a.additionalData, 'additionalData'), tag / 8);
      } else if (n === 'AES-CBC') {
        iv = buf(a.iv, 'iv');
        if (iv.length !== 16) throw fail('OperationError', 'algorithm.iv must be 16 bytes');
        r = win.__nsaes(enc, 'cbc', s.raw, iv, d, null, 0);
      } else r = ctr(s.raw, buf(a.counter, 'counter'), +a.length, d);
      if (!r) throw fail('OperationError', 'The operation failed for an operation-specific reason');
      return r;
    }
    /* only the last bits of the counter count, and start again at 0 */
    function ctr(raw, c, bits, d) {
      var left = 1, i, b, out, first;
      if (c.length !== 16) throw fail('OperationError', 'algorithm.counter must be 16 bytes');
      if (!(bits >= 1 && bits <= 128)) throw fail('OperationError', 'algorithm.length must be between 1 and 128');
      var blocks = Math.ceil(d.length / 16);
      for (i = 0; i < bits; i++) {
        b = c[15 - (i >> 3)] >> (i & 7) & 1;
        if (!b) left += Math.pow(2, i);
      }
      if (blocks > Math.pow(2, bits)) throw fail('OperationError', 'The counter would repeat');
      if (blocks <= left) return win.__nsaes(true, 'ctr', raw, c, d, null, 0);
      first = win.__nsaes(true, 'ctr', raw, c, d.subarray(0, left * 16), null, 0);
      c = new Uint8Array(c);
      for (i = 0; i < bits; i++) c[15 - (i >> 3)] &= ~(1 << (i & 7));
      out = new Uint8Array(d.length); out.set(new Uint8Array(first));
      out.set(new Uint8Array(win.__nsaes(true, 'ctr', raw, c, d.subarray(left * 16), null, 0)), left * 16);
      return out.buffer;
    }
    function hmac(h, key, d) { return new Uint8Array(win.__nshmac(HASHES[h][0], key, d)); }
    function derive(a, key, bits, use) {
      var n = algo(a), s, h, len, out, prk, t, info, i, at, m;
      if (n !== 'PBKDF2' && n !== 'HKDF') throw fail('NotSupportedError', n + ' cannot do this');
      s = secret(key, n, use); h = hashOf(a.hash);
      if (bits === null || bits === undefined || bits % 8) throw fail('OperationError', 'length must be a multiple of 8');
      len = bits / 8;
      if (n === 'PBKDF2') {
        if (!(a.iterations >= 1)) throw fail('OperationError', 'PBKDF2 iterations must be at least 1');
        buf(a.salt, 'salt');
        if (!len) return new ArrayBuffer(0);
        out = win.__nspbkdf2(HASHES[h][0], s.raw, buf(a.salt), a.iterations, len);
        if (!out) throw fail('OperationError');
        return out;
      }
      if (len > 255 * HASHES[h][1]) throw fail('OperationError', 'length is too large');
      m = buf(a.salt, 'salt'); info = buf(a.info, 'info');
      prk = hmac(h, m.length ? m : new Uint8Array(HASHES[h][1]), s.raw);
      out = new Uint8Array(len); t = new Uint8Array(0);
      for (i = 1, at = 0; at < len; i++, at += t.length) {
        m = new Uint8Array(t.length + info.length + 1);
        m.set(t); m.set(info, t.length); m[m.length - 1] = i;
        t = hmac(h, prk, m);
        out.set(t.subarray(0, Math.min(t.length, len - at)), at);
      }
      return out.buffer;
    }
    /* the algorithm of a new key, and its length in bits */
    function keyAlg(a, bytes) {
      var n = algo(a), h, len;
      if (n.slice(0, 3) === 'AES') {
        len = bytes ? bytes.length * 8 : +a.length;
        if (len !== 128 && len !== 192 && len !== 256) throw fail(bytes ? 'DataError' : 'OperationError', 'AES key data must be 128, 192 or 256 bits');
        return { name: n, length: len };
      }
      if (n === 'HMAC') {
        h = hashOf(a.hash);
        len = bytes ? bytes.length * 8 : a.length === undefined ? HASHES[h][2] * 8 : +a.length;
        if (!len || len % 8) throw fail(bytes ? 'DataError' : 'OperationError', 'HMAC key data must not be empty');
        return { name: n, hash: { name: h }, length: len };
      }
      return { name: n };
    }
    function b64u(b) {
      var t = '', i;
      for (i = 0; i < b.length; i++) t += String.fromCharCode(b[i]);
      return win.btoa(t).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
    }
    function jwkAlg(g) {
      return g.name === 'HMAC' ? 'HS' + (g.hash.name === 'SHA-1' ? '1' : g.hash.name.slice(4)) : 'A' + g.length + g.name.slice(4);
    }
    function importKey(fmt, data, a, ext, uses) {
      var n = algo(a), raw, t, alg;
      if (fmt === 'jwk' && n !== 'PBKDF2' && n !== 'HKDF') {
        if (!data || typeof data !== 'object' || ArrayBuffer.isView(data) || data instanceof ArrayBuffer) throw new TypeError('Key data must be an object for JWK import');
        if (data.kty !== 'oct' || typeof data.k !== 'string') throw fail('DataError', 'The JWK "kty" member was not "oct"');
        if (data.ext === false && ext) throw fail('DataError', 'The JWK "ext" member was inconsistent with that specified by the Web Crypto call');
        try { t = win.atob(data.k.replace(/-/g, '+').replace(/_/g, '/')); } catch (e) { throw fail('DataError', 'The JWK member "k" could not be base64url decoded'); }
        raw = new Uint8Array(t.length);
        for (var i = 0; i < t.length; i++) raw[i] = t.charCodeAt(i);
      } else if (fmt === 'raw') raw = buf(data, 'Key data');
      else throw fail('NotSupportedError', 'Unsupported import key format for algorithm');
      if ((n === 'PBKDF2' || n === 'HKDF') && ext) throw fail('SyntaxError', n + ' keys cannot be extractable');
      alg = keyAlg(a, raw);
      if (fmt === 'jwk' && data.alg !== undefined && data.alg !== jwkAlg(alg)) throw fail('DataError', 'The JWK "alg" member was inconsistent with that specified by the Web Crypto call');
      return makeKey(alg, raw, ext, uses);
    }
    function exportKey(fmt, key) {
      var s = secret(key);
      if (!s.extractable) throw fail('InvalidAccessError', 'key is not extractable');
      if (fmt === 'raw') return new Uint8Array(s.raw).buffer;
      if (fmt === 'jwk') return { alg: jwkAlg(s.algorithm), ext: true, k: b64u(s.raw), key_ops: s.usages.slice(), kty: 'oct' };
      throw fail('NotSupportedError', 'Unsupported export key format for algorithm');
    }
    /* all give a promise; what is wrong with the arguments rejects it */
    function add(name, n, f) {
      subtle[name] = function () {
        var a = arguments;
        return new Promise(function (res) {
          if (a.length < n) throw new TypeError(n + ' arguments required, but only ' + a.length + ' present.');
          res(f.apply(null, a));
        });
      };
    }
    if (typeof win.__nsaes === 'function') {
      add('encrypt', 3, function (a, k, d) { return aes(true, a, k, d, 'encrypt'); });
      add('decrypt', 3, function (a, k, d) { return aes(false, a, k, d, 'decrypt'); });
      add('generateKey', 3, function (a, ext, uses) {
        var g = keyAlg(a);
        if (!g.length) throw fail('NotSupportedError', g.name + ' keys cannot be generated');
        return makeKey(g, getRandomValues(new Uint8Array(g.length / 8)), ext, uses);
      });
      add('importKey', 5, importKey);
      add('exportKey', 2, exportKey);
      add('sign', 3, function (a, k, d) {
        if (algo(a) !== 'HMAC') throw fail('NotSupportedError', 'cannot sign with this');
        var s = secret(k, 'HMAC', 'sign');
        return hmac(s.algorithm.hash.name, s.raw, buf(d)).buffer;
      });
      add('verify', 4, function (a, k, sig, d) {
        if (algo(a) !== 'HMAC') throw fail('NotSupportedError', 'cannot verify with this');
        var s = secret(k, 'HMAC', 'verify'), g = buf(sig), m = hmac(s.algorithm.hash.name, s.raw, buf(d)), x = 0, i;
        if (g.length !== m.length) return false;
        for (i = 0; i < m.length; i++) x |= g[i] ^ m[i];
        return x === 0;
      });
      add('deriveBits', 2, function (a, k, bits) { return derive(a, k, bits, 'deriveBits'); });
      add('deriveKey', 5, function (a, k, want, ext, uses) {
        var g = algo(want), bits;
        if (g === 'PBKDF2' || g === 'HKDF') throw fail('NotSupportedError', 'cannot derive such a key');
        bits = keyAlg(want).length;
        return importKey('raw', derive(a, k, bits, 'deriveKey'), want, ext, uses);
      });
      add('wrapKey', 4, function (fmt, k, wk, a) {
        var d = exportKey(fmt, k);
        return aes(true, a, wk, fmt === 'jwk' ? utf8enc(JSON.stringify(d)) : d, 'wrapKey');
      });
      add('unwrapKey', 7, function (fmt, d, uk, a, ka, ext, uses) {
        var r = aes(false, a, uk, d, 'unwrapKey');
        if (fmt === 'jwk') { try { r = JSON.parse(win.__nsdecode(r)); } catch (e) { throw fail('DataError', 'wrapped key is not JSON'); } }
        return importKey(fmt, r, ka, ext, uses);
      });
    }
    /* public key algorithms (RSA, ECDSA, ECDH) are not there: refused with
     * NotSupportedError, as the standard has it */
    function Crypto() {}
    function SubtleCrypto() {}
    Object.keys(subtle).forEach(function (k) { SubtleCrypto.prototype[k] = subtle[k]; });
    subtle = Object.create(SubtleCrypto.prototype);
    Crypto.prototype = { getRandomValues: getRandomValues, randomUUID: randomUUID, subtle: subtle };
    def(win, 'CryptoKey', CryptoKey);
    force(win, 'crypto', new Crypto());
    def(win, 'Crypto', Crypto);
    def(win, 'SubtleCrypto', SubtleCrypto);
    def(win, 'isSecureContext', /^https:|^file:/.test(String(win.location && win.location.protocol)));
  })();
  /* element.style: NetSurf returned a new empty object on every access, so
   * every inline style change was lost.  This one lives in the element's
   * style attribute (changes to it trigger restyle and relayout). */
  (function () {
    var EP0 = Object.getPrototypeOf(doc.createElement('div'));
    while (EP0 && !Object.prototype.hasOwnProperty.call(EP0, 'style')) EP0 = Object.getPrototypeOf(EP0);
    if (!EP0) EP0 = EP;
    if (!EP0) return;
    /* (each name is worked out once: scripts set many styles) */
    var HYPH = Object.create(null), nhyph = 0;
    function hyph(n) {
      var h = HYPH[n];
      if (h !== undefined) return h;
      if (n === 'cssFloat') h = 'float';
      else if (n.slice(0, 2) === '--') return n; /* custom properties keep their case */
      else if (n.indexOf('-') >= 0) h = n.toLowerCase();
      else {
        h = n.replace(/[A-Z]/g, function (c) { return '-' + c.toLowerCase(); });
        if (/^(webkit|moz|ms|o)-/.test(h)) h = '-' + h;
      }
      if (nhyph < 1000) { nhyph++; HYPH[n] = h; }
      return h;
    }
    /* numbers as browsers write them: 0.55 for .55 (jQuery 1 tests
     * style.opacity for just that before it trusts opacity at all) */
    function num(n, v) {
      return v.indexOf('.') < 0 || !/(^|[^\w.)])[+]?\.\d/.test(v) || n.slice(0, 2) === '--' || /["']|url\(/i.test(v) ? v :
        v.replace(/(^|[^\w.)])\+?(\.\d)/g, '$10$2');
    }
    /* split declarations, respecting quotes and parentheses */
    function decl(out, cur) {
      var c = cur.indexOf(':');
      if (c <= 0) return;
      var name = cur.slice(0, c).trim(), val = cur.slice(c + 1).trim(), imp = false;
      if (name.slice(0, 2) !== '--') name = name.toLowerCase();
      if (val.indexOf('!') >= 0) {
        var m = /\s*!\s*important\s*$/i.exec(val);
        if (m) { imp = true; val = val.slice(0, m.index).trim(); }
      }
      if (name && val !== '') {
        for (var k = 0; k < out.length; k++) if (out[k].n === name) { out.splice(k, 1); break; }
        out.push({ n: name, v: num(name, val), i: imp });
      }
    }
    function parse(text) {
      var out = [], depth = 0, q = '', i, ch;
      text = String(text || '');
      /* common case: no quotes or brackets, so ';' always ends one */
      if (!/["'(]/.test(text)) {
        var parts = text.split(';');
        for (i = 0; i < parts.length; i++) decl(out, parts[i]);
        return out;
      }
      var start = 0;
      for (i = 0; i <= text.length; i++) {
        ch = text.charAt(i);
        if (i === text.length || (ch === ';' && !depth && !q)) {
          decl(out, text.slice(start, i));
          start = i + 1;
          continue;
        }
        if (q) { if (ch === q && text.charAt(i - 1) !== '\\') q = ''; }
        else if (ch === '"' || ch === "'") q = ch;
        else if (ch === '(') depth++;
        else if (ch === ')' && depth) depth--;
      }
      return out;
    }
    function one(d) { return d.n + ': ' + d.v + (d.i ? ' !important;' : ';'); }
    function serialize(list) {
      var t = '';
      for (var i = 0; i < list.length; i++) t += (i ? ' ' : '') + one(list[i]);
      return t;
    }
    /* values no browser takes: setting one leaves the old value as it is.
     * (Not all that this engine does not know, a page may read it back.) */
    var COLOURS = {}, ncol = 0;
    function wrong(n, v) {
      var c = v.charCodeAt(v.length - 1), k;
      if (n.charCodeAt(0) === 45 && n.charCodeAt(1) === 45) return false;
      if (/(^|-)color$/.test(n)) {
        if (!/^#?[\w.%-]+$/.test(v)) return false;
        if (COLOURS[k = '$' + v] === undefined) {
          if (ncol++ > 500) { COLOURS = {}; ncol = 0; }
          COLOURS[k] = /^(inherit|initial|unset|revert|revert-layer|auto|currentcolor|transparent|-\w.*|(accent|active|background|button|canvas|field|gray|highlight|info|inactive|link|mark|menu|scrollbar|select|threed|visited|window|appworkspace|captiontext)\w*)$/i.test(v) ||
            typeof win.__nscss_supports !== 'function' || !!win.__nscss_supports('color:' + v);
        }
        return !COLOURS[k];
      }
      if (c >= 48 && c <= 57)	/* a number, no unit */
        return /^[-+]?[\d.]+$/.test(v) && Number(v) !== 0 && doc.compatMode !== 'BackCompat' &&
          /^((min-|max-)?(width|height)|top|left|right|bottom|(margin|padding)(-(top|left|right|bottom))?|border-([a-z]+-)*(width|radius)|font-size)$/.test(n);
      return /^(NaN|undefined|null|Infinity|-Infinity)(px|%|r?em|v[hw])?$/.test(v) &&
        /^((min-|max-)?(width|height)|top|left|right|bottom|margin.*|padding.*|border.*|font-size|opacity|z-index|transform|line-height|display|position|visibility|overflow.*)$/.test(n);
    }
    var cache = new WeakMap();
    function Decl(el) { this._el = el; }
    Decl.prototype = {
      /* parsed declarations, cached against the attribute text: React
       * and friends set one property at a time, many per element */
      _get: function () {
        var t = this._el.getAttribute('style');
        if (t !== this._t || !this._l) { this._t = t; this._l = parse(t); this._s = false; }
        return this._l;
      },
      /* t: the text of this._l.  _s: the attribute is just that text */
      _put: function (t) {
        var old = this._t;
        this._t = t === '' ? null : t; this._s = true;
        if (t === '') { if (old !== null) this._el.removeAttribute('style'); }
        else if (t !== old) this._el.setAttribute('style', t);
      },
      _find: function (n) { var l = this._get(), i; n = hyph(String(n)); for (i = 0; i < l.length; i++) if (l[i].n === n) return l[i]; return null; },
      getPropertyValue: function (n) { var d = this._find(n); return d ? d.v : ''; },
      getPropertyPriority: function (n) { var d = this._find(n); return d && d.i ? 'important' : ''; },
      setProperty: function (n, v, pri) {
        n = hyph(String(n));
        v = v === null || v === undefined ? '' : String(v).trim();
        var l = this._get(), i;
        for (i = 0; i < l.length; i++) if (l[i].n === n) break;
        if (v === '') { if (i < l.length) { l.splice(i, 1); this._put(serialize(l)); } return; }
        if (/[;{}]/.test(v) && /[;{}]/.test(v.replace(/"[^"]*"|'[^']*'|\([^)]*\)/g, ''))) return; /* invalid value */
        v = num(n, v);
        if (wrong(n, v)) return;
        var imp = pri ? String(pri).toLowerCase() === 'important' : false, d = { n: n, v: v, i: imp };
        if (i === l.length) {
          l.push(d);
          this._put(this._s && this._t ? this._t + ' ' + one(d) : serialize(l));
        } else if (!this._s || l[i].v !== v || l[i].i !== imp) {
          l[i] = d;
          this._put(serialize(l));
        }
      },
      removeProperty: function (n) { var old = this.getPropertyValue(n); this.setProperty(n, ''); return old; },
      item: function (i) { var l = this._get(); return l[i] ? l[i].n : ''; },
      get length() { return this._get().length; },
      get cssText() { return serialize(this._get()); },
      set cssText(t) { this._get(); this._l = parse(t); this._put(serialize(this._l)); },
      get parentRule() { return null; }
    };
    Object.defineProperty(Decl.prototype, Symbol.toStringTag, { value: 'CSSStyleDeclaration', configurable: true });
    var DP0 = Decl.prototype;
    function styleOf(el) {
      var px = cache.get(el);
      if (px) return px;
      var d = new Decl(el);
      px = new Proxy(d, {
        get: function (t, k) {
          if (typeof k === 'symbol') return t[k];
          if (k in DP0 || k === '_el') { var v = t[k]; return typeof v === 'function' ? v.bind(t) : v; }
          if (/^\d+$/.test(k)) return t.item(Number(k)) || undefined;
          var pv = t.getPropertyValue(k);
          return pv === '' && !win.__nsCssProp(k) ? undefined : pv;
        },
        set: function (t, k, v) {
          if (typeof k === 'symbol') { t[k] = v; return true; }
          if (k === 'cssText') { t.cssText = v; return true; }
          if (k in DP0 || k === '_el') return true;
          t.setProperty(k, v);
          return true;
        },
        has: function (t, k) { return typeof k === 'string' && (k in DP0 || win.__nsCssProp(k)); },
        ownKeys: function (t) { return t._get().map(function (d, i) { return String(i); }); },
        getOwnPropertyDescriptor: function (t, k) { var n = t.item(Number(k)); return /^\d+$/.test(k) && n ? { value: n, enumerable: true, configurable: true } : undefined; },
        getPrototypeOf: function () { return DP0; }
      });
      cache.set(el, px);
      return px;
    }
    Object.defineProperty(EP0, 'style', { configurable: true, enumerable: true,
      get: function () { return styleOf(this); },
      set: function (v) { styleOf(this).cssText = v; } });
    force(win, 'CSSStyleDeclaration', Decl);
    win.__nsStyleOf = styleOf;
  })();
  /* ---- Web Animations (element.animate) ----
   * No frames are drawn in between (that would cost CPU this device does
   * not have): an animation keeps the underlying style while it runs and
   * finishes on time, with its events and promises; fill forwards/both
   * then holds the last keyframe (written to the inline style, removed
   * again on cancel).  Libraries such as Motion commit their end values
   * from onfinish, so content they fade in does appear. */
  (function () {
    var ET = win.EventTarget, EPa = win.Element && win.Element.prototype;
    if (!ET || !EPa) return;
    var SKIP = { offset: 1, easing: 1, composite: 1 };
    function now() { return win.performance && win.performance.now ? win.performance.now() : Date.now(); }
    function frames(kf) {
      if (!kf) return [];
      if (Array.isArray(kf)) return kf.map(function (f) { return f || {}; });
      if (typeof kf !== 'object') return [];
      /* property-indexed form: { opacity: [0, 1], transform: 'x' } */
      var n = 0, k, out = [];
      for (k in kf) if (!SKIP[k]) n = Math.max(n, Array.isArray(kf[k]) ? kf[k].length : 1);
      for (var i = 0; i < n; i++) {
        var f = {};
        for (k in kf) {
          if (SKIP[k]) continue;
          var v = kf[k];
          if (Array.isArray(v)) { if (v.length === 1 && i === n - 1) f[k] = v[0]; else if (v.length === n) f[k] = v[i]; else if (i === n - 1) f[k] = v[v.length - 1]; }
          else if (i === n - 1) f[k] = v;
        }
        out.push(f);
      }
      return out;
    }
    /* the values the effect ends on, per property */
    function endValues(list, reversed) {
      var r = {}, i, k, f;
      if (reversed) { for (i = list.length - 1; i >= 0; i--) { f = list[i]; for (k in f) if (!SKIP[k] && !(k in r)) r[k] = f[k]; } }
      else { for (i = 0; i < list.length; i++) { f = list[i]; for (k in f) if (!SKIP[k]) r[k] = f[k]; } }
      return r;
    }
    function apply(el, vals, keep) {
      if (!el || !el.style) return;
      for (var k in vals) {
        var v = vals[k];
        if (v === null || v === undefined) continue;
        if (typeof v === 'number' && k !== 'opacity' && k !== 'zIndex' && k !== 'flexGrow' && k !== 'flexShrink' && k !== 'order' && k !== 'fontWeight' && k !== 'lineHeight') v = v + 'px';
        if (keep && !(k in keep)) keep[k] = el.style[k];
        try { if (k.slice(0, 2) === '--') el.style.setProperty(k, String(v)); else el.style[k] = String(v); } catch (x) { /* ignore */ }
      }
    }
    function timing(o) {
      var t = typeof o === 'number' ? { duration: o } : (o && typeof o === 'object' ? o : {});
      var d = +t.duration; if (!(d >= 0)) d = 0;
      var it = t.iterations === undefined ? 1 : +t.iterations; if (!(it >= 0)) it = 1;
      return { duration: d, delay: +t.delay || 0, endDelay: +t.endDelay || 0, iterations: it,
        fill: t.fill || 'auto', easing: t.easing || 'linear', direction: t.direction || 'normal', id: t.id || '' };
    }
    function KeyframeEffect(target, kf, opts) {
      this.target = target || null;
      this._kf = frames(kf);
      this._t = timing(opts);
      this.pseudoElement = (opts && opts.pseudoElement) || null;
      this.composite = (opts && opts.composite) || 'replace';
    }
    KeyframeEffect.prototype = {
      getKeyframes: function () { return this._kf.map(function (f) { var o = {}; for (var k in f) o[k] = f[k]; return o; }); },
      setKeyframes: function (kf) { this._kf = frames(kf); },
      getTiming: function () { var t = this._t; return { duration: t.duration, delay: t.delay, endDelay: t.endDelay, iterations: t.iterations, fill: t.fill, easing: t.easing, direction: t.direction }; },
      getComputedTiming: function () {
        var t = this._t, a = this._anim, ct = a ? a.currentTime : null, end = t.delay + t.duration * t.iterations + t.endDelay;
        var p = null;
        if (ct !== null && t.duration > 0 && ct >= t.delay) p = Math.min(1, (ct - t.delay) / (t.duration * (t.iterations || 1)));
        return { duration: t.duration, delay: t.delay, endDelay: t.endDelay, iterations: t.iterations, fill: t.fill, easing: t.easing, direction: t.direction,
          activeDuration: t.duration * t.iterations, endTime: end, localTime: ct, progress: p, currentIteration: p === null ? null : 0 };
      },
      updateTiming: function (o) { if (o) for (var k in o) if (k in this._t) this._t[k] = o[k]; }
    };
    function Animation(effect) {
      try { ET.call(this); } catch (x) { /* ignore */ }
      this.effect = effect || null;
      if (effect) effect._anim = this;
      this.id = effect && effect._t ? effect._t.id : '';
      this.timeline = doc.timeline || null;
      this.playbackRate = 1;
      this.onfinish = null; this.oncancel = null; this.onremove = null;
      this._rs = 'active';
      this._state = 'idle'; this._start = null; this._hold = null; this._timer = 0; this._kept = null;
      this._newPromises();
    }
    Animation.prototype = Object.create(ET.prototype);
    Animation.prototype.constructor = Animation;
    var running = [];
    function endTime(a) { var t = a.effect && a.effect._t; return t ? t.delay + t.duration * t.iterations + t.endDelay : 0; }
    Object.defineProperties(Animation.prototype, {
      playState: { get: function () { return this._state; }, configurable: true },
      pending: { get: function () { return false; }, configurable: true },
      replaceState: { get: function () { return this._rs; }, configurable: true },
      startTime: { get: function () { return this._start; }, set: function (v) { this._start = v === null ? null : +v; }, configurable: true },
      currentTime: {
        get: function () {
          if (this._state === 'idle') return null;
          if (this._hold !== null) return this._hold;
          return this._start === null ? null : (now() - this._start) * this.playbackRate;
        },
        set: function (v) {
          v = +v;
          if (this._state === 'paused' || this._state === 'finished') this._hold = v;
          else { this._start = now() - v / (this.playbackRate || 1); this._arm(); }
        }, configurable: true },
      _newPromises: { value: function () {
        var me = this;
        this.finished = new Promise(function (res, rej) { me._res = res; me._rej = rej; });
        this.finished.catch(function () {});
        this.ready = Promise.resolve(this);
      }, writable: true, configurable: true },
      _fire: { value: function (type) {
        var e;
        try { e = new win.Event(type); } catch (x) { return; }
        try { Object.defineProperty(e, 'currentTime', { value: this.currentTime }); Object.defineProperty(e, 'timelineTime', { value: now() }); } catch (x) { /* ignore */ }
        var h = this['on' + type];
        try { this.dispatchEvent(e); } catch (x) { /* ignore */ }
        if (typeof h === 'function') try { h.call(this, e); } catch (x) { if (win.console) console.error(x); }
      }, configurable: true },
      _arm: { value: function () {
        var me = this, t = this.effect && this.effect._t;
        if (this._timer) clearTimeout(this._timer);
        this._timer = 0;
        if (!t || t.iterations === Infinity || this._state !== 'running') return;
        var left = endTime(this) - (this.currentTime || 0);
        if (this.playbackRate < 0) left = this.currentTime || 0;
        left = left / Math.abs(this.playbackRate || 1);
        if (left > 5000) left = 5000;
        this._timer = setTimeout(function () { me._timer = 0; me._done(); }, left > 0 ? left : 0);
      }, configurable: true },
      _done: { value: function () {
        if (this._state !== 'running') return;
        this._hold = this.playbackRate < 0 ? 0 : endTime(this);
        this._state = 'finished';
        var i = running.indexOf(this); if (i >= 0) running.splice(i, 1);
        var ef = this.effect, t = ef && ef._t;
        if (ef && ef.target && t && (t.fill === 'forwards' || t.fill === 'both')) {
          this._kept = this._kept || {};
          apply(ef.target, endValues(ef._kf, (this.playbackRate < 0) !== (t.direction === 'reverse')), this._kept);
        }
        var me = this;
        /* finish event and promise in a task after the current one */
        setTimeout(function () { if (me._state !== 'finished') return; me._res(me); me._fire('finish'); }, 0);
      }, configurable: true },
      play: { value: function () {
        if (this._state === 'running') return;
        var from = this._state === 'paused' ? (this._hold || 0) : (this.playbackRate < 0 ? endTime(this) : 0);
        if (this._state === 'finished') this._newPromises();
        this._state = 'running'; this._hold = null;
        this._start = now() - from / (this.playbackRate || 1);
        if (running.indexOf(this) < 0) running.push(this);
        this._arm();
      }, writable: true, configurable: true },
      pause: { value: function () {
        if (this._state === 'idle' && !this.effect) return;
        this._hold = this.currentTime || 0;
        if (this._timer) clearTimeout(this._timer);
        this._timer = 0; this._state = 'paused';
      }, writable: true, configurable: true },
      finish: { value: function () {
        if (this.playbackRate === 0 || (this.effect && this.effect._t.iterations === Infinity)) throw win.__nsDOMErr ? win.__nsDOMErr('InvalidStateError') : new Error('InvalidStateError');
        if (this._timer) clearTimeout(this._timer);
        this._timer = 0; this._state = 'running'; this._done();
      }, writable: true, configurable: true },
      cancel: { value: function () {
        if (this._state === 'idle') return;
        if (this._timer) clearTimeout(this._timer);
        this._timer = 0;
        var i = running.indexOf(this); if (i >= 0) running.splice(i, 1);
        var ef = this.effect;
        if (this._kept && ef && ef.target) { apply(ef.target, this._kept); this._kept = null; }
        var was = this._state;
        this._state = 'idle'; this._hold = null; this._start = null;
        if (was !== 'finished') { var e; try { e = win.__nsDOMErr ? win.__nsDOMErr('AbortError') : new Error('AbortError'); } catch (x) { e = new Error('AbortError'); } this._rej(e); }
        this._newPromises();
        this._fire('cancel');
      }, writable: true, configurable: true },
      reverse: { value: function () { this.playbackRate = -this.playbackRate; if (this._state === 'finished' || this._state === 'idle') { this._state = 'idle'; this.play(); } else this._arm(); }, writable: true, configurable: true },
      updatePlaybackRate: { value: function (r) { this.playbackRate = +r; this._arm(); }, writable: true, configurable: true },
      commitStyles: { value: function () { var ef = this.effect; if (ef && ef.target) apply(ef.target, endValues(ef._kf, this.playbackRate < 0)); }, writable: true, configurable: true },
      persist: { value: function () { this._rs = 'persisted'; }, writable: true, configurable: true }
    });
    try { Object.defineProperty(Animation.prototype, Symbol.toStringTag, { value: 'Animation', configurable: true }); } catch (x) { /* ignore */ }
    force(win, 'KeyframeEffect', KeyframeEffect);
    force(win, 'Animation', Animation);
    if (!doc.timeline) try { Object.defineProperty(doc, 'timeline', { value: { get currentTime() { return now(); } }, configurable: true }); } catch (x) { /* ignore */ }
    force(EPa, 'animate', function animate(kf, opts) {
      var a = new Animation(new KeyframeEffect(this, kf, opts));
      a.play();
      return a;
    });
    force(EPa, 'getAnimations', function () { var el = this; return running.filter(function (a) { return a.effect && a.effect.target === el; }); });
    force(doc, 'getAnimations', function () { return running.slice(); });
  })();
  /* on* attributes set from script (setAttribute('onload', code)): NetSurf
   * compiles handler attributes only for parsed elements, so set the handler
   * property too.  The first-character test keeps the hot path cheap. */
  (function () {
    if (!EP || typeof EP.setAttribute !== 'function') return;
    var sa = EP.setAttribute, ra = EP.removeAttribute;
    function handler(el, k, v) {
      if (!(k in el)) return;
      var f = null;
      try { f = new Function('event', String(v)); } catch (e) { if (win.console) console.error(k + ' attribute: ' + e); }
      try { el[k] = f; } catch (e) { /* ignore */ }
    }
    force(EP, 'setAttribute', function setAttribute(n, v) {
      var r = sa.call(this, n, v);
      if (typeof n === 'string' && n.length > 2 && (n.charCodeAt(0) | 32) === 111 && (n.charCodeAt(1) | 32) === 110)
        handler(this, n.toLowerCase(), v);
      return r;
    });
    force(EP, 'removeAttribute', function removeAttribute(n) {
      var r = ra.call(this, n);
      if (typeof n === 'string' && n.length > 2 && (n.charCodeAt(0) | 32) === 111 && (n.charCodeAt(1) | 32) === 110) {
        var k = n.toLowerCase();
        if (k in this) try { this[k] = null; } catch (e) { /* ignore */ }
      }
      return r;
    });
  })();
  /* ---- SVG elements: an SVGElement prototype between them and Element
   * (dukky gives SVG-namespace elements __nsSVGProto), with the parts of
   * the SVG DOM scripts use most ---- */
  (function () {
    if (!EP) return;
    var HEP = Object.getPrototypeOf(doc.createElement('div'));
    while (HEP && !Object.prototype.hasOwnProperty.call(HEP, 'dataset') && HEP !== EP) HEP = Object.getPrototypeOf(HEP);
    var SP = Object.create(EP);
    function SVGElement() { throw new TypeError('Illegal constructor'); }
    SVGElement.prototype = SP;
    Object.defineProperty(SP, 'constructor', { value: SVGElement, configurable: true, writable: true });
    if (win.__nsStyleOf) Object.defineProperty(SP, 'style', { configurable: true, enumerable: true,
      get: function () { return win.__nsStyleOf(this); }, set: function (v) { win.__nsStyleOf(this).cssText = v; } });
    ['dataset', 'focus', 'blur', 'tabIndex'].forEach(function (k) {
      var d = HEP && HEP !== EP && Object.getOwnPropertyDescriptor(HEP, k);
      if (d) Object.defineProperty(SP, k, d);
    });
    var UNITS = { '': 1, '%': 2, em: 3, ex: 4, px: 5, cm: 6, mm: 7, 'in': 8, pt: 9, pc: 10 };
    function length(el, name) {
      function parse() {
        var v = el.getAttribute(name), m = /^\s*([+-]?(?:\d+\.?\d*|\.\d+)(?:e[+-]?\d+)?)\s*(%|em|ex|px|cm|mm|in|pt|pc)?\s*$/i.exec(v || '');
        return m ? { n: parseFloat(m[1]), u: (m[2] || '').toLowerCase() } : { n: 0, u: '' };
      }
      var L = {
        get unitType() { return UNITS[parse().u] || 1; },
        get valueInSpecifiedUnits() { return parse().n; },
        set valueInSpecifiedUnits(v) { el.setAttribute(name, v + parse().u); },
        get value() { var p = parse(); return p.u === 'in' ? p.n * 96 : p.u === 'cm' ? p.n * 96 / 2.54 : p.u === 'mm' ? p.n * 96 / 25.4 : p.u === 'pt' ? p.n * 4 / 3 : p.u === 'pc' ? p.n * 16 : p.n; },
        set value(v) { el.setAttribute(name, String(v)); },
        get valueAsString() { var v = el.getAttribute(name); return v === null ? '0' : v; },
        set valueAsString(v) { el.setAttribute(name, String(v)); },
        newValueSpecifiedUnits: function (t, v) { var u = Object.keys(UNITS).filter(function (k) { return UNITS[k] === t; })[0] || ''; el.setAttribute(name, v + u); },
        convertToSpecifiedUnits: function () {}
      };
      return { baseVal: L, animVal: L };
    }
    ['x', 'y', 'width', 'height', 'cx', 'cy', 'r', 'rx', 'ry', 'x1', 'y1', 'x2', 'y2', 'fx', 'fy'].forEach(function (k) {
      Object.defineProperty(SP, k, { configurable: true, get: function () { return length(this, k); } });
    });
    Object.defineProperty(SP, 'ownerSVGElement', { configurable: true, get: function () {
      for (var p = this.parentNode; p && p.nodeType === 1; p = p.parentNode) if (p.namespaceURI === SVGNS && p.localName === 'svg') return p;
      return null;
    } });
    Object.defineProperty(SP, 'viewportElement', { configurable: true, get: function () { return this.ownerSVGElement; } });
    var SVGNS = 'http://www.w3.org/2000/svg';
    function textLen(el) { return String(el.textContent || '').length; }
    SP.getNumberOfChars = function () { return textLen(this); };
    SP.getComputedTextLength = function () {
      var fs = parseFloat(this.getAttribute('font-size')) || 16;
      return textLen(this) * fs * 0.5;
    };
    SP.getSubStringLength = function (a, n) { return this.getComputedTextLength() / Math.max(1, textLen(this)) * n; };
    SP.getBBox = function () {
      var r = this.getBoundingClientRect ? this.getBoundingClientRect() : null;
      if (r && (r.width || r.height)) return { x: r.left, y: r.top, width: r.width, height: r.height };
      var n = function (el, k) { return parseFloat(el.getAttribute(k)) || 0; };
      if (this.localName === 'circle') { var c = n(this, 'r'); return { x: n(this, 'cx') - c, y: n(this, 'cy') - c, width: 2 * c, height: 2 * c }; }
      return { x: n(this, 'x'), y: n(this, 'y'), width: n(this, 'width'), height: n(this, 'height') };
    };
    SP.getCTM = SP.getScreenCTM = function () { return { a: 1, b: 0, c: 0, d: 1, e: 0, f: 0, inverse: function () { return this; }, multiply: function (m) { return m; } }; };
    SP.createSVGPoint = function () { return { x: 0, y: 0, matrixTransform: function () { return { x: this.x, y: this.y }; } }; };
    SP.beginElement = SP.endElement = function () {};
    /* (animations do not run here; the state is kept for pages that ask) */
    SP.pauseAnimations = function () { this.__nsPaused = true; };
    SP.unpauseAnimations = function () { this.__nsPaused = false; };
    SP.animationsPaused = function () { return !!this.__nsPaused; };
    SP.getCurrentTime = function () { return 0; };
    SP.setCurrentTime = function () {};
    force(win, 'SVGElement', SVGElement);
    ['SVGSVGElement', 'SVGGraphicsElement', 'SVGRectElement', 'SVGTextContentElement', 'SVGTextElement', 'SVGPathElement', 'SVGGElement', 'SVGCircleElement'].forEach(function (k) {
      var C = function () { throw new TypeError('Illegal constructor'); };
      C.prototype = SP;
      force(win, k, C);
    });
    def(win, '__nsSVGProto', SP);

    /* XML documents in <iframe>/<object>: parsed natively (expat) from the
     * frame's content when it finished loading (see the native load
     * event); XHTML documents run their scripts once, if well-formed and
     * in the XHTML namespace */
    if (typeof win.__nsframexml !== 'function') return;
    var XHTMLNS = 'http://www.w3.org/1999/xhtml';
    var docs = new WeakMap();
    function frameDoc(el) {
      if (docs.has(el)) return docs.get(el);
      var r = win.__nsframexml(el), d;
      if (r === undefined) return null;
      if (r === false) {
        try {
          d = doc.implementation.createDocument('http://www.mozilla.org/newlayout/xml/parsererror.xml', 'parsererror', null);
          d.documentElement.textContent = 'XML Parsing Error: not well-formed';
        } catch (e) { d = null; }
      } else d = r;
      docs.set(el, d);
      return d;
    }
    function runScripts(el, d) {
      if (!d || !d.documentElement || d.documentElement.namespaceURI !== XHTMLNS) return;
      var list = [];
      (function walk(n) { for (var c = n.firstChild; c; c = c.nextSibling) if (c.nodeType === 1) { if (c.localName === 'script' && c.namespaceURI === XHTMLNS) list.push(c); walk(c); } })(d);
      for (var i = 0; i < list.length; i++) {
        var t = list[i].getAttribute('type');
        if (t && !/^(text|application)\/(x-)?(java|ecma)script$/i.test(t)) continue;
        try { (new Function('window', 'self', 'parent', 'top', 'document', list[i].textContent))(win, win, win, win.top || win, d); }
        catch (e) { if (win.console) console.error('XHTML frame script: ' + e); }
      }
    }
    /* the iframe of this page that a document is in, or null */
    var frameOf = new WeakMap();
    Object.defineProperty(win, '__nsframeof', { configurable: true, value: function (d) {
      var el = frameOf.get(d);
      return el && el.isConnected && el.contentDocument === d ? el : null;
    } });
    [doc.createElement('iframe'), doc.createElement('object'), doc.createElement('embed')].forEach(function (proto) {
      var P = Object.getPrototypeOf(proto), nat = null;
      for (var q = P; q && !nat; q = Object.getPrototypeOf(q)) nat = Object.getOwnPropertyDescriptor(q, 'contentDocument') || null;
      Object.defineProperty(P, 'contentDocument', { configurable: true, enumerable: true, get: function () {
        /* another origin's page is closed to this one */
        if (this.localName === 'iframe' && win.__nsframeurl && win.__nsframeurl(this) === false) return null;
        var d = inner.call(this);
        if (d && this.localName === 'iframe') frameOf.set(d, this);
        return d;
      } });
      var inner = function () {
        var d = nat && nat.get ? nat.get.call(this) : null;
        d = d || (win.__nsframexml ? frameDoc(this) : null);
        return d || (this.localName === 'iframe' && win.__nsblankdoc ? win.__nsblankdoc(this) : null);
      };
      P.getSVGDocument = function () { return this.contentDocument; };
    });
    /* on load: a fresh document for the new content; scripts run before
     * the element's own load handlers */
    doc.addEventListener('load', function (e) {
      var el = e.target, n = el && el.localName;
      if (n !== 'iframe' && n !== 'object' && n !== 'embed') return;
      docs.delete(el);
      var d = frameDoc(el);
      if (d && d.nodeType === 9 && d !== el.contentDocument) return;
      runScripts(el, d && (el.ownerDocument !== d) ? d : null);
    }, true);
  })();
  /* ES modules: <script type="module">, static and dynamic import, import
   * maps.  The import graph is fetched first, its sources registered with
   * the engine (__nsmodule_define), then the module runs via import(). */
  (function () {
    if (typeof win.__nsmodule_define !== 'function') return;
    var imap = null, srcP = {}, pending = 0, waiters = [];
    function baseURL(b) { return /^[a-z][a-z0-9+.\-]*:/i.test(b || '') ? b : String(doc.baseURI || win.location.href); }
    function loadMap() {
      if (imap) return imap;
      imap = { imports: {}, scopes: {} };
      try {
        var els = doc.querySelectorAll('script[type="importmap"]'), base = String(doc.baseURI || win.location.href);
        /* URL-like specifier keys ("/x.js", "./x/", "https:...") are
         * resolved against the base URL, as specifiers are on lookup */
        var keyOf = function (k) { return /^(\.{0,2}\/|[a-z][a-z0-9+.\-]*:)/i.test(k) ? new URL(k, base).href : k; };
        for (var i = 0; i < els.length; i++) {
          var j = JSON.parse(els[i].textContent || '{}'), k, sc;
          for (k in j.imports || {}) imap.imports[keyOf(k)] = new URL(j.imports[k], base).href;
          for (sc in j.scopes || {}) {
            var su = new URL(sc, base).href, t = imap.scopes[su] = imap.scopes[su] || {};
            for (k in j.scopes[sc]) t[keyOf(k)] = new URL(j.scopes[sc][k], base).href;
          }
        }
      } catch (e) { if (win.console) console.error('import map: ' + e); }
      return imap;
    }
    function lookup(key, table) {
      if (Object.prototype.hasOwnProperty.call(table, key)) return table[key];
      var best = null;
      for (var k in table) if (k.charAt(k.length - 1) === '/' && key.indexOf(k) === 0 && (!best || k.length > best.length)) best = k;
      return best ? table[best] + key.slice(best.length) : null;
    }
    function resolve(spec, base) {
      spec = String(spec); base = baseURL(base);
      var map = loadMap(), urlish = /^(\.{0,2}\/|[a-z][a-z0-9+.\-]*:)/i.test(spec);
      var asURL = urlish ? new URL(spec, base).href : null, key = asURL || spec, r = null;
      var scopes = Object.keys(map.scopes).filter(function (sc) { return base.indexOf(sc) === 0; }).sort(function (a, b) { return b.length - a.length; });
      for (var i = 0; i < scopes.length && !r; i++) r = lookup(key, map.scopes[scopes[i]]);
      if (!r) r = lookup(key, map.imports);
      if (r) return r;
      if (asURL) return asURL;
      throw new TypeError('Failed to resolve module specifier "' + spec + '". Relative references must start with either "/", "./", or "../".');
    }
    Object.defineProperty(win, '__nsresolve', { configurable: true, value: resolve });
    /* one C pass finds the static imports and turns import() into
     * __nsimport(import.meta.url, ...) so it uses the graph loader */
    var depsOf = {};
    function source(url, given) {
      if (srcP[url]) return srcP[url];
      var p = given !== undefined ? Promise.resolve(String(given)) :
        win.fetch(url).then(function (r) {
          if (!r.ok) throw new TypeError('Failed to fetch module ' + url + ' (HTTP ' + r.status + ')');
          return r.text();
        });
      return (srcP[url] = p.then(function (t) {
        var sc = win.__nsmodscan(t);
        depsOf[url] = sc.slice(1);
        win.__nsmodule_define(url, sc[0] === null ? t : sc[0]);
      }));
    }
    function graph(url, given) {
      var seen = {}, n = 0;
      return new Promise(function (res, rej) {
        function visit(u, g) {
          if (seen[u]) return;
          seen[u] = true; n++;
          source(u, g).then(function () {
            depsOf[u].forEach(function (d) { var r; try { r = resolve(d, u); } catch (e) { return; } visit(r); });
            if (--n === 0) res();
          }, rej);
        }
        visit(url, given);
      });
    }
    function done() { if (--pending === 0) { var w = waiters; waiters = []; w.forEach(function (f) { f(); }); } }
    function report(url, e) { if (win.console) console.error('module ' + url + ': ' + (e && e.name ? e.name + ': ' + e.message + (e.stack ? ' @ ' + String(e.stack).replace(/\n/g, ' | ').slice(0, 400) : '') : e)); }
    /* module scripts run in document order: their imports load in
     * parallel, but each one's code waits for the one before it (an
     * inline module may call what an earlier module defines) */
    var chain = Promise.resolve();
    function noop() {}
    var dataMods = 0;
    Object.defineProperty(win, '__nsRunModule', { configurable: true, value: function (url, text) {
      /* <script type="module" src="data:...">: a short name of its own */
      if (/^data:/i.test(url)) url = String(win.location.href).replace(/#.*/, '') + '#data-module-' + (++dataMods);
      pending++;
      var loaded = graph(url, text);
      loaded.then(null, noop);
      var p = chain.then(function () { return loaded; }).then(function () { return import(url); });
      chain = Promise.race([p.then(null, noop), new Promise(function (r) { setTimeout(r, 10000); })]);
      p.then(done, function (e) { report(url, e); done(); });
    } });
    Object.defineProperty(win, '__nsimport', { configurable: true, value: function (base, spec) {
      var url;
      try { url = resolve(spec, base); } catch (e) { return Promise.reject(e); }
      return graph(url).then(function () { return import(url); });
    } });
    /* modules run before DOMContentLoaded in browsers; their imports load
     * asynchronously here, so hold DOMContentLoaded/load for them (8s max) */
    var fireReady = win.__nsFireReady;
    if (typeof fireReady === 'function') {
      Object.defineProperty(win, '__nsFireReady', { configurable: true, value: function () {
        if (!pending) return fireReady.apply(this, arguments);
        var fired = false, go = function () { if (!fired) { fired = true; fireReady(); } };
        waiters.push(go);
        setTimeout(go, 8000);
      } });
    }
  })();
  /* Geolocation: behaves like a browser where the user declined access */
  (function () {
    var N = win.navigator;
    if (!N || N.geolocation) return;
    function GeolocationPositionError(code, msg) { this.code = code; this.message = msg; }
    GeolocationPositionError.PERMISSION_DENIED = 1; GeolocationPositionError.POSITION_UNAVAILABLE = 2; GeolocationPositionError.TIMEOUT = 3;
    GeolocationPositionError.prototype = { PERMISSION_DENIED: 1, POSITION_UNAVAILABLE: 2, TIMEOUT: 3 };
    function deny(err) { if (typeof err === 'function') setTimeout(function () { err(new GeolocationPositionError(1, 'User denied Geolocation')); }, 0); }
    var wid = 0;
    function Geolocation() {}
    Geolocation.prototype = {
      getCurrentPosition: function (ok, err) { if (typeof ok !== 'function') throw new TypeError("Failed to execute 'getCurrentPosition' on 'Geolocation': parameter 1 is not of type 'Function'."); deny(err); },
      watchPosition: function (ok, err) { if (typeof ok !== 'function') throw new TypeError("Failed to execute 'watchPosition' on 'Geolocation': parameter 1 is not of type 'Function'."); deny(err); return ++wid; },
      clearWatch: function () {}
    };
    force(N, 'geolocation', new Geolocation());
    def(win, 'Geolocation', Geolocation);
    def(win, 'GeolocationPositionError', GeolocationPositionError);
  })();
  /* Notifications: permission is denied (no web notification support yet) */
  (function () {
    if (win.Notification) return;
    function Notification(title) {
      if (!(this instanceof Notification)) throw new TypeError("Failed to construct 'Notification': Please use the 'new' operator.");
      this.title = String(title);
      var self = this;
      setTimeout(function () { if (typeof self.onerror === 'function') self.onerror(new Event('error')); }, 0);
    }
    Notification.permission = 'denied';
    Notification.maxActions = 0;
    Notification.requestPermission = function (cb) { if (typeof cb === 'function') setTimeout(function () { cb('denied'); }, 0); return Promise.resolve('denied'); };
    Notification.prototype = { close: function () {}, addEventListener: function () {}, removeEventListener: function () {} };
    force(win, 'Notification', Notification);
  })();
  /* Permissions API reflecting the above */
  if (win.navigator && !win.navigator.permissions) {
    /* what a page may keep: localStorage's 5 MB is all there is, and it
     * stays until the user clears it, which no page can ask for */
    force(win.navigator, 'storage', {
      estimate: function () {
        var n = 0, ls;
        try { ls = win.localStorage; for (var i = 0; i < ls.length; i++) { var k = ls.key(i); n += k.length + ls.getItem(k).length; } } catch (e) { /* none */ }
        return Promise.resolve({ quota: STORE_QUOTA, usage: n, usageDetails: {} });
      },
      persisted: function () { return Promise.resolve(false); },
      persist: function () { return Promise.resolve(false); }
    });
    force(win.navigator, 'permissions', { query: function (d) {
      var n = d && d.name, st = n === 'geolocation' || n === 'notifications' || n === 'push' || n === 'camera' || n === 'microphone' ? 'denied' : 'prompt';
      return Promise.resolve({ name: n, state: st, onchange: null, addEventListener: function () {}, removeEventListener: function () {} });
    } });
  }
  /* Streams: ReadableStream / WritableStream / TransformStream (core behaviour) */
  (function () {
    if (win.ReadableStream) return;
    function ReadableStream(src, strategy) {
      src = src || {};
      var self = this, q = [], waiting = [], closed = false, errored = null, pulling = false;
      var hwm = strategy && strategy.highWaterMark !== undefined ? strategy.highWaterMark : 1;
      this.locked = false;
      this._closedP = new Promise(function (res, rej) { self._closeRes = res; self._closeRej = rej; });
      this._closedP.catch(function () {});
      var ctl = {
        get desiredSize() { return errored ? null : closed ? 0 : hwm - q.length; },
        enqueue: function (c) {
          if (closed) throw new TypeError('Cannot enqueue a chunk into a closed stream');
          if (waiting.length) waiting.shift().res({ value: c, done: false }); else q.push(c);
        },
        close: function () {
          if (closed) throw new TypeError('The stream is already closed');
          closed = true;
          if (!q.length) { while (waiting.length) waiting.shift().res({ value: undefined, done: true }); self._closeRes(); }
        },
        error: function (e) { if (errored) return; errored = e || new Error('stream errored'); q = []; while (waiting.length) waiting.shift().rej(errored); self._closeRej(errored); }
      };
      function pull() {
        if (pulling || closed || errored || typeof src.pull !== 'function') return;
        pulling = true;
        Promise.resolve().then(function () { return src.pull(ctl); }).then(function () { pulling = false; if (waiting.length) pull(); }, function (e) { ctl.error(e); });
      }
      this._read = function () {
        if (errored) return Promise.reject(errored);
        if (q.length) {
          var v = q.shift();
          if (closed && !q.length) Promise.resolve().then(function () { self._closeRes(); });
          return Promise.resolve({ value: v, done: false });
        }
        if (closed) return Promise.resolve({ value: undefined, done: true });
        var p = new Promise(function (res, rej) { waiting.push({ res: res, rej: rej }); });
        pull();
        return p;
      };
      this._cancel = function (r) {
        q = []; closed = true;
        while (waiting.length) waiting.shift().res({ value: undefined, done: true });
        self._closeRes();
        return Promise.resolve(typeof src.cancel === 'function' ? src.cancel(r) : undefined).then(function () {});
      };
      Promise.resolve().then(function () { return typeof src.start === 'function' ? src.start(ctl) : undefined; })
        .then(function () { if (waiting.length || hwm > 0) pull(); }, function (e) { ctl.error(e); });
    }
    function Reader(stream) {
      if (stream.locked) throw new TypeError('ReadableStream is locked to a reader');
      stream.locked = true; this._s = stream; this.closed = stream._closedP;
    }
    Reader.prototype = {
      read: function () { return this._s ? this._s._read() : Promise.reject(new TypeError('Reader released')); },
      releaseLock: function () { if (this._s) { this._s.locked = false; this._s = null; } },
      cancel: function (r) { return this._s ? this._s._cancel(r) : Promise.resolve(); }
    };
    ReadableStream.prototype = {
      getReader: function () { return new Reader(this); },
      cancel: function (r) { if (this.locked) return Promise.reject(new TypeError('Cannot cancel a locked stream')); return this._cancel(r); },
      pipeTo: function (dest, opts) {
        var r = this.getReader(), w = dest.getWriter();
        function step() {
          return r.read().then(function (x) {
            if (x.done) { r.releaseLock(); return opts && opts.preventClose ? w.releaseLock() : w.close(); }
            return w.write(x.value).then(step);
          });
        }
        return step();
      },
      pipeThrough: function (t, opts) { this.pipeTo(t.writable, opts).catch(function () {}); return t.readable; },
      tee: function () {
        var r = this.getReader(), cs = [];
        function mk() { return new ReadableStream({ start: function (c) { cs.push(c); } }); }
        var a = mk(), b = mk();
        (function step() { r.read().then(function (x) { if (x.done) { cs.forEach(function (c) { c.close(); }); return; } cs.forEach(function (c) { c.enqueue(x.value); }); step(); }, function (e) { cs.forEach(function (c) { c.error(e); }); }); })();
        return [a, b];
      }
    };
    ReadableStream.prototype[Symbol.asyncIterator] = function () {
      var r = this.getReader();
      return { next: function () { return r.read(); }, return: function () { r.releaseLock(); return Promise.resolve({ done: true }); }, [Symbol.asyncIterator]: function () { return this; } };
    };
    ReadableStream.from = function (it) {
      var i = it[Symbol.asyncIterator] ? it[Symbol.asyncIterator]() : it[Symbol.iterator]();
      return new ReadableStream({ pull: function (c) { return Promise.resolve(i.next()).then(function (x) { if (x.done) c.close(); else c.enqueue(x.value); }); } });
    };
    function WritableStream(sink) {
      sink = sink || {};
      var self = this, chain = Promise.resolve(), closed = false;
      this.locked = false;
      var ctl = { error: function (e) { self._err = e; }, signal: { aborted: false, addEventListener: function () {} } };
      chain = chain.then(function () { return typeof sink.start === 'function' ? sink.start(ctl) : undefined; });
      this._write = function (c) {
        if (closed) return Promise.reject(new TypeError('Cannot write to a closed stream'));
        chain = chain.then(function () { if (self._err) throw self._err; return typeof sink.write === 'function' ? sink.write(c, ctl) : undefined; });
        return chain;
      };
      this._close = function () { closed = true; chain = chain.then(function () { return typeof sink.close === 'function' ? sink.close() : undefined; }); return chain; };
      this._abort = function (r) { closed = true; return Promise.resolve(typeof sink.abort === 'function' ? sink.abort(r) : undefined); };
    }
    function Writer(s) {
      if (s.locked) throw new TypeError('WritableStream is locked to a writer');
      s.locked = true; this._s = s; this.ready = Promise.resolve(); this.desiredSize = 1;
      this.closed = new Promise(function (res) { s._closedRes = res; });
    }
    Writer.prototype = {
      write: function (c) { return this._s._write(c); },
      close: function () { var s = this._s; return s._close().then(function () { if (s._closedRes) s._closedRes(); }); },
      abort: function (r) { return this._s._abort(r); },
      releaseLock: function () { if (this._s) { this._s.locked = false; this._s = null; } }
    };
    WritableStream.prototype = {
      getWriter: function () { return new Writer(this); },
      close: function () { return this._close(); },
      abort: function (r) { return this._abort(r); }
    };
    function TransformStream(tr) {
      tr = tr || {};
      var rc, self = this;
      this.readable = new ReadableStream({ start: function (c) { rc = c; } });
      var ctl = { enqueue: function (c) { rc.enqueue(c); }, error: function (e) { rc.error(e); }, terminate: function () { rc.close(); }, get desiredSize() { return rc.desiredSize; } };
      this.writable = new WritableStream({
        start: function () { return typeof tr.start === 'function' ? tr.start(ctl) : undefined; },
        write: function (c) { return typeof tr.transform === 'function' ? tr.transform(c, ctl) : ctl.enqueue(c); },
        close: function () { return Promise.resolve(typeof tr.flush === 'function' ? tr.flush(ctl) : undefined).then(function () { rc.close(); }); }
      });
    }
    function CountQueuingStrategy(o) { this.highWaterMark = o && o.highWaterMark; this.size = function () { return 1; }; }
    function ByteLengthQueuingStrategy(o) { this.highWaterMark = o && o.highWaterMark; this.size = function (c) { return c.byteLength; }; }
    function TextDecoderStream() { var d = new win.TextDecoder(); return new TransformStream({ transform: function (c, k) { k.enqueue(d.decode(c)); } }); }
    function TextEncoderStream() { var e = new win.TextEncoder(); return new TransformStream({ transform: function (c, k) { k.enqueue(e.encode(c)); } }); }
    force(win, 'ReadableStream', ReadableStream);
    force(win, 'WritableStream', WritableStream);
    force(win, 'TransformStream', TransformStream);
    force(win, 'CountQueuingStrategy', CountQueuingStrategy);
    force(win, 'ByteLengthQueuingStrategy', ByteLengthQueuingStrategy);
    force(win, 'TextDecoderStream', TextDecoderStream);
    force(win, 'TextEncoderStream', TextEncoderStream);
  })();
  /* IndexedDB: idb.js is compiled only when a page first touches it */
  (function () {
    if (typeof win.__nsmodule !== 'function') return;
    var api = null;
    function load() {
      if (!api) {
        try { api = win.__nsmodule('idb')(win, { origin: storeOrigin() }); }
        catch (e) { if (win.console) console.error('IndexedDB failed to load: ' + e); api = {}; }
      }
      return api;
    }
    ['indexedDB', 'IDBFactory', 'IDBDatabase', 'IDBTransaction', 'IDBObjectStore', 'IDBIndex', 'IDBCursor',
     'IDBCursorWithValue', 'IDBKeyRange', 'IDBRequest', 'IDBOpenDBRequest', 'IDBVersionChangeEvent'].forEach(function (n) {
      Object.defineProperty(win, n, { configurable: true, enumerable: false,
        get: function () { var v = load()[n]; Object.defineProperty(win, n, { value: v, writable: true, configurable: true }); return v; },
        set: function (v) { Object.defineProperty(win, n, { value: v, writable: true, configurable: true }); } });
    });
  })();
  /* we run module scripts and skip nomodule ones: say so, or loaders
   * treat us as a legacy browser and pull in core-js and friends */
  (function () {
    var HS = win.HTMLScriptElement, SP2 = HS && HS.prototype;
    if (!SP2 && doc) SP2 = protoWith(doc.createElement('script'), 'src');
    if (SP2 && !('noModule' in SP2))
      Object.defineProperty(SP2, 'noModule', { configurable: true, enumerable: true,
        get: function () { return this.hasAttribute('nomodule'); },
        set: function (v) { if (v) setA(this, 'nomodule', ''); else remA(this, 'nomodule'); } });
    if (typeof HS === 'function' && typeof HS.supports !== 'function')
      try { Object.defineProperty(HS, 'supports', { configurable: true, writable: true, value: function (t) { t = String(t); return t === 'classic' || t === 'module'; } }); } catch (e) { /* ignore */ }
  })();
  /* <details> and <dialog> (HTML 4.11.1, 4.11.4): libdom gives them
   * plain HTMLElement nodes, so open/show/showModal/close and instanceof
   * come from here.  A modal dialog is marked data-ns-modal for the UA
   * sheet (no top layer or ::backdrop). */
  (function () {
    var HEp = win.HTMLElement && win.HTMLElement.prototype;
    if (!HEp || !doc) return;
    function is(e, n) { return !!e && e.nodeType === 1 && String(e.localName || e.nodeName).toLowerCase() === n; }
    function fire(e, t, c) { try { e.dispatchEvent(new win.Event(t, { cancelable: !!c })); } catch (x) { /* ignore */ } }
    function ctor(name, test, members) {
      var P = Object.create(HEp);
      var C = function () { throw new TypeError('Illegal constructor'); };
      C.prototype = P;
      Object.defineProperty(P, 'constructor', { value: C, writable: true, configurable: true });
      try { Object.defineProperty(C, 'name', { value: name }); } catch (x) { /* ignore */ }
      try { Object.defineProperty(C, Symbol.hasInstance, { value: function (o) { return test(o); } }); } catch (x) { /* ignore */ }
      Object.keys(members).forEach(function (k) {
        var d = members[k];
        if (typeof d === 'function') d = { value: d, writable: true, configurable: true };
        Object.defineProperty(P, k, d);
        /* nodes keep the HTMLElement prototype: dispatch from there */
        if (!(k in HEp)) Object.defineProperty(HEp, k, { configurable: true, enumerable: false,
          get: function () { if (test(this)) { var g = Object.getOwnPropertyDescriptor(P, k); return g.get ? g.get.call(this) : g.value; } return this['__ns_' + k]; },
          set: function (v) { if (test(this)) { var g = Object.getOwnPropertyDescriptor(P, k); if (g.set) g.set.call(this, v); return; }
            Object.defineProperty(this, '__ns_' + k, { value: v, writable: true, configurable: true, enumerable: false }); } });
      });
      force(win, name, C);
    }
    var openAttr = { get: function () { return this.hasAttribute('open'); },
      set: function (v) { if (v) setA(this, 'open', ''); else remA(this, 'open'); }, configurable: true, enumerable: true };
    var isDetails = function (o) { return is(o, 'details'); }, isDialog = function (o) { return is(o, 'dialog'); };
    ctor('HTMLDetailsElement', isDetails, {
      open: openAttr,
      name: { get: function () { return this.getAttribute('name') || ''; }, set: function (v) { setA(this, 'name', String(v)); }, configurable: true, enumerable: true }
    });
    ctor('HTMLDialogElement', isDialog, {
      open: openAttr,
      returnValue: { get: function () { return this.__nsRet === undefined ? '' : this.__nsRet; },
        set: function (v) { Object.defineProperty(this, '__nsRet', { value: String(v), writable: true, configurable: true }); }, configurable: true, enumerable: true },
      show: function () { if (!this.hasAttribute('open')) setA(this, 'open', ''); },
      showModal: function () {
        if (this.hasAttribute('open') && this.hasAttribute('data-ns-modal')) return;
        if (this.hasAttribute('open')) throw win.__nsDOMErr ? win.__nsDOMErr('InvalidStateError') : new Error('InvalidStateError');
        setA(this, 'data-ns-modal', '');
        setA(this, 'open', '');
        var f = this.querySelector('[autofocus]') || this.querySelector('button,input,select,textarea,a[href],[tabindex]');
        if (f && typeof f.focus === 'function') try { f.focus(); } catch (x) { /* ignore */ }
      },
      close: function (rv) {
        if (!this.hasAttribute('open')) return;
        if (rv !== undefined) this.returnValue = rv;
        remA(this, 'open');
        remA(this, 'data-ns-modal');
        var me = this;
        setTimeout(function () { fire(me, 'close'); }, 0);
      },
      requestClose: function (rv) { if (this.hasAttribute('open')) { var e; try { e = new win.Event('cancel', { cancelable: true }); this.dispatchEvent(e); } catch (x) { /* ignore */ } if (!e || !e.defaultPrevented) this.close(rv); } }
    });
    /* <form method=dialog>: submitting closes the dialog */
    doc.addEventListener('submit', function (e) {
      var f = e.target;
      if (!f || String(f.getAttribute && f.getAttribute('method') || '').toLowerCase() !== 'dialog') return;
      e.preventDefault();
      for (var d = f.parentNode; d; d = d.parentNode) if (isDialog(d)) { var s = e.submitter; d.close(s && s.value !== undefined ? s.value : undefined); break; }
    }, false);
  })();
  /* Popover API (HTML 6.12): popover attribute, show/hide/togglePopover,
   * beforetoggle/toggle events, popovertarget buttons and light dismiss.
   * An open popover is marked data-ns-popover-open for the UA sheet and
   * for :popover-open in selectors (no top layer here). */
  (function () {
    var HEp = win.HTMLElement && win.HTMLElement.prototype;
    if (!HEp || !doc || typeof HEp.showPopover === 'function') return;
    var OPEN = 'data-ns-popover-open';
    function state(el) {
      var v = el.getAttribute('popover');
      if (v === null) return null;
      v = v.toLowerCase();
      return v === 'manual' ? 'manual' : v === 'hint' ? 'hint' : 'auto';
    }
    function err(name, msg) { try { return win.__nsDOMErr ? win.__nsDOMErr(name, msg) : new Error(msg); } catch (x) { return new Error(msg); } }
    function toggleEv(el, type, oldS, newS, cancelable) {
      var e;
      try { e = new win.Event(type, { cancelable: !!cancelable }); } catch (x) { return true; }
      try { Object.defineProperty(e, 'oldState', { value: oldS }); Object.defineProperty(e, 'newState', { value: newS }); } catch (x) { /* ignore */ }
      return el.dispatchEvent(e);
    }
    var openAuto = [];
    function hideAllAutoExcept(keep) {
      for (var i = openAuto.length - 1; i >= 0; i--) {
        var p = openAuto[i];
        if (keep && (p === keep || p.contains(keep))) continue;
        try { hide(p, true); } catch (x) { /* ignore */ }
      }
    }
    function show(el, opts) {
      var st = state(el);
      if (st === null) throw err('NotSupportedError', 'Not a popover');
      if (el.hasAttribute(OPEN)) return;
      if (!el.isConnected) throw err('InvalidStateError', 'Not connected');
      if (!toggleEv(el, 'beforetoggle', 'closed', 'open', true)) return;
      if (st === 'auto') {
        /* other auto popovers close, unless this one is inside them */
        var anc = null;
        for (var n = el.parentNode; n && n.nodeType === 1; n = n.parentNode) if (n.hasAttribute(OPEN)) { anc = n; break; }
        hideAllAutoExcept(anc);
        openAuto.push(el);
      }
      el.setAttribute(OPEN, '');
      if (opts && opts.source) Object.defineProperty(el, '__nsPopSrc', { value: opts.source, configurable: true, writable: true });
      setTimeout(function () { toggleEv(el, 'toggle', 'closed', 'open'); }, 0);
    }
    function hide(el, force) {
      if (state(el) === null) throw err('NotSupportedError', 'Not a popover');
      if (!el.hasAttribute(OPEN)) return;
      toggleEv(el, 'beforetoggle', 'open', 'closed', false);
      el.removeAttribute(OPEN);
      var i = openAuto.indexOf(el); if (i >= 0) openAuto.splice(i, 1);
      setTimeout(function () { toggleEv(el, 'toggle', 'open', 'closed'); }, 0);
    }
    function def(k, v) { Object.defineProperty(HEp, k, { value: v, writable: true, configurable: true }); }
    def('showPopover', function (o) { show(this, o); });
    def('hidePopover', function () { hide(this); });
    def('togglePopover', function (f) {
      var open = this.hasAttribute(OPEN);
      if (f && typeof f === 'object') f = f.force;
      if (f === undefined ? open : !f) { if (open) hide(this); return false; }
      if (!open) show(this);
      return true;
    });
    Object.defineProperty(HEp, 'popover', { configurable: true, enumerable: true,
      get: function () { return state(this); },
      set: function (v) { if (v === null) remA(this, 'popover'); else setA(this, 'popover', String(v)); } });
    ['popoverTargetElement', 'popoverTargetAction'].forEach(function (k) {
      Object.defineProperty(HEp, k, { configurable: true, enumerable: true,
        get: function () {
          if (k === 'popoverTargetAction') { var a = (this.getAttribute('popovertargetaction') || '').toLowerCase(); return a === 'show' || a === 'hide' ? a : 'toggle'; }
          if (this.__nsPopTarget) return this.__nsPopTarget;
          var id = this.getAttribute('popovertarget');
          return id ? doc.getElementById(id) : null;
        },
        set: function (v) {
          if (k === 'popoverTargetAction') setA(this, 'popovertargetaction', String(v));
          else Object.defineProperty(this, '__nsPopTarget', { value: v, writable: true, configurable: true });
        } });
    });
    /* popovertarget buttons, and light dismiss of auto popovers */
    doc.addEventListener('click', function (e) {
      var t = origin(e), btn = null;
      for (var n = t; n && n.nodeType !== 9; n = flatUp(n))
        if (n.nodeType === 1 && /^(button|input)$/i.test(n.nodeName) && (n.hasAttribute('popovertarget') || n.__nsPopTarget)) { btn = n; break; }
      if (btn && !e.defaultPrevented && !btn.disabled) {
        var pop = btn.popoverTargetElement, act = btn.popoverTargetAction;
        if (pop && state(pop) !== null) {
          var open = pop.hasAttribute(OPEN);
          if (open && act !== 'show') hide(pop);
          else if (!open && act !== 'hide') show(pop, { source: btn });
          return;
        }
      }
      if (openAuto.length) {
        var inside = null;
        for (var m = t; m && m.nodeType === 1; m = m.parentNode) if (openAuto.indexOf(m) >= 0) { inside = m; break; }
        hideAllAutoExcept(inside);
      }
    }, false);
  })();
  /* <video>/<audio>: the media API pages call.  A media element gets the
   * media prototype on first use of one of its members.  A video plays in
   * webOS's Video Player when the user taps it or the page's own play
   * button (play() soon after a tap); play() without one is refused as
   * browsers refuse autoplay, so pages show their poster or button. */
  (function () {
    var HEp = win.HTMLElement && win.HTMLElement.prototype;
    if (!HEp || !doc) return;
    function isMedia(e) { return e && e.nodeType === 1 && /^(video|audio)$/i.test(e.localName || e.nodeName || ''); }
    function isVideo(e) { return /^video$/i.test(e.localName || e.nodeName || ''); }
    /* before it is loaded: it can be told where to start (players that wait
     * for something to seek in before they call play() would wait for ever,
     * as nothing is loaded until then) */
    function atStart(e) { return !e.currentSrc ? ranges() : { length: 1, start: function () { return 0; }, end: function () { return 0; } }; }
    function ranges() { return { length: 0, start: function () { throw win.__nsDOMErr('IndexSizeError'); }, end: function () { throw win.__nsDOMErr('IndexSizeError'); } }; }
    function boolAttr(n) { return { get: function () { return this.hasAttribute(n); }, set: function (v) { if (v) setA(this, n, ''); else remA(this, n); }, configurable: true, enumerable: true }; }
    function strAttr(n, d) { return { get: function () { var v = this.getAttribute(n); return v === null ? (d || '') : v; }, set: function (v) { setA(this, n, String(v)); }, configurable: true, enumerable: true }; }
    function st(e) { if (!e.__nsMedia) Object.defineProperty(e, '__nsMedia', { value: { t: 0, vol: 1, rate: 1, muted: null }, configurable: true }); return e.__nsMedia; }
    function fire(e, t) { try { e.dispatchEvent(new win.Event(t)); } catch (x) { /* ignore */ } }
    /* the MP4 nearest 480 lines, 720 at most if there is a choice */
    function lines(url, el) {
      var m, a = el ? [el.getAttribute('size'), el.getAttribute('res'), el.getAttribute('height'), el.getAttribute('label'), el.getAttribute('title')] : [];
      for (var i = 0; i < a.length; i++) if (a[i] && (m = /(\d{3,4})/.exec(a[i]))) return +m[1];
      if ((m = /(?:^|\D)(\d{3,4})p(?:\d\d)?(?![a-z])/i.exec(url)) || (m = /\d{3,4}x(\d{3,4})(?!\d)/.exec(url)) || (m = /[_\-\/.](240|270|360|432|480|540|576|720|1080|1440|2160)[_\-\/.]/.exec(url))) return +m[1];
      return 0;
    }
    function sources(e) {
      var out = [], other = '', all = [];
      if (e.getAttribute('src')) all.push(e); else all = [].slice.call(e.querySelectorAll('source[src]'));
      all.forEach(function (s) {
        var u, t = (s.getAttribute('type') || '').toLowerCase(), h;
        try { u = new URL(s.getAttribute('src'), doc.baseURI); } catch (x) { return; }
        if (!/^https?:$/.test(u.protocol)) { other = other || 'script'; return; }
        /* (an MP4 of a fitting size can be searched in: it goes first) */
        if (/mpegurl/.test(t) || /\.m3u8$/i.test(u.pathname)) { out.push({ url: u.href, d: 150 }); return; }
        if (/dash\+xml/.test(t) || /\.mpd$/i.test(u.pathname)) { other = 'stream'; return; }
        if (/webm|ogg/.test(t) || /\.(webm|ogv)$/i.test(u.pathname) || /codecs=.*(hvc1|hev1|av01|vp0?9|vp8)/.test(t)) { other = other || 'format'; return; }
        h = lines(u.pathname + u.search, s === e ? null : s);
        out.push({ url: u.href, d: h ? Math.abs(h - 480) + (h > 720 ? 1000 : 0) : 100 });
      });
      out.sort(function (a, b) { return a.d - b.d; });
      return { url: out.length ? out[0].url : '', why: other };
    }
    var tapT = 0, now = function () { return win.performance ? win.performance.now() : Date.now(); };
    /* where the last tap was, on the page.  One in a video's own box is
     * for that video, however long the page takes to get it ready */
    var tapped = null, WAIT = 90000;
    win.addEventListener('click', function (e) {
      if (e.isTrusted === false) return;
      tapT = now();
      tapped = { t: tapT, x: e.clientX + win.pageXOffset, y: e.clientY + win.pageYOffset, list: false,
        link: e.composedPath().some(function (n) { return /^a$/i.test(n.localName || '') && n.hasAttribute('href'); }) };
    }, true);
    function tapIn(e) {
      if (!tapped || now() - tapped.t > WAIT) return false;
      if (!e.isConnected) return false;
      /* (one that is not shown yet: the box it is in) */
      var r, n = e, i = 0;
      do { r = n.getBoundingClientRect(); n = n.parentElement || (n.parentNode && n.parentNode.host); }
      while (!(r.width > 0 && r.height > 0) && n && n !== doc.body && ++i < 12);
      if (r.height > win.innerHeight * 1.5) return false;
      var x = tapped.x - win.pageXOffset, y = tapped.y - win.pageYOffset;
      return r.width > 0 && r.height > 0 && x >= r.left && x < r.right && y >= r.top && y < r.bottom;
    }
    /* Players that feed the video themselves (MediaSource) load the
     * stream's playlist and find they cannot go on.  If the tap was on
     * their video, the playlist goes to the Video Player instead. */
    if (win.__nsvideo) onPlaylist = function (url) {
      var tap = tapped;
      if (!tap || tap.list || now() - tap.t > WAIT || !/^https?:/i.test(url)) return;
      tap.list = true;	/* (the first is the one with all sizes) */
      var e = [].filter.call(doc.getElementsByTagName('video'), function (v) { return !(v.__nsMedia && v.__nsMedia.on) && tapIn(v); }).pop();
      /* (its player may give it an address yet, or take it away) */
      if (e) setTimeout(function () {
        if (tapped !== tap || sources(e).url) return;
        st(e).list = url;
        start(e, true);
      }, 1500);
    };
    /* silent ones are mostly decoration or previews: only when it was the
     * video that was tapped just now, and not a link over it */
    function mutedTap(e) { return !!tapT && now() - tapT < 1500 && !!tapped && !tapped.link && tapIn(e); }
    /* is it worth a word that it cannot be played?  (Not for the hidden
     * ones players try out with a silent sound: ads, autoplay checks) */
    function seen(e) {
      var r = e.getBoundingClientRect();
      return r.width > 1 && r.height > 1 && !/^\s*data:/i.test(e.getAttribute('src') || '');
    }
    /* starts it: true if the player is asked (it may still say no) */
    function start(e, tell) {
      if (!win.__nsvideo || !isVideo(e)) return false;
      if (win.__nsvideo(null, null, e) === 1) return true;
      var s = sources(e);
      if (!s.url && st(e).list) s.url = st(e).list;
      var title = e.getAttribute('title') || e.getAttribute('aria-label') || doc.title || '';
      if (!s.url) {
        if (tell && s.why) win.__nsvideo(null, s.why === 'format' ? "Can't play this video format" : "Can't play this stream yet", e);
        return false;
      }
      tapT = 0;
      tapped = null;
      win.__nsvideo(s.url, title, e);
      upgrade(e);
      st(e).on = true;
      setTimeout(function () { fire(e, 'play'); fire(e, 'playing'); }, 0);
      /* (the page is paused while the player is in front) */
      (function wait() {
        setTimeout(function () {
          var v = win.__nsvideo(null, null, e);
          if (v === 1 || v === 2) { wait(); return; }
          st(e).on = false;
          fire(e, 'pause');
        }, 400);
      })();
      return true;
    }
    doc.addEventListener('click', function (ev) {
      var n = ev.composedPath ? ev.composedPath()[0] : ev.target;
      if (!isMedia(n) || !isVideo(n) || !win.__nsvideo) return;
      if (sounds(n)) { later(function () { if (ev.defaultPrevented || !n.hasAttribute('controls')) return; upgrade(n); if (n.paused) n.play().then(null, function () {}); else n.pause(); }); return; }
      /* after the page's own handlers */
      setTimeout(function () { if (!ev.defaultPrevented && !(n.__nsMedia && n.__nsMedia.on) && (n.hasAttribute('controls') || !n.hasAttribute('autoplay'))) start(n, true); }, 0);
    }, false);
    /* sound: played by the card, one at a time (webos_audio.c) */
    var cur = null, later = function (f) { setTimeout(f, 0); };
    function asrc(e) {
      var all = e.getAttribute('src') !== null ? [e] : [].slice.call(e.querySelectorAll('source[src]')), i, u, t;
      for (i = 0; i < all.length; i++) {
        t = (all[i].getAttribute('type') || '').toLowerCase();
        try { u = new URL(all[i].getAttribute('src'), doc.baseURI); } catch (x) { continue; }
        if (!/^https?:$/.test(u.protocol) || (all[i] !== e && t && !audioType(t))) continue;
        return { url: u.href, pieces: /mpegurl/.test(t) || /\.m3u8$/i.test(u.pathname) };
      }
      return null;
    }
    function audioType(t) {
      if (/^\s*(application|audio)\/(vnd\.apple\.mpegurl|x-mpegurl|mpegurl)\s*(;|$)/.test(t)) return 'maybe';
      var m = /^\s*audio\/(mpeg|mp3|mp4|x-m4a|m4a|aac|aacp|ogg|wav|x-wav|wave)\s*(;|$)/.exec(t);
      if (!m) return '';
      var c = /codecs\s*=\s*"?([^"]*)/.exec(t);
      if (!c) return 'maybe';
      return c[1].split(',').every(function (x) { return /^\s*(mp4a\.40|mp4a\.6b|mp3|vorbis|1\s*$)/.test(x); }) ? 'probably' : '';
    }
    function aset(e, k, v) { var o = st(e); if (o.id) win.__nsaudio(e, o.id, k, v); }
    function asettle(o, err) { var f = err ? o.rej : o.res; o.res = o.rej = null; if (f) f(err); }
    /* let go of: it starts anew next time */
    function adrop(e, tell) {
      var o = st(e), was = o.on;
      if (o.id && tell) aset(e, 'stop', 0);
      o.t = apos(e); o.on = false; o.id = 0; o.rs = 0;
      if (cur === e) cur = null;
      asettle(o, win.__nsDOMErr('AbortError'));
      if (was) later(function () { fire(e, 'pause'); });
    }
    function apos(e) {
      var o = st(e), t = o.t || 0;
      if (o.on && o.at) t += (now() - o.at) / 1000;
      return o.dur > 0 && t > o.dur ? o.dur : t;
    }
    function aplay(e) {
      var o = st(e), s = asrc(e), vol = e.muted ? 0 : o.vol;
      o.soon = false;
      if (o.on) return o.rs ? Promise.resolve() : new Promise(function (r, j) { var a = o.res, b = o.rej; o.res = function () { if (a) a(); r(); }; o.rej = function (x) { if (b) b(x); j(x); }; });
      if (!s || !win.__nsaudio) { o.err = { code: 4, message: 'Not supported' }; later(function () { fire(e, 'error'); }); return Promise.reject(win.__nsDOMErr('NotSupportedError')); }
      if (o.id && o.url === s.url) {
        if (o.ended) o.t = 0;
        aset(e, 'resume', o.ended ? 0 : -1);
      } else {
        var id = Math.floor(Math.random() * 4e9) + 1, from = o.url === s.url && !o.ended ? o.t || 0 : o.start || 0;
        /* (nothing to be heard: as if it were not allowed) */
        if (!vol || !win.__nsaudio(e, id, 'play', s.url, s.pieces, from, vol)) return Promise.reject(win.__nsDOMErr('NotAllowedError'));
        if (cur && cur !== e) adrop(cur, false);
        o.id = id; o.url = s.url; o.t = from; o.start = 0; o.at = 0; o.rs = 0; o.dur = NaN; o.err = null;
      }
      cur = e; o.on = true; o.ended = false;
      later(function () { fire(e, 'play'); if (!o.rs) fire(e, 'waiting'); });
      return o.rs ? (o.at = now(), later(function () { fire(e, 'playing'); }), Promise.resolve()) : new Promise(function (r, j) { o.res = r; o.rej = j; });
    }
    var READY = ['loadedmetadata', 'loadeddata', 'canplay', 'canplaythrough'];
    function ready(e) { st(e).soon = true; READY.forEach(function (k) { if (st(e).soon) fire(e, k); }); }
    /* the page has it loaded before it plays it (players that wait for
     * canplay): only soon after a tap.  There is one sound at a time: if
     * another is there, it is told it may play, and takes over if it does */
    function aload(e) {
      var o = st(e), s = !o.on && !o.id && win.__nsaudio && e.getAttribute('preload') !== 'none' && asrc(e), id, vol, r;
      vol = e.muted ? 0 : o.vol;
      if (!s || !vol || o.soon) return;
      if (cur && cur !== e) { ready(e); return; }
      id = Math.floor(Math.random() * 4e9) + 1;
      r = win.__nsaudio(e, id, 'load', s.url, s.pieces, o.start || 0, vol);
      if (r === 2) ready(e);
      if (r !== true) return;
      cur = e; o.id = id; o.url = s.url; o.t = o.start || 0; o.start = 0; o.at = 0; o.rs = 0; o.dur = NaN; o.err = null; o.ended = false;
    }
    Object.defineProperty(win, '__nsaudioev', { value: function (id, what, t, dur) {
      var e = cur, o = e && st(e);
      if (!o || o.id !== id) return;
      if (what === 'error') {
        o.id = 0; o.on = false; o.rs = 0; cur = null; o.err = { code: 4, message: 'Not supported' };
        asettle(o, win.__nsDOMErr('NotSupportedError')); fire(e, 'error'); return;
      }
      if (what === 'stopped') { o.id = 0; adrop(e, false); return; }
      o.t = t; o.at = o.on && o.rs ? now() : 0;
      if (dur > 0 || dur === -2) {
        dur = dur > 0 ? dur : Infinity;
        if (o.dur !== dur) { o.dur = dur; fire(e, 'durationchange'); }
      }
      if (what === 'loadedmetadata') {
        if (!o.rs) { o.rs = 4; READY.forEach(function (k) { fire(e, k); }); }
      } else if (what === 'playing') {
        if (!o.on) return;
        o.rs = 4; o.at = now(); asettle(o); fire(e, 'playing');
      } else if (what === 'pause') {
        o.at = 0;
        if (o.on) { o.on = false; fire(e, 'pause'); }
      } else if (what === 'time') {
        /* the longer the page is busy with one, the later the next (HTML:
         * vary it with the load and the cost), or it never catches up.
         * Pages put work off: it is over when a timeout gets its turn */
        var b = now();
        if (b < (o.next || 0)) return;
        o.next = b + 10000;
        fire(e, 'timeupdate');
        setTimeout(function () { setTimeout(function () { var n = now(); o.next = n + Math.min(5000, 4 * (n - b - 8)); }, 0); }, 0);
      } else if (what === 'seeked') {
        fire(e, 'seeked'); fire(e, 'timeupdate');
      } else if (what === 'ended') {
        o.at = 0; o.ended = true; o.on = false;
        if (e.loop) { aplay(e); return; }
        fire(e, 'timeupdate'); fire(e, 'pause'); fire(e, 'ended');
      }
    }, configurable: true });
    /* a tap on the bar: its button, or a place in the sound (the places are
     * html_redraw_audio's) */
    doc.addEventListener('click', function (ev) {
      var n = ev.composedPath ? ev.composedPath()[0] : ev.target;
      if (!isMedia(n) || isVideo(n) || !win.__nsaudio || !n.hasAttribute('controls')) return;
      later(function () {
        if (ev.defaultPrevented) return;
        var r = n.getBoundingClientRect(), x = ev.clientX - r.left, o = st(n), w = r.width;
        upgrade(n);
        if (x > 136 && w >= 220 && o.id && o.dur > 0 && isFinite(o.dur)) n.currentTime = Math.max(0, Math.min(1, (x - 148) / (w - 168))) * o.dur;
        else if (o.on) n.pause();
        else n.play().then(null, function (er) { if (er && er.name === 'NotSupportedError') win.__nsvideo(null, "Can't play this sound", n); });
      });
    }, false);
    /* the lists of tracks: empty, but events can be listened for */
    function tracks(k) {
      return { get: function () {
        var o = st(this), l = o[k], n = null;
        if (l) return l;
        l = new win.EventTarget();
        Object.defineProperties(l, { length: { value: 0 }, getTrackById: { value: function () { return null; } } });
        l[Symbol.iterator] = [][Symbol.iterator];
        l.onaddtrack = l.onremovetrack = l.onchange = n;
        return (o[k] = l);
      }, configurable: true, enumerable: true };
    }
    var MP = Object.create(HEp), M = {
      load: { value: function () { var e = this; st(e).t = 0; setTimeout(function () { fire(e, 'emptied'); }, 0); }, writable: true, configurable: true },
      play: { value: function () { var e = this; if (st(e).on) return Promise.resolve(); if ((e.muted ? mutedTap(e) : (tapT && now() - tapT < 1500) || tapIn(e)) && start(e, seen(e))) return Promise.resolve(); setTimeout(function () { fire(e, 'pause'); }, 0); return Promise.reject(win.__nsDOMErr('NotAllowedError')); }, writable: true, configurable: true },
      pause: { value: function () {}, writable: true, configurable: true },
      canPlayType: { value: function (t) {
        t = String(t).toLowerCase();
        if (!isVideo(this)) return win.__nsaudio ? audioType(t) : '';
        if (!win.__nsvideo) return '';
        if (/^\s*audio\//.test(t) && audioType(t)) return audioType(t);
        if (/^\s*(application|audio|video)\/(vnd\.apple\.mpegurl|x-mpegurl|mpegurl)\s*(;|$)/.test(t)) return 'maybe';
        if (!/^\s*video\/(mp4|x-m4v)\s*(;|$)/.test(t)) return '';
        var c = /codecs\s*=\s*"?([^"]*)/.exec(t);
        if (!c) return 'maybe';
        return c[1].split(',').every(function (x) { return /^\s*(avc[13]|mp4a)(\.|\s*$)/.test(x); }) ? 'probably' : '';
      }, writable: true, configurable: true },
      fastSeek: { value: function (t) { st(this).t = +t || 0; }, writable: true, configurable: true },
      addTextTrack: { value: function () { return { mode: 'disabled', cues: [], addCue: function () {}, removeCue: function () {} }; }, writable: true, configurable: true },
      captureStream: { value: function () { throw win.__nsDOMErr('NotSupportedError'); }, writable: true, configurable: true },
      paused: { get: function () { return !st(this).on; }, configurable: true, enumerable: true },
      ended: { get: function () { return false; }, configurable: true, enumerable: true },
      seeking: { get: function () { return false; }, configurable: true, enumerable: true },
      readyState: { get: function () { return 0; }, configurable: true, enumerable: true },
      networkState: { get: function () { return this.getAttribute('src') ? 3 : 0; }, configurable: true, enumerable: true },
      error: { get: function () { return null; }, configurable: true, enumerable: true },
      duration: { get: function () { return NaN; }, configurable: true, enumerable: true },
      currentTime: { get: function () { return st(this).t; }, set: function (v) { st(this).t = +v || 0; }, configurable: true, enumerable: true },
      volume: { get: function () { return st(this).vol; }, set: function (v) { v = +v; if (!(v >= 0 && v <= 1)) throw win.__nsDOMErr('IndexSizeError'); st(this).vol = v; }, configurable: true, enumerable: true },
      muted: { get: function () { var m = st(this).muted; return m === null ? this.hasAttribute('muted') : m; }, set: function (v) { st(this).muted = !!v; }, configurable: true, enumerable: true },
      playbackRate: { get: function () { return st(this).rate; }, set: function (v) { st(this).rate = +v || 1; }, configurable: true, enumerable: true },
      defaultPlaybackRate: { get: function () { return 1; }, set: function () {}, configurable: true, enumerable: true },
      buffered: { get: ranges, configurable: true, enumerable: true },
      played: { get: ranges, configurable: true, enumerable: true },
      seekable: { get: function () { return atStart(this); }, configurable: true, enumerable: true },
      textTracks: tracks('tt'),
      audioTracks: tracks('at'),
      videoTracks: tracks('vt'),
      currentSrc: { get: function () { var s = this.getAttribute('src'); if (!s) { var so = this.querySelector('source[src]'); s = so && so.getAttribute('src'); } try { return s ? new URL(s, doc.baseURI).href : ''; } catch (x) { return ''; } }, configurable: true, enumerable: true },
      srcObject: { get: function () { return st(this).obj || null; }, set: function (v) { st(this).obj = v; }, configurable: true, enumerable: true },
      autoplay: boolAttr('autoplay'), loop: boolAttr('loop'), controls: boolAttr('controls'), defaultMuted: boolAttr('muted'),
      preload: strAttr('preload', 'auto'), crossOrigin: { get: function () { return this.getAttribute('crossorigin'); }, set: function (v) { if (v === null) remA(this, 'crossorigin'); else setA(this, 'crossorigin', String(v)); }, configurable: true, enumerable: true },
      NETWORK_EMPTY: { value: 0 }, NETWORK_IDLE: { value: 1 }, NETWORK_LOADING: { value: 2 }, NETWORK_NO_SOURCE: { value: 3 },
      HAVE_NOTHING: { value: 0 }, HAVE_METADATA: { value: 1 }, HAVE_CURRENT_DATA: { value: 2 }, HAVE_FUTURE_DATA: { value: 3 }, HAVE_ENOUGH_DATA: { value: 4 }
    };
    Object.defineProperties(MP, M);
    if (!Object.getOwnPropertyDescriptor(HEp, 'src')) M.src = strAttr('src');
    if (M.src) Object.defineProperty(MP, 'src', { get: function () { var v = this.getAttribute('src'); try { return v ? new URL(v, doc.baseURI).href : ''; } catch (x) { return v || ''; } }, set: function (v) { setA(this, 'src', String(v)); }, configurable: true, enumerable: true });
    var VP = Object.create(MP), AP = Object.create(MP);
    Object.defineProperties(VP, {
      poster: strAttr('poster'), playsInline: boolAttr('playsinline'),
      width: { get: function () { return parseInt(this.getAttribute('width'), 10) || 0; }, set: function (v) { setA(this, 'width', String(v >>> 0)); }, configurable: true, enumerable: true },
      height: { get: function () { return parseInt(this.getAttribute('height'), 10) || 0; }, set: function (v) { setA(this, 'height', String(v >>> 0)); }, configurable: true, enumerable: true },
      videoWidth: { get: function () { return 0; }, configurable: true, enumerable: true },
      videoHeight: { get: function () { return 0; }, configurable: true, enumerable: true },
      getVideoPlaybackQuality: { value: function () { return { totalVideoFrames: 0, droppedVideoFrames: 0, corruptedVideoFrames: 0, creationTime: 0 }; }, writable: true, configurable: true },
      requestPictureInPicture: { value: function () { return Promise.reject(win.__nsDOMErr('NotSupportedError')); }, writable: true, configurable: true },
      disablePictureInPicture: boolAttr('disablepictureinpicture')
    });
    function one(e) { var o = st(e), d = o.dur; return !o.rs ? ranges() : { length: 1, start: function () { return 0; }, end: function () { return isFinite(d) ? d : apos(e); } }; }
    function prop(g, s) { return { get: g, set: s, configurable: true, enumerable: true }; }
    Object.defineProperties(AP, {
      play: { value: function () { return aplay(this); }, writable: true, configurable: true },
      pause: { value: function () { var e = this, o = st(e); if (!o.on) return; o.t = apos(e); o.at = 0; o.on = false; aset(e, 'pause', 0); if (!o.rs) asettle(o, win.__nsDOMErr('AbortError')); later(function () { fire(e, 'timeupdate'); fire(e, 'pause'); }); }, writable: true, configurable: true },
      load: { value: function () { var e = this, o = st(e); if (o.id) adrop(e, true); o.t = 0; o.start = 0; o.url = ''; o.dur = NaN; o.ended = false; o.err = null; o.soon = false; later(function () { fire(e, 'emptied'); aload(e); }); }, writable: true, configurable: true },
      ended: prop(function () { return !!st(this).ended; }),
      readyState: prop(function () { return st(this).rs || (st(this).soon ? 4 : 0); }),
      networkState: prop(function () { var o = st(this); return o.err ? 3 : o.on && !o.rs ? 2 : asrc(this) ? 1 : 0; }),
      error: prop(function () { return st(this).err || null; }),
      duration: prop(function () { var d = st(this).dur; return d === undefined ? NaN : d; }),
      currentTime: prop(function () { return apos(this); }, function (v) {
        var e = this, o = st(e); v = Math.max(0, +v || 0);
        if (!o.id) { o.start = o.t = v; return; }
        o.t = v; o.ended = false; o.at = o.on && o.rs ? now() : 0; aset(e, 'seek', v); later(function () { fire(e, 'seeking'); }); }),
      volume: prop(function () { return st(this).vol; }, function (v) { v = +v; if (!(v >= 0 && v <= 1)) throw win.__nsDOMErr('IndexSizeError'); var e = this; st(e).vol = v; aset(e, 'volume', e.muted ? 0 : v); later(function () { fire(e, 'volumechange'); }); }),
      muted: prop(function () { var m = st(this).muted; return m === null ? this.hasAttribute('muted') : m; }, function (v) { var e = this; st(e).muted = !!v; aset(e, 'volume', v ? 0 : st(e).vol); later(function () { fire(e, 'volumechange'); }); }),
      buffered: prop(function () { return one(this); }), seekable: prop(function () { return st(this).rs ? one(this) : atStart(this); }), played: prop(function () { return one(this); })
    });
    if (M.src) Object.defineProperty(AP, 'src', prop(function () { var v = this.getAttribute('src'); try { return v ? new URL(v, doc.baseURI).href : ''; } catch (x) { return v || ''; } }, function (v) { setA(this, 'src', String(v)); this.load(); }));
    /* a <video> with only sound in it (players use one for both) */
    function sounds(e) {
      var s = e.getAttribute('src'), so = s === null && e.querySelector('source[src]');
      if (so) { if (/^\s*audio\//i.test(so.getAttribute('type') || '')) return !!audioType(so.getAttribute('type')); s = so.getAttribute('src'); }
      return !!s && /^[^?#]*\.(mp3|m4a|aac|oga|ogg|wav)([?#]|$)/i.test(s) && !/^(blob|data):/i.test(s);
    }
    Object.getOwnPropertyNames(AP).forEach(function (k) {
      var a = Object.getOwnPropertyDescriptor(AP, k), v = Object.getOwnPropertyDescriptor(MP, k), d = { configurable: true, enumerable: a.enumerable };
      if (!v) return;
      if (a.value) { d.writable = true; d.value = function () { return (st(this).id || sounds(this) ? a : v).value.apply(this, arguments); }; }
      else {
        d.get = function () { return (st(this).id || sounds(this) ? a : v).get.call(this); };
        if (v.set || a.set) d.set = function (x) { var f = k === 'src' ? (st(this).id || sounds({ getAttribute: function () { return String(x); } }) ? a : v) : st(this).id || sounds(this) ? a : v; if (f.set) f.set.call(this, x); };
      }
      Object.defineProperty(VP, k, d);
    });
    function upgrade(e) { var P = isVideo(e) ? VP : AP; if (Object.getPrototypeOf(e) !== P) try { Object.setPrototypeOf(e, P); } catch (x) { return false; } return true; }
    function ctor(name, P, test) {
      var C = function () { throw new TypeError('Illegal constructor'); };
      C.prototype = P;
      Object.defineProperty(P, 'constructor', { value: C, writable: true, configurable: true });
      try { Object.defineProperty(C, 'name', { value: name }); } catch (x) { /* ignore */ }
      try { Object.defineProperty(C, Symbol.hasInstance, { value: function (o) { return !!o && typeof o === 'object' && test(o); } }); } catch (x) { /* ignore */ }
      Object.keys({ NETWORK_EMPTY: 0, NETWORK_IDLE: 1, NETWORK_LOADING: 2, NETWORK_NO_SOURCE: 3, HAVE_NOTHING: 0, HAVE_METADATA: 1, HAVE_CURRENT_DATA: 2, HAVE_FUTURE_DATA: 3, HAVE_ENOUGH_DATA: 4 }).forEach(function (k) { C[k] = MP[k]; });
      force(win, name, C);
    }
    ctor('HTMLMediaElement', MP, isMedia);
    ctor('HTMLVideoElement', VP, function (o) { return isMedia(o) && isVideo(o); });
    ctor('HTMLAudioElement', AP, function (o) { return isMedia(o) && !isVideo(o); });
    force(win, 'Audio', function Audio(src) { var a = doc.createElement('audio'); a.preload = 'auto'; if (src !== undefined) a.setAttribute('src', String(src)); return a; });
    /* the trigger: media members on HTMLElement.prototype, for media
     * elements only; other elements see nothing (and may set them) */
    var names = Object.getOwnPropertyNames(M).concat(['poster', 'playsInline', 'videoWidth', 'videoHeight', 'getVideoPlaybackQuality', 'requestPictureInPicture', 'disablePictureInPicture']);
    /* poster and the like are not on <audio>: asking again would come
     * straight back here and never end */
    function has(e, k) {
      for (var p = Object.getPrototypeOf(e); p && p !== HEp; p = Object.getPrototypeOf(p)) if (Object.prototype.hasOwnProperty.call(p, k)) return true;
      return false;
    }
    names.forEach(function (k) {
      if (k === 'src' || /^(NETWORK|HAVE)_/.test(k) || Object.prototype.hasOwnProperty.call(HEp, k) || k in HEp) return;
      Object.defineProperty(HEp, k, { configurable: true, enumerable: false,
        get: function () { if (isMedia(this) && upgrade(this) && has(this, k)) return this[k]; return undefined; },
        set: function (v) { if (isMedia(this) && upgrade(this) && has(this, k)) { this[k] = v; return; } Object.defineProperty(this, k, { value: v, writable: true, configurable: true, enumerable: true }); } });
    });
  })();
  /* CSS Font Loading (document.fonts, FontFace): fonts here are
   * system ones or loaded natively, so the set is always "loaded" and
   * its promises resolve at once.  Pages await document.fonts.ready
   * before showing text (split-text intros, measuring headings). */
  (function () {
    if (!doc || doc.fonts) return;
    var ET = win.EventTarget;
    function FontFace(family, source, desc) {
      if (!(this instanceof FontFace)) throw new TypeError("Constructor FontFace requires 'new'");
      desc = desc || {};
      this.family = String(family || '');
      this.style = desc.style || 'normal'; this.weight = String(desc.weight || 'normal');
      this.stretch = desc.stretch || 'normal'; this.unicodeRange = desc.unicodeRange || 'U+0-10FFFF';
      this.variant = 'normal'; this.featureSettings = 'normal'; this.display = desc.display || 'auto';
      this.status = 'loaded';
      this.loaded = Promise.resolve(this);
      this._src = source;
    }
    FontFace.prototype.load = function () { return this.loaded; };
    force(win, 'FontFace', FontFace);
    var faces = [];
    function FontFaceSet() { try { if (ET) ET.call(this); } catch (x) { /* ignore */ } }
    FontFaceSet.prototype = Object.create(ET ? ET.prototype : Object.prototype);
    FontFaceSet.prototype.constructor = FontFaceSet;
    var P = FontFaceSet.prototype;
    P.add = function (f) {
      if (f && faces.indexOf(f) < 0) {
        faces.push(f);
        var b = f._src;
        if (b && typeof b === 'object' && typeof win.__nsfont_add === 'function') {
          if (b.buffer instanceof ArrayBuffer) b = b.buffer;
          if (b instanceof ArrayBuffer && b.byteLength < 2 * 1024 * 1024) {
            var w = parseInt(f.weight, 10) || (f.weight === 'bold' ? 700 : 400);
            try { win.__nsfont_add(f.family, w, /italic|oblique/.test(f.style), 'fontface:' + f.family + ':' + w, b); } catch (x) { /* ignore */ }
          }
        }
      }
      return this;
    };
    P['delete'] = function (f) { var i = faces.indexOf(f); if (i >= 0) { faces.splice(i, 1); return true; } return false; };
    P.clear = function () { faces.length = 0; };
    P.has = function (f) { return faces.indexOf(f) >= 0; };
    P.forEach = function (cb, t) { faces.slice().forEach(function (f) { cb.call(t, f, f, this); }, this); };
    P.values = P.keys = function () { return faces.slice()[Symbol.iterator](); };
    P.entries = function () { return faces.map(function (f) { return [f, f]; })[Symbol.iterator](); };
    P[Symbol.iterator] = P.values;
    P.check = function () { return true; };
    P.load = function () { return Promise.resolve([]); };
    Object.defineProperty(P, 'size', { get: function () { return faces.length; }, configurable: true });
    Object.defineProperty(P, 'status', { get: function () { return 'loaded'; }, configurable: true });
    P.onloading = P.onloadingdone = P.onloadingerror = null;
    var set = new FontFaceSet();
    Object.defineProperty(set, 'ready', { value: Promise.resolve(set), configurable: true });
    force(win, 'FontFaceSet', FontFaceSet);
    try { Object.defineProperty(doc, 'fonts', { value: set, configurable: true, enumerable: true }); } catch (x) { /* ignore */ }
  })();
  /* icon fonts (@font-face): text fonts fall back to ours, but icon
   * fonts put their pictures on private code points, which show as
   * empty boxes without the font.  Load just those, once per session. */
  (function () {
    if (typeof win.__nsfontfaces !== 'function' || typeof win.__nsfont_add !== 'function' || !doc) return;
    var ICON = /icon|awesome|\bfa[-_ ]|^fa$|glyph|symbol|material|^bi$|bootstrap-icons|ionic|feather|remix|dashicons|genericons|fontello|icomoon|octicon|lucide|tabler|phosphor|boxicons|themify|linearicons|elegant|line-?awesome|simple-line|entypo|typicons|weather|socicon|brands?\b/i;
    var done = {}, busy = 0, count = 0, seen = -1;
    function unq(v) { return String(v || '').trim().replace(/^["']|["']$/g, ''); }
    function desc(body, name) {
      /* the last declaration wins (src: is often given twice, an .eot
       * one for old IE first) */
      /* values may hold ";" inside quotes or url(...) (data: URLs) */
      var re = new RegExp('(?:^|;|\\s)' + name + '\\s*:', 'ig'), m, last = '';
      while ((m = re.exec(body))) {
        var i = re.lastIndex, q = '', depth = 0, c;
        for (; i < body.length; i++) {
          c = body.charAt(i);
          if (q) { if (c === '\\') i++; else if (c === q) q = ''; }
          else if (c === '"' || c === "'") q = c;
          else if (c === '(') depth++;
          else if (c === ')') { if (depth) depth--; }
          else if (c === ';' && !depth) break;
        }
        last = body.slice(re.lastIndex, i).trim();
        re.lastIndex = i;
      }
      return last;
    }
    function pickSrc(src, base) {
      var best = null, rank = { woff2: 3, woff: 2, truetype: 1, opentype: 1, ttf: 1, otf: 1 }, re = /url\(\s*(['"]?)([^'")]+)\1\s*\)\s*(?:format\(\s*['"]?([\w-]+)['"]?\s*\))?/gi, m;
      while ((m = re.exec(src))) {
        var u = m[2], f = (m[3] || (/\.(woff2|woff|ttf|otf)(?:[?#]|$)/i.exec(u) || [])[1] || '').toLowerCase();
        if (/^data:/i.test(u) && !f) {
          var mt = (/^data:([^;,]*)/i.exec(u) || [])[1] || '';
          f = /woff2/i.test(mt) ? 'woff2' : /woff/i.test(mt) ? 'woff' : /ttf|truetype|sfnt/i.test(mt) ? 'truetype' : /otf|opentype/i.test(mt) ? 'opentype' : 'woff';
        }
        var r = rank[f] || 0;
        if (!r) continue;
        if (!best || r > best.r) { if (/^data:/i.test(u)) best = { r: r, u: u }; else try { best = { r: r, u: new URL(u, base).href }; } catch (e) { /* ignore */ } }
      }
      return best && best.u;
    }
    function weightOf(w) {
      w = String(w || '').trim().toLowerCase();
      if (!w || w === 'normal') return 400;
      if (w === 'bold') return 700;
      var n = parseInt(w, 10);
      return isNaN(n) ? 400 : n;
    }
    function scan() {
      var faces;
      try { faces = win.__nsfontfaces(seen); } catch (e) { return; }
      if (!faces) return; /* no new sheet since the last look */
      seen = faces.ready;
      faces.forEach(function (f) {
        var body = f[1], fam = unq(desc(body, 'font-family'));
        if (!fam) return;
        var src = desc(body, 'src');
        /* (a <style> element's sheet has a made-up address) */
        var url = pickSrc(src, /^x-ns-css:/.test(f[0]) || !f[0] ? doc.baseURI : f[0]);
        if (!url || !(f[2] === true || ICON.test(fam) || (!/^data:/i.test(url) && ICON.test(url.replace(/[?#].*$/, ''))))) return;
        var weight = weightOf(desc(body, 'font-weight')), italic = /italic|oblique/i.test(desc(body, 'font-style'));
        var key = fam.toLowerCase() + '|' + weight + '|' + italic + '|' + url;
        if (done[key] || count >= 8) return;
        done[key] = true;
        if (win.__nsfont_use(fam, weight, italic, url)) return;
        count++; busy++;
        win.fetch(url).then(function (r) { return r.ok ? r.arrayBuffer() : null; }).then(function (b) {
          busy--;
          if (b && b.byteLength && b.byteLength < 2 * 1024 * 1024) win.__nsfont_add(fam, weight, italic, url, b);
        }, function () { busy--; });
      });
    }
    doc.addEventListener('DOMContentLoaded', function () { setTimeout(scan, 0); });
    win.addEventListener('load', function () { [0, 1500, 4000, 10000].forEach(function (t) { setTimeout(scan, t); }); });
    /* a tap can bring a player or a menu with its own style sheet */
    var tapped = 0;
    win.addEventListener('click', function () {
      if (tapped) return;
      tapped = 1;
      setTimeout(scan, 1200);
      setTimeout(function () { tapped = 0; scan(); }, 5000);
      setTimeout(scan, 12000);
    }, true);
  })();
  /* Ad wrappers: adblock.css hides the ad slots NetSurf never fills, but
   * the boxes around them often reserve the space themselves (min-height
   * for a banner) and stay as a blank band.  Once loaded, collapse a
   * wrapper whose only other content is empty or an "advertisement"
   * label, up to a few levels up.  Only ad slots are visited: cheap. */
  (function () {
    var doc = win.document;
    if (!doc || !doc.addEventListener) return;
    var SEL = '[id^="div-gpt-ad"],[id^="google_ads_iframe"],[id^="dfp-ad"],[data-ad-slot],' +
      '[data-google-query-id],[data-component="ad-slot"],[data-testid="ad-unit"],[data-testid="StandardAd"],' +
      '[data-concert],.ad-slot,.adslot,.ad-container,.ad-wrapper,.ad-unit,.top-ad,.dfp-ad,.gpt-ad,.adsbygoogle,.advert,.advertisement';
    var LABEL = /^\s*(skip\s+)?(advertisement|advert|ad|sponsored)\s*$/i;
    function idle(e, skip) {
      if (e === skip) return true;
      if (/^(IMG|IFRAME|VIDEO|SVG|svg|PICTURE|CANVAS|INPUT|BUTTON|FORM)$/.test(e.tagName)) return false;
      var t = e.textContent || '';
      if (t.length > 60) return false;
      if (!/\S/.test(t) || LABEL.test(t)) return !e.querySelector('img,iframe,video,svg,picture,canvas,input');
      return false;
    }
    function collapse() {
      var list;
      if (typeof win.__nsads === 'function' && win.__nsads()) return; /* (allowed on this site) */
      try { list = doc.querySelectorAll(SEL); } catch (e) { return; }
      for (var i = 0; i < list.length && i < 40; i++) {
        var cur = list[i], top = null;
        if (!idle(cur, null)) continue;
        for (var d = 0; d < 4; d++) {
          var p = cur.parentNode;
          if (!p || p === doc.body || p === doc.documentElement || p.nodeType !== 1) break;
          var ok = true, k = p.children;
          if (k.length > 6) break;
          for (var j = 0; j < k.length && ok; j++) ok = idle(k[j], cur);
          if (!ok) break;
          top = cur = p;
        }
        if (top && top.style) top.style.setProperty('display', 'none', 'important');
      }
    }
    /* ad wrappers are often added by the page's app after parsing, and
     * load can come late: look again a few times */
    var runs = 0;
    function again() { collapse(); if (++runs < 4) setTimeout(again, runs * 3000); }
    doc.addEventListener('DOMContentLoaded', function () { setTimeout(again, 0); });
    win.addEventListener('load', function () { setTimeout(collapse, 0); });
  })();
  /* Window attributes and methods live on the window itself in browsers
   * (WebIDL [Global]); ours sit on Window.prototype. Copy them so a
   * page's top-level "var navigator = ..." or "var location" does not
   * make a new global hiding the real one. */
  (function () {
    try {
      var P = Object.getPrototypeOf(win), names = Object.getOwnPropertyNames(P);
      for (var i = 0; i < names.length; i++) {
        var n = names[i];
        if (n === 'constructor' || Object.prototype.hasOwnProperty.call(win, n)) continue;
        var d = Object.getOwnPropertyDescriptor(P, n);
        if (!d || !d.configurable) continue;
        Object.defineProperty(win, n, d);
      }
    } catch (e) {}
  })();
  /* Web Speech API, synthesis half: present as in every browser, with no
   * voices (the TouchPad build has no speech engine), so speak() ends in
   * an error event "synthesis-unavailable" as the spec has it */
  (function () {
    var ET = win.EventTarget;
    if (typeof ET !== 'function' || win.speechSynthesis) return;
    function illegal() { throw new TypeError('Illegal constructor'); }
    function evt(type, init, C) {
      var e = new win.Event(type, init || {});
      if (C) try { Object.setPrototypeOf(e, C.prototype); } catch (x) { /* ignore */ }
      if (init) for (var k in init) if (k !== 'bubbles' && k !== 'cancelable' && k !== 'composed')
        try { Object.defineProperty(e, k, { value: init[k], configurable: true, enumerable: true }); } catch (x) { /* ignore */ }
      return e;
    }
    function SpeechSynthesisEvent(type, init) {
      if (!(this instanceof SpeechSynthesisEvent)) throw new TypeError("Failed to construct 'SpeechSynthesisEvent': Please use the 'new' operator");
      if (!init || !init.utterance) throw new TypeError("Failed to construct 'SpeechSynthesisEvent': required member utterance is undefined.");
      var o = { utterance: init.utterance, charIndex: init.charIndex || 0, charLength: init.charLength || 0, elapsedTime: init.elapsedTime || 0, name: init.name || '' };
      return evt(String(type), o, SpeechSynthesisEvent);
    }
    SpeechSynthesisEvent.prototype = Object.create(win.Event.prototype, { constructor: { value: SpeechSynthesisEvent, configurable: true, writable: true } });
    function SpeechSynthesisErrorEvent(type, init) {
      if (!(this instanceof SpeechSynthesisErrorEvent)) throw new TypeError("Failed to construct 'SpeechSynthesisErrorEvent': Please use the 'new' operator");
      if (!init || !init.utterance || !init.error) throw new TypeError("Failed to construct 'SpeechSynthesisErrorEvent': required member is undefined.");
      var o = { utterance: init.utterance, charIndex: init.charIndex || 0, charLength: init.charLength || 0, elapsedTime: init.elapsedTime || 0, name: init.name || '', error: String(init.error) };
      return evt(String(type), o, SpeechSynthesisErrorEvent);
    }
    SpeechSynthesisErrorEvent.prototype = Object.create(SpeechSynthesisEvent.prototype, { constructor: { value: SpeechSynthesisErrorEvent, configurable: true, writable: true } });
    function SpeechSynthesisVoice() { illegal(); }
    function SpeechSynthesisUtterance(text) {
      if (!(this instanceof SpeechSynthesisUtterance)) throw new TypeError("Failed to construct 'SpeechSynthesisUtterance': Please use the 'new' operator");
      ET.call(this);
      this.text = text === undefined ? '' : String(text);
      this.lang = ''; this.voice = null; this.volume = 1; this.rate = 1; this.pitch = 1;
      var self = this;
      ['start', 'end', 'error', 'pause', 'resume', 'mark', 'boundary'].forEach(function (t) { self['on' + t] = null; });
    }
    SpeechSynthesisUtterance.prototype = Object.create(ET.prototype, { constructor: { value: SpeechSynthesisUtterance, configurable: true, writable: true } });
    function SpeechSynthesis() { illegal(); }
    SpeechSynthesis.prototype = Object.create(ET.prototype, { constructor: { value: SpeechSynthesis, configurable: true, writable: true } });
    var queue = [];
    var SP = SpeechSynthesis.prototype;
    Object.defineProperty(SP, 'pending', { configurable: true, enumerable: true, get: function () { return queue.length > 0; } });
    Object.defineProperty(SP, 'speaking', { configurable: true, enumerable: true, get: function () { return false; } });
    Object.defineProperty(SP, 'paused', { configurable: true, enumerable: true, get: function () { return false; } });
    SP.getVoices = function () { return []; };
    SP.speak = function (u) {
      if (!(u instanceof SpeechSynthesisUtterance)) throw new TypeError("Failed to execute 'speak' on 'SpeechSynthesis': parameter 1 is not of type 'SpeechSynthesisUtterance'.");
      queue.push(u);
      setTimeout(function () {
        var i = queue.indexOf(u);
        if (i < 0) return;
        queue.splice(i, 1);
        u.dispatchEvent(new SpeechSynthesisErrorEvent('error', { utterance: u, error: 'synthesis-unavailable' }));
      }, 0);
    };
    SP.cancel = function () {
      var q = queue; queue = [];
      q.forEach(function (u) { u.dispatchEvent(new SpeechSynthesisErrorEvent('error', { utterance: u, error: 'canceled' })); });
    };
    SP.pause = function () {};
    SP.resume = function () {};
    var synth = Object.create(SP);
    ET.call(synth);
    synth.onvoiceschanged = null;
    [['SpeechSynthesis', SpeechSynthesis], ['SpeechSynthesisUtterance', SpeechSynthesisUtterance],
     ['SpeechSynthesisVoice', SpeechSynthesisVoice], ['SpeechSynthesisEvent', SpeechSynthesisEvent],
     ['SpeechSynthesisErrorEvent', SpeechSynthesisErrorEvent]].forEach(function (p) {
      try { Object.defineProperty(p[1], 'name', { value: p[0] }); } catch (x) { /* ignore */ }
      Object.defineProperty(win, p[0], { value: p[1], configurable: true, writable: true });
    });
    Object.defineProperty(win, 'speechSynthesis', { configurable: true, enumerable: true, get: function () { return synth; } });
  })();
  /* HTMLScriptElement.text (HTML 4.12.1): the child text, like textContent
   * (NetSurf declares it but it returns undefined) */
  (function () {
    var SP = win.HTMLScriptElement && win.HTMLScriptElement.prototype, el;
    if (!SP || !doc) return;
    try { el = doc.createElement('script'); if (typeof el.text === 'string') return; } catch (x) { return; }
    Object.defineProperty(SP, 'text', { configurable: true, enumerable: true,
      get: function () { return this.textContent; },
      set: function (v) { this.textContent = String(v); } });
  })();
  /* createImageBitmap (HTML 8.11): the pixels sit in a canvas */
  if (win.HTMLCanvasElement) (function () {   /* (NetSurf's own is an empty stub) */
    function ImageBitmap() { throw new TypeError('Illegal constructor'); }
    ['width', 'height'].forEach(function (k) {
      Object.defineProperty(ImageBitmap.prototype, k, { configurable: true, enumerable: true, get: function () { var c = this.__nsImageBitmapSource; return c ? c[k] : 0; } });
    });
    Object.defineProperty(ImageBitmap.prototype, 'close', { configurable: true, enumerable: true, writable: true, value: function close() { this.__nsImageBitmapSource = null; } });
    force(win, 'ImageBitmap', ImageBitmap);
    function bad(m) { return new (win.DOMException || Error)(m, 'InvalidStateError'); }
    force(win, 'createImageBitmap', function createImageBitmap(src, sx, sy, sw, sh) {
      var crop = arguments.length >= 5, o = arguments[crop ? 5 : 1] || {};
      function make(img, w, h) {
        if (!w || !h) throw bad("Failed to execute 'createImageBitmap': The source image could not be decoded.");
        var x = 0, y = 0, W = w, H = h;
        if (crop) {
          x = sx | 0; y = sy | 0; W = sw | 0; H = sh | 0;
          if (!W || !H) throw new RangeError("Failed to execute 'createImageBitmap': The crop rect " + (W ? 'height' : 'width') + ' is 0.');
          if (W < 0) { x += W; W = -W; } if (H < 0) { y += H; H = -H; }
        }
        var c = doc.createElement('canvas'), g, r = Object.create(ImageBitmap.prototype);
        c.width = o.resizeWidth || (o.resizeHeight ? Math.ceil(W * o.resizeHeight / H) : W);
        c.height = o.resizeHeight || (o.resizeWidth ? Math.ceil(H * o.resizeWidth / W) : H);
        g = c.getContext('2d');
        if (o.imageOrientation === 'flipY') { g.translate(0, c.height); g.scale(1, -1); }
        if (img.data && !img.nodeType) {
          var t = doc.createElement('canvas'); t.width = w; t.height = h; t.getContext('2d').putImageData(img, 0, 0); img = t;
        }
        g.drawImage(img, x, y, W, H, 0, 0, c.width, c.height);
        Object.defineProperty(r, '__nsImageBitmapSource', { value: c, writable: true, configurable: true });
        return r;
      }
      return new Promise(function (ok, no) {
        if (src instanceof win.Blob) {
          var i = new win.Image(), u = win.URL.createObjectURL(src);
          i.onload = function () { try { ok(make(i, i.naturalWidth, i.naturalHeight)); } catch (e) { no(e); } win.URL.revokeObjectURL(u); };
          i.onerror = function () { win.URL.revokeObjectURL(u); no(bad('The source image could not be decoded.')); };
          i.src = u;
        } else if (src && (src.nodeType || src.__nsImageBitmapSource || src.data)) {
          if (src.nodeType && !/^(img|canvas|image|video)$/i.test(src.localName)) throw new TypeError("Failed to execute 'createImageBitmap': the source is not an image");
          if (src.complete === false) throw bad('The image is not loaded yet.');
          setTimeout(function () { try { ok(make(src, src.naturalWidth || src.width, src.naturalHeight || src.height)); } catch (e) { no(e); } }, 0);
        } else throw new TypeError("Failed to execute 'createImageBitmap': the source is not an image");
      });
    });
  })();
  /* ---- WebAssembly (JavaScript Interface): wasm3 underneath, see
   * ns_wasm.c for window.__nswasm.  Every instance has a runtime of its
   * own; a Memory, Table or Global made by a script gets its real store
   * when it is first given to an instance */
  (function () {
    var N = win.__nswasm;
    if (!N) return;
    delete win.__nswasm;
    var W = {}, mods = new WeakMap(), fns = new WeakMap(), KIND = ['function', 'table', 'memory', 'global', 'tag'], PAGE = 65536;
    function hide(o, k, v) { Object.defineProperty(o, k, { value: v, configurable: true, writable: true }); }
    function tag(C, n) { Object.defineProperty(C.prototype, Symbol.toStringTag, { value: 'WebAssembly.' + n, configurable: true }); hide(W, n, C); }
    function mkErr(n) {
      var C = { [n]: class extends Error { constructor(m, o) { super(m, o); } } }[n];
      hide(C.prototype, 'name', n);
      hide(W, n, C);
      return C;
    }
    var CompileError = mkErr('CompileError'), LinkError = mkErr('LinkError'), RuntimeError = mkErr('RuntimeError');
    function isBytes(b) { return b instanceof ArrayBuffer || ArrayBuffer.isView(b) || Object.prototype.toString.call(b) === '[object ArrayBuffer]'; }
    function bytesOf(b, who) {
      if (!isBytes(b)) throw new TypeError(who + ': Argument 0 must be a buffer source');
      return ArrayBuffer.isView(b) ? new Uint8Array(b.buffer, b.byteOffset, b.byteLength).slice() : new Uint8Array(b).slice();
    }
    function idx(v, what) {
      v = Number(v);
      if (!isFinite(v) || v < 0 || v > 0xFFFFFFFF) throw new TypeError(what + ' must be convertible to a valid number');
      return Math.floor(v);
    }

    class Module {
      constructor(b) {
        var c = bytesOf(b, 'WebAssembly.Module()'), r = N.parse(c), ok;
        if (typeof r === 'string') throw new CompileError('WebAssembly.Module(): ' + r);
        /* big ones have their code checked when it first runs */
        if (c.length <= 65536 && (ok = N.make(c, null, null)) !== true) throw new CompileError('WebAssembly.Module(): ' + ok);
        mods.set(this, { b: c, im: r[0], ex: r[1] });
      }
      static imports(m) { return the(m).im.map(function (e) { return { module: e[1], name: e[2], kind: KIND[e[0]] }; }); }
      static exports(m) { return the(m).ex.map(function (e) { return { name: e[1], kind: KIND[e[0]] }; }); }
      static customSections(m) { the(m); return []; }
    }
    function the(m) { var d = mods.get(m); if (!d) throw new TypeError('Argument 0 must be a WebAssembly.Module'); return d; }

    /* the instance's state: handle, and the objects that stand for its parts */
    function Inst(d, imp) {
      var me = this, vals = [], globals = [], mems = [], tabs = [], refs = [null], known = new Map();
      this.f = []; this.t = []; this.m = []; this.g = []; this.d = d;
      if (d.im.length && (imp === null || typeof imp !== 'object' && typeof imp !== 'function'))
        throw new TypeError('WebAssembly.Instance(): Imports argument must be present and must be an object');
      d.im.forEach(function (e, n) {
        var where = 'WebAssembly.Instance(): Import #' + n + ' "' + e[1] + '"', o = imp[e[1]], v, bad = function (w) { throw new LinkError(where + ' "' + e[2] + '": ' + w); };
        if (o === null || typeof o !== 'object' && typeof o !== 'function') throw new TypeError(where + ': module is not an object or function');
        v = o[e[2]];
        if (e[0] === 0) {
          if (typeof v !== 'function') bad('function import requires a callable');
          vals[e[3]] = v;
        } else if (e[0] === 1) {
          if (!(v instanceof Table)) bad('table import requires a WebAssembly.Table');
          if (v._h) bad('this table belongs to another instance, which is not supported');
          tabs.push([e[3], v._v.length]); me.t[e[3]] = v;
        } else if (e[0] === 2) {
          if (!(v instanceof Memory)) bad('memory import must be a WebAssembly.Memory object');
          if (v._h) bad('this memory belongs to another instance, which is not supported');
          if (v._n < e[4]) bad('memory import has ' + v._n + ' pages which is smaller than the declared initial of ' + e[4]);
          mems.push([e[3], v._n, v._max === undefined ? -1 : v._max]); me.m[e[3]] = v;
        } else if (e[0] === 3) {
          if (v instanceof Global) { globals.push([e[3], v.value]); me.g[e[3]] = v; }
          else if (e[4] === 'i64' ? typeof v === 'bigint' : /ref$/.test(e[4]) || typeof v === 'number') globals.push([e[3], v]);
          else bad('global import must be a ' + (e[4] === 'i64' ? 'BigInt' : 'number') + ' or WebAssembly.Global object');
        } else bad('tag imports are not supported');
      });
      var h = N.make(d.b, vals, [
        function (m) { return m === 'stack overflow' ? new RangeError('Maximum call stack size exceeded') : new RuntimeError(m); },
        function (v) { var i = known.get(v); if (i === undefined) { i = refs.length; refs.push(v); known.set(v, i); } return i; },
        function (i) { return refs[i]; },
        function (v) { var f = fns.get(v); if (!f || f[0] !== h) throw new TypeError('function-typed object expected'); return f[1]; },
        function (i) { return me.fn(i); }
      ], globals, mems, tabs);
      if (typeof h === 'string') throw /\[trap\]/.test(h) ? new RuntimeError('WebAssembly.Instance(): ' + h.slice(7)) : new LinkError('WebAssembly.Instance(): ' + h);
      this.h = h;
      this.m.forEach(function (m, i) { m._bind(h, i); });
      this.t.forEach(function (t, i) { t._bind(h, i, me); });
      this.g.forEach(function (g, i) { if (g._mut) { g._h = h; g._i = i; } });
    }
    Inst.prototype.fn = function (i) {
      var f = this.f[i];
      if (!f) {
        f = this.f[i] = N.func(this.h, i);
        Object.defineProperty(f, 'name', { value: String(i), configurable: true });
        fns.set(f, [this.h, i]);
      }
      return f;
    };
    Inst.prototype.part = function (kind, i, t) {
      if (kind === 0) return this.fn(i);
      if (kind === 1) return this.t[i] || (this.t[i] = Object.create(Table.prototype)._bind(this.h, i, this));
      if (kind === 2) return this.m[i] || (this.m[i] = Object.create(Memory.prototype)._bind(this.h, i));
      if (kind === 3) { var g = this.g[i]; if (!g) { g = this.g[i] = Object.create(Global.prototype); hide(g, '_h', this.h); hide(g, '_i', i); hide(g, '_t', t); } return g; }
    };
    class Instance {
      constructor(m, imp) { start(this, the(m), imp); }
    }
    function start(self, d, imp) {
      var s = new Inst(d, imp), ex = Object.create(null);
      d.ex.forEach(function (e) { var v = s.part(e[0], e[2], e[3]); if (v !== undefined) Object.defineProperty(ex, e[1], { value: v, enumerable: true }); });
      Object.defineProperty(self, 'exports', { value: Object.freeze(ex), enumerable: true, configurable: true });
      N.start(s.h);
      return self;
    }

    class Memory {
      constructor(o) {
        if (!o || typeof o !== 'object') throw new TypeError("WebAssembly.Memory(): Argument 0 must be a memory descriptor");
        var n = idx(o.initial !== undefined ? o.initial : o.minimum, "WebAssembly.Memory(): Property 'initial'"), x = o.maximum === undefined ? undefined : idx(o.maximum, "WebAssembly.Memory(): Property 'maximum'");
        if (n > PAGE || x > PAGE) throw new TypeError("WebAssembly.Memory(): the size is above the upper bound");
        if (x !== undefined && x < n) throw new RangeError("WebAssembly.Memory(): Property 'maximum': value " + x + " is below the lower bound " + n);
        hide(this, '_n', n); hide(this, '_max', x); hide(this, '_h', null); hide(this, '_i', 0); hide(this, '_b', new ArrayBuffer(n * PAGE));
      }
      _bind(h, i) {
        var b = this._b;
        hide(this, '_h', h); hide(this, '_i', i); hide(this, '_b', null);
        if (b) {
          /* what a script wrote before the module's own data went in */
          var from = new Uint8Array(b), to = new Uint8Array(N.mem(h, i));
          for (var k = 0, w = new Uint32Array(b); k < w.length; k++) if (w[k]) for (var j = k * 4; j < k * 4 + 4; j++) if (from[j] && !to[j]) to[j] = from[j];
        }
        return this;
      }
      get buffer() { return this._h ? N.mem(this._h, this._i) : this._b; }
      grow(d) {
        d = idx(d, 'WebAssembly.Memory.grow(): Argument 0');
        var r;
        if (this._h) r = N.mem(this._h, this._i, d);
        else {
          r = this._n;
          if (r + d > (this._max === undefined ? 4096 : this._max)) r = -1;
          else { var b = new ArrayBuffer((r + d) * PAGE); new Uint8Array(b).set(new Uint8Array(this._b)); hide(this, '_b', b); hide(this, '_n', r + d); }
        }
        if (r < 0) throw new RangeError('WebAssembly.Memory.grow(): Maximum memory size exceeded');
        return r;
      }
    }
    class Table {
      constructor(o, v) {
        if (!o || typeof o !== 'object') throw new TypeError('WebAssembly.Table(): Argument 0 must be a table descriptor');
        if (o.element !== 'anyfunc' && o.element !== 'funcref' && o.element !== 'externref') throw new TypeError("WebAssembly.Table(): Descriptor property 'element' must be a WebAssembly reference type");
        var n = idx(o.initial !== undefined ? o.initial : o.minimum, "WebAssembly.Table(): Property 'initial'");
        if (n > 1e6) throw new RangeError('WebAssembly.Table(): the size is above the upper bound');
        hide(this, '_h', null); hide(this, '_i', 0); hide(this, '_e', o.element); hide(this, '_max', o.maximum);
        hide(this, '_v', new Array(n).fill(v === undefined ? (o.element === 'externref' ? undefined : null) : v));
      }
      _bind(h, i, s) {
        var v = this._v;
        hide(this, '_h', h); hide(this, '_i', i); hide(this, '_v', null); hide(this, '_s', s);
        if (v) for (var k = 0; k < v.length; k++) if (v[k] != null && N.table(h, i, 1, k, null) === null) N.table(h, i, 2, k, v[k]);
        return this;
      }
      get length() { return this._h ? N.table(this._h, this._i, 0) : this._v.length; }
      get(k) {
        k = idx(k, 'WebAssembly.Table.get(): Argument 0');
        if (k >= this.length) throw new RangeError('WebAssembly.Table.get(): invalid address ' + k);
        return this._h ? N.table(this._h, this._i, 1, k, null) : this._v[k];
      }
      set(k, v) {
        k = idx(k, 'WebAssembly.Table.set(): Argument 0');
        if (k >= this.length) throw new RangeError('WebAssembly.Table.set(): invalid address ' + k);
        if (v === undefined) v = null;
        if (this._h) N.table(this._h, this._i, 2, k, v);
        else {
          if (v !== null && this._e !== 'externref' && !fns.has(v)) throw new TypeError("WebAssembly.Table.set(): Argument 1 is invalid for table: function-typed object expected");
          this._v[k] = v;
        }
      }
      grow(d, v) {
        d = idx(d, 'WebAssembly.Table.grow(): Argument 0');
        if (v === undefined) v = null;
        var r = this._h ? N.table(this._h, this._i, 3, d, v) : this._v.length;
        if (!this._h) { if (r + d > (this._max === undefined ? 1e6 : this._max)) r = -1; else for (var k = 0; k < d; k++) this._v.push(v); }
        if (r < 0) throw new RangeError('WebAssembly.Table.grow(): failed to grow table by ' + d);
        return r;
      }
    }
    function toType(t, v) {
      if (t === 'i32') return v | 0;
      if (t === 'i64') return BigInt.asIntN(64, v === undefined ? 0n : typeof v === 'bigint' ? v : BigInt(v));
      if (t === 'f32') return Math.fround(v === undefined ? 0 : v);
      if (t === 'f64') return v === undefined ? 0 : +v;
      return v === undefined ? null : v;
    }
    class Global {
      constructor(o, v) {
        if (!o || typeof o !== 'object') throw new TypeError('WebAssembly.Global(): Argument 0 must be a global descriptor');
        var t = o.value === 'anyfunc' ? 'funcref' : String(o.value);
        if (!/^(i32|i64|f32|f64|funcref|externref)$/.test(t)) throw new TypeError("WebAssembly.Global(): Descriptor property 'value' must be a WebAssembly type");
        hide(this, '_t', t); hide(this, '_mut', !!o.mutable); hide(this, '_h', null); hide(this, '_i', 0); hide(this, '_v', toType(t, v));
      }
      get value() { return this._h ? N.global(this._h, this._i) : this._v; }
      set value(v) {
        if (this._h) N.global(this._h, this._i, v);
        else if (!this._mut) throw new TypeError("set WebAssembly.Global.value: Can't set the value of an immutable global.");
        else this._v = toType(this._t, v);
      }
      valueOf() { return this.value; }
    }
    ['Module', 'Instance', 'Memory', 'Table', 'Global'].forEach(function (n, i) { tag([Module, Instance, Memory, Table, Global][i], n); });

    function later(f) { return new Promise(function (ok, no) { setTimeout(function () { try { ok(f()); } catch (e) { no(e); } }, 0); }); }
    function made(m, imp) { return start(Object.create(Instance.prototype), the(m), imp); }
    function rename(e, who) { try { if (e && typeof e.message === 'string') e.message = e.message.replace(/^WebAssembly\.(Module|Instance)\(\)/, 'WebAssembly.' + who + '()'); } catch (x) { /* ignore */ } return e; }
    var API = {
      validate: function validate(b) {
        var c = bytesOf(b, 'WebAssembly.validate()');
        return typeof N.parse(c) !== 'string' && N.make(c, null, null) === true;
      },
      compile: function compile(b) {
        try { b = bytesOf(b, 'WebAssembly.compile()'); } catch (e) { return Promise.reject(e); }
        return later(function () { try { return new Module(b); } catch (e) { throw rename(e, 'compile'); } });
      },
      instantiate: function instantiate(b, imp) {
        if (b instanceof Module) return later(function () { try { return made(b, imp); } catch (e) { throw rename(e, 'instantiate'); } });
        try { b = bytesOf(b, 'WebAssembly.instantiate()'); } catch (e) { return Promise.reject(e); }
        return later(function () { try { var m = new Module(b); return { module: m, instance: made(m, imp) }; } catch (e) { throw rename(e, 'instantiate'); } });
      },
      compileStreaming: function compileStreaming(r) { return stream(r, 'compileStreaming').then(function (b) { return W.compile(b); }); },
      instantiateStreaming: function instantiateStreaming(r, imp) { return stream(r, 'instantiateStreaming').then(function (b) { return W.instantiate(b, imp); }); }
    };
    function stream(r, who) {
      return Promise.resolve(r).then(function (r) {
        if (!(r instanceof win.Response)) throw new TypeError('WebAssembly.' + who + '(): Argument 0 must be a Response or a Promise resolving to one');
        if (!r.ok) throw new TypeError('WebAssembly.' + who + '(): HTTP status code is not ok');
        if (!/^application\/wasm\s*$/i.test(r.headers.get('content-type') || '')) throw new TypeError("WebAssembly." + who + "(): Incorrect response MIME type. Expected 'application/wasm'.");
        return r.arrayBuffer();
      });
    }
    Object.keys(API).forEach(function (k) { Object.defineProperty(W, k, { value: API[k], enumerable: true, configurable: true, writable: true }); });
    Object.defineProperty(W, Symbol.toStringTag, { value: 'WebAssembly', configurable: true });
    Object.defineProperty(win, 'WebAssembly', { value: W, configurable: true, writable: true });
  })();
  /* Web IDL 3.7.3: each interface prototype has @@toStringTag = the
   * interface name, so Object.prototype.toString.call(document.body) is
   * "[object HTMLBodyElement]", not "[object Object]".  Libraries tell
   * plain data from platform objects this way: Vue 2 made every DOM
   * node it met reactive, walking the whole document and window. */
  (function () {
    var TAG = Symbol.toStringTag, OTS = Object.prototype.toString;
    var ES = /^(Object|Function|Array|Number|Boolean|String|Symbol|Date|RegExp|Promise|Proxy|Reflect|Map|Set|WeakMap|WeakSet|WeakRef|FinalizationRegistry|ArrayBuffer|SharedArrayBuffer|DataView|BigInt|Iterator|JSON|Math|Atomics|Intl|WebAssembly)$|Error$|Array$/;
    try {
      var names = Object.getOwnPropertyNames(win);
      for (var i = 0; i < names.length; i++) {
        var n = names[i], c;
        if (!/^[A-Z]/.test(n) || ES.test(n)) continue;
        var d = Object.getOwnPropertyDescriptor(win, n);
        if (!d || !('value' in d)) continue;
        c = d.value;
        if (typeof c !== 'function' || !c.prototype || typeof c.prototype !== 'object') continue;
        var p = c.prototype;
        if (Object.prototype.hasOwnProperty.call(p, TAG)) continue;
        try { Object.defineProperty(p, TAG, { value: n, configurable: true }); } catch (x) { /* ignore */ }
      }
      if (OTS.call(win) === '[object Object]')
        Object.defineProperty(win, TAG, { value: 'Window', configurable: true });
    } catch (e) { /* ignore */ }
  })();
  /* Cloudflare's bot check does not let this browser through (its
   * fingerprinting rejects the engine): once a page has shown its
   * interstitial for 20 s, across its own reloads, the card offers the
   * link for another device instead of an endless "verifying" */
  (function () {
    if (typeof win.__nscfblocked !== 'function' || win.top !== win) return;
    var tell = win.__nscfblocked, KEY = '__nscf:' + String(win.location.host) + String(win.location.pathname);
    /* the page's own scripts may replace these: keep the real ones */
    var DP = win.Document && win.Document.prototype, byId = DP && DP.getElementById, qs = DP && DP.querySelector;
    if (typeof byId !== 'function' || typeof qs !== 'function') return;
    function isBlockPage() {
      return !!byId.call(doc, 'cf-wrapper') && !!byId.call(doc, 'cf-error-details') &&
        /cloudflare/i.test(String(doc.title));
    }
    function isChallenge() {
      /* the interstitial ("Just a moment...") loads its orchestrator;
       * ordinary pages may carry _cf_chl_opt for background scripts */
      return !!qs.call(doc, 'script[src*="/challenge-platform/"][src*="/orchestrate/chl_page"]');
    }
    function check() {
      /* "Sorry, you have been blocked": no wait, it will not pass */
      if (isBlockPage()) {
        tell(doc);
        return;
      }
      if (!isChallenge()) {
        try { win.sessionStorage.removeItem(KEY); } catch (e) { /* ignore */ }
        return;
      }
      var first = 0, now = Date.now();
      try { first = +win.sessionStorage.getItem(KEY) || 0; } catch (e) { /* ignore */ }
      if (!first || now - first > 600000) {
        first = now;
        try { win.sessionStorage.setItem(KEY, String(now)); } catch (e) { /* ignore */ }
      }
      var wait = 20000 - (now - first);
      setTimeout(function () { if (isChallenge()) tell(doc); }, wait > 0 ? wait : 0);
    }
    if (doc.readyState === 'loading') doc.addEventListener('DOMContentLoaded', check);
    else setTimeout(check, 0);
  })();
  /* navigator's attributes live on Navigator.prototype as getters (Web
   * IDL), whatever above set them as own properties */
  (function () {
    var nav = win.navigator, NP = nav && Object.getPrototypeOf(nav);
    if (!NP || NP === Object.prototype) return;
    Object.getOwnPropertyNames(nav).forEach(function (k) {
      var d = Object.getOwnPropertyDescriptor(nav, k);
      if (!d || !d.configurable) return;
      var g = d.get;
      if (!g) {
        var v = d.value;
        if (typeof v === 'function') {
          try { Object.defineProperty(NP, k, { value: nm(v, k), writable: true, configurable: true, enumerable: true }); delete nav[k]; } catch (e) { /* ignore */ }
          return;
        }
        g = Object.getOwnPropertyDescriptor({ get [k]() { return v; } }, k).get;
      }
      try { Object.defineProperty(NP, k, { get: nm(g, 'get ' + k), configurable: true, enumerable: true }); delete nav[k]; } catch (e) { /* ignore */ }
    });
  })();
  /* Reflected attributes (HTML 2.6.1).  The generated bindings have many of
   * them as getters that give undefined and setters that do nothing, and
   * frameworks set the property wherever the name is "in" the element: a
   * placeholder, hidden or required set so was lost. */
  (function () {
    var HE = win.HTMLElement, HEp = HE && HE.prototype, EP = win.Element && win.Element.prototype;
    if (!HEp || !EP || !doc) return;
    /* classes of the elements libdom has none for: a wrapper made for one
     * takes its prototype from here (dukky_tag_prototype) */
    var TAGS = { video: 'Video', audio: 'Audio', source: 'Source', track: 'Track', details: 'Details', dialog: 'Dialog', span: 'Span', time: 'Time',
      data: 'Data', output: 'Output', progress: 'Progress', meter: 'Meter', embed: 'Embed', picture: 'Picture', datalist: 'DataList' }, tp = Object.create(null);
    Object.keys(TAGS).forEach(function (t) {
      var name = 'HTML' + TAGS[t] + 'Element', C = win[name], P = C && C.prototype;
      if (!P || !HEp.isPrototypeOf(P)) {
        C = function () { throw new TypeError('Illegal constructor'); };
        var old = P;
        P = C.prototype = Object.create(HEp);
        /* what was put on the class so far (datalist.options) */
        if (old && old !== HEp && old !== Object.prototype) Object.getOwnPropertyNames(old).forEach(function (k) { if (k !== 'constructor') try { Object.defineProperty(P, k, Object.getOwnPropertyDescriptor(old, k)); } catch (e) { /* ignore */ } });
        Object.defineProperty(P, 'constructor', { value: C, writable: true, configurable: true });
        Object.defineProperty(P, Symbol.toStringTag, { value: name, configurable: true });
        Object.defineProperty(C, 'name', { value: name, configurable: true });
        force(win, name, C);
      }
      tp[t] = P;
    });
    Object.defineProperty(win, '__nsTagProto', { value: tp });
    if (Object.getPrototypeOf(doc.createElement('dialog')) === tp.dialog)
      /* (the stand-ins on HTMLElement.prototype: not needed now) */
      ['open', 'name', 'returnValue', 'show', 'showModal', 'close', 'requestClose'].forEach(function (k) { delete HEp[k]; });

    function put(P, k, get, set) { if (P) Object.defineProperty(P, k, { configurable: true, enumerable: true, get: get, set: set }); }
    function url(el, v) { try { return new URL(v, (el.ownerDocument || doc).baseURI || win.location.href).href; } catch (e) { return v; } }
    function str(P, k, a, dv) { put(P, k, function () { var v = this.getAttribute(a); return v === null ? dv : v; }, function (v) { setA(this, a, String(v)); }); }
    function bool(P, k, a) { put(P, k, function () { return this.hasAttribute(a); }, function (v) { if (v) setA(this, a, ''); else remA(this, a); }); }
    function int(P, k, a, dv) {
      put(P, k, function () { var v = parseInt(this.getAttribute(a), 10); return isNaN(v) || (v < 0 && dv >= 0 && a !== 'start' && a !== 'value') ? dv : v; },
        function (v) { setA(this, a, String(v | 0)); });
    }
    function href(P, k, a, dv) { put(P, k, function () { var v = this.getAttribute(a); return v === null || v === '' ? (dv ? String((this.ownerDocument || doc).URL) : '') : url(this, v); }, function (v) { setA(this, a, String(v)); }); }
    /* one of a list of words, the first for a wrong one, dv for none */
    function word(P, k, a, list, dv) {
      put(P, k, function () { var v = this.getAttribute(a); if (v === null) return dv; v = v.toLowerCase(); return list.indexOf(v) >= 0 ? v : list[0]; }, function (v) { if (v === null && dv === null) remA(this, a); else setA(this, a, String(v)); });
    }
    function proto(n) { var C = win['HTML' + n + 'Element']; return C && C.prototype; }
    var A = { acceptCharset: 'accept-charset', htmlFor: 'for', httpEquiv: 'http-equiv' };
    function attr(k) { return A[k] || k.toLowerCase(); }
    /* kind:names (=default) for each class */
    var T = {
      Input: 's:placeholder pattern min max step accept autocomplete formTarget name dirName|b:multiple required formNoValidate|i:minLength=-1 size=20|h:formAction',
      TextArea: 's:placeholder autocomplete wrap dirName|b:required|i:minLength=-1 maxLength=-1 cols=20 rows=2',
      Select: 's:autocomplete|b:required|i:size=0', OptGroup: 's:label|b:disabled', FieldSet: 's:name|b:disabled', Button: 's:formTarget|b:formNoValidate|h:formAction',
      Form: 's:name rel autocomplete=on', Image: 's:srcset sizes referrerPolicy', Anchor: 's:download ping type hreflang referrerPolicy', Area: 's:download ping rel referrerPolicy',
      Link: 's:as integrity referrerPolicy imageSrcset imageSizes|b:disabled', Script: 's:integrity referrerPolicy|b:async', IFrame: 's:allow srcdoc referrerPolicy|b:allowFullscreen',
      Source: 's:type media srcset sizes|u:src|i:width=0 height=0', Track: 's:srclang label|u:src|b:default', Embed: 's:type width height|u:src', Meta: 's:media',
      TableCell: 's:headers scope abbr|i:colSpan=1 rowSpan=1', TableCol: 'i:span=1', OList: 's:type|b:reversed|i:start=1', UList: 's:type', LI: 'i:value=0', Mod: 's:dateTime|u:cite',
      Time: 's:dateTime', Data: 's:value', Output: 's:name', HR: 's:color', Video: 'i:width=0 height=0'
    };
    function table(P, spec) {
      if (P) spec.split('|').forEach(function (g) {
        var kind = g.charAt(0);
        g.substring(2).split(' ').forEach(function (n) {
          var p = n.split('='), k = p[0], a = attr(k);
          if (kind === 's') str(P, k, a, p[1] || ''); else if (kind === 'b') bool(P, k, a); else if (kind === 'i') int(P, k, a, +p[1]); else href(P, k, a, kind === 'h');
        });
      });
    }
    Object.keys(T).forEach(function (c) { table(proto(c), T[c]); });
    table(HEp, 's:accessKey autocapitalize enterKeyHint inputMode|b:autofocus inert');
    /* the class's own stubs of what is on HTMLElement: out of the way */
    ['Input', 'TextArea', 'Select', 'Button', 'Anchor', 'Area', 'Object', 'Script', 'Style', 'Link', 'IFrame'].forEach(function (c) {
      var P = proto(c);
      if (P) ['autofocus', 'inputMode', 'tabIndex', 'accessKey', 'nonce'].forEach(function (k) { if (Object.prototype.hasOwnProperty.call(P, k)) try { delete P[k]; } catch (e) { /* ignore */ } });
    });
    var ENC = ['application/x-www-form-urlencoded', 'multipart/form-data', 'text/plain'], CO = ['anonymous', 'use-credentials'], FPR = ['auto', 'high', 'low'], M3 = ['get', 'post', 'dialog'];
    ['Form', 'Input', 'Button'].forEach(function (c) {
      var P = proto(c), f = c === 'Form';
      word(P, f ? 'enctype' : 'formEnctype', f ? 'enctype' : 'formenctype', ENC, f ? ENC[0] : '');
      word(P, f ? 'method' : 'formMethod', f ? 'method' : 'formmethod', M3, f ? 'get' : '');
      if (f) word(P, 'encoding', 'enctype', ENC, ENC[0]);
    });
    ['Image', 'Link', 'Script'].forEach(function (c) { word(proto(c), 'crossOrigin', 'crossorigin', CO, null); word(proto(c), 'fetchPriority', 'fetchpriority', FPR, 'auto'); });
    /* script.async: a script made here runs as soon as it arrives, unless
     * async was set to false: then in the order the scripts were added */
    if (win.__nsordered) put(proto('Script'), 'async', function () { return this.hasAttribute('async') || (!this.isConnected && !win.__nsordered(this)); },
      function (v) { win.__nsordered(this, !v); if (v) setA(this, 'async', ''); else remA(this, 'async'); });
    ['Image', 'IFrame'].forEach(function (c) { word(proto(c), 'loading', 'loading', ['eager', 'lazy'], 'eager'); });
    word(proto('Track'), 'kind', 'kind', ['metadata', 'subtitles', 'captions', 'descriptions', 'chapters'], 'subtitles');
    put(HEp, 'hidden', function () { var v = this.getAttribute('hidden'); return v === null ? false : v.toLowerCase() === 'until-found' ? 'until-found' : true; },
      function (v) { if (v === 'until-found') setA(this, 'hidden', v); else if (v) setA(this, 'hidden', ''); else remA(this, 'hidden'); });
    put(HEp, 'tabIndex', function () {
      var v = parseInt(this.getAttribute('tabindex'), 10);
      if (!isNaN(v)) return v;
      return /^(input|select|textarea|button|iframe|object|summary|video|audio)$/i.test(this.nodeName) || (/^(a|area)$/i.test(this.nodeName) && this.hasAttribute('href')) || this.isContentEditable ? 0 : -1;
    }, function (v) { setA(this, 'tabindex', String(v | 0)); });
    put(HEp, 'draggable', function () {
      var v = String(this.getAttribute('draggable') || '').toLowerCase();
      return v === 'true' || (v !== 'false' && (/^img$/i.test(this.nodeName) || (/^a$/i.test(this.nodeName) && this.hasAttribute('href'))));
    }, function (v) { setA(this, 'draggable', v ? 'true' : 'false'); });
    function up(el, a, yes, no) {
      for (; el && el.nodeType === 1; el = el.parentNode) { var v = el.getAttribute(a); if (v !== null) { v = v.toLowerCase(); if (yes.indexOf(v) >= 0) return true; if (no.indexOf(v) >= 0) return false; } }
      return undefined;
    }
    put(HEp, 'spellcheck', function () { return up(this, 'spellcheck', ['', 'true'], ['false']) !== false; }, function (v) { setA(this, 'spellcheck', v ? 'true' : 'false'); });
    put(HEp, 'translate', function () { return up(this, 'translate', ['', 'yes'], ['no']) !== false; }, function (v) { setA(this, 'translate', v ? 'yes' : 'no'); });
    put(HEp, 'contentEditable', function () { var v = this.getAttribute('contenteditable'); if (v === null) return 'inherit'; v = v.toLowerCase(); return v === '' ? 'true' : /^(true|false|plaintext-only)$/.test(v) ? v : 'inherit'; },
      function (v) { v = String(v).toLowerCase(); if (v === 'inherit') remA(this, 'contenteditable'); else if (/^(true|false|plaintext-only)$/.test(v)) setA(this, 'contenteditable', v); else throw new win.DOMException("The value provided ('" + v + "') is not one of 'true', 'false', 'plaintext-only', or 'inherit'.", 'SyntaxError'); });
    put(HEp, 'isContentEditable', function () { return up(this, 'contenteditable', ['', 'true', 'plaintext-only'], ['false']) === true; });
    /* ARIAMixin */
    function nullable(k, a) { put(EP, k, function () { return this.getAttribute(a); }, function (v) { if (v === null || v === undefined) remA(this, a); else setA(this, a, String(v)); }); }
    nullable('role', 'role');
    ('Atomic AutoComplete BrailleLabel BrailleRoleDescription Busy Checked ColCount ColIndex ColIndexText ColSpan Current Description Disabled Expanded HasPopup Hidden Invalid KeyShortcuts Label Level Live ' +
     'Modal MultiLine MultiSelectable Orientation Placeholder PosInSet Pressed ReadOnly Relevant Required RoleDescription RowCount RowIndex RowIndexText RowSpan Selected SetSize Sort ValueMax ValueMin ValueNow ValueText')
      .split(' ').forEach(function (n) { nullable('aria' + n, 'aria-' + n.toLowerCase()); });
    /* the form an element belongs to */
    function formOf(el) {
      var id = el.getAttribute('form');
      if (id !== null) { var f = (el.ownerDocument || doc).getElementById(id); return f && /^form$/i.test(f.nodeName) ? f : null; }
      return el.closest ? el.closest('form') : null;
    }
    ['TextArea', 'FieldSet', 'Object', 'Output'].forEach(function (c) { put(proto(c), 'form', function () { return formOf(this); }); });
    put(proto('Option'), 'text', function () { return this.textContent.replace(/[ \t\n\f\r]+/g, ' ').trim(); }, function (v) { this.textContent = String(v); });
    put(proto('Option'), 'form', function () { var s = this.closest('select'); return s ? formOf(s) : null; });
    put(proto('Legend'), 'form', function () { var p = this.parentNode; return p && /^fieldset$/i.test(p.nodeName) ? formOf(p) : null; });
    put(proto('Label'), 'control', function () {
      var id = this.getAttribute('for'), e;
      if (id === null) return this.querySelector('input:not([type=hidden]),select,textarea,button,meter,output,progress');
      e = (this.ownerDocument || doc).getElementById(id);
      return e && /^(input|select|textarea|button|meter|output|progress)$/i.test(e.nodeName) ? e : null;
    });
    put(proto('Label'), 'form', function () { var c = this.control; return c ? c.form || null : null; });
    put(proto('Input'), 'list', function () { var id = this.getAttribute('list'), e = id ? (this.ownerDocument || doc).getElementById(id) : null; return e && /^datalist$/i.test(e.nodeName) ? e : null; });
    ['width', 'height'].forEach(function (k) {
      put(proto('Input'), k, function () { return this.type === 'image' ? Math.round(this.getBoundingClientRect()[k]) : 0; }, function (v) { setA(this, k, String(v | 0)); });
    });
    put(proto('Anchor'), 'text', function () { return this.textContent; }, function (v) { this.textContent = v; });
    put(proto('FieldSet'), 'type', function () { return 'fieldset'; });
    put(proto('FieldSet'), 'elements', function () { return this.querySelectorAll('input,select,textarea,button,fieldset,output,object'); });
    put(proto('Output'), 'type', function () { return 'output'; });
    put(proto('Output'), 'value', function () { return this.textContent; }, function (v) { this.textContent = String(v); });
    put(proto('Output'), 'defaultValue', function () { return this.textContent; }, function (v) { this.textContent = String(v); });
    function num(el, a, dv) { var v = parseFloat(el.getAttribute(a)); return isFinite(v) ? v : dv; }
    function setNum(a) { return function (v) { setA(this, a, String(+v)); }; }
    var PP = proto('Progress'), MT = proto('Meter');
    put(PP, 'max', function () { var m = num(this, 'max', 1); return m > 0 ? m : 1; }, setNum('max'));
    put(PP, 'value', function () { return Math.min(this.max, Math.max(0, num(this, 'value', 0))); }, setNum('value'));
    put(PP, 'position', function () { return this.hasAttribute('value') ? this.value / this.max : -1; });
    put(MT, 'min', function () { return num(this, 'min', 0); }, setNum('min'));
    put(MT, 'max', function () { return Math.max(this.min, num(this, 'max', 1)); }, setNum('max'));
    function within(m, v) { return Math.min(m.max, Math.max(m.min, v)); }
    put(MT, 'value', function () { return within(this, num(this, 'value', 0)); }, setNum('value'));
    put(MT, 'low', function () { return within(this, num(this, 'low', this.min)); }, setNum('low'));
    put(MT, 'high', function () { return Math.max(this.low, within(this, num(this, 'high', this.max))); }, setNum('high'));
    put(MT, 'optimum', function () { return within(this, num(this, 'optimum', (this.min + this.max) / 2)); }, setNum('optimum'));
  })();
  /* Members the bindings lack, or have as stubs that give undefined */
  (function () {
    if (!doc || !win.HTMLElement) return;
    var HEp = win.HTMLElement.prototype, EP = win.Element.prototype, DP = win.Document && win.Document.prototype, NP = win.Node.prototype;
    var IP = win.HTMLInputElement.prototype, TP = win.HTMLTextAreaElement.prototype, EVP = win.Event.prototype;
    function put(P, k, get, set) { if (P) Object.defineProperty(P, k, { configurable: true, enumerable: true, get: get, set: set }); }
    function meth(P, k, f) { if (P && typeof Object.getOwnPropertyDescriptor(P, k) === 'undefined' && !(k in P)) Object.defineProperty(P, k, { configurable: true, enumerable: true, writable: true, value: f }); }
    function hid(o, k, v) { Object.defineProperty(o, k, { value: v, writable: true, configurable: true }); return v; }
    /* events */
    if (new win.Event('x').timeStamp === undefined) {
      var perf = win.performance;
      put(EVP, 'timeStamp', function () { return this.__nsTS !== undefined ? this.__nsTS : hid(this, '__nsTS', perf && perf.now ? perf.now() : Date.now()); });
    }
    if (!('srcElement' in EVP)) put(EVP, 'srcElement', function () { return this.target; });
    if (!('returnValue' in EVP)) put(EVP, 'returnValue', function () { return !this.defaultPrevented; }, function (v) { if (!v) this.preventDefault(); });
    if (!('cancelBubble' in EVP)) put(EVP, 'cancelBubble', function () { return !!this.__nsCB; }, function (v) { if (v) { hid(this, '__nsCB', true); this.stopPropagation(); } });
    var UP = win.UIEvent && win.UIEvent.prototype, MP = win.MouseEvent && win.MouseEvent.prototype;
    ['KeyboardEvent', 'InputEvent'].forEach(function (n) { var P = win[n] && win[n].prototype; if (P) put(P, 'isComposing', function () { return !!this.__nsIC; }); });
    if (MP) [['pageX', 'clientX', 'scrollX'], ['pageY', 'clientY', 'scrollY']].forEach(function (p, i) {
      var c = p[1], s = p[2], y = i === 1, side = y ? 'top' : 'left', bs = y ? 'clientTop' : 'clientLeft';
      if (!(p[0] in MP)) put(MP, p[0], function () { return (this[c] || 0) + (win[s] || 0); });
      if (!((y ? 'y' : 'x') in MP)) put(MP, y ? 'y' : 'x', function () { return this[c]; });
      if (!((y ? 'layerY' : 'layerX') in MP)) put(MP, y ? 'layerY' : 'layerX', function () { return this[y ? 'offsetY' : 'offsetX']; });
      if (!((y ? 'offsetY' : 'offsetX') in MP)) put(MP, y ? 'offsetY' : 'offsetX', function () {
        var t = this.target;
        return t && t.getBoundingClientRect ? Math.round(this[c] - t.getBoundingClientRect()[side] - (t[bs] || 0)) : (this[c] || 0);
      });
      if (!((y ? 'movementY' : 'movementX') in MP)) put(MP, y ? 'movementY' : 'movementX', function () { return 0; });
    });
    /* nodes and elements */
    if (doc.createElement('p').nodeValue === undefined) {
      var nv = Object.getOwnPropertyDescriptor(NP, 'nodeValue');
      put(NP, 'nodeValue', function () { var v = nv && nv.get ? nv.get.call(this) : null; return v === undefined ? null : v; }, function (v) { if (nv && nv.set) nv.set.call(this, v === null ? '' : v); });
    }
    meth(EP, 'checkVisibility', function (o) {
      if (!this.isConnected) return false;
      for (var e = this; e && e.nodeType === 1; e = e.parentElement) {
        var s = win.getComputedStyle(e);
        if (s.display === 'none' || (e === this && s.display === 'contents')) return false;
        if (o && (o.opacityProperty || o.checkOpacity) && s.opacity === '0') return false;
        if (e === this && o && (o.visibilityProperty || o.checkVisibilityCSS) && s.visibility !== 'visible') return false;
      }
      return true;
    });
    meth(EP, 'getHTML', function () { return this.innerHTML; });
    meth(EP, 'setPointerCapture', function () {}); meth(EP, 'releasePointerCapture', function () {});
    meth(EP, 'hasPointerCapture', function () { return false; });
    meth(EP, 'scrollIntoViewIfNeeded', function () { var r = this.getBoundingClientRect(); if (r.top < 0 || r.bottom > win.innerHeight) this.scrollIntoView({ block: 'center' }); });
    meth(EP, 'requestFullscreen', function () { return Promise.reject(new TypeError('Fullscreen is not supported')); });
    put(HEp, 'outerText', function () { return this.innerText; }, function (v) { var t = doc.createTextNode(String(v)); if (this.parentNode) this.parentNode.replaceChild(t, this); });
    /* the document */
    var D = DP || Object.getPrototypeOf(doc);
    if (doc.scrollingElement !== doc.documentElement) put(D, 'scrollingElement', function () { return this.compatMode === 'BackCompat' ? this.body : this.documentElement; });
    if (!('fullscreenElement' in doc)) { put(D, 'fullscreenElement', function () { return null; }); put(D, 'fullscreenEnabled', function () { return false; }); }
    meth(D, 'exitFullscreen', function () { return Promise.reject(new TypeError('Document not active')); });
    if (!('prerendering' in doc)) put(D, 'prerendering', function () { return false; });
    meth(D, 'hasStorageAccess', function () { return Promise.resolve(true); });
    meth(D, 'requestStorageAccess', function () { return Promise.resolve(); });
    if (doc.dir === undefined) put(D, 'dir', function () { return this.documentElement ? this.documentElement.dir || '' : ''; }, function (v) { if (this.documentElement) this.documentElement.dir = v; });
    /* the caret and selection of text controls */
    var SELT = /^(text|search|url|tel|password)$/;
    function has(el) { return el.nodeName.toUpperCase() !== 'INPUT' || SELT.test(el.type); }
    function sel(el) {
      var a = win.__nscaret ? win.__nscaret(el) : null, n = String(el.value).length;
      if (a && a[2]) return [Math.min(a[0], n), Math.min(a[1], n)];
      return el.__nsSel ? [Math.min(el.__nsSel[0], n), Math.min(el.__nsSel[1], n)] : [n, n];
    }
    function setSel(el, s, e) {
      var n = String(el.value).length;
      s = Math.min(n, Math.max(0, s | 0)); e = Math.min(n, Math.max(0, e | 0));
      if (e < s) s = e;
      hid(el, '__nsSel', [s, e]);
      if (win.__nscaret) win.__nscaret(el, s, e);
    }
    [IP, TP].forEach(function (P) {
      put(P, 'selectionStart', function () { return has(this) ? sel(this)[0] : null; }, function (v) { if (has(this)) setSel(this, v, Math.max(v, sel(this)[1])); });
      put(P, 'selectionEnd', function () { return has(this) ? sel(this)[1] : null; }, function (v) { if (has(this)) setSel(this, sel(this)[0], v); });
      put(P, 'selectionDirection', function () { return has(this) ? 'none' : null; }, function () {});
      force(P, 'setSelectionRange', function (s, e) { if (!has(this)) throw new win.DOMException('The input element\'s type does not support selection.', 'InvalidStateError'); setSel(this, s, e); });
      force(P, 'setRangeText', function (t, s, e, mode) {
        if (!has(this)) throw new win.DOMException('The input element\'s type does not support selection.', 'InvalidStateError');
        var c = sel(this), v = String(this.value); t = String(t);
        if (s === undefined) { s = c[0]; e = c[1]; }
        this.value = v.substring(0, s) + t + v.substring(e);
        var end = s + t.length, d = t.length - (e - s);
        if (mode === 'select') setSel(this, s, end); else if (mode === 'start') setSel(this, s, s); else if (mode === 'end') setSel(this, end, end);
        else setSel(this, c[0] > e ? c[0] + d : c[0] > s ? s : c[0], c[1] > e ? c[1] + d : c[1] > s ? end : c[1]);
      });
      var osel = P.select;
      force(P, 'select', function () { if (typeof osel === 'function') try { osel.call(this); } catch (e) { /* ignore */ } if (has(this)) setSel(this, 0, String(this.value).length); });
    });
    put(TP, 'textLength', function () { return String(this.value).length; });
    /* numbers and dates */
    var DATET = { date: 864e5, month: 0, week: 6048e5, time: 1e3, 'datetime-local': 1e3 };
    function toNum(el) {
      var v = String(el.value), t = el.type;
      if (v === '') return NaN;
      if (t === 'number' || t === 'range') return parseFloat(v);
      if (t === 'date') return Date.parse(v + 'T00:00:00Z');
      if (t === 'datetime-local') return Date.parse(v + 'Z');
      if (t === 'time') return Date.parse('1970-01-01T' + v + 'Z');
      if (t === 'month') return (+v.substring(0, 4) - 1970) * 12 + (+v.substring(5) - 1);
      return NaN;
    }
    function fromNum(el, n) {
      var t = el.type, i;
      if (t === 'number' || t === 'range') return String(n);
      if (t === 'month') return String(1970 + Math.floor(n / 12)) + '-' + ('0' + (((n % 12) + 12) % 12 + 1)).slice(-2);
      i = new Date(n).toISOString();
      return t === 'date' ? i.substring(0, 10) : t === 'time' ? i.substring(11, 16) : t === 'datetime-local' ? i.substring(0, 16) : '';
    }
    put(IP, 'valueAsNumber', function () { return toNum(this); }, function (n) { this.value = isFinite(n) ? fromNum(this, +n) : ''; });
    put(IP, 'valueAsDate', function () { var t = this.type, n = toNum(this); return !(t in DATET) || t === 'datetime-local' || isNaN(n) ? null : t === 'month' ? new Date(Date.UTC(1970, n, 1)) : new Date(n); },
      function (d) { this.value = d ? fromNum(this, this.type === 'month' ? (d.getUTCFullYear() - 1970) * 12 + d.getUTCMonth() : +d) : ''; });
    function step(el, n) {
      var t = el.type, unit = t === 'number' || t === 'range' ? 1 : t === 'date' ? 864e5 : t === 'month' ? 1 : t === 'time' || t === 'datetime-local' ? 1e3 : 0;
      if (!unit) throw new win.DOMException('This form element does not have an allowed value step.', 'InvalidStateError');
      var s = parseFloat(el.step); if (!(s > 0)) s = unit === 1e3 ? 60 : 1;
      var dec = (String(s).split('.')[1] || '').length, v = toNum(el), lo = parseFloat(el.min), hi = parseFloat(el.max);
      v = (isNaN(v) ? 0 : v) + n * s * unit;
      if (unit === 1) { if (!isNaN(lo) && v < lo) v = lo; if (!isNaN(hi) && v > hi) v = hi; v = +v.toFixed(Math.max(dec, 0)); }
      el.value = fromNum(el, v);
    }
    force(IP, 'stepUp', function (n) { step(this, n === undefined ? 1 : n | 0); });
    force(IP, 'stepDown', function (n) { step(this, -(n === undefined ? 1 : n | 0)); });
    if (doc.createElement('input').indeterminate === undefined) put(IP, 'indeterminate', function () { return !!this.__nsInd; }, function (v) { hid(this, '__nsInd', !!v); });
    put(win.HTMLOptionElement.prototype, 'index', function () { var s = this.closest('select'); return s ? Math.max(0, Array.prototype.indexOf.call(s.querySelectorAll('option'), this)) : 0; });
    ['Input', 'TextArea', 'Select', 'Button', 'Output', 'Progress', 'Meter'].forEach(function (c) {
      var C = win['HTML' + c + 'Element'];
      put(C && C.prototype, 'labels', function () {
        if (this.type === 'hidden') return null;
        var id = this.id, l = [], me = this;
        Array.prototype.forEach.call(this.getRootNode().querySelectorAll('label'), function (x) { var f = x.getAttribute('for'); if (f !== null ? f !== '' && f === id : x.control === me) l.push(x); });
        l.item = function (i) { return l[i] || null; };
        return l;
      });
    });
    /* form-associated custom elements */
    if (!('attachInternals' in HEp)) {
      var ElementInternals = function ElementInternals() { throw new TypeError('Illegal constructor'); }, XP = ElementInternals.prototype;
      force(win, 'ElementInternals', ElementInternals);
      put(XP, 'shadowRoot', function () { return this.__el.shadowRoot; });
      put(XP, 'form', function () { return this.__el.closest('form'); });
      put(XP, 'willValidate', function () { return true; });
      put(XP, 'validationMessage', function () { return this.__msg; });
      put(XP, 'validity', function () { return this.__val; });
      put(XP, 'labels', function () { var id = this.__el.id; return id ? this.__el.getRootNode().querySelectorAll('label[for="' + win.CSS.escape(id) + '"]') : []; });
      force(XP, 'setFormValue', function (v) { hid(this.__el, '__nsFormValue', v); });
      force(XP, 'setValidity', function (f, m) { var v = { valid: true }; for (var k in f || {}) { v[k] = !!f[k]; if (f[k]) v.valid = false; } this.__val = v; this.__msg = v.valid ? '' : String(m || ''); });
      force(XP, 'checkValidity', function () { if (this.__val.valid) return true; this.__el.dispatchEvent(new win.Event('invalid', { cancelable: true })); return false; });
      force(XP, 'reportValidity', XP.checkValidity);
      meth(HEp, 'attachInternals', function () {
        if (this.__nsInt || this.localName.indexOf('-') < 0) throw new win.DOMException('ElementInternals is not available for this element.', 'NotSupportedError');
        var x = Object.create(XP);
        hid(x, '__el', this); hid(x, '__val', { valid: true }); hid(x, '__msg', ''); x.states = new Set();
        return hid(this, '__nsInt', x);
      });
    }
    if (typeof win.DOMPoint !== 'function') {
      var DOMPoint = function DOMPoint(x, y, z, w) { this.x = +x || 0; this.y = +y || 0; this.z = +z || 0; this.w = w === undefined ? 1 : +w; };
      DOMPoint.fromPoint = function (p) { p = p || {}; return new DOMPoint(p.x, p.y, p.z, p.w); };
      force(win, 'DOMPoint', DOMPoint); force(win, 'DOMPointReadOnly', DOMPoint);
    }
  })();
  /* Array.fromAsync (ES2026) and the @layer rule interfaces: the sheet
   * parser takes cascade layers */
  if (typeof Array.fromAsync !== 'function') force(Array, 'fromAsync', function fromAsync(items, map, self) {
    var C = typeof this === 'function' ? this : Array;
    return (async function () {
      if (map !== undefined && typeof map !== 'function') throw new TypeError('Array.fromAsync: the mapper is not a function');
      var out, i = 0, v;
      if (items != null && (items[Symbol.asyncIterator] || items[Symbol.iterator])) {
        out = new C();
        for await (v of items) { if (map) v = await map.call(self, v, i); Object.defineProperty(out, i++, { value: v, writable: true, enumerable: true, configurable: true }); }
      } else {
        var o = Object(items), n = Math.min(Math.max(Math.trunc(+o.length) || 0, 0), Number.MAX_SAFE_INTEGER);
        out = new C(n);
        for (; i < n; i++) { v = await o[i]; if (map) v = await map.call(self, v, i); Object.defineProperty(out, i, { value: v, writable: true, enumerable: true, configurable: true }); }
      }
      out.length = i;
      return out;
    })();
  });
  ['CSSLayerBlockRule', 'CSSLayerStatementRule'].forEach(function (n) {
    if (typeof win[n] === 'function') return;
    var B = (n === 'CSSLayerBlockRule' && win.CSSGroupingRule) || win.CSSRule, C = function () { throw new TypeError('Illegal constructor'); };
    if (B) C.prototype = Object.create(B.prototype, { constructor: { value: C, writable: true, configurable: true } });
    Object.defineProperty(C, 'name', { value: n, configurable: true });
    force(win, n, C);
  });
  /* CSS transition events.  Changes are drawn at once here, without the
   * steps between; what scripts wait for is the event at the end.  As CSS
   * Transitions has it: the style an element was last laid out with is
   * compared with its new one, and each changed property the element's
   * "transition" names gets its events, transitionend after the delay and
   * the duration.  Nothing of this runs before a page listens for one. */
  if (doc && EP && typeof win.__nsoldcss === 'function' && typeof win.__nstransrules === 'function') (function () {
    var listened = {}, on = false, spots = [], broad = false, spent = 0, spentBroad = 0;
    var sig, rules = [], joined = '', running = new WeakMap(), handled = new WeakMap(), seen = [], queued = false;
    var NOT = /^(auto|none|normal|inherit|initial)$/, NONEOK = /^(transform|translate|scale|rotate|box-shadow|filter|text-shadow)$/;
    var DISCRETE = /^(display|position|float|clear|overflow|content|cursor|direction|list-style|text-align|text-decoration|text-transform|white-space|table-layout|unicode-bidi|quotes|page-break|counter|empty-cells|caption-side|border-collapse|border-(top|right|bottom|left)-style|outline-style|background-(image|repeat|attachment)|font-(style|variant|family)|z-index$|flex-(direction|wrap)|align|justify|box-sizing|writing-mode|pointer-events)/;
    function split(s, ch) {
      var out = [], d = 0, a = 0;
      for (var i = 0; i < s.length; i++) {
        var c = s[i];
        if (c === '(') d++; else if (c === ')') d--; else if (c === ch && d <= 0) { out.push(s.slice(a, i)); a = i + 1; }
      }
      out.push(s.slice(a));
      return out.map(function (x) { return x.trim(); }).filter(Boolean);
    }
    function spec(s) {
      var a = 0, b = 0, c = 0;
      s.replace(/\\./g, 'x').replace(/#[\w-]+/g, function () { a++; return ' '; }).replace(/\.[\w-]+|\[[^\]]*\]|:(?!:)[\w-]+/g, function () { b++; return ' '; }).replace(/[a-z][\w-]*/gi, function () { c++; return ' '; });
      return a * 1e4 + b * 100 + c;
    }
    function load() {
      var r = read(win.__nstransrules(doc, sig));
      if (r) { sig = r.sig; rules = r.rules; joined = r.joined; }
    }
    function read(t) {
      if (typeof t !== 'string') return null;
      var nl = t.indexOf('\n'), sels = [], rules = [], names = Object.create(null);
      t.slice(nl + 1).split('\x1e').forEach(function (r) {
        var p = r.split('\x1f');
        if (p.length !== 4 || rules.length > 3000) return;
        if (p[1] === '@keyframes') { names[p[2].trim().replace(/^["']|["']$/g, '')] = true; return; }
        if (p[0]) { var ok = true; p[0].split('\x1d').forEach(function (m) { if (m && ok) try { ok = win.matchMedia(m).matches; } catch (e) { ok = false; } }); if (!ok) return; }
        var imp = /!\s*important\s*$/i.test(p[3]), v = imp ? p[3].replace(/!\s*important\s*$/i, '') : p[3];
        split(p[1], ',').forEach(function (s) {
          if (/::|:(before|after)\b|&/.test(s)) return;
          rules.push({ s: s, k: p[2].toLowerCase(), v: v.trim(), w: spec(s) + (imp ? 1e8 : 0) });
          sels.push(s);
        });
      });
      rules.sort(function (a, b) { return a.w - b.w; });   /* (stable: then in order) */
      /* (one a browser of another make has would spoil the whole list) */
      var good = Object.create(null);
      sels = sels.filter(function (s) {
        if (s in good) return false;
        try { doc.documentElement.matches(s); good[s] = true; } catch (e) { good[s] = false; }
        return good[s];
      });
      return { sig: +t.slice(0, nl), rules: rules.filter(function (r) { return good[r.s]; }), joined: sels.join(','), names: names };
    }
    function ms(s) { var m = /^([+-]?[\d.]+(?:e-?\d+)?)(m?s)$/i.exec(s); return m ? parseFloat(m[1]) * (m[2].toLowerCase() === 's' ? 1000 : 1) : null; }
    function vars(el, v) {
      for (var i = 0; i < 6 && v.indexOf('var(') >= 0; i++) v = v.replace(/var\(\s*(--[\w-]+)\s*(?:,((?:[^()]|\([^()]*\))*))?\)/g, function (m, n, d) {
        var x = win.getComputedStyle(el).getPropertyValue(n).trim();
        return x || (d === undefined ? '' : d.trim());
      });
      return v.replace(/calc\(\s*([\d.]+m?s)\s*\*\s*([\d.]+)\s*\)/g, function (m, a, b) { return ms(a) * b + 'ms'; });
    }
    /* what el's transition is: [{ p: property, d: ms, l: delay }] */
    function timing(el) {
      var P = ['all'], D = [0], L = [0];
      function set(k, v) {
        v = vars(el, v);
        if (k === 'transition') {
          P = []; D = []; L = [];
          split(v, ',').forEach(function (one) {
            var t = [], p = 'all';
            split(one, ' ').forEach(function (w) {
              var x = ms(w);
              if (x !== null) t.push(x);
              else if (!/^(ease|linear|ease-in|ease-out|ease-in-out|step-start|step-end|normal|allow-discrete)$|\(/.test(w)) p = w.toLowerCase();
            });
            P.push(p); D.push(t[0] || 0); L.push(t[1] || 0);
          });
          if (!P.length) { P = ['all']; D = [0]; L = [0]; }
        } else {
          var a = split(v, ',');
          if (!a.length) return;
          if (k === 'transition-property') P = a.map(function (x) { return x.toLowerCase(); });
          else if (k === 'transition-duration') D = a.map(function (x) { return ms(x) || 0; });
          else if (k === 'transition-delay') L = a.map(function (x) { return ms(x) || 0; });
        }
      }
      var last = null, hit = false;
      rules.forEach(function (r) {
        if (r.s !== last) { last = r.s; try { hit = el.matches(r.s); } catch (e) { hit = false; } }
        if (hit) set(r.k, r.v);
      });
      var st = el.getAttribute('style');
      if (st && st.indexOf('transition') >= 0) split(st, ';').forEach(function (d) {
        var i = d.indexOf(':'), k = d.slice(0, i).trim().toLowerCase().replace(/^-webkit-/, '');
        if (/^transition(-property|-duration|-delay)?$/.test(k)) set(k, d.slice(i + 1).replace(/!\s*important/i, '').trim());
      });
      return P.map(function (p, i) { return { p: p.replace(/^-webkit-/, ''), d: Math.max(D[i % D.length], 0), l: L[i % L.length] }; })
        .filter(function (x) { return x.p !== 'none' && x.d + x.l > 0; });
    }
    function parse(t, o) {
      var re = /(?:^|\s)([a-z_-]+): /g, m, k = null, at = 0;
      while ((m = re.exec(t))) { if (k) o[k] = t.slice(at, m.index).trim(); k = m[1]; at = re.lastIndex; }
      if (k) o[k] = t.slice(at).trim();
      return o;
    }
    function changed(el) {
      var sn = snap.get(el), a = sn ? sn[0] : win.__nsoldcss(el, false);
      if (!a) return null;     /* not shown before: nothing to start from */
      var n = win.__nscomputed(el, null), am = sn ? sn[1] : win.__nsoldcss(el, true), nm = win.__nscomputed(el, null, undefined, undefined, true);
      if (a === n && am === nm) return null;
      var key = n + nm;
      if (handled.get(el) === key) return null;
      handled.set(el, key);
      var x = parse(am, parse(a, {})), y = parse(nm, parse(n, {})), out = [];
      if (y.display === 'none' || x.display === 'none') return null;
      for (var k in y) {
        if (x[k] === undefined || x[k] === y[k] || DISCRETE.test(k)) continue;
        if (!NONEOK.test(k) && (NOT.test(x[k]) || NOT.test(y[k]))) continue;
        out.push(k);
      }
      return out.length ? out : null;
    }
    function send(el, type, prop, s) {
      if (!el.isConnected) return;
      try { el.dispatchEvent(new win.TransitionEvent(type, { bubbles: true, cancelable: false, propertyName: prop, elapsedTime: s })); } catch (e) { if (win.console) console.log(type + ': ' + e); }
    }
    /* Scripts read a size to have the style so far taken for the start
     * (show it; el.offsetWidth; change the class).  Listening already: the
     * styles of what may change are noted then.  Before the first listener
     * only the element is: see check(). */
    var snap = new WeakMap(), snaps = 0, reads = [], busy = false, mo;
    READ = function (el) {
      if (busy) return;
      if (reads.length < 6 && reads.indexOf(el) < 0) { reads.push(el); if (reads.length === 1) Promise.resolve().then(function () { reads = []; }); }
      if (!on) return;
      busy = true;
      try {
        /* what changed up to here starts now: the layout this read makes
         * takes the styles it is compared with away */
        var rec = mo.takeRecords();
        for (var m = 0; m < rec.length; m++) if (seen.indexOf(rec[m].target) < 0) seen.push(rec[m].target);
        if (seen.length) run();
        if ((snaps && !rec.length) || !spots.length || spent > 3000) return;
        var t0 = performance.now(), done = 0;
        for (var i = 0; i < spots.length && done < 40; i++) {
          var s = spots[i].deref();
          if (!s || !s.isConnected || !(s === el || s.contains(el) || el.contains(s))) continue;
          if (!snaps++) queue();
          load();
          var c = [s], q = joined ? s.querySelectorAll(joined) : [];
          for (var j = 0; j < q.length && j < 40; j++) c.push(q[j]);
          for (j = 0; j < c.length; j++, done++) snap.set(c[j], [win.__nscomputed(c[j], null), win.__nscomputed(c[j], null, undefined, undefined, true)]);
        }
        spent += performance.now() - t0;
      } catch (e) { oops(e); } finally { busy = false; }
    };
    function check(el, fresh) {
      var ch = changed(el), tm;
      if (!ch && fresh && !snap.get(el) && !win.__nsoldcss(el, false)) {
        /* shown, read and changed before anything listened: what it was
         * is not known, that it changes is sure enough */
        tm = timing(el);
        ch = tm.length ? [tm[0].p === 'all' ? 'opacity' : tm[0].p] : null;
      }
      if (!ch) return;
      tm = tm || timing(el);
      if (!tm.length) return;
      var run = running.get(el);
      if (!run) running.set(el, run = {});
      ch.forEach(function (p) {
        var t = null;
        tm.forEach(function (x) { if (x.p === 'all' || x.p === p || p.indexOf(x.p + '-') === 0 || (x.p === 'border-color' && /^border-.*-color$/.test(p)) || (x.p === 'border-width' && /^border-.*-width$/.test(p)) || (x.p === 'inset' && /^(top|right|bottom|left)$/.test(p))) t = x; });
        if (!t) return;
        if (run[p]) clearTimeout(run[p]);
        if (listened.transitionrun) send(el, 'transitionrun', p, 0);
        if (listened.transitionstart) setTimeout(send, Math.max(t.l, 0), el, 'transitionstart', p, 0);
        run[p] = setTimeout(function () { delete run[p]; send(el, 'transitionend', p, t.d / 1000); }, Math.max(t.d + t.l, 0));
      });
    }
    function heard(n) {
      for (var i = 0; i < spots.length; i++) { var s = spots[i].deref(); if (!s) { spots.splice(i--, 1); continue; } if (s === n || s.contains(n) || n.contains(s)) return true; }
      return false;
    }
    function flush() {
      queued = false; busy = true;
      try { run(); } catch (e) { oops(e); } finally { busy = false; }
    }
    function run() {
      var list = seen, t0 = performance.now(), done = new Set(), rd = fresh;
      seen = []; fresh = [];
      for (var i = 0; i < list.length && i < 60; i++) {
        var n = list[i], near = heard(n);
        if (n.nodeType !== 1 || !n.isConnected || !(near || broad)) continue;
        var t1 = performance.now();
        /* whole-page listeners (frameworks add them unasked) get a little
         * time per page, listeners of an element a generous one */
        if (near ? spent > 3000 : spentBroad > 250) continue;
        load();
        if (rules.length || /transition/.test(n.getAttribute('style') || '')) {
          var c = [n], q = joined ? n.querySelectorAll(joined) : [];
          for (var j = 0; j < q.length && j < 40; j++) c.push(q[j]);
          for (j = 0; j < c.length; j++) if (!done.has(c[j])) { done.add(c[j]); check(c[j], rd.indexOf(c[j]) >= 0); if (performance.now() - t1 > 200) break; }
        }
        var dt = performance.now() - t1;
        if (near) spent += dt; else spentBroad += dt;
        if (performance.now() - t0 > 300) break;
      }
      if (snaps) { snaps = 0; snap = new WeakMap(); }
    }
    var fresh = [];
    /* never an error of the page's */
    function oops(e) { joined = ''; if (win.console) console.log('transitions: ' + e + (e && e.stack ? ' ' + e.stack : '')); }
    function queue() { if (!queued) { queued = true; Promise.resolve().then(flush); } }
    function look(n) { if (seen.indexOf(n) < 0) seen.push(n); queue(); }
    /* CSS animation events.  An animation's result shows at once too; its
     * start and end are told when they would be.  It starts when an element
     * that is shown gets a name in "animation" that it did not have. */
    var A = { rules: [], joined: '', names: {} }, aOn = false, aHeard = {}, aSpots = [], aBroad = false, aSpent = 0;
    var aNow = new WeakMap(), aSeen = [], aQueued = false;
    function animations(el) {
      var o = { name: [], duration: [0], delay: [0], 'iteration-count': [1], 'play-state': [''] };
      function num(x) { return x === 'infinite' ? Infinity : isNaN(parseFloat(x)) ? 1 : Math.max(parseFloat(x), 0); }
      function name(x) { return x.replace(/^["']|["']$/g, ''); }
      function set(k, v) {
        v = vars(el, v);
        if (/^(inherit|initial|unset|revert|revert-layer)$/i.test(v)) v = 'none';
        if (k !== 'animation') {
          k = k.slice(10);
          if (o[k]) o[k] = split(v, ',').map(k === 'name' ? name : k === 'iteration-count' ? num : k === 'play-state' ? String : function (x) { return ms(x) || 0; });
          return;
        }
        o = { name: [], duration: [], delay: [], 'iteration-count': [], 'play-state': [] };
        split(v, ',').forEach(function (one) {
          var t = [], n = 'none', c = 1, st = '';
          split(one, ' ').forEach(function (w) {
            var x = ms(w);
            if (x !== null) t.push(x);
            else if (w === 'infinite' || /^[\d.]+$/.test(w)) c = num(w);
            else if (w === 'paused' || w === 'running') st = w;
            else if (!/^(ease|linear|ease-in|ease-out|ease-in-out|step-start|step-end|normal|reverse|alternate|alternate-reverse|none|forwards|backwards|both)$|\(/.test(w)) n = name(w);
          });
          o.name.push(n); o.duration.push(t[0] || 0); o.delay.push(t[1] || 0); o['iteration-count'].push(c); o['play-state'].push(st);
        });
      }
      var last = null, hit = false;
      A.rules.forEach(function (r) {
        if (r.s !== last) { last = r.s; try { hit = el.matches(r.s); } catch (e) { hit = false; } }
        if (hit) set(r.k, r.v);
      });
      var st = el.getAttribute('style');
      if (st && st.indexOf('animation') >= 0) split(st, ';').forEach(function (d) {
        var i = d.indexOf(':'), k = d.slice(0, i).trim().toLowerCase().replace(/^-webkit-/, '');
        if (/^animation(-|$)/.test(k)) set(k, d.slice(i + 1).replace(/!\s*important/i, '').trim());
      });
      function at(k, i) { return o[k].length ? o[k][i % o[k].length] : 0; }
      return o.name.map(function (n, i) { return { n: n, d: Math.max(at('duration', i), 0), l: at('delay', i), c: at('iteration-count', i), p: at('play-state', i) }; })
        .filter(function (a) { return A.names[a.n]; });
    }
    function asend(el, type, a, s) {
      if (!aHeard[type] || !el.isConnected) return;
      try { el.dispatchEvent(new win.AnimationEvent(type, { bubbles: true, cancelable: false, animationName: a.n, elapsedTime: s })); } catch (e) { if (win.console) console.log(type + ': ' + e); }
    }
    function near(n) {
      for (var i = 0; i < aSpots.length; i++) { var s = aSpots[i].deref(); if (!s) { aSpots.splice(i--, 1); continue; } if (s === n || s.contains(n) || n.contains(s)) return true; }
      return false;
    }
    function animate(el, ours) {
      var now = aNow.get(el), list = animations(el), next = {}, k;
      if (!now && !list.length) return;
      if (list.length && !el.getClientRects().length) list = [];
      list.forEach(function (a) {
        if (now && now[a.n]) { next[a.n] = now[a.n]; return; }
        var t = next[a.n] = [];
        if (a.p === 'paused') return;
        t.push(setTimeout(asend, Math.max(a.l, 0), el, 'animationstart', a, Math.max(-a.l, 0) / 1000));
        if (isFinite(a.c)) t.push(setTimeout(asend, Math.max(a.l + a.d * a.c, 0) + 1, el, 'animationend', a, a.d * a.c / 1000));
        /* (rounds only for who listens there: a page-wide listener of a
         * framework must not keep the tablet busy) */
        if (ours && aHeard.animationiteration && a.d >= 50 && a.c > 1) (function round(i) {
          if (i < a.c) t[2] = setTimeout(function () { asend(el, 'animationiteration', a, a.d * i / 1000); if (el.isConnected) round(i + 1); }, a.d + (i === 1 ? a.l : 0));
        })(1);
      });
      for (k in now) if (!next[k]) now[k].forEach(clearTimeout);
      aNow.set(el, next);
    }
    function alook(n) { if (aSeen.length < 200 && aSeen.indexOf(n) < 0) aSeen.push(n); if (!aQueued) { aQueued = true; setTimeout(arun, 0); } }
    function arun() {
      var list = aSeen, done = new Set(), t0 = performance.now();
      aSeen = []; aQueued = false;
      try {
        var r = read(win.__nstransrules(doc, A.sig, true));
        if (r) A = r;
        for (var i = 0; i < list.length; i++) {
          var n = list[i], ours = near(n);
          if (n.nodeType !== 1 || !n.isConnected || !(ours || aBroad) || aSpent > (ours ? 3000 : 400)) continue;
          var c = [n], q = A.joined ? n.querySelectorAll(A.joined) : [], t1 = performance.now();
          for (var j = 0; j < q.length && j < 100; j++) c.push(q[j]);
          for (j = 0; j < c.length && performance.now() - t0 < 300; j++) if (!done.has(c[j])) { done.add(c[j]); animate(c[j], near(c[j])); }
          aSpent += performance.now() - t1;
        }
      } catch (e) { A.joined = ''; if (win.console) console.log('animations: ' + e); }
    }
    Object.defineProperty(win, '__nsanimations', { value: function (t, type) {
      aHeard[type] = true;
      if (!t || t.nodeType !== 1 || t === doc.documentElement || t === doc.body ||
          Object.getOwnPropertyNames(t).some(function (k) { return /^(__reactContainer|_reactListening|__reactRootContainer)/.test(k); })) aBroad = true;
      else if (!aSpots.some(function (r) { return r.deref() === t; })) { if (aSpots.length >= 200) aSpots.shift(); aSpots.push(new WeakRef(t)); }
      if (t && t.nodeType === 1) alook(t); else if (doc.documentElement) alook(doc.documentElement);
      if (aOn) return;
      aOn = true;
      if (doc.readyState === 'loading') doc.addEventListener('DOMContentLoaded', function () { alook(doc.documentElement); });
      new win.MutationObserver(function (recs) {
        for (var i = 0; i < recs.length; i++) {
          if (recs[i].type === 'attributes') alook(recs[i].target);
          else for (var j = 0; j < recs[i].addedNodes.length; j++) if (recs[i].addedNodes[j].nodeType === 1) alook(recs[i].addedNodes[j]);
        }
      }).observe(doc, { attributes: true, childList: true, subtree: true, attributeFilter: ['class', 'style', 'hidden', 'open', 'aria-hidden', 'aria-expanded', 'data-state'] });
    } });
    Object.defineProperty(win, '__nstransitions', { value: function (t, type) {
      listened[type] = true;
      if (!t || !t.nodeType || t.nodeType !== 1 || t === doc.documentElement || t === doc.body ||
          Object.getOwnPropertyNames(t).some(function (k) { return /^(__reactContainer|_reactListening|__reactRootContainer)/.test(k); })) broad = true;
      else {
        if (!spots.some(function (r) { return r.deref() === t; })) { if (spots.length >= 200) spots.shift(); spots.push(new WeakRef(t)); }
        look(t);     /* the change may have come just before the listener */
        if (reads.indexOf(t) >= 0) fresh.push(t);
      }
      if (on) return;
      on = true;
      mo = new win.MutationObserver(function (recs) {
        for (var i = 0; i < recs.length; i++) look(recs[i].target);
      });
      mo.observe(doc, { attributes: true, subtree: true, attributeFilter: ['class', 'style', 'hidden', 'open', 'aria-hidden', 'aria-expanded', 'data-state'] });
    } });
  })();
  /* form.username, form[0]: a form's controls by name or id.  Asked for
   * only when the form has nothing of that name itself: an object between
   * the form class and HTMLElement answers */
  (function () {
    var FP = win.HTMLFormElement && win.HTMLFormElement.prototype, up = FP && Object.getPrototypeOf(FP);
    if (!up || up === Object.prototype) return;
    function find(f, k) {
      if (typeof k !== 'string' || !k || !f || f.nodeType !== 1 || (k[0] === '_' && k[1] === '_') || /^(then|toJSON|react)/.test(k)) return undefined;
      var el = f.elements;
      if (!el) return undefined;
      if (/^\d+$/.test(k)) return el[k];
      var hit = [];
      for (var i = 0; i < el.length; i++) { var e = el[i]; if (e.getAttribute('name') === k || e.getAttribute('id') === k) hit.push(e); }
      if (!hit.length) return undefined;
      return hit.length === 1 ? hit[0] : el.namedItem(k) && el.namedItem(k).length !== undefined && el.namedItem(k).nodeType === undefined ? el.namedItem(k) : radios(hit);
    }
    function radios(l) {     /* RadioNodeList */
      l.item = function (i) { return this[i] || null; };
      Object.defineProperty(l, 'value', { configurable: true,
        get: function () { for (var i = 0; i < this.length; i++) if (this[i].type === 'radio' && this[i].checked) return this[i].value; return ''; },
        set: function (v) { for (var i = 0; i < this.length; i++) if (this[i].type === 'radio' && this[i].value === String(v)) { this[i].checked = true; return; } } });
      return l;
    }
    try {
      Object.setPrototypeOf(FP, new Proxy(Object.create(up), {
        get: function (t, k, f) { return k in up ? Reflect.get(t, k, f) : find(f, k); }
      }));
    } catch (e) { /* ignore */ }
    /* document.login: forms, frames and images by name, the same way.  The
     * names are listed once per task: scripts ask documents for a lot of
     * things that are not there */
    var DP = win.Document && win.Document.prototype, dup = DP && Object.getPrototypeOf(DP), names = null;
    if (!dup || dup === Object.prototype || !(doc instanceof win.Document)) return;
    function list() {
      names = Object.create(null);
      Promise.resolve().then(function () { names = null; });
      ['form', 'iframe', 'img', 'embed', 'object'].forEach(function (t) {
        var l = doc.getElementsByTagName(t);
        for (var i = 0; i < l.length && i < 500; i++) {
          var n = l[i].getAttribute('name');
          if (n && !(n in names)) names[n] = l[i];
        }
      });
    }
    try {
      Object.setPrototypeOf(DP, new Proxy(Object.create(dup), {
        get: function (t, k, d) {
          if (k in dup) return Reflect.get(t, k, d);
          if (typeof k !== 'string' || d !== doc || k[0] === '_' || k[0] === '$') return undefined;
          if (!names) list();
          var e = names[k];
          return e && e.nodeName === 'IFRAME' ? e.contentWindow : e;
        }
      }));
    } catch (e) { /* ignore */ }
  })();
  /* Interface objects as WebIDL has them: constants are on the class too
   * (Node.ELEMENT_NODE; the generated bindings put them on the prototype
   * only), and a class inherits its parent class (Element.ELEMENT_NODE) */
  if (win.CSSRule) [['KEYFRAMES', 7], ['KEYFRAME', 8], ['COUNTER_STYLE', 11], ['SUPPORTS', 12], ['FONT_FEATURE_VALUES', 14]].forEach(function (r) {
    if (!(r[0] + '_RULE' in win.CSSRule)) Object.defineProperty(win.CSSRule, r[0] + '_RULE', { value: r[1], enumerable: true });
  });
  ['Node', 'Event', 'KeyboardEvent', 'WheelEvent', 'MutationEvent', 'NodeFilter', 'CSSRule', 'HTMLTrackElement', 'MediaError', 'XMLHttpRequest'].forEach(function (n) {
    var C = win[n], P = C && C.prototype;
    if (!P) return;
    [[P, C], [C, P]].forEach(function (d) {
      Object.getOwnPropertyNames(d[0]).forEach(function (k) {
        if (!/^[A-Z][A-Z_]+$/.test(k) || Object.prototype.hasOwnProperty.call(d[1], k)) return;
        var v;
        try { v = d[0][k]; } catch (e) { return; }
        if (k === 'SHOW_ALL') v = 0xFFFFFFFF;
        if (typeof v === 'number') Object.defineProperty(d[1], k, { value: v, enumerable: true });
      });
    });
  });
  ['Node', 'Event', 'CharacterData', 'Element', 'Document', 'DocumentFragment', 'UIEvent', 'HTMLElement', 'Text', 'Comment', 'ShadowRoot', 'MouseEvent', 'KeyboardEvent'].forEach(function (n) {
    var C = win[n], P = C && C.prototype, up = P && Object.getPrototypeOf(P);
    if (!P || Object.isFrozen(P)) return;
    try {
      if (!Object.prototype.hasOwnProperty.call(P, 'constructor')) Object.defineProperty(P, 'constructor', { value: C, writable: true, configurable: true });
      if (up && up !== Object.prototype && typeof up.constructor === 'function' && Object.getPrototypeOf(C) === Function.prototype) Object.setPrototypeOf(C, up.constructor);
    } catch (e) { /* ignore */ }
  });
  if (win.Element) { ownSet = win.Element.prototype.setAttribute; ownRem = win.Element.prototype.removeAttribute; }
  /* developer hook: /media/internal/.netsurf/debug-early.js, before page scripts */
  try {
    var dbgE = typeof win.__nsdebug_script === 'function' ? win.__nsdebug_script(true) : null;
    if (dbgE) (0, eval)(dbgE);
  } catch (ex) { if (win.console) console.log('debug-early.js: ' + ex); }
})(this);
