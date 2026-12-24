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
 * WebAssembly for page scripts: wasm3 (an interpreter) under QuickJS.
 *
 * What is here is the least the WebAssembly namespace in modern.js needs
 * (window.__nswasm, which it takes away).  An instance is one opaque handle
 * with a wasm3 runtime of its own; functions, tables, memories and globals
 * are named by their index in it.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <quickjs/quickjs.h>
#include <wasm3/wasm3.h>
#include <wasm3/m3_env.h>
#include <wasm3/m3_compile.h>
#include <wasm3/m3_validate.h>

#include "javascript/duktape/ns_wasm.h"

#define WASM_STACK (1024 * 1024)
/* the tablet has 1 GB and closes apps that take too much of it */
#define WASM_MEM_MAX (256u * 1024 * 1024)
#define WASM_TABLE_MAX 1000000
#define WASM_MEMS 4
#define WASM_ARGS 64

struct wasm_import {
	struct wasm_inst *in;
	unsigned int idx;
};

struct wasm_inst {
	int refs;	/* the handle, and each ArrayBuffer over its memory */
	int busy;	/* calls running */
	JSContext *q;	/* the page (realm) of the call running */
	IM3Runtime rt;
	IM3Module m;
	uint8_t *bytes;
	struct wasm_import *imp;
	JSValue fns;	/* array: the imported functions */
	JSValue hooks;	/* array: [error(text), ref(value), value(ref)] */
	JSValue buf[WASM_MEMS];
	uint8_t *bufp[WASM_MEMS];
	size_t bufl[WASM_MEMS];
};

static IM3Environment wasm_env;
static JSClassID wasm_class;
static JSRuntime *wasm_rt;	/* whose script runs (m3_Yield) */
static const char wasm_js_threw[] = "a script threw";
static const char wasm_stopped[] = "interrupted";

/* wasm3 asks now and then whether to go on */
M3Result m3_Yield(void)
{
	/* (the callers count: this is not asked in every call) */
	if (wasm_rt == NULL)
		return m3Err_none;
	return duk_qjs_poll(wasm_rt) ? wasm_stopped : m3Err_none;
}

static void wasm_unref(struct wasm_inst *in)
{
	if (--in->refs > 0)
		return;
	if (in->rt != NULL)
		m3_FreeRuntime(in->rt);
	free(in->imp);
	free(in->bytes);
	free(in);
}

static void wasm_finalizer(JSRuntime *rt, JSValueConst v)
{
	struct wasm_inst *in = JS_GetOpaque(v, wasm_class);
	int i;
	if (in == NULL)
		return;
	JS_FreeValueRT(rt, in->fns);
	JS_FreeValueRT(rt, in->hooks);
	for (i = 0; i < WASM_MEMS; i++)
		JS_FreeValueRT(rt, in->buf[i]);
	wasm_unref(in);
}

static void wasm_mark(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mark)
{
	struct wasm_inst *in = JS_GetOpaque(v, wasm_class);
	int i;
	if (in == NULL)
		return;
	JS_MarkValue(rt, in->fns, mark);
	JS_MarkValue(rt, in->hooks, mark);
	for (i = 0; i < WASM_MEMS; i++)
		JS_MarkValue(rt, in->buf[i], mark);
}

static void wasm_buf_free(JSRuntime *rt, void *opaque, void *ptr)
{
	(void)rt;
	/* called at the detaching, and again (without data) at the end */
	if (ptr != NULL)
		wasm_unref(opaque);
}

static uint8_t *wasm_mem(struct wasm_inst *in, unsigned int i, size_t *len)
{
	M3MemoryHeader *h;
	*len = 0;
	if (i >= in->m->numMemories || (h = in->m->memories[i]->mallocated) == NULL)
		return NULL;
	*len = h->length;
	return m3MemData(h);
}

