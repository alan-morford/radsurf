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
 * Duktape API subset implemented on QuickJS-NG.
 *
 * NetSurf's JavaScript bindings (dukky.c, the nsgenbind generated code and
 * the hand written .bnd bodies) are written against the Duktape value
 * stack API.  This header provides the ~90 Duktape calls they use, with
 * Duktape semantics, on top of the QuickJS engine (ES2023), so none of the
 * binding code needs to change.  Selected with NETSURF_JS_QUICKJS.
 */

#ifndef NETSURF_DUK_QJS_H
#define NETSURF_DUK_QJS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

typedef struct duk_hthread duk_context;
typedef int duk_idx_t;
typedef int32_t duk_int_t;
typedef uint32_t duk_uint_t;
typedef int32_t duk_int32_t;
typedef uint32_t duk_uint32_t;
typedef int duk_small_int_t;
typedef int duk_bool_t;
typedef int duk_ret_t;
typedef int duk_errcode_t;
typedef size_t duk_size_t;
typedef uint32_t duk_uarridx_t;
typedef double duk_double_t;

typedef duk_ret_t (*duk_c_function)(duk_context *ctx);
typedef void *(*duk_alloc_function) (void *udata, duk_size_t size);
typedef void *(*duk_realloc_function) (void *udata, void *ptr, duk_size_t size);
typedef void (*duk_free_function) (void *udata, void *ptr);
typedef void (*duk_fatal_function) (void *udata, const char *msg);
typedef duk_ret_t (*duk_safe_call_function) (duk_context *ctx, void *udata);

typedef struct duk_memory_functions {
	duk_alloc_function alloc_func;
	duk_realloc_function realloc_func;
	duk_free_function free_func;
	void *udata;
} duk_memory_functions;

#define DUK_IDX_MIN INT_MIN
#define DUK_INVALID_INDEX DUK_IDX_MIN
#define DUK_VARARGS ((duk_int_t) (-1))

#define DUK_TYPE_NONE 0U
#define DUK_TYPE_UNDEFINED 1U
#define DUK_TYPE_NULL 2U
#define DUK_TYPE_BOOLEAN 3U
#define DUK_TYPE_NUMBER 4U
#define DUK_TYPE_STRING 5U
#define DUK_TYPE_OBJECT 6U
#define DUK_TYPE_BUFFER 7U
#define DUK_TYPE_POINTER 8U
#define DUK_TYPE_LIGHTFUNC 9U

#define DUK_COMPILE_EVAL (1U << 3)
#define DUK_COMPILE_FUNCTION (1U << 4)
#define DUK_COMPILE_STRICT (1U << 5)

#define DUK_DEFPROP_WRITABLE (1U << 0)
#define DUK_DEFPROP_ENUMERABLE (1U << 1)
#define DUK_DEFPROP_CONFIGURABLE (1U << 2)
#define DUK_DEFPROP_HAVE_WRITABLE (1U << 3)
#define DUK_DEFPROP_HAVE_ENUMERABLE (1U << 4)
#define DUK_DEFPROP_HAVE_CONFIGURABLE (1U << 5)
#define DUK_DEFPROP_HAVE_VALUE (1U << 6)
#define DUK_DEFPROP_HAVE_GETTER (1U << 7)
#define DUK_DEFPROP_HAVE_SETTER (1U << 8)
#define DUK_DEFPROP_FORCE (1U << 9)

#define DUK_GC_COMPACT (1U << 0)

#define DUK_ERR_NONE 0
#define DUK_ERR_ERROR 1
#define DUK_ERR_EVAL_ERROR 2
#define DUK_ERR_RANGE_ERROR 3
#define DUK_ERR_REFERENCE_ERROR 4
#define DUK_ERR_SYNTAX_ERROR 5
#define DUK_ERR_TYPE_ERROR 6
#define DUK_ERR_URI_ERROR 7
#define DUK_RET_ERROR (-DUK_ERR_ERROR)
#define DUK_RET_EVAL_ERROR (-DUK_ERR_EVAL_ERROR)
#define DUK_RET_RANGE_ERROR (-DUK_ERR_RANGE_ERROR)
#define DUK_RET_REFERENCE_ERROR (-DUK_ERR_REFERENCE_ERROR)
#define DUK_RET_SYNTAX_ERROR (-DUK_ERR_SYNTAX_ERROR)
#define DUK_RET_TYPE_ERROR (-DUK_ERR_TYPE_ERROR)
#define DUK_RET_URI_ERROR (-DUK_ERR_URI_ERROR)

#define DUK_EXEC_SUCCESS 0
#define DUK_EXEC_ERROR 1

#define DUK_BUFOBJ_UINT8CLAMPEDARRAY 5

/* heap and threads */
duk_context *duk_qjs_create_heap(duk_alloc_function a, duk_realloc_function r,
		duk_free_function f, void *udata, duk_fatal_function fatal);
