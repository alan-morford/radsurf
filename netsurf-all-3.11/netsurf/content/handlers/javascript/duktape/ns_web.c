#include <unistd.h>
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
 * Native network access for page scripts.
 *
 * Installs a hidden window function __nsfetch(id, method, url, body) which
 * fetches through NetSurf's low level cache (so cookies, HTTPS, caching
 * and the proxy settings all apply) and reports back by calling
 * window.__nsfetch_done(id, status, text, contentType, finalUrl).
 * XMLHttpRequest and fetch() are built on it in modern.js.
 */

#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <strings.h>
#include <ctype.h>
#include "javascript/js.h"
#include "modscan.h"
#include <stdio.h>
#include <sys/stat.h>
#include <nsutils/time.h>

#include "utils/errors.h"
#include "utils/log.h"
#include "utils/utf8.h"
#include "utils/nsurl.h"
#include "content/llcache.h"
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/sha.h>
#include "content/fetch.h"
#include "utils/useragent.h"
#include "content/fetchers/data.h"
#include "content/hlcache.h"
#include "content/content.h"
#include "netsurf/content.h"
#include "netsurf/misc.h"
#include "desktop/gui_internal.h"
#include "desktop/download.h"

#include <dom/dom.h>
#include <dom/bindings/hubbub/parser.h>
#include <dom/bindings/xml/xmlparser.h>
#include <libcss/fpmath.h>

#include "utils/corestrings.h"
#include "duktape/binding.h"
#include "duktape/private.h"

#include "duktape.h"
#include "dukky.h"
#include "ns_web.h"
#include "duktape/idb.js.inc"
#include "utils/nsoption.h"
#include "content/handlers/css/select.h"
#include "content/handlers/css/dump.h"
#include "content/handlers/html/private.h"
#include "content/handlers/html/box.h"
#include "content/handlers/html/box_inspect.h"
#include "netsurf/window.h"
#include "netsurf/browser_window.h"
#include "desktop/scrollbar.h"
#include "content/handlers/html/html.h"
#include "desktop/browser_private.h"
#include "content/handlers/html/css.h"
#include "content/handlers/html/form_internal.h"
#include "content/handlers/html/interaction.h"
#include "desktop/textarea.h"
#include "content/handlers/css/css.h"
#include "content/handlers/css/css_flatten.h"
#include "content/handlers/html/html_cq.h"
#include "content/handlers/html/shadow.h"

/* ---- direct fetches for fetch()/XMLHttpRequest ----
 * These go straight to the fetch layer (not llcache) so that scripts get
 * the real status, all response headers, their own request headers and
 * any method.  Cookies are still handled by the fetch layer. */

struct nsweb_dreq {
	struct nsweb_dreq *next;
	duk_context *ctx;
	int id;
	struct fetch *f;
	nsurl *url;
	char *method;
	char *body;		/* NULL: no request body */
	struct fetch_multipart_data *mp;	/* or parts, or any bytes */
	char **hdrs;		/* NULL terminated, for fetch_start */
	uint8_t *data;
	size_t len, cap;
	char *rh;		/* response headers, "name: value\r\n"... */
	size_t rhlen, rhcap;
	int redirects;
	bool finished;
	bool held;		/* delivery waits for the first layout */
#ifdef __webos__
	/* the page that made the request: the context's global document is
	 * not a reliable way back to it once the request is in flight */
	html_content *hc;
#endif
	int status;
};

static struct nsweb_dreq *nsweb_dreqs;

static void nsweb_dreq_free(void *p)
{
	struct nsweb_dreq *r = p;
	int i;
	if (r->f != NULL)
		fetch_abort(r->f);
	if (r->url != NULL)
		nsurl_unref(r->url);
	for (i = 0; r->hdrs != NULL && r->hdrs[i] != NULL; i++)
		free(r->hdrs[i]);
	free(r->hdrs);
	free(r->method);
	free(r->body);
	fetch_multipart_data_destroy(r->mp);
	free(r->data);
	free(r->rh);
	free(r);
}

static void nsweb_dreq_unlink(struct nsweb_dreq *r)
{
	struct nsweb_dreq **pp;
	for (pp = &nsweb_dreqs; *pp != NULL; pp = &(*pp)->next) {
		if (*pp == r) {
			*pp = r->next;
			return;
		}
	}
}

static bool nsweb_append(uint8_t **buf, size_t *len, size_t *cap,
		const uint8_t *d, size_t n)
{
	if (*len + n + 1 > *cap) {
		size_t nc = (*cap ? *cap * 2 : 4096);
		uint8_t *nb;
		while (nc < *len + n + 1)
			nc *= 2;
		nb = realloc(*buf, nc);
		if (nb == NULL)
			return false;
		*buf = nb;
		*cap = nc;
	}
	memcpy(*buf + *len, d, n);
	*len += n;
	(*buf)[*len] = 0;
	return true;
}

static void nsweb_dreq_deliver(struct nsweb_dreq *r, int status);

#ifdef __webos__
static html_content *nsweb_ctx_html(duk_context *ctx);

/* a response held while the page's first layout is built */
static void nsweb_dreq_retry(void *p)
{
	struct nsweb_dreq *r = p;
	html_content *hc = r->hc;
	if (hc != NULL && hc->webos_closed) {
		r->held = false;
		nsweb_dreq_unlink(r);
		nsweb_dreq_free(r);
		return;
	}
	if (html_webos_defer_scripts(hc)) {
		guit->misc->schedule(hc != NULL && hc->webos_paused ?
				HTML_PAUSED_MS : 25, nsweb_dreq_retry, r);
		return;
	}
	r->held = false;
	nsweb_dreq_deliver(r, r->status);
}
#endif

static void nsweb_dreq_finish(struct nsweb_dreq *r, int status)
{
#ifdef __webos__
	html_content *hc = r->hc;
	if (hc != NULL && hc->webos_closed) {
		/* the page is gone: drop the response */
		r->finished = true;
		nsweb_dreq_unlink(r);
		guit->misc->schedule(0, nsweb_dreq_free, r);
		return;
	}
	if (html_webos_defer_scripts(hc)) {
		r->held = true;
		r->status = status;
		r->finished = true;	/* no more fetch messages */
		guit->misc->schedule(hc != NULL && hc->webos_paused ?
				HTML_PAUSED_MS : 25, nsweb_dreq_retry, r);
		return;
	}
#endif
	nsweb_dreq_deliver(r, status);
}

static void nsweb_dreq_deliver(struct nsweb_dreq *r, int status)
{
	duk_context *ctx = r->ctx;
	const char *ctype = "";
	char ct[256];

	r->finished = true;
	nsweb_dreq_unlink(r);
	/* content type, for callers that only want that */
	if (r->rh != NULL) {
		const char *p = r->rh;
		while (*p) {
			const char *e = strstr(p, "\r\n");
			size_t l = e ? (size_t)(e - p) : strlen(p);
			if (l > 13 && strncasecmp(p, "content-type:", 13) == 0) {
				const char *v = p + 13;
				while (*v == ' ')
					v++;
				l -= (size_t)(v - p);
				if (l >= sizeof ct)
					l = sizeof ct - 1;
				memcpy(ct, v, l);
				ct[l] = 0;
				ctype = ct;
			}
			if (e == NULL)
				break;
			p = e + 2;
		}
	}
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, "__nsfetch_done");
	if (duk_is_function(ctx, -1)) {
		duk_push_int(ctx, r->id);
		duk_push_int(ctx, status);
		duk_qjs_push_bytes(ctx, r->data ? r->data : (const uint8_t *)"",
				   r->data ? r->len : 0);
		duk_push_string(ctx, ctype);
		duk_push_string(ctx, r->url ? nsurl_access(r->url) : "");
		duk_push_string(ctx, r->rh ? r->rh : "");
		(void) dukky_pcall(ctx, 6, true);
	}
	duk_pop_2(ctx);
	guit->misc->schedule(0, nsweb_dreq_free, r);
}

/* exported interface documented in ns_web.h */
void nsweb_log_url(const char *what, struct nsurl *url)
{
	char *u = NULL;
	size_t l;
	if (url != NULL && nsurl_get(url, NSURL_SCHEME | NSURL_HOST |
			NSURL_PORT | NSURL_PATH, &u, &l) == NSERROR_OK)
		fprintf(stderr, "%s %.160s\n", what, u);
	free(u);
}

static void nsweb_dreq_cb(const fetch_msg *msg, void *p);

static bool nsweb_dreq_start(struct nsweb_dreq *r)
{
	bool body = (r->body != NULL || r->mp != NULL) &&
		strcmp(r->method, "GET") != 0 && strcmp(r->method, "HEAD") != 0;
	r->len = 0;
	r->rhlen = 0;
	if (r->rh)
		r->rh[0] = 0;
	if (fetch_host_blocked(r->url)) {
		fetch_log_refused("ad server", r->url);
		return false;	/* ad/tracker host: a network error */
	}
	fetch_from_script = true;
#ifdef __webos__
	/* (or the cookies in the response were not kept) */
	fetch_script_page = r->hc != NULL ? content_get_url(&r->hc->base) : NULL;
#endif
	return fetch_start(r->url, NULL, nsweb_dreq_cb, r, false,
			   body ? r->body : NULL, body ? r->mp : NULL,
			   true, false,
			   (const char **)r->hdrs, &r->f) == NSERROR_OK;
}

static void nsweb_dreq_cb(const fetch_msg *msg, void *p)
{
	struct nsweb_dreq *r = p;
	long code;

	if (r->finished)
		return;
	switch (msg->type) {
	case FETCH_HEADER: {
		const uint8_t *b = msg->data.header_or_data.buf;
		size_t n = msg->data.header_or_data.len;
		while (n > 0 && (b[n - 1] == '\r' || b[n - 1] == '\n'))
			n--;
		if (n == 0 || (n > 5 && strncmp((const char *)b, "HTTP/", 5) == 0) ||
		    memchr(b, ':', n) == NULL)
			break;
		nsweb_append((uint8_t **)&r->rh, &r->rhlen, &r->rhcap, b, n);
		nsweb_append((uint8_t **)&r->rh, &r->rhlen, &r->rhcap,
			     (const uint8_t *)"\r\n", 2);
		break;
	}
	case FETCH_DATA:
		if (r->len + msg->data.header_or_data.len > 32 * 1024 * 1024)
			break;	/* guardrail */
		nsweb_append(&r->data, &r->len, &r->cap,
			     msg->data.header_or_data.buf,
			     msg->data.header_or_data.len);
		break;
	case FETCH_FINISHED:
		code = fetch_http_code(r->f);
		r->f = NULL;	/* the fetch frees itself */
		if (code >= 400) {
			char what[64];
			snprintf(what, sizeof what, "page fetch %.10s %ld",
					r->method, code);
			nsweb_log_url(what, r->url);
		}
		nsweb_dreq_finish(r, code > 0 ? (int)code : 200);
		break;
	case FETCH_ERROR:
	case FETCH_TIMEDOUT:
		fprintf(stderr, "page fetch %d failed: %s\n", r->id,
			msg->type == FETCH_ERROR && msg->data.error ?
			msg->data.error : "timed out");
		nsweb_log_url("page fetch failed", r->url);
		r->f = NULL;
		nsweb_dreq_finish(r, 0);
		break;
	case FETCH_REDIRECT: {
		nsurl *next = NULL;
		code = fetch_http_code(r->f);
		fetch_abort(r->f);
		r->f = NULL;
		if (++r->redirects > 20 ||
		    nsurl_join(r->url, msg->data.redirect, &next) != NSERROR_OK) {
			nsweb_dreq_finish(r, 0);
			break;
		}
		nsurl_unref(r->url);
		r->url = next;
		/* 303, and 301/302 after POST, continue as GET */
		if ((code == 303 && strcmp(r->method, "HEAD") != 0) ||
		    ((code == 301 || code == 302) &&
		     strcmp(r->method, "POST") == 0)) {
			int i, j;
			free(r->method);
			r->method = strdup("GET");
			free(r->body);
			r->body = NULL;
			fetch_multipart_data_destroy(r->mp);
			r->mp = NULL;
			/* drop the method pseudo header */
			for (i = j = 0; r->hdrs[i] != NULL; i++) {
				if (strncasecmp(r->hdrs[i], "X-NetSurf-Method:", 17) == 0)
					free(r->hdrs[i]);
				else
					r->hdrs[j++] = r->hdrs[i];
			}
			r->hdrs[j] = NULL;
		}
		if (r->method == NULL || !nsweb_dreq_start(r))
			nsweb_dreq_finish(r, 0);
		break;
	}
	case FETCH_NOTMODIFIED:
	case FETCH_AUTH:
	case FETCH_CERT_ERR:
	case FETCH_SSL_ERR:
		code = msg->type == FETCH_AUTH ? 401 :
			msg->type == FETCH_NOTMODIFIED ? 304 : 0;
		fetch_abort(r->f);
		r->f = NULL;
		nsweb_dreq_finish(r, (int)code);
		break;
	default:
		break;
	}
}

static dom_node *nsweb_node_arg(duk_context *ctx, duk_idx_t idx);
html_content *nsweb_node_html(dom_node *n);

/*
 * Files the user picked for a page's file inputs.  Script knows them by
 * number: a number is good only in the page (context) it was made for,
 * and only html_file_input_paths(), the user's own choices, makes them.
 */
#define NSWEB_FILE_READ_MAX (48 * 1024 * 1024)
struct nsweb_file {
	struct nsweb_file *next;
	duk_context *ctx;
	int id;
	char *path;
};
static struct nsweb_file *nsweb_files;

static const char *nsweb_file_path(duk_context *ctx, int id)
{
	struct nsweb_file *f;
	for (f = nsweb_files; f != NULL; f = f->next)
		if (f->id == id && f->ctx == ctx)
			return f->path;
	return NULL;
}

static int nsweb_file_id(duk_context *ctx, const char *path, size_t len)
{
	static int last;
	struct nsweb_file *f;
	for (f = nsweb_files; f != NULL; f = f->next)
		if (f->ctx == ctx && strlen(f->path) == len &&
		    memcmp(f->path, path, len) == 0)
			return f->id;
	f = calloc(1, sizeof *f);
	if (f == NULL || (f->path = strndup(path, len)) == NULL) {
		free(f);
		return 0;
	}
	f->ctx = ctx;
	f->id = ++last;
	f->next = nsweb_files;
	nsweb_files = f;
	return f->id;
}

/* the element argument if it is a file input */
static dom_node *nsweb_file_input(duk_context *ctx, duk_idx_t idx)
{
	dom_node *n = nsweb_node_arg(ctx, idx);
	dom_html_element_type t;
	dom_string *type = NULL;
	bool file;

	if (n == NULL || dom_html_element_get_tag_type(n, &t) != DOM_NO_ERR ||
	    t != DOM_HTML_ELEMENT_TYPE_INPUT ||
	    dom_element_get_attribute(n, corestring_dom_type, &type) !=
			DOM_NO_ERR || type == NULL)
		return NULL;
	file = dom_string_caseless_lwc_isequal(type, corestring_lwc_file);
	dom_string_unref(type);
	return file ? n : NULL;
}

/* __nsfiles(input): [[number, name, size, time, type], ...] */
static duk_ret_t nsweb_input_files(duk_context *ctx)
{
	dom_node *n = nsweb_file_input(ctx, 0);
	const char *p = n != NULL ? html_file_input_paths(n) : NULL, *e;
	duk_uarridx_t i = 0;

	duk_push_array(ctx);
	for (; p != NULL && *p != 0; p = *e != 0 ? e + 1 : e) {
		struct stat st;
		const char *path, *leaf;
		int id;

		e = strchrnul(p, '\n');
		id = nsweb_file_id(ctx, p, e - p);
		path = nsweb_file_path(ctx, id);
		if (path == NULL || stat(path, &st) != 0 ||
		    !S_ISREG(st.st_mode))
			continue;
		leaf = strrchr(path, '/');
		duk_push_array(ctx);
		duk_push_int(ctx, id);
		duk_put_prop_index(ctx, -2, 0);
		duk_push_string(ctx, leaf != NULL ? leaf + 1 : path);
		duk_put_prop_index(ctx, -2, 1);
		duk_push_number(ctx, (double) st.st_size);
		duk_put_prop_index(ctx, -2, 2);
		duk_push_number(ctx, (double) st.st_mtime * 1000);
		duk_put_prop_index(ctx, -2, 3);
		duk_push_string(ctx, html_file_type(path));
		duk_put_prop_index(ctx, -2, 4);
		duk_put_prop_index(ctx, -2, i++);
	}
	return 1;
}

/* __nssetfiles(input, [number, ...]): files of this page, or none */
static duk_ret_t nsweb_set_files(duk_context *ctx)
{
	dom_node *n = nsweb_file_input(ctx, 0);
	char *all = NULL;
	size_t len = 0;
	duk_size_t i, c = duk_is_object(ctx, 1) ? duk_get_length(ctx, 1) : 0;

	for (i = 0; n != NULL && i < c; i++) {
		const char *path;
		char *t;
		duk_get_prop_index(ctx, 1, i);
		path = nsweb_file_path(ctx, duk_to_int(ctx, -1));
		duk_pop(ctx);
		if (path == NULL ||
		    (t = realloc(all, len + strlen(path) + 2)) == NULL)
			continue;
		all = t;
		len += sprintf(all + len, "%s%s", len ? "\n" : "", path);
	}
	if (n != NULL)
		html_file_input_set(n, all, false);
	free(all);
	return 0;
}

/* __nsfileread(number, start, end): its bytes, or null */
static duk_ret_t nsweb_file_read(duk_context *ctx)
{
	const char *path = nsweb_file_path(ctx, duk_to_int(ctx, 0));
	double a = duk_to_number(ctx, 1), e = duk_to_number(ctx, 2);
	FILE *f = path != NULL ? fopen(path, "rb") : NULL;
	uint8_t *b = NULL;
	size_t got = 0;

	if (f != NULL && a >= 0 && e >= a && e - a <= NSWEB_FILE_READ_MAX &&
	    (b = malloc((size_t)(e - a) + 1)) != NULL &&
	    fseeko(f, (off_t) a, SEEK_SET) == 0)
		got = fread(b, 1, (size_t)(e - a), f);
	if (f != NULL)
		fclose(f);
	if (b != NULL && got == (size_t)(e - a))
		duk_qjs_push_bytes(ctx, b, got);
	else
		duk_push_null(ctx);
	free(b);
	return 1;
}

/* __nsbloburl(url, type, bytes): a blob: URL that images can use;
 * (url, type, file number, start, end): of a file; (url): revoked */
static duk_ret_t nsweb_blob_url(duk_context *ctx)
{
	const char *url = duk_safe_to_string(ctx, 0), *mime, *path = NULL;
	const uint8_t *b = NULL;
	size_t len = 0, start = 0;

	if (!duk_is_string(ctx, 1)) {
		fetch_blob_remove(ctx, url);
		return 0;
	}
	mime = duk_get_string(ctx, 1);
	if (duk_is_number(ctx, 2)) {
		double a = duk_to_number(ctx, 3), e = duk_to_number(ctx, 4);
		path = nsweb_file_path(ctx, duk_to_int(ctx, 2));
		if (path == NULL || a < 0 || e < a ||
		    e - a > NSWEB_FILE_READ_MAX)
			return 0;
		start = (size_t) a;
		len = (size_t) (e - a);
	} else {
		b = duk_qjs_get_bytes(ctx, 2, &len);
		if (b == NULL)
			return 0;
	}
	fetch_blob_add(ctx, url, mime, b, path, start, len);
	return 0;
}

/* was there a tap or key in the last ms? */
static bool nsweb_recent_input(const html_content *c, unsigned int ms)
{
	uint64_t now;

	nsu_getmonotonic_ms(&now);
	return (c->webos_tap_ms != 0 && now - c->webos_tap_ms < ms) ||
		(c->webos_key_ms != 0 && now - c->webos_key_ms < ms);
}

static struct browser_window *nsweb_ctx_win(duk_context *ctx,
		html_content **hc);

/* __nstapped(): did the user just do something on the page? */
static duk_ret_t nsweb_tapped(duk_context *ctx)
{
	html_content *c = NULL;

	(void) nsweb_ctx_win(ctx, &c);
	duk_push_boolean(ctx, c != NULL && nsweb_recent_input(c, 5000));
	return 1;
}

/* __nsdownload(url, name): save it as a file; only on a page the user is
 * using, and only what the page could read itself */
static duk_ret_t nsweb_download(duk_context *ctx)
{
	html_content *c = NULL;
	struct browser_window *bw = nsweb_ctx_win(ctx, &c);
	const char *s;
	nsurl *u;

	if (bw == NULL || c == NULL || c->webos_closed ||
	    !nsweb_recent_input(c, 60000) ||
	    nsurl_create(duk_safe_to_string(ctx, 0), &u) != NSERROR_OK)
		return 0;
	s = nsurl_access(u);
	if (strncmp(s, "blob:", 5) == 0 || strncmp(s, "data:", 5) == 0 ||
	    (strncmp(s, "http", 4) == 0 &&
	     nsurl_compare(u, content_get_url(&c->base),
			NSURL_SCHEME | NSURL_HOST | NSURL_PORT))) {
		download_suggest_name(duk_safe_to_string(ctx, 1));
		browser_window_navigate(bw, u, content_get_url(&c->base),
				BW_NAVIGATE_DOWNLOAD, NULL, NULL, NULL);
		download_suggest_name(NULL);
	}
	nsurl_unref(u);
	return 0;
}

/* __nspickfiles(input): show the file picker, soon after a tap or key */
static duk_ret_t nsweb_pick_files(duk_context *ctx)
{
#ifdef __webos__
	extern void webos_pick_files(struct dom_node *input);
	dom_node *n = nsweb_file_input(ctx, 0);
	html_content *c = n != NULL ? nsweb_node_html(n) : NULL;

	if (c != NULL && !c->webos_closed && nsweb_recent_input(c, 5000))
		webos_pick_files(n);
#endif
	return 0;
}

#ifdef __webos__
/* (framebuffer/webos.h) */
void webos_video_play(const char *url, const char *title,
		const char *referer);
void webos_video_message(const char *text);
int webos_video_status(void);

/* a page's sound is told of by the card (webos_audio.c) */
void nsweb_audio_event(struct html_content *c, unsigned int id,
		const char *what, double t, double dur)
{
	struct jsthread *th;
	duk_context *ctx;

	if (c == NULL || c->webos_closed || c->jsthread == NULL)
		return;
	th = c->jsthread;
	ctx = dukky_thread_enter(th);
	if (ctx == NULL)
		return;
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, "__nsaudioev");
	if (duk_is_function(ctx, -1)) {
		duk_push_number(ctx, id);
		duk_push_string(ctx, what);
		duk_push_number(ctx, t);
		duk_push_number(ctx, dur);
		(void) dukky_pcall(ctx, 4, true);
	}
	duk_pop_2(ctx);
	dukky_thread_leave(th);
}

/* its bar on the page */
void html_webos_redraw_node(struct html_content *c, struct dom_node *n)
{
	extern volatile int dukky_page_hidden;
	extern struct box *box_for_node(struct dom_node *node);
	struct box *b;

	if (dukky_page_hidden || c->webos_closed || c->layout == NULL)
		return;
	b = box_for_node(n);
	if (b != NULL && (b->flags & PLAY_BUTTON))
		html__redraw_a_box(c, b);
}

/* __nsaudio(node, id, "play", url, pieces, at, volume): soon after a tap, or
 * if the last sound was this page's; (node, id, what, value).  Whether it
 * was done.  "load" is "play" without starting it; 2: another page is
 * playing something. */
static duk_ret_t nsweb_audio(duk_context *ctx)
{
	extern bool webos_audio_owned(struct html_content *c);
	extern bool webos_audio_busy(struct html_content *c);
	extern void webos_audio_play(struct html_content *c,
			struct dom_node *node, unsigned int id,
			const char *url, const char *referer, bool pieces,
			double at, double volume, bool hold);
	extern void webos_audio_command(struct html_content *c,
			unsigned int id, const char *cmd, double value);
	dom_node *n = nsweb_node_arg(ctx, 0);
	html_content *c = n != NULL ? nsweb_node_html(n) : NULL;
	unsigned int id = duk_to_uint32(ctx, 1);
	const char *cmd = duk_to_string(ctx, 2);
	bool hold = strcmp(cmd, "load") == 0;
	uint64_t now;
	static uint64_t used;	/* the tap that began the last one */

	duk_push_boolean(ctx, false);
	if (c == NULL || c->webos_closed)
		return 1;
	if (!hold && strcmp(cmd, "play") != 0) {
		webos_audio_command(c, id, cmd, duk_to_number(ctx, 3));
	} else {
		nsu_getmonotonic_ms(&now);
		/* (a slow page may take longer to get its sound ready: one
		 * per tap then) */
		if (!webos_audio_owned(c) && (c->webos_tap_ms == 0 ||
				(now - c->webos_tap_ms > 8000 &&
				 (now - c->webos_tap_ms > 30000 ||
				  used == c->webos_tap_ms))))
			return 1;
		/* (another page's sound only gives way to one that plays) */
		if (hold && webos_audio_busy(c)) {
			duk_push_int(ctx, 2);
			return 1;
		}
		used = c->webos_tap_ms;
		webos_audio_play(c, n, id, duk_to_string(ctx, 3),
				nsurl_access(content_get_url(&c->base)),
				duk_to_boolean(ctx, 4), duk_to_number(ctx, 5),
				duk_to_number(ctx, 6), hold);
	}
	duk_push_boolean(ctx, true);
	return 1;
}

/* __nsvideo(url, title): play it in the Video Player, soon after a tap;
 * (null, text): tell the user text; (): the state, 0 none or over,
 * 1 being checked, 2 playing, 3 it could not be played.  A slow page may
 * take a while to get its video ready: one per tap then (modern.js sees to
 * it that the tap was on the video) */
static duk_ret_t nsweb_video(duk_context *ctx)
{
	static uint64_t used;	/* the tap that opened the last one */
	dom_node *n = nsweb_node_arg(ctx, 2);
	html_content *c = n != NULL ? nsweb_node_html(n) : NULL;
	uint64_t now;

	nsu_getmonotonic_ms(&now);
	if (duk_is_string(ctx, 1) && c != NULL && !c->webos_closed &&
	    c->webos_tap_ms != 0 && (now - c->webos_tap_ms < 5000 ||
	     (now - c->webos_tap_ms < 90000 && used != c->webos_tap_ms))) {
		if (duk_is_string(ctx, 0)) {
			used = c->webos_tap_ms;
			webos_video_play(duk_get_string(ctx, 0),
					duk_get_string(ctx, 1),
					nsurl_access(content_get_url(
							&c->base)));
		} else
			webos_video_message(duk_get_string(ctx, 1));
	}
	duk_push_int(ctx, webos_video_status());
	return 1;
}
#endif

/* A request body from script: bytes, or an array of form fields
 * [name, value, file name, type], the value being text, a file's number or
 * bytes.  NULL if it is neither or on failure. */
static struct fetch_multipart_data *nsweb_items(duk_context *ctx, duk_idx_t idx)
{
	struct fetch_multipart_data *list = NULL, **tail = &list, *d;
	const uint8_t *b;
	size_t bl;
	duk_size_t i, n;

	b = duk_qjs_get_bytes(ctx, idx, &bl);
	if (b != NULL) {
		d = calloc(1, sizeof *d);
		if (d == NULL)
			return NULL;
		d->whole = true;
		d->name = strdup("");
		d->value = strdup("");
		d->bytes = malloc(bl + 1);
		if (d->name == NULL || d->value == NULL || d->bytes == NULL) {
			fetch_multipart_data_destroy(d);
			return NULL;
		}
		if (bl > 0)
			memcpy(d->bytes, b, bl);
		d->bytes_len = bl;
		return d;
	}
	n = duk_get_length(ctx, idx);
	for (i = 0; i < n; i++) {
		bool ok = false;

		d = calloc(1, sizeof *d);
		if (d == NULL)
			break;
		duk_get_prop_index(ctx, idx, i);
		duk_get_prop_index(ctx, -1, 0);
		duk_get_prop_index(ctx, -2, 1);
		duk_get_prop_index(ctx, -3, 2);
		duk_get_prop_index(ctx, -4, 3);
		/* the field, its name, value, file name and type */
		d->name = strdup(duk_safe_to_string(ctx, -4));
		if (duk_is_string(ctx, -3)) {
			d->value = strdup(duk_get_string(ctx, -3));
			ok = true;
		} else {
			d->value = strdup(duk_safe_to_string(ctx, -2));
			d->mime = strdup(duk_safe_to_string(ctx, -1));
			d->file = true;
			if (duk_is_number(ctx, -3)) {
				const char *p = nsweb_file_path(ctx,
						duk_to_int(ctx, -3));
				if (p != NULL) {
					d->rawfile = strdup(p);
					ok = d->rawfile != NULL;
				}
			} else {
				bl = 0;
				b = duk_qjs_get_bytes(ctx, -3, &bl);
				d->rawfile = strdup("");
				d->bytes = malloc(bl + 1);
				ok = d->bytes != NULL && d->rawfile != NULL &&
						(b != NULL || bl == 0);
				if (ok && bl > 0)
					memcpy(d->bytes, b, bl);
				d->bytes_len = bl;
			}
		}
		duk_pop_n(ctx, 5);
		if (!ok || d->name == NULL || d->value == NULL) {
			fetch_multipart_data_destroy(d);
			fetch_multipart_data_destroy(list);
			return NULL;
		}
		*tail = d;
		tail = &d->next;
	}
	return list;
}

/* __nsfetch(id, method, url, body, headers): headers "Name: value" lines */
static duk_ret_t nsweb_fetch(duk_context *ctx)
{
	int id = duk_to_int(ctx, 0);
	char *method = strdup(duk_to_string(ctx, 1));
	const char *url = duk_to_string(ctx, 2);
	const char *hs = duk_is_string(ctx, 4) ? duk_get_string(ctx, 4) : "";
	struct nsweb_dreq *r;
	int n = 2, i = 0;
	const char *p;
	char *m;

	if (method == NULL)
		goto fail;
	for (m = method; *m; m++)
		*m = toupper((unsigned char)*m);
	r = calloc(1, sizeof(*r));
	if (r == NULL) {
		free(method);
		goto fail;
	}
	r->ctx = ctx;
	r->id = id;
	r->method = method;
#ifdef __webos__
	r->hc = nsweb_ctx_html(ctx);
#endif
	if (nsurl_create(url, &r->url) != NSERROR_OK) {
		r->url = NULL;
		nsweb_dreq_free(r);
		goto fail;
	}
	if (duk_is_string(ctx, 3)) {
		duk_size_t bl;
		const char *b = duk_safe_to_lstring(ctx, 3, &bl);
		r->body = malloc(bl + 1);
		if (r->body) {
			memcpy(r->body, b, bl);
			r->body[bl] = 0;
		}
	} else if (duk_is_object(ctx, 3) &&
		   (r->mp = nsweb_items(ctx, 3)) != NULL) {
		/* parts, or bytes */
	} else if (strcmp(method, "POST") == 0 || strcmp(method, "PUT") == 0 ||
		   strcmp(method, "PATCH") == 0) {
		r->body = strdup("");
	}
	for (p = hs; *p; p++)
		if (*p == '\n')
			n++;
	r->hdrs = calloc(n + 7, sizeof(char *));
	if (r->hdrs == NULL) {
		nsweb_dreq_free(r);
		goto fail;
	}
	for (p = hs; *p; ) {
		const char *e = strchr(p, '\n');
		size_t l = e ? (size_t)(e - p) : strlen(p);
		/* no CR/LF inside a header; name: value only; not the
		 * headers only the browser sets (Fetch: forbidden names) */
		if (l > 0 && memchr(p, '\r', l) == NULL && memchr(p, ':', l) != NULL &&
		    strncasecmp(p, "Referer:", 8) != 0 &&
		    strncasecmp(p, "Origin:", 7) != 0 &&
		    strncasecmp(p, "Sec-", 4) != 0 &&
		    strncasecmp(p, "X-NetSurf-", 10) != 0 &&
		    strncasecmp(p, "Host:", 5) != 0 &&
		    strncasecmp(p, "Cookie:", 7) != 0)
			r->hdrs[i++] = strndup(p, l);
		if (e == NULL)
			break;
		p = e + 1;
	}
	if (strcmp(method, "GET") != 0 && strcmp(method, "POST") != 0) {
		char mh[64];
		snprintf(mh, sizeof mh, "X-NetSurf-Method: %.40s", method);
		r->hdrs[i++] = strdup(mh);
	}
	/* what browsers add to a script's request: Referer by the default
	 * policy (strict-origin-when-cross-origin), Origin on cross-origin
	 * requests and on any but GET/HEAD, and its destination ("empty")
	 * for the Sec-Fetch-* headers */
	r->hdrs[i++] = strdup("X-NetSurf-Dest: empty");
	if (duk_to_boolean(ctx, 5))	/* credentials: "omit" and the like */
		r->hdrs[i++] = strdup("X-NetSurf-Cookies: none");
#ifdef __webos__
	if (r->hc != NULL && content_get_url(&r->hc->base) != NULL) {
		nsurl *pg = content_get_url(&r->hc->base);
		lwc_string *ps = nsurl_get_component(pg, NSURL_SCHEME);
		lwc_string *us = nsurl_get_component(r->url, NSURL_SCHEME);
		bool web = ps != NULL && (strcmp(lwc_string_data(ps), "https") == 0 ||
					  strcmp(lwc_string_data(ps), "http") == 0);
		bool down = ps != NULL && us != NULL &&
			strcmp(lwc_string_data(ps), "https") == 0 &&
			strcmp(lwc_string_data(us), "https") != 0;
		if (web) {
			char *po = NULL, *uo = NULL, *full = NULL;
			size_t pl = 0, ul = 0, fl = 0;
			const unsigned int ORIG = NSURL_SCHEME | NSURL_HOST | NSURL_PORT;
			bool same = false;
			if (nsurl_get(pg, ORIG, &po, &pl) == NSERROR_OK &&
			    nsurl_get(r->url, ORIG, &uo, &ul) == NSERROR_OK)
				same = pl == ul && strcasecmp(po, uo) == 0;
			if (po != NULL && !down) {
				if (same && nsurl_get(pg, NSURL_SCHEME | NSURL_HOST | NSURL_PORT |
						      NSURL_PATH | NSURL_QUERY, &full, &fl) == NSERROR_OK) {
					char *hd = malloc(fl + 10);
					if (hd) { snprintf(hd, fl + 10, "Referer: %s", full); r->hdrs[i++] = hd; }
				} else if (!same) {
					char *hd = malloc(pl + 12);
					if (hd) { snprintf(hd, pl + 12, "Referer: %s/", po); r->hdrs[i++] = hd; }
				}
			}
			if (po != NULL && (!same || (strcmp(method, "GET") != 0 &&
						    strcmp(method, "HEAD") != 0))) {
				char *hd = malloc(pl + 10);
				if (hd) { snprintf(hd, pl + 10, "Origin: %s", po); r->hdrs[i++] = hd; }
			}
			free(po);
			free(uo);
			free(full);
		}
		if (ps) lwc_string_unref(ps);
		if (us) lwc_string_unref(us);
	}
#endif
	r->hdrs[i] = NULL;
	if (!nsweb_dreq_start(r)) {
		nsweb_dreq_free(r);
		goto fail;
	}
	r->next = nsweb_dreqs;
	nsweb_dreqs = r;
	NSLOG(netsurf, INFO, "page fetch %d: %s %s", id, method, url);
	duk_push_true(ctx);
	return 1;
fail:
	duk_push_false(ctx);
	return 1;
}