/* scripts are about to run: buffers over a memory that grew are dead */
static void wasm_sync(JSContext *q, struct wasm_inst *in)
{
	int i;
	for (i = 0; i < WASM_MEMS; i++) {
		size_t l;
		if (JS_IsUndefined(in->buf[i]))
			continue;
		if (wasm_mem(in, i, &l) != in->bufp[i] || l != in->bufl[i]) {
			JSValue b = in->buf[i];
			in->buf[i] = JS_UNDEFINED;
			JS_DetachArrayBuffer(q, b);
			JS_FreeValue(q, b);
		}
	}
}

static JSValue wasm_hook(JSContext *q, struct wasm_inst *in, int which, JSValueConst arg)
{
	JSValue f = JS_GetPropertyUint32(q, in->hooks, which), r;
	r = JS_Call(q, f, JS_UNDEFINED, 1, &arg);
	JS_FreeValue(q, f);
	return r;
}

/* throws what a call into the module ended with */
static JSValue wasm_throw(JSContext *q, struct wasm_inst *in, M3Result err)
{
	JSValue s, e;
	if (err == wasm_js_threw)
		return JS_EXCEPTION;	/* it is pending */
	if (err == wasm_stopped) {
		JS_ThrowInternalError(q, "interrupted");
		e = JS_GetException(q);
		JS_SetUncatchableError(q, e);
		return JS_Throw(q, e);
	}
	if (strncmp(err, "[trap] ", 7) == 0)
		err += 7;
	s = JS_NewString(q, err);
	e = wasm_hook(q, in, 0, s);
	JS_FreeValue(q, s);
	return JS_IsException(e) ? e : JS_Throw(q, e);
}

/* ToWebAssemblyValue; false: a script error is pending */
static bool wasm_from_js(JSContext *q, struct wasm_inst *in, int type, JSValueConst v, uint64_t *out)
{
	double d;
	int32_t i;
	int64_t l;
	*out = 0;
	switch (type) {
	case c_m3Type_i32:
		if (JS_ToInt32(q, &i, v))
			return false;
		memcpy(out, &i, sizeof i);
		return true;
	case c_m3Type_i64:
		if (JS_ToBigInt64(q, &l, v))
			return false;
		memcpy(out, &l, sizeof l);
		return true;
	case c_m3Type_f32: {
		float f;
		if (JS_ToFloat64(q, &d, v))
			return false;
		f = (float)d;
		memcpy(out, &f, sizeof f);
		return true;
	}
	case c_m3Type_f64:
		if (JS_ToFloat64(q, &d, v))
			return false;
		memcpy(out, &d, sizeof d);
		return true;
	case c_m3Type_externref:
	case c_m3Type_funcref: {
		/* the hook names an outside value by a number; a function of
		 * this module by its index, as [index] */
		JSValue r;
		uintptr_t p = 0;
		uint32_t n = 0;
		if (JS_IsNull(v))
			return true;
		r = wasm_hook(q, in, type == c_m3Type_externref ? 1 : 3, v);
		if (JS_IsException(r) || JS_ToUint32(q, &n, r)) {
			JS_FreeValue(q, r);
			return false;
		}
		JS_FreeValue(q, r);
		if (type == c_m3Type_externref)
			p = n;
		else if (n < in->m->numFunctions)
			p = (uintptr_t)&in->m->functions[n];
		memcpy(out, &p, sizeof p);
		return true;
	}
	default:
		JS_ThrowTypeError(q, "a value of this WebAssembly type cannot come from a script");
		return false;
	}
}

