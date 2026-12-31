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
 * A page's sound, played by the card (app.js), which is a web page of
 * webOS's own.  One at a time; it goes on while the card is in the
 * background and ends with its page.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dom/dom.h>

#include "utils/errors.h"
#include "utils/nsurl.h"

#include "framebuffer/webos.h"

struct html_content;
void nsweb_audio_event(struct html_content *c, unsigned int id,
		const char *what, double t, double dur);
void html_webos_redraw_node(struct html_content *c, struct dom_node *n);

static struct {
	struct html_content *owner;
	struct dom_node *node;
	unsigned int id;	/* 0: there is none */
	enum webos_audio_state state;
	double t, dur;		/* dur < 0: not known */
	double start, volume;	/* asked for, while a stream is opened */
	bool relayed;
	double length;		/* (relayed:) of it all; < 0 not known */
	bool hold;		/* loaded, to be played later */
} snd;

static void audio_send(const char *cmd, const char *url, double at,
		double volume)
{
	size_t size = (url != NULL ? strlen(url) * 2 : 0) + 200, o;
	char *json = malloc(size);

	if (json == NULL)
		return;
	o = (size_t) sprintf(json, "{\"id\":%u,\"cmd\":\"%s\",\"at\":%.3f,"
			"\"vol\":%.3f,\"url\":\"", snd.id, cmd, at, volume);
	o = webos_json_put(json, o, size, url != NULL ? url : "");
	strcpy(json + o, "\"}");
	webos_js_call("audio", json);
	free(json);
}

static void audio_redraw(void)
{
	if (snd.node != NULL && snd.owner != NULL)
		html_webos_redraw_node(snd.owner, snd.node);
}

/* the sound is over; its page is told what (or nothing) */
static void audio_drop(const char *what)
{
	struct html_content *owner = snd.owner;
	struct dom_node *node = snd.node;
	unsigned int id = snd.id;
	double t = snd.t, dur = snd.dur;

	if (id == 0)
		return;
	audio_send("stop", NULL, 0, 0);
	if (snd.relayed)
		webos_relay_stop();
	/* (the owner stays: it may start its next one without a tap) */
	snd.node = NULL;
	snd.id = 0;
	snd.state = WEBOS_AUDIO_NONE;
	snd.relayed = false;
	if (node != NULL) {
		if (what != NULL)
			html_webos_redraw_node(owner, node);
		dom_node_unref(node);
	}
	if (what != NULL)
		nsweb_audio_event(owner, id, what, t, dur);
}

/* a stream in pieces is ready at a local address, or cannot be played */
static void audio_relayed(const char *url, const char *why)
{
	if (snd.id == 0 || !snd.relayed)
		return;
	if (url == NULL) {
		snd.relayed = false;
		webos_video_message(why);
		audio_drop("error");
		return;
	}
	snd.length = webos_relay_length();
	audio_send(snd.hold ? "load" : "play", url, 0, snd.volume);
}

/* exported interface documented in webos.h */
bool webos_audio_owned(struct html_content *c)
{
	return c != NULL && snd.owner == c;
}

/* exported interface documented in webos.h */
bool webos_audio_busy(struct html_content *c)
{
	return snd.id != 0 && snd.owner != c;
}

/* exported interface documented in webos.h */
void webos_audio_play(struct html_content *c, struct dom_node *node,
		unsigned int id, const char *url, const char *referer,
		bool pieces, double at, double volume, bool hold)
{
	nsurl *u, *r = NULL;
	struct dom_node *last;

	/* (the page knows what it stops by this) */
	last = snd.owner == c && snd.node != NULL ? dom_node_ref(snd.node) :
			NULL;
	audio_drop(snd.owner != c ? "stopped" : NULL);
	if (last != NULL) {
		html_webos_redraw_node(c, last);
		dom_node_unref(last);
	}
	if (id == 0)
		return;
	snd.owner = c;
	snd.node = node != NULL ? dom_node_ref(node) : NULL;
	snd.id = id;
	snd.state = hold ? WEBOS_AUDIO_PAUSED : WEBOS_AUDIO_LOADING;
	snd.hold = hold;
	snd.t = at;
	snd.dur = -1;
	snd.volume = volume;
	audio_redraw();
	if (!pieces) {
		audio_send(hold ? "load" : "play", url, at, volume);
		return;
	}
	if (nsurl_create(url, &u) != NSERROR_OK) {
		audio_drop("error");
		return;
	}
	if (nsurl_create(referer, &r) != NSERROR_OK)
		r = NULL;
	snd.relayed = true;
	webos_relay_start(u, r, true, audio_relayed);
	nsurl_unref(u);
	if (r != NULL)
		nsurl_unref(r);
}

/* exported interface documented in webos.h */
void webos_audio_command(struct html_content *c, unsigned int id,
		const char *cmd, double value)
{
	struct dom_node *last;

	if (snd.owner != c || snd.id != id || id == 0)
		return;
	if (strcmp(cmd, "stop") == 0) {
		last = snd.node != NULL ? dom_node_ref(snd.node) : NULL;
		audio_drop(NULL);
		if (last != NULL) {
			html_webos_redraw_node(c, last);
			dom_node_unref(last);
		}
		return;
	}
	if (strcmp(cmd, "volume") == 0)
		snd.volume = value;
	else if (strcmp(cmd, "pause") == 0)
		snd.state = WEBOS_AUDIO_PAUSED;
	else if (strcmp(cmd, "resume") == 0) {
		snd.hold = false;
		snd.state = WEBOS_AUDIO_PLAYING;
	}
	else if (strcmp(cmd, "seek") == 0)
		snd.t = value;
	else
		return;
	audio_send(cmd, NULL, value, snd.volume);
	audio_redraw();
}

/* exported interface documented in webos.h */
void webos_audio_told(const char *text)
{
	unsigned int id;
	char what[24];
	double t, dur;

	if (sscanf(text, "%u %23s %lf %lf", &id, what, &t, &dur) != 4 ||
	    id != snd.id || id == 0)
		return;
	/* (the card cannot tell how long the joined pieces are) */
	if (snd.relayed && snd.length > 0)
		dur = snd.length;
	/* (an MP3 is endless to the card until it has played some of it, and
	 * players leave what is endless alone) */
	else if (dur == -2 && t < 4)
		dur = -1;
	snd.t = t;
	snd.dur = dur;
	if (strcmp(what, "error") == 0 || strcmp(what, "stopped") == 0) {
		fprintf(stderr, "audio: %s\n", what);
		audio_drop(what);
		return;
	}
	if (strcmp(what, "playing") == 0)
		snd.state = WEBOS_AUDIO_PLAYING;
	else if (strcmp(what, "pause") == 0 || strcmp(what, "ended") == 0)
		snd.state = WEBOS_AUDIO_PAUSED;
	audio_redraw();
	nsweb_audio_event(snd.owner, id, what, t, dur);
}

/* exported interface documented in webos.h */
void webos_audio_interrupt(void)
{
	audio_drop("stopped");
}

/* exported interface documented in webos.h */
void webos_audio_closed(struct html_content *c)
{
	if (snd.owner != c)
		return;
	audio_drop(NULL);
	snd.owner = NULL;
}

/* exported interface documented in webos.h */
enum webos_audio_state webos_audio_look(struct dom_node *n, double *t,
		double *dur)
{
	*t = 0;
	*dur = -1;
	if (n == NULL || n != snd.node || snd.id == 0)
		return WEBOS_AUDIO_NONE;
	*t = snd.t;
	*dur = snd.dur;
	return snd.state;
}