/* ---- image loading for elements outside the box tree (new Image()) ---- */

struct nsweb_img {
	struct nsweb_img *next;
	duk_context *ctx;
	int id;
	hlcache_handle *handle;
	bool finished;
};

static struct nsweb_img *nsweb_imgs;
/* loaded ones, newest first: a canvas may draw them.  Only the file is
 * held; the image cache decodes it when it is drawn */
static struct nsweb_img *nsweb_kept;
#define NSWEB_KEPT_MAX 100
#define NSWEB_KEPT_BYTES (8 * 1024 * 1024)

static void nsweb_img_unlink(struct nsweb_img *r)
{
	struct nsweb_img **pp;
	for (pp = &nsweb_imgs; *pp != NULL; pp = &(*pp)->next) {
		if (*pp == r) {
			*pp = r->next;
			return;
		}
	}
}

static void nsweb_img_release(void *p)
{
	struct nsweb_img *r = p;
	if (r->handle != NULL)
		hlcache_handle_release(r->handle);
	free(r);
}

/* keeps a loaded image, and lets go of old ones beyond the limits */
static void nsweb_img_keep(struct nsweb_img *r)
{
	struct nsweb_img **pp;
	size_t total = 0;
	int n = 0;
	r->next = nsweb_kept;
	nsweb_kept = r;
	for (pp = &nsweb_kept; *pp != NULL; ) {
		struct nsweb_img *k = *pp;
		size_t l = 0;
		(void) content_get_source_data(k->handle, &l);
		total += l;
		if (k != r && (++n >= NSWEB_KEPT_MAX || total > NSWEB_KEPT_BYTES)) {
			*pp = k->next;
			guit->misc->schedule(0, nsweb_img_release, k);
		} else {
			pp = &k->next;
		}
	}
}

/* the pixels of a kept image */
static struct bitmap *nsweb_img_bitmap(duk_context *ctx, int id)
{
	struct nsweb_img *r;
	for (r = nsweb_kept; r != NULL; r = r->next)
		if (r->id == id && r->ctx == ctx)
			return content_get_bitmap(r->handle);
	return NULL;
}

static void nsweb_img_deliver(struct nsweb_img *r, bool ok, int w, int h)
{
	duk_context *ctx = r->ctx;
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, "__nsimg_done");
	if (!duk_is_function(ctx, -1)) {
		duk_pop_2(ctx);
		return;
	}
	duk_push_int(ctx, r->id);
	duk_push_boolean(ctx, ok);
	duk_push_int(ctx, w);
	duk_push_int(ctx, h);
	(void) dukky_pcall(ctx, 4, true);
	duk_pop_2(ctx);
}

static nserror nsweb_img_cb(hlcache_handle *handle, const hlcache_event *event,
		void *pw)
{
	struct nsweb_img *r = pw;

	if (r->finished)
		return NSERROR_OK;
	switch (event->type) {
	case CONTENT_MSG_DONE:
		r->finished = true;
		nsweb_img_unlink(r);
		r->handle = handle;
		nsweb_img_keep(r);
		nsweb_img_deliver(r, true, content_get_width(handle),
				  content_get_height(handle));
		break;
	case CONTENT_MSG_ERROR:
		r->finished = true;
		nsweb_img_unlink(r);
		nsweb_img_deliver(r, false, 0, 0);
		guit->misc->schedule(0, nsweb_img_release, r);
		break;
	default:
		break;
	}
	return NSERROR_OK;
}

/* __nsimg(id, url): load url as an image; calls __nsimg_done(id, ok, w, h) */
static duk_ret_t nsweb_img(duk_context *ctx)
{
	int id = duk_to_int(ctx, 0);
	const char *url = duk_to_string(ctx, 1);
	struct nsweb_img *r;
	nsurl *u;
	nserror err;

	if (nsurl_create(url, &u) != NSERROR_OK) {
		duk_push_boolean(ctx, 0);
		return 1;
	}
	r = calloc(1, sizeof(*r));
	if (r == NULL) {
		nsurl_unref(u);
		duk_push_boolean(ctx, 0);
		return 1;
	}
	r->ctx = ctx;
	r->id = id;
	r->next = nsweb_imgs;
	nsweb_imgs = r;
	err = hlcache_handle_retrieve(u, HLCACHE_RETRIEVE_SNIFF_TYPE, NULL, NULL,
			nsweb_img_cb, r, NULL, CONTENT_IMAGE, &r->handle);
	nsurl_unref(u);
	if (err != NSERROR_OK) {
		if (!r->finished)
			nsweb_img_unlink(r);
		if (r->handle == NULL) {
			free(r);
			duk_push_boolean(ctx, 0);
			return 1;
		}
	}
	duk_push_true(ctx);
	return 1;
}

/* __nsdecode(bytes): UTF-8 bytes (ArrayBuffer or view) to a string */
static duk_ret_t nsweb_decode(duk_context *ctx)
{
	size_t len = 0;
	const uint8_t *p = duk_qjs_get_bytes(ctx, 0, &len);
	if (len >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) {
		p += 3;
		len -= 3;
	}
	duk_push_lstring(ctx, p ? (const char *)p : "", p ? len : 0);
	return 1;
}

/* __nsdigest(bits, bytes): SHA-1 (bits 1), 256, 384 or 512 of the bytes */
static duk_ret_t nsweb_digest(duk_context *ctx)
{
	unsigned char md[SHA512_DIGEST_LENGTH];
	size_t len = 0;
	int bits = duk_to_int(ctx, 0);
	const uint8_t *p = duk_qjs_get_bytes(ctx, 1, &len);

	if (p == NULL) {
		p = md;		/* (nothing is read) */
		len = 0;
	}
	switch (bits) {
	case 1: SHA1(p, len, md); break;
	case 256: SHA256(p, len, md); break;
	case 384: SHA384(p, len, md); break;
	case 512: SHA512(p, len, md); break;
	default: return 0;
	}
	duk_qjs_push_bytes(ctx, md, bits == 1 ? 20 : bits / 8);
	return 1;
}

static const EVP_MD *nsweb_md(int bits)
{
	switch (bits) {
	case 1: return EVP_sha1();
	case 256: return EVP_sha256();
	case 384: return EVP_sha384();
	case 512: return EVP_sha512();
	}
	return NULL;
}

/* __nsaes(encrypt, mode, key, iv, data, aad, tag bytes): AES in mode "gcm"
 * (the tag follows the encrypted bytes), "cbc" or "ctr"; undefined if that
 * fails, as when what is decrypted was tampered with */
static duk_ret_t nsweb_aes(duk_context *ctx)
{
	int enc = duk_to_boolean(ctx, 0), n = 0, m = 0, ok;
	const char *mode = duk_to_string(ctx, 1);
	size_t klen = 0, ivlen = 0, len = 0, alen = 0;
	const uint8_t *key = duk_qjs_get_bytes(ctx, 2, &klen);
	const uint8_t *iv = duk_qjs_get_bytes(ctx, 3, &ivlen);
	const uint8_t *in = duk_qjs_get_bytes(ctx, 4, &len);
	const uint8_t *aad = duk_qjs_get_bytes(ctx, 5, &alen);
	int tag = duk_to_int(ctx, 6);
	bool gcm = strcmp(mode, "gcm") == 0, cbc = strcmp(mode, "cbc") == 0;
	const EVP_CIPHER *ci;
	EVP_CIPHER_CTX *c;
	uint8_t *out, none = 0;

	if (key == NULL || iv == NULL || ivlen == 0 ||
	    (klen != 16 && klen != 24 && klen != 32) ||
	    (!gcm && ivlen != 16) || len > 0x10000000 || alen > 0x10000000 ||
	    (gcm && (tag < 4 || tag > 16)))
		return 0;
	if (in == NULL) {
		in = &none;
		len = 0;
	}
	if (gcm && !enc) {
		if (len < (size_t) tag)
			return 0;
		len -= tag;
	}
	if (gcm)
		ci = klen == 16 ? EVP_aes_128_gcm() :
			klen == 24 ? EVP_aes_192_gcm() : EVP_aes_256_gcm();
	else if (cbc)
		ci = klen == 16 ? EVP_aes_128_cbc() :
			klen == 24 ? EVP_aes_192_cbc() : EVP_aes_256_cbc();
	else
		ci = klen == 16 ? EVP_aes_128_ctr() :
			klen == 24 ? EVP_aes_192_ctr() : EVP_aes_256_ctr();
	out = malloc(len + 32);
	c = EVP_CIPHER_CTX_new();
	ok = out != NULL && c != NULL &&
		EVP_CipherInit_ex(c, ci, NULL, NULL, NULL, enc) == 1 &&
		(!gcm || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_IVLEN,
				(int) ivlen, NULL) == 1) &&
		EVP_CipherInit_ex(c, NULL, NULL, key, iv, enc) == 1 &&
		(!gcm || enc || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG,
				tag, (void *) (in + len)) == 1) &&
		(!gcm || aad == NULL || alen == 0 ||
		 EVP_CipherUpdate(c, NULL, &n, aad, (int) alen) == 1);
	n = 0;
	ok = ok && (len == 0 ||
			EVP_CipherUpdate(c, out, &n, in, (int) len) == 1) &&
		EVP_CipherFinal_ex(c, out + n, &m) == 1;
	n += m;
	if (ok && gcm && enc) {
		ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, tag,
				out + n) == 1;
		n += tag;
	}
	if (ok)
		duk_qjs_push_bytes(ctx, out, n);
	EVP_CIPHER_CTX_free(c);
	free(out);
	return ok ? 1 : 0;
}

/* __nshmac(bits, key, bytes) */
static duk_ret_t nsweb_hmac(duk_context *ctx)
{
	const EVP_MD *md = nsweb_md(duk_to_int(ctx, 0));
	size_t klen = 0, len = 0;
	const uint8_t *key = duk_qjs_get_bytes(ctx, 1, &klen);
	const uint8_t *in = duk_qjs_get_bytes(ctx, 2, &len);
	unsigned char out[EVP_MAX_MD_SIZE], none = 0;
	unsigned int n = 0;

	if (md == NULL || klen > 0x10000000 ||
	    HMAC(md, key != NULL ? key : &none, (int) klen,
			in != NULL ? in : &none, len, out, &n) == NULL)
		return 0;
	duk_qjs_push_bytes(ctx, out, n);
	return 1;
}

/* __nspbkdf2(bits, password, salt, iterations, bytes wanted) */
static duk_ret_t nsweb_pbkdf2(duk_context *ctx)
{
	const EVP_MD *md = nsweb_md(duk_to_int(ctx, 0));
	size_t plen = 0, slen = 0;
	const uint8_t *pw = duk_qjs_get_bytes(ctx, 1, &plen);
	const uint8_t *salt = duk_qjs_get_bytes(ctx, 2, &slen);
	int iter = duk_to_int(ctx, 3), want = duk_to_int(ctx, 4);
	unsigned char *out, none = 0;
	bool ok;

	if (md == NULL || iter < 1 || want < 1 || want > 65536 ||
	    plen > 0x10000000 || slen > 0x10000000 ||
	    (out = malloc(want)) == NULL)
		return 0;
	ok = PKCS5_PBKDF2_HMAC(pw != NULL ? (const char *) pw :
			(const char *) &none, (int) plen,
			salt != NULL ? salt : &none, (int) slen,
			iter, md, want, out) == 1;
	if (ok)
		duk_qjs_push_bytes(ctx, out, want);
	free(out);
	return ok ? 1 : 0;
}

/* __nsads(): whether the user allowed adverts on this site */
static duk_ret_t nsweb_ads(duk_context *ctx)
{
#ifdef __webos__
	duk_push_boolean(ctx, site_ads_page_allowed());
#else
	duk_push_boolean(ctx, 0);
#endif
	return 1;
}

/* __nsordered(script[, on]): whether script.async was set to false; on
 * sets that.  Kept with the element, for html/script.c */
static duk_ret_t nsweb_ordered(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	void *old = NULL;

	if (n == NULL)
		return 0;
	if (duk_is_boolean(ctx, 1))
		dom_node_set_user_data(n, html_script_ordered_key(),
				duk_get_boolean(ctx, 1) ? (void *) 1 : NULL,
				NULL, &old);
	else
		dom_node_get_user_data(n, html_script_ordered_key(), &old);
	duk_push_boolean(ctx, old != NULL);
	return 1;
}

/* __nsencode(string): string to a UTF-8 ArrayBuffer */
static duk_ret_t nsweb_encode(duk_context *ctx)
{
	duk_size_t len = 0;
	const char *s = duk_safe_to_lstring(ctx, 0, &len);
	duk_qjs_push_bytes(ctx, s, len);
	return 1;
}

/* __nsrandom(n): n bytes from the system's secure generator */
static duk_ret_t nsweb_random(duk_context *ctx)
{
	int n = duk_to_int(ctx, 0);
	uint8_t buf[65536];
	FILE *f;
	size_t got = 0;
	if (n < 0) n = 0;
	if (n > (int)sizeof buf) n = sizeof buf;
	f = fopen("/dev/urandom", "rb");
	if (f != NULL) {
		got = fread(buf, 1, n, f);
		fclose(f);
	}
	if ((int)got != n)
		return duk_error(ctx, DUK_ERR_ERROR, "no secure random source");
	duk_qjs_push_bytes(ctx, buf, n);
	return 1;
}

/* __nsatob(s) / __nsbtoa(s): base64 natively (bot checks decode
 * hundreds of KB; the JS version took seconds).  Strings are binary
 * strings (code points 0-255, UTF-8 here); null means the input is not
 * valid, for the caller to throw InvalidCharacterError. */