static JSValue wasm_to_js(JSContext *q, struct wasm_inst *in, int type, const void *p)
{
	switch (type) {
	case c_m3Type_i32: {
		int32_t i;
		memcpy(&i, p, sizeof i);
		return JS_NewInt32(q, i);
	}
	case c_m3Type_i64: {
		int64_t l;
		memcpy(&l, p, sizeof l);
		return JS_NewBigInt64(q, l);
	}
	case c_m3Type_f32: {
		float f;
		memcpy(&f, p, sizeof f);
		return JS_NewNumber(q, f);
	}
	case c_m3Type_f64: {
		double d;
		memcpy(&d, p, sizeof d);
		return JS_NewNumber(q, d);
	}
	case c_m3Type_externref:
	case c_m3Type_funcref: {
		uintptr_t r;
		memcpy(&r, p, sizeof r);
		if (r == 0)
			return JS_NULL;
		if (type == c_m3Type_funcref) {
			IM3Function f = (IM3Function)r;
			return wasm_hook(q, in, 4, JS_NewInt32(q, f - in->m->functions));
		}
		return wasm_hook(q, in, 2, JS_NewUint32(q, (uint32_t)r));
	}
	default:
		return JS_ThrowTypeError(q, "a value of this WebAssembly type cannot go to a script");
	}
}

/* the module calls an imported function */
static const void *wasm_host_call(IM3Runtime rt, IM3ImportContext c, uint64_t *sp, void *mem)
{
	const struct wasm_import *im = c->userdata;
	struct wasm_inst *in = im->in;
	JSContext *q = in->q;
	IM3FuncType t = c->function->funcType;
	JSValue argv[WASM_ARGS], f, r;
	unsigned int i, n = t->numArgs, nr = t->numRets;
	bool ok = true;

	(void)rt;
	(void)mem;
	if (n > WASM_ARGS)
		return "too many arguments";
	wasm_sync(q, in);
	for (i = 0; i < n; i++) {
		argv[i] = wasm_to_js(q, in, t->types[nr + i], sp + nr + i);
		if (JS_IsException(argv[i]))
			ok = false;
	}
	r = JS_EXCEPTION;
	if (ok) {
		f = JS_GetPropertyUint32(q, in->fns, im->idx);
		r = JS_Call(q, f, JS_UNDEFINED, n, (JSValueConst *)argv);
		JS_FreeValue(q, f);
	}
	for (i = 0; i < n; i++)
		JS_FreeValue(q, argv[i]);
	if (JS_IsException(r))
		return wasm_js_threw;
	if (nr == 1) {
		ok = wasm_from_js(q, in, t->types[0], r, sp);
	} else {
		for (i = 0; ok && i < nr; i++) {
			JSValue e = JS_GetPropertyUint32(q, r, i);
			ok = !JS_IsException(e) &&
				wasm_from_js(q, in, t->types[i], e, sp + i);
			JS_FreeValue(q, e);
		}
	}
	JS_FreeValue(q, r);
	return ok ? m3Err_none : wasm_js_threw;
}

static struct wasm_inst *wasm_get(JSContext *q, JSValueConst v)
{
	return JS_GetOpaque2(q, v, wasm_class);
}

/* runs a function of the module (magic: its index) */
static JSValue wasm_call(JSContext *q, JSValueConst self, int argc, JSValueConst *argv,
		int idx, JSValueConst *data)
{
	struct wasm_inst *in = wasm_get(q, data[0]);
	uint64_t vals[WASM_ARGS];
	const void *ptrs[WASM_ARGS];
	JSContext *oldq;
	JSRuntime *oldrt;
	JSValue ret = JS_UNDEFINED, keep;
	IM3Function f;
	IM3FuncType t;
	M3Result err = m3Err_none;
	unsigned int i;

	(void)self;
	if (in == NULL)
		return JS_EXCEPTION;
	f = &in->m->functions[idx];
	t = f->funcType;
	if (t->numArgs > WASM_ARGS || t->numRets > WASM_ARGS)
		return JS_ThrowRangeError(q, "too many arguments or results");
	for (i = 0; i < t->numArgs; i++) {
		ptrs[i] = &vals[i];
		if (!wasm_from_js(q, in, t->types[t->numRets + i],
				(int)i < argc ? argv[i] : JS_UNDEFINED, &vals[i]))
			return JS_EXCEPTION;
	}
	keep = JS_DupValue(q, data[0]);
	oldq = in->q;
	oldrt = wasm_rt;
	in->q = q;
	wasm_rt = JS_GetRuntime(q);
	in->busy++;
	if (f->compiled == NULL)
		err = CompileFunction(f);
	if (err == m3Err_none)
		err = m3_Call(f, t->numArgs, ptrs);
	if (err == m3Err_none && t->numRets > 0) {
		for (i = 0; i < t->numRets; i++)
			ptrs[i] = &vals[i];
		err = m3_GetResults(f, t->numRets, ptrs);
	}
	in->busy--;
	wasm_rt = oldrt;
	in->q = oldq;
	wasm_sync(q, in);
	if (err != m3Err_none) {
		ret = wasm_throw(q, in, err);
	} else if (t->numRets == 1) {
		ret = wasm_to_js(q, in, t->types[0], &vals[0]);
	} else if (t->numRets > 1) {
		ret = JS_NewArray(q);
		for (i = 0; i < t->numRets; i++)
			JS_SetPropertyUint32(q, ret, i, wasm_to_js(q, in, t->types[i], &vals[i]));
	}
	JS_FreeValue(q, keep);
	return ret;
}

