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
 * webOS style browser chrome: the dark gradient action bar with its
 * rounded address "pill" and the load progress line.
 *
 * Widgets in the toolbar use the FBTK_CHROME_BG background, which makes
 * their redraw paint the chrome under themselves first, so icons and text
 * can sit on the gradient with alpha blending.
 */

#ifdef __webos__

#include <math.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include <libnsfb.h>
#include <libnsfb_plot.h>

#include "framebuffer/gui.h"
#include "framebuffer/fbtk.h"
#include "framebuffer/image_data.h"
#include "framebuffer/webos.h"

/* toolbar row colours, sampled from the webOS 3 browser */
#define TOP_DARK    52
#define TOP_LIGHT   98
#define GRAD_TOP    80
#define GRAD_BOT    55
#define BOT_LIGHT   72
#define BOT_DARK    40

/* pill colours */
#define PILL_EDGE   40
#define PILL_TOP    44
#define PILL_BOT    64
#define PILL_BEVEL  92

static int chrome_width = 1024;
static float chrome_progress = -1;

static inline nsfb_colour_t grey(int v)
{
	return 0xFF000000 | (v << 16) | (v << 8) | v;
}

static inline nsfb_colour_t rgb(int r, int g, int b)
{
	return 0xFF000000 | (b << 16) | (g << 8) | r;
}

static inline nsfb_colour_t mix(nsfb_colour_t a, nsfb_colour_t b, float f)
{
	int ra = a & 0xff, ga = (a >> 8) & 0xff, ba = (a >> 16) & 0xff;
	int rb = b & 0xff, gb = (b >> 8) & 0xff, bb = (b >> 16) & 0xff;
	return rgb(ra + (rb - ra) * f, ga + (gb - ga) * f, ba + (bb - ba) * f);
}

/* background colour of toolbar row y */
static nsfb_colour_t row_colour(int y)
{
	if (y == 0)
		return grey(TOP_DARK);
	if (y == 1)
		return grey(TOP_LIGHT);
	if (y == WEBOS_TOOLBAR_HEIGHT - 2)
		return grey(BOT_LIGHT);
	if (y == WEBOS_TOOLBAR_HEIGHT - 1)
		return grey(BOT_DARK);
	if (webos_private) {
		/* a private card's bar is purple */
		int g = GRAD_TOP + (GRAD_BOT - GRAD_TOP) *
			(y - 2) / (WEBOS_TOOLBAR_HEIGHT - 4);
		return rgb(g * 9 / 10, g * 6 / 10, g * 13 / 10 > 255 ?
				255 : g * 13 / 10);
	}
	return grey(GRAD_TOP + (GRAD_BOT - GRAD_TOP) *
		    (y - 2) / (WEBOS_TOOLBAR_HEIGHT - 4));
}

/* fill [x0,x1) of row y, clipped to the box */
static void hspan(nsfb_t *nsfb, const nsfb_bbox_t *clip, int y,
		  int x0, int x1, nsfb_colour_t c)
{
	nsfb_bbox_t r;
	if (x0 < clip->x0)
		x0 = clip->x0;
	if (x1 > clip->x1)
		x1 = clip->x1;
	if (x1 <= x0)
		return;
	r.x0 = x0;
	r.x1 = x1;
	r.y0 = y;
	r.y1 = y + 1;
	nsfb_plot_rectangle_fill(nsfb, &r, c);
}

/*
 * Plot one row of an anti-aliased rounded "pill" spanning [px0,px1) with
 * rows [py0,py1), over a known background colour.
 */
static void pill_row(nsfb_t *nsfb, const nsfb_bbox_t *clip, int y,
		     int px0, int px1, int py0, int py1,
		     nsfb_colour_t c, nsfb_colour_t under)
{
	const float r = WEBOS_PILL_RADIUS;
	float yc = y + 0.5f;
	float dy = 0;
	float off, xa, xb;
	int ia, ib;

	if (y < py0 || y >= py1)
		return;
	if (yc < py0 + r)
		dy = (py0 + r) - yc;
	else if (yc > py1 - r)
		dy = yc - (py1 - r);
	if (dy >= r)
		return;
	off = r - sqrtf(r * r - dy * dy);
	xa = px0 + off;
	xb = px1 - off;
	ia = (int)ceilf(xa);
	ib = (int)floorf(xb);
	hspan(nsfb, clip, y, ia, ib, c);
	/* partial coverage at both ends */
	if (ia - 1 >= px0)
		hspan(nsfb, clip, y, ia - 1, ia, mix(under, c, ia - xa));
	if (ib < px1)
		hspan(nsfb, clip, y, ib, ib + 1, mix(under, c, xb - ib));
}

static nsfb_colour_t pill_colour(int y)
{
	if (y == WEBOS_PILL_Y)
		return grey(PILL_EDGE);
	return grey(PILL_TOP + (PILL_BOT - PILL_TOP) * (y - WEBOS_PILL_Y) /
		    (WEBOS_PILL_H - 1));
}

