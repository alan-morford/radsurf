/*
 * Copyright 2026 NetSurf webOS port contributors
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 */

/**
 * \file
 * The system's screenshots (Power and Home), with the page in them.
 *
 * The page is on a screen layer of its own, which the system leaves out: its
 * picture has a hole there.  When it writes one while we are in front, the
 * page as it is then is put behind it.
 */

#ifdef __webos__

#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>
#include <png.h>
#include <libnsfb.h>

#include "framebuffer/webos_shot.h"

#define SHOT_DIR "/media/internal/screencaptures"
#define SHOT_TMP "/media/internal/.netsurf/shot.tmp"

extern volatile int dukky_page_hidden;

/* the page when the system began to write, as RGB bytes */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *page;
static int page_w, page_h;

/* exported interface documented in webos_shot.h */
void webos_shot_take(nsfb_t *nsfb)
{
	enum nsfb_format_e fmt;
	uint8_t *fb, *copy, *q;
	int w, h, ll, x, y;
	bool red_low;

	nsfb_get_geometry(nsfb, &w, &h, &fmt);
	if (nsfb_get_buffer(nsfb, &fb, &ll) != 0 || fb == NULL)
		return;
	if (fmt == NSFB_FMT_XBGR8888 || fmt == NSFB_FMT_ABGR8888)
		red_low = true;
	else if (fmt == NSFB_FMT_XRGB8888 || fmt == NSFB_FMT_ARGB8888)
		red_low = false;
	else
		return;
	q = copy = malloc((size_t) w * h * 3);
	if (copy == NULL)
		return;
	for (y = 0; y < h; y++) {
		const uint8_t *p = fb + y * ll;
		for (x = 0; x < w; x++, p += 4, q += 3) {
			q[0] = p[red_low ? 0 : 2];
			q[1] = p[1];
			q[2] = p[red_low ? 2 : 0];
		}
	}
	pthread_mutex_lock(&lock);
	free(page);
	page = copy;
	page_w = w;
	page_h = h;
	pthread_mutex_unlock(&lock);
}

/* read a picture as RGBA; NULL if it cannot be */
static uint8_t *shot_read(const char *path, int *w, int *h)
{
	png_structp png = NULL;
	png_infop info = NULL;
	uint8_t * volatile px = NULL;
	volatile bool ok = false;
	FILE *f = fopen(path, "rb");
	int y, n, passes;

	if (f == NULL)
		return NULL;
	png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	if (png != NULL)
		info = png_create_info_struct(png);
	if (info == NULL || setjmp(png_jmpbuf(png)))
		goto out;
	png_init_io(png, f);
	png_read_info(png, info);
	*w = png_get_image_width(png, info);
	*h = png_get_image_height(png, info);
	if (*w > 2048 || *h > 2048)
		goto out;
	png_set_expand(png);
	png_set_strip_16(png);
	png_set_gray_to_rgb(png);
	png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
	passes = png_set_interlace_handling(png);
	png_read_update_info(png, info);
	if (png_get_rowbytes(png, info) != (size_t) *w * 4)
		goto out;
	px = malloc((size_t) *w * *h * 4);
	if (px == NULL)
		goto out;
	for (n = 0; n < passes; n++)
		for (y = 0; y < *h; y++)
			png_read_row(png, px + (size_t) y * *w * 4, NULL);
	ok = true;
out:
	if (png != NULL)
		png_destroy_read_struct(&png, info != NULL ? &info : NULL,
				NULL);
	fclose(f);
	if (!ok) {
		free(px);
		return NULL;
	}
	return px;
}

/* write the RGB of an RGBA picture */
static bool shot_write(const char *path, uint8_t *px, int w, int h)
{
	png_structp png = NULL;
	png_infop info = NULL;
	volatile bool ok = false;
	FILE *f = fopen(path, "wb");
	int y;

	if (f == NULL)
		return false;
	png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	if (png != NULL)
		info = png_create_info_struct(png);
	if (info == NULL || setjmp(png_jmpbuf(png)))
		goto out;
	png_init_io(png, f);
	png_set_compression_level(png, 3);
	png_set_IHDR(png, info, w, h, 8, PNG_COLOR_TYPE_RGB,
			PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT,
			PNG_FILTER_TYPE_DEFAULT);
	png_write_info(png, info);
	png_set_filler(png, 0, PNG_FILLER_AFTER);
	for (y = 0; y < h; y++)
		png_write_row(png, px + (size_t) y * w * 4);
	png_write_end(png, info);
	ok = true;
out:
	if (png != NULL)
		png_destroy_write_struct(&png, info != NULL ? &info : NULL);
	if (fclose(f) != 0)
		ok = false;
	return ok;
}