static const char *const wasm_types[] = { "", "i32", "i64", "f32", "f64", "v128", "funcref", "externref", "exnref" };

static JSValue wasm_type_name(JSContext *q, int t)
{
	return JS_NewString(q, t > 0 && t < 9 ? wasm_types[t] : "ref");
}

static void wasm_put(JSContext *q, JSValue a, uint32_t i, JSValue v)
{
	JS_SetPropertyUint32(q, a, i, v);
}

/* [kind, module, name, index, detail...] for an import */
static void wasm_put_import(JSContext *q, JSValue list, uint32_t *n, int kind,
		const M3ImportInfo *im, uint32_t idx, JSValue detail)
{
	JSValue e = JS_NewArray(q);
	wasm_put(q, e, 0, JS_NewInt32(q, kind));
	wasm_put(q, e, 1, JS_NewString(q, im->moduleUtf8 ? im->moduleUtf8 : ""));
	wasm_put(q, e, 2, JS_NewString(q, im->fieldUtf8 ? im->fieldUtf8 : ""));
	wasm_put(q, e, 3, JS_NewUint32(q, idx));
	wasm_put(q, e, 4, detail);
	wasm_put(q, list, (*n)++, e);
}

/* bytes of an ArrayBuffer or a view */
static uint8_t *wasm_bytes(JSContext *q, JSValueConst v, size_t *len)
{
	size_t off = 0, l = 0, bl = 0, bpe;
	JSValue b;
	uint8_t *p = JS_GetArrayBuffer(q, len, v);
	if (p != NULL)
		return p;
	JS_FreeValue(q, JS_GetException(q));
	b = JS_GetTypedArrayBuffer(q, v, &off, &l, &bpe);
	if (JS_IsException(b))
		return NULL;
	p = JS_GetArrayBuffer(q, &bl, b);
	JS_FreeValue(q, b);
	if (p == NULL || off + l > bl)
		return NULL;
	*len = l;
	return p + off;
}