#define duk_create_heap(a, r, f, u, fatal) duk_qjs_create_heap(a, r, f, u, fatal)
void duk_destroy_heap(duk_context *ctx);
void duk_get_memory_functions(duk_context *ctx, duk_memory_functions *out);
void duk_gc(duk_context *ctx, duk_uint_t flags);
duk_idx_t duk_qjs_push_thread(duk_context *ctx);
duk_idx_t duk_qjs_push_collection(duk_context *ctx, int named);
#define duk_push_thread(ctx) duk_qjs_push_thread(ctx)
duk_context *duk_require_context(duk_context *ctx, duk_idx_t idx);
void duk_set_global_object(duk_context *ctx);
void duk_push_global_object(duk_context *ctx);

/* compile and call */
duk_int_t duk_qjs_pcompile(duk_context *ctx, duk_uint_t flags,
		const char *src, duk_size_t len, int src_on_stack);
#define duk_pcompile(ctx, flags) duk_qjs_pcompile(ctx, flags, NULL, 0, 1)
#define duk_pcompile_lstring_filename(ctx, flags, buf, len) \
	duk_qjs_pcompile(ctx, flags, buf, len, 0)
duk_int_t duk_pcall(duk_context *ctx, duk_idx_t nargs);
duk_int_t duk_pcall_method(duk_context *ctx, duk_idx_t nargs);
void duk_call(duk_context *ctx, duk_idx_t nargs);
duk_int_t duk_safe_call(duk_context *ctx, duk_safe_call_function func,
		void *udata, duk_idx_t nargs, duk_idx_t nrets);

/* errors */
duk_ret_t duk_qjs_error(duk_context *ctx, duk_errcode_t code,
		const char *fmt, ...) __attribute__((noreturn));
#define duk_error(ctx, code, ...) duk_qjs_error(ctx, code, __VA_ARGS__)
duk_ret_t duk_qjs_throw_top(duk_context *ctx);
#define duk_generic_error(ctx, ...) duk_qjs_error(ctx, DUK_ERR_ERROR, __VA_ARGS__)
duk_idx_t duk_qjs_push_error_object(duk_context *ctx, duk_errcode_t code,
		const char *fmt, ...);
#define duk_push_error_object(ctx, code, ...) \
	duk_qjs_push_error_object(ctx, code, __VA_ARGS__)
const char *duk_safe_to_stacktrace(duk_context *ctx, duk_idx_t idx);
const char *duk_safe_to_lstring(duk_context *ctx, duk_idx_t idx,
		duk_size_t *out_len);
#define duk_safe_to_string(ctx, idx) duk_safe_to_lstring(ctx, idx, NULL)
void duk_push_context_dump(duk_context *ctx);

/* stack manipulation */
duk_idx_t duk_get_top(duk_context *ctx);
void duk_set_top(duk_context *ctx, duk_idx_t idx);
duk_idx_t duk_normalize_index(duk_context *ctx, duk_idx_t idx);
void duk_pop(duk_context *ctx);
void duk_pop_2(duk_context *ctx);
void duk_pop_3(duk_context *ctx);
void duk_pop_n(duk_context *ctx, duk_idx_t count);
void duk_dup(duk_context *ctx, duk_idx_t idx);
void duk_dup_top(duk_context *ctx);
void duk_insert(duk_context *ctx, duk_idx_t to_idx);
void duk_remove(duk_context *ctx, duk_idx_t idx);
void duk_replace(duk_context *ctx, duk_idx_t to_idx);

/* push */
void duk_push_undefined(duk_context *ctx);
void duk_push_null(duk_context *ctx);
void duk_push_boolean(duk_context *ctx, duk_bool_t val);
#define duk_push_bool duk_push_boolean
#define duk_push_true(ctx) duk_push_boolean(ctx, 1)
#define duk_push_false(ctx) duk_push_boolean(ctx, 0)
void duk_push_number(duk_context *ctx, duk_double_t val);
void duk_push_int(duk_context *ctx, duk_int_t val);
void duk_push_uint(duk_context *ctx, duk_uint_t val);
const char *duk_push_string(duk_context *ctx, const char *str);
const char *duk_push_lstring(duk_context *ctx, const char *str, duk_size_t len);
const char *duk_push_sprintf(duk_context *ctx, const char *fmt, ...);
void duk_push_pointer(duk_context *ctx, void *p);
duk_idx_t duk_push_object(duk_context *ctx);
duk_idx_t duk_push_array(duk_context *ctx);
void duk_push_this(duk_context *ctx);
duk_idx_t duk_push_c_function(duk_context *ctx, duk_c_function func,
		duk_idx_t nargs);
