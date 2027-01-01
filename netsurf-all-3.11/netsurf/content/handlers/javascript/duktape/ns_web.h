/*
 * Copyright 2026 NetSurf webOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 */

#ifndef NETSURF_JS_NS_WEB_H
#define NETSURF_JS_NS_WEB_H

/** install __nsfetch on the window object at the top of ctx's stack */
void nsweb_install(duk_context *ctx);

/** a JS thread is going away: cancel its outstanding fetches */
void nsweb_thread_gone(duk_context *ctx);

/** a line in the log: scheme, host and path only (queries hold secrets) */
void nsweb_log_url(const char *what, struct nsurl *url);

/** did the user stop the page this context belongs to? */
bool nsweb_ctx_paused(duk_context *ctx);

/** the html content of a node's document, or NULL */
struct html_content *nsweb_node_html(struct dom_node *n);

#endif