static duk_ret_t nsweb_atob(duk_context *ctx)
{
	duk_size_t len = 0, i;
	const unsigned char *s = (const unsigned char *)
			duk_safe_to_lstring(ctx, 0, &len);
	unsigned char *out;
	size_t o = 0, n = 0;
	uint32_t acc = 0;
	int bits = 0, pad = 0;

	out = malloc(len / 4 * 6 + 8);	/* each byte at most 2 in UTF-8 */
	if (out == NULL)
		return duk_error(ctx, DUK_ERR_ERROR, "out of memory");
	for (i = 0; i < len; i++) {
		unsigned c = s[i];
		int v;
		if (c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r')
			continue;
		if (c == '=') {
			pad++;
			continue;
		}
		if (pad)
			goto bad;	/* data after padding */
		if (c >= 'A' && c <= 'Z') v = c - 'A';
		else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
		else if (c >= '0' && c <= '9') v = c - '0' + 52;
		else if (c == '+') v = 62;
		else if (c == '/') v = 63;
		else goto bad;
		n++;
		acc = (acc << 6) | (uint32_t) v;
		bits += 6;
		if (bits >= 8) {
			unsigned b;
			bits -= 8;
			b = (acc >> bits) & 0xff;
			if (b < 0x80) {
				out[o++] = b;
			} else {
				out[o++] = 0xc0 | (b >> 6);
				out[o++] = 0x80 | (b & 0x3f);
			}
		}
	}
	/* forgiving-base64: length (with padding) a multiple of 4, or
	 * unpadded with a remainder of 2 or 3 */
	if (n % 4 == 1 || (pad && ((n + pad) % 4 != 0 || pad > 2)))
		goto bad;
	duk_push_lstring(ctx, (const char *) out, o);
	free(out);
	return 1;
bad:
	free(out);
	duk_push_null(ctx);
	return 1;
}

static duk_ret_t nsweb_btoa(duk_context *ctx)
{
	static const char k[] =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	duk_size_t len = 0, i;
	const unsigned char *s = (const unsigned char *)
			duk_safe_to_lstring(ctx, 0, &len);
	unsigned char *bytes;
	char *out;
	size_t nb = 0, o = 0, j;

	bytes = malloc(len + 1);
	out = malloc((len + 2) / 3 * 4 + 4);
	if (bytes == NULL || out == NULL) {
		free(bytes);
		free(out);
		return duk_error(ctx, DUK_ERR_ERROR, "out of memory");
	}
	/* UTF-8 back to code points; above 0xff is not a binary string */
	for (i = 0; i < len; i++) {
		unsigned c = s[i];
		if (c < 0x80) {
			bytes[nb++] = c;
		} else if ((c & 0xe0) == 0xc0 && i + 1 < len &&
			   (c & 0x1f) <= 3) {
			bytes[nb++] = ((c & 0x1f) << 6) | (s[++i] & 0x3f);
		} else {
			free(bytes);
			free(out);
			duk_push_null(ctx);
			return 1;
		}
	}
	for (j = 0; j + 2 < nb; j += 3) {
		uint32_t v = (bytes[j] << 16) | (bytes[j + 1] << 8) | bytes[j + 2];
		out[o++] = k[v >> 18];
		out[o++] = k[(v >> 12) & 63];
		out[o++] = k[(v >> 6) & 63];
		out[o++] = k[v & 63];
	}
	if (nb - j == 1) {
		uint32_t v = bytes[j] << 16;
		out[o++] = k[v >> 18];
		out[o++] = k[(v >> 12) & 63];
		out[o++] = '=';
		out[o++] = '=';
	} else if (nb - j == 2) {
		uint32_t v = (bytes[j] << 16) | (bytes[j + 1] << 8);
		out[o++] = k[v >> 18];
		out[o++] = k[(v >> 12) & 63];
		out[o++] = k[(v >> 6) & 63];
		out[o++] = '=';
	}
	duk_push_lstring(ctx, out, o);
	free(bytes);
	free(out);
	return 1;
}

/* ---- canvas 2D drawing (the pixel work behind modern.js's context) ----
 *
 * The canvas bitmap is RGBA, not premultiplied (as ImageData).  Paths,
 * transforms and styles live in JavaScript; these draw already-flattened
 * polygons (anti-aliased: 4 sub-rows, exact horizontal coverage), text
 * from FreeType glyph coverage, images, and encode PNG for toDataURL. */

#include <math.h>
#include <zlib.h>
#include "netsurf/bitmap.h"
#include "netsurf/layout.h"
#include "netsurf/plot_style.h"
#include "content/handlers/css/utils.h"

extern int framebuffer_text_mask(const struct plot_font_style *fstyle,
		const char *text, size_t length,
		uint8_t *mask, int w, int h, int x, int y);

static dom_node *nsweb_node_arg(duk_context *ctx, duk_idx_t idx);

struct cv_target {
	dom_node *node;
	struct bitmap *bm;
	uint8_t *buf;
	int w, h, stride;
	int cx0, cy0, cx1, cy1;		/* clip, inside the bitmap */
};

/* canvases drawn to since the last redraw: one redraw each, after the
 * script (a chart draws hundreds of shapes) */
#define CV_PENDING_MAX 32
static dom_node *cv_pending[CV_PENDING_MAX];
static int cv_npending;

static void cv_redraw_node(dom_node *node)
{
	struct box *box = NULL;
	html_content *htmlc = NULL;
	dom_document *doc = NULL;

	if (dom_node_get_user_data(node, corestring_dom___ns_key_box_node_data,
				   &box) != DOM_NO_ERR || box == NULL)
		return;
	if (dom_node_get_owner_document(node, &doc) != DOM_NO_ERR ||
	    doc == NULL)
		return;
	if (dom_node_get_user_data(doc,
			corestring_dom___ns_key_html_content_data,
			&htmlc) == DOM_NO_ERR && htmlc != NULL)
		html__redraw_a_box(htmlc, box);
	dom_node_unref(doc);
}

static void cv_flush(void *p)
{
	int i, n = cv_npending;
	(void) p;
	cv_npending = 0;
	for (i = 0; i < n; i++) {
		cv_redraw_node(cv_pending[i]);
		dom_node_unref(cv_pending[i]);
	}
}

static void cv_changed(struct cv_target *t)
{
	int i;
	guit->bitmap->modified(t->bm);
	for (i = 0; i < cv_npending; i++)
		if (cv_pending[i] == t->node)
			return;
	if (cv_npending == CV_PENDING_MAX)
		cv_flush(NULL);
	cv_pending[cv_npending++] = dom_node_ref(t->node);
	if (cv_npending == 1)
		guit->misc->schedule(0, cv_flush, NULL);
}

/* the canvas element's bitmap; clip from 4 numbers at idx (optional) */
static bool cv_target(duk_context *ctx, duk_idx_t el, duk_idx_t clip,
		      struct cv_target *t)
{
	memset(t, 0, sizeof(*t));
	t->node = nsweb_node_arg(ctx, el);
	if (t->node == NULL ||
	    dom_node_get_user_data(t->node,
			corestring_dom___ns_key_canvas_node_data,
			&t->bm) != DOM_NO_ERR || t->bm == NULL)
		return false;
	t->buf = guit->bitmap->get_buffer(t->bm);
	t->w = guit->bitmap->get_width(t->bm);
	t->h = guit->bitmap->get_height(t->bm);
	t->stride = guit->bitmap->get_rowstride(t->bm);
	if (t->buf == NULL || t->w <= 0 || t->h <= 0)
		return false;
	t->cx0 = 0; t->cy0 = 0; t->cx1 = t->w; t->cy1 = t->h;
	if (clip >= 0 && duk_is_number(ctx, clip)) {
		int a = (int) floor(duk_to_number(ctx, clip));
		int b = (int) floor(duk_to_number(ctx, clip + 1));
		int c = (int) ceil(duk_to_number(ctx, clip + 2));
		int d = (int) ceil(duk_to_number(ctx, clip + 3));
		if (a > t->cx0) t->cx0 = a;
		if (b > t->cy0) t->cy0 = b;
		if (c < t->cx1) t->cx1 = c;
		if (d < t->cy1) t->cy1 = d;
	}
	return t->cx0 < t->cx1 && t->cy0 < t->cy1;
}

/* blend colour r,g,b at alpha a (0-255) into a pixel; mode 0 source-over,
 * 1 destination-out (clearRect, erasing), 2 copy */
static inline void cv_blend(uint8_t *px, int r, int g, int b, int a, int mode)
{
	int da = px[3];
	if (a <= 0)
		return;
	if (mode == 1) {
		px[3] = (uint8_t)(da * (255 - a) / 255);
		if (px[3] == 0)	/* transparent black */
			px[0] = px[1] = px[2] = 0;
		return;
	}
	if (mode == 2 || a >= 255 || da == 0) {
		if (mode != 2 && a < 255 && da == 0) {
			px[0] = r; px[1] = g; px[2] = b; px[3] = a;
			return;
		}
		px[0] = r; px[1] = g; px[2] = b; px[3] = a;
		return;
	}
	{
		/* out = src*a + dst*da*(1-a), over oa (non-premultiplied) */
		int dw = da * (255 - a) / 255;	/* dst weight */
		int oa = a + dw;
		px[0] = (uint8_t)((r * a + px[0] * dw) / oa);
		px[1] = (uint8_t)((g * a + px[1] * dw) / oa);
		px[2] = (uint8_t)((b * a + px[2] * dw) / oa);
		px[3] = (uint8_t)oa;
	}
}

struct cv_edge {
	float x0, y0, x1, y1;	/* y0 < y1 */
	float dxdy;
	int dir;
};

static int cv_edge_cmp(const void *a, const void *b)
{
	float ya = ((const struct cv_edge *)a)->y0;
	float yb = ((const struct cv_edge *)b)->y0;
	return ya < yb ? -1 : ya > yb;
}

struct cv_cross { float x; int dir; };

/* __nscv_fill(canvas, polys, r, g, b, a(0-1), evenodd, mode,
 *             clipx0, clipy0, clipx1, clipy1)
 * polys: [n, x, y, x, y, ..., n, x, y, ...] in canvas pixels */
static duk_ret_t nsweb_cv_fill(duk_context *ctx)
{
	struct cv_target t;
	struct cv_edge *e = NULL;
	struct cv_edge **act = NULL;
	struct cv_cross *cr = NULL;
	float *cov = NULL;
	float *pts = NULL;
	duk_size_t len, i;
	int ne = 0, nact = 0, next = 0, ncap, r, g, b, mode, y, ymin, ymax;
	float alpha, fymin = 1e30f, fymax = -1e30f;
	bool evenodd;

	if (!cv_target(ctx, 0, 8, &t) || !duk_is_object(ctx, 1))
		return 0;
	r = duk_to_int(ctx, 2) & 255;
	g = duk_to_int(ctx, 3) & 255;
	b = duk_to_int(ctx, 4) & 255;
	alpha = (float) duk_to_number(ctx, 5);
	evenodd = duk_to_boolean(ctx, 6);
	mode = duk_to_int(ctx, 7);
	if (!(alpha > 0))
		return 0;
	if (alpha > 1)
		alpha = 1;

	len = duk_get_length(ctx, 1);
	if (len < 7 || len > 4000000)
		return 0;
	pts = malloc(len * sizeof(float));
	e = malloc(len / 2 * sizeof(struct cv_edge) + sizeof(struct cv_edge));
	if (pts == NULL || e == NULL)
		goto out;
	for (i = 0; i < len; i++) {
		duk_get_prop_index(ctx, 1, (duk_uarridx_t) i);
		pts[i] = (float) duk_to_number(ctx, -1);
		duk_pop(ctx);
	}
	/* edges of each closed polygon */
	for (i = 0; i < len; ) {
		int n = (int) pts[i++], k;
		if (n < 0 || i + (duk_size_t) n * 2 > len)
			break;
		for (k = 0; k < n; k++) {
			float x0 = pts[i + k * 2], y0 = pts[i + k * 2 + 1];
			int k1 = (k + 1) % n;
			float x1 = pts[i + k1 * 2], y1 = pts[i + k1 * 2 + 1];
			struct cv_edge *ed;
			if (y0 == y1 || !isfinite(x0) || !isfinite(y0) ||
			    !isfinite(x1) || !isfinite(y1))
				continue;
			ed = &e[ne++];
			if (y0 < y1) {
				ed->x0 = x0; ed->y0 = y0; ed->x1 = x1; ed->y1 = y1;
				ed->dir = 1;
			} else {
				ed->x0 = x1; ed->y0 = y1; ed->x1 = x0; ed->y1 = y0;
				ed->dir = -1;
			}
			ed->dxdy = (ed->x1 - ed->x0) / (ed->y1 - ed->y0);
			if (ed->y0 < fymin) fymin = ed->y0;
			if (ed->y1 > fymax) fymax = ed->y1;
		}
		i += (duk_size_t) n * 2;
	}
	if (ne == 0)
		goto out;
	qsort(e, ne, sizeof(*e), cv_edge_cmp);
	ymin = (int) floorf(fymin);
	ymax = (int) ceilf(fymax);
	if (ymin < t.cy0) ymin = t.cy0;
	if (ymax > t.cy1) ymax = t.cy1;
	ncap = ne;
	act = malloc(ncap * sizeof(*act));
	cr = malloc(ncap * sizeof(*cr));
	cov = calloc(t.w + 2, sizeof(float));
	if (act == NULL || cr == NULL || cov == NULL)
		goto out;

	for (y = ymin; y < ymax; y++) {
		int s, xlo = t.cx1, xhi = t.cx0 - 1, x;
		for (s = 0; s < 4; s++) {
			float sy = y + (s + 0.5f) * 0.25f;
			int k, nc = 0, w = 0;
			/* active edges: y0 <= sy < y1 */
			while (next < ne && e[next].y0 <= sy)
				act[nact++] = &e[next++];
			for (k = 0; k < nact; ) {
				if (act[k]->y1 <= sy) {
					act[k] = act[--nact];
					continue;
				}
				if (act[k]->y0 <= sy) {
					cr[nc].x = act[k]->x0 +
						(sy - act[k]->y0) * act[k]->dxdy;
					cr[nc].dir = act[k]->dir;
					nc++;
				}
				k++;
			}
			/* sort crossings by x (few: insertion sort) */
			for (k = 1; k < nc; k++) {
				struct cv_cross c = cr[k];
				int j = k - 1;
				while (j >= 0 && cr[j].x > c.x) {
					cr[j + 1] = cr[j];
					j--;
				}
				cr[j + 1] = c;
			}
			for (k = 0; k + 1 < nc; k++) {
				float xa, xb;
				int ia, ib;
				w += evenodd ? 1 : cr[k].dir;
				if (evenodd ? !(w & 1) : w == 0)
					continue;
				xa = cr[k].x; xb = cr[k + 1].x;
				if (xa < t.cx0) xa = (float) t.cx0;
				if (xb > t.cx1) xb = (float) t.cx1;
				if (xb <= xa)
					continue;
				ia = (int) xa; ib = (int) xb;
				if (ia < xlo) xlo = ia;
				if (ib > xhi) xhi = ib;
				if (ia == ib) {
					cov[ia] += (xb - xa) * 0.25f;
				} else {
					int q;
					cov[ia] += (ia + 1 - xa) * 0.25f;
					for (q = ia + 1; q < ib; q++)
						cov[q] += 0.25f;
					if (ib < t.cx1)
						cov[ib] += (xb - ib) * 0.25f;
				}
			}
		}
		if (xhi >= t.cx1)
			xhi = t.cx1 - 1;
		for (x = xlo; x <= xhi; x++) {
			float c = cov[x];
			cov[x] = 0;
			if (c > 0.002f) {
				int a8 = (int)((c > 1 ? 1 : c) * alpha * 255 + 0.5f);
				cv_blend(t.buf + y * t.stride + x * 4, r, g, b,
					 a8, mode);
			}
		}
		if (xhi + 1 < t.w + 2)
			cov[xhi + 1] = 0;
	}
	cv_changed(&t);
out:
	free(pts); free(e); free(act); free(cr); free(cov);
	return 0;
}

/* a font style from (px, weight, italic, generic family) */
static void cv_font(plot_font_style_t *fs, double px, int weight, bool italic,
		    int family)
{
	int dpi = FIXTOINT(nscss_screen_dpi);
	memset(fs, 0, sizeof(*fs));
	if (dpi <= 0)
		dpi = 90;
	if (px < 1) px = 1;
	if (px > 400) px = 400;
	fs->families = NULL;
	fs->family = (family >= 0 && family < PLOT_FONT_FAMILY_COUNT) ?
			(plot_font_generic_family_t) family :
			PLOT_FONT_FAMILY_SANS_SERIF;
	fs->size = (plot_style_fixed)(px * 72.0 * PLOT_STYLE_SCALE / dpi);
	fs->weight = weight < 100 ? 400 : (weight > 900 ? 900 : weight);
	fs->flags = italic ? FONTF_ITALIC : FONTF_NONE;
	fs->foreground = 0;
	fs->background = 0xffffff;
}

/* __nscv_measure(text, px, weight, italic, family): advance width */
static duk_ret_t nsweb_cv_measure(duk_context *ctx)
{
	duk_size_t len;
	const char *s = duk_safe_to_lstring(ctx, 0, &len);
	plot_font_style_t fs;
	int w = 0;
	cv_font(&fs, duk_to_number(ctx, 1), duk_to_int(ctx, 2),
		duk_to_boolean(ctx, 3), duk_to_int(ctx, 4));
	if (len > 0)
		guit->layout->width(&fs, s, len, &w);
	duk_push_int(ctx, w);
	return 1;
}

/* __nscv_text(canvas, text, x, y(baseline), px, weight, italic, family,
 *             r, g, b, a, mode, clip x0, y0, x1, y1) */
static duk_ret_t nsweb_cv_text(duk_context *ctx)
{
	struct cv_target t;
	duk_size_t len;
	const char *s;
	plot_font_style_t fs;
	double px;
	int tw = 0, mw, mh, ox, by, x0, y0, i, j, r, g, b, mode;
	float alpha;
	uint8_t *mask;

	if (!cv_target(ctx, 0, 13, &t))
		return 0;
	s = duk_safe_to_lstring(ctx, 1, &len);
	px = duk_to_number(ctx, 4);
	cv_font(&fs, px, duk_to_int(ctx, 5), duk_to_boolean(ctx, 6),
		duk_to_int(ctx, 7));
	r = duk_to_int(ctx, 8) & 255;
	g = duk_to_int(ctx, 9) & 255;
	b = duk_to_int(ctx, 10) & 255;
	alpha = (float) duk_to_number(ctx, 11);
	mode = duk_to_int(ctx, 12);
	if (len == 0 || len > 100000 || !(alpha > 0))
		return 0;
	if (px < 1) px = 1;
	if (px > 400) px = 400;
	guit->layout->width(&fs, s, len, &tw);
	ox = (int)(px / 2) + 2;
	by = (int)(px * 1.3) + 2;
	mw = tw + 2 * ox;
	mh = (int)(px * 2) + 4;
	if (mw <= 0 || mh <= 0 || (size_t) mw * mh > 16 * 1024 * 1024)
		return 0;
	mask = calloc((size_t) mw * mh, 1);
	if (mask == NULL)
		return 0;
	framebuffer_text_mask(&fs, s, len, mask, mw, mh, ox, by);
	x0 = (int) floor(duk_to_number(ctx, 2) + 0.5) - ox;
	y0 = (int) floor(duk_to_number(ctx, 3) + 0.5) - by;
	for (j = 0; j < mh; j++) {
		int y = y0 + j;
		if (y < t.cy0 || y >= t.cy1)
			continue;
		for (i = 0; i < mw; i++) {
			int x = x0 + i, m = mask[j * mw + i];
			if (m == 0 || x < t.cx0 || x >= t.cx1)
				continue;
			cv_blend(t.buf + y * t.stride + x * 4, r, g, b,
				 (int)(m * alpha + 0.5f), mode);
		}
	}
	free(mask);
	cv_changed(&t);
	return 0;
}

/* the bitmap behind an image source: a canvas, or an <img> laid out */
static struct bitmap *cv_source_bitmap(duk_context *ctx, duk_idx_t idx)
{
	dom_node *n;
	struct bitmap *bm = NULL;
	struct box *box = NULL;

	if (duk_is_number(ctx, idx))	/* loaded by __nsimg */
		return nsweb_img_bitmap(ctx, duk_to_int(ctx, idx));
	n = nsweb_node_arg(ctx, idx);
	if (n == NULL)
		return NULL;
	if (dom_node_get_user_data(n, corestring_dom___ns_key_canvas_node_data,
				   &bm) == DOM_NO_ERR && bm != NULL)
		return bm;
	if (dom_node_get_user_data(n, corestring_dom___ns_key_box_node_data,
				   &box) == DOM_NO_ERR && box != NULL &&
	    box->object != NULL)
		return content_get_bitmap(box->object);
	return NULL;
}

/* __nsimgstate(img): the state of an <img> NetSurf loads for its layout:
 * -1 not laid out (no box or object), -2 loading, -3 failed, else
 * width * 65536 + height of the decoded image */
static duk_ret_t nsweb_imgstate(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	struct box *box = NULL;
	content_status st;
	int w, h;

	if (n == NULL ||
	    dom_node_get_user_data(n, corestring_dom___ns_key_box_node_data,
				   &box) != DOM_NO_ERR || box == NULL ||
	    box->object == NULL) {
		duk_push_int(ctx, -1);
		return 1;
	}
	st = content_get_status(box->object);
	if (st == CONTENT_STATUS_ERROR) {
		duk_push_int(ctx, -3);
		return 1;
	}
	if (st != CONTENT_STATUS_DONE && st != CONTENT_STATUS_READY) {
		duk_push_int(ctx, -2);
		return 1;
	}
	w = content_get_width(box->object);
	h = content_get_height(box->object);
	if (w <= 0 || h <= 0 || w > 32767 || h > 65535) {
		duk_push_int(ctx, -3);
		return 1;
	}
	duk_push_number(ctx, (double) w * 65536 + h);
	return 1;
}

/* __nscv_image(canvas, source, sx, sy, sw, sh, dx, dy, dw, dh, alpha,
 *              mode, clip x0, y0, x1, y1): nearest-neighbour scaling;
 * returns false if the source has no pixels (yet) */
static duk_ret_t nsweb_cv_image(duk_context *ctx)
{
	struct cv_target t;
	struct bitmap *src = cv_source_bitmap(ctx, 1);
	const uint8_t *sb;
	double sx, sy, sw, sh, dx, dy, dw, dh;
	int sW, sH, sS, x, y, xa, xb, ya, yb, mode;
	bool opaque;
	float alpha;

	if (src == NULL || !cv_target(ctx, 0, 12, &t)) {
		duk_push_false(ctx);
		return 1;
	}
	sb = guit->bitmap->get_buffer(src);
	sW = guit->bitmap->get_width(src);
	sH = guit->bitmap->get_height(src);
	sS = guit->bitmap->get_rowstride(src);
	opaque = guit->bitmap->get_opaque(src);
	if (sb == NULL || sW <= 0 || sH <= 0) {
		duk_push_false(ctx);
		return 1;
	}
	sx = duk_to_number(ctx, 2); sy = duk_to_number(ctx, 3);
	sw = duk_to_number(ctx, 4); sh = duk_to_number(ctx, 5);
	dx = duk_to_number(ctx, 6); dy = duk_to_number(ctx, 7);
	dw = duk_to_number(ctx, 8); dh = duk_to_number(ctx, 9);
	alpha = (float) duk_to_number(ctx, 10);
	mode = duk_to_int(ctx, 11);
	if (!(sw > 0) || !(sh > 0) || !(dw > 0) || !(dh > 0) || !(alpha > 0)) {
		duk_push_true(ctx);
		return 1;
	}
	xa = (int) floor(dx); xb = (int) ceil(dx + dw);
	ya = (int) floor(dy); yb = (int) ceil(dy + dh);
	if (xa < t.cx0) xa = t.cx0;
	if (ya < t.cy0) ya = t.cy0;
	if (xb > t.cx1) xb = t.cx1;
	if (yb > t.cy1) yb = t.cy1;
	for (y = ya; y < yb; y++) {
		int syi = (int) floor(sy + (y + 0.5 - dy) * sh / dh);
		const uint8_t *srow;
		if (syi < 0 || syi >= sH)
			continue;
		srow = sb + syi * sS;
		for (x = xa; x < xb; x++) {
			int sxi = (int) floor(sx + (x + 0.5 - dx) * sw / dw);
			const uint8_t *sp;
			int a;
			if (sxi < 0 || sxi >= sW)
				continue;
			sp = srow + sxi * 4;
			a = opaque ? 255 : sp[3];
			cv_blend(t.buf + y * t.stride + x * 4, sp[0], sp[1],
				 sp[2], (int)(a * alpha + 0.5f), mode);
		}
	}
	cv_changed(&t);
	duk_push_true(ctx);
	return 1;
}

/* PNG of the canvas, for toDataURL/toBlob: RGBA, zlib "stored" blocks */
static uint32_t cv_crc_table[256];

static uint32_t cv_crc(uint32_t c, const uint8_t *p, size_t n)
{
	if (cv_crc_table[1] == 0) {
		uint32_t k, v;
		for (k = 0; k < 256; k++) {
			int j;
			v = k;
			for (j = 0; j < 8; j++)
				v = (v & 1) ? 0xedb88320u ^ (v >> 1) : v >> 1;
			cv_crc_table[k] = v;
		}
	}
	c = ~c;
	while (n--)
		c = cv_crc_table[(c ^ *p++) & 0xff] ^ (c >> 8);
	return ~c;
}

static void cv_be32(uint8_t *p, uint32_t v)
{
	p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

/* __nscv_png(canvas): the canvas as a data:image/png;base64 URL, or null */
static duk_ret_t nsweb_cv_png(duk_context *ctx)
{
	struct cv_target t;
	size_t raw, idat, total, o = 0, rp = 0;
	uint8_t *out = NULL, *row = NULL;
	int y;

	if (!cv_target(ctx, 0, -1, &t)) {
		duk_push_null(ctx);
		return 1;
	}
	raw = (size_t)(t.w * 4 + 1) * t.h;
	row = malloc(raw);
	if (row == NULL) {
		duk_push_null(ctx);
		return 1;
	}
	for (y = 0; y < t.h; y++) {
		row[rp++] = 0;	/* filter: none */
		memcpy(row + rp, t.buf + y * t.stride, t.w * 4);
		rp += t.w * 4;
	}
	{
		uLongf zl = compressBound(raw);
		total = 8 + 25 + 12 + zl + 12;
		out = malloc(total);
		if (out == NULL || compress2(out + 8 + 25 + 8, &zl, row, raw,
					     6) != Z_OK) {
			free(out); free(row);
			duk_push_null(ctx);
			return 1;
		}
		idat = zl;
	}
	memcpy(out, "\x89PNG\r\n\x1a\n", 8); o = 8;
	cv_be32(out + o, 13); memcpy(out + o + 4, "IHDR", 4);
	cv_be32(out + o + 8, t.w); cv_be32(out + o + 12, t.h);
	out[o + 16] = 8; out[o + 17] = 6; out[o + 18] = 0;
	out[o + 19] = 0; out[o + 20] = 0;
	cv_be32(out + o + 21, cv_crc(0, out + o + 4, 17));
	o += 25;
	cv_be32(out + o, (uint32_t) idat); memcpy(out + o + 4, "IDAT", 4);
	cv_be32(out + o + 8 + idat, cv_crc(0, out + o + 4, idat + 4));
	o += 12 + idat;
	cv_be32(out + o, 0); memcpy(out + o + 4, "IEND", 4);
	cv_be32(out + o + 8, cv_crc(0, out + o + 4, 4));
	o += 12;
	{
		static const char k[] =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
		static const char pre[] = "data:image/png;base64,";
		size_t n = sizeof(pre) - 1 + (o + 2) / 3 * 4, q = 0, j;
		char *b64 = malloc(n + 1);
		if (b64 == NULL) {
			free(out); free(row);
			duk_push_null(ctx);
			return 1;
		}
		memcpy(b64, pre, sizeof(pre) - 1);
		q = sizeof(pre) - 1;
		for (j = 0; j + 2 < o; j += 3) {
			uint32_t v = (out[j] << 16) | (out[j + 1] << 8) | out[j + 2];
			b64[q++] = k[v >> 18]; b64[q++] = k[(v >> 12) & 63];
			b64[q++] = k[(v >> 6) & 63]; b64[q++] = k[v & 63];
		}
		if (o - j == 1) {
			uint32_t v = out[j] << 16;
			b64[q++] = k[v >> 18]; b64[q++] = k[(v >> 12) & 63];
			b64[q++] = '='; b64[q++] = '=';
		} else if (o - j == 2) {
			uint32_t v = (out[j] << 16) | (out[j + 1] << 8);
			b64[q++] = k[v >> 18]; b64[q++] = k[(v >> 12) & 63];
			b64[q++] = k[(v >> 6) & 63]; b64[q++] = '=';
		}
		duk_push_lstring(ctx, b64, q);
		free(b64);
	}
	free(out); free(row);
	return 1;
}

/* ---- persistent per-site storage (localStorage, IndexedDB) ---- */

#ifdef __webos__
/* the app's own folder, not the drive a computer sees over USB */
const char *webos_private_path(const char *name);
#define NSWEB_STORE_DIR webos_private_path("storage")
#elif !defined(NSWEB_STORE_DIR)
#define NSWEB_STORE_DIR "/tmp/netsurf-storage"
#endif
#define NSWEB_STORE_MAX (8 * 1024 * 1024)

/* file name: FNV-1a hash of the key plus a sanitised prefix of it */
static void nsweb_store_path(const char *key, char *out, size_t outlen)
{
	uint32_t h = 2166136261u;
	const unsigned char *k;
	char safe[48];
	size_t i = 0;
	for (k = (const unsigned char *)key; *k; k++) {
		h ^= *k;
		h *= 16777619u;
		if (i < sizeof safe - 1)
			safe[i++] = ((*k >= 'a' && *k <= 'z') || (*k >= 'A' && *k <= 'Z') ||
				     (*k >= '0' && *k <= '9') || *k == '.') ? *k : '_';
	}
	safe[i] = 0;
	snprintf(out, outlen, "%s/%s-%08x", NSWEB_STORE_DIR, safe, (unsigned)h);
}

#ifdef __webos__
bool webos_js_dialog(const char *kind, const char *msg, const char *def,
		     char **out);
#endif

/* __nsdialog(kind, message, default): show alert/confirm/prompt to the
 * user and wait.  Returns undefined when no dialog can be shown, else
 * false for cancel, true for OK (confirm/alert), the text (prompt). */
static duk_ret_t nsweb_dialog(duk_context *ctx)
{
#ifdef __webos__
	const char *kind = duk_safe_to_string(ctx, 0);
	const char *msg = duk_safe_to_string(ctx, 1);
	const char *def = duk_is_string(ctx, 2) ? duk_get_string(ctx, 2) : "";
	char *text = NULL;
	char *kindc = strdup(kind), *msgc = strdup(msg), *defc = strdup(def);
	bool shown, ok;
	if (kindc == NULL || msgc == NULL || defc == NULL) {
		free(kindc); free(msgc); free(defc);
		return 0;
	}
	shown = webos_js_dialog(kindc, msgc, defc, &text);
	free(kindc); free(msgc); free(defc);
	/* the user's reading time does not count against the script */
	dukky_restart_time(ctx);
	if (!shown) {
		free(text);
		return 0;
	}
	ok = text != NULL;
	if (ok && strcmp(kind, "prompt") == 0)
		duk_push_string(ctx, text);
	else
		duk_push_boolean(ctx, ok);
	free(text);
	return 1;
#else
	return 0;
#endif
}

/* __nsmodule_define(url, source): register an ES module's source */
static duk_ret_t nsweb_module_define(duk_context *ctx)
{
	duk_size_t len = 0;
	const char *url = duk_safe_to_string(ctx, 0);
	char *u = strdup(url);
	const char *src;
	int r;
	if (u == NULL)
		return 0;
	src = duk_safe_to_lstring(ctx, 1, &len);
	r = duk_qjs_module_define(ctx, u, src, len);
	free(u);
	duk_push_boolean(ctx, r >= 0);
	return 1;
}

/* __nsmodscan(text): [rewritten text or null, static specifiers...] */
struct nsweb_scan { duk_context *ctx; duk_uarridx_t n; };
static void nsweb_scan_dep(void *pw, const char *spec, size_t len)
{
	struct nsweb_scan *sc = pw;
	duk_push_lstring(sc->ctx, spec, len);
	duk_put_prop_index(sc->ctx, -2, sc->n++);
}
static duk_ret_t nsweb_modscan(duk_context *ctx)
{
	duk_size_t len = 0;
	const char *src = duk_safe_to_lstring(ctx, 0, &len);
	struct nsweb_scan sc = { ctx, 1 };
	char *out = NULL;
	size_t outlen = 0;
	duk_push_array(ctx);
	if (src == NULL)
		return 1;
	if (!ns_modscan(src, len, nsweb_scan_dep, &sc, &out, &outlen))
		return duk_error(ctx, DUK_ERR_ERROR, "out of memory");
	if (out != NULL) {
		duk_push_lstring(ctx, out, outlen);
		free(out);
	} else {
		duk_push_null(ctx);
	}
	duk_put_prop_index(ctx, -2, 0);
	return 1;
}

/* __nsmodule_has(url) */
static duk_ret_t nsweb_module_has(duk_context *ctx)
{
	duk_push_boolean(ctx, duk_qjs_module_has(ctx, duk_safe_to_string(ctx, 0)));
	return 1;
}

/* __nsdebug_script(): developer hook, the text of
 * /media/internal/.netsurf/debug.js if it exists (run after each page load) */
static duk_ret_t nsweb_debug_script(duk_context *ctx)
{
	/* __nsdebug_script(true): debug-early.js, run before page scripts */
	FILE *f = fopen(duk_get_boolean(ctx, 0) ?
			"/media/internal/.netsurf/debug-early.js" :
			"/media/internal/.netsurf/debug.js", "rb");
	char *buf;
	long n;
	if (f == NULL) {
		duk_push_null(ctx);
		return 1;
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = (n > 0 && n < 1048576) ? malloc(n) : NULL;
	if (buf == NULL || fread(buf, 1, n, f) != (size_t)n) {
		free(buf);
		fclose(f);
		duk_push_null(ctx);
		return 1;
	}
	fclose(f);
	duk_push_lstring(ctx, buf, n);
	free(buf);
	return 1;
}

/* __nslocaltz(): the system's time zone name ("America/Los_Angeles"),
 * from the /etc/localtime link chain; "" when unknown */
static duk_ret_t nsweb_localtz(duk_context *ctx)
{
	static char zone[96];
	static bool done = false;
	if (!done) {
		char path[256], link[256];
		const char *z;
		ssize_t n;
		int i;
		done = true;
		/* webOS apps run jailed without /etc/localtime: its target */
		snprintf(path, sizeof path, "%s", access("/etc/localtime", F_OK) == 0 ||
			readlink("/etc/localtime", link, sizeof link) > 0 ?
			"/etc/localtime" : "/var/luna/preferences/localtime");
		for (i = 0; i < 8; i++) {
			n = readlink(path, link, sizeof link - 1);
			if (n <= 0)
				break;
			link[n] = 0;
			z = strstr(link, "zoneinfo/");
			if (z != NULL) {
				z += 9;
				if (strncmp(z, "posix/", 6) == 0)
					z += 6;
				snprintf(zone, sizeof zone, "%s", z);
				break;
			}
			memcpy(path, link, n + 1);
		}
	}
	duk_push_string(ctx, zone);
	return 1;
}

#ifdef __webos__
/* a private card keeps sites' stored data in memory, by file name */
extern bool webos_private;	/* see webos.h */
#define MEM_STORE_MAX (16 * 1024 * 1024)
struct mem_store {
	struct mem_store *next;
	char *path, *data;
	size_t len;
};
static struct mem_store *mem_store;
static size_t mem_store_total;

static struct mem_store **mem_store_find(const char *path)
{
	struct mem_store **m;
	for (m = &mem_store; *m != NULL; m = &(*m)->next)
		if (strcmp((*m)->path, path) == 0)
			break;
	return m;
}

/* data NULL: remove */
static bool mem_store_write(const char *path, const char *data, size_t len)
{
	struct mem_store **m = mem_store_find(path), *o = *m, *n = NULL;

	if (data != NULL) {
		if (mem_store_total - (o ? o->len : 0) + len > MEM_STORE_MAX ||
		    (n = calloc(1, sizeof *n)) == NULL)
			return false;
		n->path = strdup(path);
		n->data = malloc(len + 1);
		if (n->path == NULL || n->data == NULL) {
			free(n->path);
			free(n->data);
			free(n);
			return false;
		}
		memcpy(n->data, data, len);
		n->len = len;
		mem_store_total += len;
	}
	if (o != NULL) {
		mem_store_total -= o->len;
		*m = o->next;
		free(o->path);
		free(o->data);
		free(o);
	}
	if (n != NULL) {
		n->next = mem_store;
		mem_store = n;
	}
	return true;
}
#endif

/* __nsstore_read(key): stored string or null */
static duk_ret_t nsweb_store_read(duk_context *ctx)
{
	char path[256];
	FILE *f;
	long n;
	char *buf;
	nsweb_store_path(duk_safe_to_string(ctx, 0), path, sizeof path);
#ifdef __webos__
	if (webos_private) {
		struct mem_store *m = *mem_store_find(path);
		if (m != NULL)
			duk_push_lstring(ctx, m->data, m->len);
		else
			duk_push_null(ctx);
		return 1;
	}
#endif
	f = fopen(path, "rb");
	if (f == NULL) {
		duk_push_null(ctx);
		return 1;
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n < 0 || n > NSWEB_STORE_MAX || (buf = malloc(n + 1)) == NULL) {
		fclose(f);
		duk_push_null(ctx);
		return 1;
	}
	if (fread(buf, 1, n, f) != (size_t)n) {
		free(buf);
		fclose(f);
		duk_push_null(ctx);
		return 1;
	}
	fclose(f);
	duk_push_lstring(ctx, buf, n);
	free(buf);
	return 1;
}

/* __nsstore_write(key, string|null): write atomically, or delete on null */
static duk_ret_t nsweb_store_write(duk_context *ctx)
{
	char path[256], tmp[272];
	duk_size_t len = 0;
	const char *data;
	FILE *f;
	bool ok;
	nsweb_store_path(duk_safe_to_string(ctx, 0), path, sizeof path);
#ifdef __webos__
	if (webos_private) {
		data = duk_is_null(ctx, 1) || duk_is_undefined(ctx, 1) ? NULL :
				duk_safe_to_lstring(ctx, 1, &len);
		duk_push_boolean(ctx, len <= NSWEB_STORE_MAX &&
				mem_store_write(path, data, len));
		return 1;
	}
#endif
	if (duk_is_null(ctx, 1) || duk_is_undefined(ctx, 1)) {
		remove(path);
		duk_push_true(ctx);
		return 1;
	}
	data = duk_safe_to_lstring(ctx, 1, &len);
	if (len > NSWEB_STORE_MAX) {
		duk_push_boolean(ctx, 0);
		return 1;
	}
	mkdir(NSWEB_STORE_DIR, 0755);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	f = fopen(tmp, "wb");
	if (f == NULL) {
		duk_push_boolean(ctx, 0);
		return 1;
	}
	ok = fwrite(data, 1, len, f) == len;
	ok = (fclose(f) == 0) && ok;
	ok = ok && rename(tmp, path) == 0;
	if (!ok)
		remove(tmp);
	duk_push_boolean(ctx, ok);
	return 1;
}

/* __nsmodule(name): evaluate an embedded script loaded on demand; returns
 * its completion value (a factory function) */
static duk_ret_t nsweb_module(duk_context *ctx)
{
	const char *name = duk_safe_to_string(ctx, 0);
	const unsigned char *src = NULL;
	size_t len = 0;
	if (strcmp(name, "idb") == 0) {
		src = idb_js;
		len = idb_js_len;
	}
	if (src == NULL) {
		duk_push_undefined(ctx);
		return 1;
	}
	duk_push_string(ctx, name);
	if (duk_pcompile_lstring_filename(ctx, DUK_COMPILE_EVAL,
					  (const char *)src, len) != 0 ||
	    duk_pcall(ctx, 0) != 0)
		return duk_error(ctx, DUK_ERR_ERROR, "module %s: %s", name,
				 duk_safe_to_string(ctx, -1));
	return 1;
}

/** next node in document order below root, or NULL; takes ownership of n */
static dom_node *nsweb_next(dom_node *root, dom_node *n, bool descend)
{
	dom_node *x = NULL;
	if (descend) {
		dom_node_get_first_child(n, &x);
		if (x != NULL) {
			dom_node_unref(n);
			return x;
		}
	}
	while (n != NULL && n != root) {
		dom_node_get_next_sibling(n, &x);
		if (x != NULL) {
			dom_node_unref(n);
			return x;
		}
		dom_node_get_parent_node(n, &x);
		dom_node_unref(n);
		n = x;
	}
	if (n != NULL)
		dom_node_unref(n);
	return NULL;
}

static duk_ret_t nsweb_find_inner(duk_context *ctx);
/* __nsfind(root, tag, cls, id, limit): descendant elements of root in
 * document order, pre-filtered on tag name, one class and id (each may be
 * null).  The selector engine in modern.js checks the rest. */
unsigned nsweb_find_calls, nsweb_find_nodes, nsweb_find_ms;
static duk_ret_t nsweb_find(duk_context *ctx)
{
	uint64_t ft0, ft1;
	duk_ret_t rr;
	nsu_getmonotonic_ms(&ft0);
	rr = nsweb_find_inner(ctx);
	nsu_getmonotonic_ms(&ft1);
	nsweb_find_calls++;
	nsweb_find_ms += (unsigned)(ft1 - ft0);
	return rr;
}
static duk_ret_t nsweb_find_inner(duk_context *ctx)
{
	node_private_t *priv;
	dom_node *root, *n;
	dom_string *tag = NULL, *id = NULL;
	lwc_string *cls = NULL;
	int limit = duk_is_number(ctx, 4) ? duk_get_int(ctx, 4) : 0;
	dom_string *attr = NULL;
	duk_uarridx_t count = 0;
	size_t len;
	const char *s;

	duk_get_prop_string(ctx, 0, dukky_magic_string_private);
	priv = duk_get_pointer(ctx, -1);
	duk_pop(ctx);
	if (priv == NULL || priv->node == NULL) {
		duk_push_array(ctx);
		return 1;
	}
	root = priv->node;
	if (duk_is_string(ctx, 1)) {
		s = duk_safe_to_lstring(ctx, 1, &len);
		if (len > 0 && !(len == 1 && s[0] == '*'))
			dom_string_create((const uint8_t *)s, len, &tag);
	}
	if (duk_is_string(ctx, 2)) {
		s = duk_safe_to_lstring(ctx, 2, &len);
		if (len > 0)
			lwc_intern_string(s, len, &cls);
	}
	if (duk_is_string(ctx, 3)) {
		s = duk_safe_to_lstring(ctx, 3, &len);
		if (len > 0)
			dom_string_create((const uint8_t *)s, len, &id);
	}

	if (duk_is_string(ctx, 5)) {
		s = duk_safe_to_lstring(ctx, 5, &len);
		if (len > 0)
			dom_string_create((const uint8_t *)s, len, &attr);
	}

	duk_push_array(ctx);
	dom_node_ref(root);
	n = nsweb_next(root, root, true);
	while (n != NULL) {
		dom_node_type type;
		bool ok;
		nsweb_find_nodes++;
		if (dom_node_get_node_type(n, &type) != DOM_NO_ERR ||
		    type != DOM_ELEMENT_NODE) {
			n = nsweb_next(root, n, false);
			continue;
		}
		ok = true;
		if (tag != NULL) {
			dom_string *name = NULL;
			dom_node_get_node_name(n, &name);
			ok = name != NULL && dom_string_caseless_isequal(name, tag);
			if (name != NULL)
				dom_string_unref(name);
		}
		if (ok && cls != NULL) {
			bool m = false;
			dom_element_has_class((dom_element *)n, cls, &m);
			ok = m;
		}
		if (ok && id != NULL) {
			dom_string *v = NULL;
			dom_element_get_attribute(n, corestring_dom_id, &v);
			ok = v != NULL && dom_string_isequal(v, id);
			if (v != NULL)
				dom_string_unref(v);
		}
		if (ok && attr != NULL) {
			bool has = false;
			dom_element_has_attribute((dom_element *)n, attr, &has);
			ok = has;
		}
		if (ok && dukky_push_node(ctx, n)) {
			duk_put_prop_index(ctx, -2, count++);
			if (limit > 0 && (int)count >= limit) {
				dom_node_unref(n);
				break;
			}
		}
		n = nsweb_next(root, n, true);
	}
	if (tag != NULL)
		dom_string_unref(tag);
	if (id != NULL)
		dom_string_unref(id);
	if (cls != NULL)
		lwc_string_unref(cls);
	if (attr != NULL)
		dom_string_unref(attr);
	return 1;
}


/* ---- selector matching -------------------------------------------------- */

/* A selector list as modern.js encodes it (specOf): groups end with \x05,
 * compounds with \x01, and a compound is
 *   combinator \x02 tag \x02 id \x02 class\x03... \x02 name\x04op\x04value\x03...
 * Pseudo-classes are left out; the script checks those on what is found. */
#define QS_CLS 8
#define QS_ATT 6
struct qs_comp {
	char comb;
	dom_string *tag, *id;
	lwc_string *cls[QS_CLS];
	int ncls;
	struct {
		dom_string *name;
		char op;	/* 0: present; '=', or the first of ~= |= ^= $= *= */
		char *val;
		size_t vlen;
	} att[QS_ATT];
	int natt;
};
struct qs_sel {
	char *key;
	size_t klen;
	struct qs_comp *comp;
	int ncomp;
	int *end;		/* index after each group's last compound */
	int nend;
};
#define QS_CACHE 64
static struct qs_sel qs_cache[QS_CACHE];

static void qs_free(struct qs_sel *q)
{
	int i, j;
	for (i = 0; i < q->ncomp; i++) {
		struct qs_comp *c = &q->comp[i];
		if (c->tag != NULL)
			dom_string_unref(c->tag);
		if (c->id != NULL)
			dom_string_unref(c->id);
		for (j = 0; j < c->ncls; j++)
			lwc_string_unref(c->cls[j]);
		for (j = 0; j < c->natt; j++) {
			dom_string_unref(c->att[j].name);
			free(c->att[j].val);
		}
	}
	free(q->comp);
	free(q->end);
	free(q->key);
	memset(q, 0, sizeof(*q));
}

/* the parsed selector for a key, from the cache or put in it; NULL when it
 * is too much for this (the script then does it) */
static struct qs_sel *qs_get(const char *k, size_t n)
{
	uint32_t h = 2166136261u;
	struct qs_sel *q;
	size_t i, st;
	int nc = 0, ng = 0;

	for (i = 0; i < n; i++) {
		h = (h ^ (unsigned char) k[i]) * 16777619u;
		if (k[i] == 1)
			nc++;
		else if (k[i] == 5)
			ng++;
	}
	q = &qs_cache[h % QS_CACHE];
	if (q->key != NULL && q->klen == n && memcmp(q->key, k, n) == 0)
		return q;
	qs_free(q);
	if (nc == 0 || ng == 0)
		return NULL;
	q->comp = calloc(nc, sizeof(*q->comp));
	q->end = calloc(ng, sizeof(*q->end));
	q->key = malloc(n);
	if (q->comp == NULL || q->end == NULL || q->key == NULL)
		goto fail;
	memcpy(q->key, k, n);
	q->klen = n;
	for (i = 0; i < n;) {
		struct qs_comp *c;
		int field;

		if (k[i] == 5) {
			q->end[q->nend++] = q->ncomp;
			i++;
			continue;
		}
		c = &q->comp[q->ncomp++];
		c->comb = k[i];
		for (field = 0; i < n && k[i] != 1; i++)
			if (k[i] == 2) {	/* a field starts here */
				field++;
				st = i + 1;
				while (st < n && k[st] != 1 && k[st] != 2) {
					size_t e = st, a, b;
					char stop = field >= 3 ? 3 : 2;
					while (e < n && k[e] != stop &&
							k[e] != 1 && k[e] != 2)
						e++;
					if (e == st) {
						;
					} else if (field < 3) {
						dom_string **d = field == 1 ?
							&c->tag : &c->id;
						if (dom_string_create((const
							uint8_t *) k + st,
							e - st, d) != DOM_NO_ERR)
							goto fail;
					} else if (field == 3) {
						if (c->ncls == QS_CLS ||
						    lwc_intern_string(k + st,
							e - st,
							&c->cls[c->ncls]) !=
							lwc_error_ok)
							goto fail;
						c->ncls++;
					} else {
						for (a = st; a < e && k[a] != 4;
								a++)
							;
						for (b = a + 1; b < e &&
								k[b] != 4; b++)
							;
						if (c->natt == QS_ATT || b > e ||
						    dom_string_create((const
							uint8_t *) k + st,
							a - st,
							&c->att[c->natt].name)
							!= DOM_NO_ERR)
							goto fail;
						c->att[c->natt].op = b > a + 1 ?
								k[a + 1] : 0;
						c->natt++;
						if (b < e) {
							size_t vl = e - b - 1;
							char *v = malloc(vl + 1);
							if (v == NULL)
								goto fail;
							memcpy(v, k + b + 1, vl);
							v[vl] = 0;
							c->att[c->natt - 1].val =
									v;
							c->att[c->natt - 1].vlen =
									vl;
						}
					}
					if (e < n && k[e] == 3)
						e++;
					st = e;
					if (field < 3)
						break;
				}
				i = st - 1;
			}
		i++;	/* the \x01 */
	}
	return q;
fail:
	qs_free(q);
	return NULL;
}

static bool qs_attr(const char *v, size_t n, char op, const char *w, size_t m)
{
	size_t i, e;

	switch (op) {
	case 0:
		return true;
	case '=':
		return n == m && memcmp(v, w, n) == 0;
	case '|':
		return n >= m && memcmp(v, w, m) == 0 && (n == m || v[m] == '-');
	default:
		break;
	}
	if (m == 0 || m > n)
		return false;
	switch (op) {
	case '^':
		return memcmp(v, w, m) == 0;
	case '$':
		return memcmp(v + n - m, w, m) == 0;
	case '*':
		return memmem(v, n, w, m) != NULL;
	case '~':
		for (i = 0; i < n; i = e + 1) {
			for (e = i; e < n && !isspace((unsigned char) v[e]); e++)
				;
			if (e - i == m && memcmp(v + i, w, m) == 0)
				return true;
		}
		return false;
	default:
		return false;
	}
}

static bool qs_compound(dom_node *n, const struct qs_comp *c)
{
	int i;

	if (c->tag != NULL) {
		dom_string *name = NULL;
		bool ok;
		if (dom_node_get_node_name(n, &name) != DOM_NO_ERR ||
		    name == NULL)
			return false;
		ok = dom_string_caseless_isequal(name, c->tag);
		dom_string_unref(name);
		if (!ok)
			return false;
	}
	for (i = 0; i < c->ncls; i++) {
		bool m = false;
		dom_element_has_class((dom_element *) n, c->cls[i], &m);
		if (!m)
			return false;
	}
	if (c->id != NULL) {
		dom_string *v = NULL;
		bool ok;
		dom_element_get_attribute(n, corestring_dom_id, &v);
		if (v == NULL)
			return false;
		ok = dom_string_isequal(v, c->id);
		dom_string_unref(v);
		if (!ok)
			return false;
	}
	for (i = 0; i < c->natt; i++) {
		dom_string *v = NULL;
		bool ok;
		dom_element_get_attribute(n, c->att[i].name, &v);
		if (v == NULL)
			return false;
		ok = c->att[i].op == 0 || qs_attr(dom_string_data(v),
				dom_string_byte_length(v), c->att[i].op,
				c->att[i].val != NULL ? c->att[i].val : "",
				c->att[i].vlen);
		dom_string_unref(v);
		if (!ok)
			return false;
	}
	return true;
}

/* the parent or the previous sibling element, a new reference, or NULL */
static dom_node *qs_up(dom_node *n, bool sibling)
{
	dom_node *p = NULL, *q;
	dom_node_type t;

	if (!sibling) {
		if (dom_node_get_parent_node(n, &p) != DOM_NO_ERR || p == NULL)
			return NULL;
		if (dom_node_get_node_type(p, &t) == DOM_NO_ERR &&
		    t == DOM_ELEMENT_NODE)
			return p;
		dom_node_unref(p);
		return NULL;
	}
	if (dom_node_get_previous_sibling(n, &p) != DOM_NO_ERR)
		return NULL;
	while (p != NULL && (dom_node_get_node_type(p, &t) != DOM_NO_ERR ||
			t != DOM_ELEMENT_NODE)) {
		q = NULL;
		dom_node_get_previous_sibling(p, &q);
		dom_node_unref(p);
		p = q;
	}
	return p;
}

/* does n match compounds [first, k], k the rightmost? */
static bool qs_chain(dom_node *n, const struct qs_comp *c, int first, int k)
{
	dom_node *p, *q;
	bool sib, once, ok = false;

	if (!qs_compound(n, &c[k]))
		return false;
	if (k == first)
		return true;
	sib = c[k].comb == '+' || c[k].comb == '~';
	once = c[k].comb == '>' || c[k].comb == '+';
	for (p = qs_up(n, sib); p != NULL; p = q) {
		ok = qs_chain(p, c, first, k - 1);
		q = ok || once ? NULL : qs_up(p, sib);
		dom_node_unref(p);
	}
	return ok;
}

static bool qs_match(dom_node *n, const struct qs_sel *q)
{
	int g, first = 0;
	for (g = 0; g < q->nend; g++) {
		if (q->end[g] > first && qs_chain(n, q->comp, first,
				q->end[g] - 1))
			return true;
		first = q->end[g];
	}
	return false;
}

/* ---- innerText --------------------------------------------------------- */

struct it_out {
	uint8_t *buf;
	size_t len, cap;
	int breaks;		/* line ends that blocks ask for here */
	char last;
};

static bool it_put1(struct it_out *o, char ch)
{
	if (o->len == o->cap) {
		size_t nc = o->cap ? o->cap * 2 : 1024;
		uint8_t *nb = realloc(o->buf, nc);
		if (nb == NULL)
			return false;
		o->buf = nb;
		o->cap = nc;
	}
	o->buf[o->len++] = ch;
	return true;
}

/* the start or end of a block: n line ends, not added to those of others
 * here, and none at the start and end of the text */
static void it_break(struct it_out *o, int n)
{
	while (o->len > 0 && o->buf[o->len - 1] == ' ')
		o->len--;
	if (o->breaks < n)
		o->breaks = n;
	o->last = '\n';
}

static bool it_put(struct it_out *o, char ch)
{
	if (o->breaks > 0 && o->len > 0)
		for (; o->breaks > 0; o->breaks--)
			if (!it_put1(o, '\n'))
				return false;
	o->breaks = 0;
	o->last = ch;
	return it_put1(o, ch);
}

static bool it_in(const char *list, const char *name)
{
	size_t n = strlen(name);
	const char *p;

	for (p = list; (p = strstr(p, name)) != NULL; p += n)
		if (p[-1] == ' ' && p[n] == ' ')
			return true;
	return false;
}

static bool it_walk(struct it_out *o, dom_node *n, bool pre, int depth)
{
	dom_document_fragment *host = dom_shadow_used() ?
			dom_node_shadow_root(n) : NULL;
	dom_node *c = NULL, *next;
	bool ok = true, cell = false;

	if (depth > 1000 || dom_node_get_first_child(n, &c) != DOM_NO_ERR)
		return true;
	for (; c != NULL; c = next) {
		dom_node_type type;
		dom_string *s = NULL;
		char name[16];
		size_t i, len;
		bool block, para, skip = false;

		if (dom_node_get_node_type(c, &type) != DOM_NO_ERR)
			type = DOM_COMMENT_NODE;
		if (type == DOM_TEXT_NODE &&
		    dom_characterdata_get_data((dom_characterdata *) c, &s) ==
				DOM_NO_ERR && s != NULL) {
			const char *d = dom_string_data(s);
			bool space = false, first = true;

			len = dom_string_byte_length(s);
			for (i = 0; ok && i < len; i++) {
				char ch = d[i];
				if (pre) {
					ok = it_put(o, ch);
					continue;
				}
				if (ch == ' ' || ch == '\t' || ch == '\r' ||
				    ch == '\n' || ch == '\f') {
					if (!space && !(first &&
					    (o->last == ' ' ||
					     o->last == '\n')))
						ok = it_put(o, ' ');
					space = true;
				} else {
					ok = it_put(o, ch);
					space = false;
				}
				first = false;
			}
			dom_string_unref(s);
		} else if (type == DOM_ELEMENT_NODE &&
			   dom_node_get_node_name(c, &s) == DOM_NO_ERR &&
			   s != NULL) {
			len = dom_string_byte_length(s);
			if (len >= sizeof(name))
				len = 0;
			for (i = 0; i < len; i++) {
				char ch = dom_string_data(s)[i];
				name[i] = ch >= 'a' && ch <= 'z' ? ch - 32 : ch;
			}
			name[len] = 0;
			dom_string_unref(s);
			if (len != 0 && it_in(" SCRIPT STYLE TEMPLATE NOSCRIPT "
					"HEAD TITLE META LINK ", name))
				skip = true;
			if (!skip)
				dom_element_has_attribute(c,
						corestring_dom_hidden, &skip);
			if (!skip && host != NULL) {
				/* its children show in slots only */
				dom_node *slot = dom_node_assigned_slot(c);
				skip = slot == NULL;
			}
			if (skip) {
				/* nothing */
			} else if (strcmp(name, "BR") == 0) {
				while (o->len > 0 && o->buf[o->len - 1] == ' ')
					o->len--;
				ok = it_put(o, '\n');
			} else {
				para = strcmp(name, "P") == 0;
				block = len != 0 && it_in(" ADDRESS ARTICLE "
					"ASIDE BLOCKQUOTE CAPTION DD DETAILS "
					"DIALOG DIV DL DT FIELDSET FIGCAPTION "
					"FIGURE FOOTER FORM H1 H2 H3 H4 H5 H6 "
					"HEADER HGROUP HR LEGEND LI MAIN MENU "
					"NAV OL P PRE SECTION SUMMARY TABLE "
					"TBODY THEAD TFOOT TR UL ", name);
				if (block) {
					it_break(o, para ? 2 : 1);
				} else if (strcmp(name, "TD") == 0 ||
						strcmp(name, "TH") == 0) {
					if (cell)
						ok = it_put(o, '\t');
					o->last = '\n';
					cell = true;
				}
				ok = ok && it_walk(o, c, pre ||
						strcmp(name, "PRE") == 0 ||
						strcmp(name, "TEXTAREA") == 0,
						depth + 1);
				if (block)
					it_break(o, para ? 2 : 1);
			}
		}
		if (!ok || dom_node_get_next_sibling(c, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(c);
	}
	return ok;
}

/* __nsinnertext(node, pre): the text as rendered, approximated without
 * layout or computed style (cheap): no script, style, template or hidden
 * subtrees, line breaks at blocks and <br>, white space collapsed outside
 * <pre> */
static duk_ret_t nsweb_inner_text(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	struct it_out o = { NULL, 0, 0, 0, '\n' };

	if (n == NULL)
		return 0;
	it_walk(&o, n, duk_to_boolean(ctx, 1), 0);
	while (o.len > 0 && (o.buf[o.len - 1] == ' ' ||
			o.buf[o.len - 1] == '\n'))
		o.len--;
	duk_push_lstring(ctx, o.len > 0 ? (const char *) o.buf : "", o.len);
	free(o.buf);
	return 1;
}

/* __nsqsa(root, selector, limit): the elements below root that match, in
 * document order; undefined when it can't be done here */
static duk_ret_t nsweb_qsa(duk_context *ctx)
{
	dom_node *root = nsweb_node_arg(ctx, 0), *n;
	int limit = duk_to_int(ctx, 2);
	duk_uarridx_t count = 0;
	struct qs_sel *q;
	duk_size_t len;
	const char *k;

	if (root == NULL || !duk_is_string(ctx, 1))
		return 0;
	k = duk_safe_to_lstring(ctx, 1, &len);
	q = qs_get(k, len);
	if (q == NULL)
		return 0;
	duk_push_array(ctx);
	dom_node_ref(root);
	n = nsweb_next(root, root, true);
	while (n != NULL) {
		dom_node_type type;
		if (dom_node_get_node_type(n, &type) != DOM_NO_ERR ||
		    type != DOM_ELEMENT_NODE) {
			n = nsweb_next(root, n, false);
			continue;
		}
		if (qs_match(n, q) && dukky_push_node(ctx, n)) {
			duk_put_prop_index(ctx, -2, count++);
			if (limit > 0 && (int) count >= limit) {
				dom_node_unref(n);
				break;
			}
		}
		n = nsweb_next(root, n, true);
	}
	return 1;
}

/* __nsmatch(element, selector): whether it matches; undefined as above */
static duk_ret_t nsweb_match(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	dom_node_type type;
	struct qs_sel *q;
	duk_size_t len;
	const char *k;

	if (n == NULL || !duk_is_string(ctx, 1) ||
	    dom_node_get_node_type(n, &type) != DOM_NO_ERR ||
	    type != DOM_ELEMENT_NODE)
		return 0;
	k = duk_safe_to_lstring(ctx, 1, &len);
	q = qs_get(k, len);
	if (q == NULL)
		return 0;
	duk_push_boolean(ctx, qs_match(n, q));
	return 1;
}

/* __nsclosest(element, selector): it or the nearest ancestor that matches,
 * or null; undefined as above */
static duk_ret_t nsweb_closest(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0), *p;
	dom_node_type type;
	struct qs_sel *q;
	duk_size_t len;
	const char *k;

	if (n == NULL || !duk_is_string(ctx, 1))
		return 0;
	k = duk_safe_to_lstring(ctx, 1, &len);
	q = qs_get(k, len);
	if (q == NULL)
		return 0;
	dom_node_ref(n);
	while (n != NULL) {
		if (dom_node_get_node_type(n, &type) != DOM_NO_ERR ||
		    type != DOM_ELEMENT_NODE) {
			dom_node_unref(n);
			break;
		}
		if (qs_match(n, q)) {
			bool ok = dukky_push_node(ctx, n);
			dom_node_unref(n);
			return ok ? 1 : 0;
		}
		if (dom_node_get_parent_node(n, &p) != DOM_NO_ERR)
			p = NULL;
		dom_node_unref(n);
		n = p;
	}
	duk_push_null(ctx);
	return 1;
}


/* ---- getComputedStyle -------------------------------------------------- */

static css_select_results *nsweb_select(html_content *c,
		css_select_ctx *sctx, dom_node *n,
		const css_computed_style *parent, const css_computed_style *root)
{
	dom_string *s = NULL;
	css_stylesheet *inline_style = NULL;
	css_select_results *r;
	nscss_select_ctx ctx;

	if (nsoption_bool(author_level_css) &&
	    dom_element_get_attribute(n, corestring_dom_style, &s) !=
			DOM_NO_ERR)
		return NULL;
	if (s != NULL) {
		inline_style = nscss_create_inline_style(
				(const uint8_t *) dom_string_data(s),
				dom_string_byte_length(s), c->encoding,
				nsurl_access(c->base_url),
				c->quirks != DOM_DOCUMENT_QUIRKS_MODE_NONE);
		dom_string_unref(s);
	}
	ctx.ctx = sctx;
	ctx.quirks = (c->quirks == DOM_DOCUMENT_QUIRKS_MODE_FULL);
	ctx.base_url = c->base_url;
	ctx.universal = c->universal;
	ctx.root_style = root;
	ctx.parent_style = parent;
	ctx.html = c;
	ctx.again = false;
	ctx.record = false;
	html_webos_ensure_dims(c);
	html_cq_begin(c, n);
	r = nscss_get_style(&ctx, n, &c->media, &c->unit_len_ctx,
			inline_style);
	html_cq_end();
	if (inline_style != NULL)
		css_stylesheet_destroy(inline_style);
	return r;
}

/* __nscss_supports(text, sel): whether libcss keeps the declaration
 * "p: v", or with sel the rule "text { color: red }" */
static size_t nsweb_inline_size(const char *d, size_t l, bool sheet)
{
	size_t sz = 0;
	css_stylesheet *sh = sheet ?
		nscss_create_sheet_now((const uint8_t *) d, l,
			"UTF-8", "about:blank", false) :
		nscss_create_inline_style((const uint8_t *) d, l,
			"UTF-8", "about:blank", false);
	if (sh == NULL)
		return 0;
	if (css_stylesheet_size(sh, &sz) != CSS_OK)
		sz = 0;
	css_stylesheet_destroy(sh);
	return sz;
}

static duk_ret_t nsweb_css_supports(duk_context *ctx)
{
	static size_t empty_sheet;
	duk_size_t l;
	const char *d = duk_safe_to_lstring(ctx, 0, &l);
	size_t sz;
	void (*hook)(const char *what);
	if (duk_to_boolean(ctx, 1)) {
		char *b;
		if (memchr(d, '{', l) || memchr(d, '}', l) || memchr(d, ',', l)) {
			duk_push_false(ctx);
			return 1;
		}
		b = malloc(l + 16);
		if (b == NULL) {
			duk_push_false(ctx);
			return 1;
		}
		memcpy(b, d, l);
		memcpy(b + l, "{color:red}", 12);
		if (empty_sheet == 0)
			empty_sheet = nsweb_inline_size("", 0, true);
		hook = css_dropped_hook;
		css_dropped_hook = NULL;	/* a test, not a loss */
		sz = nsweb_inline_size(b, l + 11, true);
		css_dropped_hook = hook;
		free(b);
		duk_push_boolean(ctx, empty_sheet != 0 && sz > empty_sheet);
		return 1;
	}
	/* the same answer as @supports */
	duk_push_boolean(ctx, nscss_supports_declaration(d, l));
	return 1;
}

/* one custom property's value, for getPropertyValue('--x'): pages can
 * define thousands (GitHub: 90 KB a style), so they are not all dumped */
struct nsweb_custom_want {
	const char *name;
	size_t nlen;
	FILE *f;
};
static void nsweb_dump_custom(void *pw, const char *name, size_t nlen,
		const char *value, size_t vlen)
{
	struct nsweb_custom_want *w = pw;
	if (nlen == w->nlen && memcmp(name, w->name, nlen) == 0)
		fwrite(value, 1, vlen, w->f);
}

/**
 * __nscomputed(element, pseudo[, vw, vh[, "--name"]]): the element's
 * computed style, or with a custom property name only that value, as the
 * "property: value" text of nscss_dump_computed_style(), or "" if it can't
 * be computed (no document content, not an element).
 */
/* the libdom node of a node wrapper argument, or NULL */
static dom_node *nsweb_node_arg(duk_context *ctx, duk_idx_t idx)
{
	node_private_t *priv;

	if (!duk_is_object(ctx, idx))
		return NULL;
	duk_get_prop_string(ctx, idx, dukky_magic_string_private);
	priv = duk_get_pointer(ctx, -1);
	duk_pop(ctx);
	return priv != NULL ? priv->node : NULL;
}

/* ------------------------------------------------------------------ */
/* __nsserialize(node, raw): the HTML serialization of node's children (the
 * innerHTML getter); raw when node is a raw text element.  One native call
 * instead of several per node and attribute from JavaScript. */

struct nsweb_sb {
	char *p;
	size_t len, cap;
	bool fail;
};

static void nsweb_sb_put(struct nsweb_sb *b, const char *s, size_t n)
{
	if (b->fail || n == 0)
		return;
	if (b->len + n > b->cap) {
		size_t nc = b->cap ? b->cap * 2 : 4096;
		char *np;
		while (nc < b->len + n)
			nc *= 2;
		np = realloc(b->p, nc);
		if (np == NULL) {
			b->fail = true;
			return;
		}
		b->p = np;
		b->cap = nc;
	}
	memcpy(b->p + b->len, s, n);
	b->len += n;
}

static void nsweb_sb_esc(struct nsweb_sb *b, const char *s, size_t n,
		bool attr)
{
	size_t i, start = 0;
	for (i = 0; i < n; i++) {
		const char *rep = NULL;
		size_t skip = 1;
		switch (s[i]) {
		case '&': rep = "&amp;"; break;
		case '"': if (attr) rep = "&quot;"; break;
		case '<': if (!attr) rep = "&lt;"; break;
		case '>': if (!attr) rep = "&gt;"; break;
		case '\xc2':
			if (i + 1 < n && s[i + 1] == '\xa0') {
				rep = "&nbsp;";
				skip = 2;
			}
			break;
		default:
			break;
		}
		if (rep != NULL) {
			nsweb_sb_put(b, s + start, i - start);
			nsweb_sb_put(b, rep, strlen(rep));
			i += skip - 1;
			start = i + 1;
		}
	}
	nsweb_sb_put(b, s + start, n - start);
}

static bool nsweb_name_in(const char *name, const char *const *list)
{
	for (; *list != NULL; list++)
		if (strcmp(name, *list) == 0)
			return true;
	return false;
}

static const char *const nsweb_void_el[] = { "area", "base", "br", "col",
	"embed", "hr", "img", "input", "link", "meta", "param", "source",
	"track", "wbr", NULL };
static const char *const nsweb_raw_el[] = { "script", "style", "xmp",
	"iframe", "noembed", "noframes", "plaintext", "noscript", NULL };

static void nsweb_ser_children(struct nsweb_sb *b, dom_node *n, bool raw,
		int depth);

static void nsweb_ser_node(struct nsweb_sb *b, dom_node *n, bool raw,
		int depth)
{
	dom_node_type t;
	dom_string *ds = NULL;

	if (b->fail || dom_node_get_node_type(n, &t) != DOM_NO_ERR)
		return;
	switch (t) {
	case DOM_ELEMENT_NODE: {
		char name[64];
		size_t nl, i;
		bool html = true;
		dom_string *ns = NULL;
		dom_namednodemap *attrs = NULL;
		uint32_t na = 0, k;

		if (dom_node_get_node_name(n, &ds) != DOM_NO_ERR || ds == NULL)
			return;
		if (dom_node_get_namespace(n, &ns) == DOM_NO_ERR && ns != NULL) {
			html = dom_string_isequal(ns,
					dom_namespaces[DOM_NAMESPACE_HTML]);
			dom_string_unref(ns);
		}
		nl = dom_string_byte_length(ds);
		if (nl >= sizeof(name))
			nl = sizeof(name) - 1;
		memcpy(name, dom_string_data(ds), nl);
		name[nl] = 0;
		dom_string_unref(ds);
		if (html)
			for (i = 0; i < nl; i++)
				name[i] = tolower((unsigned char) name[i]);
		nsweb_sb_put(b, "<", 1);
		nsweb_sb_put(b, name, nl);
		if (dom_node_get_attributes(n, &attrs) == DOM_NO_ERR &&
				attrs != NULL) {
			if (dom_namednodemap_get_length(attrs, &na) != DOM_NO_ERR)
				na = 0;
			for (k = 0; k < na; k++) {
				dom_attr *a = NULL;
				dom_string *an = NULL, *av = NULL;
				if (dom_namednodemap_item(attrs, k, (void *) &a) !=
						DOM_NO_ERR || a == NULL)
					continue;
				if (dom_attr_get_name(a, &an) == DOM_NO_ERR &&
						an != NULL) {
					nsweb_sb_put(b, " ", 1);
					nsweb_sb_put(b, dom_string_data(an),
						dom_string_byte_length(an));
					nsweb_sb_put(b, "=\"", 2);
					if (dom_attr_get_value(a, &av) ==
							DOM_NO_ERR && av != NULL) {
						nsweb_sb_esc(b, dom_string_data(av),
							dom_string_byte_length(av),
							true);
						dom_string_unref(av);
					}
					nsweb_sb_put(b, "\"", 1);
					dom_string_unref(an);
				}
				dom_node_unref(a);
			}
			dom_namednodemap_unref(attrs);
		}
		nsweb_sb_put(b, ">", 1);
		if (html && nsweb_name_in(name, nsweb_void_el))
			return;
		nsweb_ser_children(b, n, html && nsweb_name_in(name,
				nsweb_raw_el), depth + 1);
		nsweb_sb_put(b, "</", 2);
		nsweb_sb_put(b, name, nl);
		nsweb_sb_put(b, ">", 1);
		return;
	}
	case DOM_TEXT_NODE:
	case DOM_CDATA_SECTION_NODE:
		if (dom_characterdata_get_data(n, &ds) == DOM_NO_ERR &&
				ds != NULL) {
			if (raw)
				nsweb_sb_put(b, dom_string_data(ds),
					dom_string_byte_length(ds));
			else
				nsweb_sb_esc(b, dom_string_data(ds),
					dom_string_byte_length(ds), false);
			dom_string_unref(ds);
		}
		return;
	case DOM_COMMENT_NODE:
		if (dom_characterdata_get_data(n, &ds) == DOM_NO_ERR &&
				ds != NULL) {
			nsweb_sb_put(b, "<!--", 4);
			nsweb_sb_put(b, dom_string_data(ds),
				dom_string_byte_length(ds));
			nsweb_sb_put(b, "-->", 3);
			dom_string_unref(ds);
		}
		return;
	case DOM_DOCUMENT_FRAGMENT_NODE:
		nsweb_ser_children(b, n, false, depth + 1);
		return;
	default:
		return;
	}
}

static void nsweb_ser_children(struct nsweb_sb *b, dom_node *n, bool raw,
		int depth)
{
	dom_node *c = NULL, *next;
	if (depth > 512) {
		/* absurdly deep: stop rather than exhaust the C stack */
		return;
	}
	if (dom_node_get_first_child(n, &c) != DOM_NO_ERR)
		return;
	while (c != NULL && !b->fail) {
		nsweb_ser_node(b, c, raw, depth);
		next = NULL;
		if (dom_node_get_next_sibling(c, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(c);
		c = next;
	}
	if (c != NULL)
		dom_node_unref(c);
}

html_content *nsweb_node_html(dom_node *n);

/* before n goes under parent: nodes are adopted when one of the two documents
 * is not shown (DOMParser, createHTMLDocument); between two pages, each with
 * its own scripts, they are not */
void nsweb_adopt_for(dom_node *parent, dom_node *n)
{
	dom_document *to = NULL, *from = NULL;
	dom_node_type t;
	html_content *a, *b;

	if (dom_node_get_node_type(parent, &t) != DOM_NO_ERR)
		return;
	if (t == DOM_DOCUMENT_NODE)
		to = (dom_document *) dom_node_ref(parent);
	else if (dom_node_get_owner_document(parent, &to) != DOM_NO_ERR)
		to = NULL;
	if (dom_node_get_node_type(n, &t) != DOM_NO_ERR ||
	    t == DOM_DOCUMENT_NODE || t == DOM_DOCUMENT_TYPE_NODE ||
	    t == DOM_ATTRIBUTE_NODE ||
	    dom_node_get_owner_document(n, &from) != DOM_NO_ERR)
		from = NULL;
	if (to != NULL && from != NULL && to != from) {
		dom_node *up = dom_node_ref(parent), *next;
		/* (not into itself: the insertion refuses that) */
		while (up != NULL && up != n) {
			next = NULL;
			(void) dom_node_get_parent_node(up, &next);
			dom_node_unref(up);
			up = next;
		}
		a = nsweb_node_html((dom_node *) to);
		b = nsweb_node_html((dom_node *) from);
		if (up == NULL && (a == NULL || b == NULL || a == b))
			(void) dom_node_adopt_to((struct dom_node *) n, to);
		if (up != NULL)
			dom_node_unref(up);
	}
	if (to != NULL)
		dom_node_unref(to);
	if (from != NULL)
		dom_node_unref(from);
}

/* __nsadoptnode(document, node) */
static duk_ret_t nsweb_adopt_node(duk_context *ctx)
{
	dom_node *d = nsweb_node_arg(ctx, 0), *n = nsweb_node_arg(ctx, 1);

	if (d != NULL && n != NULL)
		nsweb_adopt_for(d, n);
	return 0;
}

/* __nsgen(node): the page's DOM change counter (bumped on insertions and
 * on changes that may alter rendering), for caches kept in JavaScript */
static duk_ret_t nsweb_gen(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	html_content *c = n != NULL ? nsweb_node_html(n) : NULL;
	if (c == NULL)
		return 0;
	duk_push_number(ctx, (double) c->dom_generation);
	return 1;
}

/* __nsclasslive(name): 0 when no element anywhere has this class (exact);
 * otherwise a positive count that only means "maybe" */
static duk_ret_t nsweb_classlive(duk_context *ctx)
{
	size_t len;
	const char *s = duk_safe_to_lstring(ctx, 0, &len);
	lwc_string *l = NULL;
	uint32_t n;
	if (len == 0 || lwc_intern_string(s, len, &l) != lwc_error_ok) {
		duk_push_number(ctx, 1);
		return 1;
	}
	n = dom_element_class_live_count(l);
	lwc_string_unref(l);
	duk_push_number(ctx, (double) n);
	return 1;
}

/* __nsmut(node): bumped on every insertion, removal and attribute change
 * of the node's page (querySelector result cache) */
static duk_ret_t nsweb_mut(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	html_content *c = n != NULL ? nsweb_node_html(n) : NULL;
	if (c == NULL)
		return 0;
	duk_push_number(ctx, (double) c->mut_generation);
	return 1;
}

static duk_ret_t nsweb_serialize(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	struct nsweb_sb b = { NULL, 0, 0, false };

	if (n == NULL)
		return 0;	/* undefined: the caller falls back */
	nsweb_ser_children(&b, n, duk_to_boolean(ctx, 1), 0);
	if (b.fail) {
		free(b.p);
		return 0;
	}
	duk_push_lstring(ctx, b.p != NULL ? b.p : "", b.len);
	free(b.p);
	return 1;
}

/**
 * __nsincl(a, b): is a an inclusive ancestor of b?  (one native call for
 * the DOM Range / NodeIterator bookkeeping done on every mutation)
 */
static duk_ret_t nsweb_incl(duk_context *ctx)
{
	dom_node *a = nsweb_node_arg(ctx, 0), *n = nsweb_node_arg(ctx, 1);
	dom_node *up;
	bool found = false;

	if (a == NULL || n == NULL) {
		duk_push_boolean(ctx, 0);
		return 1;
	}
	n = dom_node_ref(n);
	while (n != NULL) {
		if (n == a) {
			found = true;
			dom_node_unref(n);
			break;
		}
		up = NULL;
		dom_node_get_parent_node(n, &up);
		dom_node_unref(n);
		n = up;
	}
	duk_push_boolean(ctx, found);
	return 1;
}

/** __nsidx(n): n's index among its parent's children */
static duk_ret_t nsweb_idx(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0), *prev;
	int i = 0;

	if (n == NULL) {
		duk_push_int(ctx, 0);
		return 1;
	}
	n = dom_node_ref(n);
	for (;;) {
		prev = NULL;
		dom_node_get_previous_sibling(n, &prev);
		dom_node_unref(n);
		if (prev == NULL)
			break;
		n = prev;
		i++;
	}
	duk_push_int(ctx, i);
	return 1;
}

/* __nsparsing(document): is NetSurf's parser still building it? */
static duk_ret_t nsweb_parsing(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	html_content *c = NULL;

	if (n != NULL)
		dom_node_get_user_data(n,
				corestring_dom___ns_key_html_content_data,
				(void *) &c);
	duk_push_boolean(ctx, c != NULL && c->parser != NULL &&
			!c->parse_completed);
	return 1;
}

static void nsweb_xml_msg(uint32_t severity, void *ctx, const char *msg, ...)
{
	(void)severity; (void)ctx; (void)msg;
}

/* __nsframexml(element): the document of an <iframe>/<object> whose content
 * is XML (image/svg+xml, text/xml, application/xml).  Returns undefined
 * when there is no content yet, null when the content is not XML (HTML
 * frames have a native contentDocument), false when the XML is not
 * well-formed, else a new XML document parsed from the content's source. */
static duk_ret_t nsweb_framexml(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	dom_document *doc = NULL, *xdoc = NULL;
	html_content *c = NULL;
	struct hlcache_handle *h = NULL;
	int i;
	struct content_html_object *o;
	dom_xml_parser *parser;
	lwc_string *mime;
	const uint8_t *data;
	size_t size = 0;
	bool xml;

	if (n == NULL)
		return 0;
	if (dom_node_get_owner_document(n, &doc) != DOM_NO_ERR || doc == NULL)
		return 0;
	dom_node_get_user_data(doc, corestring_dom___ns_key_html_content_data,
			(void *) &c);
	dom_node_unref(doc);
	if (c == NULL)
		return 0;
	for (i = 0; c->bw != NULL && i < c->bw->iframe_count; i++) {
		if (c->bw->iframes[i]->webos_node == n)
			h = c->bw->iframes[i]->current_content;
	}
	for (o = c->object_list; o != NULL && h == NULL; o = o->next) {
		if (!o->background && o->box != NULL && o->box->node == n)
			h = o->content;
	}
	if (h == NULL)
		return 0;
	if (content_get_status(h) != CONTENT_STATUS_DONE &&
	    content_get_status(h) != CONTENT_STATUS_READY)
		return 0;
	mime = content_get_mime_type(h);
	xml = mime != NULL && content_get_type(h) != CONTENT_HTML &&
		strstr(lwc_string_data(mime), "xml") != NULL;
	if (mime != NULL)
		lwc_string_unref(mime);
	if (!xml) {
		duk_push_null(ctx);
		return 1;
	}
	data = content_get_source_data(h, &size);
	if (data == NULL)
		return 0;
	parser = dom_xml_parser_create(NULL, "UTF-8", nsweb_xml_msg, NULL,
			&xdoc);
	if (parser == NULL)
		return 0;
	if (dom_xml_parser_parse_chunk(parser, (uint8_t *)data, size) !=
			DOM_XML_OK ||
	    dom_xml_parser_completed(parser) != DOM_XML_OK) {
		dom_xml_parser_destroy(parser);
		if (xdoc != NULL)
			dom_node_unref(xdoc);
		duk_push_false(ctx);
		return 1;
	}
	dom_xml_parser_destroy(parser);
	if (xdoc == NULL)
		return 0;
	dukky_push_node(ctx, (dom_node *)xdoc);
	dom_node_unref(xdoc);
	return 1;
}

/* __nsdocwrite(document, html): replace the document's children with a
 * fresh parse of html (document.open/write/close on a finished document).
 * Scripts in it are not run. */
static duk_ret_t nsweb_docwrite(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	duk_size_t len;
	const char *s = duk_safe_to_lstring(ctx, 1, &len);
	dom_hubbub_parser_params params;
	dom_hubbub_parser *parser = NULL;
	dom_document_fragment *frag = NULL;
	dom_node *child = NULL, *next, *ref;
	dom_node_type t;

	if (n == NULL || dom_node_get_node_type(n, &t) != DOM_NO_ERR ||
	    t != DOM_DOCUMENT_NODE)
		return 0;

	/* empty the document first: the parse sets its quirks mode only
	 * while it has no root */
	while (dom_node_get_first_child(n, &child) == DOM_NO_ERR &&
	       child != NULL) {
		dom_exception e;
		ref = NULL;
		e = dom_node_remove_child(n, child, &ref);
		if (ref != NULL)
			dom_node_unref(ref);
		dom_node_unref(child);
		child = NULL;
		if (e != DOM_NO_ERR) {
			NSLOG(netsurf, INFO, "docwrite: can't empty document (%d)", e);
			return 0;
		}
	}

	/* parse with the document's own factory, so the nodes are its */
	memset(&params, 0, sizeof params);
	params.enc = "UTF-8";
	params.fix_enc = true;
	params.enable_script = false;
	if (dom_hubbub_fragment_parser_create(&params, (dom_document *)n,
			&parser, &frag) != DOM_HUBBUB_OK)
		return 0;
	if (dom_hubbub_parser_parse_chunk(parser, (const uint8_t *)s, len) !=
			DOM_HUBBUB_OK ||
	    dom_hubbub_parser_completed(parser) != DOM_HUBBUB_OK)
		goto out;

	/* the doctype is on the document already; move <html> over */
	dom_node_get_first_child(frag, &child);
	while (child != NULL) {
		next = NULL;
		dom_node_get_next_sibling(child, &next);
		ref = NULL;
		if (dom_node_remove_child(frag, child, &ref) == DOM_NO_ERR &&
		    ref != NULL)
			dom_node_unref(ref);
		ref = NULL;
		if (dom_node_append_child(n, child, &ref) == DOM_NO_ERR &&
		    ref != NULL)
			dom_node_unref(ref);
		dom_node_unref(child);
		child = next;
	}
out:
	dom_hubbub_parser_destroy(parser);
	if (frag != NULL)
		dom_node_unref(frag);
	return 0;
}

/* the html content of a node's document, or NULL */
html_content *nsweb_node_html(dom_node *n)
{
	dom_document *doc = NULL;
	html_content *c = NULL;
	dom_node_type t;

	if (n == NULL)
		return NULL;
	if (dom_node_get_node_type(n, &t) == DOM_NO_ERR &&
	    t == DOM_DOCUMENT_NODE) {
		doc = (dom_document *) dom_node_ref(n);
	} else if (dom_node_get_owner_document(n, &doc) != DOM_NO_ERR) {
		return NULL;
	}
	if (doc == NULL)
		return NULL;
	dom_node_get_user_data(doc, corestring_dom___ns_key_html_content_data,
			(void *) &c);
	dom_node_unref(doc);
	return c;
}

#ifdef __webos__
/* the html content of a context's window document, or NULL */
static html_content *nsweb_ctx_html(duk_context *ctx)
{
	html_content *c = NULL;
	duk_get_global_string(ctx, "document");
	if (duk_is_object(ctx, -1))
		c = nsweb_node_html(nsweb_node_arg(ctx, -1));
	duk_pop(ctx);
	return c;
}

/* exported interface documented in ns_web.h */
bool nsweb_ctx_paused(duk_context *ctx)
{
	html_content *c;

	if (html_webos_paused_n == 0)
		return false;
	c = nsweb_ctx_html(ctx);
	return c != NULL && c->webos_paused;
}
#endif

#include "ns_ws.inc"

/* the window's scroll offset, CSS px */
static void nsweb_window_scroll(html_content *c, int *sx, int *sy)
{
	struct browser_window *bw = c->bw;
	*sx = *sy = 0;
	if (bw == NULL)
		return;
	if (bw->window != NULL) {
		guit->window->get_scroll(bw->window, sx, sy);
	} else {
		*sx = scrollbar_get_offset(bw->scroll_x);
		*sy = scrollbar_get_offset(bw->scroll_y);
	}
	if (bw->scale > 0 && bw->scale != 1.0f) {
		*sx = (int)(*sx / bw->scale);
		*sy = (int)(*sy / bw->scale);
	}
}

/* __nsview(document): [viewport width, height, scrollX, scrollY,
 * document width, height] in CSS px, from the current layout */
/* the viewport; before the first layout the window's size: it exists
 * before any layout in browsers (innerWidth > 0) */
static void nsweb_viewport(html_content *c, int *w, int *h)
{
	int bw_w = 0, bw_h = 0;

	*w = FIXTOINT(c->media.width);
	*h = FIXTOINT(c->media.height);
	if (*w > 0 && *h > 0)
		return;
	if (c->bw != NULL && browser_window_get_dimensions(c->bw, &bw_w,
			&bw_h) == NSERROR_OK && bw_w > 0 && bw_h > 0) {
		*w = bw_w;
		*h = bw_h;
	} else if (c->base.available_width > 0) {
		*w = c->base.available_width;
		*h = c->base.available_height > 0 ?
				c->base.available_height : 680;
	} else {
		*w = 1024;
		*h = 680;
	}
}

static bool nsweb_media_matches(html_content *c, const char *q, size_t l)
{
	css_media media;
	bool match = false;
	char *f;
	int w, h;

	nsweb_viewport(c, &w, &h);
	media = c->media;
	media.width = INTTOFIX(w);
	media.height = INTTOFIX(h);
	f = css_flatten_media_query(q, l);
	if (f == NULL)
		return false;
	/* em and rem here are the initial font size, not the root's */
	const css_unit_ctx unit = {
		.viewport_width = media.width,
		.viewport_height = media.height,
		.font_size_default = c->unit_len_ctx.font_size_default > 0 ?
			c->unit_len_ctx.font_size_default : INTTOFIX(16),
		.font_size_minimum = c->unit_len_ctx.font_size_minimum,
		.device_dpi = c->unit_len_ctx.device_dpi > 0 ?
			c->unit_len_ctx.device_dpi : INTTOFIX(96),
		.root_style = NULL,
	};
	if (f[0] == '\0')
		match = true;
	else
		css_media_query_matches(f, strlen(f), &unit, &media, &match);
	free(f);
	return match;
}

/* exported interface documented in html/box_special.h */
bool html_media_matches(dom_node *node, const char *query)
{
	html_content *c = nsweb_node_html(node);

	return c == NULL || nsweb_media_matches(c, query, strlen(query));
}

/* __nsmedia(document, query): does it match, as @media would have it? */
static duk_ret_t nsweb_media(duk_context *ctx)
{
	html_content *c = nsweb_node_html(nsweb_node_arg(ctx, 0));
	duk_size_t l;
	const char *q = duk_safe_to_lstring(ctx, 1, &l);

	if (c == NULL)
		return 0;
	duk_push_boolean(ctx, nsweb_media_matches(c, q, l));
	return 1;
}

static duk_ret_t nsweb_view(duk_context *ctx)
{
	html_content *c = nsweb_node_html(nsweb_node_arg(ctx, 0));
	int sx, sy;
	duk_idx_t a;

	if (c == NULL)
		return 0;
	if (duk_to_boolean(ctx, 1))
		html_webos_layout_for_script(c);
	nsweb_window_scroll(c, &sx, &sy);
	{
		int vw, vh;
		nsweb_viewport(c, &vw, &vh);
		a = duk_push_array(ctx);
		duk_push_int(ctx, vw);
		duk_put_prop_index(ctx, a, 0);
		duk_push_int(ctx, vh);
		duk_put_prop_index(ctx, a, 1);
	}
	duk_push_int(ctx, sx);
	duk_put_prop_index(ctx, a, 2);
	duk_push_int(ctx, sy);
	duk_put_prop_index(ctx, a, 3);
	duk_push_int(ctx, c->base.width);
	duk_put_prop_index(ctx, a, 4);
	duk_push_int(ctx, c->base.height);
	duk_put_prop_index(ctx, a, 5);
	return 1;
}

#ifdef __webos__
/* frontends/framebuffer/webos.h */
bool webos_ignore_script_scroll_to_top(void);
void webos_cf_blocked(const char *url, const char *title);

/* __nscfblocked(document): the page is a bot check that has not let us
 * through; the card offers the link for another device.  The URL and
 * title are the page's own (never a script's), top level pages only, and
 * once per page */
static duk_ret_t nsweb_cfblocked(duk_context *ctx)
{
	html_content *c = nsweb_node_html(nsweb_node_arg(ctx, 0));
	static const html_content *last;

	if (c == NULL || c->bw == NULL || c->bw->parent != NULL || c == last)
		return 0;
	last = c;
	webos_cf_blocked(nsurl_access(content_get_url(&c->base)),
			 content__get_title(&c->base));
	return 0;
}
#endif

/* __nsscrollto(document, x, y): scroll the document's window */
static duk_ret_t nsweb_scrollto(duk_context *ctx)
{
	html_content *c = nsweb_node_html(nsweb_node_arg(ctx, 0));
	struct rect r;
	float scale;

	if (c == NULL || c->bw == NULL)
		return 0;
	scale = c->bw->scale > 0 ? c->bw->scale : 1.0f;
	r.x0 = r.x1 = (int)(duk_to_number(ctx, 1) * scale);
	r.y0 = r.y1 = (int)(duk_to_number(ctx, 2) * scale);
	if (r.x0 < 0) r.x0 = r.x1 = 0;
	if (r.y0 < 0) r.y0 = r.y1 = 0;
#ifdef __webos__
	if (r.x0 == 0 && r.y0 == 0 && webos_ignore_script_scroll_to_top()) {
		NSLOG(netsurf, INFO, "ignored script scroll to top");
		return 0;
	}
#endif
	browser_window_scroll_to_rect(c->bw, &r);
	return 0;
}

/* a box's element's border box in page coordinates (inline elements: the
 * union of their fragments) */
void nsweb_box_page_rect(struct box *b, int *px0, int *py0, int *px1,
		int *py1);
void nsweb_box_page_rect(struct box *b, int *px0, int *py0, int *px1,
		int *py1)
{
	struct box *s, *end;
	int x0 = 0, y0 = 0, x1 = 0, y1 = 0, x, y;
	bool any = false;

	if (b->type == BOX_INLINE && b->inline_end != NULL) {
		/* an inline element: the union of its fragments */
		end = b->inline_end;
		for (s = b; s != NULL; s = s->next) {
			if (s->type != BOX_INLINE_END &&
			    (s->width > 0 || s->height > 0 || s == b)) {
				box_coords(s, &x, &y);
				x -= s->border[LEFT].width;
				y -= s->border[TOP].width;
				if (!any) {
					x0 = x; y0 = y;
					x1 = x + s->border[LEFT].width + s->padding[LEFT] + s->width + s->padding[RIGHT] + s->border[RIGHT].width;
					y1 = y + s->border[TOP].width + s->padding[TOP] + s->height + s->padding[BOTTOM] + s->border[BOTTOM].width;
					any = true;
				} else {
					int r = x + s->border[LEFT].width + s->padding[LEFT] + s->width + s->padding[RIGHT] + s->border[RIGHT].width;
					int bt = y + s->border[TOP].width + s->padding[TOP] + s->height + s->padding[BOTTOM] + s->border[BOTTOM].width;
					if (x < x0) x0 = x;
					if (y < y0) y0 = y;
					if (r > x1) x1 = r;
					if (bt > y1) y1 = bt;
				}
			}
			if (s == end)
				break;
		}
	} else {
		box_coords(b, &x, &y);
		x0 = x - b->border[LEFT].width;
		y0 = y - b->border[TOP].width;
		x1 = x + b->padding[LEFT] + b->width + b->padding[RIGHT] + b->border[RIGHT].width;
		y1 = y + b->padding[TOP] + b->height + b->padding[BOTTOM] + b->border[BOTTOM].width;
	}

	*px0 = x0; *py0 = y0; *px1 = x1; *py1 = y1;
}

/* __nsshadow(host, fragment): the fragment becomes host's shadow root;
 * whether it did */
static duk_ret_t nsweb_shadow(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0), *f = nsweb_node_arg(ctx, 1);
	html_content *c;

	if (n == NULL || f == NULL ||
	    dom_element_attach_shadow((dom_element *) n,
			(dom_document_fragment *) f) != DOM_NO_ERR)
		return 0;
	c = nsweb_node_html(n);
	if (c != NULL) {
		c->webos_shadow = true;
		html_webos_tree_changed(c);
	}
	duk_push_true(ctx);
	return 1;
}

/* __nssheet(node, text): a stylesheet for __nsadopt, by number; it is
 * parsed when used, and once for equal texts */
static duk_ret_t nsweb_sheet(duk_context *ctx)
{
	html_content *c = nsweb_node_html(nsweb_node_arg(ctx, 0));
	duk_size_t l;
	const char *t = duk_safe_to_lstring(ctx, 1, &l);

	duk_push_uint(ctx, c == NULL ? 0 : html_shadow_sheet(c, t, l));
	return 1;
}

/* __nsadopt(root, [numbers]): a shadow root's adopted stylesheets */
static duk_ret_t nsweb_adopt(duk_context *ctx)
{
	dom_node *f = nsweb_node_arg(ctx, 0);
	html_content *c = nsweb_node_html(f);
	unsigned int *a, i, n = duk_get_length(ctx, 1);

	if (c == NULL || dom_node_shadow_host(f) == NULL || n > 4096)
		return 0;
	a = calloc(n + 1, sizeof(*a));
	if (a == NULL)
		return 0;
	for (i = 0; i < n; i++) {
		duk_get_prop_index(ctx, 1, i);
		a[i] = duk_to_uint(ctx, -1);
		duk_pop(ctx);
	}
	html_shadow_adopt(c, (dom_document_fragment *) f, a, n);
	free(a);
	html_webos_tree_changed(c);
	return 0;
}

/** add the shadow roots in and below root to the array at the top */
static void nsweb_push_roots(duk_context *ctx, dom_node *root, unsigned int *i)
{
	dom_node *n = dom_node_ref(root);

	while (n != NULL) {
		dom_node *s = (dom_node *) dom_node_shadow_root(n);
		if (s != NULL) {
			dukky_push_node(ctx, s);
			duk_put_prop_index(ctx, -2, (*i)++);
			nsweb_push_roots(ctx, s, i);
		}
		n = nsweb_next(root, n, true);
	}
}

/** add the elements called name (or, if that is empty, those with a "-" in
 * their name or an is attribute) in and below root, through shadow trees */
static void nsweb_push_custom(duk_context *ctx, dom_node *root,
		const char *name, size_t len, unsigned int *i)
{
	dom_node *n = dom_node_ref(root);

	while (n != NULL) {
		dom_node_type t = DOM_TEXT_NODE;
		dom_string *s = NULL;
		dom_node *sr;
		bool descend = true;

		dom_node_get_node_type(n, &t);
		if (t == DOM_ELEMENT_NODE &&
		    dom_node_get_node_name(n, &s) == DOM_NO_ERR && s != NULL) {
			size_t l = dom_string_byte_length(s);
			const char *d = dom_string_data(s);
			bool ok;
			if (len > 0) {
				ok = l == len && strncasecmp(d, name, l) == 0;
			} else {
				ok = memchr(d, '-', l) != NULL;
				if (!ok)
					dom_element_has_attribute(
							(dom_element *) n,
							corestring_dom_is, &ok);
			}
			descend = l != 8 || strncasecmp(d, "template", 8) != 0;
			dom_string_unref(s);
			if (ok && dukky_push_node(ctx, n))
				duk_put_prop_index(ctx, -2, (*i)++);
		}
		sr = (dom_node *) dom_node_shadow_root(n);
		if (sr != NULL)
			nsweb_push_custom(ctx, sr, name, len, i);
		n = nsweb_next(root, n, descend);
	}
}

/* __nsflat(op, node[, name]): the shadow tree relations of a node
 * (modern.js) */
static duk_ret_t nsweb_flat(duk_context *ctx)
{
	int op = duk_to_int(ctx, 0);
	dom_node *n = nsweb_node_arg(ctx, 1), *r = NULL;
	unsigned int i = 0;

	if (n == NULL)
		return 0;
	switch (op) {
	case 0:	/* assignedSlot */
		r = dom_node_assigned_slot(n);
		break;
	case 1:	/* assignedNodes */
		duk_push_array(ctx);
		while ((r = dom_slot_next_assigned(n, r)) != NULL) {
			dukky_push_node(ctx, r);
			duk_put_prop_index(ctx, -2, i++);
		}
		return 1;
	case 2:	/* in a document, also through hosts? */
		for (r = n; r != NULL; r = dom_node_composed_parent(n))
			n = r;
		{
			dom_node_type t;
			duk_push_boolean(ctx, dom_node_get_node_type(n, &t) ==
				DOM_NO_ERR && t == DOM_DOCUMENT_NODE);
		}
		return 1;
	case 3:	/* shadow roots in and below it */
		duk_push_array(ctx);
		if (dom_shadow_used())
			nsweb_push_roots(ctx, n, &i);
		return 1;
	case 9:	/* (custom) elements in and below it */
		{
			char name[128];
			duk_size_t l;
			const char *s = duk_safe_to_lstring(ctx, 2, &l);
			if (l >= sizeof name)
				return 0;
			memcpy(name, s, l);
			duk_push_array(ctx);
			nsweb_push_custom(ctx, n, name, l, &i);
		}
		return 1;
	case 4:	/* in a document's own tree? */
		dom_node_ref(n);
		while (r = NULL, dom_node_get_parent_node(n, &r) ==
				DOM_NO_ERR && r != NULL) {
			dom_node_unref(n);
			n = r;
		}
		{
			dom_node_type t = DOM_ELEMENT_NODE;
			dom_node_get_node_type(n, &t);
			dom_node_unref(n);
			duk_push_boolean(ctx, t == DOM_DOCUMENT_NODE);
		}
		return 1;
	case 5:	/* composed path */
		duk_push_array(ctx);
		while (n != NULL) {
			dukky_push_node(ctx, n);
			duk_put_prop_index(ctx, -2, i++);
			r = dom_node_assigned_slot(n);
			n = r != NULL ? r : dom_node_composed_parent(n);
		}
		return 1;
	case 6:	/* shadow root */
		r = (dom_node *) dom_node_shadow_root(n);
		break;
	case 7:	/* host */
		r = dom_node_shadow_host(n);
		break;
	case 8:	/* a <template shadowrootmode> becomes its parent's root */
		{
			html_content *c = nsweb_node_html(n);
			duk_push_boolean(ctx, c != NULL &&
				html_shadow_from_template(c, n));
		}
		return 1;
	}
	if (r == NULL) {
		duk_push_null(ctx);
		return 1;
	}
	return dukky_push_node(ctx, r) ? 1 : 0;
}

/** the event of an Event object, or NULL */
static dom_event *nsweb_event_arg(duk_context *ctx, int i)
{
	event_private_t *p = NULL;

	if (duk_is_object(ctx, i)) {
		duk_get_prop_string(ctx, i, dukky_magic_string_private);
		p = duk_get_pointer(ctx, -1);
		duk_pop(ctx);
	}
	return p == NULL ? NULL : p->evt;
}

/* __nsevent(event[, composed]): the innermost target; sets composed */
static duk_ret_t nsweb_event(duk_context *ctx)
{
	dom_event *evt = nsweb_event_arg(ctx, 0);
	dom_event_target *t = NULL;
	duk_bool_t ok;

	if (evt == NULL)
		return 0;
	if (duk_is_boolean(ctx, 1)) {
		dom_event_set_composed(evt, duk_get_boolean(ctx, 1));
		return 0;
	}
	if (dom_event_get_origin(evt, &t) != DOM_NO_ERR || t == NULL)
		return 0;
	ok = dukky_push_node(ctx, (dom_node *) t);
	dom_node_unref(t);
	return ok ? 1 : 0;
}

/* __nscomposed(event): whether it leaves shadow trees */
static duk_ret_t nsweb_composed(duk_context *ctx)
{
	dom_event *evt = nsweb_event_arg(ctx, 0);
	bool c = false;

	if (evt != NULL)
		dom_event_get_composed(evt, &c);
	duk_push_boolean(ctx, c);
	return 1;
}

/** make w, h (a box's padding box) cover what is in it: the scrollable
 * overflow area, also of boxes that clip it */
static void nsweb_scroll_extent(const struct box *b, int *w, int *h)
{
	const struct box *c;
	int pass, x, y, pr = 0, pb = 0;
	bool clips = false, rel = b->style == NULL || css_computed_position(b->style) !=
			CSS_POSITION_STATIC;

	if (b->type == BOX_INLINE || b->type == BOX_TEXT)
		return;
	if (b->style != NULL && box_overflow_y(b) !=
			CSS_OVERFLOW_VISIBLE) {
		clips = true;
		pr = b->padding[RIGHT];
		pb = b->padding[BOTTOM];
	}
	for (pass = 0; pass < 2; pass++) {
		for (c = pass == 0 ? b->children : b->float_children; c != NULL;
		     c = pass == 0 ? c->next : c->next_float) {
			uint8_t pos = CSS_POSITION_STATIC;
			if (pass == 0 && (c->type == BOX_FLOAT_LEFT ||
					c->type == BOX_FLOAT_RIGHT))
				continue;
			if (c->style != NULL)
				pos = css_computed_position(c->style);
			if (pos == CSS_POSITION_FIXED ||
			    (pos == CSS_POSITION_ABSOLUTE && !rel))
				continue;	/* not contained by it */
			x = c->x + c->descendant_x1;
			y = c->y + c->descendant_y1;
			if (pos != CSS_POSITION_ABSOLUTE) {
				x += pr;
				y += pb;
				if (clips && c->type == BOX_BLOCK &&
				    c->margin[BOTTOM] > 0)
					y += c->margin[BOTTOM];
			}
			if (x > *w)
				*w = x;
			if (y > *h)
				*h = y;
		}
	}
}

/* a length as "name: 1.500px " or "name: 50% " (percent text as given) */
static void nsweb_more_len(FILE *f, html_content *c,
		const css_computed_style *s, const char *name, css_fixed v,
		css_unit u)
{
	if (u == CSS_UNIT_PCT) {
		if (!css_calc_is(v))
			fprintf(f, "%s: %.3f%% ", name, FIXTOFLT(v));
		return;
	}
	fprintf(f, "%s: %.3fpx ", name, FIXTOFLT(css_unit_len2device_px(s,
			&c->unit_len_ctx, v, u)));
}

/* transform as a matrix (translations: percentages of the box), or none */
static void nsweb_more_transform(FILE *f, html_content *c,
		const css_computed_style *s, const struct box *b)
{
	css_fixed v = 0;
	css_unit u = CSS_UNIT_PX;
	float rot = 0, sx = 1, sy = 1, k = 0, t[2] = { 0, 0 }, cs, sn;
	int i;

	for (i = 0; i < 2; i++) {
		if ((i ? css_computed_ns_translate_y(s, &v, &u) :
		     css_computed_ns_translate_x(s, &v, &u)) !=
				CSS_NS_TRANSLATE_SET)
			continue;
		if (u == CSS_UNIT_PCT) {
			int sz = b == NULL ? 0 : i ?
				b->border[TOP].width + b->padding[TOP] +
				b->height + b->padding[BOTTOM] +
				b->border[BOTTOM].width :
				b->border[LEFT].width + b->padding[LEFT] +
				b->width + b->padding[RIGHT] +
				b->border[RIGHT].width;
			t[i] = css_calc_is(v) ? 0 : FIXTOFLT(v) * sz / 100;
		} else {
			t[i] = FIXTOFLT(css_unit_len2device_px(s,
					&c->unit_len_ctx, v, u));
		}
	}
	if (css_computed_ns_rotate(s, &v, &u) == CSS_NS_TRANSLATE_SET)
		rot = FIXTOFLT(v) * 0.017453293f;
	if (css_computed_ns_tscale_x(s, &v, &u) == CSS_NS_TRANSLATE_SET)
		sx = FIXTOFLT(v);
	if (css_computed_ns_tscale_y(s, &v, &u) == CSS_NS_TRANSLATE_SET)
		sy = FIXTOFLT(v);
	if (css_computed_ns_tskew(s, &v, &u) == CSS_NS_TRANSLATE_SET)
		k = FIXTOFLT(v);
	if (t[0] == 0 && t[1] == 0 && rot == 0 && sx == 1 && sy == 1 &&
	    k == 0) {
		fprintf(f, "transform: none ");
		return;
	}
	cs = cosf(rot);
	sn = sinf(rot);
	fprintf(f, "transform: matrix(%.3f, %.3f, %.3f, %.3f, %.3f, %.3f) ",
			cs * sx, sn * sx, cs * k * sx - sn * sy,
			sn * k * sx + cs * sy, t[0], t[1]);
}

/* the computed properties nscss_dump_computed_style() has not got, in the
 * same form */
static void nsweb_dump_more(FILE *f, html_content *c,
		const css_computed_style *s, const struct box *b)
{
	static const char *const acont[] = { "", "normal", "flex-start",
		"flex-end", "center", "space-between", "space-around",
		"space-evenly", "safe flex-end", "safe center" };
	static const char *const aitem[] = { "", "normal", "flex-start",
		"flex-end", "center", "baseline", "auto", "",
		"safe flex-end", "safe center" };
	static const char *const just[] = { "", "normal", "flex-end",
		"center", "space-between", "space-around", "space-evenly",
		"start", "end", "left", "right", "safe flex-end",
		"safe center" };
	static const char *const fdir[] = { "", "row", "row-reverse",
		"column", "column-reverse" };
	static const char *const fwrap[] = { "", "nowrap", "wrap",
		"wrap-reverse" };
	static const char *const ofit[] = { "", "fill", "contain", "cover",
		"none", "scale-down" };
	static const char *const wmode[] = { "", "horizontal-tb",
		"vertical-rl", "vertical-lr" };
	static const char *const ctype[] = { "", "normal", "inline-size",
		"size" };
	static const char *const cur[] = { "", "auto", "crosshair", "default",
		"pointer", "move", "e-resize", "ne-resize", "nw-resize",
		"n-resize", "se-resize", "sw-resize", "s-resize", "w-resize",
		"text", "wait", "help", "progress", "none", "context-menu",
		"cell", "vertical-text", "alias", "copy", "no-drop",
		"not-allowed", "ew-resize", "ns-resize", "nesw-resize",
		"nwse-resize", "col-resize", "row-resize", "all-scroll" };
	static const struct {
		const char *name;
		uint8_t (*get)(const css_computed_style *, lwc_string **);
	} raw[] = {
		{ "grid-template-columns", css_computed_grid_template_columns },
		{ "grid-template-rows", css_computed_grid_template_rows },
		{ "justify-items", css_computed_justify_items },
		{ "justify-self", css_computed_justify_self },
	};
	css_fixed v = 0;
	css_unit u = CSS_UNIT_PX;
	int32_t n = 0;
	uint8_t t;
	size_t i;
	lwc_string **urls = NULL;
#define KW(name, table, val) do { t = (val); \
	if (t > 0 && t < sizeof(table) / sizeof(table[0])) \
		fprintf(f, name ": %s ", table[t]); } while (0)

	nsweb_more_transform(f, c, s, b);
	KW("align-content", acont, css_computed_align_content(s));
	KW("align-items", aitem, css_computed_align_items(s));
	KW("align-self", aitem, css_computed_align_self(s));
	KW("justify-content", just, css_computed_justify_content(s));
	KW("flex-direction", fdir, css_computed_flex_direction(s));
	KW("flex-wrap", fwrap, css_computed_flex_wrap(s));
	KW("object-fit", ofit, css_computed_object_fit(s));
	KW("writing-mode", wmode, css_computed_writing_mode(s));
	KW("container-type", ctype, css_computed_container_type(s));
	KW("cursor", cur, css_computed_cursor(s, &urls));
#undef KW
	fprintf(f, "box-sizing: %s ", css_computed_box_sizing(s) ==
			CSS_BOX_SIZING_BORDER_BOX ? "border-box" : "content-box");
	fprintf(f, "color-scheme: %s ", css_computed_color_scheme(s) ==
			CSS_COLOR_SCHEME_DARK ? "dark" : "normal");
	fprintf(f, "scrollbar-width: %s ", css_computed_scrollbar_width(s) ==
			CSS_SCROLLBAR_WIDTH_NONE ? "none" : "auto");
	fprintf(f, "pointer-events: %s ", css_computed_pointer_events(s) ==
			CSS_POINTER_EVENTS_NONE ? "none" : "auto");
	if (css_computed_flex_grow(s, &v) == CSS_FLEX_GROW_SET)
		fprintf(f, "flex-grow: %.3f ", FIXTOFLT(v));
	if (css_computed_flex_shrink(s, &v) == CSS_FLEX_SHRINK_SET)
		fprintf(f, "flex-shrink: %.3f ", FIXTOFLT(v));
	t = css_computed_flex_basis(s, &v, &u);
	if (t == CSS_FLEX_BASIS_SET)
		nsweb_more_len(f, c, s, "flex-basis", v, u);
	else
		fprintf(f, "flex-basis: %s ", t == CSS_FLEX_BASIS_CONTENT ?
				"content" : "auto");
	if (css_computed_row_gap(s, &v, &u) == CSS_ROW_GAP_SET)
		nsweb_more_len(f, c, s, "row-gap", v, u);
	if (css_computed_column_gap(s, &v, &u) == CSS_COLUMN_GAP_SET)
		nsweb_more_len(f, c, s, "column-gap", v, u);
	if (css_computed_order(s, &n) == CSS_ORDER_SET)
		fprintf(f, "order: %d ", (int) n);
	if (css_computed_column_count(s, &n) == CSS_COLUMN_COUNT_SET)
		fprintf(f, "column-count: %d ", (int) n);
	if (css_computed_aspect_ratio(s, &v) == CSS_ASPECT_RATIO_SET)
		fprintf(f, "aspect-ratio: %.3f / 1 ", FIXTOFLT(v));
	t = css_computed_line_clamp(s);
	if (t != CSS_LINE_CLAMP_INHERIT && t < CSS_LINE_CLAMP_NONE)
		fprintf(f, "-webkit-line-clamp: %d ", (int) t);
	for (i = 0; i < sizeof(raw) / sizeof(raw[0]); i++) {
		lwc_string *txt = NULL;
		if (raw[i].get(s, &txt) == CSS_GRID_RAW_SET && txt != NULL)
			fprintf(f, "%s: %.*s ", raw[i].name,
					(int) lwc_string_length(txt),
					lwc_string_data(txt));
	}
}

/* is the box in the tree shown now?  (one replaced while a script runs is
 * kept until it ends, with the boxes of elements since removed) */
static bool nsweb_box_current(html_content *c, const struct box *b)
{
	if (c->webos_old_trees == NULL)
		return true;
	while (b->parent != NULL)
		b = b->parent;
	return b == c->layout;
}

/** the border box of b and more, for __nsrect below */
static void nsweb_rect_vals(struct box *b, int sx, int sy, int *vals)
{
	int x0 = 0, y0 = 0, x1 = 0, y1 = 0;

	nsweb_box_page_rect(b, &x0, &y0, &x1, &y1);
	vals[0] = x0 - sx;
	vals[1] = y0 - sy;
	vals[2] = x1 - x0;
	vals[3] = y1 - y0;
	vals[4] = b->border[LEFT].width;
	vals[5] = b->border[TOP].width;
	vals[6] = b->border[RIGHT].width;
	vals[7] = b->border[BOTTOM].width;
	/* scroll size: the padding box, or the descendants' extent */
	vals[8] = b->padding[LEFT] + b->width + b->padding[RIGHT];
	vals[9] = b->padding[TOP] + b->height + b->padding[BOTTOM];
	nsweb_scroll_extent(b, &vals[8], &vals[9]);
	vals[10] = (b->type == BOX_INLINE) ? 1 : 0;
	vals[11] = b->padding[LEFT];
	vals[12] = b->padding[TOP];
	vals[13] = b->padding[RIGHT];
	vals[14] = b->padding[BOTTOM];
}

/** sizes as laid out, for __nsused below; up_to_date: with all changes */
static void nsweb_used_vals(struct box *b, bool up_to_date, int *v)
{
	int i;

	v[0] = b->width;
	v[1] = b->height;
	for (i = 0; i < 4; i++) {	/* (TOP, RIGHT, BOTTOM, LEFT) */
		v[2 + i] = b->padding[i];
		v[6 + i] = b->margin[i] == INT_MIN /* auto */ ? 0 : b->margin[i];
	}
	v[10] = b->style != NULL && css_computed_box_sizing(b->style) ==
			CSS_BOX_SIZING_BORDER_BOX;
	v[11] = up_to_date;
	v[12] = b->type == BOX_INLINE;
}

static duk_ret_t nsweb_push_ints(duk_context *ctx, const int *v, int n)
{
	duk_idx_t a = duk_push_array(ctx);
	int i;

	for (i = 0; i < n; i++) {
		duk_push_int(ctx, v[i]);
		duk_put_prop_index(ctx, a, i);
	}
	return 1;
}

/* What the elements measured in the layout made for a script while the page
 * was being parsed (html_webos_measure_early), by address of the element */
struct nsweb_early {
	dom_node *n;
	int rect[15];
	int used[13];
	uint8_t position;	/* CSS_POSITION_*, 0 without a style */
};
static struct nsweb_early *nsweb_early;
static unsigned int nsweb_early_n, nsweb_early_cap, nsweb_early_gen;
static html_content *nsweb_early_for;

static void nsweb_early_clear(void)
{
	nsweb_early_for = NULL;
	while (nsweb_early_n > 0)
		dom_node_unref(nsweb_early[--nsweb_early_n].n);
	free(nsweb_early);
	nsweb_early = NULL;
	nsweb_early_cap = 0;
}

/** the page has its layout now, or is gone */
void nsweb_early_drop(html_content *c)
{
	if (nsweb_early_for == c)
		nsweb_early_clear();
}

static void nsweb_early_walk(struct box *b)
{
	for (; b != NULL; b = b->next) {
		struct box *o = NULL;
		struct nsweb_early *e;

		if (b->node != NULL && !(b->flags & IS_CONTENTS) &&
		    dom_node_get_user_data(b->node,
				corestring_dom___ns_key_box_node_data,
				(void *) &o) == DOM_NO_ERR && o == b) {
			if (nsweb_early_n == nsweb_early_cap) {
				unsigned int cap = nsweb_early_cap * 2 + 256;
				void *p = realloc(nsweb_early, cap * sizeof(*e));
				if (p == NULL)
					return;
				nsweb_early = p;
				nsweb_early_cap = cap;
			}
			e = &nsweb_early[nsweb_early_n++];
			e->n = dom_node_ref(b->node);
			nsweb_rect_vals(b, 0, 0, e->rect);
			nsweb_used_vals(b, true, e->used);
			e->position = b->style != NULL ?
					css_computed_position(b->style) : 0;
		}
		nsweb_early_walk(b->children);
	}
}

static int nsweb_early_cmp(const void *a, const void *b)
{
	const dom_node *x = ((const struct nsweb_early *) a)->n;
	const dom_node *y = ((const struct nsweb_early *) b)->n;

	return x < y ? -1 : x > y;
}

static void nsweb_early_told(html_content *c)
{
	nsweb_early_walk(c->layout);
	qsort(nsweb_early, nsweb_early_n, sizeof(*nsweb_early),
			nsweb_early_cmp);
}

static const struct nsweb_early *nsweb_early_find(dom_node *n)
{
	struct nsweb_early key;

	if (nsweb_early_n == 0)
		return NULL;
	key.n = n;
	return bsearch(&key, nsweb_early, nsweb_early_n, sizeof(key),
			nsweb_early_cmp);
}

/**
 * What an element measures in a page that has no layout yet.
 *
 * When no more layouts may be made for the page, the last one goes on
 * answering: sizes seldom change much, and the alternative is an estimate.
 *
 * \return NULL if it is not displayed or there is no telling
 */
static const struct nsweb_early *nsweb_early_get(html_content *c, dom_node *n)
{
	if (nsweb_early_for != c || nsweb_early_gen != c->dom_generation) {
		struct nsweb_early *was = nsweb_early;
		unsigned int was_n = nsweb_early_n, was_cap = nsweb_early_cap;
		html_content *was_for = nsweb_early_for;

		nsweb_early = NULL;
		nsweb_early_n = nsweb_early_cap = 0;
		if (html_webos_measure_early(c, nsweb_early_told)) {
			nsweb_early_for = c;
			nsweb_early_gen = c->dom_generation;
			while (was_n > 0)
				dom_node_unref(was[--was_n].n);
			free(was);
		} else {
			nsweb_early = was;
			nsweb_early_n = was_n;
			nsweb_early_cap = was_cap;
			nsweb_early_for = was_for;
		}
	}
	return nsweb_early_for == c ? nsweb_early_find(n) : NULL;
}

/* __nsrect(element, fresh): the element's border box in the current layout,
 * relative to the viewport: [left, top, width, height, border-left, -top,
 * -right, -bottom, scrollWidth, scrollHeight, inline, padding-left, -top,
 * -right, -bottom]; null when it has no box (false: while the page is
 * parsed, and it is certain) */
static duk_ret_t nsweb_rect(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	html_content *c = nsweb_node_html(n);
	struct box *b = NULL;
	int vals[15], sx, sy;

	if (c == NULL)
		return 0;
	if (c->layout == NULL) {
		const struct nsweb_early *e = duk_to_boolean(ctx, 1) ?
				nsweb_early_get(c, n) : NULL;
		if (e != NULL)
			return nsweb_push_ints(ctx, e->rect, 15);
		if (!duk_to_boolean(ctx, 1) || nsweb_early_for != c ||
		    nsweb_early_gen != c->dom_generation)
			return 0;
		duk_push_boolean(ctx, 0);	/* (not displayed) */
		return 1;
	}
	if (duk_to_boolean(ctx, 1))
		html_webos_layout_for_script(c);
	if (dom_node_get_user_data(n, corestring_dom___ns_key_box_node_data,
			(void *) &b) != DOM_NO_ERR || b == NULL || b->node != n ||
			(b->flags & IS_CONTENTS))
		return 0;
	if (!nsweb_box_current(c, b))
		return 0;

	nsweb_window_scroll(c, &sx, &sy);
	nsweb_rect_vals(b, sx, sy, vals);
	return nsweb_push_ints(ctx, vals, 15);
}

/* __nselscroll(element, x, y): where the element's box is scrolled to, as
 * [x, y], after moving it to x, y (undefined: left as it is); null when it
 * is not one that scrolls */
static duk_ret_t nsweb_elscroll(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	html_content *c = nsweb_node_html(n);
	struct box *b = NULL;
	int v[2], r[2], i;
	bool set[2];
	duk_idx_t a;

	if (c == NULL || c->layout == NULL)
		return 0;
	html_webos_layout_for_script(c);
	if (dom_node_get_user_data(n, corestring_dom___ns_key_box_node_data,
			(void *) &b) != DOM_NO_ERR || b == NULL ||
			b->node != n || (b->flags & IS_CONTENTS) ||
			!nsweb_box_current(c, b))
		return 0;
	for (i = 0; i < 2; i++) {
		double d = 0;
		set[i] = !duk_is_undefined(ctx, 1 + i);
		if (set[i])
			d = duk_to_number(ctx, 1 + i);
		/* (NaN is 0) */
		v[i] = d > 0 ? (d < 1e8 ? (int)(d + 0.5) : 100000000) : 0;
	}
	if (!html_webos_box_scroll(c, b, set[0] ? &v[0] : NULL,
			set[1] ? &v[1] : NULL, &r[0], &r[1]))
		return 0;
	a = duk_push_array(ctx);
	for (i = 0; i < 2; i++) {
		duk_push_int(ctx, r[i]);
		duk_put_prop_index(ctx, a, i);
	}
	return 1;
}

/* __nsused(element): what its box was laid out with, in px: [content width,
 * height, padding top, right, bottom, left, margin top, right, bottom, left,
 * border-box sizing, whether that is up to date, inline]; null when it has
 * no box */
static duk_ret_t nsweb_used(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	html_content *c = nsweb_node_html(n);
	struct box *b = NULL;
	int v[13];

	if (c == NULL)
		return 0;
	if (c->layout == NULL) {
		const struct nsweb_early *e = nsweb_early_get(c, n);
		return e != NULL ? nsweb_push_ints(ctx, e->used, 13) : 0;
	}
	html_webos_layout_for_script(c);
	if (dom_node_get_user_data(n, corestring_dom___ns_key_box_node_data,
			(void *) &b) != DOM_NO_ERR || b == NULL || b->node != n ||
			(b->flags & IS_CONTENTS) || !nsweb_box_current(c, b))
		return 0;
	nsweb_used_vals(b, c->dom_generation == c->box_generation, v);
	return nsweb_push_ints(ctx, v, 13);
}

/* __nstouchy(): the page has scripts that want to know of a drag */
static duk_ret_t nsweb_touchy(duk_context *ctx)
{
	html_content *c = nsweb_ctx_html(ctx);
	if (c != NULL)
		c->webos_touchy = true;
	return 0;
}

/* __nselementFromPoint(document, x, y): the topmost element whose box is
 * at the viewport point, by the same hit test as a tap; null if none */
static duk_ret_t nsweb_element_from_point(duk_context *ctx)
{
	dom_node *d = nsweb_node_arg(ctx, 0);
	html_content *c = nsweb_node_html(d);
	struct box *b, *hit = NULL;
	int x = duk_to_int(ctx, 1), y = duk_to_int(ctx, 2);
	int sx, sy, bx = 0, by = 0;

	if (c == NULL || c->layout == NULL)
		return 0;
	html_webos_layout_for_script(c);
	nsweb_window_scroll(c, &sx, &sy);
	x += sx;
	y += sy;
	b = c->layout;
	if (x < 0 || y < 0)
		return 0;
	hit = b;
	{
		/* boxes come in document order: the last one is on top, but
		 * for what is painted under an earlier layer it is not in */
		struct html_hit over = { NULL };
		while ((b = box_at_point(&c->unit_len_ctx, b, x, y, &bx,
				&by)) != NULL) {
			if (html_hit_skip(b))
				continue;
			if (html_hit_over(b, &over))
				hit = b;
		}
	}
	/* a text box belongs to the inline element around it: its box is
	 * an earlier sibling (BOX_INLINE ... BOX_INLINE_END), not a parent */
	if (hit != NULL && hit->node == NULL) {
		struct box *sb;
		int depth = 0;
		for (sb = hit->prev; sb != NULL; sb = sb->prev) {
			if (sb->type == BOX_INLINE_END) {
				depth++;
			} else if (sb->type == BOX_INLINE) {
				if (depth == 0) {
					if (sb->node != NULL)
						hit = sb;
					break;
				}
				depth--;
			}
		}
	}
	/* the element: text belongs to its DOM parent, anonymous boxes to
	 * their parent box */
	for (; hit != NULL; hit = hit->parent) {
		dom_node_type t;
		if (hit->node == NULL ||
		    dom_node_get_node_type(hit->node, &t) != DOM_NO_ERR)
			continue;
		if (t == DOM_ELEMENT_NODE)
			break;
		if (t == DOM_TEXT_NODE) {
			dom_node *pn = NULL;
			duk_bool_t ok = 0;
			if (dom_node_get_parent_node(hit->node, &pn) ==
					DOM_NO_ERR && pn != NULL) {
				if (dom_node_get_node_type(pn, &t) ==
						DOM_NO_ERR &&
				    t == DOM_ELEMENT_NODE)
					ok = dukky_push_node(ctx, pn);
				dom_node_unref(pn);
			}
			if (ok)
				return 1;
		}
	}
	if (hit == NULL || !dukky_push_node(ctx, hit->node))
		return 0;
	return 1;
}

/** offsetParent, -Left and -Top in a page that has no layout yet */
static duk_ret_t nsweb_offset_early(duk_context *ctx, html_content *c,
		dom_node *n)
{
	const struct nsweb_early *e = nsweb_early_get(c, n), *o = NULL;
	dom_node *p = NULL, *up;
	dom_html_element_type et = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
	int x, y;
	duk_idx_t a;

	if (e == NULL)
		return 0;
	x = e->rect[0];
	y = e->rect[1];
	if (e->position != CSS_POSITION_FIXED)
		html_flat_parent(n, &p);
	while (p != NULL) {
		dom_node_type t;
		if (dom_node_get_node_type(p, &t) != DOM_NO_ERR ||
		    t != DOM_ELEMENT_NODE) {
			dom_node_unref(p);
			p = NULL;
			break;
		}
		if (dom_html_element_get_tag_type(p, &et) != DOM_NO_ERR)
			et = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
		if (et == DOM_HTML_ELEMENT_TYPE_BODY)
			break;
		o = nsweb_early_find(p);
		if (o != NULL && o->position != 0 &&
		    (o->position != CSS_POSITION_STATIC ||
		     et == DOM_HTML_ELEMENT_TYPE_TD ||
		     et == DOM_HTML_ELEMENT_TYPE_TH ||
		     et == DOM_HTML_ELEMENT_TYPE_TABLE)) {
			/* relative to the parent's padding edge */
			x -= o->rect[0] + o->rect[4];
			y -= o->rect[1] + o->rect[5];
			break;
		}
		up = NULL;
		html_flat_parent(p, &up);
		dom_node_unref(p);
		p = up;
	}
	a = duk_push_array(ctx);
	if (p != NULL) {
		dukky_push_node(ctx, p);
		dom_node_unref(p);
	} else {
		duk_push_null(ctx);
	}
	duk_put_prop_index(ctx, a, 0);
	duk_push_int(ctx, x);
	duk_put_prop_index(ctx, a, 1);
	duk_push_int(ctx, y);
	duk_put_prop_index(ctx, a, 2);
	return 1;
}

/* __nsoffset(element): [offsetParent, offsetLeft, offsetTop] from the
 * current layout, or null when the element has no box */
static duk_ret_t nsweb_offset(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0), *p = NULL, *up;
	html_content *c = nsweb_node_html(n);
	struct box *b = NULL, *pb = NULL;
	int x0, y0, x1, y1, px = 0, py = 0;
	dom_html_element_type et;
	duk_idx_t a;

	if (c == NULL)
		return 0;
	if (c->layout == NULL)
		return nsweb_offset_early(ctx, c, n);
	if (duk_to_boolean(ctx, 1))
		html_webos_layout_for_script(c);
	if (dom_node_get_user_data(n, corestring_dom___ns_key_box_node_data,
			(void *) &b) != DOM_NO_ERR || b == NULL || b->node != n ||
			(b->flags & IS_CONTENTS))
		return 0;
	if (!nsweb_box_current(c, b))
		return 0;
	nsweb_box_page_rect(b, &x0, &y0, &x1, &y1);

	/* position: fixed has no offsetParent; else the nearest positioned
	 * ancestor, a td/th/table (when itself static), or body */
	if (b->style == NULL ||
	    css_computed_position(b->style) != CSS_POSITION_FIXED) {
		html_flat_parent(n, &p);
		while (p != NULL) {
			dom_node_type t;
			struct box *ab = NULL;
			bool hit = false;
			if (dom_node_get_node_type(p, &t) != DOM_NO_ERR ||
			    t != DOM_ELEMENT_NODE) {
				dom_node_unref(p);
				p = NULL;
				break;
			}
			if (dom_html_element_get_tag_type(p, &et) != DOM_NO_ERR)
				et = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
			dom_node_get_user_data(p,
				corestring_dom___ns_key_box_node_data,
				(void *) &ab);
			if (ab != NULL && ab->node != p)
				ab = NULL;
			if (et == DOM_HTML_ELEMENT_TYPE_BODY) {
				hit = true;
			} else if (ab != NULL && ab->style != NULL) {
				uint8_t pos = css_computed_position(ab->style);
				if (pos != CSS_POSITION_STATIC)
					hit = true;
				else if (et == DOM_HTML_ELEMENT_TYPE_TD ||
					 et == DOM_HTML_ELEMENT_TYPE_TH ||
					 et == DOM_HTML_ELEMENT_TYPE_TABLE)
					hit = true;
			}
			if (hit) {
				pb = ab;
				break;
			}
			up = NULL;
			html_flat_parent(p, &up);
			dom_node_unref(p);
			p = up;
		}
	}
	if (p != NULL && pb != NULL && dom_html_element_get_tag_type(p, &et) ==
			DOM_NO_ERR && et != DOM_HTML_ELEMENT_TYPE_BODY) {
		/* relative to the parent's padding edge */
		box_coords(pb, &px, &py);
	} else {
		pb = NULL;
	}
	/* wherever it, and what is around it, is scrolled to */
	for (b = b->parent; b != NULL; b = b->parent) {
		x0 += scrollbar_get_offset(b->scroll_x);
		y0 += scrollbar_get_offset(b->scroll_y);
		if (b == pb)
			break;
	}
	a = duk_push_array(ctx);
	if (p != NULL) {
		dukky_push_node(ctx, p);
		dom_node_unref(p);
	} else {
		duk_push_null(ctx);
	}
	duk_put_prop_index(ctx, a, 0);
	duk_push_int(ctx, x0 - px);
	duk_put_prop_index(ctx, a, 1);
	duk_push_int(ctx, y0 - py);
	duk_put_prop_index(ctx, a, 2);
	return 1;
}

/* __nsquirks(document): 0 no quirks, 1 limited, 2 full */
static duk_ret_t nsweb_quirks(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	dom_document_quirks_mode q = DOM_DOCUMENT_QUIRKS_MODE_NONE;
	dom_node_type t;

	if (n != NULL && dom_node_get_node_type(n, &t) == DOM_NO_ERR &&
	    t == DOM_DOCUMENT_NODE)
		dom_document_get_quirks_mode((dom_document *)n, &q);
	duk_push_int(ctx, (int)q);
	return 1;
}

/* getComputedStyle cache.  With no laid-out box to read, a computed
 * style is selected afresh from the root down, ~1 ms an element on a big
 * sheet: 20-40 ms a call, and pages call it in loops.  Within one script
 * task the cascade can change only by a DOM change, which moves
 * dom_generation, so selection results are kept for the task and shared:
 * an element's ancestors are selected once, not once per call.  The
 * cache is emptied when the next task starts (dukky_reset_start_time). */
#define NSCC_SIZE 4096	/* hash slots */
#define NSCC_MAX 2048	/* entries kept */
static struct {
	unsigned int serial, gen, nsheets;
	html_content *c;
	css_fixed mw, mh;
	unsigned int n;
	dom_node *node[NSCC_SIZE];
	css_select_results *res[NSCC_SIZE];
	css_select_results *root_res;
} nscc;
unsigned int nsweb_task_serial;

void nsweb_computed_cache_flush(void)
{
	unsigned int i;
	if (nscc.n == 0)
		return;
	for (i = 0; i < NSCC_SIZE; i++) {
		if (nscc.node[i] != NULL) {
			css_select_results_destroy(nscc.res[i]);
			dom_node_unref(nscc.node[i]);
			nscc.node[i] = NULL;
			nscc.res[i] = NULL;
		}
	}
	nscc.n = 0;
	nscc.root_res = NULL;
	nscc.c = NULL;
}

static unsigned int nscc_slot(dom_node *n)
{
	uintptr_t h = (uintptr_t) n;
	h ^= h >> 7;
	h *= 2654435761u;
	return (unsigned int) (h >> 4) & (NSCC_SIZE - 1);
}

static css_select_results *nscc_get(dom_node *n)
{
	unsigned int i = nscc_slot(n);
	while (nscc.node[i] != NULL) {
		if (nscc.node[i] == n)
			return nscc.res[i];
		i = (i + 1) & (NSCC_SIZE - 1);
	}
	return NULL;
}

static void nscc_put(dom_node *n, css_select_results *r)
{
	unsigned int i = nscc_slot(n);
	while (nscc.node[i] != NULL)
		i = (i + 1) & (NSCC_SIZE - 1);
	nscc.node[i] = n;
	dom_node_ref(n);
	nscc.res[i] = r;
	nscc.n++;
}

/* the cache usable for this page now: emptied if it was for another */
static bool nscc_valid(html_content *c)
{
	if (nscc.serial != nsweb_task_serial || nscc.c != c ||
	    nscc.gen != c->dom_generation ||
	    nscc.nsheets != c->stylesheet_count ||
	    nscc.mw != c->media.width || nscc.mh != c->media.height ||
	    nscc.n > NSCC_MAX - 256)
		nsweb_computed_cache_flush();
	nscc.serial = nsweb_task_serial;
	nscc.c = c;
	nscc.gen = c->dom_generation;
	nscc.nsheets = c->stylesheet_count;
	nscc.mw = c->media.width;
	nscc.mh = c->media.height;
	return true;
}

/* select n's styles through the cache: the nearest cached ancestor's
 * style is the parent's; only the elements below it are selected.
 * Returns results the cache owns, or NULL (not in a document: the
 * caller selects without the cache). */
static css_select_results *nscc_select(html_content *c,
		css_select_ctx *sctx, dom_node *n)
{
	dom_node *p, *chain[256];
	void *saved[256];
	css_select_results *base = NULL, *r = NULL;
	dom_node_type type;
	int depth = 0, nsel, i;
	bool top_is_root = false;

	nscc_valid(c);
	if ((r = nscc_get(n)) != NULL)
		return r;
	/* the whole chain to the root, as the uncached path takes it:
	 * libcss reads the node data of ancestors (and their earlier
	 * siblings) while selecting, so all of it is detached alike */
	p = n;
	dom_node_ref(p);
	while (p != NULL && depth < 256) {
		dom_node *up = NULL;
		if (dom_node_get_node_type(p, &type) != DOM_NO_ERR)
			type = DOM_DOCUMENT_FRAGMENT_NODE;
		if (type != DOM_ELEMENT_NODE) {
			top_is_root = (type == DOM_DOCUMENT_NODE);
			dom_node_unref(p);
			break;
		}
		chain[depth++] = p;
		html_flat_parent(p, &up);
		p = up;
	}
	if (!top_is_root || depth == 0) {
		for (i = 0; i < depth; i++)
			dom_node_unref(chain[i]);
		return NULL;
	}
	/* chain[0..nsel-1] need selecting; chain[nsel] is cached */
	for (nsel = 0; nsel < depth; nsel++)
		if ((base = nscc_get(chain[nsel])) != NULL)
			break;
	if (base == NULL)
		nscc.root_res = NULL;
	for (i = 0; i < depth; i++)
		saved[i] = nscss_node_data_detach(chain[i]);
	r = base;
	for (i = nsel - 1; i >= 0; i--) {
		css_select_results *nr = nsweb_select(c, sctx, chain[i],
				r ? r->styles[CSS_PSEUDO_ELEMENT_NONE] : NULL,
				nscc.root_res ?
				nscc.root_res->styles[CSS_PSEUDO_ELEMENT_NONE] :
				NULL);
		if (nr == NULL) {
			r = NULL;
			break;
		}
		nscc_put(chain[i], nr);
		if (nscc.root_res == NULL)
			nscc.root_res = nr;
		r = nr;
	}
	for (i = 0; i < depth; i++) {
		nscss_node_data_restore(chain[i], saved[i]);
		dom_node_unref(chain[i]);
	}
	return r;
}

static duk_ret_t nsweb_computed(duk_context *ctx)
{
	node_private_t *priv;
	dom_node *n, *p, *chain[256];
	void *saved[256];
	css_select_ctx *sctx = NULL;
	css_stylesheet **temps = NULL;
	unsigned int ntemps = 0;
	dom_document *doc = NULL;
	html_content *c = NULL;
	css_select_results *prev = NULL, *root = NULL, *r = NULL;
	const css_computed_style *style = NULL;
	struct box *box = NULL;
	enum css_pseudo_element pe = CSS_PSEUDO_ELEMENT_NONE;
	dom_node_type type;
	int depth = 0, i;
	char *buf = NULL;
	size_t blen = 0;
	FILE *f;
	bool ovr = false;
	css_fixed om_w = 0, om_h = 0, ou_w = 0, ou_h = 0;

	duk_get_prop_string(ctx, 0, dukky_magic_string_private);
	priv = duk_get_pointer(ctx, -1);
	duk_pop(ctx);
	if (priv == NULL || priv->node == NULL ||
	    dom_node_get_node_type(priv->node, &type) != DOM_NO_ERR ||
	    type != DOM_ELEMENT_NODE)
		goto none;
	n = priv->node;
	if (duk_is_string(ctx, 1)) {
		const char *ps = duk_get_string(ctx, 1);
		while (*ps == ':')
			ps++;
		if (strcasecmp(ps, "before") == 0)
			pe = CSS_PSEUDO_ELEMENT_BEFORE;
		else if (strcasecmp(ps, "after") == 0)
			pe = CSS_PSEUDO_ELEMENT_AFTER;
	}

	if (dom_node_get_owner_document(n, &doc) != DOM_NO_ERR || doc == NULL)
		goto none;
	dom_node_get_user_data(doc, corestring_dom___ns_key_html_content_data,
			(void *) &c);
	dom_node_unref(doc);
	if (c == NULL || c->stylesheets == NULL)
		goto none;

	/* a viewport given (an iframe's document, its frame resized since
	 * it was laid out): media queries see that size for this call */
	if (duk_is_number(ctx, 2) && duk_is_number(ctx, 3)) {
		css_fixed w = FLTTOFIX(duk_to_number(ctx, 2));
		css_fixed h = FLTTOFIX(duk_to_number(ctx, 3));
		if (w != c->media.width || h != c->media.height) {
			ovr = true;
			om_w = c->media.width;
			om_h = c->media.height;
			ou_w = c->unit_len_ctx.viewport_width;
			ou_h = c->unit_len_ctx.viewport_height;
			c->media.width = c->unit_len_ctx.viewport_width = w;
			c->media.height = c->unit_len_ctx.viewport_height = h;
		}
	}

	/* laid out and nothing changed since: the box has it */
	if (!ovr && pe == CSS_PSEUDO_ELEMENT_NONE && !c->webos_rebox_pending &&
	    c->dom_generation == c->box_generation &&
	    dom_node_get_user_data(n, corestring_dom___ns_key_box_node_data,
			(void *) &box) == DOM_NO_ERR &&
	    box != NULL && box->node == n && box->style != NULL) {
		style = box->style;
		goto dump;
	}

	/* otherwise select it afresh, root first */
	sctx = html_css_sync_select_ctx(c, &temps, &ntemps);
	if (sctx == NULL)
		goto out;
	/* the shared per-task cache; a context made just for this call
	 * (temps) is gone after it, so then select without it */
	nscss_focus_check(c);
	if (!ovr && temps == NULL) {
		css_select_results *cr = nscc_select(c, sctx, n);
		if (cr != NULL) {
			style = cr->styles[pe];
			if (style == NULL)
				goto out;
			goto dump;
		}
	}
	p = n;
	dom_node_ref(p);
	while (p != NULL && depth < 256) {
		dom_node *up = NULL;
		if (dom_node_get_node_type(p, &type) != DOM_NO_ERR ||
		    type != DOM_ELEMENT_NODE) {
			dom_node_unref(p);
			break;
		}
		chain[depth++] = p;
		html_flat_parent(p, &up);
		p = up;
	}
	for (i = 0; i < depth; i++)
		saved[i] = nscss_node_data_detach(chain[i]);
	for (i = depth - 1; i >= 0; i--) {
		r = nsweb_select(c, sctx, chain[i],
				prev ? prev->styles[CSS_PSEUDO_ELEMENT_NONE] : NULL,
				root ? root->styles[CSS_PSEUDO_ELEMENT_NONE] : NULL);
		if (r == NULL)
			break;
		if (root == NULL)
			root = r;
		else if (prev != root && prev != NULL)
			css_select_results_destroy(prev);
		prev = r;
	}
	for (i = 0; i < depth; i++) {
		nscss_node_data_restore(chain[i], saved[i]);
		dom_node_unref(chain[i]);
	}
	if (r == NULL)
		goto out;
	style = r->styles[pe];
	if (style == NULL)
		goto out;

dump:
	f = open_memstream(&buf, &blen);
	if (f != NULL) {
		if (duk_is_boolean(ctx, 4)) {
			/* argument 5 true: the less common properties */
			struct box *tb = NULL;
			if (pe != CSS_PSEUDO_ELEMENT_NONE ||
			    dom_node_get_user_data(n,
					corestring_dom___ns_key_box_node_data,
					(void *) &tb) != DOM_NO_ERR ||
			    (tb != NULL && tb->node != n))
				tb = NULL;
			nsweb_dump_more(f, c, style, tb);
		} else if (duk_is_string(ctx, 4)) {
			/* argument 5: one custom property's value only */
			struct nsweb_custom_want w;
			duk_size_t wl;
			w.name = duk_safe_to_lstring(ctx, 4, &wl);
			w.nlen = wl;
			w.f = f;
			css_computed_custom_properties(style,
					nsweb_dump_custom, &w);
		} else {
			nscss_dump_computed_style(f, style);
		}
		fclose(f);
	}
out:
	if (prev != NULL && prev != root)
		css_select_results_destroy(prev);
	if (root != NULL)
		css_select_results_destroy(root);
	if (sctx != NULL)
		html_css_sync_select_ctx_done(c, sctx, temps, ntemps);
	if (ovr) {
		c->media.width = om_w;
		c->media.height = om_h;
		c->unit_len_ctx.viewport_width = ou_w;
		c->unit_len_ctx.viewport_height = ou_h;
	}
	if (buf != NULL) {
		duk_push_lstring(ctx, buf, blen);
		free(buf);
		return 1;
	}
none:
	duk_push_string(ctx, "");
	return 1;
}

/* __nsoldcss(element, more): the computed style the element was last laid
 * out with, as __nscomputed gives it: the "before-change style" of CSS
 * transitions.  "" without a box. */
static duk_ret_t nsweb_oldcss(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	html_content *c = n != NULL ? nsweb_node_html(n) : NULL;
	struct box *box = NULL;
	char *buf = NULL;
	size_t len = 0;
	FILE *f;

	if (c != NULL && dom_node_get_user_data(n,
			corestring_dom___ns_key_box_node_data,
			(void *) &box) == DOM_NO_ERR &&
	    box != NULL && box->node == n && box->style != NULL &&
	    (f = open_memstream(&buf, &len)) != NULL) {
		if (duk_get_boolean(ctx, 1))
			nsweb_dump_more(f, c, box->style, box);
		else
			nscss_dump_computed_style(f, box->style);
		fclose(f);
	}
	duk_push_lstring(ctx, buf != NULL ? buf : "", buf != NULL ? len : 0);
	free(buf);
	return 1;
}

/* copy css text with comments and runs of space made one space */
static void nsweb_css_put(FILE *f, const char *p, const char *e)
{
	bool sp = false;

	while (p < e && isspace((unsigned char) *p))
		p++;
	for (; p < e; p++) {
		if (p[0] == '/' && p + 1 < e && p[1] == '*') {
			for (p += 2; p + 1 < e && !(p[0] == '*' && p[1] == '/');)
				p++;
			p++;
			sp = true;
		} else if (isspace((unsigned char) *p) ||
				(unsigned char) *p < 32) {
			sp = true;
		} else {
			if (sp)
				fputc(' ', f);
			sp = false;
			fputc(*p, f);
		}
	}
}

/* the transition declarations of one sheet (anim: the animation ones, and the
 * names of its keyframes, with "@keyframes" for the selector): for each
 * media (\035 media)* \037 selector \037 property \037 value \036 */
static void nsweb_trans_scan(FILE *f, const char *p, size_t len, bool anim)
{
	const char *e = p + len, *s = p, *at[16], *atend[16];
	const char *sel = NULL, *selend = NULL;
	int depth = 0, paren = 0, i;
	bool keyframes[17] = { false };

	for (; p < e; p++) {
		char ch = *p;
		if (ch == '\\' && p + 1 < e) {
			p++;
		} else if (ch == '"' || ch == '\'') {
			for (p++; p < e && *p != ch && *p != '\n'; p++)
				if (*p == '\\')
					p++;
		} else if (ch == '/' && p + 1 < e && p[1] == '*') {
			for (p += 2; p + 1 < e && !(p[0] == '*' && p[1] == '/');)
				p++;
			p++;
		} else if (ch == '(') {
			paren++;
		} else if (ch == ')') {
			if (paren > 0)
				paren--;
		} else if (paren > 0 && ch != '}') {
			continue;
		} else if (ch == '{') {
			while (s < p && isspace((unsigned char) *s))
				s++;
			if (depth >= 16)
				return;
			at[depth] = NULL;
			keyframes[depth + 1] = keyframes[depth];
			if (*s == '@') {
				if (p - s > 6 && strncasecmp(s, "@media", 6) == 0) {
					at[depth] = s + 6;
					atend[depth] = p;
				} else if (memmem(s, p - s, "keyframes", 9)) {
					const char *k = (const char *) memmem(s,
							p - s, "keyframes", 9);
					keyframes[depth + 1] = true;
					if (anim) {
						fputs("\037@keyframes\037", f);
						nsweb_css_put(f, k + 9, p);
						fputs("\037\036", f);
					}
				}
				sel = NULL;
			} else {
				sel = s;
				selend = p;
			}
			depth++;
			s = p + 1;
		} else if (ch == ';' || ch == '}') {
			const char *q = s, *v;
			paren = 0;
			while (q < p && isspace((unsigned char) *q))
				q++;
			if (p - q > 8 && strncasecmp(q, "-webkit-", 8) == 0)
				q += 8;
			if (sel != NULL && depth > 0 && !keyframes[depth] &&
			    p - q > 10 && (anim ?
				strncasecmp(q, "animation", 9) == 0 :
				strncasecmp(q, "transition", 10) == 0) &&
			    (v = memchr(q, ':', p - q)) != NULL &&
			    memmem(q, v - q, "timing", 6) == NULL &&
			    memmem(q, v - q, "behavior", 8) == NULL) {
				for (i = 0; i < depth; i++)
					if (at[i] != NULL) {
						nsweb_css_put(f, at[i], atend[i]);
						fputc('\035', f);
					}
				fputc('\037', f);
				nsweb_css_put(f, sel, selend);
				fputc('\037', f);
				nsweb_css_put(f, q, v);
				fputc('\037', f);
				nsweb_css_put(f, v + 1, p);
				fputc('\036', f);
			}
			if (ch == '}') {
				if (depth > 0)
					depth--;
				sel = NULL;
			}
			s = p + 1;
		}
	}
}

/* __nstransrules(document, sig, animations): the transition (or animation)
 * declarations in the page's
 * sheets, after "sig\n"; undefined when sig says they are the same */
static duk_ret_t nsweb_transrules(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	html_content *c = n != NULL ? nsweb_node_html(n) : NULL;
	char *buf = NULL;
	size_t len = 0;
	uint32_t sig = 1;
	unsigned int i;
	FILE *f;

	if (c == NULL || c->stylesheets == NULL)
		return 0;
	for (i = 0; i < c->stylesheet_count; i++) {
		struct html_stylesheet *h = &c->stylesheets[i];
		if (h->sheet == NULL || h->unused || h->removed ||
		    content_get_status(h->sheet) != CONTENT_STATUS_DONE)
			continue;
		sig = sig * 31 + (uint32_t) (uintptr_t) h->sheet;
	}
	if (duk_is_number(ctx, 1) && (uint32_t) duk_to_number(ctx, 1) == sig)
		return 0;
	f = open_memstream(&buf, &len);
	if (f == NULL)
		return 0;
	fprintf(f, "%u\n", (unsigned) sig);
	for (i = 0; i < c->stylesheet_count; i++) {
		struct html_stylesheet *h = &c->stylesheets[i];
		const uint8_t *d;
		size_t dl = 0;
		if (h->sheet == NULL || h->unused || h->removed ||
		    content_get_status(h->sheet) != CONTENT_STATUS_DONE)
			continue;
		d = content_get_source_data(h->sheet, &dl);
		if (d != NULL && dl > 0)
			nsweb_trans_scan(f, (const char *) d, dl,
					duk_to_boolean(ctx, 2));
	}
	fclose(f);
	duk_push_lstring(ctx, buf, len);
	free(buf);
	return 1;
}

#ifdef __webos__
/* ---- messages between a page and its frames ----
 * Each page has its own script engine, so window.postMessage to another
 * frame and MessagePorts sent to one go through here as JSON text,
 * delivered as a task (in order) to the receiving page's __nsframemsg. */
struct nsweb_fmsg {
	struct nsweb_fmsg *next;
	html_content *to;
	int kind;	/* 0 from a child frame, 1 from the parent, 2 other
			 * window, 3 for a MessagePort, 4 from a window the
			 * page opened, 5 from the one that opened it */
	dom_node *src;	/* kind 0: the sender's iframe element */
	double port;	/* kind 2: the sending window, 3: the receiving port,
			 * 4: the window */
	char *data, *origin, *torigin;
};
static struct nsweb_fmsg *nsweb_fmsgs;
static bool nsweb_fmsg_sched;

struct nsweb_fport {
	struct nsweb_fport *next;
	double id;
	html_content *owner;
};
static struct nsweb_fport *nsweb_fports;

/* messages for a port that is on its way to another page */
struct nsweb_forphan {
	struct nsweb_forphan *next;
	double id;
	char *data;
};
static struct nsweb_forphan *nsweb_forphans;
static unsigned nsweb_forphan_count;

static html_content *nsweb_h_html(struct hlcache_handle *h)
{
	if (h == NULL || content_get_type(h) != CONTENT_HTML)
		return NULL;
	return (html_content *) hlcache_handle_get_content(h);
}

/* the page in a window: the one loading (whose scripts are running) */
static html_content *nsweb_bw_html(struct browser_window *bw)
{
	html_content *c;
	if (bw == NULL)
		return NULL;
	c = nsweb_h_html(bw->loading_content);
	return c ? c : nsweb_h_html(bw->current_content);
}

/* the page holding frame window child */
static html_content *nsweb_parent_html(struct browser_window *child)
{
	if (child == NULL || child->parent == NULL)
		return NULL;
	if (child->webos_node != NULL)
		return nsweb_h_html(child->parent->current_content);
	return nsweb_bw_html(child->parent);
}

/* the window of an iframe element in the page in bw */
static struct browser_window *nsweb_iframe_bw(struct browser_window *bw,
		dom_node *el)
{
	int i;
	for (i = 0; bw != NULL && el != NULL && i < bw->iframe_count; i++)
		if (bw->iframes[i]->webos_node == el)
			return bw->iframes[i];
	return NULL;
}

/* scripts know the windows of other frames by number */
static unsigned int nsweb_bw_id(struct browser_window *bw)
{
	static unsigned int last;
	if (bw->webos_id == 0)
		bw->webos_id = ++last;
	return bw->webos_id;
}

static struct browser_window *nsweb_bw_by_id(struct browser_window *bw,
		unsigned int id)
{
	struct browser_window *r = NULL;
	int i;
	if (bw == NULL || id == 0)
		return NULL;
	if (bw->webos_id == id)
		return bw;
	for (i = 0; i < bw->iframe_count && r == NULL; i++)
		r = nsweb_bw_by_id(bw->iframes[i], id);
	for (i = 0; bw->children != NULL && i < bw->rows * bw->cols &&
	     r == NULL; i++)
		r = nsweb_bw_by_id(&bw->children[i], id);
	return r;
}

/* the window a stand-in for another frame's stands for: 0 the parent, 1
 * the top one, 2 that of the iframe element or 3 the numbered one (at
 * stack index arg) */
static struct browser_window *nsweb_frame_bw(duk_context *ctx,
		struct browser_window *bw, int to, int arg)
{
	struct browser_window *top = bw;
	if (bw == NULL)
		return NULL;
	if (to == 2)
		return nsweb_iframe_bw(bw, nsweb_node_arg(ctx, arg));
	if (to == 0)
		return bw->parent;
	while (top->parent != NULL)
		top = top->parent;
	return to == 1 ? top : nsweb_bw_by_id(top,
			(unsigned int) duk_to_number(ctx, arg));
}

/* this script's window and page */
static struct browser_window *nsweb_ctx_win(duk_context *ctx,
		html_content **hc)
{
	window_private_t *priv;
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, dukky_magic_string_private);
	priv = duk_get_pointer(ctx, -1);
	duk_pop_2(ctx);
	if (hc != NULL)
		*hc = priv ? priv->htmlc : NULL;
	return priv ? priv->win : NULL;
}

/* exported: a page is closed: its scripts have no window any more */
void nsweb_forget_window(duk_context *ctx)
{
	window_private_t *priv;
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, dukky_magic_string_private);
	priv = duk_get_pointer(ctx, -1);
	duk_pop_2(ctx);
	if (priv != NULL)
		priv->win = NULL;
}

