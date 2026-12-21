/* ---- WebSocket (RFC 6455) for modern.js's WebSocket class ----
 * Included by ns_web.c.  Each socket is a libcurl easy handle in
 * CONNECT_ONLY=2 (WebSocket) mode on a multi handle of our own: the
 * handshake runs there without blocking, then frames go through
 * curl_ws_send/curl_ws_recv, polled from the scheduler while any socket
 * is open.  Events go to the page as __nsws_ev(id, type, a, b, c). */

#include <curl/curl.h>
#include "utils/useragent.h"
#include "content/urldb.h"

#define NSWS_POLL_MS 30
#define NSWS_MAX_MSG (16 * 1024 * 1024)
#define NSWS_CLOSE_WAIT_MS 5000

enum nsws_state { NSWS_CONNECTING, NSWS_OPEN, NSWS_CLOSING, NSWS_DONE };

struct nsws_out {
	struct nsws_out *next;
	unsigned int flags;	/* CURLWS_TEXT / BINARY / CLOSE */
	size_t len, off;
	uint8_t data[];
};

struct nsws {
	struct nsws *next;
	duk_context *ctx;
#ifdef __webos__
	html_content *hc;
#endif
	int id;
	CURL *h;
	struct curl_slist *hdrs;
	enum nsws_state state;
	bool want_protocol;	/* the page asked for subprotocols */
	char proto[128];	/* the server's Sec-WebSocket-Protocol */
	bool got_proto;
	struct nsws_out *out, **out_tail;
	size_t buffered;	/* payload bytes not yet on the wire */
	uint8_t *msg;		/* message being received */
	size_t msglen, msgcap;
	unsigned int msgflags;
	uint8_t ctl[128];	/* close frame being received */
	size_t ctllen;
	uint64_t close_by;	/* CLOSING: give up waiting at this time */
	int close_code;		/* the close frame we sent */
};

static struct nsws *nsws_list;
static CURLM *nsws_multi;
static bool nsws_polling;

static void nsws_poll(void *p);

static uint64_t nsws_now(void)
{
	uint64_t ms = 0;
	nsu_getmonotonic_ms(&ms);
	return ms;
}

static void nsws_free(struct nsws *w)
{
	struct nsws **pp;
	for (pp = &nsws_list; *pp != NULL; pp = &(*pp)->next) {
		if (*pp == w) {
			*pp = w->next;
			break;
		}
	}
	if (w->h != NULL) {
		curl_multi_remove_handle(nsws_multi, w->h);
		curl_easy_cleanup(w->h);
	}
	curl_slist_free_all(w->hdrs);
	while (w->out != NULL) {
		struct nsws_out *o = w->out;
		w->out = o->next;
		free(o);
	}
	free(w->msg);
	free(w);
}

static struct nsws *nsws_find(duk_context *ctx, int id)
{
	struct nsws *w;
	for (w = nsws_list; w != NULL; w = w->next)
		if (w->ctx == ctx && w->id == id)
			return w;
	return NULL;
}

/* __nsws_ev(id, type, a, b, c) in the page; false if the page is gone */
static bool nsws_event(struct nsws *w, const char *type, int nargs_extra,
		const char *a, size_t alen, bool a_bytes, int b, bool c)
{
	duk_context *ctx = w->ctx;
#ifdef __webos__
	if (w->hc != NULL && w->hc->webos_closed)
		return false;
#endif
	duk_push_global_object(ctx);
	duk_get_prop_string(ctx, -1, "__nsws_ev");
	if (duk_is_function(ctx, -1)) {
		duk_push_int(ctx, w->id);
		duk_push_string(ctx, type);
		if (nargs_extra > 0) {
			if (a_bytes)
				duk_qjs_push_bytes(ctx, a ? a : "", a ? alen : 0);
			else
				duk_push_lstring(ctx, a ? a : "", a ? alen : 0);
		}
		if (nargs_extra > 1)
			duk_push_int(ctx, b);
		if (nargs_extra > 2)
			duk_push_boolean(ctx, c);
		(void) dukky_pcall(ctx, 2 + nargs_extra, true);
	}
	duk_pop_2(ctx);
	return true;
}