void *duk_qjs_push_buffer(duk_context *ctx, duk_size_t size, duk_bool_t dynamic);
int duk_qjs_prof_on(void);
void duk_qjs_wasm_install(duk_context *ctx);
void duk_qjs_mem_report(FILE *f);
int duk_qjs_own_realm(duk_context *ctx);
void duk_qjs_defer_jobs(duk_context *ctx, int delta);
int duk_qjs_jobs_pending(duk_context *ctx);
duk_context *duk_qjs_root(duk_context *ctx);
void duk_qjs_run_jobs(duk_context *ctx);
int duk_qjs_pcompile_cached(duk_context *ctx, const char *name, const char *src, size_t len);
int duk_qjs_module_define(duk_context *ctx, const char *url, const char *src, size_t len);
int duk_qjs_module_has(duk_context *ctx, const char *url);
void duk_qjs_push_bytes(duk_context *ctx, const void *data, size_t len);
const uint8_t *duk_qjs_get_bytes(duk_context *ctx, duk_idx_t idx, size_t *len);
#define duk_push_buffer(ctx, size, dynamic) duk_qjs_push_buffer(ctx, size, dynamic)
void duk_push_buffer_object(duk_context *ctx, duk_idx_t idx_buffer,
		duk_size_t byte_offset, duk_size_t byte_length, duk_uint_t flags);
void duk_concat(duk_context *ctx, duk_idx_t count);

/* type checks */
duk_int_t duk_get_type(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_check_type(duk_context *ctx, duk_idx_t idx, duk_int_t type);
duk_bool_t duk_is_undefined(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_is_null(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_is_boolean(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_is_number(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_is_string(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_is_function(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_is_object(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_strict_equals(duk_context *ctx, duk_idx_t a, duk_idx_t b);

/* get / require / opt / to */
duk_bool_t duk_get_boolean(duk_context *ctx, duk_idx_t idx);
duk_int_t duk_get_int(duk_context *ctx, duk_idx_t idx);
duk_uint_t duk_get_uint(duk_context *ctx, duk_idx_t idx);
const char *duk_get_string(duk_context *ctx, duk_idx_t idx);
void *duk_get_pointer(duk_context *ctx, duk_idx_t idx);
duk_size_t duk_get_length(duk_context *ctx, duk_idx_t idx);
duk_bool_t duk_require_boolean(duk_context *ctx, duk_idx_t idx);
duk_int_t duk_require_int(duk_context *ctx, duk_idx_t idx);
duk_double_t duk_require_number(duk_context *ctx, duk_idx_t idx);
const char *duk_require_string(duk_context *ctx, duk_idx_t idx);
const char *duk_require_lstring(duk_context *ctx, duk_idx_t idx,
		duk_size_t *out_len);
duk_bool_t duk_opt_boolean(duk_context *ctx, duk_idx_t idx, duk_bool_t def);
duk_bool_t duk_to_boolean(duk_context *ctx, duk_idx_t idx);
duk_double_t duk_to_number(duk_context *ctx, duk_idx_t idx);
duk_int_t duk_to_int(duk_context *ctx, duk_idx_t idx);
duk_uint_t duk_to_uint(duk_context *ctx, duk_idx_t idx);
duk_uint32_t duk_to_uint32(duk_context *ctx, duk_idx_t idx);
const char *duk_to_string(duk_context *ctx, duk_idx_t idx);
const char *duk_to_lstring(duk_context *ctx, duk_idx_t idx, duk_size_t *out_len);

/* properties */
duk_bool_t duk_get_prop(duk_context *ctx, duk_idx_t obj_idx);
duk_bool_t duk_get_prop_string(duk_context *ctx, duk_idx_t obj_idx, const char *key);
duk_bool_t duk_get_prop_index(duk_context *ctx, duk_idx_t obj_idx, duk_uarridx_t arr_idx);
duk_bool_t duk_put_prop(duk_context *ctx, duk_idx_t obj_idx);
duk_bool_t duk_put_prop_string(duk_context *ctx, duk_idx_t obj_idx, const char *key);
duk_bool_t duk_put_prop_index(duk_context *ctx, duk_idx_t obj_idx, duk_uarridx_t arr_idx);
duk_bool_t duk_del_prop(duk_context *ctx, duk_idx_t obj_idx);
duk_bool_t duk_del_prop_string(duk_context *ctx, duk_idx_t obj_idx, const char *key);
duk_bool_t duk_del_prop_index(duk_context *ctx, duk_idx_t obj_idx, duk_uarridx_t arr_idx);
duk_bool_t duk_has_prop(duk_context *ctx, duk_idx_t obj_idx);
duk_bool_t duk_get_global_string(duk_context *ctx, const char *key);
duk_bool_t duk_put_global_string(duk_context *ctx, const char *key);
void duk_def_prop(duk_context *ctx, duk_idx_t obj_idx, duk_uint_t flags);
void duk_get_prototype(duk_context *ctx, duk_idx_t idx);
void duk_set_prototype(duk_context *ctx, duk_idx_t idx);
void duk_set_finalizer(duk_context *ctx, duk_idx_t idx);

/** is a script (or a promise job) of ctx's heap running now? */
bool duk_qjs_busy(duk_context *ctx);

#endif
