/*
 * Copyright 2026 Alan Morford
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 */

/** \file
 * Videos play in webOS's own Video Player.
 *
 * The start of the file is read first: the player shows a dead link or a
 * video beyond the video chip as endless loading.  The page is paused
 * while the player is in front.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "utils/errors.h"
#include "utils/nsurl.h"
#include "content/fetch.h"
#include "netsurf/browser_window.h"

#include "framebuffer/gui.h"
#include "framebuffer/schedule.h"
#include "framebuffer/webos.h"

#define VIDEO_HEAD (64 * 1024)
#define VIDEO_INDEX (256 * 1024)
#define VIDEO_CHECK_MS 12000

void browser_window_webos_pause(struct browser_window *bw, bool pause);
extern volatile int dukky_page_hidden;

static struct {
	enum webos_video_state state;
	struct fetch *f;
	nsurl *url, *referer;	/* referer: the page */
	char title[200];
	uint8_t *buf;		/* VIDEO_INDEX bytes */
	size_t len, want;
	uint64_t at;		/* where in the file buf starts */
	int redirects;
	long code;		/* a fetch's status is gone after it */
	bool html;		/* the answer is a page, not a video */
	struct browser_window *paused;
} vid;

static void video_cb(const fetch_msg *msg, void *p);
static void video_timeout(void *p);

static void video_drop(void)
{
	if (vid.f != NULL)
		fetch_abort(vid.f);
	vid.f = NULL;
	free(vid.buf);
	vid.buf = NULL;
	framebuffer_schedule(-1, video_timeout, NULL);
}

static void video_fail(const char *why)
{
	video_drop();
	vid.state = WEBOS_VIDEO_FAILED;
	fprintf(stderr, "video: %s\n", why);
	webos_js_call("videoMessage", why);
}

/* exported interface documented in webos.h */
size_t webos_json_put(char *out, size_t o, size_t size, const char *s)
{
	for (; *s != 0 && o + 8 < size; s++) {
		unsigned char ch = (unsigned char) *s;
		if (ch == '"' || ch == '\\') {
			out[o++] = '\\';
			out[o++] = ch;
		} else if (ch < 0x20) {
			out[o++] = ' ';
		} else {
			out[o++] = ch;
		}
	}
	out[o] = 0;
	return o;
}

/* the player did not come to the front (one that is open already takes the
 * video but stays behind this card): the page goes on */
static void video_unseen(void *p)
{
	(void) p;
	if (!dukky_page_hidden) {
		webos_video_message("Now playing in Video Player card");
		webos_video_back(true);
	}
}

static void video_launch(void)
{
	const char *u = nsurl_access(vid.url);
	size_t size = strlen(u) * 2 + sizeof vid.title * 2 + 64, o;
	char *json = malloc(size);

	video_drop();
	if (json == NULL) {
		vid.state = WEBOS_VIDEO_FAILED;
		return;
	}
	o = (size_t) sprintf(json, "{\"url\":\"");
	o = webos_json_put(json, o, size, u);
	o += (size_t) sprintf(json + o, "\",\"title\":\"");
	o = webos_json_put(json, o, size, vid.title);
	sprintf(json + o, "\"}");
	vid.state = WEBOS_VIDEO_PLAYING;
	if (window_list != NULL) {
		vid.paused = window_list->bw;
		browser_window_webos_pause(vid.paused, true);
	}
	webos_js_call("playVideo", json);
	free(json);
	framebuffer_schedule(5000, video_unseen, NULL);
}