static void nsweb_fmsg_free(struct nsweb_fmsg *m)
{
	if (m->src != NULL)
		dom_node_unref(m->src);
	free(m->data);
	free(m->origin);
	free(m->torigin);
	free(m);
}

static void nsweb_fmsg_flush(void *p)
{
	(void) p;
	nsweb_fmsg_sched = false;
	while (nsweb_fmsgs != NULL) {
		struct nsweb_fmsg *m = nsweb_fmsgs;
		html_content *hc = m->to;
		struct jsthread *t;
		duk_context *ctx;
		if (!hc->webos_closed && html_webos_defer_scripts(hc)) {
			nsweb_fmsg_sched = true;
			guit->misc->schedule(hc->webos_paused ?
					HTML_PAUSED_MS : 25,
					nsweb_fmsg_flush, NULL);
			return;
		}
		nsweb_fmsgs = m->next;
		t = hc->jsthread;
		ctx = hc->webos_closed ? NULL : dukky_thread_enter(t);
		if (ctx != NULL) {
			duk_push_global_object(ctx);
			duk_get_prop_string(ctx, -1, "__nsframemsg");
			if (duk_is_function(ctx, -1)) {
				duk_push_int(ctx, m->kind);
				duk_push_string(ctx, m->data);
				duk_push_string(ctx, m->origin ? m->origin : "");
				duk_push_string(ctx, m->torigin ? m->torigin : "*");
				if (m->src == NULL || !dukky_push_node(ctx, m->src)) {
					if (m->src != NULL)
						duk_pop(ctx);
					duk_push_null(ctx);
				}
				duk_push_number(ctx, m->port);
				(void) dukky_pcall(ctx, 6, true);
			}
			duk_pop_2(ctx);
			dukky_thread_leave(t);
		}
		nsweb_fmsg_free(m);
	}
}

