// a yield (or await compiled to one) in the head of a for-of / for-in loop:
// QuickJS-ng 0.10.1 refused the whole script (nip_catch: no catch op)
var log = [];
function it(n, a) { return { [Symbol.iterator]() { var i = 0; return { next() { return i < a.length ? { value: a[i++], done: false } : { done: true } }, return() { log.push('close ' + n); return {} } } } } }
function eq(a, b, w) { a = JSON.stringify(a); b = JSON.stringify(b); if (a !== b) throw Error(w + ': ' + a + ' not ' + b) }
function* g1() { for (var x of yield 1) log.push(x); return 'end' }
var g = g1(); eq(g.next(), { value: 1, done: false }, 'a'); eq(g.next([5, 6]), { value: 'end', done: true }, 'b'); eq(log, [5, 6], 'c');
log = []; g = g1(); g.next(); eq(g.return(9), { value: 9, done: true }, 'return in the head'); eq(log, [], 'nothing closed');
function* g2() { for (var o of it('outer', [1, 2])) for (var i of yield o) { log.push(o + ':' + i); if (i == 8) break; yield 'in' } }
log = []; g = g2(); g.next(); eq(g.return(3).value, 3, 'd'); eq(log, ['close outer'], 'outer closed');
log = []; g = g2(); g.next(); g.next(it('inner', [7, 8])); eq(g.return(4).value, 4, 'e'); eq(log, ['1:7', 'close inner', 'close outer'], 'both closed');
log = []; g = g2(); g.next(); g.next(it('inner', [8, 9])); eq(g.next([]).done, true, 'f'); eq(log, ['1:8', 'close inner'], 'break closes');
function* g3() { try { for (var k in yield 'o') { log.push(k); yield k } } finally { log.push('fin') } }
log = []; g = g3(); g.next(); eq(g.return(1).value, 1, 'g'); eq(log, ['fin'], 'for-in head'); log = []; g = g3(); g.next(); g.next({ p: 1, q: 2 }); eq(g.next().value, 'q', 'h'); g.return(); eq(log, ['p', 'q', 'fin'], 'for-in body');
async function* g4() { for await (var x of yield 1) log.push(x) }
(function* () { if (a) { l: for (const { b } of c != (d = (yield 0).r) ? d : []) { try { continue l } finally { yield } } } });
function* g5(s) { for (var x of (s = yield 2, s || [])) return x } g = g5(); g.next(); eq(g.next([3]).value, 3, 'return in the body');
log = []; var ag = g4(); ag.next().then(r => { eq(r.value, 1, 'i'); return ag.next([1, 2]) }).then(r => { eq(log, [1, 2], 'j') });
