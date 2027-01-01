#include <nsutils/time.h>
#include <utime.h>
#include <sys/stat.h>
#include <dirent.h>
#include <time.h>
/*
 * Copyright 2026 NetSurf webOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 */

/**
 * \file
 * Duktape API subset implemented on QuickJS-NG (see duk_qjs.h).
 *
 * Model:
 *  - one QuickJS runtime and context per Duktape heap; Duktape "threads"
 *    are value stacks sharing it, each with its own global object (the
 *    browser Window) swapped into the context when the thread runs.
 *  - Duktape C functions are wrapped with JS_NewCFunctionData; a call
 *    opens a frame on the calling thread's value stack.
 *  - Duktape's longjmp error model is kept: duk_error() and failed
 *    duk_require_*() longjmp to the innermost protected call.
 *  - "\xFF..." hidden property names become private QuickJS symbols.
 *  - raw pointers are carried as numbers (32-bit target).
 *  - Duktape finalizers (set on prototypes, reading the instance's
 *    private pointer) are remembered in the instance and run after
 *    garbage collection, outside the collector.
 */

#include <stdio.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <math.h>
#include <stdbool.h>

#include <quickjs/quickjs.h>
#include "javascript/duktape/ns_wasm.h"

#include "duk_qjs.h"

#define DQ_MEMORY_LIMIT (160 * 1024 * 1024)	/* two GitHub-sized pages overlap while navigating; MLB alone needs ~110 MB */
/* Of the main thread's 8 MB.  256 kB gave about 800 frames, too few for
 * React's walk of an ordinary page (netflix.com's sign-in never started);
 * browsers allow about 10000.  Layout can run below a script, so most of the
 * stack is left to it. */
#define DQ_STACK_LIMIT (2 * 1024 * 1024)

extern duk_bool_t dukky_check_timeout(void *udata);
extern void dukky_jobs_start(void *udata);

struct dq_slot {
	JSValue v;
	const char *cs;		/* cached C string of v, or NULL */
	size_t cslen;
};

struct dq_hidden {
	char *name;
	size_t len;
	uint32_t hash;
	JSValue sym;
	JSAtom atom;
};

struct dq_pending {
	duk_c_function fin;
	void *priv;
	duk_context *thr;
};

struct dq_obj {			/* opaque of objects made by duk_push_object */
	duk_c_function fin;
	void *priv;
	bool have_priv;
	duk_context *thr;	/* thread objects */
	int named;		/* collections: enum dukky_named */
};

#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
static const char *volatile dq_cur_name;
static const char *volatile dq_cur_src;
static volatile size_t dq_cur_len;
#ifdef __webos__
extern bool webos_private;	/* see webos.h */
#else
#define webos_private false
#endif
/* the source being compiled when the process dies (crash handlers) */
void duk_qjs_dump_compiling(void)
{
	int fd;
	if (dq_cur_src == NULL || webos_private)
		return;
	fd = open("/media/internal/.netsurf/crash-src.js",
		      O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		if (dq_cur_name) {
			(void)!write(fd, "// ", 3);
			(void)!write(fd, dq_cur_name, strlen(dq_cur_name));
			(void)!write(fd, "\n", 1);
		}
		(void)!write(fd, dq_cur_src, dq_cur_len);
		close(fd);
	}
}

struct dq_mod {
	struct dq_mod *next;
	char *url;
	char *src;	/* NULL once every page that defined it has compiled it */
	size_t len;
	int want;	/* definitions not yet compiled */
};

struct dq_heap {
	JSRuntime *rt;
	JSContext *q;
	JSClassID cls;
	JSClassID cls_coll;	/* the same, with indexed properties */
	JSAtom a_item, a_named[3];
	JSAtom a_handlers[2];	/* maps made when first asked for */
	uint16_t kcache[64];	/* hid + 1 by address of the key */
	duk_memory_functions mf;
	duk_context *root;
	duk_context *active;	/* whose globals are installed */
	int depth;
	int defer;	/* >0: leave promise jobs queued (parser mutation events) */
	bool dying;
	struct dq_hidden *hid;
	int nhid, caphid;
	/* open-addressed indexes (entry index + 1, 0 = empty) into hid by
	 * name and by atom: every DOM call looks hidden keys up */
	int *hid_by_name, *hid_by_atom;
	int hid_hcap;
	struct dq_pending *pend;
	int npend, cappend;
	struct dq_mod *mods;	/* module sources by URL */
	JSAtom a_cfn, a_fin, a_private, a_stack;
	/* rejected promises with no handler yet: reported as
	 * unhandledrejection once the job queue is empty */
	struct dq_rej { JSContext *c; JSValue p, r; } *rej;
	int nrej, caprej;
	struct dq_heap *live_next;	/* all live heaps, for memory reports */
};

static struct dq_heap *dq_live;
static int dq_live_threads;	/* DEBUG: memory reports */

struct duk_hthread {
	struct dq_heap *h;
	JSContext *q;		/* this thread's realm (pages each have one) */
	JSValue realm_global;	/* that realm's own global, for its built-ins */
	struct dq_slot *s;
	int top, cap, bottom;
	JSValue this_v;
	JSValue global, gvar;
	jmp_buf *catcher;
};

/* ------------------------------------------------------------------ */
/* helpers */

static inline JSContext *Q(duk_context *ctx)
{
	return ctx->q;
}

static void dq_enter(duk_context *ctx)
{
	struct dq_heap *h = ctx->h;
	if (h->active != ctx) {
		/* threads with their own realm keep their globals there;
		 * only those sharing the heap's realm swap them in */
		if (ctx->q == h->q)
			JS_NetSurfSetGlobals(h->q, ctx->global, ctx->gvar);
		h->active = ctx;
	}
}

static void dq_slot_clear(duk_context *ctx, struct dq_slot *s)
{
	if (s->cs != NULL) {
		JS_FreeCString(Q(ctx), s->cs);
		s->cs = NULL;
	}
	JS_FreeValue(Q(ctx), s->v);
	s->v = JS_UNDEFINED;
}

static void dq_grow(duk_context *ctx, int need)
{
	if (ctx->top + need > ctx->cap) {
		int nc = ctx->cap ? ctx->cap * 2 : 64;
		struct dq_slot *ns;
		while (nc < ctx->top + need)
			nc *= 2;
		ns = realloc(ctx->s, nc * sizeof(*ns));
		if (ns == NULL)
			abort();
		ctx->s = ns;
		ctx->cap = nc;
	}
}

/* push, taking ownership of v */
static void dq_push(duk_context *ctx, JSValue v)
{
	dq_grow(ctx, 1);
	ctx->s[ctx->top].v = v;
	ctx->s[ctx->top].cs = NULL;
	ctx->s[ctx->top].cslen = 0;
	ctx->top++;
}

/* absolute slot index, or -1 */
static int dq_abs(duk_context *ctx, duk_idx_t idx)
{
	int a = idx < 0 ? ctx->top + idx : ctx->bottom + idx;
	if (a < ctx->bottom || a >= ctx->top)
		return -1;
	return a;
}

static JSValue dq_get(duk_context *ctx, duk_idx_t idx)
{
	int a = dq_abs(ctx, idx);
	return a < 0 ? JS_UNDEFINED : ctx->s[a].v;
}

/* replace slot contents, taking ownership of v */
static void dq_set(duk_context *ctx, int a, JSValue v)
{
	dq_slot_clear(ctx, &ctx->s[a]);
	ctx->s[a].v = v;
}

static void dq_settop_abs(duk_context *ctx, int a)
{
	if (a < ctx->bottom)
		a = ctx->bottom;
	while (ctx->top > a) {
		ctx->top--;
		dq_slot_clear(ctx, &ctx->s[ctx->top]);
	}
	while (ctx->top < a)
		dq_push(ctx, JS_UNDEFINED);
}

/* throw the pending QuickJS exception to the innermost protected call */
static void dq_rethrow(duk_context *ctx)
{
	if (ctx->catcher != NULL)
		longjmp(*ctx->catcher, 1);
	/* no protected call: log and carry on */
	{
		JSValue e = JS_GetException(Q(ctx));
		const char *s = JS_ToCString(Q(ctx), e);
		fprintf(stderr, "duk_qjs: unprotected error: %s\n",
			s ? s : "?");
		if (s)
			JS_FreeCString(Q(ctx), s);
		JS_FreeValue(Q(ctx), e);
	}
}

static JSValue dq_check(duk_context *ctx, JSValue v)
{
	if (JS_IsException(v)) {
		dq_rethrow(ctx);
		return JS_UNDEFINED;
	}
	return v;
}

static void dq_check_int(duk_context *ctx, int r)
{
	if (r < 0)
		dq_rethrow(ctx);
}

/* ------------------------------------------------------------------ */
/* hidden names ("\xFF...") as private symbols */

static uint32_t dq_name_hash(const char *name, size_t len)
{
	uint32_t hsh = 2166136261u;
	size_t i;
	for (i = 0; i < len; i++)
		hsh = (hsh ^ (unsigned char)name[i]) * 16777619u;
	return hsh;
}

static uint32_t dq_atom_hash(JSAtom a)
{
	return (uint32_t)a * 2654435761u;
}

/* (re)build the hash indexes for hid[0..nhid) */
static void dq_hidden_rehash(struct dq_heap *h)
{
	int cap = h->hid_hcap ? h->hid_hcap : 256, i;
	while (cap < h->nhid * 2 + 2)
		cap *= 2;
	free(h->hid_by_name);
	free(h->hid_by_atom);
	h->hid_by_name = calloc(cap, sizeof(int));
	h->hid_by_atom = calloc(cap, sizeof(int));
	if (h->hid_by_name == NULL || h->hid_by_atom == NULL)
		abort();
	h->hid_hcap = cap;
	for (i = 0; i < h->nhid; i++) {
		uint32_t k = h->hid[i].hash & (cap - 1);
		while (h->hid_by_name[k] != 0)
			k = (k + 1) & (cap - 1);
		h->hid_by_name[k] = i + 1;
		k = dq_atom_hash(h->hid[i].atom) & (cap - 1);
		while (h->hid_by_atom[k] != 0)
			k = (k + 1) & (cap - 1);
		h->hid_by_atom[k] = i + 1;
	}
}

static struct dq_hidden *dq_hidden(struct dq_heap *h, const char *name,
		size_t len)
{
	struct dq_hidden *e;
	uint32_t hsh = dq_name_hash(name, len), k;

	if (h->hid_hcap != 0) {
		k = hsh & (h->hid_hcap - 1);
		while (h->hid_by_name[k] != 0) {
			e = &h->hid[h->hid_by_name[k] - 1];
			if (e->hash == hsh && e->len == len &&
			    memcmp(e->name, name, len) == 0)
				return e;
			k = (k + 1) & (h->hid_hcap - 1);
		}
	}
	if (h->nhid == h->caphid) {
		int nc = h->caphid ? h->caphid * 2 : 64;
		struct dq_hidden *n = realloc(h->hid, nc * sizeof(*n));
		if (n == NULL)
			abort();
		h->hid = n;
		h->caphid = nc;
	}
	e = &h->hid[h->nhid++];
	e->name = malloc(len + 1);
	memcpy(e->name, name, len);
	e->name[len] = 0;
	e->len = len;
	e->hash = hsh;
	/* description without the 0xFF bytes, for debugging */
	{
		const char *d = name;
		while (*d && (unsigned char)*d == 0xFF)
			d++;
		e->sym = JS_NewSymbol(h->q, d, false);
	}
	e->atom = JS_ValueToAtom(h->q, e->sym);
	if (h->nhid * 2 + 2 > h->hid_hcap) {
		dq_hidden_rehash(h);
	} else {
		int cap = h->hid_hcap;
		k = hsh & (cap - 1);
		while (h->hid_by_name[k] != 0)
			k = (k + 1) & (cap - 1);
		h->hid_by_name[k] = h->nhid;
		k = dq_atom_hash(e->atom) & (cap - 1);
		while (h->hid_by_atom[k] != 0)
			k = (k + 1) & (cap - 1);
		h->hid_by_atom[k] = h->nhid;
	}
	return &h->hid[h->nhid - 1];
}

static struct dq_hidden *dq_hidden_by_atom(struct dq_heap *h, JSAtom a)
{
	uint32_t k;

	if (h->hid_hcap == 0)
		return NULL;
	k = dq_atom_hash(a) & (h->hid_hcap - 1);
	while (h->hid_by_atom[k] != 0) {
		struct dq_hidden *e = &h->hid[h->hid_by_atom[k] - 1];
		if (e->atom == a)
			return e;
		k = (k + 1) & (h->hid_hcap - 1);
	}
	return NULL;
}

static inline bool dq_is_hidden(const char *s)
{
	return s != NULL && (unsigned char)s[0] == 0xFF;
}

/* atom for a C string key; *own says whether to JS_FreeAtom it */
static JSAtom dq_katom(duk_context *ctx, const char *key, bool *own)
{
	if (dq_is_hidden(key)) {
		/* (they are literals, nearly always the same few) */
		struct dq_heap *h = ctx->h;
		uint16_t *c = &h->kcache[((uintptr_t) key >> 2 ^
				(uintptr_t) key >> 8) & 63];
		struct dq_hidden *e;

		*own = false;
		if (*c != 0 && strcmp(h->hid[*c - 1].name, key) == 0)
			return h->hid[*c - 1].atom;
		e = dq_hidden(h, key, strlen(key));
		if (e - h->hid < 0xffff)
			*c = e - h->hid + 1;
		return e->atom;
	}
	*own = true;
	return JS_NewAtom(Q(ctx), key);
}

/* ------------------------------------------------------------------ */
/* pointers */

static JSValue dq_ptr(void *p)
{
	/* an int when it fits: as a property key (the node wrapper cache)
	 * it then needs no number-to-string conversion */
	if ((uintptr_t)p <= 0x7fffffff)
		return JS_NewInt32(NULL, (int32_t)(uintptr_t)p);
	return JS_NewFloat64(NULL, (double)(uintptr_t)p);
}