static bool nsweb_fmsg_queue(html_content *to, int kind, dom_node *src,
		double port, const char *data, const char *origin,
		const char *torigin)
{
	struct nsweb_fmsg *m, **pp;
	if (to == NULL || to->webos_closed || to->jsthread == NULL)
		return false;
	m = calloc(1, sizeof *m);
	if (m == NULL)
		return false;
	m->to = to;
	m->kind = kind;
	m->port = port;
	m->data = strdup(data ? data : "");
	m->origin = origin ? strdup(origin) : NULL;
	m->torigin = torigin ? strdup(torigin) : NULL;
	if (m->data == NULL) {
		nsweb_fmsg_free(m);
		return false;
	}
	if (src != NULL)
		m->src = dom_node_ref(src);
	for (pp = &nsweb_fmsgs; *pp != NULL; pp = &(*pp)->next)
		;
	*pp = m;
	if (!nsweb_fmsg_sched) {
		nsweb_fmsg_sched = true;
		guit->misc->schedule(0, nsweb_fmsg_flush, NULL);
	}
	return true;
}

static void nsweb_push_bw_url(duk_context *ctx, struct browser_window *bw)
{
	struct nsurl *u = NULL;
	if (bw != NULL && bw->current_content != NULL)
		u = hlcache_handle_get_url(bw->current_content);
	else if (bw != NULL && bw->loading_content != NULL)
		u = hlcache_handle_get_url(bw->loading_content);
	duk_push_string(ctx, u ? nsurl_access(u) : "");
}