/* parse(bytes): [imports, exports], or the reason it is no module */
static JSValue wasm_parse(JSContext *q, JSValueConst self, int argc, JSValueConst *argv)
{
	size_t len = 0;
	uint8_t *p = wasm_bytes(q, argv[0], &len), *copy;
	IM3Module m = NULL;
	M3Result err;
	JSValue ret, im, ex;
	uint32_t i, n = 0;

	(void)self;
	(void)argc;
	if (p == NULL && len == 0) {
		JS_FreeValue(q, JS_GetException(q));
		return JS_NewString(q, "no bytes");
	}
	if (wasm_env == NULL && (wasm_env = m3_NewEnvironment()) == NULL)
		return JS_ThrowOutOfMemory(q);
	copy = malloc(len ? len : 1);
	if (copy == NULL)
		return JS_ThrowOutOfMemory(q);
	memcpy(copy, p, len);
	err = m3_ParseModule(wasm_env, &m, copy, len);
	if (err != m3Err_none) {
		free(copy);
		return JS_NewString(q, err);
	}
	im = JS_NewArray(q);
	for (i = 0; i < m->numFuncImports; i++)
		wasm_put_import(q, im, &n, 0, &m->functions[i].import, i, JS_UNDEFINED);
	for (i = 0; i < m->numTables; i++)
		if (m->tables[i]->imported)
			wasm_put_import(q, im, &n, 1, &m->tables[i]->import, i, wasm_type_name(q, m->tables[i]->type));
	for (i = 0; i < m->numMemories; i++)
		if (m->memories[i]->imported)
			wasm_put_import(q, im, &n, 2, &m->memories[i]->import, i, JS_NewNumber(q, (double)m->memories[i]->initPages));
	for (i = 0; i < m->numGlobals; i++)
		if (m->globals[i].imported)
			wasm_put_import(q, im, &n, 3, &m->globals[i].import, i, wasm_type_name(q, m->globals[i].type));
	ex = JS_NewArray(q);
	for (i = 0; i < m->numExports; i++) {
		M3Export *e = &m->exports[i];
		JSValue a = JS_NewArray(q);
		wasm_put(q, a, 0, JS_NewInt32(q, e->kind));
		wasm_put(q, a, 1, JS_NewStringLen(q, e->name, e->nameLength));
		wasm_put(q, a, 2, JS_NewUint32(q, e->index));
		if (e->kind == d_externalKind_function && e->index < m->numFunctions)
			wasm_put(q, a, 3, JS_NewInt32(q, m->functions[e->index].funcType->numArgs));
		else if (e->kind == d_externalKind_global && e->index < m->numGlobals)
			wasm_put(q, a, 3, wasm_type_name(q, m->globals[e->index].type));
		wasm_put(q, ex, i, a);
	}
	m3_FreeModule(m);
	free(copy);
	ret = JS_NewArray(q);
	wasm_put(q, ret, 0, im);
	wasm_put(q, ret, 1, ex);
	return ret;
}

/* make(bytes, functions, hooks, globals [[index, value]...],
 *      memory pages [[index, pages, max or -1]...], tables [[index, length]...])
 * a handle, or a string: why not.  With hooks null: only a check of every
 * function's code; true or a string. */