static void *dq_val_ptr(JSValue v)
{
	double d;
	if (JS_VALUE_GET_TAG(v) == JS_TAG_INT)
		return (void *)(uintptr_t)(uint32_t)JS_VALUE_GET_INT(v);
	if (JS_TAG_IS_FLOAT64(JS_VALUE_GET_TAG(v))) {
		d = JS_VALUE_GET_FLOAT64(v);
		if (d > 0)
			return (void *)(uintptr_t)d;
	}
	return NULL;
}

/* ------------------------------------------------------------------ */
/* finalizers */

static void dq_obj_finalizer(JSRuntime *rt, JSValue val)
{
	struct dq_heap *h = JS_GetRuntimeOpaque(rt);
	struct dq_obj *o = JS_GetOpaque(val, JS_GetClassID(val));
	if (o == NULL)
		return;
	if (!h->dying && ((o->fin != NULL && o->have_priv) || o->thr)) {
		if (h->npend == h->cappend) {
			int nc = h->cappend ? h->cappend * 2 : 64;
			struct dq_pending *n = realloc(h->pend, nc * sizeof(*n));
			if (n != NULL) {
				h->pend = n;
				h->cappend = nc;
			}
		}
		if (h->npend < h->cappend) {
			h->pend[h->npend].fin = o->fin;
			h->pend[h->npend].priv = o->priv;
			h->pend[h->npend].thr = o->thr;
			h->npend++;
		}
	}
	free(o);
}

static struct dq_obj *dq_obj_of(struct dq_heap *h, JSValue v, bool create)
{
	struct dq_obj *o;
	JSClassID cls;

	if (!JS_IsObject(v))
		return NULL;
	cls = JS_GetClassID(v);
	if (cls != h->cls && cls != h->cls_coll)
		return NULL;
	o = JS_GetOpaque(v, cls);
	if (o == NULL && create) {
		o = calloc(1, sizeof(*o));
		if (o != NULL)
			JS_SetOpaque(v, o);
	}
	return o;
}

/*
 * Collections (NodeList, NamedNodeMap...): ordinary objects of their
 * interface with [0], [1]... on top, which are what item() gives, and for
 * some the names that nothing else has.  (These were Proxy objects around
 * the list, two of them: ten times the time for each access.)
 */
static int dq_coll_own(JSContext *q, JSPropertyDescriptor *desc,
		JSValueConst obj, JSAtom prop)
{
	struct dq_heap *h = JS_GetRuntimeOpaque(JS_GetRuntime(q));
	JSValue v, arg;
	uint32_t i = 0;
	int kind = JS_NetSurfAtomKind(q, prop, &i);

	if (kind == 0) {
		arg = JS_NewUint32(q, i);
		v = JS_Invoke(q, obj, h->a_item, 1, (JSValueConst *) &arg);
	} else {
		struct dq_obj *o = JS_GetOpaque(obj, h->cls_coll);
		JSValue proto;
		int has;

		if (kind != 1 || o == NULL || o->named == 0)
			return 0;
		proto = JS_GetPrototype(q, obj);
		has = JS_HasProperty(q, proto, prop);
		JS_FreeValue(q, proto);
		if (has != 0)
			return has < 0 ? -1 : 0;
		arg = JS_AtomToString(q, prop);
		v = JS_Invoke(q, obj, h->a_named[o->named], 1,
				(JSValueConst *) &arg);
		JS_FreeValue(q, arg);
	}
	if (JS_IsException(v))
		return -1;
	if (JS_IsNull(v) || JS_IsUndefined(v))
		return 0;
	if (desc != NULL) {
		desc->flags = JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE;
		desc->value = v;
		desc->getter = JS_UNDEFINED;
		desc->setter = JS_UNDEFINED;
	} else {
		JS_FreeValue(q, v);
	}
	return 1;
}

static int dq_coll_names(JSContext *q, JSPropertyEnum **tab, uint32_t *n,
		JSValueConst obj)
{
	JSValue v = JS_GetPropertyStr(q, obj, "length");
	uint32_t i, len = 0;

	*tab = NULL;
	*n = 0;
	if (JS_IsException(v))
		return -1;
	if (JS_IsNumber(v))
		JS_ToUint32(q, &len, v);
	JS_FreeValue(q, v);
	if (len == 0)
		return 0;
	*tab = js_mallocz(q, len * sizeof(**tab));
	if (*tab == NULL)
		return -1;
	for (i = 0; i < len; i++)
		(*tab)[i].atom = JS_NewAtomUInt32(q, i);
	*n = len;
	return 0;
}

static JSClassExoticMethods dq_coll_exotic = {
	.get_own_property = dq_coll_own,
	.get_own_property_names = dq_coll_names,
};

/* look up the (inherited) Duktape finalizer of obj */
static duk_c_function dq_find_fin(struct dq_heap *h, JSValue obj)
{
	JSValue f = JS_GetProperty(h->q, obj, h->a_fin);
	duk_c_function r = NULL;
	if (JS_IsException(f)) {
		JS_FreeValue(h->q, JS_GetException(h->q));
		return NULL;
	}
	r = (duk_c_function) dq_val_ptr(f);
	JS_FreeValue(h->q, f);
	return r;
}

/* note an assignment to obj[key] for finalizer bookkeeping */
static void dq_note_put(duk_context *ctx, JSValue obj, JSAtom key, JSValue val)
{
	struct dq_heap *h = ctx->h;
	struct dq_obj *o;
	if (key != h->a_private)
		return;
	o = dq_obj_of(h, obj, true);
	if (o == NULL)
		return;
	o->priv = dq_val_ptr(val);
	o->have_priv = o->priv != NULL;
	o->fin = dq_find_fin(h, obj);
}

static void dq_destroy_thread(duk_context *t);
static JSValue dq_c_call(duk_context *ctx, duk_c_function f, int nargs,
		JSValueConst this_v, int argc, JSValueConst *argv);

/* run finalizers queued by the collector */
static void dq_flush(struct dq_heap *h)
{
	bool threads_gone = false;
again:
	while (h->npend > 0 && !h->dying) {
		struct dq_pending p = h->pend[--h->npend];
		if (p.thr != NULL) {
			dq_destroy_thread(p.thr);
			threads_gone = true;
		} else if (p.fin != NULL) {
			JSValue tmp = JS_NewObject(h->q);
			JSValue r;
			JS_SetProperty(h->q, tmp, h->a_private, dq_ptr(p.priv));
			r = dq_c_call(h->root, p.fin, 1, JS_UNDEFINED, 1,
				      (JSValueConst *)&tmp);
			if (JS_IsException(r))
				JS_FreeValue(h->q, JS_GetException(h->q));
			JS_FreeValue(h->q, r);
			JS_FreeValue(h->q, tmp);
		}
	}
	/* a closed page's window was let go only now, and it is in cycles
	 * with its own functions: collect it at once rather than when the
	 * heap next grows by half (which let every page's garbage pile up) */
	if (threads_gone && !h->dying) {
		threads_gone = false;
		JS_RunGC(h->rt);
		if (h->npend > 0)
			goto again;
	}
}

/* ------------------------------------------------------------------ */
/* ES modules: sources are registered by URL (fetched by modern.js) and
 * QuickJS loads them from here; specifiers are resolved by the page's
 * __nsresolve (URL resolution plus import maps). */

static struct dq_mod *dq_mod_find(struct dq_heap *h, const char *url)
{
	struct dq_mod *m;
	for (m = h->mods; m != NULL; m = m->next)
		if (strcmp(m->url, url) == 0)
			return m;
	return NULL;
}

int duk_qjs_module_define(duk_context *ctx, const char *url,
			  const char *src, size_t len)
{
	struct dq_heap *h = ctx->h;
	struct dq_mod *m = dq_mod_find(h, url);
	if (m != NULL) {
		/* each page fetches and defines the modules it imports, and
		 * compiles each once; the text is kept only until then */
		m->want++;
		if (m->src != NULL)
			return 0;	/* first definition wins */
		m->src = malloc(len + 1);
		if (m->src == NULL) {
			m->want--;
			return -1;
		}
		memcpy(m->src, src, len);
		m->src[len] = 0;
		m->len = len;
		return 1;
	}
	m = calloc(1, sizeof(*m));
	if (m == NULL)
		return -1;
	m->url = strdup(url);
	m->src = malloc(len + 1);
	if (m->url == NULL || m->src == NULL) {
		free(m->url); free(m->src); free(m);
		return -1;
	}
	memcpy(m->src, src, len);
	m->src[len] = 0;
	m->len = len;
	m->want = 1;
	m->next = h->mods;
	h->mods = m;
	return 1;
}

int duk_qjs_module_has(duk_context *ctx, const char *url)
{
	return dq_mod_find(ctx->h, url) != NULL;
}

static char *dq_mod_normalize(JSContext *q, const char *base,
			      const char *name, void *opaque)
{
	struct dq_heap *h = opaque;
	JSValue g = h->active->global, f, args[2], r;
	const char *s;
	char *out = NULL;

	f = JS_GetPropertyStr(q, g, "__nsresolve");
	if (JS_IsFunction(q, f)) {
		args[0] = JS_NewString(q, name);
		args[1] = JS_NewString(q, base ? base : "");
		r = JS_Call(q, f, g, 2, args);
		JS_FreeValue(q, args[0]);
		JS_FreeValue(q, args[1]);
		if (JS_IsException(r)) {
			JS_FreeValue(q, f);
			return NULL;
		}
		s = JS_ToCString(q, r);
		if (s != NULL) {
			out = js_strdup(q, s);
			JS_FreeCString(q, s);
		}
		JS_FreeValue(q, r);
	}
	JS_FreeValue(q, f);
	if (out == NULL)
		out = js_strdup(q, name);
	return out;
}


/* ------------------------------------------------------------------ */
/* on-disk bytecode cache: big scripts are compiled once and later loads
 * read the bytecode (some 30x faster on the TouchPad).  Keyed by script
 * name and content, so changed scripts are compiled afresh. */

#ifdef __webos__
#define DQ_CACHE_DIR "/media/internal/.netsurf/jscache"
#else
#define DQ_CACHE_DIR NULL
#endif
#define DQ_CACHE_MIN (32 * 1024)          /* smaller scripts compile fast */
#define DQ_CACHE_MAX (256 * 1024 * 1024)  /* evict down to 3/4 of this (one big site writes ~30 MB) */
#define DQ_CACHE_MAGIC 0x4251534eu        /* "NSQB" */
/* 3: function source kept for obfuscated scripts (dq_keep_source) */
/* 5: the script's text follows the bytecode; functions stripped of their
 * source read it from there when Function.prototype.toString asks */
#define DQ_CACHE_FORMAT 6u
#define DQ_STR2(x) #x
#define DQ_STR(x) DQ_STR2(x)
#define QJS_VERSION_STR DQ_STR(QJS_VERSION_MAJOR) "." \
	DQ_STR(QJS_VERSION_MINOR) "." DQ_STR(QJS_VERSION_PATCH)

struct dq_cache_hdr {
	uint32_t magic, format;
	uint32_t srclen, namelen;
	uint64_t srchash, bclen;
};

static uint64_t dq_fnv(uint64_t h, const void *p, size_t n)
{
	const unsigned char *b = p;
	while (n--) {
		h ^= *b++;
		h *= 0x100000001b3ULL;
	}
	return h;
}

static void dq_cache_path(char *out, size_t outlen, const char *name,
		uint64_t srchash)
{
	uint64_t k = dq_fnv(srchash, name, strlen(name));
	k = dq_fnv(k, QJS_VERSION_STR, strlen(QJS_VERSION_STR));
	snprintf(out, outlen, "%s/%016llx.qbc", DQ_CACHE_DIR,
		 (unsigned long long)k);
}

/* read bytecode with the collector held off: a collection part way through
 * would walk functions that are only half read (and crash) */
static JSValue dq_read_bytecode(JSContext *q, const uint8_t *bc, size_t len)
{
	JSRuntime *rt = JS_GetRuntime(q);
	size_t th = JS_GetGCThreshold(rt);
	JSValue r;
	JS_SetGCThreshold(rt, (size_t)-1);
	r = JS_ReadObject(q, bc, len, JS_READ_OBJ_BYTECODE);
	JS_SetGCThreshold(rt, th);
	return r;
}

/* the cache files whose script text functions may ask for: key - 1 */
static struct dq_srcfile { char *path; long base; } *dq_srcfiles;
static uint32_t dq_nsrcfiles;

static uint32_t dq_srcfile_key(const char *path, long base)
{
	uint32_t i;
	for (i = 0; i < dq_nsrcfiles; i++)
		if (strcmp(dq_srcfiles[i].path, path) == 0) {
			dq_srcfiles[i].base = base;
			return i + 1;
		}
	if ((dq_nsrcfiles & 63) == 0) {
		struct dq_srcfile *n = realloc(dq_srcfiles,
				(dq_nsrcfiles + 64) * sizeof *n);
		if (n == NULL)
			return 0;
		dq_srcfiles = n;
	}
	dq_srcfiles[dq_nsrcfiles].path = strdup(path);
	if (dq_srcfiles[dq_nsrcfiles].path == NULL)
		return 0;
	dq_srcfiles[dq_nsrcfiles].base = base;
	return ++dq_nsrcfiles;
}

/* JS_SetLazySource: a function's text, from its script in the cache */
static int dq_lazy_source(void *opaque, uint32_t key, int off, int len,
		char *buf)
{
	struct dq_cache_hdr hd;
	FILE *f;
	int ok;

	(void)opaque;
	if (key == 0 || key > dq_nsrcfiles || off < 0 || len <= 0)
		return -1;
	f = fopen(dq_srcfiles[key - 1].path, "rb");
	if (f == NULL)
		return -1;
	ok = fread(&hd, sizeof hd, 1, f) == 1 &&
	     hd.magic == DQ_CACHE_MAGIC && hd.format == DQ_CACHE_FORMAT &&
	     (uint64_t)off + len <= hd.srclen &&
	     fseek(f, dq_srcfiles[key - 1].base + off, SEEK_SET) == 0 &&
	     fread(buf, 1, len, f) == (size_t)len;
	fclose(f);
	return ok ? 0 : -1;
}