/* __nsframeinfo(): [depth, parent URL, top URL, child frame count] */
static duk_ret_t nsweb_frameinfo(duk_context *ctx)
{
	html_content *c = NULL;
	struct browser_window *bw = nsweb_ctx_win(ctx, &c), *top;
	int depth = 0;
	struct content_html_iframe *f;
	int n = 0;
	duk_push_array(ctx);
	for (top = bw; top != NULL && top->parent != NULL; top = top->parent)
		depth++;
	duk_push_int(ctx, depth);
	duk_put_prop_index(ctx, -2, 0);
	nsweb_push_bw_url(ctx, depth ? bw->parent : NULL);
	duk_put_prop_index(ctx, -2, 1);
	nsweb_push_bw_url(ctx, depth ? top : NULL);
	duk_put_prop_index(ctx, -2, 2);
	for (f = c ? c->iframe : NULL; f != NULL; f = f->next)
		n++;
	duk_push_int(ctx, n);
	duk_put_prop_index(ctx, -2, 3);
	return 1;
}

/* origin of a page from the web, else NULL (caller frees) */
static char *nsweb_page_origin(html_content *c)
{
	struct nsurl *u = c != NULL ? content_get_url(&c->base) : NULL;
	char *o = NULL;
	size_t l;

	if (u == NULL || strncmp(nsurl_access(u), "http", 4) != 0 ||
	    nsurl_get(u, NSURL_SCHEME | NSURL_HOST | NSURL_PORT, &o, &l) !=
	    NSERROR_OK)
		return NULL;
	return o;
}