/* where the point (x, y) of the upright screen, w by h, is in the picture:
 * turned by a number of quarters */
static size_t shot_at(int turn, int x, int y, int w, int h)
{
	switch (turn) {
	case 1:
		return (size_t) x * h + (h - 1 - y);
	case 2:
		return (size_t) (h - 1 - y) * w + (w - 1 - x);
	case 3:
		return (size_t) (w - 1 - x) * h + y;
	default:
		return (size_t) y * w + x;
	}
}

/* put the page behind the picture; false if it is not one of us */
static bool shot_fill(uint8_t *px, int pw, int ph, const uint8_t *pg,
		int w, int h)
{
	int bar, x, y, i, turn, best = -1, most = 0, full;
	size_t holes = 0, k, n = (size_t) pw * ph;

	/* the status bar is above us */
	full = (pw == w || ph == w) ? (pw == w ? ph : pw) : 0;
	bar = full - h;
	if (full == 0 || bar < 0 || bar > 100)
		return false;
	for (k = 0; k < n; k++)
		if (px[k * 4 + 3] == 0)
			holes++;
	if (holes < n / 50)
		return false;	/* complete as it is */

	/* the way up is the one with the status bar at the top */
	for (turn = pw == w ? 0 : 1; turn < 4; turn += 2) {
		int solid = 0;
		for (y = 0; y < bar; y++)
			for (x = 0; x < w; x++)
				if (px[shot_at(turn, x, y, w, full) * 4 + 3])
					solid++;
		if (best < 0 || solid > most) {
			best = turn;
			most = solid;
		}
	}
	for (y = 0; y < h; y++) {
		for (x = 0; x < w; x++, pg += 3) {
			uint8_t *p = px + shot_at(best, x, y + bar, w, full) * 4;
			int a = p[3];
			if (a == 255)
				continue;
			for (i = 0; i < 3; i++)
				p[i] = (p[i] * a + pg[i] * (255 - a) + 127) /
					255;
		}
	}
	return true;
}

static void shot_done(const char *name)
{
	char path[400];
	uint8_t *pg, *px;
	int w, h, pw, ph;

	pthread_mutex_lock(&lock);
	pg = page;
	w = page_w;
	h = page_h;
	page = NULL;
	pthread_mutex_unlock(&lock);
	if (pg == NULL)
		return;		/* not in front */
	snprintf(path, sizeof path, SHOT_DIR "/%s", name);
	px = shot_read(path, &pw, &ph);
	if (px != NULL && shot_fill(px, pw, ph, pg, w, h)) {
		/* (the system's own stays until ours is complete) */
		if (shot_write(SHOT_TMP, px, pw, ph) &&
		    rename(SHOT_TMP, path) == 0)
			fprintf(stderr, "screenshot: page added\n");
		else
			unlink(SHOT_TMP);
	}
	free(px);
	free(pg);
}

static void *shot_thread(void *p)
{
	void (*begun)(void) = p;
	union {
		struct inotify_event e;
		char b[4096];
	} u;
	int fd;

	for (;;) {
		bool gone = false;

		fd = inotify_init();
		if (fd < 0)
			return NULL;
		mkdir(SHOT_DIR, 0755);
		if (inotify_add_watch(fd, SHOT_DIR,
				IN_CREATE | IN_CLOSE_WRITE) < 0)
			gone = true;
		while (!gone) {
			ssize_t n = read(fd, u.b, sizeof u.b), at = 0;
			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0)
				break;
			while (at < n) {
				struct inotify_event *e =
					(struct inotify_event *)
					(void *) (u.b + at);
				size_t l = e->len > 0 ? strlen(e->name) : 0;

				at += sizeof *e + e->len;
				if (e->mask & (IN_IGNORED | IN_UNMOUNT)) {
					gone = true;	/* USB drive mode */
				} else if (l < 5 || l > 200 ||
					   strcmp(e->name + l - 4, ".png")) {
					continue;
				} else if (e->mask & IN_CREATE) {
					if (!dukky_page_hidden)
						begun();
				} else {
					shot_done(e->name);
				}
			}
		}
		close(fd);
		sleep(10);
	}
	return NULL;
}

/* exported interface documented in webos_shot.h */
void webos_shot_init(void (*begun)(void))
{
	pthread_attr_t a;
	pthread_t t;

	pthread_attr_init(&a);
	pthread_attr_setstacksize(&a, 128 * 1024);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	pthread_create(&t, &a, shot_thread, begun);
	pthread_attr_destroy(&a);
}

#endif