/* the socket is closed: tell the page (error first when unclean) */
static void nsws_finish(struct nsws *w, int code, const char *reason,
		size_t rlen, bool clean)
{
	int id = w->id;
	duk_context *ctx = w->ctx;
	w->state = NSWS_DONE;
	if (!clean)
		nsws_event(w, "error", 0, NULL, 0, false, 0, false);
	/* the error handler may have run anything: look the socket up again */
	w = nsws_find(ctx, id);
	if (w == NULL)
		return;
	nsws_event(w, "close", 3, reason, rlen, false, code, clean);
	w = nsws_find(ctx, id);
	if (w != NULL)
		nsws_free(w);
}

static bool nsws_queue(struct nsws *w, unsigned int flags,
		const uint8_t *d, size_t len)
{
	struct nsws_out *o = malloc(sizeof *o + len + 1);
	if (o == NULL)
		return false;
	o->next = NULL;
	o->flags = flags;
	o->len = len;
	o->off = 0;
	if (len)
		memcpy(o->data, d, len);
	*w->out_tail = o;
	w->out_tail = &o->next;
	if (!(flags & CURLWS_CLOSE))
		w->buffered += len;
	return true;
}

/* send what the network will take; false on a dead connection */
static bool nsws_flush(struct nsws *w)
{
	while (w->out != NULL) {
		struct nsws_out *o = w->out;
		size_t sent = 0;
		CURLcode rc = curl_ws_send(w->h, o->data + o->off,
					   o->len - o->off, &sent, 0, o->flags);
		if (rc != CURLE_OK && rc != CURLE_AGAIN)
			return false;
		o->off += sent;
		if (!(o->flags & CURLWS_CLOSE))
			w->buffered -= sent;
		if (rc == CURLE_AGAIN || o->off < o->len)
			return true;	/* the rest next time */
		w->out = o->next;
		if (w->out == NULL)
			w->out_tail = &w->out;
		free(o);
	}
	return true;
}

static void nsws_send_close(struct nsws *w, int code, const char *reason,
		size_t rlen)
{
	uint8_t p[125];
	size_t n = 0;
	if (code > 0) {
		p[0] = (uint8_t)(code >> 8);
		p[1] = (uint8_t)code;
		n = 2;
		if (rlen > sizeof p - 2)
			rlen = sizeof p - 2;
		memcpy(p + 2, reason, rlen);
		n += rlen;
	}
	nsws_queue(w, CURLWS_CLOSE, p, n);
	w->state = NSWS_CLOSING;
	w->close_code = code;
	w->close_by = nsws_now() + NSWS_CLOSE_WAIT_MS;
}

/* read every frame waiting; false when the socket is finished (w freed) */
static bool nsws_read(struct nsws *w)
{
	static uint8_t buf[65536];
	int id = w->id;
	duk_context *ctx = w->ctx;

	for (;;) {
		size_t n = 0;
		const struct curl_ws_frame *m = NULL;
		CURLcode rc = curl_ws_recv(w->h, buf, sizeof buf, &n, &m);
		if (rc == CURLE_AGAIN)
			return true;
		if (rc != CURLE_OK || m == NULL) {
			/* the connection went away */
			if (w->state == NSWS_CLOSING)
				nsws_finish(w, w->close_code > 0 ? w->close_code : 1005,
					    NULL, 0, true);
			else
				nsws_finish(w, 1006, NULL, 0, false);
			return false;
		}
		if (m->flags & CURLWS_CLOSE) {
			size_t room = sizeof w->ctl - w->ctllen;
			if (n > room)
				n = room;
			memcpy(w->ctl + w->ctllen, buf, n);
			w->ctllen += n;
			if (m->bytesleft > 0)
				continue;
			{
				int code = w->ctllen >= 2 ?
					(w->ctl[0] << 8 | w->ctl[1]) : 1005;
				const char *r = w->ctllen > 2 ? (const char *)w->ctl + 2 : NULL;
				size_t rl = w->ctllen > 2 ? w->ctllen - 2 : 0;
				if (w->state != NSWS_CLOSING) {
					/* echo it, as the protocol asks */
					nsws_send_close(w, code == 1005 ? 0 : code, NULL, 0);
					nsws_flush(w);
				}
				nsws_finish(w, code, r, rl, true);
			}
			return false;
		}
		if (!(m->flags & (CURLWS_TEXT | CURLWS_BINARY)))
			continue;	/* ping (answered by curl) / pong */
		if (w->msglen + n > NSWS_MAX_MSG) {
			nsws_send_close(w, 1009, NULL, 0);
			nsws_flush(w);
			nsws_finish(w, 1009, NULL, 0, false);
			return false;
		}
		if (n > 0 && !nsweb_append(&w->msg, &w->msglen, &w->msgcap, buf, n)) {
			nsws_finish(w, 1006, NULL, 0, false);
			return false;
		}
		w->msgflags = m->flags;
		if (m->bytesleft > 0 || (m->flags & CURLWS_CONT))
			continue;
		/* a whole message */
		{
			bool binary = (w->msgflags & CURLWS_BINARY) != 0;
			size_t len = w->msglen;
			w->msglen = 0;
			if (w->state == NSWS_OPEN &&
			    !nsws_event(w, "message", 2, (const char *)w->msg,
					len, binary, binary, false)) {
				return true;	/* page closed: nsweb_html_gone frees */
			}
			w = nsws_find(ctx, id);	/* a handler may have closed it */
			if (w == NULL || w->state == NSWS_DONE)
				return false;
		}
	}
}