/* ---- windows opened by a page (window.open) ----
 * An opened window is a browser window of its own, in the same card, over
 * the page that opened it (frontends/framebuffer/gui.c); each knows the
 * other by the number kept here.  All that changes windows is done from
 * the scheduler, never while a script runs. */
#define NSWEB_POPUP_MAX 3
#define NSWEB_POPUP_RSS_MAX (230 * 1024)	/* KiB: else no second page */
/* (browsers have 5 s: here a page may need that long to get from the tap to
 * its window.open) */
#define NSWEB_ACTIVATION_MS 20000
struct nsweb_popup {
	struct nsweb_popup *next;
	int id;
	struct browser_window *bw;	/* NULL until it is made */
	struct browser_window *opener;	/* NULL when gone */
	struct nsurl *url, *ref;	/* where it is to go */
	struct nsurl *opener_url;	/* where the opener is to go */
	bool closing;
};
static struct nsweb_popup *nsweb_popups;

static void nsweb_popup_free(struct nsweb_popup *p)
{
	struct nsweb_popup **pp;
	for (pp = &nsweb_popups; *pp != NULL; pp = &(*pp)->next) {
		if (*pp == p) {
			*pp = p->next;
			break;
		}
	}
	if (p->url != NULL)
		nsurl_unref(p->url);
	if (p->ref != NULL)
		nsurl_unref(p->ref);
	if (p->opener_url != NULL)
		nsurl_unref(p->opener_url);
	free(p);
}

static void nsweb_popup_work(void *arg)
{
	extern int dukky_running_threads;
	struct nsweb_popup *p, *next;
	(void) arg;

	if (dukky_running_threads > 0) {
		guit->misc->schedule(20, nsweb_popup_work, NULL);
		return;
	}
	for (p = nsweb_popups; p != NULL; p = next) {
		next = p->next;
		if (p->opener_url != NULL) {
			struct nsurl *u = p->opener_url;
			p->opener_url = NULL;
			if (p->opener != NULL)
				browser_window_navigate(p->opener, u, NULL,
						BW_NAVIGATE_HISTORY,
						NULL, NULL, NULL);
			nsurl_unref(u);
		}
		if (p->closing) {
			struct browser_window *bw = p->bw;
			p->bw = NULL;
			nsweb_popup_free(p);
			if (bw != NULL) {
				browser_window_destroy(bw);
				/* (that may have changed the list) */
				guit->misc->schedule(0, nsweb_popup_work, NULL);
				return;
			}
			continue;
		}
		if (p->url != NULL) {
			struct nsurl *u = p->url;
			nserror err;
			p->url = NULL;
			if (p->bw != NULL)
				err = browser_window_navigate(p->bw, u, p->ref,
						BW_NAVIGATE_HISTORY,
						NULL, NULL, NULL);
			else
				err = browser_window_create(BW_CREATE_HISTORY |
						BW_CREATE_FOREGROUND, u,
						p->ref, NULL, &p->bw);
			nsurl_unref(u);
			if (err != NSERROR_OK && p->bw == NULL)
				nsweb_popup_free(p);
		}
	}
}

static void nsweb_popup_soon(void)
{
	guit->misc->schedule(0, nsweb_popup_work, NULL);
}

/* exported: close a window a page opened, if it is one */
bool nsweb_popup_close(struct browser_window *bw)
{
	struct nsweb_popup *p;
	for (p = nsweb_popups; p != NULL; p = p->next) {
		if (p->bw == bw && bw != NULL) {
			p->closing = true;
			nsweb_popup_soon();
			return true;
		}
	}
	return false;
}

/* exported: a browser window is being destroyed */
void nsweb_formnav_cancel(struct browser_window *bw, html_content *c);
void nsweb_window_gone(struct browser_window *bw)
{
	struct nsweb_popup *p, *next;
	nsweb_formnav_cancel(bw, NULL);
	for (p = nsweb_popups; p != NULL; p = next) {
		next = p->next;
		if (p->opener == bw)
			p->opener = NULL;
		if (p->bw == bw)
			nsweb_popup_free(p);
	}
}

static long nsweb_rss_kib(void)
{
	long size = 0, rss = 0;
	FILE *f = fopen("/proc/self/statm", "r");
	if (f != NULL) {
		if (fscanf(f, "%ld %ld", &size, &rss) != 2)
			rss = 0;
		fclose(f);
	}
	return rss * 4;
}

/* a window's url for the script of page c: undefined without a window or
 * page yet, false for another origin's */
static void nsweb_push_url_for(duk_context *ctx, html_content *c,
		struct browser_window *bw)
{
	html_content *t = nsweb_bw_html(bw);
	bool same = false;
	if (t == NULL) {
		duk_push_undefined(ctx);
		return;
	}
	if (c != NULL)
		same = nsurl_compare(content_get_url(&c->base),
				content_get_url(&t->base),
				NSURL_SCHEME | NSURL_HOST | NSURL_PORT);
	if (same)
		duk_push_string(ctx, nsurl_access(content_get_url(&t->base)));
	else
		duk_push_false(ctx);
}

/* __nspopup(op, id, ...): id is of a window this page's opened, or 0 for
 * the window this page is in and its opener.
 *  0: may a window be opened now?  (0 no, 1 yes, 2: use this one)
 *  1, 0, url: open; its id, or 0
 *  2, id: null if closed, else its url (see nsweb_push_url_for)
 *  3, id, url: navigate it (0: the opener)
 *  4, id: close it (0: this one)
 *  5, id, data, targetOrigin: send a message (0: to the opener) */
static duk_ret_t nsweb_popup(duk_context *ctx)
{
	static html_content *granted;
	static uint64_t granted_ms;
	static int last_id;
	int op = duk_get_int(ctx, 0), id = duk_get_int(ctx, 1), n = 0;
	html_content *c = NULL;
	struct browser_window *bw = nsweb_ctx_win(ctx, &c);
	struct nsweb_popup *p;
	struct nsurl *u = NULL;
	uint64_t now;

	if (bw == NULL || c == NULL || c->webos_closed)
		return 0;
	nsu_getmonotonic_ms(&now);

	if (op == 0) {
		if (!((c->webos_tap_ms != 0 &&
		       now - c->webos_tap_ms < NSWEB_ACTIVATION_MS) ||
		      (c->webos_key_ms != 0 &&
		       now - c->webos_key_ms < NSWEB_ACTIVATION_MS))) {
			fprintf(stderr, "window refused: %d ms since the last tap\n",
				c->webos_tap_ms != 0 ?
				(int) (now - c->webos_tap_ms) : -1);
			duk_push_int(ctx, 0);
			return 1;
		}
		/* opening one uses the tap up */
		if (c->webos_popup_ms != 0 &&
		    c->webos_tap_ms <= c->webos_popup_ms &&
		    c->webos_key_ms <= c->webos_popup_ms) {
			fprintf(stderr, "window refused: one per tap\n");
			duk_push_int(ctx, 0);
			return 1;
		}
		c->webos_popup_ms = now;
		for (p = nsweb_popups; p != NULL; p = p->next)
			n++;
		if (n >= NSWEB_POPUP_MAX ||
		    nsweb_rss_kib() > NSWEB_POPUP_RSS_MAX) {
			duk_push_int(ctx, 2);
			return 1;
		}
		granted = c;
		granted_ms = now;
		duk_push_int(ctx, 1);
		return 1;
	}

	if (op == 1 || op == 3) {
		if (nsurl_create(duk_safe_to_string(ctx, 2), &u) != NSERROR_OK)
			return 0;
		if (strncmp(nsurl_access(u), "http", 4) != 0 &&
		    nsurl_compare(u, content_get_url(&c->base),
				  NSURL_SCHEME) == false) {
			nsurl_unref(u);
			return 0;
		}
	}
	if (op == 1) {
		/* (a page may fill in the address a while after the tap) */
		if (granted != c || now - granted_ms > 60000 ||
		    (p = calloc(1, sizeof *p)) == NULL) {
			nsurl_unref(u);
			return 0;
		}
		granted = NULL;
		p->id = ++last_id;
		p->opener = bw;
		p->url = u;
		p->ref = nsurl_ref(content_get_url(&c->base));
		p->next = nsweb_popups;
		nsweb_popups = p;
		nsweb_popup_soon();
		duk_push_int(ctx, p->id);
		return 1;
	}

	for (p = nsweb_popups; p != NULL; p = p->next)
		if (id != 0 ? (p->id == id && p->opener == bw) : p->bw == bw)
			break;
	if (p == NULL || (op == 2 && (id != 0 ? p->closing :
				p->opener == NULL))) {
		if (u != NULL)
			nsurl_unref(u);
		duk_push_null(ctx);
		return 1;
	}
	switch (op) {
	case 2:
		nsweb_push_url_for(ctx, c, id != 0 ? p->bw : p->opener);
		return 1;
	case 3: {
		struct nsurl **to = id != 0 ? &p->url : &p->opener_url;
		if (*to != NULL)
			nsurl_unref(*to);
		*to = u;
		nsweb_popup_soon();
		break;
	}
	case 4:
		p->closing = true;
		nsweb_popup_soon();
		break;
	case 5: {
		char *o = nsweb_page_origin(c);
		duk_push_boolean(ctx, nsweb_fmsg_queue(
				nsweb_bw_html(id != 0 ? p->bw : p->opener),
				id != 0 ? 5 : 4, NULL, p->id,
				duk_safe_to_string(ctx, 2),
				o != NULL ? o : "null",
				duk_safe_to_string(ctx, 3)));
		free(o);
		return 1;
	}
	}
	duk_push_true(ctx);
	return 1;
}

/* __nsframefind(of, arg, key): the frame named key, or number key, in the
 * window that of and arg say (see nsweb_frame_bw): [number, URL, number of
 * the window it is in], or undefined.  Without a key: how many it has. */
static duk_ret_t nsweb_framefind(duk_context *ctx)
{
	struct browser_window *bw = nsweb_ctx_win(ctx, NULL), *hit = NULL;
	const char *key;
	int i, n;

	bw = nsweb_frame_bw(ctx, bw, duk_get_int(ctx, 0), 1);
	if (bw == NULL)
		return 0;
	if (duk_is_undefined(ctx, 2)) {
		duk_push_int(ctx, bw->iframe_count);
		return 1;
	}
	key = duk_safe_to_string(ctx, 2);
	if (key[0] >= '0' && key[0] <= '9' && strspn(key, "0123456789") ==
	    strlen(key)) {
		/* (a page's list of iframes has the last one first) */
		html_content *c = nsweb_h_html(bw->current_content);
		struct content_html_iframe *f;
		n = 0;
		for (f = c ? c->iframe : NULL; f != NULL; f = f->next)
			n++;
		n -= atoi(key) + 1;
		for (f = c ? c->iframe : NULL; f != NULL && n > 0; f = f->next)
			n--;
		if (f != NULL && n == 0 && f->box != NULL)
			hit = f->box->iframe;
	} else if (key[0] != '\0') {
		for (i = 0; i < bw->iframe_count && hit == NULL; i++)
			if (bw->iframes[i]->name != NULL &&
			    strcmp(bw->iframes[i]->name, key) == 0)
				hit = bw->iframes[i];
	}
	if (hit == NULL)
		return 0;
	duk_push_array(ctx);
	duk_push_number(ctx, nsweb_bw_id(hit));
	duk_put_prop_index(ctx, -2, 0);
	nsweb_push_bw_url(ctx, hit);
	duk_put_prop_index(ctx, -2, 1);
	duk_push_number(ctx, nsweb_bw_id(bw));
	duk_put_prop_index(ctx, -2, 2);
	return 1;
}

/* __nsframepost(to, element, data, origin, targetOrigin): to is 0 for
 * the parent, 1 for the top window, 2 for the frame of an iframe
 * element in this page, 3 for the window whose number comes instead of the
 * element.  False when there is no such window. */
static duk_ret_t nsweb_framepost(duk_context *ctx)
{
	int to = duk_get_int(ctx, 0);
	html_content *c = NULL, *target = NULL;
	struct browser_window *bw = nsweb_ctx_win(ctx, &c), *twin;
	const char *data = duk_safe_to_string(ctx, 2);
	char *real = nsweb_page_origin(c);	/* (not the script's word) */
	const char *origin = real != NULL ? real : duk_safe_to_string(ctx, 3);
	const char *torigin = duk_safe_to_string(ctx, 4);
	dom_node *src = NULL;
	int kind = 2;
	bool ok = false;

	if (bw == NULL || c == NULL)
		goto done;
	twin = nsweb_frame_bw(ctx, bw, to, 1);
	if (twin == NULL || twin == bw)
		goto done;
	if (twin == bw->parent) {
		target = nsweb_parent_html(bw);
		src = bw->webos_node;
		if (src == NULL && bw->box != NULL)
			src = bw->box->node;
		if (src != NULL)
			kind = 0;
	} else {
		target = nsweb_bw_html(twin);
		if (twin->parent == bw)
			kind = 1;
	}
	ok = nsweb_fmsg_queue(target, kind, src, kind == 2 ?
			nsweb_bw_id(bw) : 0, data, origin, torigin);
done:
	free(real);
	duk_push_boolean(ctx, ok);
	return 1;
}

/* __nsportown(id, own): this page now holds MessagePort id (or no more) */
static duk_ret_t nsweb_portown(duk_context *ctx)
{
	double id = duk_to_number(ctx, 0);
	bool own = duk_to_boolean(ctx, 1);
	html_content *c = NULL;
	struct nsweb_fport **pp, *p;
	for (pp = &nsweb_fports; *pp != NULL; pp = &(*pp)->next) {
		if ((*pp)->id == id) {
			p = *pp;
			*pp = p->next;
			free(p);
			break;
		}
	}
	(void) nsweb_ctx_win(ctx, &c);
	if (own && c != NULL) {
		struct nsweb_forphan **op = &nsweb_forphans;
		p = malloc(sizeof *p);
		if (p != NULL) {
			p->id = id;
			p->owner = c;
			p->next = nsweb_fports;
			nsweb_fports = p;
		}
		/* messages sent while it was in transit, in order */
		while (*op != NULL) {
			struct nsweb_forphan *o = *op;
			if (o->id == id) {
				*op = o->next;
				nsweb_forphan_count--;
				(void) nsweb_fmsg_queue(c, 3, NULL, id, o->data,
						NULL, NULL);
				free(o->data);
				free(o);
			} else {
				op = &o->next;
			}
		}
	}
	return 0;
}

/* __nsportpost(id, data): a message for MessagePort id, wherever it is */
static duk_ret_t nsweb_portpost(duk_context *ctx)
{
	double id = duk_to_number(ctx, 0);
	const char *data = duk_safe_to_string(ctx, 1);
	struct nsweb_fport *p;
	bool ok = false;
	for (p = nsweb_fports; p != NULL; p = p->next) {
		if (p->id == id) {
			ok = nsweb_fmsg_queue(p->owner, 3, NULL, id, data,
					NULL, NULL);
			break;
		}
	}
	if (p == NULL && nsweb_forphan_count < 256) {
		/* the port is in transit: keep it for its next page */
		struct nsweb_forphan *o = malloc(sizeof *o), **op;
		if (o != NULL && (o->data = strdup(data)) != NULL) {
			o->id = id;
			o->next = NULL;
			for (op = &nsweb_forphans; *op != NULL; op = &(*op)->next)
				;
			*op = o;
			nsweb_forphan_count++;
			ok = true;
		} else {
			free(o);
		}
	}
	duk_push_boolean(ctx, ok);
	return 1;
}

static void nsweb_frames_gone(html_content *c)
{
	struct nsweb_fmsg **mp = &nsweb_fmsgs;
	struct nsweb_fport **pp = &nsweb_fports;
	while (*mp != NULL) {
		struct nsweb_fmsg *m = *mp;
		if (m->to == c) {
			*mp = m->next;
			nsweb_fmsg_free(m);
		} else {
			mp = &m->next;
		}
	}
	while (*pp != NULL) {
		struct nsweb_fport *p = *pp;
		if (p->owner == c) {
			*pp = p->next;
			free(p);
		} else {
			pp = &p->next;
		}
	}
}
#endif

#ifdef __webos__
/* ---- web fonts: the page's script fetches @font-face files ---- */
bool fb_webfont_use(const char *family, int weight, bool italic,
		const char *url);
bool fb_webfont_add(const char *family, int weight, bool italic,
		const char *url, const unsigned char *data, size_t len);

/* __nsfont_use(family, weight, italic, url): true when that file is
 * already loaded (now also used for family) */
static duk_ret_t nsweb_font_use(duk_context *ctx)
{
	char *fam = strdup(duk_safe_to_string(ctx, 0));
	char *url = strdup(duk_safe_to_string(ctx, 3));
	bool ok = false;
	html_content *c = NULL;
	if (fam != NULL && url != NULL)
		ok = fb_webfont_use(fam, duk_to_int(ctx, 1),
				duk_to_boolean(ctx, 2), url);
	free(fam);
	free(url);
	(void) nsweb_ctx_win(ctx, &c);
	if (ok && c != NULL)
		html_object_schedule_reformat(c);
	duk_push_boolean(ctx, ok);
	return 1;
}

/* __nsfont_add(family, weight, italic, url, bytes): register a font
 * file and lay the page out again */
static duk_ret_t nsweb_font_add(duk_context *ctx)
{
	size_t len = 0;
	const uint8_t *p = duk_qjs_get_bytes(ctx, 4, &len);
	char *fam = strdup(duk_safe_to_string(ctx, 0));
	char *url = strdup(duk_safe_to_string(ctx, 3));
	bool ok = false;
	html_content *c = NULL;
	if (fam != NULL && url != NULL && p != NULL)
		ok = fb_webfont_add(fam, duk_to_int(ctx, 1),
				duk_to_boolean(ctx, 2), url, p, len);
	free(fam);
	free(url);
	(void) nsweb_ctx_win(ctx, &c);
	if (ok && c != NULL)
		html_object_schedule_reformat(c);
	duk_push_boolean(ctx, ok);
	return 1;
}
#endif

#ifdef __webos__
/* a private-use character (U+E000-U+F8FF) at d[i]: UTF-8 EE 80 80 -
 * EF A3 BF, or a CSS escape \e000-\f8ff */
static bool nsweb_pua_at(const uint8_t *d, size_t len, size_t i)
{
	if (d[i] == 0xEE && i + 2 < len)
		return true;
	if (d[i] == 0xEF && i + 2 < len && d[i + 1] < 0xA4)
		return true;
	if (d[i] == '\\' && i + 4 < len &&
	    (d[i + 1] == 'e' || d[i + 1] == 'E' ||
	     ((d[i + 1] == 'f' || d[i + 1] == 'F') &&
	      strchr("012345678", d[i + 2]) != NULL)) &&
	    isxdigit(d[i + 2]) && isxdigit(d[i + 3]) && isxdigit(d[i + 4]) &&
	    (i + 5 >= len || !isxdigit(d[i + 5])))
		return true;
	return false;
}

/* "content" at d[i] is one letter or digit, content: "k" */
static bool nsweb_one_letter_at(const uint8_t *d, size_t len, size_t i)
{
	uint8_t q;
	if (i + 11 > len || strncasecmp((const char *)d + i, "content", 7) != 0)
		return false;
	for (i += 7; i < len && (d[i] == ' ' || d[i] == ':'); i++)
		;
	if (i + 2 >= len || (d[i] != '"' && d[i] != '\''))
		return false;
	q = d[i];
	return isalnum(d[i + 1]) && d[i + 2] == q;
}