static JSValue wasm_make(JSContext *q, JSValueConst self, int argc, JSValueConst *argv)
{
	size_t len = 0;
	uint8_t *p = wasm_bytes(q, argv[0], &len);
	struct wasm_inst *in;
	JSValue h, e;
	M3Result err;
	bool check = JS_IsNull(argv[2]);
	int64_t n = 0, i;

	(void)self;
	(void)argc;
	if (p == NULL)
		return JS_EXCEPTION;
	if (wasm_env == NULL && (wasm_env = m3_NewEnvironment()) == NULL)
		return JS_ThrowOutOfMemory(q);
	in = calloc(1, sizeof *in);
	if (in == NULL)
		return JS_ThrowOutOfMemory(q);
	in->refs = 1;
	in->q = q;
	in->fns = in->hooks = JS_UNDEFINED;
	for (i = 0; i < WASM_MEMS; i++)
		in->buf[i] = JS_UNDEFINED;
	in->bytes = malloc(len ? len : 1);
	in->rt = m3_NewRuntime(wasm_env, WASM_STACK, in);
	if (in->bytes == NULL || in->rt == NULL) {
		wasm_unref(in);
		return JS_ThrowOutOfMemory(q);
	}
	memcpy(in->bytes, p, len);
	m3_SetResourceLimit(in->rt, c_m3Limit_MemoryBytes, WASM_MEM_MAX);
	m3_SetResourceLimit(in->rt, c_m3Limit_TableElements, WASM_TABLE_MAX);
	err = m3_ParseModule(wasm_env, &in->m, in->bytes, len);
	if (err != m3Err_none)
		goto bad;
	if (check) {
		/* memory and tables are not wanted: only the code is read */
		for (i = 0; i < in->m->numMemories; i++)
			in->m->memories[i]->initPages = 0;
		in->m->numDataSegments = 0;
		in->m->noJit = true;
		err = m3_LoadModule(in->rt, in->m);
		if (err == m3Err_none || strncmp(err, "[trap]", 6) == 0)
			for (i = 0, err = m3Err_none; err == m3Err_none && i < in->m->numFunctions; i++)
				if (in->m->functions[i].wasm != NULL)
					err = ValidateFunction(&in->m->functions[i]);
		if (err != m3Err_none)
			goto bad;
		wasm_unref(in);
		return JS_TRUE;
	}

	/* from here on the handle owns it */
	h = JS_NewObjectClass(q, wasm_class);
	if (JS_IsException(h)) {
		wasm_unref(in);
		return h;
	}
	JS_SetOpaque(h, in);
	in->fns = JS_DupValue(q, argv[1]);
	in->hooks = JS_DupValue(q, argv[2]);

	JS_GetLength(q, argv[3], &n);
	for (i = 0; i < n; i++) {
		JSValue a, b;
		uint32_t gi = 0;
		uint64_t v = 0;
		bool ok;
		e = JS_GetPropertyUint32(q, argv[3], i);
		a = JS_GetPropertyUint32(q, e, 0);
		b = JS_GetPropertyUint32(q, e, 1);
		JS_ToUint32(q, &gi, a);
		ok = gi < in->m->numGlobals &&
			wasm_from_js(q, in, in->m->globals[gi].type, b, &v);
		if (ok)
			memcpy(&in->m->globals[gi].i64Value, &v, sizeof v);
		JS_FreeValue(q, a);
		JS_FreeValue(q, b);
		JS_FreeValue(q, e);
		if (!ok) {
			JS_FreeValue(q, h);
			return JS_EXCEPTION;
		}
	}
	n = 0;
	JS_GetLength(q, argv[4], &n);
	for (i = 0; i < n; i++) {
		int64_t v[3] = { 0, 0, -1 };
		int k;
		e = JS_GetPropertyUint32(q, argv[4], i);
		for (k = 0; k < 3; k++) {
			JSValue a = JS_GetPropertyUint32(q, e, k);
			JS_ToInt64(q, &v[k], a);
			JS_FreeValue(q, a);
		}
		JS_FreeValue(q, e);
		if (v[0] < in->m->numMemories) {
			IM3Memory mm = in->m->memories[v[0]];
			mm->initPages = v[1];
			if (v[2] >= 0) {
				mm->hasMax = true;
				mm->maxPages = v[2];
			}
		}
	}
	n = 0;
	JS_GetLength(q, argv[5], &n);
	for (i = 0; i < n; i++) {
		uint32_t v[2] = { 0, 0 };
		int k;
		e = JS_GetPropertyUint32(q, argv[5], i);
		for (k = 0; k < 2; k++) {
			JSValue a = JS_GetPropertyUint32(q, e, k);
			JS_ToUint32(q, &v[k], a);
			JS_FreeValue(q, a);
		}
		JS_FreeValue(q, e);
		if (v[0] < in->m->numTables && v[1] <= WASM_TABLE_MAX)
			in->m->tables[v[0]]->initSize = v[1];
	}
	err = m3_LoadModule(in->rt, in->m);
	if (err == m3Err_none && in->m->numFuncImports > 0) {
		in->imp = calloc(in->m->numFuncImports, sizeof *in->imp);
		if (in->imp == NULL)
			err = m3Err_mallocFailed;
	}
	for (i = 0; err == m3Err_none && i < in->m->numFuncImports; i++) {
		in->imp[i].in = in;
		in->imp[i].idx = i;
		err = CompileRawFunction(in->m, &in->m->functions[i],
				(const void *)wasm_host_call, &in->imp[i]);
	}
	if (err != m3Err_none) {
		JS_FreeValue(q, h);
		return JS_NewString(q, err);
	}
	return h;
bad:
	e = JS_NewString(q, err);
	if (in->m != NULL && in->m->runtime == NULL)
		m3_FreeModule(in->m);
	wasm_unref(in);
	return e;
}