/* response headers: note the subprotocol the server chose */
static size_t nsws_header(char *b, size_t size, size_t nitems, void *p)
{
	struct nsws *w = p;
	size_t n = size * nitems, k = sizeof "Sec-WebSocket-Protocol:" - 1;
	if (n > k && strncasecmp(b, "Sec-WebSocket-Protocol:", k) == 0) {
		const char *v = b + k, *e = b + n;
		size_t l;
		while (v < e && (*v == ' ' || *v == '\t'))
			v++;
		while (e > v && (e[-1] == '\r' || e[-1] == '\n' || e[-1] == ' '))
			e--;
		l = (size_t)(e - v);
		if (l >= sizeof w->proto)
			l = sizeof w->proto - 1;
		memcpy(w->proto, v, l);
		w->proto[l] = 0;
		w->got_proto = true;
	} else if (n > 5 && strncmp(b, "HTTP/", 5) == 0) {
		w->got_proto = false;	/* a new response */
		w->proto[0] = 0;
	}
	return n;
}

/* the handshake finished */
static void nsws_connected(struct nsws *w, CURLcode result)
{
	long code = 0;
	const char *proto = "";
	int id = w->id;
	duk_context *ctx = w->ctx;

	curl_easy_getinfo(w->h, CURLINFO_RESPONSE_CODE, &code);
	if (result != CURLE_OK || code != 101) {
		NSLOG(netsurf, INFO, "WebSocket %d: handshake failed (%d, HTTP %ld)",
		      id, (int)result, code);
		nsws_finish(w, 1006, NULL, 0, false);
		return;
	}
	if (w->got_proto)
		proto = w->proto;
	else if (w->want_protocol) {
		/* the server must pick one of the page's subprotocols */
		nsws_finish(w, 1006, NULL, 0, false);
		return;
	}
	w->state = NSWS_OPEN;
	if (!nsws_event(w, "open", 1, proto, strlen(proto), false, 0, false))
		return;
	w = nsws_find(ctx, id);
	if (w != NULL && w->out != NULL && !nsws_flush(w))
		nsws_finish(w, 1006, NULL, 0, false);
}

static void nsws_schedule(void)
{
	if (!nsws_polling && nsws_list != NULL) {
		nsws_polling = true;
		guit->misc->schedule(NSWS_POLL_MS, nsws_poll, NULL);
	}
}

static void nsws_poll(void *p)
{
	struct nsws *w, *next;
	int running = 0, left = 0;
	CURLMsg *msg;
	uint64_t now = nsws_now();

	(void)p;
	nsws_polling = false;
	if (nsws_multi == NULL)
		return;
	curl_multi_perform(nsws_multi, &running);
	while ((msg = curl_multi_info_read(nsws_multi, &left)) != NULL) {
		if (msg->msg != CURLMSG_DONE)
			continue;
		for (w = nsws_list; w != NULL; w = w->next) {
			if (w->h == msg->easy_handle && w->state == NSWS_CONNECTING) {
				nsws_connected(w, msg->data.result);
				break;
			}
		}
	}
	/* a pass over a snapshot: handlers may open and close sockets.
	 * Only sockets still in the list are touched (nsws_find) */
	for (w = nsws_list; w != NULL; w = next) {
		int id = w->id;
		duk_context *ctx = w->ctx;
		next = w->next;
#ifdef __webos__
		if (w->hc != NULL && (w->hc->webos_closed ||
				      html_webos_defer_scripts(w->hc)))
			continue;
#endif
		if (w->state != NSWS_OPEN && w->state != NSWS_CLOSING)
			continue;
		if (!nsws_flush(w)) {
			nsws_finish(w, 1006, NULL, 0, false);
			next = nsws_list;	/* start over: the list changed */
			continue;
		}
		if (!nsws_read(w)) {
			next = nsws_list;
			continue;
		}
		w = nsws_find(ctx, id);
		if (w != NULL && w->state == NSWS_CLOSING && now > w->close_by) {
			/* the server never answered our close */
			nsws_finish(w, 1006, NULL, 0, false);
			next = nsws_list;
		}
	}
	nsws_schedule();
}