/* is family fam (len fl) an icon font in this sheet: named in a rule that
 * shows private-use characters, or in a ::before / ::after rule of a
 * sheet that has them (icon kits split the two), sheet_pua, or in one that
 * shows a single letter (older icon fonts draw their pictures on those) */
static bool nsweb_family_is_icon(const uint8_t *d, size_t len,
		const char *fam, size_t fl, bool sheet_pua)
{
	size_t i = 0, sel = 0;
	bool in_pseudo = false;
	if (fl == 0)
		return false;
	for (i = 0; i < len; i++) {
		size_t e, k;
		bool pua = false, named = false, letter = false;
		if (d[i] == '}') {
			sel = i + 1;
			continue;
		}
		if (d[i] != '{')
			continue;
		in_pseudo = false;
		for (k = sel; k + 6 < i; k++)
			if (d[k] == ':' && (strncasecmp((const char *)d + k,
					":before", 7) == 0 ||
					strncasecmp((const char *)d + k,
					":after", 6) == 0)) {
				in_pseudo = true;
				break;
			}
		for (e = i + 1; e < len && d[e] != '}' && d[e] != '{'; e++) {
			if (!pua && nsweb_pua_at(d, len, e))
				pua = true;
			if (in_pseudo && !letter && (d[e] | 32) == 'c')
				letter = nsweb_one_letter_at(d, len, e);
			if (!named && e + fl <= len &&
			    strncasecmp((const char *)d + e, fam, fl) == 0)
				named = true;
		}
		if (named && (pua || letter || (in_pseudo && sheet_pua)))
			return true;
		sel = e < len && d[e] == '}' ? e + 1 : e;
		i = e < len && d[e] == '{' ? e - 1 : e;
	}
	return false;
}

/* the @font-face blocks of one sheet (and its imports) */
static void nsweb_fontfaces_sheet(duk_context *ctx, struct hlcache_handle *h,
		duk_uarridx_t *n, int depth)
{
	size_t len = 0, i;
	const uint8_t *d;
	struct nscss_import *imp;
	uint32_t ni = 0, k;
	struct nsurl *u;
	if (h == NULL || depth > 3)
		return;
	d = content_get_source_data(h, &len);
	u = hlcache_handle_get_url(h);
	int sheet_pua = -1;	/* has private-use characters (lazy) */
	for (i = 0; d != NULL && i + 10 < len && *n < 200; i++) {
		size_t j, e;
		if (d[i] != '@' || strncasecmp((const char *)d + i, "@font-face", 10) != 0)
			continue;
		for (j = i + 10; j < len && d[j] != '{'; j++)
			;
		for (e = j; e < len && d[e] != '}'; e++)
			;
		if (e >= len)
			break;
		duk_push_array(ctx);
		duk_push_string(ctx, u ? nsurl_access(u) : "");
		duk_put_prop_index(ctx, -2, 0);
		duk_push_lstring(ctx, (const char *)d + j + 1, e - j - 1);
		duk_put_prop_index(ctx, -2, 1);
		{
			/* [2]: used as an icon font in this sheet */
			size_t f, fs, fe;
			bool icon = false;
			for (f = j; f + 11 < e; f++)
				if (strncasecmp((const char *)d + f,
						"font-family", 11) == 0)
					break;
			if (f + 11 < e) {
				for (fs = f + 11; fs < e && (d[fs] == ':' ||
						d[fs] == ' ' || d[fs] == '\t' ||
						d[fs] == '\'' || d[fs] == '"');
						fs++)
					;
				for (fe = fs; fe < e && d[fe] != ';' &&
						d[fe] != '\'' && d[fe] != '"' &&
						d[fe] != '}'; fe++)
					;
				while (fe > fs && (d[fe - 1] == ' ' ||
						d[fe - 1] == '\t'))
					fe--;
				if (sheet_pua < 0) {
					size_t q;
					sheet_pua = 0;
					for (q = 0; q < len; q++)
						if (nsweb_pua_at(d, len, q)) {
							sheet_pua = 1;
							break;
						}
				}
				if (fe - fs >= 2 && fe - fs < 80) {
					char fam[80];
					memcpy(fam, d + fs, fe - fs);
					fam[fe - fs] = '\0';
					/* names after the face itself */
					icon = nsweb_family_is_icon(d + e,
							len - e, fam, fe - fs,
							sheet_pua == 1);
				}
			}
			duk_push_boolean(ctx, icon);
			duk_put_prop_index(ctx, -2, 2);
		}
		duk_put_prop_index(ctx, -2, (*n)++);
		i = e;
	}
	if (content_get_type(h) == CONTENT_CSS) {
		imp = nscss_get_imports(h, &ni);
		for (k = 0; imp != NULL && k < ni; k++)
			nsweb_fontfaces_sheet(ctx, imp[k].c, n, depth + 1);
	}
}

/* __nsfontfaces(seen): [[sheet URL, @font-face body]...] from the page's
 * style sheets, linked ones included, with how many sheets have come as
 * .ready; undefined when that is what the caller has seen already */
static duk_ret_t nsweb_fontfaces(duk_context *ctx)
{
	html_content *c = NULL;
	duk_uarridx_t n = 0;
	unsigned int i;
	unsigned int ready = 0;
	size_t len;
	(void) nsweb_ctx_win(ctx, &c);
	for (i = 0; c != NULL && i < c->stylesheet_count; i++)
		if (c->stylesheets[i].sheet != NULL &&
		    content_get_source_data(c->stylesheets[i].sheet,
				&len) != NULL)
			ready++;
	if (duk_is_number(ctx, 0) && duk_to_int(ctx, 0) == (int) ready)
		return 0;
	duk_push_array(ctx);
	for (i = 0; c != NULL && i < c->stylesheet_count; i++)
		nsweb_fontfaces_sheet(ctx, c->stylesheets[i].sheet, &n, 0);
	duk_push_number(ctx, ready);
	duk_put_prop_string(ctx, -2, "ready");
	return 1;
}
#endif

#ifdef __webos__
/* __nsdecode_enc(bytes, iconv name): text in another encoding to a
 * string, or null when it cannot be converted */
static duk_ret_t nsweb_decode_enc(duk_context *ctx)
{
	size_t len = 0, olen = 0;
	const uint8_t *p = duk_qjs_get_bytes(ctx, 0, &len);
	char *enc = strdup(duk_safe_to_string(ctx, 1));
	char *out = NULL;
	if (enc == NULL) {
		duk_push_null(ctx);
		return 1;
	}
	if (len == 0) {
		free(enc);
		duk_push_string(ctx, "");
		return 1;
	}
	if (p == NULL || utf8_from_enc((const char *)p, enc, len, &out,
			&olen) != NSERROR_OK || out == NULL) {
		free(enc);
		duk_push_null(ctx);
		return 1;
	}
	free(enc);
	duk_push_lstring(ctx, out, olen);
	free(out);
	return 1;
}
#endif

/** a form submission by script on its way: only the last one goes (HTML,
 * "plan to navigate"), and any other navigation of the window goes instead */
static struct nsweb_fnav {
	struct nsweb_fnav *next;
	struct browser_window *bw;	/**< the window to navigate */
	html_content *c;		/**< the page with the form */
	nsurl *url, *ref;
	char *body;
	struct fetch_multipart_data *mp;
} *nsweb_fnavs;

static void nsweb_fnav_go(void *p);

static void nsweb_fnav_free(struct nsweb_fnav *f)
{
	guit->misc->schedule(-1, nsweb_fnav_go, f);
	nsurl_unref(f->url);
	if (f->ref != NULL)
		nsurl_unref(f->ref);
	free(f->body);
	fetch_multipart_data_destroy(f->mp);
	free(f);
}

/** forget those for a window (gone or navigated) or of a page */
void nsweb_formnav_cancel(struct browser_window *bw, html_content *c)
{
	struct nsweb_fnav **p = &nsweb_fnavs, *f;

	while ((f = *p) != NULL) {
		if ((bw != NULL && f->bw == bw) || (c != NULL && f->c == c)) {
			*p = f->next;
			nsweb_fnav_free(f);
		} else {
			p = &f->next;
		}
	}
}

static void nsweb_fnav_go(void *p)
{
	struct nsweb_fnav **q = &nsweb_fnavs, *f = p;

	while (*q != NULL && *q != f)
		q = &(*q)->next;
	if (*q == NULL)
		return;
	*q = f->next;
	browser_window_navigate(f->bw, f->url, f->ref, BW_NAVIGATE_HISTORY,
			f->body, f->mp, NULL);
	nsweb_fnav_free(f);
}

/* __nsframeurl(iframe): the address of the page in it; undefined without a
 * window or page yet, false if it is another origin's */
static duk_ret_t nsweb_frameurl(duk_context *ctx)
{
	html_content *c = NULL;
	struct browser_window *bw = nsweb_ctx_win(ctx, &c);
	struct nsurl *u, *mine;
	const char *s;

	bw = nsweb_iframe_bw(bw, nsweb_node_arg(ctx, 0));
	if (bw == NULL || c == NULL || bw->current_content == NULL)
		return 0;
	u = hlcache_handle_get_url(bw->current_content);
	mine = content_get_url(&c->base);
	s = nsurl_access(u);
	/* (blob: ones are of this page's making) */
	if (strncmp(s, "about:", 6) == 0 || strncmp(s, "blob:", 5) == 0 ||
	    nsurl_compare(mine, u, NSURL_SCHEME | NSURL_HOST | NSURL_PORT))
		duk_push_string(ctx, s);
	else
		duk_push_false(ctx);
	return 1;
}

/* __nsformnav(url, post, body[, target[, iframe, own]]): navigate for a form
 * submission made by script (form.submit(), requestSubmit()).  With iframe,
 * that frame of this page is navigated; own: by a form in it.  url is absolute (for GET
 * it already carries the query); post false = GET, true with a string body =
 * application/x-www-form-urlencoded (or text/plain), true with an array of
 * [name, value] = multipart. */
static duk_ret_t nsweb_formnav(duk_context *ctx)
{
	html_content *c = NULL;
	struct browser_window *bw = nsweb_ctx_win(ctx, &c);
	struct nsweb_fnav *f;
	bool post = duk_to_boolean(ctx, 1);

	duk_push_false(ctx);
	if (bw == NULL || (f = calloc(1, sizeof *f)) == NULL)
		return 1;
	if (nsurl_create(duk_safe_to_string(ctx, 0), &f->url) != NSERROR_OK) {
		free(f);
		return 1;
	}
	if (post && duk_is_object(ctx, 2))
		f->mp = nsweb_items(ctx, 2);
	else if (post)
		f->body = strdup(duk_safe_to_string(ctx, 2));
	if (post && f->mp == NULL && f->body == NULL)
		f->body = strdup("");
	if (c != NULL)
		f->ref = nsurl_ref(content_get_url((struct content *)c));
	if (duk_is_object(ctx, 4)) {
		struct browser_window *t = nsweb_iframe_bw(bw,
				nsweb_node_arg(ctx, 4));
		if (t == NULL) {
			nsweb_fnav_free(f);
			return 1;
		}
		bw = t;
		/* (this page may send several of its frames somewhere) */
		c = nsweb_h_html(t->current_content);
		if (c != NULL && duk_to_boolean(ctx, 5)) {
			if (f->ref != NULL)
				nsurl_unref(f->ref);
			f->ref = nsurl_ref(content_get_url(&c->base));
		}
	}
	if (duk_is_string(ctx, 3) && duk_get_string(ctx, 3)[0] != '\0') {
		struct browser_window *t = browser_window_find_target(bw,
				duk_get_string(ctx, 3), BROWSER_MOUSE_CLICK_1);
		if (t != NULL)
			bw = t;
	}
	f->bw = bw;
	f->c = c;
	nsweb_formnav_cancel(bw, c);
	f->next = nsweb_fnavs;
	nsweb_fnavs = f;
	guit->misc->schedule(0, nsweb_fnav_go, f);
	duk_push_true(ctx);
	return 1;
}

/** the button of the submit event being dispatched */
struct dom_node *html_form_submitter;

/* __nssubmitter(): that button, or null */
static duk_ret_t nsweb_submitter(duk_context *ctx)
{
	if (html_form_submitter == NULL ||
	    !dukky_push_node(ctx, html_form_submitter))
		duk_push_null(ctx);
	return 1;
}

/** whether custom elements may be in or below a node */
static bool nsweb_custom_in(dom_node *root)
{
	dom_node *n = dom_node_ref(root);

	while (n != NULL) {
		dom_node_type t = DOM_TEXT_NODE;
		dom_string *s = NULL;
		dom_node *sr;

		dom_node_get_node_type(n, &t);
		if (t == DOM_ELEMENT_NODE &&
		    dom_node_get_node_name(n, &s) == DOM_NO_ERR && s != NULL) {
			bool ok = memchr(dom_string_data(s), '-',
					dom_string_byte_length(s)) != NULL;
			dom_string_unref(s);
			if (!ok)
				dom_element_has_attribute((dom_element *) n,
						corestring_dom_is, &ok);
			if (ok) {
				dom_node_unref(n);
				return true;
			}
		}
		sr = (dom_node *) dom_node_shadow_root(n);
		if (sr != NULL && nsweb_custom_in(sr)) {
			dom_node_unref(n);
			return true;
		}
		n = nsweb_next(root, n, true);
	}
	return false;
}

/* __nswatchcustom(): the page has custom elements: __nsCustomIn(node) is
 * called when one may have been inserted (asking script about every node a
 * page is made of cost ten seconds on a long one) */
static duk_ret_t nsweb_watch_custom(duk_context *ctx)
{
	html_content *c = NULL;

	(void) nsweb_ctx_win(ctx, &c);
	if (c != NULL)
		c->webos_custom = true;
	duk_push_boolean(ctx, c != NULL);
	return 1;
}

/** a node was inserted in a page with custom elements */
void nsweb_custom_inserted(html_content *c, struct dom_node *node);
void nsweb_custom_inserted(html_content *c, struct dom_node *node)
{
	if (c->jsthread != NULL && nsweb_custom_in(node))
		js_call_with_node(c->jsthread, "__nsCustomIn", node);
}

#ifdef __webos__
void html_login_submit(struct html_content *html, struct dom_node *form);

/* __nsloginsubmit(form): a form is submitted by script or through one
 * (requestSubmit()): its password may be one to save */
static duk_ret_t nsweb_login_submit(duk_context *ctx)
{
	node_private_t *priv;
	html_content *c;

	if (!duk_is_object(ctx, 0))
		return 0;
	duk_get_prop_string(ctx, 0, dukky_magic_string_private);
	priv = duk_get_pointer(ctx, -1);
	duk_pop(ctx);
	if (priv == NULL || priv->node == NULL)
		return 0;
	c = nsweb_node_html(priv->node);
	/* only for the user's own doing, not for whatever a page tries */
	if (c != NULL && !c->webos_closed && html_webos_user_active(c))
		html_login_submit(c, priv->node);
	return 0;
}

/* __nscaret(element[, start, end]): the selection of a text control that is
 * laid out, in characters, as [start, end]; or select those; null when it
 * is not */
static duk_ret_t nsweb_caret(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	html_content *c = nsweb_node_html(n);
	struct box *b = NULL;
	struct form_control *g;
	int s = 0, e = 0;
	duk_idx_t a;

	if (c == NULL || c->layout == NULL ||
	    dom_node_get_user_data(n, corestring_dom___ns_key_box_node_data,
			(void *) &b) != DOM_NO_ERR || b == NULL ||
	    (g = b->gadget) == NULL ||
	    (g->type != GADGET_TEXTBOX && g->type != GADGET_PASSWORD &&
	     g->type != GADGET_TEXTAREA) || g->data.text.ta == NULL)
		return 0;
	if (duk_is_number(ctx, 1)) {
		/* (the caret of a control without the focus is not shown) */
		if (c->focus_type != HTML_FOCUS_TEXTAREA ||
		    c->focus_owner.textarea != b)
			return 0;
		textarea_set_range(g->data.text.ta, duk_to_int(ctx, 1),
				duk_to_int(ctx, 2));
	}
	textarea_get_range(g->data.text.ta, &s, &e);
	a = duk_push_array(ctx);
	duk_push_int(ctx, s);
	duk_put_prop_index(ctx, a, 0);
	duk_push_int(ctx, e);
	duk_put_prop_index(ctx, a, 1);
	duk_push_boolean(ctx, c->focus_type == HTML_FOCUS_TEXTAREA &&
			c->focus_owner.textarea == b);
	duk_put_prop_index(ctx, a, 2);
	return 1;
}

/* __nsfocus(element, focus): focus (the caller checked it can be) or
 * blur an element; a text control also takes the caret and keys when a
 * user action asked for it (else no keyboard pops up unasked) */
static duk_ret_t nsweb_focus(duk_context *ctx)
{
	node_private_t *priv;
	html_content *c;
	dom_node *n;
	bool on = duk_to_boolean(ctx, 1);

	duk_get_prop_string(ctx, 0, dukky_magic_string_private);
	priv = duk_get_pointer(ctx, -1);
	duk_pop(ctx);
	if (priv == NULL || priv->node == NULL)
		return 0;
	n = priv->node;
	c = nsweb_node_html(n);
	if (c == NULL || c->webos_closed)
		return 0;

	if (!on) {
		if (c->webos_focus_node != n)
			return 0;
		if (c->focus_type == HTML_FOCUS_TEXTAREA) {
			union html_focus_owner fo;
			fo.self = true;
			html_set_focus(c, HTML_FOCUS_SELF, fo, true,
					0, 0, 0, NULL);
		}
		html_webos_set_focus_node(c, NULL, true);
		return 0;
	}

	if (c->webos_focus_node == n)
		return 0;
	if (c->forms != NULL) {
		struct form_control *g =
				html_forms_get_control_for_node(c->forms, n);
		if (g != NULL && (g->type == GADGET_TEXTBOX ||
				  g->type == GADGET_PASSWORD ||
				  g->type == GADGET_TEXTAREA) &&
		    g->box != NULL && g->data.text.ta != NULL &&
		    c->bw != NULL && html_webos_user_active(c)) {
			/* the caret goes to the end: html_set_focus
			 * makes it the focused element */
			textarea_set_caret(g->data.text.ta, 0x7fffffff);
		} else if (c->focus_type == HTML_FOCUS_TEXTAREA) {
			/* keys no longer go to the old text control */
			union html_focus_owner fo;
			fo.self = true;
			html_set_focus(c, HTML_FOCUS_SELF, fo, true,
					0, 0, 0, NULL);
		}
	}
	html_webos_set_focus_node(c, n, true);
	return 0;
}

/* __nsactive(): the focused element, or null for the body */
static duk_ret_t nsweb_active(duk_context *ctx)
{
	html_content *c = NULL;

	(void) nsweb_ctx_win(ctx, &c);
	if (c == NULL || c->webos_focus_node == NULL ||
	    !dukky_push_node(ctx, c->webos_focus_node))
		duk_push_null(ctx);
	return 1;
}
#endif

/* __nsAttrOwner(attr) -> the element an attribute node is on, or null */
static duk_ret_t nsweb_attr_owner(duk_context *ctx)
{
	dom_node *n = nsweb_node_arg(ctx, 0);
	dom_node_type type;
	struct dom_element *owner = NULL;

	if (n == NULL || dom_node_get_node_type(n, &type) != DOM_NO_ERR ||
	    type != DOM_ATTRIBUTE_NODE ||
	    dom_attr_get_owner_element((struct dom_attr *) n, &owner) !=
			DOM_NO_ERR || owner == NULL) {
		duk_push_null(ctx);
		return 1;
	}
	if (!dukky_push_node(ctx, (dom_node *) owner))
		duk_push_null(ctx);
	dom_node_unref(owner);
	return 1;
}

/* __nsAttrRemove(element, attr): take an attribute that has a namespace
 * (SVG's xlink:href) off its element; false for one that has none, which
 * removeAttribute() finds by name */
static duk_ret_t nsweb_attr_remove(duk_context *ctx)
{
	dom_node *el = nsweb_node_arg(ctx, 0), *n = nsweb_node_arg(ctx, 1);
	dom_node_type et, at;
	dom_string *ns = NULL, *local = NULL;
	bool done = false;

	if (el != NULL && n != NULL &&
	    dom_node_get_node_type(el, &et) == DOM_NO_ERR &&
	    et == DOM_ELEMENT_NODE &&
	    dom_node_get_node_type(n, &at) == DOM_NO_ERR &&
	    at == DOM_ATTRIBUTE_NODE &&
	    dom_node_get_namespace(n, &ns) == DOM_NO_ERR && ns != NULL &&
	    dom_node_get_local_name(n, &local) == DOM_NO_ERR && local != NULL)
		done = dom_element_remove_attribute_ns(
				(struct dom_element *) el, ns, local) ==
				DOM_NO_ERR;
	if (ns != NULL)
		dom_string_unref(ns);
	if (local != NULL)
		dom_string_unref(local);
	duk_push_boolean(ctx, done);
	return 1;
}

/* exported interface documented in ns_web.h */
void nsweb_install(duk_context *ctx)
{
	duk_qjs_wasm_install(ctx);
	duk_push_string(ctx, "__nsformnav");
	duk_push_c_function(ctx, nsweb_formnav, 6);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsframeurl");
	duk_push_c_function(ctx, nsweb_frameurl, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nssubmitter");
	duk_push_c_function(ctx, nsweb_submitter, 0);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nswatchcustom");
	duk_push_c_function(ctx, nsweb_watch_custom, 0);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsfiles");
	duk_push_c_function(ctx, nsweb_input_files, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nssetfiles");
	duk_push_c_function(ctx, nsweb_set_files, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsfileread");
	duk_push_c_function(ctx, nsweb_file_read, 3);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsbloburl");
	duk_push_c_function(ctx, nsweb_blob_url, 5);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsdownload");
	duk_push_c_function(ctx, nsweb_download, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nstapped");
	duk_push_c_function(ctx, nsweb_tapped, 0);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nspickfiles");
	duk_push_c_function(ctx, nsweb_pick_files, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
#ifdef __webos__
	duk_push_string(ctx, "__nsaudio");
	duk_push_c_function(ctx, nsweb_audio, 7);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsvideo");
	duk_push_c_function(ctx, nsweb_video, 3);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsloginsubmit");
	duk_push_c_function(ctx, nsweb_login_submit, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_WRITABLE | DUK_DEFPROP_CONFIGURABLE);
	duk_push_string(ctx, "__nscaret");
	duk_push_c_function(ctx, nsweb_caret, 3);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsfocus");
	duk_push_c_function(ctx, nsweb_focus, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsactive");
	duk_push_c_function(ctx, nsweb_active, 0);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
#endif

#ifdef __webos__
	duk_push_string(ctx, "__nsdecode_enc");
	duk_push_c_function(ctx, nsweb_decode_enc, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
#endif
#ifdef __webos__
	duk_push_string(ctx, "__nsfontfaces");
	duk_push_c_function(ctx, nsweb_fontfaces, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
#endif
#ifdef __webos__
	duk_push_string(ctx, "__nsfont_use");
	duk_push_c_function(ctx, nsweb_font_use, 4);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsfont_add");
	duk_push_c_function(ctx, nsweb_font_add, 5);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
#endif
#ifdef __webos__
	duk_push_string(ctx, "__nsframeinfo");
	duk_push_c_function(ctx, nsweb_frameinfo, 0);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nspopup");
	duk_push_c_function(ctx, nsweb_popup, 4);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsframefind");
	duk_push_c_function(ctx, nsweb_framefind, 3);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsframepost");
	duk_push_c_function(ctx, nsweb_framepost, 5);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsportown");
	duk_push_c_function(ctx, nsweb_portown, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsportpost");
	duk_push_c_function(ctx, nsweb_portpost, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
#endif
	/* ... win */
	duk_push_string(ctx, "__nsqsa");
	duk_push_c_function(ctx, nsweb_qsa, 3);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE);
	duk_push_string(ctx, "__nsmatch");
	duk_push_c_function(ctx, nsweb_match, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE);
	duk_push_string(ctx, "__nsclosest");
	duk_push_c_function(ctx, nsweb_closest, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE);
	duk_push_string(ctx, "__nsinnertext");
	duk_push_c_function(ctx, nsweb_inner_text, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE);
	duk_push_string(ctx, "__nsfind");
	duk_push_c_function(ctx, nsweb_find, 6);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE |
		     DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsdecode");
	duk_push_c_function(ctx, nsweb_decode, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsdigest");
	duk_push_c_function(ctx, nsweb_digest, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsaes");
	duk_push_c_function(ctx, nsweb_aes, 7);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nshmac");
	duk_push_c_function(ctx, nsweb_hmac, 3);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nspbkdf2");
	duk_push_c_function(ctx, nsweb_pbkdf2, 5);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsoldcss");
	duk_push_c_function(ctx, nsweb_oldcss, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nstransrules");
	duk_push_c_function(ctx, nsweb_transrules, 3);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsordered");
	duk_push_c_function(ctx, nsweb_ordered, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsads");
	duk_push_c_function(ctx, nsweb_ads, 0);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsencode");
	duk_push_c_function(ctx, nsweb_encode, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nscv_fill");
	duk_push_c_function(ctx, nsweb_cv_fill, 12);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE | DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE);
	duk_push_string(ctx, "__nscv_measure");
	duk_push_c_function(ctx, nsweb_cv_measure, 5);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE | DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE);
	duk_push_string(ctx, "__nscv_text");
	duk_push_c_function(ctx, nsweb_cv_text, 17);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE | DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE);
	duk_push_string(ctx, "__nscv_image");
	duk_push_c_function(ctx, nsweb_cv_image, 16);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE | DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE);
	duk_push_string(ctx, "__nscv_png");
	duk_push_c_function(ctx, nsweb_cv_png, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE | DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE);
	duk_push_string(ctx, "__nsatob");
	duk_push_c_function(ctx, nsweb_atob, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE | DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE);
	duk_push_string(ctx, "__nsbtoa");
	duk_push_c_function(ctx, nsweb_btoa, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE | DUK_DEFPROP_HAVE_CONFIGURABLE | DUK_DEFPROP_CONFIGURABLE);
	duk_push_string(ctx, "__nsrandom");
	duk_push_c_function(ctx, nsweb_random, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsmodule_define");
	duk_push_c_function(ctx, nsweb_module_define, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsmodscan");
	duk_push_c_function(ctx, nsweb_modscan, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsmodule_has");
	duk_push_c_function(ctx, nsweb_module_has, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsdialog");
	duk_push_c_function(ctx, nsweb_dialog, 3);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsdebug_script");
	duk_push_c_function(ctx, nsweb_debug_script, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nslocaltz");
	duk_push_c_function(ctx, nsweb_localtz, 0);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsstore_read");
	duk_push_c_function(ctx, nsweb_store_read, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsstore_write");
	duk_push_c_function(ctx, nsweb_store_write, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsmodule");
	duk_push_c_function(ctx, nsweb_module, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsincl");
	duk_push_c_function(ctx, nsweb_incl, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsparsing");
	duk_push_c_function(ctx, nsweb_parsing, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsshadow");
	duk_push_c_function(ctx, nsweb_shadow, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nssheet");
	duk_push_c_function(ctx, nsweb_sheet, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsadopt");
	duk_push_c_function(ctx, nsweb_adopt, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsflat");
	duk_push_c_function(ctx, nsweb_flat, 3);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsevent");
	duk_push_c_function(ctx, nsweb_event, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nscomposed");
	duk_push_c_function(ctx, nsweb_composed, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsadoptnode");
	duk_push_c_function(ctx, nsweb_adopt_node, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsgen");
	duk_push_c_function(ctx, nsweb_gen, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsclasslive");
	duk_push_c_function(ctx, nsweb_classlive, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsmut");
	duk_push_c_function(ctx, nsweb_mut, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsserialize");
	duk_push_c_function(ctx, nsweb_serialize, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsrect");
	duk_push_c_function(ctx, nsweb_rect, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nselscroll");
	duk_push_c_function(ctx, nsweb_elscroll, 3);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nstouchy");
	duk_push_c_function(ctx, nsweb_touchy, 0);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nselementFromPoint");
	duk_push_c_function(ctx, nsweb_element_from_point, 3);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsoffset");
	duk_push_c_function(ctx, nsweb_offset, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
#ifdef __webos__
	duk_push_string(ctx, "__nscfblocked");
	duk_push_c_function(ctx, nsweb_cfblocked, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
#endif
	duk_push_string(ctx, "__nsws_open");
	duk_push_c_function(ctx, nsweb_ws_open, 3);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsws_send");
	duk_push_c_function(ctx, nsweb_ws_send, 3);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsws_close");
	duk_push_c_function(ctx, nsweb_ws_close, 3);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsws_buffered");
	duk_push_c_function(ctx, nsweb_ws_buffered, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsmedia");
	duk_push_c_function(ctx, nsweb_media, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsused");
	duk_push_c_function(ctx, nsweb_used, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsview");
	duk_push_c_function(ctx, nsweb_view, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsscrollto");
	duk_push_c_function(ctx, nsweb_scrollto, 3);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsframexml");
	duk_push_c_function(ctx, nsweb_framexml, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsdocwrite");
	duk_push_c_function(ctx, nsweb_docwrite, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsquirks");
	duk_push_c_function(ctx, nsweb_quirks, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsAttrOwner");
	duk_push_c_function(ctx, nsweb_attr_owner, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsAttrRemove");
	duk_push_c_function(ctx, nsweb_attr_remove, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsidx");
	duk_push_c_function(ctx, nsweb_idx, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nscomputed");
	duk_push_c_function(ctx, nsweb_computed, 5);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE | DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsimg");
	duk_push_c_function(ctx, nsweb_img, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE |
		     DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsimgstate");
	duk_push_c_function(ctx, nsweb_imgstate, 1);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE |
		     DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nscss_supports");
	duk_push_c_function(ctx, nsweb_css_supports, 2);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE |
		     DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
	duk_push_string(ctx, "__nsfetch");
	duk_push_c_function(ctx, nsweb_fetch, 6);
	duk_def_prop(ctx, -3, DUK_DEFPROP_HAVE_VALUE |
		     DUK_DEFPROP_HAVE_ENUMERABLE |
		     DUK_DEFPROP_HAVE_WRITABLE |
		     DUK_DEFPROP_HAVE_CONFIGURABLE);
}

/* exported interface documented in ns_web.h */
#ifdef __webos__
/* a page is being destroyed: drop the requests it made */
void nsweb_html_gone(html_content *c)
{
	nsweb_early_drop(c);
	nsweb_formnav_cancel(NULL, c);
	nsweb_frames_gone(c);
	nsws_gone(NULL, c);
	struct nsweb_dreq **dp = &nsweb_dreqs;
	while (*dp != NULL) {
		struct nsweb_dreq *r = *dp;
		if (r->hc == c) {
			*dp = r->next;
			r->finished = true;
			if (r->held)
				guit->misc->schedule(-1, nsweb_dreq_retry, r);
			nsweb_dreq_free(r);	/* aborts the fetch */
		} else {
			dp = &r->next;
		}
	}
}
#endif

void nsweb_thread_gone(duk_context *ctx)
{
	nsws_gone(ctx, NULL);
	struct nsweb_img **ip = &nsweb_imgs;
	while (*ip != NULL) {
		struct nsweb_img *r = *ip;
		if (r->ctx == ctx) {
			*ip = r->next;
			r->finished = true;
			if (r->handle != NULL) {
				hlcache_handle_abort(r->handle);
				hlcache_handle_release(r->handle);
			}
			free(r);
		} else {
			ip = &r->next;
		}
	}
	for (ip = &nsweb_kept; *ip != NULL; ) {
		struct nsweb_img *r = *ip;
		if (r->ctx == ctx) {
			*ip = r->next;
			nsweb_img_release(r);
		} else {
			ip = &r->next;
		}
	}
	fetch_blob_remove(ctx, NULL);
	struct nsweb_file **fp = &nsweb_files;
	while (*fp != NULL) {
		struct nsweb_file *f = *fp;
		if (f->ctx == ctx) {
			*fp = f->next;
			free(f->path);
			free(f);
		} else {
			fp = &f->next;
		}
	}
	struct nsweb_dreq **dp = &nsweb_dreqs;
	while (*dp != NULL) {
		struct nsweb_dreq *r = *dp;
		if (r->ctx == ctx) {
			*dp = r->next;
			r->finished = true;
#ifdef __webos__
			if (r->held)
				guit->misc->schedule(-1, nsweb_dreq_retry, r);
#endif
			nsweb_dreq_free(r);	/* aborts the fetch */
		} else {
			dp = &r->next;
		}
	}
}