static JSValue wasm_start(JSContext *q, JSValueConst self, int argc, JSValueConst *argv)
{
	struct wasm_inst *in = wasm_get(q, argv[0]);
	JSRuntime *old = wasm_rt;
	M3Result err;
	(void)self;
	(void)argc;
	if (in == NULL)
		return JS_EXCEPTION;
	in->q = q;
	wasm_rt = JS_GetRuntime(q);
	err = m3_RunStart(in->m);
	wasm_rt = old;
	wasm_sync(q, in);
	return err != m3Err_none ? wasm_throw(q, in, err) : JS_UNDEFINED;
}

/* func(handle, index): a function for scripts */
static JSValue wasm_func(JSContext *q, JSValueConst self, int argc, JSValueConst *argv)
{
	struct wasm_inst *in = wasm_get(q, argv[0]);
	uint32_t i = 0;
	(void)self;
	(void)argc;
	if (in == NULL || JS_ToUint32(q, &i, argv[1]))
		return JS_EXCEPTION;
	if (i >= in->m->numFunctions)
		return JS_ThrowRangeError(q, "no such function");
	return JS_NewCFunctionData(q, wasm_call, in->m->functions[i].funcType->numArgs, i, 1, argv);
}

/* mem(handle, index): its ArrayBuffer; with a third argument: grow by so
 * many pages, the old size or -1 */
static JSValue wasm_memory(JSContext *q, JSValueConst self, int argc, JSValueConst *argv)
{
	struct wasm_inst *in = wasm_get(q, argv[0]);
	uint32_t i = 0, d = 0;
	size_t len;
	uint8_t *p;
	(void)self;
	if (in == NULL || JS_ToUint32(q, &i, argv[1]))
		return JS_EXCEPTION;
	if (i >= in->m->numMemories || i >= WASM_MEMS)
		return JS_ThrowRangeError(q, "no such memory");
	if (argc > 2 && !JS_IsUndefined(argv[2])) {
		IM3Memory mm = in->m->memories[i];
		uint64_t old = mm->numPages;
		if (JS_ToUint32(q, &d, argv[2]))
			return JS_EXCEPTION;
		if (ResizeMemory(in->rt, mm, old + d) != m3Err_none)
			return JS_NewInt32(q, -1);
		wasm_sync(q, in);
		return JS_NewNumber(q, (double)old);
	}
	wasm_sync(q, in);
	if (JS_IsUndefined(in->buf[i])) {
		JSValue b;
		p = wasm_mem(in, i, &len);
		if (p == NULL)
			return JS_NewArrayBufferCopy(q, (const uint8_t *)"", 0);
		in->refs++;
		b = JS_NewArrayBuffer(q, p, len, wasm_buf_free, in, false);
		if (JS_IsException(b)) {
			in->refs--;
			return b;
		}
		in->buf[i] = b;
		in->bufp[i] = p;
		in->bufl[i] = len;
	}
	return JS_DupValue(q, in->buf[i]);
}

/* global(handle, index[, value]) */
static JSValue wasm_global(JSContext *q, JSValueConst self, int argc, JSValueConst *argv)
{
	struct wasm_inst *in = wasm_get(q, argv[0]);
	uint32_t i = 0;
	M3Global *g;
	(void)self;
	if (in == NULL || JS_ToUint32(q, &i, argv[1]))
		return JS_EXCEPTION;
	if (i >= in->m->numGlobals)
		return JS_ThrowRangeError(q, "no such global");
	g = &in->m->globals[i];
	if (argc > 2) {
		uint64_t v;
		if (!g->isMutable)
			return JS_ThrowTypeError(q, "set WebAssembly.Global.value: Can't set the value of an immutable global.");
		if (!wasm_from_js(q, in, g->type, argv[2], &v))
			return JS_EXCEPTION;
		memcpy(&g->i64Value, &v, sizeof v);
		return JS_UNDEFINED;
	}
	return wasm_to_js(q, in, g->type, &g->i64Value);
}