/* "ws://h/p" -> "http://h/p" for cookies, blocking and the origin check */
static nsurl *nsws_http_url(const char *u)
{
	char *s;
	nsurl *n = NULL;
	if (strncasecmp(u, "wss://", 6) == 0) {
		s = malloc(strlen(u) + 3);
		if (s == NULL)
			return NULL;
		sprintf(s, "https://%s", u + 6);
	} else if (strncasecmp(u, "ws://", 5) == 0) {
		s = malloc(strlen(u) + 3);
		if (s == NULL)
			return NULL;
		sprintf(s, "http://%s", u + 5);
	} else {
		return NULL;
	}
	if (nsurl_create(s, &n) != NSERROR_OK)
		n = NULL;
	free(s);
	return n;
}

/* __nsws_open(id, url, protocols "a, b"): false if it cannot start */
static duk_ret_t nsweb_ws_open(duk_context *ctx)
{
	int id = duk_to_int(ctx, 0);
	const char *url = duk_to_string(ctx, 1);
	const char *protos = duk_is_string(ctx, 2) ? duk_get_string(ctx, 2) : "";
	struct nsws *w;
	nsurl *hu;
	char *cookie, *line;
	html_content *hc = NULL;

	hu = nsws_http_url(url);
	if (hu == NULL || fetch_host_blocked(hu)) {
		if (hu != NULL)
			nsurl_unref(hu);
		duk_push_false(ctx);
		return 1;
	}
	if (nsws_multi == NULL)
		nsws_multi = curl_multi_init();
	w = calloc(1, sizeof *w);
	if (nsws_multi == NULL || w == NULL || (w->h = curl_easy_init()) == NULL) {
		free(w);
		nsurl_unref(hu);
		duk_push_false(ctx);
		return 1;
	}
	w->ctx = ctx;
	w->id = id;
	w->out_tail = &w->out;
	w->want_protocol = protos[0] != 0;
#ifdef __webos__
	hc = nsweb_ctx_html(ctx);
	w->hc = hc;
#endif

	curl_easy_setopt(w->h, CURLOPT_URL, url);
	curl_easy_setopt(w->h, CURLOPT_CONNECT_ONLY, 2L);
	curl_easy_setopt(w->h, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(w->h, CURLOPT_CONNECTTIMEOUT, 30L);
	curl_easy_setopt(w->h, CURLOPT_USERAGENT, user_agent_string());
	curl_easy_setopt(w->h, CURLOPT_HEADERFUNCTION, nsws_header);
	curl_easy_setopt(w->h, CURLOPT_HEADERDATA, w);
	if (nsoption_charp(ca_bundle) && nsoption_charp(ca_bundle)[0])
		curl_easy_setopt(w->h, CURLOPT_CAINFO, nsoption_charp(ca_bundle));
	if (nsoption_charp(ca_path) && nsoption_charp(ca_path)[0])
		curl_easy_setopt(w->h, CURLOPT_CAPATH, nsoption_charp(ca_path));
	cookie = urldb_get_cookie(hu, true);
	if (cookie != NULL) {
		curl_easy_setopt(w->h, CURLOPT_COOKIE, cookie);
		free(cookie);	/* curl keeps a copy */
	}
	/* the page's origin, as a browser sends it */
	line = NULL;
	if (hc != NULL) {
		char *o = NULL;
		size_t ol = 0;
		if (nsurl_get(content_get_url(&hc->base),
			      NSURL_SCHEME | NSURL_HOST | NSURL_PORT,
			      &o, &ol) == NSERROR_OK && o != NULL) {
			while (ol > 0 && o[ol - 1] == '/')
				o[--ol] = 0;
			line = malloc(ol + 9);
			if (line != NULL) {
				sprintf(line, "Origin: %s", o);
				w->hdrs = curl_slist_append(w->hdrs, line);
				free(line);
			}
			free(o);
		}
	}
	if (protos[0]) {
		line = malloc(strlen(protos) + 26);
		if (line != NULL) {
			sprintf(line, "Sec-WebSocket-Protocol: %s", protos);
			w->hdrs = curl_slist_append(w->hdrs, line);
			free(line);
		}
	}
	w->hdrs = curl_slist_append(w->hdrs, "Pragma: no-cache");
	w->hdrs = curl_slist_append(w->hdrs, "Cache-Control: no-cache");
	w->hdrs = curl_slist_append(w->hdrs, "Accept-Language: en-US,en;q=0.9");
	if (strncasecmp(url, "wss:", 4) == 0) {
		w->hdrs = curl_slist_append(w->hdrs, "Sec-Fetch-Dest: websocket");
		w->hdrs = curl_slist_append(w->hdrs, "Sec-Fetch-Mode: websocket");
	}
	curl_easy_setopt(w->h, CURLOPT_HTTPHEADER, w->hdrs);
	nsurl_unref(hu);

	if (curl_multi_add_handle(nsws_multi, w->h) != CURLM_OK) {
		curl_easy_cleanup(w->h);
		curl_slist_free_all(w->hdrs);
		free(w);
		duk_push_false(ctx);
		return 1;
	}
	w->next = nsws_list;
	nsws_list = w;
	nsws_schedule();
	duk_push_true(ctx);
	return 1;
}

/* __nsws_send(id, data, binary): data a string (UTF-8) or bytes */
static duk_ret_t nsweb_ws_send(duk_context *ctx)
{
	struct nsws *w = nsws_find(ctx, duk_to_int(ctx, 0));
	bool binary = duk_to_boolean(ctx, 2);
	const uint8_t *d;
	size_t len = 0;

	if (w == NULL || w->state == NSWS_DONE)
		return 0;
	if (binary)
		d = duk_qjs_get_bytes(ctx, 1, &len);
	else
		d = (const uint8_t *)duk_to_lstring(ctx, 1, &len);
	if (d == NULL)
		len = 0;
	if (w->state == NSWS_CLOSING)
		w->buffered += len;	/* as the spec counts it; never sent */
	else
		nsws_queue(w, binary ? CURLWS_BINARY : CURLWS_TEXT,
			   d ? d : (const uint8_t *)"", len);
	nsws_schedule();
	return 0;
}

/* __nsws_close(id, code, reason): code 0 for none */
static duk_ret_t nsweb_ws_close(duk_context *ctx)
{
	struct nsws *w = nsws_find(ctx, duk_to_int(ctx, 0));
	int code = duk_to_int(ctx, 1);
	size_t rlen = 0;
	const char *reason = duk_to_lstring(ctx, 2, &rlen);

	if (w == NULL || w->state == NSWS_DONE || w->state == NSWS_CLOSING)
		return 0;
	if (w->state == NSWS_CONNECTING) {
		/* fail the connection: no close frame */
		nsws_finish(w, 1006, NULL, 0, false);
		return 0;
	}
	nsws_send_close(w, code, reason, rlen);
	nsws_schedule();
	return 0;
}

/* __nsws_buffered(id): bytes queued but not yet sent */
static duk_ret_t nsweb_ws_buffered(duk_context *ctx)
{
	struct nsws *w = nsws_find(ctx, duk_to_int(ctx, 0));
	duk_push_number(ctx, w != NULL ? (double)w->buffered : 0);
	return 1;
}

/* a page or script context is going away: drop its sockets silently */
static void nsws_gone(duk_context *ctx, void *hc)
{
	struct nsws *w = nsws_list, *next;
	for (; w != NULL; w = next) {
		next = w->next;
#ifdef __webos__
		if ((ctx != NULL && w->ctx == ctx) ||
		    (hc != NULL && (void *)w->hc == hc))
#else
		(void)hc;
		if (w->ctx == ctx)
#endif
			nsws_free(w);
	}
}