static uint32_t be32(const uint8_t *p)
{
	return (uint32_t) p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static const uint8_t *find4(const uint8_t *b, size_t n, const char *k)
{
	size_t i;

	for (i = 0; i + 4 <= n; i++)
		if (b[i] == (uint8_t) k[0] && memcmp(b + i, k, 4) == 0)
			return b + i;
	return NULL;
}

/* exported interface documented in webos.h */
const char *webos_video_unplayable(const uint8_t *b, size_t n)
{
	static const char *const other[] = { "hvc1", "hev1", "av01", "vp09",
		"encv", NULL };
	const uint8_t *e, *c;
	int i;

	/* (the file's first box may name "avc1" too, as what it is
	 * compatible with: only the description of the streams counts) */
	e = find4(b, n, "stsd");
	if (e != NULL) {
		n -= (size_t) (e - b);
		b = e;
	}
	e = find4(b, n, "avc1");
	if (e == NULL)
		e = find4(b, n, "avc3");
	if (e == NULL) {
		for (i = 0; other[i] != NULL; i++)
			if (find4(b, n, other[i]) != NULL)
				return i == 4 ? "Video is copy-protected" :
					"Can't play this video format";
		return NULL;	/* not seen: let the player try */
	}
	if ((size_t) (e - b) + 32 <= n) {
		int w = e[28] << 8 | e[29], h = e[30] << 8 | e[31], level = 0;

		c = find4(e, n - (size_t) (e - b), "avcC");
		if (c != NULL && (size_t) (c - b) + 8 <= n)
			level = c[7];
		fprintf(stderr, "video: %dx%d level %d.%d\n", w, h,
			level / 10, level % 10);
		if (level >= 50 || w > 1920 || h > 1920)
			return "Video too heavy for tablet";
	}
	return NULL;
}

static void video_judge(const uint8_t *b, size_t n)
{
	const char *why = webos_video_unplayable(b, n);

	if (why != NULL)
		video_fail(why);
	else
		video_launch();
}

/* a stream in pieces is ready at a local address, or cannot be played */
static void video_relayed(const char *url, const char *why)
{
	nsurl *u;

	if (vid.state != WEBOS_VIDEO_CHECKING)
		return;
	if (url == NULL || nsurl_create(url, &u) != NSERROR_OK) {
		video_fail(url == NULL ? why : "Couldn't open the video");
		return;
	}
	nsurl_unref(vid.url);
	vid.url = u;
	video_launch();
}

static bool video_get(uint64_t from, size_t want)
{
	char range[80];
	const char *hdrs[] = { range, "Accept: */*", NULL };

	snprintf(range, sizeof range, "Range: bytes=%llu-%llu",
		(unsigned long long) from,
		(unsigned long long) (from + want - 1));
	vid.at = from;
	vid.want = want;
	vid.len = 0;
	vid.code = 0;
	vid.html = false;
	return fetch_start(vid.url, NULL, video_cb, NULL, false, NULL, NULL,
			true, false, hdrs, &vid.f) == NSERROR_OK;
}

/* what was asked for is here */
static void video_look(void)
{
	uint64_t o = 0;

	if (vid.code >= 400) {
		video_fail(vid.code == 404 || vid.code == 410 ?
			"Video no longer available" :
			"Site won't share this video");
		return;
	}
	if (vid.at == 0 && vid.len >= 10 &&
	    find4(vid.buf, 7, "#EXT") != NULL &&
	    find4(vid.buf, 10, "TM3U") != NULL) {
		video_drop();
		webos_relay_start(vid.url, vid.referer, false,
				video_relayed);
		return;
	}
	if (vid.html || vid.len < 16) {
		video_fail("No playable video found");
		return;
	}
	if (vid.at > 0) {
		video_judge(vid.buf, vid.len);
		return;
	}
	if (memcmp(vid.buf + 4, "ftyp", 4) != 0) {
		video_launch();		/* (no MP4 by its start) */
		return;
	}
	/* the boxes of the file, to its index */
	while (o + 16 <= vid.len) {
		const uint8_t *b = vid.buf + o;
		uint64_t n = be32(b);

		if (n == 1)
			n = (uint64_t) be32(b + 8) << 32 | be32(b + 12);
		if (memcmp(b + 4, "moov", 4) == 0) {
			video_judge(b, vid.len - (size_t) o);
			return;
		}
		if (n < 8 || n > (uint64_t) 1 << 40) {
			video_launch();
			return;
		}
		o += n;
	}
	if (!video_get(o, VIDEO_INDEX))
		video_launch();
}

static void video_cb(const fetch_msg *msg, void *p)
{
	nsurl *next = NULL;

	(void) p;
	if (vid.state != WEBOS_VIDEO_CHECKING || vid.f == NULL)
		return;
	switch (msg->type) {
	case FETCH_HEADER: {
		const char *h = (const char *) msg->data.header_or_data.buf;
		size_t n = msg->data.header_or_data.len;
		if (n > 22 && strncasecmp(h, "content-type:", 13) == 0 &&
		    memmem(h, n, "text/html", 9) != NULL)
			vid.html = true;
		vid.code = fetch_http_code(vid.f);
		break;
	}
	case FETCH_DATA: {
		size_t n = msg->data.header_or_data.len;
		vid.code = fetch_http_code(vid.f);
		/* (a server without ranges sends the whole file) */
		if (vid.at > 0 && vid.code == 200) {
			fetch_abort(vid.f);
			vid.f = NULL;
			video_launch();
			return;
		}
		if (n > vid.want - vid.len)
			n = vid.want - vid.len;
		memcpy(vid.buf + vid.len, msg->data.header_or_data.buf, n);
		vid.len += n;
		if (vid.len < vid.want)
			break;
		fetch_abort(vid.f);
		vid.f = NULL;
		video_look();
		break;
	}
	case FETCH_FINISHED:
		vid.code = fetch_http_code(vid.f);
		vid.f = NULL;	/* frees itself */
		video_look();
		break;
	case FETCH_REDIRECT:
		fetch_abort(vid.f);
		vid.f = NULL;
		if (++vid.redirects > 10 || nsurl_join(vid.url,
				msg->data.redirect, &next) != NSERROR_OK) {
			video_fail("No playable video found");
			break;
		}
		nsurl_unref(vid.url);
		vid.url = next;
		if (!video_get(vid.at, vid.want))
			video_fail("Couldn't open the video");
		break;
	case FETCH_PROGRESS:
	case FETCH_CERTS:
		break;
	default:
		if (msg->type == FETCH_ERROR || msg->type == FETCH_TIMEDOUT)
			vid.f = NULL;
		video_fail("Couldn't open the video");
		break;
	}
}

/* a slow site: the player may do better */
static void video_timeout(void *p)
{
	(void) p;
	if (vid.state == WEBOS_VIDEO_CHECKING)
		video_launch();
}

/* exported interface documented in webos.h */
void webos_video_play(const char *url, const char *title, const char *referer)
{
	nsurl *u;

	if (vid.state == WEBOS_VIDEO_CHECKING ||
	    nsurl_create(url, &u) != NSERROR_OK)
		return;
	video_drop();
	if (vid.url != NULL)
		nsurl_unref(vid.url);
	vid.url = u;
	if (vid.referer != NULL)
		nsurl_unref(vid.referer);
	vid.referer = NULL;
	if (nsurl_create(referer, &u) == NSERROR_OK)
		vid.referer = u;
	webos_audio_interrupt();
	webos_relay_stop();	/* the last one's */
	snprintf(vid.title, sizeof vid.title, "%s", title);
	vid.redirects = 0;
	vid.state = WEBOS_VIDEO_CHECKING;
	vid.buf = malloc(VIDEO_INDEX);
	if (vid.buf == NULL || !video_get(0, VIDEO_HEAD)) {
		video_fail("Couldn't open the video");
		return;
	}
	framebuffer_schedule(VIDEO_CHECK_MS, video_timeout, NULL);
}

/* exported interface documented in webos.h */
void webos_video_message(const char *text)
{
	webos_js_call("videoMessage", text);
}

/* exported interface documented in webos.h */
enum webos_video_state webos_video_status(void)
{
	return vid.state;
}

/* exported interface documented in webos.h */
void webos_video_back(bool failed)
{
	struct gui_window *g;

	if (vid.state != WEBOS_VIDEO_PLAYING)
		return;
	framebuffer_schedule(-1, video_unseen, NULL);
	vid.state = failed ? WEBOS_VIDEO_FAILED : WEBOS_VIDEO_IDLE;
	for (g = window_list; g != NULL; g = g->next)
		if (g->bw == vid.paused)
			browser_window_webos_pause(vid.paused, false);
	vid.paused = NULL;
}