static JSValue dq_cache_read(JSContext *q, const char *name,
		const char *src, size_t len, uint64_t srchash)
{
	char path[256];
	struct dq_cache_hdr hd;
	uint8_t *bc;
	FILE *f;
	JSValue r = JS_UNDEFINED;

	dq_cache_path(path, sizeof path, name, srchash);
	f = fopen(path, "rb");
	if (f == NULL)
		return r;
	if (fread(&hd, sizeof hd, 1, f) != 1 || hd.magic != DQ_CACHE_MAGIC ||
	    hd.format != DQ_CACHE_FORMAT || hd.srclen != len ||
	    hd.srchash != srchash || hd.namelen != strlen(name) ||
	    hd.bclen > 64 * 1024 * 1024) {
		fclose(f);
		return r;
	}
	bc = malloc(hd.bclen);
	if (bc != NULL && fread(bc, 1, hd.bclen, f) == hd.bclen) {
		/* the script text follows the bytecode */
		JS_SetLazySourceKey(JS_GetRuntime(q), dq_srcfile_key(path,
				(long)(sizeof hd + hd.bclen)));
		r = dq_read_bytecode(q, bc, hd.bclen);
		JS_SetLazySourceKey(JS_GetRuntime(q), 0);
	}
	free(bc);
	fclose(f);
	if (JS_IsException(r)) {
		JS_FreeValue(q, JS_GetException(q));
		unlink(path);
		return JS_UNDEFINED;
	}
	if (!JS_IsUndefined(r) && !webos_private)
		utime(path, NULL);	/* most recently used */
	return r;
}

/* keep the cache under its size: drop the least recently used files */
static void dq_cache_trim(void)
{
	struct ent { time_t t; off_t sz; char n[40]; } *e = NULL;
	size_t ne = 0, cap = 0, i;
	off_t total = 0;
	DIR *d = opendir(DQ_CACHE_DIR);
	struct dirent *de;
	char path[256];
	struct stat st;

	if (d == NULL)
		return;
	while ((de = readdir(d)) != NULL) {
		if (strlen(de->d_name) >= sizeof e->n ||
		    strstr(de->d_name, ".qbc") == NULL)
			continue;
		snprintf(path, sizeof path, "%s/%s", DQ_CACHE_DIR, de->d_name);
		if (stat(path, &st) != 0)
			continue;
		if (ne == cap) {
			struct ent *n = realloc(e, (cap = cap ? cap * 2 : 64) *
						sizeof *e);
			if (n == NULL)
				break;
			e = n;
		}
		e[ne].t = st.st_mtime;
		e[ne].sz = st.st_size;
		strcpy(e[ne].n, de->d_name);
		total += st.st_size;
		ne++;
	}
	closedir(d);
	while (total > DQ_CACHE_MAX * 3 / 4 && ne > 0) {
		size_t old = 0;
		for (i = 1; i < ne; i++)
			if (e[i].t < e[old].t)
				old = i;
		snprintf(path, sizeof path, "%s/%s", DQ_CACHE_DIR, e[old].n);
		unlink(path);
		total -= e[old].sz;
		e[old] = e[--ne];
	}
	free(e);
}

/* Function.prototype.toString must give the same text from the cache as
 * after a fresh compile for scripts that read their own source:
 * javascript-obfuscator output (bot challenges: Fastly, Akamai...) decodes
 * its strings with it and, stripped, loops until interrupted.  Other
 * scripts are stripped: keeping every source cost ~40 MB on big sites.
 * Obfuscated code is recognised by its many _0x<hex> identifiers. */
static bool dq_keep_source(const char *src, size_t len)
{
	size_t i, n = 0;
	/* an inline worker is built from its functions' text ("(" + fn + ")()"
	 * in a Blob URL: MapLibre), so they need their source */
	if (memmem(src, len, "createObjectURL", 15) != NULL &&
	    memmem(src, len, "Worker(", 7) != NULL)
		return true;
	for (i = 0; i + 6 < len; i++) {
		if (src[i] == '_' && src[i + 1] == '0' && src[i + 2] == 'x' &&
		    isxdigit((unsigned char) src[i + 3]) &&
		    isxdigit((unsigned char) src[i + 4]) &&
		    isxdigit((unsigned char) src[i + 5]) && ++n >= 200)
			return true;
	}
	return false;
}

static void dq_cache_write(JSContext *q, JSValueConst v, const char *name,
		const char *src, size_t len, uint64_t srchash, bool keepsrc)
{
	static size_t written = DQ_CACHE_MAX;	/* trim on the first write */
	char path[256], tmp[264];
	struct dq_cache_hdr hd;
	size_t bl = 0;
	uint8_t *bc;
	FILE *f;
	int ok;

	if (webos_private)
		return;
	bc = JS_WriteObject(q, &bl, v, JS_WRITE_OBJ_BYTECODE |
			    (keepsrc ? 0 : JS_WRITE_OBJ_STRIP_SOURCE));
	if (bc == NULL)
		return;
	mkdir(DQ_CACHE_DIR, 0755);
	dq_cache_path(path, sizeof path, name, srchash);
	snprintf(tmp, sizeof tmp, "%s.%d.tmp", path, (int) getpid());	/* one per card */
	f = fopen(tmp, "wb");
	if (f != NULL) {
		memset(&hd, 0, sizeof hd);
		hd.magic = DQ_CACHE_MAGIC;
		hd.format = DQ_CACHE_FORMAT;
		hd.srclen = len;
		hd.namelen = strlen(name);
		hd.srchash = srchash;
		hd.bclen = bl;
		ok = fwrite(&hd, sizeof hd, 1, f) == 1 &&
		     fwrite(bc, 1, bl, f) == bl &&
		     (keepsrc || fwrite(src, 1, len, f) == len);
		ok = (fclose(f) == 0) && ok;
		if (!ok || rename(tmp, path) != 0)
			unlink(tmp);
	}
	js_free(q, bc);
	written += bl;
	if (written >= DQ_CACHE_MAX / 8) {
		written = 0;
		dq_cache_trim();
	}
}

/* compile src (NUL terminated at len) as a script or module, through the
 * bytecode cache when it is worth it */
static JSValue dq_compile(JSContext *q, const char *src, size_t len,
		const char *name, int type)
{
	uint64_t hsh = 0;
	JSValue r;
	bool use = DQ_CACHE_DIR != NULL && len >= DQ_CACHE_MIN &&
		   name != NULL && strncmp(name, "file:", 5) != 0;
	struct timespec t0, t1;

	clock_gettime(CLOCK_MONOTONIC, &t0);
	if (use) {
		hsh = dq_fnv(0xcbf29ce484222325ULL, src, len);
		r = dq_cache_read(q, name, src, len, hsh);
		if (!JS_IsUndefined(r)) {
			clock_gettime(CLOCK_MONOTONIC, &t1);
			if (duk_qjs_prof_on())
				fprintf(stderr, "JSTIME cache hit %ld ms %u bytes %s\n",
					(long)((t1.tv_sec - t0.tv_sec) * 1000 +
					       (t1.tv_nsec - t0.tv_nsec) / 1000000),
					(unsigned)len, name);
			return r;
		}
	}
	/* what was compiled when it crashed (duk_qjs_dump_compiling) */
	dq_cur_name = name; dq_cur_src = src; dq_cur_len = len;
	r = JS_Eval(q, src, len, name, type | JS_EVAL_FLAG_COMPILE_ONLY);
	dq_cur_name = NULL; dq_cur_src = NULL; dq_cur_len = 0;
	clock_gettime(CLOCK_MONOTONIC, &t1);
	if (duk_qjs_prof_on() && len >= DQ_CACHE_MIN)
		fprintf(stderr, "JSTIME compile %ld ms %u bytes %s\n",
			(long)((t1.tv_sec - t0.tv_sec) * 1000 +
			       (t1.tv_nsec - t0.tv_nsec) / 1000000),
			(unsigned)len, name);
	if (use && !JS_IsException(r))
		dq_cache_write(q, r, name, src, len, hsh,
			       dq_keep_source(src, len));
	return r;
}

/* a global that is not defined: an element with that id or name?
 * (window.__nsNamed in modern.js) */
static JSValue dq_named_global(JSContext *q, JSAtom name)
{
	static bool busy;	/* not for names the search itself uses */
	JSValue g, f, a, r = JS_UNDEFINED;

	if (busy)
		return r;
	busy = true;
	g = JS_GetGlobalObject(q);
	f = JS_GetPropertyStr(q, g, "__nsNamed");
	if (JS_IsFunction(q, f)) {
		a = JS_AtomToString(q, name);
		r = JS_Call(q, f, g, 1, &a);
		JS_FreeValue(q, a);
		if (JS_IsException(r)) {
			JS_FreeValue(q, JS_GetException(q));
			r = JS_UNDEFINED;
		}
	}
	JS_FreeValue(q, f);
	JS_FreeValue(q, g);
	busy = false;
	return r;
}

/* import() of a module not fetched yet (from a classic script, or a
 * computed specifier): the page's __nsimport loads its graph, then
 * imports it; the import() promise follows that one */
static bool dq_dynimport(JSContext *q, const char *base, const char *spec,
			 JSValueConst *funcs)
{
	struct dq_heap *h = JS_GetRuntimeOpaque(JS_GetRuntime(q));
	JSValue g, f, args[2], r;

	if (h == NULL || h->active == NULL)
		return false;
	/* modern.js asks once it has defined the graph: the engine loads that.
	 * (A module defined by another page is no reason not to ask it: its
	 * text is let go once that page has compiled it) */
	if (base != NULL && strcmp(base, "modern.js") == 0)
		return false;
	g = h->active->global;
	f = JS_GetPropertyStr(q, g, "__nsimport");
	if (!JS_IsFunction(q, f)) {
		JS_FreeValue(q, f);
		return false;
	}
	args[0] = JS_NewString(q, base ? base : "");
	args[1] = JS_NewString(q, spec);
	r = JS_Call(q, f, g, 2, args);
	JS_FreeValue(q, args[0]);
	JS_FreeValue(q, args[1]);
	JS_FreeValue(q, f);
	if (JS_IsException(r)) {
		JSValue e = JS_GetException(q);
		JS_FreeValue(q, JS_Call(q, funcs[1], JS_UNDEFINED, 1, &e));
		JS_FreeValue(q, e);
		return true;
	}
	/* resolving with a promise adopts its outcome */
	JS_FreeValue(q, JS_Call(q, funcs[0], JS_UNDEFINED, 1, &r));
	JS_FreeValue(q, r);
	return true;
}

static JSModuleDef *dq_mod_load(JSContext *q, const char *name, void *opaque)
{
	struct dq_heap *h = opaque;
	struct dq_mod *m = dq_mod_find(h, name);
	JSValue fn, meta;
	JSModuleDef *md;

	if (m == NULL || m->src == NULL) {
		JS_ThrowReferenceError(q, "module not loaded: %s", name);
		return NULL;
	}
	dq_cur_name = name; dq_cur_src = m->src; dq_cur_len = m->len;
	fn = dq_compile(q, m->src, m->len, name, JS_EVAL_TYPE_MODULE);
	if (--m->want <= 0) {
		/* compiled by every page that defined it: the text can go */
		free(m->src);
		m->src = NULL;
		m->len = 0;
		m->want = 0;
	}
	if (JS_IsException(fn))
		return NULL;
	md = JS_VALUE_GET_PTR(fn);
	meta = JS_GetImportMeta(q, md);
	if (!JS_IsException(meta)) {
		JS_SetPropertyStr(q, meta, "url", JS_NewString(q, name));
		JS_FreeValue(q, meta);
	}
	JS_FreeValue(q, fn);
	return md;
}

#define DQ_REJ_MAX 64	/* bound the list if a page rejects in a loop */

static void dq_rej_tracker(JSContext *c, JSValueConst p, JSValueConst r,
		bool handled, void *opaque)
{
	struct dq_heap *h = opaque;
	int i;
	if (handled) {
		/* a handler came along before we reported it */
		for (i = 0; i < h->nrej; i++) {
			if (JS_VALUE_GET_PTR(h->rej[i].p) == JS_VALUE_GET_PTR(p)) {
				JS_FreeValue(h->rej[i].c, h->rej[i].p);
				JS_FreeValue(h->rej[i].c, h->rej[i].r);
				JS_FreeContext(h->rej[i].c);
				h->rej[i] = h->rej[--h->nrej];
				return;
			}
		}
		return;
	}
	if (h->dying || h->nrej >= DQ_REJ_MAX)
		return;
	if (h->nrej == h->caprej) {
		int nc = h->caprej ? h->caprej * 2 : 8;
		struct dq_rej *n = realloc(h->rej, nc * sizeof *n);
		if (n == NULL)
			return;
		h->rej = n;
		h->caprej = nc;
	}
	h->rej[h->nrej].c = JS_DupContext(c);
	h->rej[h->nrej].p = JS_DupValue(c, p);
	h->rej[h->nrej].r = JS_DupValue(c, r);
	h->nrej++;
}

