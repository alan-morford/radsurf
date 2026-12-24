/*
 * Copyright 2026 NetSurf webOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 */

#ifndef NETSURF_JS_NS_WASM_H
#define NETSURF_JS_NS_WASM_H

#include <quickjs/quickjs.h>

/** puts __nswasm (see ns_wasm.c) on a window object */
void ns_wasm_install(JSContext *q, JSValueConst win);

/** a long computation asks whether to go on (duk_qjs.c): nonzero to stop */
int duk_qjs_poll(JSRuntime *rt);

#endif