/* exported interface documented in webos.h */
void webos_chrome_pill(int *x0, int *x1)
{
	*x0 = WEBOS_PILL_LEFT;
	*x1 = chrome_width - WEBOS_PILL_RIGHT;
}


/*
 * Popup "bubble" (the text selection menu): a dark rounded panel with a
 * pointer, drawn anti-aliased over a snapshot of the page beneath it.
 * All its colours are greys, so blending works on raw pixels whatever
 * the channel order of the surface.
 */
#define BUBBLE_RADIUS 9.0f
#define BUBBLE_ARROW 11

static struct {
	bool on;
	int x0, y0, x1, y1;      /* body */
	int wx0, wy0, wx1, wy1;  /* whole area, including the pointer */
	int ax;                  /* pointer x */
	bool down;               /* pointer below the body */
	int nsep;
	int sep[8];
	uint32_t *under;
} bubble;

static inline float clampf(float v)
{
	return v < 0 ? 0 : (v > 1 ? 1 : v);
}

static float bubble_cover(float cx, float cy)
{
	const float r = BUBBLE_RADIUS;
	float c = 0, dx = 0, dy = 0;

	/* rounded body */
	if (cx > bubble.x0 && cx < bubble.x1 &&
	    cy > bubble.y0 && cy < bubble.y1) {
		if (cx < bubble.x0 + r)
			dx = bubble.x0 + r - cx;
		else if (cx > bubble.x1 - r)
			dx = cx - (bubble.x1 - r);
		if (cy < bubble.y0 + r)
			dy = bubble.y0 + r - cy;
		else if (cy > bubble.y1 - r)
			dy = cy - (bubble.y1 - r);
		if (dx > 0 && dy > 0) {
			c = clampf(r - sqrtf(dx * dx + dy * dy) + 0.5f);
		} else {
			float m = cx - bubble.x0;
			if (bubble.x1 - cx < m) m = bubble.x1 - cx;
			if (cy - bubble.y0 < m) m = cy - bubble.y0;
			if (bubble.y1 - cy < m) m = bubble.y1 - cy;
			c = clampf(m + 0.5f);
		}
	}
	/* pointer */
	if (bubble.down && cy >= bubble.y1 - 1 &&
	    cy < bubble.y1 + BUBBLE_ARROW) {
		float hw = (bubble.y1 + BUBBLE_ARROW) - cy;
		float t = clampf(hw - fabsf(cx - bubble.ax) + 0.5f);
		if (t > c) c = t;
	} else if (!bubble.down && cy <= bubble.y0 + 1 &&
		   cy > bubble.y0 - BUBBLE_ARROW) {
		float hw = cy - (bubble.y0 - BUBBLE_ARROW);
		float t = clampf(hw - fabsf(cx - bubble.ax) + 0.5f);
		if (t > c) c = t;
	}
	return c;
}

static int bubble_grey(int x, int y)
{
	int i;
	int h = bubble.y1 - bubble.y0;

	for (i = 0; i < bubble.nsep; i++) {
		if (y > bubble.y0 + 7 && y < bubble.y1 - 7) {
			if (x == bubble.sep[i])
				return 22;
			if (x == bubble.sep[i] + 1)
				return 74;
		}
	}
	if (y < bubble.y0)
		return 70;
	if (y == bubble.y0 + 1)
		return 104;
	if (y >= bubble.y1)
		return 38;
	return 70 - (32 * (y - bubble.y0)) / h;
}

static void bubble_paint(nsfb_t *nsfb, const nsfb_bbox_t *box)
{
	uint8_t *fb;
	int linelen, x, y;
	int x0 = box->x0 > bubble.wx0 ? box->x0 : bubble.wx0;
	int x1 = box->x1 < bubble.wx1 ? box->x1 : bubble.wx1;
	int y0 = box->y0 > bubble.wy0 ? box->y0 : bubble.wy0;
	int y1 = box->y1 < bubble.wy1 ? box->y1 : bubble.wy1;
	int ww = bubble.wx1 - bubble.wx0;

	if (x1 <= x0 || y1 <= y0 || bubble.under == NULL ||
	    nsfb_get_buffer(nsfb, &fb, &linelen) != 0)
		return;
	for (y = y0; y < y1; y++) {
		uint32_t *dst = (uint32_t *)(fb + y * linelen);
		const uint32_t *und = bubble.under +
			(y - bubble.wy0) * ww - bubble.wx0;
		for (x = x0; x < x1; x++) {
			float c = bubble_cover(x + 0.5f, y + 0.5f);
			uint32_t u = und[x];
			if (c <= 0) {
				dst[x] = u;
			} else {
				int g = bubble_grey(x, y);
				uint32_t o = 0xFF000000;
				int sh;
				for (sh = 0; sh < 24; sh += 8) {
					int uc = (u >> sh) & 0xff;
					int v = uc + (int)((g - uc) * c);
					o |= (uint32_t)v << sh;
				}
				dst[x] = o;
			}
		}
	}
}