/* report (or just drop, when dying) the recorded rejections */
static void dq_rej_flush(struct dq_heap *h, bool report)
{
	/* take the list (handlers may record more) and report oldest first */
	struct dq_rej *list = h->rej;
	int n = h->nrej, i;
	h->rej = NULL;
	h->nrej = h->caprej = 0;
	for (i = 0; i < n; i++) {
		struct dq_rej e = list[i];
		if (report) {
			JSValue g = JS_GetGlobalObject(e.c);
			JSValue f = JS_GetPropertyStr(e.c, g,
					"__nsUnhandledRejection");
			if (JS_IsFunction(e.c, f)) {
				JSValue args[2] = { e.p, e.r };
				JSValue res = JS_Call(e.c, f, g, 2, args);
				if (JS_IsException(res))
					JS_FreeValue(e.c, JS_GetException(e.c));
				JS_FreeValue(e.c, res);
			} else {
				const char *s = JS_ToCString(e.c, e.r);
				fprintf(stderr, "Uncaught (in promise) %s\n",
					s ? s : "?");
				if (s)
					JS_FreeCString(e.c, s);
			}
			JS_FreeValue(e.c, f);
			JS_FreeValue(e.c, g);
		}
		JS_FreeValue(e.c, e.p);
		JS_FreeValue(e.c, e.r);
		JS_FreeContext(e.c);
	}
	free(list);
}

/* is a script (or a promise job) of this heap running now? */
bool duk_qjs_busy(duk_context *ctx)
{
	return ctx != NULL && ctx->h != NULL && ctx->h->depth > 0;
}

/* run promise jobs and finalizers once we are back at the top level */
static void dq_idle(struct dq_heap *h)
{
	JSContext *jc;
	int guard = 0, round;
	uint64_t t0 = 0, t1 = 0, now;
	if (h->depth > 0)
		return;
	if (h->defer > 0) {
		dq_flush(h);
		return;
	}
	h->depth++;
	/* the jobs get a time budget of their own: the script that queued
	 * them may have used up its own, or have been stopped at it, and
	 * with its start time every job would be stopped at once */
	if (JS_IsJobPending(h->rt)) {
		dukky_jobs_start(h->mf.udata);
		nsu_getmonotonic_ms(&t0);
		t1 = t0;
	}
	for (round = 0; round < 8; round++) {
		while (JS_IsJobPending(h->rt) && guard++ < 10000) {
			if (JS_ExecutePendingJob(h->rt, &jc) < 0) {
				JSValue e = JS_GetException(h->q);
				const char *s = JS_ToCString(h->q, e);
				fprintf(stderr, "Uncaught error in JS (promise job): %s\n",
					s ? s : "?");
				if (s)
					JS_FreeCString(h->q, s);
				JS_FreeValue(h->q, e);
			}
			/* jobs are separate pieces of work: after a long one
			 * the next has its own time (a captcha's sums come
			 * as 18 s, then 5 s).  Many short ones share theirs,
			 * or a chain without end would never be stopped. */
			nsu_getmonotonic_ms(&now);
			if (now - t1 >= 1000 && now - t0 < 120000)
				dukky_jobs_start(h->mf.udata);
			t1 = now;
		}
		if (h->nrej == 0)
			break;
		dq_rej_flush(h, !h->dying);
	}
	h->depth--;
	dq_flush(h);
}

/* ------------------------------------------------------------------ */
/* C function calls */

/* error object for a Duktape error code; sets it pending */
static void dq_throw_code(duk_context *ctx, int code, const char *msg)
{
	if (code < 0)
		code = -code;
	switch (code) {
	case DUK_ERR_TYPE_ERROR: JS_ThrowTypeError(Q(ctx), "%s", msg); break;
	case DUK_ERR_RANGE_ERROR: JS_ThrowRangeError(Q(ctx), "%s", msg); break;
	case DUK_ERR_SYNTAX_ERROR: JS_ThrowSyntaxError(Q(ctx), "%s", msg); break;
	case DUK_ERR_REFERENCE_ERROR:
		JS_ThrowReferenceError(Q(ctx), "%s", msg); break;
	default: JS_ThrowPlainError(Q(ctx), "%s", msg); break;
	}
}

/* call a Duktape C function in a new frame on ctx */
static JSValue dq_c_call(duk_context *ctx, duk_c_function f, int nargs,
		JSValueConst this_v, int argc, JSValueConst *argv)
{
	volatile int base = ctx->top;
	volatile int old_bottom = ctx->bottom;
	JSValue volatile old_this = ctx->this_v;
	jmp_buf *volatile old_catch = ctx->catcher;
	struct dq_heap *h = ctx->h;
	duk_context *volatile old_active = h->active;
	jmp_buf jb;
	JSValue ret;
	int n, i, rc;

	n = nargs < 0 ? argc : nargs;
	dq_grow(ctx, n);
	ctx->bottom = base;
	ctx->this_v = JS_DupValue(h->q, this_v);
	for (i = 0; i < n; i++)
		dq_push(ctx, i < argc ? JS_DupValue(h->q, argv[i]) :
			JS_UNDEFINED);
	ctx->catcher = &jb;
	h->depth++;
	if (setjmp(jb) == 0) {
		rc = f(ctx);
		if (rc > 0)
			ret = ctx->top > base ?
				JS_DupValue(h->q, ctx->s[ctx->top - 1].v) :
				JS_UNDEFINED;
		else if (rc == 0)
			ret = JS_UNDEFINED;
		else {
			dq_throw_code(ctx, rc, "error");
			ret = JS_EXCEPTION;
		}
	} else {
		ret = JS_EXCEPTION;	/* exception is pending */
	}
	h->depth--;
	ctx->catcher = old_catch;
	dq_settop_abs(ctx, base);
	ctx->bottom = old_bottom;
	JS_FreeValue(h->q, ctx->this_v);
	ctx->this_v = old_this;
	if (old_active != NULL && h->active != old_active)
		dq_enter(old_active);
	return ret;
}

static JSValue dq_tramp(JSContext *q, JSValueConst this_val, int argc,
		JSValueConst *argv, int magic, JSValueConst *data)
{
	struct dq_heap *h = JS_GetContextOpaque(q);
	duk_context *ctx = h->active != NULL ? h->active : h->root;
	duk_c_function f = (duk_c_function) dq_val_ptr(data[0]);
	int32_t nargs = 0;
	(void)magic;
	JS_ToInt32(q, &nargs, data[1]);
	return dq_c_call(ctx, f, nargs, this_val, argc, argv);
}

/* compiled global/eval code wrapped as a callable */
static JSValue dq_run_script(JSContext *q, JSValueConst this_val, int argc,
		JSValueConst *argv, int magic, JSValueConst *data)
{
	(void)this_val; (void)argc; (void)argv; (void)magic;
	return JS_EvalFunction(q, JS_DupValue(q, data[0]));
}

/* Compile a script that is the same on every page (modern.js) once per
 * process: later pages load its bytecode instead of parsing it again.
 * Pushes a function that runs it; returns 0 ok / 1 error pushed. */