/* table(handle, index, op, a, b): op 0 length, 1 get, 2 set, 3 grow */
static JSValue wasm_table(JSContext *q, JSValueConst self, int argc, JSValueConst *argv)
{
	struct wasm_inst *in = wasm_get(q, argv[0]);
	uint32_t i = 0, op = 0, a = 0, k;
	uint64_t v = 0;
	IM3Table t;
	(void)self;
	if (in == NULL || JS_ToUint32(q, &i, argv[1]) || JS_ToUint32(q, &op, argv[2]))
		return JS_EXCEPTION;
	if (i >= in->m->numTables)
		return JS_ThrowRangeError(q, "no such table");
	t = in->m->tables[i];
	if (op == 0)
		return JS_NewUint32(q, t->size);
	if (argc < 5 || JS_ToUint32(q, &a, argv[3]))
		return JS_EXCEPTION;
	if (op != 1 && !wasm_from_js(q, in, t->type, argv[4], &v))
		return JS_EXCEPTION;
	if (op == 3) {
		uint32_t old = t->size;
		void **n;
		if (a > WASM_TABLE_MAX || old + a > WASM_TABLE_MAX ||
				(t->hasMax && old + a > t->maxSize))
			return JS_NewInt32(q, -1);
		if (a > 0) {
			n = realloc(t->elements, (old + a) * sizeof(void *));
			if (n == NULL)
				return JS_NewInt32(q, -1);
			for (k = old; k < old + a; k++)
				n[k] = (void *)(uintptr_t)v;
			t->elements = n;
			t->size = old + a;
			in->rt->tableElementsUsed += a;
		}
		return JS_NewUint32(q, old);
	}
	if (a >= t->size)
		return JS_ThrowRangeError(q, "WebAssembly.Table: invalid address %u in table of size %u", a, t->size);
	if (op == 1)
		return wasm_to_js(q, in, t->type, &t->elements[a]);
	t->elements[a] = (void *)(uintptr_t)v;
	return JS_UNDEFINED;
}

/* exported interface documented in ns_wasm.h */
void ns_wasm_install(JSContext *q, JSValueConst win)
{
	static const JSClassDef def = { .class_name = "WebAssembly handle",
		.finalizer = wasm_finalizer, .gc_mark = wasm_mark };
	JSRuntime *rt = JS_GetRuntime(q);
	JSValue o = JS_NewObject(q);

	JS_NewClassID(rt, &wasm_class);
	if (!JS_IsRegisteredClass(rt, wasm_class))
		JS_NewClass(rt, wasm_class, &def);
	JS_SetPropertyStr(q, o, "parse", JS_NewCFunction(q, wasm_parse, "parse", 1));
	JS_SetPropertyStr(q, o, "make", JS_NewCFunction(q, wasm_make, "make", 6));
	JS_SetPropertyStr(q, o, "start", JS_NewCFunction(q, wasm_start, "start", 1));
	JS_SetPropertyStr(q, o, "func", JS_NewCFunction(q, wasm_func, "func", 2));
	JS_SetPropertyStr(q, o, "mem", JS_NewCFunction(q, wasm_memory, "mem", 2));
	JS_SetPropertyStr(q, o, "global", JS_NewCFunction(q, wasm_global, "global", 2));
	JS_SetPropertyStr(q, o, "table", JS_NewCFunction(q, wasm_table, "table", 5));
	JS_DefinePropertyValueStr(q, win, "__nswasm", o, JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE);
}