/* exported interface documented in webos.h */
void webos_bubble_set(nsfb_t *nsfb, int x0, int y0, int x1, int y1,
		      int ax, bool down, const int *seps, int nsep)
{
	uint8_t *fb;
	int linelen, y, w, h;

	webos_bubble_clear();
	bubble.x0 = x0;
	bubble.y0 = y0;
	bubble.x1 = x1;
	bubble.y1 = y1;
	bubble.ax = ax;
	bubble.down = down;
	bubble.wx0 = x0;
	bubble.wx1 = x1;
	bubble.wy0 = down ? y0 : y0 - BUBBLE_ARROW;
	bubble.wy1 = down ? y1 + BUBBLE_ARROW : y1;
	bubble.nsep = nsep > 8 ? 8 : nsep;
	memcpy(bubble.sep, seps, bubble.nsep * sizeof(int));

	w = bubble.wx1 - bubble.wx0;
	h = bubble.wy1 - bubble.wy0;
	if (nsfb_get_buffer(nsfb, &fb, &linelen) != 0)
		return;
	bubble.under = malloc(w * h * 4);
	if (bubble.under == NULL)
		return;
	for (y = 0; y < h; y++) {
		memcpy(bubble.under + y * w,
		       fb + (bubble.wy0 + y) * linelen + bubble.wx0 * 4,
		       w * 4);
	}
	bubble.on = true;
}

/* exported interface documented in webos.h */
void webos_bubble_clear(void)
{
	bubble.on = false;
	free(bubble.under);
	bubble.under = NULL;
}

/* exported interface documented in webos.h */
int webos_bubble_arrow(void)
{
	return BUBBLE_ARROW;
}

/* exported interface documented in webos.h */
void webos_chrome_paint(nsfb_t *nsfb, const nsfb_bbox_t *box)
{
	nsfb_bbox_t clip = *box;
	int px0, px1;
	int py0 = WEBOS_PILL_Y, py1 = WEBOS_PILL_Y + WEBOS_PILL_H;
	int y;

	if (bubble.on && box->x1 > bubble.wx0 && box->x0 < bubble.wx1 &&
	    box->y1 > bubble.wy0 && box->y0 < bubble.wy1) {
		bubble_paint(nsfb, box);
		return;
	}

	webos_chrome_pill(&px0, &px1);

	if (clip.y0 < 0)
		clip.y0 = 0;
	if (clip.y1 > WEBOS_TOOLBAR_HEIGHT)
		clip.y1 = WEBOS_TOOLBAR_HEIGHT;

	for (y = clip.y0; y < clip.y1; y++) {
		nsfb_colour_t bg = row_colour(y);
		hspan(nsfb, &clip, y, clip.x0, clip.x1, bg);
		if (clip.x1 <= px0 || clip.x0 >= px1)
			continue;

		/* light bevel under the pill, then the pill itself */
		pill_row(nsfb, &clip, y, px0, px1, py0 + 1, py1 + 1,
			 grey(PILL_BEVEL), bg);
		pill_row(nsfb, &clip, y, px0, px1, py0, py1,
			 pill_colour(y), y >= py1 ? grey(PILL_BEVEL) : bg);

		/* page load progress along the bottom of the pill */
		if (chrome_progress >= 0 && y >= py1 - 5 && y < py1 - 2) {
			int x0 = px0 + WEBOS_PILL_H / 2;
			int len = (px1 - px0 - WEBOS_PILL_H) * chrome_progress;
			nsfb_colour_t c = (y == py1 - 5) ?
				rgb(120, 190, 255) : rgb(40, 132, 245);
			hspan(nsfb, &clip, y, x0, x0 + len, c);
		}
	}
}

/* exported interface documented in webos.h */
struct fbtk_bitmap *webos_pressed_image(struct fbtk_bitmap *image)
{
	if (image == &left_arrow)
		return &left_arrow_p;
	if (image == &right_arrow)
		return &right_arrow_p;
	if (image == &reload)
		return &reload_p;
	if (image == &stop_image)
		return &stop_image_p;
	if (image == &history_image)
		return &history_image_p;
	if (image == &osk_image)
		return &osk_image_p;
	if (image == &share_image)
		return &share_image_p;
	if (image == &newcard_image)
		return &newcard_image_p;
	if (image == &bookmarks_image)
		return &bookmarks_image_p;
	if (image == &home_image)
		return &home_image_p;
	return NULL;
}

/* exported interface documented in webos.h */
void webos_chrome_set_width(int width)
{
	chrome_width = width;
}

/* exported interface documented in webos.h */
bool webos_chrome_set_progress(float progress)
{
	if (progress > 1)
		progress = 1;
	if ((int)(progress * 200) == (int)(chrome_progress * 200))
		return false;
	chrome_progress = progress;
	return true;
}

#endif