int duk_qjs_pcompile_cached(duk_context *ctx, const char *name,
		const char *src, size_t len)
{
	static uint8_t *bc;
	static size_t bclen;
	static const char *bcsrc;
	JSContext *q = Q(ctx);
	JSValue r, fnv;

	dq_enter(ctx);
	if (bc != NULL && bcsrc == src) {
		r = dq_read_bytecode(q, bc, bclen);
	} else {
		char *buf = malloc(len + 1);
		if (buf == NULL) {
			dq_push(ctx, JS_NewError(q));
			return 1;
		}
		memcpy(buf, src, len);
		buf[len] = 0;
		r = JS_Eval(q, buf, len, name,
			    JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
		free(buf);
		if (!JS_IsException(r) && bc == NULL) {
			/* kept without its source text: the functions it
			 * supplies are the browser's own to the page, so
			 * Function.prototype.toString gives them the native
			 * form (ECMA-262 20.2.3.5), as for the engine's
			 * built-ins; scripts checking for tampered APIs (bot
			 * checks) reject JavaScript source there */
			size_t n = 0;
			uint8_t *w = JS_WriteObject(q, &n, r,
						    JS_WRITE_OBJ_BYTECODE |
						    JS_WRITE_OBJ_STRIP_SOURCE);
			if (w != NULL) {
				bc = malloc(n);
				if (bc != NULL) {
					memcpy(bc, w, n);
					bclen = n;
					bcsrc = src;
					JS_FreeValue(q, r);
					r = dq_read_bytecode(q, bc, bclen);
				}
				js_free(q, w);
			}
		}
	}
	if (JS_IsException(r)) {
		dq_push(ctx, JS_GetException(q));
		return 1;
	}
	fnv = JS_NewCFunctionData(q, dq_run_script, 0, 0, 1,
				  (JSValueConst *)&r);
	JS_FreeValue(q, r);
	dq_push(ctx, fnv);
	return 0;
}

/* collect garbage in every idle heap (the card went out of sight) */
void duk_qjs_gc_all(void)
{
	struct dq_heap *h;
	for (h = dq_live; h != NULL; h = h->live_next)
		if (h->depth == 0 && !h->dying)
			JS_RunGC(h->rt);
}

/* debug: write the live JS heaps and their memory to f */
void duk_qjs_mem_report(FILE *f)
{
	struct dq_heap *h;
	int n = 0;
	long total = 0;
	for (h = dq_live; h != NULL; h = h->live_next) {
		JSMemoryUsage mu;
		if (getenv("NS_MEM_GC") || access("/media/internal/.netsurf/memgc", F_OK) == 0)
			JS_RunGC(h->rt);
		long mods = 0;
		struct dq_mod *m;
		JS_ComputeMemoryUsage(h->rt, &mu);
		for (m = h->mods; m != NULL; m = m->next)
			mods += m->len;
		fprintf(f, "MEM jsheap %p rootstack %d pend %d malloc %lld kB objs %lld strs %lld kB funcs %lld modsrc %ld kB\n",
			(void *)h, h->root->top, h->npend, (long long)mu.malloc_size / 1024,
			(long long)mu.obj_count, (long long)mu.str_size / 1024,
			(long long)mu.js_func_count, mods / 1024);
		if (access("/media/internal/.netsurf/memdump", F_OK) == 0)
			JS_DumpMemoryUsage(f, &mu, h->rt);
		total += mu.malloc_size;
		n++;
	}
	fprintf(f, "MEM jsheaps %d total %ld kB threads %d\n", n, total / 1024,
		dq_live_threads);
}

/* ------------------------------------------------------------------ */
/* heap and threads */

static uint64_t dq_prof_last;
static int dq_prof_on = -1;
int duk_qjs_prof_on(void)
{
	if (dq_prof_on < 0) {
		FILE *pf = fopen("/media/internal/.netsurf/jsprof", "r");
		dq_prof_on = pf != NULL;
		if (pf) fclose(pf);
	}
	return dq_prof_on;
}

/* called now and then while scripts run (see dq_interrupt): the
 * frontend handles scrolling there, so a long script does not freeze it */
void (*duk_qjs_interrupt_hook)(void) = NULL;

static struct dq_heap *dq_interrupted;
/* the file of the idx-th script frame of the code being interrupted */
bool duk_qjs_stack_file(int idx, char *out, size_t outlen)
{
	if (dq_interrupted == NULL)
		return false;
	return JS_NetSurfStackFile(dq_interrupted->q, idx, out, outlen);
}

/* the running script is in WebAssembly now (dukky_check_timeout) */
extern bool dukky_in_wasm;

static int dq_interrupt(JSRuntime *rt, void *opaque)
{
	struct dq_heap *h = opaque;
	uint64_t now;
	int r;
	(void)rt;
	nsu_getmonotonic_ms(&now);
	if (duk_qjs_prof_on() && now - dq_prof_last >= 100) {
		/* walk the frames directly: pages can disable Error stacks */
		char buf[4000];
		dq_prof_last = now;
		JS_DumpBacktrace(h->q, buf, sizeof buf);
		fprintf(stderr, "PROF %s\n", buf);
	}
	if (duk_qjs_interrupt_hook != NULL)
		duk_qjs_interrupt_hook();
	dq_interrupted = h;
	r = dukky_check_timeout(h->mf.udata) ? 1 : 0;
	dq_interrupted = NULL;
	return r;
}

/* exported interface documented in ns_wasm.h */
int duk_qjs_poll(JSRuntime *rt)
{
	struct dq_heap *h;
	for (h = dq_live; h != NULL; h = h->live_next)
		if (h->rt == rt) {
			int r;
			dukky_in_wasm = true;
			r = dq_interrupt(rt, h);
			dukky_in_wasm = false;
			return r;
		}
	return 0;
}

/* WebAssembly's native part, for the window object on the stack's top */
void duk_qjs_wasm_install(duk_context *ctx)
{
	ns_wasm_install(Q(ctx), dq_get(ctx, -1));
}

static duk_context *dq_new_thread(struct dq_heap *h)
{
	duk_context *t = calloc(1, sizeof(*t));
	if (t != NULL)
		dq_live_threads++;
	if (t == NULL)
		return NULL;
	t->h = h;
	t->q = h->q;
	t->realm_global = JS_UNDEFINED;
	t->this_v = JS_UNDEFINED;
	t->global = JS_UNDEFINED;
	t->gvar = JS_UNDEFINED;
	return t;
}

static void dq_destroy_thread(duk_context *t)
{
	struct dq_heap *h = t->h;
	t->bottom = 0;
	dq_settop_abs(t, 0);
	free(t->s);
	JS_FreeValue(h->q, t->this_v);
	if (h->active == t)
		dq_enter(h->root);
	JS_FreeValue(h->q, t->global);
	JS_FreeValue(h->q, t->gvar);
	JS_FreeValue(h->q, t->realm_global);
	if (t->q != h->q) {
		/* drop this realm's unreported rejections: they hold it */
		int i;
		for (i = h->nrej - 1; i >= 0; i--) {
			if (h->rej[i].c != t->q)
				continue;
			JS_FreeValue(t->q, h->rej[i].p);
			JS_FreeValue(t->q, h->rej[i].r);
			JS_FreeContext(t->q);
			h->rej[i] = h->rej[--h->nrej];
		}
		JS_FreeContext(t->q);	/* its modules and built-ins go too */
	}
	free(t);
	dq_live_threads--;
}

duk_context *duk_qjs_create_heap(duk_alloc_function a, duk_realloc_function r,
		duk_free_function f, void *udata, duk_fatal_function fatal)
{
	struct dq_heap *h = calloc(1, sizeof(*h));
	JSClassDef def = { "NetSurfObject", dq_obj_finalizer, NULL, NULL, NULL };
	JSValue proto;
	(void)fatal;
	if (h == NULL)
		return NULL;
	h->mf.alloc_func = a;
	h->mf.realloc_func = r;
	h->mf.free_func = f;
	h->mf.udata = udata;
	{
		extern int js_log_throws;
		/* DEBUG switch: log every exception thrown (QJSTHROW) */
		js_log_throws = access("/media/internal/.netsurf/logthrows", F_OK) == 0;
	}
	h->rt = JS_NewRuntime();
	h->live_next = dq_live;
	dq_live = h;
	if (h->rt == NULL) {
		free(h);
		return NULL;
	}
	JS_SetRuntimeOpaque(h->rt, h);
	JS_SetLazySource(h->rt, dq_lazy_source, NULL);
	JS_SetMemoryLimit(h->rt, DQ_MEMORY_LIMIT);
	JS_SetMaxStackSize(h->rt, DQ_STACK_LIMIT);
	JS_SetInterruptHandler(h->rt, dq_interrupt, h);
	JS_SetModuleLoaderFunc(h->rt, dq_mod_normalize, dq_mod_load, h);
	JS_NetSurfSetDynImport(dq_dynimport);
	JS_NetSurfSetNamedGlobal(dq_named_global);
	JS_SetHostPromiseRejectionTracker(h->rt, dq_rej_tracker, h);
	h->q = JS_NewContext(h->rt);
	if (h->q == NULL) {
		JS_FreeRuntime(h->rt);
		free(h);
		return NULL;
	}
	JS_SetContextOpaque(h->q, h);
	JS_NewClassID(h->rt, &h->cls);
	JS_NewClass(h->rt, h->cls, &def);
	def.class_name = "NetSurfCollection";
	def.exotic = &dq_coll_exotic;
	JS_NewClassID(h->rt, &h->cls_coll);
	JS_NewClass(h->rt, h->cls_coll, &def);
	/* objects made by duk_push_object inherit Object.prototype */
	{
		JSValue o = JS_NewObject(h->q);
		proto = JS_GetPrototype(h->q, o);
		JS_FreeValue(h->q, o);
		JS_SetClassProto(h->q, h->cls, JS_DupValue(h->q, proto));
		JS_SetClassProto(h->q, h->cls_coll, proto);
	}
	h->root = dq_new_thread(h);
	h->root->global = JS_GetGlobalObject(h->q);
	h->root->gvar = JS_NetSurfGetGlobalVar(h->q);
	h->active = h->root;
	h->a_cfn = dq_hidden(h, "\xFF\xFF" "dq_cfn", 8)->atom;
	h->a_fin = dq_hidden(h, "\xFF\xFF" "dq_finalizer", 14)->atom;
	h->a_private = dq_hidden(h, "\xFF\xFFNETSURF_DUKTAPE_PRIVATE",
			strlen("\xFF\xFFNETSURF_DUKTAPE_PRIVATE"))->atom;
	h->a_handlers[0] = dq_hidden(h, "\xFF\xFFNETSURF_DUKTAPE_HANDLER_MAP",
			strlen("\xFF\xFFNETSURF_DUKTAPE_HANDLER_MAP"))->atom;
	h->a_handlers[1] = dq_hidden(h,
			"\xFF\xFFNETSURF_DUKTAPE_HANDLER_LISTENER_MAP",
			strlen("\xFF\xFFNETSURF_DUKTAPE_HANDLER_LISTENER_MAP")
			)->atom;
	h->a_stack = JS_NewAtom(h->q, "stack");
	h->a_item = JS_NewAtom(h->q, "item");
	h->a_named[0] = JS_ATOM_NULL;
	h->a_named[1] = JS_NewAtom(h->q, "getNamedItem");
	h->a_named[2] = JS_NewAtom(h->q, "namedItem");
	return h->root;
}

void duk_destroy_heap(duk_context *ctx)
{
	struct dq_heap *h = ctx->h;
	int i;
	/* the list holds realms: let them go first */
	dq_rej_flush(h, false);
	/* finish off every page thread (and so its realm) while finalizers
	 * still do their work: the runtime cannot go with realms alive */
	dq_flush(h);
	JS_RunGC(h->rt);
	dq_flush(h);
	dq_enter(h->root);
	h->dying = true;
	h->root->bottom = 0;
	dq_settop_abs(h->root, 0);
	free(h->root->s);
	JS_FreeValue(h->q, h->root->this_v);
	JS_FreeValue(h->q, h->root->global);
	JS_FreeValue(h->q, h->root->gvar);
	free(h->root);
	for (i = 0; i < h->nhid; i++) {
		JS_FreeAtom(h->q, h->hid[i].atom);
		JS_FreeValue(h->q, h->hid[i].sym);
		free(h->hid[i].name);
	}
	free(h->hid);
	free(h->hid_by_name);
	free(h->hid_by_atom);
	JS_FreeAtom(h->q, h->a_stack);
	JS_FreeAtom(h->q, h->a_item);
	JS_FreeAtom(h->q, h->a_named[1]);
	JS_FreeAtom(h->q, h->a_named[2]);
	JS_FreeContext(h->q);
	JS_FreeRuntime(h->rt);
	free(h->rej);
	free(h->pend);
	while (h->mods != NULL) {
		struct dq_mod *m = h->mods;
		h->mods = m->next;
		free(m->url);
		free(m->src);
		free(m);
	}
	{
		struct dq_heap **pp;
		for (pp = &dq_live; *pp != NULL; pp = &(*pp)->live_next)
			if (*pp == h) {
				*pp = h->live_next;
				break;
			}
	}
	free(h);
}

void duk_get_memory_functions(duk_context *ctx, duk_memory_functions *out)
{
	*out = ctx->h->mf;
}

void duk_gc(duk_context *ctx, duk_uint_t flags)
{
	(void)flags;
	JS_RunGC(ctx->h->rt);
	if (ctx->h->depth == 0)
		dq_flush(ctx->h);
}

duk_idx_t duk_qjs_push_thread(duk_context *ctx)
{
	struct dq_heap *h = ctx->h;
	duk_context *t = dq_new_thread(h);
	JSValue o = JS_NewObjectClass(h->q, h->cls);
	struct dq_obj *d = calloc(1, sizeof(*d));
	/* a realm of its own: built-ins, modules and globals of one page
	 * must not outlive it or leak into the next */
	JSContext *tq = JS_NewContext(h->rt);
	if (tq != NULL) {
		JSValue po = JS_NewObject(tq), proto = JS_GetPrototype(tq, po);
		JS_FreeValue(tq, po);
		JS_SetContextOpaque(tq, h);
		JS_SetClassProto(tq, h->cls, JS_DupValue(tq, proto));
		JS_SetClassProto(tq, h->cls_coll, proto);
		t->q = tq;
		t->realm_global = JS_GetGlobalObject(tq);
		t->global = JS_DupValue(tq, t->realm_global);
		t->gvar = JS_NetSurfGetGlobalVar(tq);
	} else {
		t->global = JS_DupValue(h->q, h->root->global);
		t->gvar = JS_NewObjectProto(h->q, JS_NULL);
	}
	d->thr = t;
	JS_SetOpaque(o, d);
	dq_push(ctx, o);
	return ctx->top - 1 - ctx->bottom;
}

duk_context *duk_require_context(duk_context *ctx, duk_idx_t idx)
{
	struct dq_obj *o = dq_obj_of(ctx->h, dq_get(ctx, idx), false);
	if (o == NULL || o->thr == NULL)
		duk_qjs_error(ctx, DUK_ERR_TYPE_ERROR, "not a thread");
	return o->thr;
}

/* give a new Window every standard built-in (Map, Promise, Proxy, ...)
 * it does not already have, as non-enumerable own properties */
/* the property found up obj's prototype chain is a plain value */
static bool dq_inherited_is_value(JSContext *q, JSValueConst obj, JSAtom a)
{
	JSValue p = JS_GetPrototype(q, obj);
	int depth = 0;
	bool res = false;
	while (JS_IsObject(p) && depth++ < 16) {
		JSPropertyDescriptor d;
		int r = JS_GetOwnProperty(q, &d, p, a);
		if (r < 0) {
			JS_FreeValue(q, JS_GetException(q));
			break;
		}
		if (r > 0) {
			res = !(d.flags & JS_PROP_GETSET);
			JS_FreeValue(q, d.value);
			JS_FreeValue(q, d.getter);
			JS_FreeValue(q, d.setter);
			break;
		}
		{
			JSValue n = JS_GetPrototype(q, p);
			JS_FreeValue(q, p);
			p = n;
		}
	}
	JS_FreeValue(q, p);
	return res;
}

static void dq_install_builtins(struct dq_heap *h, JSContext *q,
		JSValue src, JSValue win)
{
	JSPropertyEnum *tab = NULL;
	uint32_t n = 0, i;
	JSAtom a_protos = JS_NewAtom(q, "protos");
	JSAtom a_gt = JS_NewAtom(q, "globalThis");

	(void)h;
	if (JS_GetOwnPropertyNames(q, &tab, &n, src,
				   JS_GPN_STRING_MASK) == 0) {
		for (i = 0; i < n; i++) {
			JSValue v;
			if (tab[i].atom == a_protos || tab[i].atom == a_gt)
				continue;
			v = JS_UNDEFINED;
			if (JS_HasProperty(q, win, tab[i].atom) > 0) {
				/* already there (own, or through Window's
				 * prototype): fine, unless a stale undefined.
				 * An inherited one is made the window's own,
				 * as in browsers: a script's top-level
				 * "var JSON = JSON || {}" would otherwise
				 * make a new, empty, global hiding it */
				int own = JS_GetOwnProperty(q, NULL, win,
						tab[i].atom);
				JSValue cur = JS_GetProperty(q, win, tab[i].atom);
				if (JS_IsException(cur)) {
					JS_FreeValue(q, JS_GetException(q));
					cur = JS_UNDEFINED;
				}
				if (!JS_IsUndefined(cur)) {
					if (own > 0 || !dq_inherited_is_value(q,
							win, tab[i].atom)) {
						JS_FreeValue(q, cur);
						continue;
					}
					v = cur;
				}
			}
			if (JS_IsUndefined(v))
				v = JS_GetProperty(q, src, tab[i].atom);
			if (JS_IsException(v)) {
				JS_FreeValue(q, JS_GetException(q));
				continue;
			}
			JS_DefinePropertyValue(q, win, tab[i].atom, v,
				JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE);
		}
		JS_FreePropertyEnum(q, tab, n);
	}
	/* globalThis is the window itself */
	JS_DefinePropertyValue(q, win, a_gt, JS_DupValue(q, win),
			       JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE);
	JS_FreeAtom(q, a_protos);
	JS_FreeAtom(q, a_gt);
}

void duk_set_global_object(duk_context *ctx)
{
	JSValue g = JS_DupValue(Q(ctx), dq_get(ctx, -1));
	duk_pop(ctx);
	if (JS_IsObject(g) && ctx != ctx->h->root)
		dq_install_builtins(ctx->h, Q(ctx),
				    JS_IsUndefined(ctx->realm_global) ?
				    ctx->h->root->global : ctx->realm_global, g);
	JS_FreeValue(Q(ctx), ctx->global);
	ctx->global = g;
	if (ctx->q != ctx->h->q)
		JS_NetSurfSetGlobals(ctx->q, ctx->global, ctx->gvar);
	if (ctx->h->active == ctx) {
		ctx->h->active = NULL;
		dq_enter(ctx);
	}
}

int duk_qjs_own_realm(duk_context *ctx) { return ctx->q != ctx->h->q; }	/* DEBUG */

void duk_push_global_object(duk_context *ctx)
{
	dq_push(ctx, JS_DupValue(Q(ctx), ctx->global));
}

/* ------------------------------------------------------------------ */
/* compile and call */

duk_int_t duk_qjs_pcompile(duk_context *ctx, duk_uint_t flags,
		const char *src, duk_size_t len, int src_on_stack)
{
	JSContext *q = Q(ctx);
	char *buf, *fname;
	const char *fn;
	size_t fl;
	JSValue r;
	int nconsume = src_on_stack ? 2 : 1;

	dq_enter(ctx);
	fn = duk_safe_to_lstring(ctx, -1, &fl);
	fname = strndup(fn ? fn : "?", fl);
	if (src_on_stack)
		src = duk_safe_to_lstring(ctx, -2, &len);
	dq_cur_name = fname; dq_cur_src = src; dq_cur_len = len;

	if (flags & DUK_COMPILE_FUNCTION) {
		/* function expression */
		buf = malloc(len + 3);
		buf[0] = '(';
		memcpy(buf + 1, src, len);
		buf[len + 1] = ')';
		buf[len + 2] = 0;
		ctx->h->depth++;
		r = JS_Eval(q, buf, len + 2, fname, JS_EVAL_TYPE_GLOBAL);
		ctx->h->depth--;
	} else {
		buf = malloc(len + 1);
		memcpy(buf, src, len);
		buf[len] = 0;
		r = dq_compile(q, buf, len, fname, JS_EVAL_TYPE_GLOBAL);
		if (!JS_IsException(r)) {
			JSValue fnv = JS_NewCFunctionData(q, dq_run_script, 0,
					0, 1, (JSValueConst *)&r);
			JS_FreeValue(q, r);
			r = fnv;
		}
	}
	free(buf);
	dq_cur_name = NULL; dq_cur_src = NULL; dq_cur_len = 0;
	free(fname);
	dq_settop_abs(ctx, ctx->top - nconsume);
	if (JS_IsException(r)) {
		dq_push(ctx, JS_GetException(q));
		return 1;
	}
	dq_push(ctx, r);
	return 0;
}

/* [func this args...] at top; returns 0 ok / 1 error, result pushed */
static int dq_call_common(duk_context *ctx, int nargs, bool have_this)
{
	JSContext *q = Q(ctx);
	struct dq_heap *h = ctx->h;
	int fi = ctx->top - nargs - (have_this ? 2 : 1);
	JSValue fn, th, r;
	JSValueConst *argv;
	int i;

	if (fi < ctx->bottom) {
		dq_push(ctx, JS_NewError(q));
		return 1;
	}
	dq_enter(ctx);
	fn = JS_DupValue(q, ctx->s[fi].v);
	th = have_this ? JS_DupValue(q, ctx->s[fi + 1].v) : JS_UNDEFINED;
	argv = alloca(sizeof(JSValue) * (nargs ? nargs : 1));
	for (i = 0; i < nargs; i++)
		argv[i] = ctx->s[ctx->top - nargs + i].v;
	h->depth++;
	r = JS_Call(q, fn, th, nargs, argv);
	h->depth--;
	JS_FreeValue(q, fn);
	JS_FreeValue(q, th);
	dq_settop_abs(ctx, fi);
	if (h->active != ctx)
		dq_enter(ctx);
	if (JS_IsException(r)) {
		dq_push(ctx, JS_GetException(q));
		dq_idle(h);
		return 1;
	}
	dq_push(ctx, r);
	dq_idle(h);
	return 0;
}

duk_int_t duk_pcall(duk_context *ctx, duk_idx_t nargs)
{
	return dq_call_common(ctx, nargs, false) ? DUK_EXEC_ERROR :
		DUK_EXEC_SUCCESS;
}

duk_int_t duk_pcall_method(duk_context *ctx, duk_idx_t nargs)
{
	return dq_call_common(ctx, nargs, true) ? DUK_EXEC_ERROR :
		DUK_EXEC_SUCCESS;
}

void duk_call(duk_context *ctx, duk_idx_t nargs)
{
	if (dq_call_common(ctx, nargs, false)) {
		JSValue e = JS_DupValue(Q(ctx), dq_get(ctx, -1));
		duk_pop(ctx);
		JS_Throw(Q(ctx), e);
		dq_rethrow(ctx);
		dq_push(ctx, JS_UNDEFINED);
	}
}

duk_int_t duk_safe_call(duk_context *ctx, duk_safe_call_function func,
		void *udata, duk_idx_t nargs, duk_idx_t nrets)
{
	volatile int base = ctx->top - nargs;
	volatile int old_bottom = ctx->bottom;
	jmp_buf *volatile old_catch = ctx->catcher;
	jmp_buf jb;
	int rc, i;
	volatile int err = 0;
	JSValue *volatile res = NULL;

	ctx->catcher = &jb;
	ctx->h->depth++;
	/* the function gets its own frame: index 0 is its first argument */
	ctx->bottom = base;
	if (setjmp(jb) == 0) {
		rc = func(ctx, udata);
		if (rc < 0) {
			dq_throw_code(ctx, rc, "error");
			err = 1;
		} else {
			if (rc > ctx->top - base)
				rc = ctx->top - base;
			res = alloca(sizeof(JSValue) * (nrets ? nrets : 1));
			for (i = 0; i < nrets; i++)
				res[i] = i < rc ?
					JS_DupValue(Q(ctx), ctx->s[ctx->top - rc + i].v) :
					JS_UNDEFINED;
		}
	} else {
		err = 1;
	}
	ctx->h->depth--;
	ctx->catcher = old_catch;
	dq_settop_abs(ctx, base);
	ctx->bottom = old_bottom;
	if (err) {
		dq_push(ctx, JS_GetException(Q(ctx)));
		for (i = 1; i < nrets; i++)
			dq_push(ctx, JS_UNDEFINED);
		return DUK_EXEC_ERROR;
	}
	for (i = 0; i < nrets; i++)
		dq_push(ctx, res[i]);
	return DUK_EXEC_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* errors */

duk_ret_t duk_qjs_error(duk_context *ctx, duk_errcode_t code,
		const char *fmt, ...)
{
	char msg[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	dq_throw_code(ctx, code, msg);
	if (ctx->catcher != NULL)
		longjmp(*ctx->catcher, 1);
	fprintf(stderr, "duk_qjs: fatal unprotected error: %s\n", msg);
	abort();
}

/* throw the value on the stack top */
duk_ret_t duk_qjs_throw_top(duk_context *ctx)
{
	JSValue e = JS_DupValue(Q(ctx), dq_get(ctx, -1));
	duk_pop(ctx);
	JS_Throw(Q(ctx), e);
	if (ctx->catcher != NULL)
		longjmp(*ctx->catcher, 1);
	fprintf(stderr, "duk_qjs: fatal unprotected throw\n");
	abort();
}

duk_idx_t duk_qjs_push_error_object(duk_context *ctx, duk_errcode_t code,
		const char *fmt, ...)
{
	char msg[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	dq_throw_code(ctx, code, msg);
	dq_push(ctx, JS_GetException(Q(ctx)));
	return ctx->top - 1 - ctx->bottom;
}

const char *duk_safe_to_lstring(duk_context *ctx, duk_idx_t idx,
		duk_size_t *out_len)
{
	int a = dq_abs(ctx, idx);
	JSValue v;
	size_t l = 0;
	if (a < 0) {
		if (out_len)
			*out_len = 0;
		return NULL;
	}
	if (JS_IsString(ctx->s[a].v)) {
		if (ctx->s[a].cs == NULL)
			ctx->s[a].cs = JS_ToCStringLen(Q(ctx), &ctx->s[a].cslen,
						       ctx->s[a].v);
	} else {
		struct dq_hidden *hd = NULL;
		if (JS_IsSymbol(ctx->s[a].v)) {
			JSAtom at = JS_ValueToAtom(Q(ctx), ctx->s[a].v);
			hd = dq_hidden_by_atom(ctx->h, at);
			JS_FreeAtom(Q(ctx), at);
		}
		if (hd != NULL) {
			/* hidden name: keep the symbol, hand back its name */
			if (out_len)
				*out_len = strlen(hd->name);
			return hd->name;
		}
		v = JS_ToString(Q(ctx), ctx->s[a].v);
		if (JS_IsException(v)) {
			JS_FreeValue(Q(ctx), JS_GetException(Q(ctx)));
			v = JS_NewString(Q(ctx), "Error");
		}
		dq_set(ctx, a, v);
		ctx->s[a].cs = JS_ToCStringLen(Q(ctx), &ctx->s[a].cslen, v);
	}
	l = ctx->s[a].cslen;
	if (out_len)
		*out_len = l;
	return ctx->s[a].cs ? ctx->s[a].cs : "";
}

const char *duk_safe_to_stacktrace(duk_context *ctx, duk_idx_t idx)
{
	int a = dq_abs(ctx, idx);
	JSContext *q = Q(ctx);
	if (a < 0)
		return "";
	if (JS_IsObject(ctx->s[a].v)) {
		JSValue st = JS_GetProperty(q, ctx->s[a].v, ctx->h->a_stack);
		const char *m = NULL, *s = NULL;
		JSValue ms = JS_ToString(q, ctx->s[a].v);
		char *buf;
		if (JS_IsException(st)) {
			JS_FreeValue(q, JS_GetException(q));
			st = JS_UNDEFINED;
		}
		if (JS_IsException(ms)) {
			JS_FreeValue(q, JS_GetException(q));
			ms = JS_NewString(q, "Error");
		}
		m = JS_ToCString(q, ms);
		if (JS_IsString(st))
			s = JS_ToCString(q, st);
		buf = malloc(strlen(m ? m : "") + strlen(s ? s : "") + 2);
		sprintf(buf, "%s\n%s", m ? m : "", s ? s : "");
		if (m) JS_FreeCString(q, m);
		if (s) JS_FreeCString(q, s);
		JS_FreeValue(q, ms);
		JS_FreeValue(q, st);
		dq_set(ctx, a, JS_NewString(q, buf));
		free(buf);
	}
	return duk_safe_to_lstring(ctx, idx, NULL);
}

void duk_push_context_dump(duk_context *ctx)
{
	duk_push_sprintf(ctx, "ctx: top=%d bottom=%d", ctx->top, ctx->bottom);
}

/* ------------------------------------------------------------------ */
/* stack */

duk_idx_t duk_get_top(duk_context *ctx)
{
	return ctx->top - ctx->bottom;
}

void duk_set_top(duk_context *ctx, duk_idx_t idx)
{
	dq_settop_abs(ctx, idx < 0 ? ctx->top + idx : ctx->bottom + idx);
}

duk_idx_t duk_normalize_index(duk_context *ctx, duk_idx_t idx)
{
	int a = dq_abs(ctx, idx);
	return a < 0 ? DUK_INVALID_INDEX : a - ctx->bottom;
}

void duk_pop(duk_context *ctx) { dq_settop_abs(ctx, ctx->top - 1); }
void duk_pop_2(duk_context *ctx) { dq_settop_abs(ctx, ctx->top - 2); }
void duk_pop_3(duk_context *ctx) { dq_settop_abs(ctx, ctx->top - 3); }
void duk_pop_n(duk_context *ctx, duk_idx_t n) { dq_settop_abs(ctx, ctx->top - n); }

void duk_dup(duk_context *ctx, duk_idx_t idx)
{
	dq_push(ctx, JS_DupValue(Q(ctx), dq_get(ctx, idx)));
}

void duk_dup_top(duk_context *ctx)
{
	duk_dup(ctx, -1);
}

void duk_insert(duk_context *ctx, duk_idx_t to_idx)
{
	int a = dq_abs(ctx, to_idx);
	struct dq_slot t;
	if (a < 0 || ctx->top < 1)
		return;
	t = ctx->s[ctx->top - 1];
	memmove(&ctx->s[a + 1], &ctx->s[a],
		(ctx->top - 1 - a) * sizeof(struct dq_slot));
	ctx->s[a] = t;
}

void duk_remove(duk_context *ctx, duk_idx_t idx)
{
	int a = dq_abs(ctx, idx);
	if (a < 0)
		return;
	dq_slot_clear(ctx, &ctx->s[a]);
	memmove(&ctx->s[a], &ctx->s[a + 1],
		(ctx->top - 1 - a) * sizeof(struct dq_slot));
	ctx->top--;
}

void duk_replace(duk_context *ctx, duk_idx_t to_idx)
{
	int a = dq_abs(ctx, to_idx);
	struct dq_slot t;
	if (a < 0 || ctx->top < 1)
		return;
	t = ctx->s[--ctx->top];
	if (a == ctx->top) {
		ctx->s[a] = t;
		ctx->top++;
		return;
	}
	dq_slot_clear(ctx, &ctx->s[a]);
	ctx->s[a] = t;
}

/* ------------------------------------------------------------------ */
/* push */

void duk_push_undefined(duk_context *ctx) { dq_push(ctx, JS_UNDEFINED); }
void duk_push_null(duk_context *ctx) { dq_push(ctx, JS_NULL); }
void duk_push_boolean(duk_context *ctx, duk_bool_t v)
{
	dq_push(ctx, JS_NewBool(Q(ctx), v != 0));
}
void duk_push_number(duk_context *ctx, duk_double_t v)
{
	dq_push(ctx, JS_NewNumber(Q(ctx), v));
}
void duk_push_int(duk_context *ctx, duk_int_t v)
{
	dq_push(ctx, JS_NewInt32(Q(ctx), v));
}
void duk_push_uint(duk_context *ctx, duk_uint_t v)
{
	dq_push(ctx, JS_NewUint32(Q(ctx), v));
}

const char *duk_push_lstring(duk_context *ctx, const char *str, duk_size_t len)
{
	if (str == NULL) {
		str = "";
		len = 0;
	}
	if (len > 0 && dq_is_hidden(str))
		dq_push(ctx, JS_DupValue(Q(ctx),
			dq_hidden(ctx->h, str, len)->sym));
	else
		dq_push(ctx, JS_NewStringLen(Q(ctx), str, len));
	return duk_safe_to_lstring(ctx, -1, NULL);
}

const char *duk_push_string(duk_context *ctx, const char *str)
{
	if (str == NULL) {
		dq_push(ctx, JS_NULL);
		return NULL;
	}
	return duk_push_lstring(ctx, str, strlen(str));
}

const char *duk_push_sprintf(duk_context *ctx, const char *fmt, ...)
{
	va_list ap;
	char buf[1024];
	char *b = buf;
	int n;
	va_start(ap, fmt);
	n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (n >= (int)sizeof(buf)) {
		b = malloc(n + 1);
		va_start(ap, fmt);
		vsnprintf(b, n + 1, fmt, ap);
		va_end(ap);
	}
	duk_push_lstring(ctx, b, n < 0 ? 0 : n);
	if (b != buf)
		free(b);
	return duk_safe_to_lstring(ctx, -1, NULL);
}

void duk_push_pointer(duk_context *ctx, void *p)
{
	dq_push(ctx, dq_ptr(p));
}

duk_idx_t duk_push_object(duk_context *ctx)
{
	dq_push(ctx, JS_NewObjectClass(Q(ctx), ctx->h->cls));
	return ctx->top - 1 - ctx->bottom;
}

/* an object with item(i) as its [i]; named: 1 also getNamedItem(name) as its
 * [name], 2 namedItem(name) */
duk_idx_t duk_qjs_push_collection(duk_context *ctx, int named)
{
	JSValue o = JS_NewObjectClass(Q(ctx), ctx->h->cls_coll);
	struct dq_obj *d = named != 0 ? dq_obj_of(ctx->h, o, true) : NULL;

	if (d != NULL)
		d->named = named;
	dq_push(ctx, o);
	return ctx->top - 1 - ctx->bottom;
}

duk_idx_t duk_push_array(duk_context *ctx)
{
	dq_push(ctx, JS_NewArray(Q(ctx)));
	return ctx->top - 1 - ctx->bottom;
}

void duk_push_this(duk_context *ctx)
{
	dq_push(ctx, JS_DupValue(Q(ctx), ctx->this_v));
}

duk_idx_t duk_push_c_function(duk_context *ctx, duk_c_function func,
		duk_idx_t nargs)
{
	JSValue data[2];
	JSValue fn;
	data[0] = dq_ptr((void *)func);
	data[1] = JS_NewInt32(Q(ctx), nargs);
	fn = JS_NewCFunctionData(Q(ctx), dq_tramp, nargs < 0 ? 0 : nargs, 0,
				 2, data);
	JS_DefinePropertyValue(Q(ctx), fn, ctx->h->a_cfn, dq_ptr((void *)func),
			       0);
	dq_push(ctx, fn);
	return ctx->top - 1 - ctx->bottom;
}

void *duk_qjs_push_buffer(duk_context *ctx, duk_size_t size, duk_bool_t dynamic)
{
	uint8_t *z = calloc(1, size ? size : 1);
	JSValue ab = JS_NewArrayBufferCopy(Q(ctx), z, size);
	size_t sz;
	(void)dynamic;
	free(z);
	dq_push(ctx, ab);
	return JS_GetArrayBuffer(Q(ctx), &sz, ab);
}

void duk_qjs_push_bytes(duk_context *ctx, const void *data, size_t len)
{
	dq_push(ctx, JS_NewArrayBufferCopy(Q(ctx), data, len));
}

const uint8_t *duk_qjs_get_bytes(duk_context *ctx, duk_idx_t idx, size_t *len)
{
	JSValue v = dq_get(ctx, idx);
	size_t off = 0, blen = 0, bpe = 0;
	uint8_t *p;
	JSValue ab;

	*len = 0;
	p = JS_GetArrayBuffer(Q(ctx), len, v);
	if (p != NULL)
		return p;
	JS_FreeValue(Q(ctx), JS_GetException(Q(ctx)));
	ab = JS_GetTypedArrayBuffer(Q(ctx), v, &off, &blen, &bpe);
	if (JS_IsException(ab)) {
		JS_FreeValue(Q(ctx), JS_GetException(Q(ctx)));
		*len = 0;
		return NULL;
	}
	p = JS_GetArrayBuffer(Q(ctx), len, ab);
	JS_FreeValue(Q(ctx), ab);  /* still referenced by the view */
	if (p == NULL) {
		*len = 0;
		return NULL;
	}
	*len = blen;
	return p + off;
}

void duk_push_buffer_object(duk_context *ctx, duk_idx_t idx_buffer,
		duk_size_t byte_offset, duk_size_t byte_length, duk_uint_t flags)
{
	JSValue argv[3];
	(void)flags;
	argv[0] = dq_get(ctx, idx_buffer);
	argv[1] = JS_NewUint32(Q(ctx), byte_offset);
	argv[2] = JS_NewUint32(Q(ctx), byte_length);
	dq_push(ctx, dq_check(ctx, JS_NewTypedArray(Q(ctx), 3, argv,
						    JS_TYPED_ARRAY_UINT8C)));
}

void duk_concat(duk_context *ctx, duk_idx_t count)
{
	size_t total = 0, l;
	int i;
	char *buf, *p;
	for (i = count; i > 0; i--) {
		duk_to_lstring(ctx, -i, &l);
		total += l;
	}
	buf = p = malloc(total + 1);
	for (i = count; i > 0; i--) {
		const char *s = duk_to_lstring(ctx, -i, &l);
		memcpy(p, s, l);
		p += l;
	}
	duk_pop_n(ctx, count);
	dq_push(ctx, JS_NewStringLen(Q(ctx), buf, total));
	free(buf);
}

/* ------------------------------------------------------------------ */
/* types */

duk_int_t duk_get_type(duk_context *ctx, duk_idx_t idx)
{
	int a = dq_abs(ctx, idx);
	JSValue v;
	if (a < 0)
		return DUK_TYPE_NONE;
	v = ctx->s[a].v;
	switch (JS_VALUE_GET_NORM_TAG(v)) {
	case JS_TAG_UNDEFINED: return DUK_TYPE_UNDEFINED;
	case JS_TAG_NULL: return DUK_TYPE_NULL;
	case JS_TAG_BOOL: return DUK_TYPE_BOOLEAN;
	case JS_TAG_INT:
	case JS_TAG_FLOAT64: return DUK_TYPE_NUMBER;
	case JS_TAG_STRING:
	case JS_TAG_SYMBOL: return DUK_TYPE_STRING;
	case JS_TAG_OBJECT: return DUK_TYPE_OBJECT;
	default: return DUK_TYPE_OBJECT;
	}
}

duk_bool_t duk_check_type(duk_context *ctx, duk_idx_t idx, duk_int_t type)
{
	return duk_get_type(ctx, idx) == type;
}

duk_bool_t duk_is_undefined(duk_context *ctx, duk_idx_t idx)
{
	return duk_get_type(ctx, idx) == DUK_TYPE_UNDEFINED;
}
duk_bool_t duk_is_null(duk_context *ctx, duk_idx_t idx)
{
	return duk_get_type(ctx, idx) == DUK_TYPE_NULL;
}
duk_bool_t duk_is_boolean(duk_context *ctx, duk_idx_t idx)
{
	return duk_get_type(ctx, idx) == DUK_TYPE_BOOLEAN;
}
duk_bool_t duk_is_number(duk_context *ctx, duk_idx_t idx)
{
	return duk_get_type(ctx, idx) == DUK_TYPE_NUMBER;
}
duk_bool_t duk_is_object(duk_context *ctx, duk_idx_t idx)
{
	int a = dq_abs(ctx, idx);
	return a >= 0 && JS_IsObject(ctx->s[a].v);
}
duk_bool_t duk_is_function(duk_context *ctx, duk_idx_t idx)
{
	int a = dq_abs(ctx, idx);
	return a >= 0 && JS_IsFunction(Q(ctx), ctx->s[a].v);
}
duk_bool_t duk_is_string(duk_context *ctx, duk_idx_t idx)
{
	return duk_get_type(ctx, idx) == DUK_TYPE_STRING;
}

duk_bool_t duk_strict_equals(duk_context *ctx, duk_idx_t a, duk_idx_t b)
{
	if (dq_abs(ctx, a) < 0 || dq_abs(ctx, b) < 0)
		return 0;
	return JS_IsStrictEqual(Q(ctx), dq_get(ctx, a), dq_get(ctx, b));
}

/* ------------------------------------------------------------------ */
/* get / require / to */

static double dq_num(JSValue v, bool *ok)
{
	int tag = JS_VALUE_GET_NORM_TAG(v);
	*ok = true;
	if (tag == JS_TAG_INT)
		return JS_VALUE_GET_INT(v);
	if (tag == JS_TAG_FLOAT64)
		return JS_VALUE_GET_FLOAT64(v);
	*ok = false;
	return 0;
}

static duk_int_t dq_clamp_int(double d)
{
	if (isnan(d)) return 0;
	if (d >= INT_MAX) return INT_MAX;
	if (d <= INT_MIN) return INT_MIN;
	return (duk_int_t)d;
}

static duk_uint_t dq_clamp_uint(double d)
{
	if (isnan(d) || d <= 0) return 0;
	if (d >= UINT_MAX) return UINT_MAX;
	return (duk_uint_t)d;
}

duk_bool_t duk_get_boolean(duk_context *ctx, duk_idx_t idx)
{
	JSValue v = dq_get(ctx, idx);
	return JS_VALUE_GET_NORM_TAG(v) == JS_TAG_BOOL && JS_VALUE_GET_BOOL(v);
}

duk_int_t duk_get_int(duk_context *ctx, duk_idx_t idx)
{
	bool ok;
	double d = dq_num(dq_get(ctx, idx), &ok);
	return ok ? dq_clamp_int(d) : 0;
}

duk_uint_t duk_get_uint(duk_context *ctx, duk_idx_t idx)
{
	bool ok;
	double d = dq_num(dq_get(ctx, idx), &ok);
	return ok ? dq_clamp_uint(d) : 0;
}

const char *duk_get_string(duk_context *ctx, duk_idx_t idx)
{
	if (duk_get_type(ctx, idx) != DUK_TYPE_STRING)
		return NULL;
	return duk_safe_to_lstring(ctx, idx, NULL);
}

void *duk_get_pointer(duk_context *ctx, duk_idx_t idx)
{
	return dq_val_ptr(dq_get(ctx, idx));
}

duk_size_t duk_get_length(duk_context *ctx, duk_idx_t idx)
{
	JSValue v = dq_get(ctx, idx);
	int64_t l = 0;
	if (JS_IsString(v)) {
		JSValue lv = JS_GetPropertyStr(Q(ctx), v, "length");
		int32_t i = 0;
		JS_ToInt32(Q(ctx), &i, lv);
		JS_FreeValue(Q(ctx), lv);
		return i;
	}
	if (!JS_IsObject(v))
		return 0;
	if (JS_GetLength(Q(ctx), v, &l) < 0) {
		JS_FreeValue(Q(ctx), JS_GetException(Q(ctx)));
		return 0;
	}
	return l < 0 ? 0 : (duk_size_t)l;
}

duk_bool_t duk_require_boolean(duk_context *ctx, duk_idx_t idx)
{
	if (duk_get_type(ctx, idx) != DUK_TYPE_BOOLEAN)
		duk_qjs_error(ctx, DUK_ERR_TYPE_ERROR, "boolean required");
	return duk_get_boolean(ctx, idx);
}

duk_int_t duk_require_int(duk_context *ctx, duk_idx_t idx)
{
	if (duk_get_type(ctx, idx) != DUK_TYPE_NUMBER)
		duk_qjs_error(ctx, DUK_ERR_TYPE_ERROR, "number required");
	return duk_get_int(ctx, idx);
}

duk_double_t duk_require_number(duk_context *ctx, duk_idx_t idx)
{
	bool ok;
	double d = dq_num(dq_get(ctx, idx), &ok);
	if (!ok)
		duk_qjs_error(ctx, DUK_ERR_TYPE_ERROR, "number required");
	return d;
}

const char *duk_require_lstring(duk_context *ctx, duk_idx_t idx,
		duk_size_t *out_len)
{
	if (duk_get_type(ctx, idx) != DUK_TYPE_STRING)
		duk_qjs_error(ctx, DUK_ERR_TYPE_ERROR, "string required");
	return duk_safe_to_lstring(ctx, idx, out_len);
}

const char *duk_require_string(duk_context *ctx, duk_idx_t idx)
{
	return duk_require_lstring(ctx, idx, NULL);
}

duk_bool_t duk_opt_boolean(duk_context *ctx, duk_idx_t idx, duk_bool_t def)
{
	int t = duk_get_type(ctx, idx);
	if (t == DUK_TYPE_NONE || t == DUK_TYPE_UNDEFINED)
		return def;
	return duk_require_boolean(ctx, idx);
}

duk_bool_t duk_to_boolean(duk_context *ctx, duk_idx_t idx)
{
	int a = dq_abs(ctx, idx);
	int b;
	if (a < 0)
		return 0;
	b = JS_ToBool(Q(ctx), ctx->s[a].v);
	if (b < 0) {
		JS_FreeValue(Q(ctx), JS_GetException(Q(ctx)));
		b = 0;
	}
	dq_set(ctx, a, JS_NewBool(Q(ctx), b));
	return b;
}

static double dq_to_number(duk_context *ctx, int a)
{
	double d = 0;
	if (JS_ToFloat64(Q(ctx), &d, ctx->s[a].v) < 0)
		dq_rethrow(ctx);
	return d;
}

duk_double_t duk_to_number(duk_context *ctx, duk_idx_t idx)
{
	int a = dq_abs(ctx, idx);
	double d;
	if (a < 0)
		return 0;
	d = dq_to_number(ctx, a);
	dq_set(ctx, a, JS_NewFloat64(Q(ctx), d));
	return d;
}

duk_int_t duk_to_int(duk_context *ctx, duk_idx_t idx)
{
	int a = dq_abs(ctx, idx);
	duk_int_t r;
	if (a < 0)
		return 0;
	r = dq_clamp_int(trunc(dq_to_number(ctx, a)));
	dq_set(ctx, a, JS_NewInt32(Q(ctx), r));
	return r;
}

duk_uint_t duk_to_uint(duk_context *ctx, duk_idx_t idx)
{
	int a = dq_abs(ctx, idx);
	duk_uint_t r;
	if (a < 0)
		return 0;
	r = dq_clamp_uint(trunc(dq_to_number(ctx, a)));
	dq_set(ctx, a, JS_NewUint32(Q(ctx), r));
	return r;
}

duk_uint32_t duk_to_uint32(duk_context *ctx, duk_idx_t idx)
{
	int a = dq_abs(ctx, idx);
	uint32_t r = 0;
	if (a < 0)
		return 0;
	if (JS_ToUint32(Q(ctx), &r, ctx->s[a].v) < 0)
		dq_rethrow(ctx);
	dq_set(ctx, a, JS_NewUint32(Q(ctx), r));
	return r;
}

const char *duk_to_lstring(duk_context *ctx, duk_idx_t idx, duk_size_t *out_len)
{
	int a = dq_abs(ctx, idx);
	if (a < 0) {
		if (out_len)
			*out_len = 0;
		return "";
	}
	if (!JS_IsString(ctx->s[a].v) && !JS_IsSymbol(ctx->s[a].v)) {
		JSValue v = JS_ToString(Q(ctx), ctx->s[a].v);
		if (JS_IsException(v)) {
			dq_rethrow(ctx);
			v = JS_NewString(Q(ctx), "");
		}
		dq_set(ctx, a, v);
	}
	return duk_safe_to_lstring(ctx, idx, out_len);
}

const char *duk_to_string(duk_context *ctx, duk_idx_t idx)
{
	return duk_to_lstring(ctx, idx, NULL);
}

/* ------------------------------------------------------------------ */
/* properties */

static JSValue dq_obj(duk_context *ctx, duk_idx_t idx)
{
	JSValue o = dq_get(ctx, idx);
	if (!JS_IsObject(o)) {
		JS_ThrowTypeError(Q(ctx), "not an object");
		dq_rethrow(ctx);
	}
	return o;
}

static duk_bool_t dq_get_atom(duk_context *ctx, duk_idx_t obj_idx, JSAtom a)
{
	JSValue o = dq_get(ctx, obj_idx);
	JSValue v;
	if (JS_IsUndefined(o) || JS_IsNull(o)) {
		JS_ThrowTypeError(Q(ctx), "cannot read property of %s",
				  JS_IsNull(o) ? "null" : "undefined");
		dq_rethrow(ctx);
		dq_push(ctx, JS_UNDEFINED);
		return 0;
	}
	v = dq_check(ctx, JS_GetProperty(Q(ctx), o, a));
	dq_push(ctx, v);
	return !JS_IsUndefined(v);
}

/* A binding's C function gets the name of the property it is installed
 * as, like the platform's functions in browsers ("fetch", "get
 * userAgent"): Function.prototype.toString and .name show it */
static void dq_name_fn(duk_context *ctx, JSValueConst f, JSAtom a,
		const char *pre)
{
	JSContext *q = Q(ctx);
	JSValue v;
	const char *ks;
	bool named = true;
	char buf[96];

	if (!JS_IsFunction(q, f))
		return;
	v = JS_GetProperty(q, f, ctx->h->a_cfn);
	if (JS_IsUndefined(v) || JS_IsException(v)) {
		if (JS_IsException(v))
			JS_FreeValue(q, JS_GetException(q));
		return;
	}
	JS_FreeValue(q, v);
	v = JS_GetPropertyStr(q, f, "name");
	if (JS_IsString(v)) {
		const char *n = JS_ToCString(q, v);
		named = n != NULL && n[0] != 0;
		if (n) JS_FreeCString(q, n);
	} else {
		named = false;
		if (JS_IsException(v))
			JS_FreeValue(q, JS_GetException(q));
	}
	JS_FreeValue(q, v);
	if (named)
		return;
	ks = JS_AtomToCString(q, a);
	if (ks == NULL) {
		JS_FreeValue(q, JS_GetException(q));
		return;
	}
	snprintf(buf, sizeof buf, "%s%s", pre, ks);
	JS_FreeCString(q, ks);
	JS_DefinePropertyValueStr(q, f, "name", JS_NewString(q, buf),
				  JS_PROP_CONFIGURABLE);
}

static void dq_put_atom(duk_context *ctx, JSValue o, JSAtom a, JSValue val)
{
	dq_name_fn(ctx, val, a, "");
	dq_note_put(ctx, o, a, val);
	dq_check_int(ctx, JS_SetProperty(Q(ctx), o, a, JS_DupValue(Q(ctx), val)));
}

duk_bool_t duk_get_prop(duk_context *ctx, duk_idx_t obj_idx)
{
	int oa = dq_abs(ctx, obj_idx);
	JSAtom a = JS_ValueToAtom(Q(ctx), dq_get(ctx, -1));
	duk_bool_t r;
	if (a == JS_ATOM_NULL)
		dq_rethrow(ctx);
	duk_pop(ctx);
	r = dq_get_atom(ctx, oa - ctx->bottom, a);
	JS_FreeAtom(Q(ctx), a);
	return r;
}

duk_bool_t duk_get_prop_string(duk_context *ctx, duk_idx_t obj_idx,
		const char *key)
{
	struct dq_heap *h = ctx->h;
	bool own;
	JSAtom a = dq_katom(ctx, key, &own);
	duk_bool_t r;

	if (a == h->a_private) {
		/* kept beside the object: nothing to look up */
		struct dq_obj *o = dq_obj_of(h, dq_get(ctx, obj_idx), false);
		if (o != NULL && o->have_priv) {
			dq_push(ctx, dq_ptr(o->priv));
			return 1;
		}
	}
	if (a == h->a_handlers[0] || a == h->a_handlers[1])
		obj_idx = dq_abs(ctx, obj_idx) - ctx->bottom;
	r = dq_get_atom(ctx, obj_idx, a);
	if (!r && (a == h->a_handlers[0] || a == h->a_handlers[1]) &&
	    dq_obj_of(h, dq_get(ctx, obj_idx), false) != NULL) {
		/* its map of event handlers: few nodes ever need one */
		duk_pop(ctx);
		duk_push_object(ctx);
		duk_dup(ctx, -1);
		duk_put_prop_string(ctx, obj_idx, key);
	}
	if (own)
		JS_FreeAtom(Q(ctx), a);
	return r;
}

duk_bool_t duk_get_prop_index(duk_context *ctx, duk_idx_t obj_idx,
		duk_uarridx_t arr_idx)
{
	JSAtom a = JS_NewAtomUInt32(Q(ctx), arr_idx);
	duk_bool_t r = dq_get_atom(ctx, obj_idx, a);
	JS_FreeAtom(Q(ctx), a);
	return r;
}

duk_bool_t duk_put_prop(duk_context *ctx, duk_idx_t obj_idx)
{
	JSValue o = dq_obj(ctx, obj_idx);
	JSAtom a = JS_ValueToAtom(Q(ctx), dq_get(ctx, -2));
	if (a == JS_ATOM_NULL)
		dq_rethrow(ctx);
	dq_put_atom(ctx, o, a, dq_get(ctx, -1));
	JS_FreeAtom(Q(ctx), a);
	duk_pop_2(ctx);
	return 1;
}

duk_bool_t duk_put_prop_string(duk_context *ctx, duk_idx_t obj_idx,
		const char *key)
{
	JSValue o = dq_obj(ctx, obj_idx);
	bool own;
	JSAtom a = dq_katom(ctx, key, &own);
	dq_put_atom(ctx, o, a, dq_get(ctx, -1));
	if (own)
		JS_FreeAtom(Q(ctx), a);
	duk_pop(ctx);
	return 1;
}

duk_bool_t duk_put_prop_index(duk_context *ctx, duk_idx_t obj_idx,
		duk_uarridx_t arr_idx)
{
	JSValue o = dq_obj(ctx, obj_idx);
	dq_check_int(ctx, JS_SetPropertyUint32(Q(ctx), o, arr_idx,
			JS_DupValue(Q(ctx), dq_get(ctx, -1))));
	duk_pop(ctx);
	return 1;
}

static duk_bool_t dq_del_atom(duk_context *ctx, duk_idx_t obj_idx, JSAtom a)
{
	JSValue o = dq_obj(ctx, obj_idx);
	int r = JS_DeleteProperty(Q(ctx), o, a, 0);
	if (r < 0)
		dq_rethrow(ctx);
	return r > 0;
}

duk_bool_t duk_del_prop(duk_context *ctx, duk_idx_t obj_idx)
{
	int oa = dq_abs(ctx, obj_idx);
	JSAtom a = JS_ValueToAtom(Q(ctx), dq_get(ctx, -1));
	duk_bool_t r;
	duk_pop(ctx);
	r = dq_del_atom(ctx, oa - ctx->bottom, a);
	JS_FreeAtom(Q(ctx), a);
	return r;
}

duk_bool_t duk_del_prop_string(duk_context *ctx, duk_idx_t obj_idx,
		const char *key)
{
	bool own;
	JSAtom a = dq_katom(ctx, key, &own);
	duk_bool_t r = dq_del_atom(ctx, obj_idx, a);
	if (own)
		JS_FreeAtom(Q(ctx), a);
	return r;
}

duk_bool_t duk_del_prop_index(duk_context *ctx, duk_idx_t obj_idx,
		duk_uarridx_t arr_idx)
{
	JSAtom a = JS_NewAtomUInt32(Q(ctx), arr_idx);
	duk_bool_t r = dq_del_atom(ctx, obj_idx, a);
	JS_FreeAtom(Q(ctx), a);
	return r;
}

duk_bool_t duk_has_prop(duk_context *ctx, duk_idx_t obj_idx)
{
	int oa = dq_abs(ctx, obj_idx);
	JSAtom a = JS_ValueToAtom(Q(ctx), dq_get(ctx, -1));
	int r;
	JSValue o;
	duk_pop(ctx);
	o = dq_obj(ctx, oa - ctx->bottom);
	r = JS_HasProperty(Q(ctx), o, a);
	JS_FreeAtom(Q(ctx), a);
	if (r < 0)
		dq_rethrow(ctx);
	return r > 0;
}

duk_bool_t duk_get_global_string(duk_context *ctx, const char *key)
{
	duk_bool_t r;
	duk_push_global_object(ctx);
	r = duk_get_prop_string(ctx, -1, key);
	duk_remove(ctx, -2);
	return r;
}

duk_bool_t duk_put_global_string(duk_context *ctx, const char *key)
{
	duk_push_global_object(ctx);
	duk_insert(ctx, -2);
	duk_put_prop_string(ctx, -2, key);
	duk_pop(ctx);
	return 1;
}

void duk_def_prop(duk_context *ctx, duk_idx_t obj_idx, duk_uint_t flags)
{
	int oa = dq_abs(ctx, obj_idx);
	int n = 1 + !!(flags & DUK_DEFPROP_HAVE_VALUE) +
		!!(flags & DUK_DEFPROP_HAVE_GETTER) +
		!!(flags & DUK_DEFPROP_HAVE_SETTER);
	int k = ctx->top - n, i = k + 1;
	JSValue val = JS_UNDEFINED, get = JS_UNDEFINED, set = JS_UNDEFINED;
	JSAtom a;
	int qf = JS_PROP_THROW;
	JSValue o;

	if (oa < 0 || k < ctx->bottom)
		return;
	o = ctx->s[oa].v;
	if (flags & DUK_DEFPROP_HAVE_VALUE) { val = ctx->s[i++].v; qf |= JS_PROP_HAS_VALUE; }
	if (flags & DUK_DEFPROP_HAVE_GETTER) { get = ctx->s[i++].v; qf |= JS_PROP_HAS_GET; }
	if (flags & DUK_DEFPROP_HAVE_SETTER) { set = ctx->s[i++].v; qf |= JS_PROP_HAS_SET; }
	if (flags & DUK_DEFPROP_HAVE_WRITABLE) {
		qf |= JS_PROP_HAS_WRITABLE;
		if (flags & DUK_DEFPROP_WRITABLE) qf |= JS_PROP_WRITABLE;
	}
	if (flags & DUK_DEFPROP_HAVE_ENUMERABLE) {
		qf |= JS_PROP_HAS_ENUMERABLE;
		if (flags & DUK_DEFPROP_ENUMERABLE) qf |= JS_PROP_ENUMERABLE;
	}
	/* always configurable: lets modern.js replace binding stubs that
	 * NetSurf declares but does not implement */
	qf |= JS_PROP_HAS_CONFIGURABLE | JS_PROP_CONFIGURABLE;
	a = JS_ValueToAtom(Q(ctx), ctx->s[k].v);
	if (flags & DUK_DEFPROP_HAVE_VALUE)
		dq_name_fn(ctx, val, a, "");
	if (flags & DUK_DEFPROP_HAVE_GETTER)
		dq_name_fn(ctx, get, a, "get ");
	if (flags & DUK_DEFPROP_HAVE_SETTER)
		dq_name_fn(ctx, set, a, "set ");
	if (flags & DUK_DEFPROP_HAVE_VALUE)
		dq_note_put(ctx, o, a, val);
	i = JS_DefineProperty(Q(ctx), o, a, val, get, set, qf);
	JS_FreeAtom(Q(ctx), a);
	dq_settop_abs(ctx, k);
	if (i < 0)
		dq_rethrow(ctx);
}

void duk_get_prototype(duk_context *ctx, duk_idx_t idx)
{
	JSValue p = JS_GetPrototype(Q(ctx), dq_get(ctx, idx));
	/* the end of the chain is undefined in Duktape's interface, and what
	 * walks up it (dukky_instanceof) looks for that: with null it never
	 * ended for an object that is not what it was asked about */
	if (JS_IsNull(p))
		p = JS_UNDEFINED;
	dq_push(ctx, dq_check(ctx, p));
}

void duk_set_prototype(duk_context *ctx, duk_idx_t idx)
{
	JSValue o = dq_obj(ctx, idx);
	struct dq_obj *d;
	dq_check_int(ctx, JS_SetPrototype(Q(ctx), o, dq_get(ctx, -1)));
	duk_pop(ctx);
	d = dq_obj_of(ctx->h, o, false);
	if (d != NULL && d->have_priv)
		d->fin = dq_find_fin(ctx->h, o);
}

void duk_set_finalizer(duk_context *ctx, duk_idx_t idx)
{
	JSValue o = dq_obj(ctx, idx);
	JSValue f = dq_get(ctx, -1);
	JSValue p = JS_GetProperty(Q(ctx), f, ctx->h->a_cfn);
	JS_DefinePropertyValue(Q(ctx), o, ctx->h->a_fin, p,
			       JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE);
	duk_pop(ctx);
}

/* microtask batching: while deferred, calls that return to the top level
 * leave promise jobs queued; duk_qjs_run_jobs drains them later */
void duk_qjs_defer_jobs(duk_context *ctx, int delta)
{
	ctx->h->defer += delta;
}

int duk_qjs_jobs_pending(duk_context *ctx)
{
	return ctx->h->depth == 0 && JS_IsJobPending(ctx->h->rt);
}

duk_context *duk_qjs_root(duk_context *ctx)
{
	return ctx->h->root;
}

void duk_qjs_run_jobs(duk_context *ctx)
{
	if (ctx->h->defer == 0)
		dq_idle(ctx->h);
}
