/*
 * Copyright 2008, 2014 Vincent Sanders <vince@netsurf-browser.org>
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 *
 * NetSurf is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include <stdint.h>
#include <limits.h>
#include <getopt.h>
#include <assert.h>
#include <string.h>
#include <stdbool.h>
#include <stdlib.h>
#include <unistd.h>
#include <nsutils/time.h>

#include <libnsfb.h>
#include <libnsfb_plot.h>
#include <libnsfb_event.h>
#include <math.h>

#include "utils/utils.h"
#include "utils/nsoption.h"
#include "utils/utf8.h"
#include "utils/filepath.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "netsurf/browser_window.h"
#include "netsurf/keypress.h"
#include "netsurf/clipboard.h"
#include "desktop/browser_history.h"
#include "netsurf/browser.h"
#include "netsurf/plotters.h"
#include "netsurf/window.h"
#include "netsurf/misc.h"
#include "netsurf/netsurf.h"
#include "netsurf/cookie_db.h"
#include "content/fetch.h"
#include "content/backing_store.h"

#include "framebuffer/gui.h"
#include "framebuffer/fbtk.h"
#include "framebuffer/framebuffer.h"
#include "framebuffer/schedule.h"
#include "framebuffer/findfile.h"
#include "framebuffer/image_data.h"
#include "framebuffer/font.h"
#include "framebuffer/clipboard.h"
#include "framebuffer/fetch.h"
#include "framebuffer/bitmap.h"
#include "framebuffer/local_history.h"
#include "framebuffer/webos.h"
extern bool nsweb_popup_close(struct browser_window *bw);
extern bool browser_window_owns_heap(struct browser_window *bw, void *heap);
#include "desktop/searchweb.h"
#include "desktop/global_history.h"
#include "content/urldb.h"
#include "content/handlers/css/css.h"
#include "content/handlers/html/site_js.h"
#include "utils/webos_busy.h"
#include "utils/useragent.h"
#include "content/handlers/html/webos_sel.h"
#include "content/hlcache.h"
#include "content/textsearch.h"
#include "netsurf/form.h"
#include "desktop/search.h"
#include "netsurf/content.h"
#include <sys/stat.h>
#include <stdio.h>


#ifdef __webos__
#define NSFB_TOOLBAR_DEFAULT_LAYOUT "blfsrutk"
#else
#define NSFB_TOOLBAR_DEFAULT_LAYOUT "blfsrutc"
#endif

fbtk_widget_t *fbtk;

static bool fb_complete = false;

struct gui_window *input_window = NULL;
struct gui_window *search_current_window;
struct gui_window *window_list = NULL;

/* private data for browser user widget */
struct browser_widget_s {
	struct browser_window *bw; /**< The browser window connected to this gui window */
	int scrollx, scrolly; /**< scroll offsets. */
	int lift; /**< how far the view is moved up, clear of the keyboard */

	/* Pending window redraw state. */
	bool redraw_required; /**< flag indicating the foreground loop
			       * needs to redraw the browser widget.
			       */
	bbox_t redraw_box; /**< Area requiring redraw. */
	bool pan_required; /**< flag indicating the foreground loop
			    * needs to pan the window.
			    */
	int panx, pany; /**< Panning required. */
};

static struct gui_drag {
	enum state {
		GUI_DRAG_NONE,
		GUI_DRAG_PRESSED,
		GUI_DRAG_DRAG
	} state;
	int button;
	int x;
	int y;
	bool grabbed_pointer;
} gui_drag;


/**
 * Cause an abnormal program termination.
 *
 * \note This never returns and is intended to terminate without any cleanup.
 *
 * \param error The message to display to the user.
 */
static void die(const char *error)
{
	fprintf(stderr, "%s\n", error);
	exit(1);
}


/**
 * Warn the user of an event.
 *
 * \param[in] warning A warning looked up in the message translation table
 * \param[in] detail Additional text to be displayed or NULL.
 * \return NSERROR_OK on success or error code if there was a
 *           faliure displaying the message to the user.
 */
static nserror fb_warn_user(const char *warning, const char *detail)
{
	NSLOG(netsurf, INFO, "%s %s", warning, detail);
	return NSERROR_OK;
}

/* queue a redraw operation, co-ordinates are relative to the window */
static void
fb_queue_redraw(struct fbtk_widget_s *widget, int x0, int y0, int x1, int y1)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(widget);

	bwidget->redraw_box.x0 = min(bwidget->redraw_box.x0, x0);
	bwidget->redraw_box.y0 = min(bwidget->redraw_box.y0, y0);
	bwidget->redraw_box.x1 = max(bwidget->redraw_box.x1, x1);
	bwidget->redraw_box.y1 = max(bwidget->redraw_box.y1, y1);

	if (fbtk_clip_to_widget(widget, &bwidget->redraw_box)) {
		bwidget->redraw_required = true;
		fbtk_request_redraw(widget);
	} else {
		bwidget->redraw_box.y0 = bwidget->redraw_box.x0 = INT_MAX;
		bwidget->redraw_box.y1 = bwidget->redraw_box.x1 = -(INT_MAX);
		bwidget->redraw_required = false;
	}
}

#ifdef __webos__
#define SCROLL_REST_MS 110
extern void html_webos_scrolled(struct hlcache_handle *h, int x, int y, int w,
		int ht);

static void gui_window_remove_caret_cb(fbtk_widget_t *widget);

/* the page has not moved for a moment: its fixed parts follow and it is told */
static void webos_scroll_rest(void *p)
{
	struct gui_window *gw = p;
	struct browser_widget_s *bwidget = fbtk_get_userpw(gw->browser);
	float sc = browser_window_get_scale(gw->bw);

	if (bwidget->pan_required) {
		framebuffer_schedule(SCROLL_REST_MS, webos_scroll_rest, gw);
		return;
	}
	if (browser_window_get_content(gw->bw) != NULL && sc > 0) {
		extern int html_webos_caret_dx, html_webos_caret_dy;
		int cx, cy, ch;

		/* (only it sets them, and not on every way through) */
		html_webos_caret_dx = html_webos_caret_dy = 0;
		html_webos_scrolled(browser_window_get_content(gw->bw),
				bwidget->scrollx / sc, bwidget->scrolly / sc,
				fbtk_get_width(gw->browser) / sc,
				fbtk_get_height(gw->browser) / sc);
		if ((html_webos_caret_dx != 0 || html_webos_caret_dy != 0) &&
		    fbtk_get_caret(gw->browser, &cx, &cy, &ch)) {
			/* the field moved with its fixed box: its caret too */
			cx += html_webos_caret_dx * sc;
			cy += html_webos_caret_dy * sc;
			html_webos_caret_dx = html_webos_caret_dy = 0;
			fbtk_set_caret(gw->browser, true, cx, cy, ch,
					gui_window_remove_caret_cb);
			fb_queue_redraw(gw->browser,
				cx - bwidget->scrollx,
				cy - bwidget->scrolly - bwidget->lift,
				cx + 1 - bwidget->scrollx,
				cy + ch - bwidget->scrolly - bwidget->lift);
		}
	}
}
#endif

/* queue a window scroll */
static void
widget_scroll_y(struct gui_window *gw, int y, bool abs)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(gw->browser);
	int content_width, content_height;
	int height;

	NSLOG(netsurf, DEEPDEBUG, "window scroll");
	if (abs) {
		bwidget->pany = y - bwidget->scrolly;
	} else {
		bwidget->pany += y;
	}

	browser_window_get_extents(gw->bw, true,
			&content_width, &content_height);

	height = fbtk_get_height(gw->browser);

	/* do not pan off the bottom of the content */
	if ((bwidget->scrolly + bwidget->pany) > (content_height - height))
		bwidget->pany = (content_height - height) - bwidget->scrolly;

	/* dont pan off the top (last: a page shorter than the view stays
	 * at the top) */
	if ((bwidget->scrolly + bwidget->pany) < 0)
		bwidget->pany = -bwidget->scrolly;

	if (bwidget->pany == 0)
		return;

	bwidget->pan_required = true;

	fbtk_request_redraw(gw->browser);
#ifdef __webos__
	framebuffer_schedule(SCROLL_REST_MS, webos_scroll_rest, gw);
#endif

	fbtk_set_scroll_position(gw->vscroll, bwidget->scrolly + bwidget->pany);
}

/* queue a window scroll */
static void
widget_scroll_x(struct gui_window *gw, int x, bool abs)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(gw->browser);
	int content_width, content_height;
	int width;

	if (abs) {
		bwidget->panx = x - bwidget->scrollx;
	} else {
		bwidget->panx += x;
	}

	browser_window_get_extents(gw->bw, true,
			&content_width, &content_height);

	width = fbtk_get_width(gw->browser);

	/* do not pan off the right of the content */
	if ((bwidget->scrollx + bwidget->panx) > (content_width - width))
		bwidget->panx = (content_width - width) - bwidget->scrollx;

	/* dont pan off the left (last: a page narrower than the view stays
	 * at the left) */
	if ((bwidget->scrollx + bwidget->panx) < 0)
		bwidget->panx = - bwidget->scrollx;

	if (bwidget->panx == 0)
		return;

	bwidget->pan_required = true;

	fbtk_request_redraw(gw->browser);
#ifdef __webos__
	framebuffer_schedule(SCROLL_REST_MS, webos_scroll_rest, gw);
#endif

	fbtk_set_scroll_position(gw->hscroll, bwidget->scrollx + bwidget->panx);
}

static void
fb_pan(fbtk_widget_t *widget,
       struct browser_widget_s *bwidget,
       struct browser_window *bw)
{
	int x;
	int y;
	int width;
	int height;
	nsfb_bbox_t srcbox;
	nsfb_bbox_t dstbox;

	nsfb_t *nsfb = fbtk_get_nsfb(widget);

	height = fbtk_get_height(widget);
	width = fbtk_get_width(widget);

	NSLOG(netsurf, DEEPDEBUG, "panning %d, %d",
			bwidget->panx, bwidget->pany);

	x = fbtk_get_absx(widget);
	y = fbtk_get_absy(widget);

	/* if the pan exceeds the viewport size just redraw the whole area */
	if (bwidget->pany >= height || bwidget->pany <= -height ||
	    bwidget->panx >= width || bwidget->panx <= -width) {

		bwidget->scrolly += bwidget->pany;
		bwidget->scrollx += bwidget->panx;
		fb_queue_redraw(widget, 0, 0, width, height);

		/* ensure we don't try to scroll again */
		bwidget->panx = 0;
		bwidget->pany = 0;
		bwidget->pan_required = false;
		return;
	}

	if (bwidget->pany < 0) {
		/* pan up by less then viewport height */
		srcbox.x0 = x;
		srcbox.y0 = y;
		srcbox.x1 = srcbox.x0 + width;
		srcbox.y1 = srcbox.y0 + height + bwidget->pany;

		dstbox.x0 = x;
		dstbox.y0 = y - bwidget->pany;
		dstbox.x1 = dstbox.x0 + width;
		dstbox.y1 = dstbox.y0 + height + bwidget->pany;

		/* move part that remains visible up */
		nsfb_plot_copy(nsfb, &srcbox, nsfb, &dstbox);

		/* redraw newly exposed area */
		bwidget->scrolly += bwidget->pany;
		fb_queue_redraw(widget, 0, 0, width, - bwidget->pany);

	} else if (bwidget->pany > 0) {
		/* pan down by less then viewport height */
		srcbox.x0 = x;
		srcbox.y0 = y + bwidget->pany;
		srcbox.x1 = srcbox.x0 + width;
		srcbox.y1 = srcbox.y0 + height - bwidget->pany;

		dstbox.x0 = x;
		dstbox.y0 = y;
		dstbox.x1 = dstbox.x0 + width;
		dstbox.y1 = dstbox.y0 + height - bwidget->pany;

		/* move part that remains visible down */
		nsfb_plot_copy(nsfb, &srcbox, nsfb, &dstbox);

		/* redraw newly exposed area */
		bwidget->scrolly += bwidget->pany;
		fb_queue_redraw(widget, 0, height - bwidget->pany,
				width, height);
	}

	if (bwidget->panx < 0) {
		/* pan left by less then viewport width */
		srcbox.x0 = x;
		srcbox.y0 = y;
		srcbox.x1 = srcbox.x0 + width + bwidget->panx;
		srcbox.y1 = srcbox.y0 + height;

		dstbox.x0 = x - bwidget->panx;
		dstbox.y0 = y;
		dstbox.x1 = dstbox.x0 + width + bwidget->panx;
		dstbox.y1 = dstbox.y0 + height;

		/* move part that remains visible left */
		nsfb_plot_copy(nsfb, &srcbox, nsfb, &dstbox);

		/* redraw newly exposed area */
		bwidget->scrollx += bwidget->panx;
		fb_queue_redraw(widget, 0, 0, -bwidget->panx, height);

	} else if (bwidget->panx > 0) {
		/* pan right by less then viewport width */
		srcbox.x0 = x + bwidget->panx;
		srcbox.y0 = y;
		srcbox.x1 = srcbox.x0 + width - bwidget->panx;
		srcbox.y1 = srcbox.y0 + height;

		dstbox.x0 = x;
		dstbox.y0 = y;
		dstbox.x1 = dstbox.x0 + width - bwidget->panx;
		dstbox.y1 = dstbox.y0 + height;

		/* move part that remains visible right */
		nsfb_plot_copy(nsfb, &srcbox, nsfb, &dstbox);

		/* redraw newly exposed area */
		bwidget->scrollx += bwidget->panx;
		fb_queue_redraw(widget, width - bwidget->panx, 0,
				width, height);
	}

	bwidget->pan_required = false;
	bwidget->panx = 0;
	bwidget->pany = 0;
}

static void
fb_redraw(fbtk_widget_t *widget,
	  struct browser_widget_s *bwidget,
	  struct browser_window *bw)
{
	int x;
	int y;
	int caret_x, caret_y, caret_h;
	struct rect clip;
	struct redraw_context ctx = {
		.interactive = true,
		.background_images = true,
		.plot = &fb_plotters
	};
	nsfb_t *nsfb = fbtk_get_nsfb(widget);

	x = fbtk_get_absx(widget);
	y = fbtk_get_absy(widget);

	/* adjust clipping co-ordinates according to window location */
	bwidget->redraw_box.y0 += y;
	bwidget->redraw_box.y1 += y;
	bwidget->redraw_box.x0 += x;
	bwidget->redraw_box.x1 += x;

	nsfb_claim(nsfb, &bwidget->redraw_box);

	/* redraw bounding box is relative to window */
	clip.x0 = bwidget->redraw_box.x0;
	clip.y0 = bwidget->redraw_box.y0;
	clip.x1 = bwidget->redraw_box.x1;
	clip.y1 = bwidget->redraw_box.y1;

#ifdef __webos__
	if (!browser_window_has_content(bw)) {
		/* nothing to show yet (starting up): the Home page's colour,
		 * not a white flash before it */
		nsfb_plot_rectangle_fill(nsfb, &bwidget->redraw_box,
					 0xFF161414);
	} else
#endif
	browser_window_redraw(bw,
			x - bwidget->scrollx,
			y - bwidget->scrolly - bwidget->lift,
			&clip, &ctx);

	if (fbtk_get_caret(widget, &caret_x, &caret_y, &caret_h)) {
		/* This widget has caret, so render it */
		nsfb_bbox_t line;
		nsfb_plot_pen_t pen;

		line.x0 = x - bwidget->scrollx + caret_x;
		line.y0 = y - bwidget->scrolly - bwidget->lift + caret_y;
		line.x1 = x - bwidget->scrollx + caret_x;
		line.y1 = line.y0 + caret_h;

		pen.stroke_type = NFSB_PLOT_OPTYPE_SOLID;
		pen.stroke_width = 1;
		pen.stroke_colour = 0xFF000000;
#ifdef __webos__
		{
			extern colour html_webos_caret_colour;
			pen.stroke_colour |= html_webos_caret_colour;
		}
#endif

		nsfb_plot_line(nsfb, &line, &pen);
	}

	nsfb_update(fbtk_get_nsfb(widget), &bwidget->redraw_box);

	bwidget->redraw_box.y0 = bwidget->redraw_box.x0 = INT_MAX;
	bwidget->redraw_box.y1 = bwidget->redraw_box.x1 = INT_MIN;
	bwidget->redraw_required = false;
}

#ifdef __webos__
/*
 * Scroll indicator, as in the stock browser: while the page is scrolled
 * by touch, a thin dark bar at the right edge (and the bottom edge, for a
 * wide page) shows where the view is, then fades away.  The pixels under
 * the bars are kept and put back before the page moves or is drawn, so
 * the bars never get copied along with the page.
 */
#define SBI_W 5                /* bar thickness */
#define SBI_MARGIN 3           /* gap to the edges */
#define SBI_MIN 36             /* shortest bar */
#define SBI_ALPHA 0.5f         /* opacity when fully shown */
#define SBI_HOLD 500           /* ms shown after the last scroll */
#define SBI_TICK 33            /* ms between fade steps */
#define SBI_STEPS 6

static struct {
	struct gui_window *gw;
	float alpha;               /* 0: hidden */
	int n;                     /* bars on screen now */
	nsfb_bbox_t r[2];          /* where, absolute */
	uint32_t *under[2];        /* the pixels they cover */
	int cap[2];
} sbi;

/* whether a place where pixels were kept is still on the screen: it changes
 * size when the tablet is turned, and writing past its end destroys the heap */
static bool kept_fits(nsfb_t *nsfb, const nsfb_bbox_t *r)
{
	int w = 0, h = 0;

	nsfb_get_geometry(nsfb, &w, &h, NULL);
	if (r->x0 >= 0 && r->y0 >= 0 && r->x1 <= w && r->y1 <= h)
		return true;
	fprintf(stderr, "kept pixels %d,%d-%d,%d are off the %dx%d screen\n",
		r->x0, r->y0, r->x1, r->y1, w, h);
	return false;
}

static bool sbi_buffer(nsfb_t *nsfb, uint8_t **fb, int *linelen)
{
	enum nsfb_format_e fmt;

	nsfb_get_geometry(nsfb, NULL, NULL, &fmt);
	if (fmt != NSFB_FMT_XBGR8888 && fmt != NSFB_FMT_ABGR8888 &&
	    fmt != NSFB_FMT_XRGB8888 && fmt != NSFB_FMT_ARGB8888)
		return false;
	return nsfb_get_buffer(nsfb, fb, linelen) == 0;
}

/* take the bars off the screen */
static void sbi_restore(void)
{
	nsfb_t *nsfb;
	uint8_t *fb;
	int ll, i, y, w;

	if (sbi.n == 0 || sbi.gw == NULL) {
		sbi.n = 0;
		return;
	}
	nsfb = fbtk_get_nsfb(sbi.gw->browser);
	if (sbi_buffer(nsfb, &fb, &ll)) {
		for (i = 0; i < sbi.n; i++) {
			nsfb_bbox_t *r = &sbi.r[i];
			if (!kept_fits(nsfb, r))
				continue;
			w = r->x1 - r->x0;
			nsfb_claim(nsfb, r);
			for (y = r->y0; y < r->y1; y++)
				memcpy((uint32_t *)(fb + y * ll) + r->x0,
				       sbi.under[i] + (y - r->y0) * w, w * 4);
			nsfb_update(nsfb, r);
		}
	}
	sbi.n = 0;
}

/* blend one rounded bar into r, keeping what was there */
static void sbi_bar(nsfb_t *nsfb, uint8_t *fb, int ll, int i, nsfb_bbox_t r)
{
	int w = r.x1 - r.x0, h = r.y1 - r.y0;
	float rad = SBI_W / 2.0f;
	int x, y;

	if (w <= 0 || h <= 0)
		return;
	if (sbi.cap[i] < w * h) {
		uint32_t *n = realloc(sbi.under[i], w * h * 4);
		if (n == NULL)
			return;
		sbi.under[i] = n;
		sbi.cap[i] = w * h;
	}
	nsfb_claim(nsfb, &r);
	for (y = 0; y < h; y++) {
		uint32_t *row = (uint32_t *)(fb + (r.y0 + y) * ll) + r.x0;
		memcpy(sbi.under[i] + y * w, row, w * 4);
		for (x = 0; x < w; x++) {
			/* distance outside the capsule, for soft edges */
			float px = x + 0.5f, py = y + 0.5f, d, cov, a;
			float cx = w > h ? (px < rad ? rad : px > w - rad ?
					     w - rad : px) : w / 2.0f;
			float cy = w > h ? h / 2.0f : (py < rad ? rad :
					    py > h - rad ? h - rad : py);
			uint32_t p = row[x];
			int k;
			d = sqrtf((px - cx) * (px - cx) + (py - cy) * (py - cy));
			cov = rad + 0.5f - d;
			if (cov <= 0)
				continue;
			if (cov > 1)
				cov = 1;
			a = cov * SBI_ALPHA * sbi.alpha;
			/* dark grey over the page: the same for any channel
			 * order */
			for (k = 0; k < 24; k += 8) {
				int c = (p >> k) & 0xff;
				c = (int)(c * (1 - a) + 0x30 * a + 0.5f);
				p = (p & ~(0xffu << k)) | ((uint32_t)c << k);
			}
			row[x] = p;
		}
	}
	nsfb_update(nsfb, &r);
	sbi.r[sbi.n++] = r;
}

/* draw the bars for the current scroll position */
static void sbi_draw(void)
{
	struct gui_window *gw = sbi.gw;
	struct browser_widget_s *bw;
	nsfb_t *nsfb;
	uint8_t *fb;
	int ll, cw, ch, ax, ay, w, h, len, track, pos, sy, sx;

	if (sbi.n != 0)
		sbi_restore();
	if (gw == NULL || sbi.alpha <= 0)
		return;
	nsfb = fbtk_get_nsfb(gw->browser);
	if (!sbi_buffer(nsfb, &fb, &ll))
		return;
	bw = fbtk_get_userpw(gw->browser);
	if (bw == NULL ||
	    browser_window_get_extents(gw->bw, true, &cw, &ch) != NSERROR_OK)
		return;
	ax = fbtk_get_absx(gw->browser);
	ay = fbtk_get_absy(gw->browser);
	w = fbtk_get_width(gw->browser);
	h = fbtk_get_height(gw->browser);
	sy = bw->scrolly;
	sx = bw->scrollx;

	if (ch > h + 1) {
		nsfb_bbox_t r;
		track = h - 2 * SBI_MARGIN - (cw > w + 1 ? SBI_W + SBI_MARGIN : 0);
		len = (int)((long long)track * h / ch);
		if (len < SBI_MIN)
			len = SBI_MIN;
		if (len > track)
			len = track;
		pos = (int)((long long)(track - len) * sy / (ch - h));
		if (pos < 0)
			pos = 0;
		if (pos > track - len)
			pos = track - len;
		r.x0 = ax + w - SBI_MARGIN - SBI_W;
		r.x1 = r.x0 + SBI_W;
		r.y0 = ay + SBI_MARGIN + pos;
		r.y1 = r.y0 + len;
		sbi_bar(nsfb, fb, ll, sbi.n, r);
	}
	if (cw > w + 1) {
		nsfb_bbox_t r;
		track = w - 2 * SBI_MARGIN - (ch > h + 1 ? SBI_W + SBI_MARGIN : 0);
		len = (int)((long long)track * w / cw);
		if (len < SBI_MIN)
			len = SBI_MIN;
		if (len > track)
			len = track;
		pos = (int)((long long)(track - len) * sx / (cw - w));
		if (pos < 0)
			pos = 0;
		if (pos > track - len)
			pos = track - len;
		r.y0 = ay + h - SBI_MARGIN - SBI_W;
		r.y1 = r.y0 + SBI_W;
		r.x0 = ax + SBI_MARGIN + pos;
		r.x1 = r.x0 + len;
		sbi_bar(nsfb, fb, ll, sbi.n, r);
	}
}

static void sbi_fade(void *p)
{
	(void)p;
	sbi.alpha -= 1.0f / SBI_STEPS;
	if (sbi.alpha <= 0.01f) {
		sbi.alpha = 0;
		sbi_restore();
		return;
	}
	sbi_draw();
	framebuffer_schedule(SBI_TICK, sbi_fade, NULL);
}

static void sbi_start_fade(void *p)
{
	(void)p;
	framebuffer_schedule(SBI_TICK, sbi_fade, NULL);
}

/* the page was scrolled by touch: show the bars (drawn with the page) */
static void sbi_poke(struct gui_window *gw)
{
	if (sbi.gw != gw) {
		sbi_restore();
		sbi.gw = gw;
	}
	sbi.alpha = 1;
	framebuffer_schedule(-1, sbi_fade, NULL);
	framebuffer_schedule(SBI_HOLD, sbi_start_fade, NULL);
	{
		/* a pending pan redraws the page and the bars with it; with
		 * nothing to move (a drag past the top or bottom) only the
		 * bars are drawn: asking for a redraw here would repaint the
		 * whole page on every touch move */
		struct browser_widget_s *bw = fbtk_get_userpw(gw->browser);
		if (bw != NULL && bw->pan_required)
			fbtk_request_redraw(gw->browser);
		else
			sbi_draw();
	}
}

/*
 * Tap highlight: what is under the finger (a link, a button) is shaded from
 * just after it is touched until shortly after the tap was dealt with, so a
 * tap is seen to land even while the page is busy.  As with the scroll
 * indicators the pixels beneath are kept and put back.
 */
#define TAPHL_DELAY 70		/* ms down before it shows: not for scrolls */
#define TAPHL_HOLD 180		/* ms it stays after the tap */

static struct {
	struct gui_window *gw;
	struct rect page;	/* where, in page pixels */
	bool on;		/* wanted */
	bool drawn;
	nsfb_bbox_t r;		/* on screen, absolute */
	uint32_t *under;
	int cap;
} taphl;

static void taphl_restore(void)
{
	nsfb_t *nsfb;
	uint8_t *fb;
	int ll, y, w;
	bool bars = sbi.n != 0;

	if (!taphl.drawn || taphl.gw == NULL)
		return;
	if (bars)
		sbi_restore();
	taphl.drawn = false;
	nsfb = fbtk_get_nsfb(taphl.gw->browser);
	if (kept_fits(nsfb, &taphl.r) && sbi_buffer(nsfb, &fb, &ll)) {
		w = taphl.r.x1 - taphl.r.x0;
		nsfb_claim(nsfb, &taphl.r);
		for (y = taphl.r.y0; y < taphl.r.y1; y++)
			memcpy((uint32_t *)(fb + y * ll) + taphl.r.x0,
			       taphl.under + (y - taphl.r.y0) * w, w * 4);
		nsfb_update(nsfb, &taphl.r);
	}
	if (bars)
		sbi_draw();
}

static void taphl_draw(void)
{
	struct gui_window *gw = taphl.gw;
	struct browser_widget_s *bw;
	nsfb_t *nsfb;
	uint8_t *fb;
	int ll, x, y, w, h, ax, ay, vw, vh, k;
	unsigned long sum = 0;
	nsfb_bbox_t r;
	bool bars = sbi.n != 0, dark;

	if (gw == NULL || !taphl.on || taphl.drawn || gw != window_list)
		return;
	bw = fbtk_get_userpw(gw->browser);
	nsfb = fbtk_get_nsfb(gw->browser);
	if (bw == NULL || !sbi_buffer(nsfb, &fb, &ll))
		return;
	ax = fbtk_get_absx(gw->browser);
	ay = fbtk_get_absy(gw->browser);
	vw = fbtk_get_width(gw->browser);
	vh = fbtk_get_height(gw->browser);
	r.x0 = ax + max(0, taphl.page.x0 - bw->scrollx);
	r.y0 = ay + max(0, taphl.page.y0 - bw->scrolly - bw->lift);
	r.x1 = ax + min(vw, taphl.page.x1 - bw->scrollx);
	r.y1 = ay + min(vh, taphl.page.y1 - bw->scrolly - bw->lift);
	w = r.x1 - r.x0;
	h = r.y1 - r.y0;
	/* (most of the page is no button) */
	if (w <= 0 || h <= 0 || (long) w * h > (long) vw * vh * 2 / 5)
		return;
	if (taphl.cap < w * h) {
		uint32_t *n = realloc(taphl.under, w * h * 4);
		if (n == NULL)
			return;
		taphl.under = n;
		taphl.cap = w * h;
	}
	if (bars)
		sbi_restore();
	nsfb_claim(nsfb, &r);
	for (y = 0; y < h; y++) {
		uint32_t *row = (uint32_t *)(fb + (r.y0 + y) * ll) + r.x0;
		memcpy(taphl.under + y * w, row, w * 4);
		for (x = 0; x < w; x += 4)
			sum += (row[x] >> 8) & 0xff;	/* (green) */
	}
	/* darker on a light page, lighter on a dark one */
	dark = sum / (h * ((w + 3) / 4)) < 100;
	for (y = 0; y < h; y++) {
		uint32_t *row = (uint32_t *)(fb + (r.y0 + y) * ll) + r.x0;
		int cy = min(y, h - 1 - y), in = cy < 4 ? 4 - cy : 0;
		if (in > w / 2)
			in = 0;
		for (x = in > 1 ? in - 1 : 0; x < w - (in > 1 ? in - 1 : 0);
				x++) {
			uint32_t p = row[x];
			for (k = 0; k < 24; k += 8) {
				int c = (p >> k) & 0xff;
				c = dark ? c + (255 - c) * 5 / 16 : c * 12 / 16;
				p = (p & ~(0xffu << k)) | ((uint32_t) c << k);
			}
			row[x] = p;
		}
	}
	nsfb_update(nsfb, &r);
	taphl.r = r;
	taphl.drawn = true;
	if (bars)
		sbi_draw();
}

/* draw it and put it on the screen now: the tap that follows may keep the
 * page busy for seconds */
static void taphl_show(void *p)
{
	extern void nsfb_webos_flush(nsfb_t *nsfb);
	(void) p;
	taphl_draw();
	if (taphl.drawn)
		nsfb_webos_flush(fbtk_get_nsfb(taphl.gw->browser));
}

static void taphl_off(void *p)
{
	(void) p;
	framebuffer_schedule(-1, taphl_show, NULL);
	taphl_restore();
	taphl.on = false;
}

/* a finger came down at (x, y) of the page */
static void taphl_down(struct gui_window *gw, int x, int y)
{
	framebuffer_schedule(-1, taphl_off, NULL);
	taphl_off(NULL);
	taphl.gw = gw;
	taphl.on = browser_window_webos_tap_rect(gw->bw, x, y, &taphl.page);
	if (taphl.on)
		framebuffer_schedule(TAPHL_DELAY, taphl_show, NULL);
}

/* the finger was lifted: a tap */
static void taphl_tap(void)
{
	if (!taphl.on)
		return;
	framebuffer_schedule(-1, taphl_show, NULL);
	taphl_show(NULL);
	framebuffer_schedule(TAPHL_HOLD, taphl_off, NULL);
}

/* off at once (a pinch, a new page, the window going) */
static void sbi_hide(void)
{
	framebuffer_schedule(-1, sbi_fade, NULL);
	framebuffer_schedule(-1, sbi_start_fade, NULL);
	sbi_restore();
	sbi.alpha = 0;
}

/*
 * Selection handles, as in the webOS browser: after a tap and hold selects
 * a word, an arrow under each end of the selection can be dragged to
 * change it.  They are blended onto the screen like the scroll bars, the
 * pixels under them kept and put back before the page moves or is drawn.
 */
#define SELH_W 22              /* arrow width */
#define SELH_H 16              /* arrow height, under the text line */
#define SELH_HIT 34            /* touch radius around an arrow */
#define SELH_COLOUR 0x1E6FD9   /* 0xRRGGBB */

static struct {
	struct gui_window *gw;
	bool on;
	int drag;                  /* end being dragged: -1 none, 0, 1 */
	int gdx, gdy;              /* finger offset from the end's point */
	int n;
	nsfb_bbox_t r[2];
	uint32_t *under[2];
	int cap[2];
	int px[2], py[2], ph[2];   /* ends, widget relative (x, top, h) */
} selh;

static bool selh_bgr;           /* the screen is XBGR (red lowest) */

static struct content *selh_content(struct gui_window *gw)
{
	struct hlcache_handle *h;

	if (gw == NULL || gw->bw == NULL)
		return NULL;
	h = browser_window_get_content(gw->bw);
	if (h == NULL || content_get_type(h) != CONTENT_HTML)
		return NULL;
	return hlcache_handle_get_content(h);
}

/* the selection's ends in widget co-ordinates */
static bool selh_ends(struct gui_window *gw)
{
	struct browser_widget_s *bw = fbtk_get_userpw(gw->browser);
	struct content *c = selh_content(gw);
	float sc;
	int sx, sy, sh, ex, ey, eh;

	if (c == NULL || bw == NULL ||
	    !html_webos_selection_ends(c, &sx, &sy, &sh, &ex, &ey, &eh))
		return false;
	sc = browser_window_get_scale(gw->bw);
	selh.px[0] = (int)(sx * sc) - bw->scrollx;
	selh.py[0] = (int)(sy * sc) - bw->scrolly - bw->lift;
	selh.ph[0] = (int)(sh * sc);
	selh.px[1] = (int)(ex * sc) - bw->scrollx;
	selh.py[1] = (int)(ey * sc) - bw->scrolly - bw->lift;
	selh.ph[1] = (int)(eh * sc);
	return true;
}

static void selh_restore(void)
{
	nsfb_t *nsfb;
	uint8_t *fb;
	int ll, i, y, w;

	if (selh.n == 0 || selh.gw == NULL) {
		selh.n = 0;
		return;
	}
	nsfb = fbtk_get_nsfb(selh.gw->browser);
	if (sbi_buffer(nsfb, &fb, &ll)) {
		for (i = selh.n - 1; i >= 0; i--) {
			nsfb_bbox_t *r = &selh.r[i];
			if (!kept_fits(nsfb, r))
				continue;
			w = r->x1 - r->x0;
			nsfb_claim(nsfb, r);
			for (y = r->y0; y < r->y1; y++)
				memcpy((uint32_t *)(void *)(fb + y * ll) + r->x0,
				       selh.under[i] + (y - r->y0) * w, w * 4);
			nsfb_update(nsfb, r);
		}
	}
	selh.n = 0;
}

/* one arrow: a thin bar along the text line and an arrow head under it,
 * pointing up at the end of the selection; (cx, top) absolute */
static void selh_arrow(nsfb_t *nsfb, uint8_t *fb, int ll, int cx, int top,
		int h, const nsfb_bbox_t *area)
{
	nsfb_bbox_t r;
	int i = selh.n, w, hh, x, y;
	int bottom = top + h;

	r.x0 = cx - SELH_W / 2 - 1;
	r.x1 = cx + SELH_W / 2 + 2;
	r.y0 = top;
	r.y1 = bottom + SELH_H + 1;
	if (r.x0 < area->x0) r.x0 = area->x0;
	if (r.y0 < area->y0) r.y0 = area->y0;
	if (r.x1 > area->x1) r.x1 = area->x1;
	if (r.y1 > area->y1) r.y1 = area->y1;
	w = r.x1 - r.x0;
	hh = r.y1 - r.y0;
	if (w <= 0 || hh <= 0)
		return;
	if (selh.cap[i] < w * hh) {
		uint32_t *n = realloc(selh.under[i], w * hh * 4);
		if (n == NULL)
			return;
		selh.under[i] = n;
		selh.cap[i] = w * hh;
	}
	nsfb_claim(nsfb, &r);
	for (y = r.y0; y < r.y1; y++) {
		uint32_t *row = (uint32_t *)(void *)(fb + y * ll);
		memcpy(selh.under[i] + (y - r.y0) * w, row + r.x0, w * 4);
		for (x = r.x0; x < r.x1; x++) {
			float px = x + 0.5f - cx, cov = 0;
			uint32_t p = row[x];
			int k;
			if (y < bottom) {
				/* the bar, 2 px */
				cov = 1.5f - fabsf(px);
			} else {
				/* the head: wide at the bottom */
				float hw = (y + 1 - bottom) * (SELH_W / 2.0f) /
					SELH_H;
				cov = hw + 0.5f - fabsf(px);
			}
			if (cov <= 0)
				continue;
			if (cov > 1)
				cov = 1;
			for (k = 0; k < 24; k += 8) {
				/* SELH_COLOUR is 0xRRGGBB; the screen XRGB
				 * (red high) or XBGR (red low) */
				int c = (p >> k) & 0xff;
				int t = (SELH_COLOUR >> (selh_bgr ? 16 - k : k))
					& 0xff;
				c = (int)(c * (1 - cov) + t * cov + 0.5f);
				p = (p & ~(0xffu << k)) | ((uint32_t)c << k);
			}
			row[x] = p;
		}
	}
	nsfb_update(nsfb, &r);
	selh.r[i] = r;
	selh.n++;
}

static void selh_draw(void)
{
	struct gui_window *gw = selh.gw;
	nsfb_t *nsfb;
	nsfb_bbox_t area;
	uint8_t *fb;
	int ll, ax, ay, i;

	if (selh.n != 0)
		selh_restore();
	if (!selh.on || gw == NULL)
		return;
	if (!selh_ends(gw)) {
		selh.on = false;
		return;
	}
	nsfb = fbtk_get_nsfb(gw->browser);
	if (!sbi_buffer(nsfb, &fb, &ll))
		return;
	{
		enum nsfb_format_e fmt;
		nsfb_get_geometry(nsfb, NULL, NULL, &fmt);
		selh_bgr = (fmt == NSFB_FMT_XBGR8888 ||
			    fmt == NSFB_FMT_ABGR8888);
	}
	ax = fbtk_get_absx(gw->browser);
	ay = fbtk_get_absy(gw->browser);
	area.x0 = ax;
	area.y0 = ay;
	area.x1 = ax + fbtk_get_width(gw->browser);
	area.y1 = ay + fbtk_get_height(gw->browser);
	for (i = 0; i < 2; i++)
		selh_arrow(nsfb, fb, ll, ax + selh.px[i], ay + selh.py[i],
			   selh.ph[i], &area);
}

/* selection and arrows gone */
static void selh_clear(bool clear_selection)
{
	struct gui_window *gw = selh.gw;

	selh_restore();
	selh.on = false;
	selh.drag = -1;
	if (clear_selection && gw != NULL)
		browser_window_key_press(gw->bw, NS_KEY_CLEAR_SELECTION);
}

/* the end of the selection whose arrow is under the finger (widget
 * co-ordinates), or -1 */
static int selh_hit(struct gui_window *gw, int x, int y)
{
	int i, best = -1, bd = SELH_HIT * SELH_HIT + 1;

	if (!selh.on || selh.gw != gw || !selh_ends(gw))
		return -1;
	for (i = 0; i < 2; i++) {
		int hx = selh.px[i];
		int hy = selh.py[i] + selh.ph[i] + SELH_H / 2;
		int d = (x - hx) * (x - hx) + (y - hy) * (y - hy);
		if (d < bd) {
			bd = d;
			best = i;
		}
	}
	return best;
}

/* the arrow of end `which` is under the finger at (x, y): move that end */
static void selh_move(struct gui_window *gw, int x, int y)
{
	struct browser_widget_s *bw = fbtk_get_userpw(gw->browser);
	struct content *c = selh_content(gw);
	float sc = browser_window_get_scale(gw->bw);
	int dx, dy;

	if (c == NULL || bw == NULL || selh.drag < 0)
		return;
	dx = (int)((x - selh.gdx + bw->scrollx) / sc);
	dy = (int)((y - selh.gdy + bw->scrolly + bw->lift) / sc);
	selh.drag = html_webos_selection_move(c, selh.drag, dx, dy);
}

/** a pinch preview owns the page area; see pinch_start */
static bool webos_pinching = false;
static void selmenu_page_redrawn(void);
static bool selmenu_take_url_paste(void);
#endif

static int
fb_browser_window_redraw(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;
	struct browser_widget_s *bwidget;

	bwidget = fbtk_get_userpw(widget);
	if (bwidget == NULL) {
		NSLOG(netsurf, INFO,
		      "browser widget from widget %p was null", widget);
		return -1;
	}

#ifdef __webos__
	if (webos_pinching)
		return 0;
	/* the scroll bars come off before the page moves or is drawn */
	if (sbi.n != 0 && sbi.gw == gw)
		sbi_restore();
	if (selh.n != 0 && selh.gw == gw)
		selh_restore();
	if (taphl.drawn && taphl.gw == gw)
		taphl_restore();
#endif

	if (bwidget->pan_required) {
		fb_pan(widget, bwidget, gw->bw);
	}

	if (bwidget->redraw_required) {
		fb_redraw(widget, bwidget, gw->bw);
	} else {
		bwidget->redraw_box.x0 = 0;
		bwidget->redraw_box.y0 = 0;
		bwidget->redraw_box.x1 = fbtk_get_width(widget);
		bwidget->redraw_box.y1 = fbtk_get_height(widget);
		fb_redraw(widget, bwidget, gw->bw);
	}
#ifdef __webos__
	if (taphl.gw == gw && taphl.on)
		taphl_draw();
	if (selh.gw == gw && selh.on)
		selh_draw();
	if (sbi.gw == gw && sbi.alpha > 0)
		sbi_draw();
	selmenu_page_redrawn();
#endif
	return 0;
}

static int fb_browser_window_destroy(fbtk_widget_t *widget,
		fbtk_callback_info *cbi)
{
	struct browser_widget_s *browser_widget;

	if (widget == NULL) {
		return 0;
	}

	/* Free private data */
	browser_widget = fbtk_get_userpw(widget);
	free(browser_widget);

	return 0;
}

static void
framebuffer_surface_iterator(void *ctx, const char *name, enum nsfb_type_e type)
{
	const char *arg0 = ctx;

	fprintf(stderr, "%s: %s\n", arg0, name);
}

static enum nsfb_type_e fetype = NSFB_SURFACE_COUNT;
static const char *fename;
static int febpp;
static int fewidth;
static int feheight;
static const char *feurl;
#ifdef __webos__
static nserror address_url(const char *t, bool search, nsurl **url);
#endif

static void
framebuffer_pick_default_fename(void *ctx, const char *name, enum nsfb_type_e type)
{
	if (type < fetype) {
		fename = name;
	}
}

static bool
process_cmdline(int argc, char** argv)
{
	int opt;
	int option_index;
	static struct option long_options[] = {
		{0, 0, 0,  0 }
	}; /* no long options */

	NSLOG(netsurf, INFO, "argc %d, argv %p", argc, argv);

	nsfb_enumerate_surface_types(framebuffer_pick_default_fename, NULL);

	febpp = 32;

	fewidth = nsoption_int(window_width);
	if (fewidth <= 0) {
		fewidth = 800;
	}
	feheight = nsoption_int(window_height);
	if (feheight <= 0) {
		feheight = 600;
	}

	if ((nsoption_charp(homepage_url) != NULL) && 
	    (nsoption_charp(homepage_url)[0] != '\0')) {
		feurl = nsoption_charp(homepage_url);
	} else {
		feurl = NETSURF_HOMEPAGE;
	}

	while((opt = getopt_long(argc, argv, "f:b:w:h:",
				 long_options, &option_index)) != -1) {
		switch (opt) {
		case 'f':
			fename = optarg;
			break;

		case 'b':
			febpp = atoi(optarg);
			break;

		case 'w':
			fewidth = atoi(optarg);
			break;

		case 'h':
			feheight = atoi(optarg);
			break;

		default:
			fprintf(stderr,
				"Usage: %s [-f frontend] [-b bpp] [-w width] [-h height] <url>\n",
				argv[0]);
			return false;
		}
	}

	if (optind < argc) {
		feurl = argv[optind];
	}
#ifdef __webos__
	/* a new card shows RadSurf's own Home page at once, also when the
	 * Home button has a site to load */
	feurl = webos_launch_url() != NULL ? webos_launch_url() :
			webos_start_url();
#endif

	if (nsfb_type_from_name(fename) == NSFB_SURFACE_NONE) {
		if (strcmp(fename, "?") != 0) {
			fprintf(stderr,
				"%s: Unknown surface `%s`\n", argv[0], fename);
		}
		fprintf(stderr, "%s: Valid surface names are:\n", argv[0]);
		nsfb_enumerate_surface_types(framebuffer_surface_iterator, argv[0]);
		return false;
	}

	return true;
}

/**
 * Set option defaults for framebuffer frontend
 *
 * @param defaults The option table to update.
 * @return error status.
 */
static nserror set_defaults(struct nsoption_s *defaults)
{
	/* Set defaults for absent option strings */
#ifdef __webos__
	nsoption_setnull_charp(cookie_file, strdup(webos_private_path("Cookies")));
	nsoption_setnull_charp(cookie_jar, strdup(webos_private_path("Cookies")));
	{
		/* our own up-to-date Mozilla CA list, else the system's */
		char *ca = realpath("res/ca-bundle.crt", NULL);
		nsoption_setnull_charp(ca_bundle, ca != NULL ? ca :
			strdup("/etc/ssl/certs/ca-certificates.crt"));
	}
	nsoption_setnull_charp(ca_path, strdup("/etc/ssl/certs"));
	nsoption_setnull_charp(homepage_url, strdup("about:welcome"));
	/* finger sized furniture */
	nsoption_set_int(fb_toolbar_size, WEBOS_TOOLBAR_HEIGHT);
	nsoption_set_int(fb_furniture_size, 20);
	nsoption_set_int(window_width, 1024);
	nsoption_set_int(window_height, 768);
	/* 1 CSS px = 1 screen pixel, as in other browsers on this screen
	 * (see browser_set_dpi below): 12pt = 16px text */
	nsoption_set_int(font_size, 120);
	nsoption_set_int(font_min_size, 80);
	nsoption_set_int(memory_cache_size, 24 * 1024 * 1024);
	/* NetSurf's own default is off */
	nsoption_set_bool(enable_javascript, true);
	/* DuckDuckGo (html version, no javascript needed) */
	nsoption_set_int(search_provider, 18);
#else
	nsoption_setnull_charp(cookie_file, strdup("~/.netsurf/Cookies"));
	nsoption_setnull_charp(cookie_jar, strdup("~/.netsurf/Cookies"));
#endif

	if (nsoption_charp(cookie_file) == NULL ||
	    nsoption_charp(cookie_jar) == NULL) {
		NSLOG(netsurf, INFO, "Failed initialising cookie options");
		return NSERROR_BAD_PARAMETER;
	}

	/* set system colours for framebuffer ui */
	nsoption_set_colour(sys_colour_ActiveBorder, 0x00000000);
	nsoption_set_colour(sys_colour_ActiveCaption, 0x00ddddcc);
	nsoption_set_colour(sys_colour_AppWorkspace, 0x00eeeeee);
	nsoption_set_colour(sys_colour_Background, 0x00aa0000);
	nsoption_set_colour(sys_colour_ButtonFace, 0x00dddddd);
	nsoption_set_colour(sys_colour_ButtonHighlight, 0x00cccccc);
	nsoption_set_colour(sys_colour_ButtonShadow, 0x00bbbbbb);
	nsoption_set_colour(sys_colour_ButtonText, 0x00000000);
	nsoption_set_colour(sys_colour_CaptionText, 0x00000000);
	nsoption_set_colour(sys_colour_GrayText, 0x00777777);
	nsoption_set_colour(sys_colour_Highlight, 0x00ee0000);
	nsoption_set_colour(sys_colour_HighlightText, 0x00000000);
	nsoption_set_colour(sys_colour_InactiveBorder, 0x00000000);
	nsoption_set_colour(sys_colour_InactiveCaption, 0x00ffffff);
	nsoption_set_colour(sys_colour_InactiveCaptionText, 0x00cccccc);
	nsoption_set_colour(sys_colour_InfoBackground, 0x00aaaaaa);
	nsoption_set_colour(sys_colour_InfoText, 0x00000000);
	nsoption_set_colour(sys_colour_Menu, 0x00aaaaaa);
	nsoption_set_colour(sys_colour_MenuText, 0x00000000);
	nsoption_set_colour(sys_colour_Scrollbar, 0x00aaaaaa);
	nsoption_set_colour(sys_colour_ThreeDDarkShadow, 0x00555555);
	nsoption_set_colour(sys_colour_ThreeDFace, 0x00dddddd);
	nsoption_set_colour(sys_colour_ThreeDHighlight, 0x00aaaaaa);
	nsoption_set_colour(sys_colour_ThreeDLightShadow, 0x00999999);
	nsoption_set_colour(sys_colour_ThreeDShadow, 0x00777777);
	nsoption_set_colour(sys_colour_Window, 0x00aaaaaa);
	nsoption_set_colour(sys_colour_WindowFrame, 0x00000000);
	nsoption_set_colour(sys_colour_WindowText, 0x00000000);

	return NSERROR_OK;
}


/**
 * Ensures output logging stream is correctly configured
 */
static bool nslog_stream_configure(FILE *fptr)
{
        /* set log stream to be non-buffering */
	setbuf(fptr, NULL);

	return true;
}

#ifdef __webos__
static void webos_touch2_event(void);
#endif

#ifdef __webos__
/* scripts run from the scheduler: input may be handled in their interrupt
 * checks (see webos_script_input) */
static bool in_schedule_run = false;

/* how many typed keys show in a text control ahead of being handled */
static bool type_ahead = false;	/* letters show that are not in yet */

/**
 * Letters typed show at once, though the page may be busy and get them
 * later.  They stay until they are in, so none disappears meanwhile.
 */
static void webos_type_ahead_show(void)
{
	extern bool browser_window_webos_type_ahead(struct browser_window *bw,
			const char *keys, int len);
	extern bool textarea_preview_clear(void);
	char keys[64];

	if (window_list == NULL)
		return;
	if (webos_gui_url_focused()) {
		if (type_ahead)
			textarea_preview_clear();
		type_ahead = false;
		return;
	}
	type_ahead = browser_window_webos_type_ahead(window_list->bw, keys,
			webos_waiting_keys(keys, sizeof keys));
	memset(keys, 0, sizeof keys);
}
#endif

static void framebuffer_run(void)
{
	nsfb_event_t event;
	int timeout; /* timeout in miliseconds */

	while (fb_complete != true) {
		/* run the scheduler and discover how long to wait for
		 * the next event.
		 */
#ifdef __webos__
		webos_js_poll();
		nsfb_webos_stage = "schedule_run";
#endif
#ifdef __webos__
		in_schedule_run = true;
#endif
		timeout = schedule_run();
#ifdef __webos__
		in_schedule_run = false;
#endif
#ifdef __webos__
		nsfb_webos_stage = "fbtk_event";
#endif

		/* if redraws are pending do not wait for event,
		 * return immediately
		 */
		if (fbtk_get_redraw_pending(fbtk))
			timeout = 0;

		/* handle every input event already waiting, not one per pass:
		 * with a busy page each pass may take a while, and a backlog
		 * of touch moves would make scrolling trail behind the finger */
		int nevents = 0;
		while (nevents < 32 &&
		       fbtk_event(fbtk, &event, nevents == 0 ? timeout : 0)) {
			nevents++;
#ifdef __webos__
			if (event.type == NSFB_EVENT_KEY_DOWN)
				webos_gui_user_active();
			if ((event.type == NSFB_EVENT_CONTROL) &&
			    (event.value.controlcode == NSFB_CONTROL_TOUCH2))
				webos_touch2_event();
#endif
			if ((event.type == NSFB_EVENT_CONTROL) &&
			    (event.value.controlcode ==  NSFB_CONTROL_QUIT)) {
#ifdef __webos__
				/* card thrown away (or SIGTERM): save state
				 * and leave at once. A full teardown can take
				 * long enough that a relaunch finds us still
				 * holding the display and blocks.
				 */
				if (!webos_private) {
					urldb_save_cookies(
						nsoption_charp(cookie_jar));
					urldb_save(WEBOS_USER_DIR "/URLs");
				} else {
					webos_private_sweep();
				}
				fprintf(stderr, "quit requested, exiting\n");
				_exit(0);
#endif
				fb_complete = true;
			}
		}

#ifdef __webos__
		/* a key may have gone in: what shows is that and the rest */
		if (type_ahead || nevents > 0)
			webos_type_ahead_show();
		nsfb_webos_stage = "fbtk_redraw";
#endif
		fbtk_redraw(fbtk);
	}
}

#ifdef __webos__
static int fb_url_enter(void *pw, char *text);

/* exported interface documented in webos.h */
/* exported interface documented in webos.h */
bool webos_gui_url_focused(void)
{
	return window_list != NULL && window_list->url != NULL &&
		fbtk_get_focus(fbtk) == window_list->url;
}

/*
 * A window a page opened (window.open) lies over that page's, which stays as
 * it is underneath: the first of window_list is the one on screen.
 */

/** Going back at the start of an opened window closes it */
static bool webos_back_available(struct gui_window *gw)
{
	return gw->next != NULL || browser_window_back_available(gw->bw);
}

/* exported interface documented in webos.h */
bool webos_gui_toolbar_nav_hit(int x, int y)
{
	struct fbtk_widget_s *w[5];
	int i;
	if (window_list == NULL)
		return false;
	/* back/forward only when they would do something */
	w[0] = webos_back_available(window_list) ?
			window_list->back : NULL;
	w[1] = browser_window_forward_available(window_list->bw) ?
			window_list->forward : NULL;
	w[2] = window_list->stop;
	w[3] = window_list->reload;
	w[4] = window_list->home;
	for (i = 0; i < 5; i++) {
		int ax, ay;
		if (w[i] == NULL)
			continue;
		ax = fbtk_get_absx(w[i]);
		ay = fbtk_get_absy(w[i]);
		if (x >= ax && x < ax + fbtk_get_width(w[i]) &&
		    y >= ay && y < ay + fbtk_get_height(w[i]))
			return true;
	}
	return false;
}

void webos_gui_navigate(const char *url)
{
	char *t;
	if (window_list == NULL || url == NULL || *url == 0)
		return;
	t = strdup(url);
	if (t != NULL) {
		fb_url_enter(window_list->bw, t);
		free(t);
	}
}

/* exported interface documented in webos.h */
void webos_gui_search(const char *text)
{
	nsurl *url;

	if (window_list == NULL || text == NULL || *text == 0)
		return;
	if (address_url(text, true, &url) == NSERROR_OK) {
		webos_gui_navigate(nsurl_access(url));
		nsurl_unref(url);
	}
}

/* when the system clipboard was asked for (0: not waiting for it).  The
 * system pastes by sending a Ctrl+V key, which would come here as a plain "v"
 * if the card lost the focus to NetSurf just then. */
static uint64_t paste_asked_ms;

static bool webos_is_paste_key(const nsfb_event_t *ev)
{
	uint64_t now;

	if (paste_asked_ms == 0 || ev == NULL ||
	    ev->type != NSFB_EVENT_KEY_DOWN || ev->value.keycode != NSFB_KEY_v)
		return false;
	nsu_getmonotonic_ms(&now);
	return now - paste_asked_ms < 1200;
}

/* exported interface documented in webos.h */
void webos_gui_paste_look(void)
{
	nsu_getmonotonic_ms(&paste_asked_ms);
}

/* exported interface documented in webos.h */
void webos_gui_paste(const char *text)
{
	paste_asked_ms = 0;
	if (window_list == NULL || text == NULL)
		return;
	if (selmenu_take_url_paste()) {
		/* into the address bar: over its selection, at its caret,
		 * or replacing it all when it is not being edited */
		fbtk_text_replace_selection(window_list->url, text);
		return;
	}
	framebuffer_clipboard_set_local(text, strlen(text));
	browser_window_key_press(window_list->bw, NS_KEY_PASTE);
}

/* exported interface documented in webos.h */
void webos_gui_login_fill(const char *origin, const char *user,
		const char *pass)
{
	extern bool html_login_fill(struct content *c, const char *origin,
			const char *user, const char *pass);
	struct hlcache_handle *h;

	if (window_list == NULL)
		return;
	h = browser_window_get_content(window_list->bw);
	if (h != NULL)
		html_login_fill(hlcache_handle_get_content(h), origin, user,
				pass);
}

/* exported interface documented in webos.h */
void webos_gui_drop_covered(void)
{
	if (window_list != NULL && window_list->next != NULL) {
		fprintf(stderr, "memory: closing the page underneath\n");
		browser_window_destroy(window_list->next->bw);
	}
}

/* exported interface documented in webos.h */
void webos_gui_reader(void)
{
	if (window_list != NULL && !webos_reader_open(window_list->bw))
		NSLOG(netsurf, INFO, "reader: no article on this page");
}

/* Find in Page: the scrolls the search asks for are done here instead, clear
 * of the keyboard */
static bool webos_finding = false;
static bool webos_find_open = false;

/* exported interface documented in webos.h */
void webos_gui_find(const char *text, const char *how)
{
	struct gui_window *gw = window_list;
	struct browser_widget_s *bwidget;
	struct hlcache_handle *h;
	struct content *c;
	struct rect r;
	char json[96];
	int n = 0, count = 0, top, bottom, vw;
	float scale;
	bool fresh = strcmp(how, "new") == 0, ok = false;
	search_flags_t flags = SEARCH_FLAG_SHOWALL;

	if (gw == NULL)
		return;
	h = browser_window_get_content(gw->bw);
	if (h == NULL)
		return;
	c = hlcache_handle_get_content(h);
	bwidget = fbtk_get_userpw(gw->browser);
	scale = browser_window_get_scale(gw->bw);

	if (strcmp(how, "prev") == 0)
		flags |= SEARCH_FLAG_BACKWARDS;
	else
		flags |= SEARCH_FLAG_FORWARDS;

	webos_find_open = text[0] != 0;
	webos_finding = true;
	if (fresh || text[0] == 0)
		browser_window_search_clear(gw->bw);
	if (text[0] != 0) {
		browser_window_search(gw->bw, NULL, flags, text);
		if (fresh)
			content_textsearch_select_from(c,
				(bwidget->scrolly + bwidget->pany) / scale);
		ok = content_textsearch_state(c, &n, &count, &r);
	}
	webos_finding = false;

	if (ok) {
		int y = r.y0 * scale, x = r.x0 * scale;
		int y1 = r.y1 * scale;
		int sy = bwidget->scrolly + bwidget->pany;
		int sx = bwidget->scrollx + bwidget->panx;

		top = 8;
		bottom = (webos_keyboard_up() ? WEBOS_KEYBOARD_TOP -
				fbtk_get_absy(gw->browser) :
				fbtk_get_height(gw->browser)) - 8;
		vw = fbtk_get_width(gw->browser);
		if (y < sy + top || y1 > sy + bottom)
			widget_scroll_y(gw, y - top - (bottom - top) / 3, true);
		if (x < sx || r.x1 * scale > sx + vw)
			widget_scroll_x(gw, max(0, x - vw / 3), true);
	}
	/* (all of it: a scroll moves what is drawn, with the old marks) */
	fb_queue_redraw(gw->browser, 0, 0, fbtk_get_width(gw->browser),
			fbtk_get_height(gw->browser));
	snprintf(json, sizeof json, "{\"n\":%d,\"count\":%d}", n, count);
	webos_js_call("findResult", json);
}

/* the app's "Report" menu item: send it the address of the page showing */
void webos_gui_report(void)
{
	const char *url = "";
	if (window_list != NULL && window_list->bw != NULL &&
			browser_window_has_content(window_list->bw)) {
		nsurl *u = browser_window_page_url(window_list->bw);
		if (u != NULL)
			url = nsurl_access(u);
	}
	webos_report(url);
}

void webos_gui_reload(bool all)
{
	if (window_list != NULL)
		browser_window_reload(window_list->bw, all);
}

/* exported interface documented in webos.h */
void webos_gui_reload_start(void)
{
	nsurl *u;

	if (window_list == NULL)
		return;
	u = browser_window_access_url(window_list->bw);
	if (u != NULL && webos_is_start_page(nsurl_access(u)))
		browser_window_reload(window_list->bw, true);
}

static uint64_t webos_load_start;	/* when the last page load began */

/* exported interface documented in webos.h */
bool webos_gui_wants_start(void)
{
	nsurl *u = window_list != NULL ?
		browser_window_loading_url(window_list->bw) : NULL;

	return u != NULL && webos_is_start_page(nsurl_access(u));
}

/* exported interface documented in webos.h */
bool webos_gui_start_loading(void)
{
	uint64_t now;
	nsurl *u;

	if (window_list == NULL || window_list->throbber_index < 0)
		return false;
	u = browser_window_loading_url(window_list->bw);
	if (u == NULL)
		u = browser_window_access_url(window_list->bw);
	if (u == NULL || !webos_is_start_page(nsurl_access(u)))
		return false;
	nsu_getmonotonic_ms(&now);
	return now - webos_load_start < 2000;
}

/* exported interface documented in webos.h */
int webos_gui_page_width(void)
{
	return window_list != NULL && window_list->browser != NULL ?
		fbtk_get_width(window_list->browser) : 1024;
}

/* the Home page is made for one width */
static void webos_start_turned(void *p)
{
	(void) p;
	webos_gui_reload_start();
}

/* tell the app which site is showing and whether its scripts run, for the
 * "JavaScript on this site" menu item */
static void webos_site_state(nsurl *url)
{
	char *key = site_js_key(url);
	char json[320];
	const char *k = key;
	size_t i;
	/* host names need no escaping, but be safe */
	for (i = 0; k != NULL && k[i] != 0; i++)
		if (k[i] == '"' || k[i] == '\\' || (unsigned char)k[i] < 0x20)
			k = NULL;
	snprintf(json, sizeof json, "{\"site\":\"%s\",\"js\":%s,\"mobile\":%s,\"ads\":%s,\"reader\":%s}",
		 k != NULL ? k : "",
		 k != NULL && site_js_effective(k) ? "true" : "false",
		 user_agent_page_mobile(url) ? "true" : "false",
		 site_ads_allowed(url) ? "true" : "false",
		 webos_reader_is_page(url) ? "true" : "false");
	webos_js_call("siteState", json);
	free(key);
}

void webos_gui_site_refresh(void)
{
	if (window_list != NULL)
		webos_site_state(browser_window_page_url(window_list->bw));
}

/* the page a choice for "this site" is about: the one on its way if there is
 * one, as the menu names that */
static nsurl *webos_site_page(void)
{
	nsurl *u = browser_window_loading_url(window_list->bw);
	if (u == NULL || strncmp(nsurl_access(u), "about:", 6) == 0)
		u = browser_window_page_url(window_list->bw);
	return u;
}

/* fetch that page again, now that something was chosen for its site */
static void webos_site_again(nsurl *url, bool all)
{
	struct browser_window *bw = window_list->bw;

	if (!browser_window_is_loading(bw)) {
		browser_window_reload(bw, all);
		return;
	}
	nsurl_ref(url);
	browser_window_navigate(bw, url, NULL, BW_NAVIGATE_HISTORY,
				NULL, NULL, NULL);
	nsurl_unref(url);
}

void webos_gui_toggle_site_mobile(void)
{
	nsurl *url, *other;
	bool mobile;
	if (window_list == NULL)
		return;
	url = webos_site_page();
	mobile = !user_agent_page_mobile(url);
	other = mobile ? NULL : user_agent_desktop_url(url);
	user_agent_site_set(url, mobile, !webos_private);
	if (other != NULL) {
		/* the address itself is the mobile site's */
		webos_site_state(other);
		browser_window_navigate(window_list->bw, other, NULL,
				BW_NAVIGATE_HISTORY, NULL, NULL, NULL);
		nsurl_unref(other);
		return;
	}
	webos_site_state(url);
	webos_site_again(url, true);
}

void webos_gui_toggle_site_ads(void)
{
	nsurl *url;
	if (window_list == NULL)
		return;
	url = webos_site_page();
	site_ads_set(url, !site_ads_allowed(url), !webos_private);
	webos_site_state(url);
	webos_site_again(url, true);
}

void webos_gui_toggle_site_js(void)
{
	nsurl *url;
	char *key;
	if (window_list == NULL)
		return;
	url = webos_site_page();
	key = site_js_key(url);
	if (key == NULL)
		return;
	site_js_set(key, !site_js_effective(key));
	NSLOG(netsurf, INFO, "JavaScript %s for %s",
	      site_js_effective(key) ? "on" : "off", key);
	free(key);
	webos_site_state(url);
	webos_site_again(url, false);
}
#endif

static void gui_quit(void)
{
	NSLOG(netsurf, INFO, "gui_quit");

#ifdef __webos__
	if (webos_private) {
		webos_private_sweep();
	} else {
		urldb_save_cookies(nsoption_charp(cookie_jar));
		urldb_save(WEBOS_USER_DIR "/URLs");
	}
#else
	urldb_save_cookies(nsoption_charp(cookie_jar));
#endif

	framebuffer_finalise();
}

#ifdef __webos__
/*
 * Touch screen handling.
 *
 * A finger press is not passed to the core straight away. If the finger
 * moves more than a few pixels the gesture becomes a pan which scrolls
 * the page (with momentum on release). If it is lifted without moving it
 * becomes a click. If it is held still it becomes an ordinary press so
 * text can be selected by dragging.
 */
#define TOUCH_SLOP 12          /* pixels before a press becomes a pan */
#define TOUCH_LONGPRESS 600    /* ms before a still press becomes a drag */
#define KINETIC_TICK 16        /* ms between momentum steps */

static struct {
	enum { TOUCH_NONE, TOUCH_DOWN, TOUCH_PAN, TOUCH_LEGACY,
	       TOUCH_PINCH, TOUCH_HELD, TOUCH_HANDLE,
	       TOUCH_PAGE /* the page's scripts have it */ } state;
	bool page_may;         /* scripts there want to know of a drag */
	struct gui_window *gw;
	fbtk_widget_t *widget;
	int sx, sy;            /* press position, widget relative */
	int cx, cy;            /* press position, content co-ordinates */
	int lx, ly;            /* last position */
	uint64_t lt;           /* time of last position */
	float vx, vy;          /* velocity, pixels per ms */
	float rx, ry;          /* sub pixel remainder for momentum */
	bool kinetic;
	bool kinetic_start;      /* first momentum step not run yet */
	bool grabbed;
} touch;

/*
 * Page scripts that scroll to the top after the user has scrolled.
 *
 * Framework start-up code (e.g. a "scroll restoration" effect run when a
 * React page hydrates) calls scrollTo(0, 0).  In desktop browsers that runs
 * within a second of the load, before anyone scrolls; here hydration can
 * take many seconds, and the page would jump back to the top under the
 * user's finger.  Such a call is ignored once the user has scrolled the page
 * themselves, unless it follows a tap or key press in the last 5 s (as a
 * "back to top" button does: transient user activation).
 */
static uint64_t user_scroll_ms;		/* 0: not scrolled since the load */
static uint64_t user_activation_ms;

static void webos_note_activation(void)
{
	nsu_getmonotonic_ms(&user_activation_ms);
}

/* exported interface documented in webos.h */
bool webos_ignore_script_scroll_to_top(void)
{
	uint64_t now;

	if (user_scroll_ms == 0)
		return false;
	nsu_getmonotonic_ms(&now);
	return now - user_activation_ms > 5000;
}

static void touch_scroll(struct gui_window *gw, int dx, int dy)
{
	if (dx == 0 && dy == 0)
		return;
	nsu_getmonotonic_ms(&user_scroll_ms);
	if (browser_window_scroll_at_point(gw->bw, touch.cx, touch.cy,
					   dx, dy) == false) {
		if (dy != 0)
			widget_scroll_y(gw, dy, false);
		if (dx != 0)
			widget_scroll_x(gw, dx, false);
		sbi_poke(gw);
	}
}

static uint64_t kinetic_due;	/* when the next momentum step is due */

static void touch_kinetic_step(void *p)
{
	struct gui_window *gw = touch.gw;
	float dx, dy;
	int idx, idy;

	if (!touch.kinetic || gw == NULL)
		return;

	{
		/* move by the time that really passed, so a step that comes
		 * late (a redraw took a while) does not slow the fling */
		static uint64_t last;
		uint64_t now;
		float dt, decay;
		nsu_getmonotonic_ms(&now);
		dt = touch.kinetic_start ? KINETIC_TICK : (float)(now - last);
		if (touch.kinetic_start)
			kinetic_due = now;
		touch.kinetic_start = false;
		last = now;
		if (dt < 1)
			dt = 1;
		if (dt > 4 * KINETIC_TICK)
			dt = 4 * KINETIC_TICK;
		dx = touch.vx * dt + touch.rx;
		dy = touch.vy * dt + touch.ry;
		idx = (int)dx;
		idy = (int)dy;
		touch.rx = dx - idx;
		touch.ry = dy - idy;
		touch_scroll(gw, idx, idy);

		decay = powf(0.95f, dt / KINETIC_TICK);
		touch.vx *= decay;
		touch.vy *= decay;
	}
	if ((touch.vx * touch.vx + touch.vy * touch.vy) < 0.0025f) {
		touch.kinetic = false;
		return;
	}
	{
		/* keep a steady 16 ms beat: the wait counts from when this
		 * step was due, not from when its redraw finished */
		uint64_t now;
		int delay;
		nsu_getmonotonic_ms(&now);
		kinetic_due += KINETIC_TICK;
		if (kinetic_due < now)
			kinetic_due = now;
		delay = (int)(kinetic_due - now);
		framebuffer_schedule(delay > 0 ? delay : 1,
				     touch_kinetic_step, NULL);
	}
}

static void touch_stop_kinetic(void)
{
	if (touch.kinetic) {
		touch.kinetic = false;
		framebuffer_schedule(-1, touch_kinetic_step, NULL);
	}
}

/**
 * Page work waits while the user scrolls: a finger moving (in the last
 * 300 ms), a fling, or a pinch.  Scripts, relayouts and fetch handling can
 * each take hundreds of ms on heavy pages, and touch moves would queue
 * behind them.  A finger resting on the page does not hold it.
 */
static bool touch_hold_page(void)
{
	uint64_t now;

	if (touch.kinetic || touch.state == TOUCH_PINCH)
		return true;
	if (touch.state != TOUCH_PAN)
		return false;
	nsu_getmonotonic_ms(&now);
	return (now - touch.lt) < 300;
}

static bool card_menu_open;

/* true while webos_script_input feeds events: a move with no finger down
 * (hover) is not passed to the page then, as that would run its scripts */
static bool in_script_input = false;

/* whether the next queued event can be handled while a script is paused:
 * a finger scrolling the page (down on the page, moves, a lift that ends a
 * scroll), and the address bar, which has nothing to do with the page: taps
 * in it and typing, up to Enter.  A tap on the page, keys for it, a second
 * finger or the toolbar's buttons wait for the script to finish, as they may
 * call into the page.
 * \param page false: not the page's, only the address bar's */
static bool script_input_safe(bool page)
{
	static bool url_down = false;
	int x = 0, y = 0;
	enum webos_input_kind k = webos_peek_input(&x, &y);

	if (k == WEBOS_INPUT_KEY)
		return x != NSFB_KEY_RETURN && x != NSFB_KEY_ESCAPE &&
			x != NSFB_KEY_TAB && webos_gui_url_focused();
	if (k == WEBOS_INPUT_DOWN) {
		url_down = touch.state == TOUCH_NONE && !selh.on &&
			window_list != NULL && window_list->url != NULL &&
			fbtk_get_widget_at(fbtk, x, y) == window_list->url;
		if (url_down)
			return true;
	} else if (url_down && k == WEBOS_INPUT_MOVE) {
		return true;
	} else if (url_down && k == WEBOS_INPUT_UP) {
		url_down = false;
		return true;
	}
	if (!page)
		return false;
	switch (k) {
	case WEBOS_INPUT_MOVE:
		if (touch.state == TOUCH_DOWN && touch.page_may) {
			/* the page's scripts would like to be asked first,
			 * but they are busy: a page that loads must scroll
			 * all the same */
			uint64_t now;
			nsu_getmonotonic_ms(&now);
			if (now - touch.lt < 150)
				return false;
			touch.page_may = false;
		}
		return touch.state == TOUCH_PAN || touch.state == TOUCH_DOWN;
	case WEBOS_INPUT_DOWN:
		return touch.state == TOUCH_NONE && !card_menu_open &&
			window_list != NULL &&
			fbtk_get_widget_at(fbtk, x, y) == window_list->browser;
	case WEBOS_INPUT_UP:
		return touch.state == TOUCH_PAN;
	default:
		return false;
	}
}

static void webos_serve_page(void);
void webos_show_typed(void);
extern bool html_webos_can_show_old(void);
extern void html_webos_show_old(bool begin);

/**
 * Called now and then while a script runs (QuickJS interrupt check).
 *
 * A heavy page can run scripts for seconds at a time (React rendering a whole
 * page, GraphQL caches...), and the main loop would not see a finger until
 * they finish.  Scrolling never calls into scripts (pages see it by reading
 * scrollY), so it is handled here: the page moves under the finger, flings
 * continue, and the redraw paints from the current layout.  Only scripts run
 * from the scheduler qualify, not ones run from inside an event dispatch or
 * a redraw, which must not be re-entered.
 */
static void webos_script_input(void)
{
	extern bool html_webos_key_busy;
	static uint64_t last, last_typed;
	uint64_t now;

	if (in_script_input || webos_pinching || window_list == NULL ||
	    !(in_schedule_run || html_webos_key_busy))
		return;
	nsu_getmonotonic_ms(&now);
	if (now - last < 15)
		return;
	last = now;
	if (html_webos_key_busy) {
		/* the page is at a key: nothing else is for it now, but what
		 * is typed meanwhile shows */
		if (now - last_typed >= 40) {
			last_typed = now;
			webos_show_typed();
		}
		return;
	}
	webos_serve_page();
}

/** Handle what of the input may be meanwhile, and draw */
static void webos_serve_page(void)
{
	nsfb_event_t event;
	int n = 0;
#ifdef NS_STALL
	uint64_t now;
	nsu_getmonotonic_ms(&now);
	webos_stall_seen(now);
#endif

	in_script_input = true;
	/* one event at a time: fbtk_event would read on past a move into
	 * whatever comes next */
	while (n < 32 && script_input_safe(true) &&
	       nsfb_event(fbtk_get_nsfb(fbtk), &event, 0)) {
		n++;
		switch (event.type) {
		case NSFB_EVENT_MOVE_ABSOLUTE:
			fbtk_warp_pointer(fbtk, event.value.vector.x,
					  event.value.vector.y, false);
			break;
		case NSFB_EVENT_KEY_DOWN:
		case NSFB_EVENT_KEY_UP:
			if (event.value.keycode == NSFB_KEY_MOUSE_1)
				fbtk_click(fbtk, &event);
			else
				fbtk_input(fbtk, &event);
			break;
		default:
			break;
		}
	}
	schedule_run_script_safe();
	/* keys wait for the script, but what they type shows at once */
	webos_type_ahead_show();
	if (fbtk_get_redraw_pending(fbtk)) {
		extern void nsfb_webos_flush(nsfb_t *nsfb);
		fbtk_redraw(fbtk);
		nsfb_webos_flush(fbtk_get_nsfb(fbtk));
	}
	in_script_input = false;
}

/* the letters typed that are not in the text yet show now (called while a
 * page handles a key: nothing here may run its scripts) */
void webos_show_typed(void)
{
	extern void nsfb_webos_flush(nsfb_t *nsfb);
	bool was = in_script_input;

	in_script_input = true;
	webos_type_ahead_show();
	if (fbtk_get_redraw_pending(fbtk)) {
		fbtk_redraw(fbtk);
		nsfb_webos_flush(fbtk_get_nsfb(fbtk));
	}
	in_script_input = was;
}

static void uh_update(void *p);

/* address bar work that is due, and nothing of the page's */
static void schedule_run_url_safe(void)
{
	static void (*const fn[])(void *) = {
		uh_update, webos_keyboard_apply, NULL
	};
	schedule_run_only(fn);
}

/**
 * As webos_script_input, for the engine's own long jobs (making and laying
 * out the boxes of a page): the boxes are incomplete meanwhile, so only the
 * address bar is served and only the toolbar is drawn.
 */
static void webos_layout_input(void)
{
	static bool busy = false;
	static uint64_t last;
	nsfb_event_t event;
	uint64_t now;
	int n = 0;

	if (busy || in_script_input || !in_schedule_run || webos_pinching ||
	    window_list == NULL || window_list->toolbar == NULL)
		return;
	nsu_getmonotonic_ms(&now);
	if (now - last < 30)
		return;
	last = now;
	if (html_webos_can_show_old()) {
		/* the page as it was is whole: it can be scrolled */
		if (script_input_safe(true) || touch.kinetic ||
		    webos_gui_url_focused()) {
			html_webos_show_old(true);
			webos_serve_page();
			html_webos_show_old(false);
		}
		return;
	}
	if (!script_input_safe(false) && !webos_gui_url_focused())
		return;

	busy = true;
	in_script_input = true;
	while (n < 32 && script_input_safe(false) &&
	       nsfb_event(fbtk_get_nsfb(fbtk), &event, 0)) {
		n++;
		if (event.type == NSFB_EVENT_MOVE_ABSOLUTE)
			fbtk_warp_pointer(fbtk, event.value.vector.x,
					  event.value.vector.y, false);
		else if (event.type == NSFB_EVENT_KEY_DOWN ||
			 event.type == NSFB_EVENT_KEY_UP) {
			if (event.value.keycode == NSFB_KEY_MOUSE_1)
				fbtk_click(fbtk, &event);
			else
				fbtk_input(fbtk, &event);
		}
	}
	schedule_run_url_safe();
	if (n > 0) {
		extern void nsfb_webos_flush(nsfb_t *nsfb);
		fbtk_redraw_part(window_list->toolbar);
		nsfb_webos_flush(fbtk_get_nsfb(fbtk));
	}
	in_script_input = false;
	busy = false;
}

static void touch_longpress(void *p);
static void webos_progress_tick(void *pw);
static void webos_progress_hide(void *pw);
static void touch_hold_init(void)
{
	schedule_set_hold(touch_hold_page);
	schedule_ui_callback(touch_kinetic_step);
	schedule_ui_callback(touch_longpress);
	schedule_ui_callback(sbi_fade);
	schedule_ui_callback(sbi_start_fade);
	schedule_ui_callback(taphl_show);
	schedule_ui_callback(taphl_off);
	schedule_ui_callback(webos_progress_tick);
	schedule_ui_callback(webos_progress_hide);

	schedule_script_safe_callback(touch_kinetic_step);
	schedule_script_safe_callback(sbi_fade);
	schedule_script_safe_callback(sbi_start_fade);
	schedule_script_safe_callback(taphl_show);
	schedule_script_safe_callback(taphl_off);
	schedule_script_safe_callback(uh_update);
	schedule_script_safe_callback(webos_keyboard_apply);
	webos_busy_hook = webos_layout_input;
	webos_page_hook = webos_script_input;
	{
		extern void (*duk_qjs_interrupt_hook)(void);
		duk_qjs_interrupt_hook = webos_script_input;
	}
}

/*
 * Touch text selection.
 *
 * Holding a finger still on text selects the word under it, and moving
 * the finger before lifting it extends the selection. When the finger
 * lifts, a small menu offers Cut / Copy / Paste / Select All (and Copy
 * Link over a link), like the stock browser's.
 */
#define SELMENU_ITEM_W 104
#define SELMENU_H 40

enum selmenu_item {
	SM_CUT, SM_COPY, SM_PASTE, SM_SELECT_ALL, SM_COPY_LINK, SM_COUNT
};

static const char *selmenu_label[SM_COUNT] = {
	"Cut", "Copy", "Paste", "Select All", "Copy Link"
};

/* the names the card's edit menu uses */
static const char *selmenu_key[SM_COUNT] = {
	"cut", "copy", "paste", "selectAll", "copyLink"
};

static struct {
	fbtk_widget_t *win;
	struct gui_window *gw;
	nsurl *link;            /* link under the long press, if any */
	bool editable;          /* the long press was in a text field */
	bool empty;             /* ... with nothing in it */
	bool all;               /* ... all of which is selected */
	bool secret;            /* ... for a password: not copied */
	bool url;               /* the menu is for the address bar */
	bool paste_url;         /* a requested paste goes to the address bar */
	bool copy_only;         /* page text with arrows: just Copy */
	bool url_sel;           /* address bar text selected: Cut too */
	int x, y;               /* where it was shown, browser relative */
} selmenu;

static void selmenu_show(struct gui_window *gw, int fx, int fy);
static void selh_menu(struct gui_window *gw);

/* a menu the card shows (edit or hold menu) may be open */
static bool card_menu_open = false;

static void selmenu_destroy(void *p)
{
	(void)p;
	if (selmenu.win != NULL) {
		fbtk_destroy_widget(selmenu.win);
		selmenu.win = NULL;
	}
	webos_bubble_clear();
}

static bool selmenu_mapped = false;

static bool selmenu_take_url_paste(void)
{
	bool r = selmenu.paste_url;
	selmenu.paste_url = false;
	return r;
}

/* the page was drawn over the menu: draw the menu again on top */
static void selmenu_page_redrawn(void)
{
	if (selmenu.win != NULL && selmenu_mapped)
		fbtk_request_redraw(selmenu.win);
}

/* any finger down closes the card's edit bar (it does not take touches
 * itself); the page and the address bar may open it again */
static bool uh_list_open;	/* the card shows history matches */

void webos_touch_down_hook(void)
{
	if (uh_list_open) {
		uh_list_open = false;
		webos_js_call("urlSuggest", "");
	}
	if (card_menu_open) {
		card_menu_open = false;
		webos_js_call("closeMenus", "");
	}
}

static void selmenu_hide(void)
{
	selmenu_mapped = false;
	if (card_menu_open) {
		/* the card shows it: close it there */
		card_menu_open = false;
		webos_js_call("closeMenus", "");
	}
	if (selmenu.win != NULL) {
		fbtk_set_mapping(selmenu.win, false);
		/* never destroy a widget from inside its own handler */
		framebuffer_schedule(0, selmenu_destroy, NULL);
	}
}

static void selmenu_forget_link(void)
{
	if (selmenu.link != NULL) {
		nsurl_unref(selmenu.link);
		selmenu.link = NULL;
	}
}

/* put text on the clipboard (and the system clipboard) */
static void webos_copy_text(const char *text)
{
	framebuffer_clipboard_set_local(text, strlen(text));
	webos_js_call("setClipboard", text);
}

static void selmenu_reshow(void *p)
{
	(void)p;
	if (selmenu.gw != NULL)
		selmenu_show(selmenu.gw, selmenu.x, selmenu.y);
}

static void selmenu_do(enum selmenu_item item);

static int selmenu_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	if (cbi->event->type != NSFB_EVENT_KEY_UP || selmenu.gw == NULL)
		return 0;
	selmenu_hide();
	selmenu_do((enum selmenu_item)(intptr_t)cbi->context);
	return 1;
}

/* the card's edit menu (see selmenu_show) was answered */

void webos_gui_edit_menu(const char *key)
{
	struct gui_window *gw;
	int i;

	for (gw = window_list; gw != NULL && gw != selmenu.gw; gw = gw->next)
		;
	if (gw == NULL || key == NULL)
		return;
	for (i = 0; i < SM_COUNT; i++)
		if (strcmp(key, selmenu_key[i]) == 0)
			selmenu_do((enum selmenu_item)i);
}

static void webos_request_paste(void)
{
	nsu_getmonotonic_ms(&paste_asked_ms);
	webos_js_call("requestPaste", "");
}

static void selmenu_do(enum selmenu_item item)
{
	struct gui_window *gw = selmenu.gw;

	if (gw == NULL)
		return;
	if (selmenu.url) {
		/* the address bar */
		if (item == SM_COPY || item == SM_CUT) {
			/* the selected text, else all of it */
			char *sel = fbtk_text_get_selected(gw->url);
			const char *t = sel != NULL ? sel :
				fbtk_get_text(gw->url);
			if (t != NULL && *t) {
				webos_copy_text(t);
				webos_js_call("selectionCopied",
					item == SM_CUT ? "cut" : "");
			}
			if (sel != NULL && item == SM_CUT)
				fbtk_text_replace_selection(gw->url, "");
			free(sel);
		} else if (item == SM_PASTE) {
			selmenu.paste_url = true;
			if (webos_is_hybrid()) {
				webos_request_paste();
			} else {
				char *t = NULL;
				size_t l = 0;
				framebuffer_clipboard_table->get(&t, &l);
				if (t != NULL) {
					char *z = strndup(t, l);
					if (z != NULL)
						webos_gui_paste(z);
					free(z);
					free(t);
				}
			}
		}
		return;
	}
	selmenu.paste_url = false;
	switch (item) {
	case SM_CUT:
		browser_window_key_press(gw->bw, NS_KEY_CUT_SELECTION);
		webos_js_call("selectionCopied", "cut");
		break;
	case SM_COPY:
		browser_window_key_press(gw->bw, NS_KEY_COPY_SELECTION);
		if (selmenu.copy_only) {
			/* as the webOS browser: copied, and the selection
			 * goes */
			selmenu.copy_only = false;
			selh_clear(true);
		}
		webos_js_call("selectionCopied", "");
		break;
	case SM_PASTE:
		if (webos_is_hybrid()) {
			/* fetch the system clipboard; it arrives as "paste" */
			webos_request_paste();
		} else {
			browser_window_key_press(gw->bw, NS_KEY_PASTE);
		}
		break;
	case SM_SELECT_ALL:
		browser_window_key_press(gw->bw, NS_KEY_SELECT_ALL);
		/* offer copy for what is now selected */
		selmenu.all = true;
		framebuffer_schedule(50, selmenu_reshow, NULL);
		break;
	case SM_COPY_LINK:
		if (selmenu.link != NULL)
			webos_copy_text(nsurl_access(selmenu.link));
		break;
	default:
		break;
	}
}

/* show the menu near (fx, fy), a point in browser widget co-ordinates */
static void selmenu_show(struct gui_window *gw, int fx, int fy)
{
	browser_editor_flags ef = browser_window_get_editor_flags(gw->bw);
	bool want[SM_COUNT];
	int n = 0, i, k;
	int bx = fbtk_get_absx(gw->browser);
	int by = fbtk_get_absy(gw->browser);
	int bw = fbtk_get_width(gw->browser);
	int bh = fbtk_get_height(gw->browser);
	int arrow = webos_bubble_arrow();
	int seps[SM_COUNT];
	int w, x, y, ax;
	bool down = true;

	selmenu_destroy(NULL);
	selmenu.gw = gw;
	selmenu.x = fx;
	selmenu.y = fy;

	if (selmenu.url) {
		want[SM_CUT] = selmenu.url_sel;
		want[SM_COPY] = selmenu.url_sel;
		want[SM_PASTE] = true;	/* (the card knows if there is any) */
		want[SM_SELECT_ALL] = false;
		want[SM_COPY_LINK] = false;
	} else {
		want[SM_CUT] = (ef & BW_EDITOR_CAN_CUT) != 0;
		want[SM_COPY] = (ef & BW_EDITOR_CAN_COPY) != 0;
		if (selmenu.editable && (selmenu.empty || selmenu.secret))
			want[SM_CUT] = want[SM_COPY] = false;
		if (selmenu.copy_only) {
			want[SM_CUT] = false;
			want[SM_PASTE] = false;
			want[SM_SELECT_ALL] = false;
			want[SM_COPY_LINK] = false;
		}
		want[SM_PASTE] = selmenu.editable &&
			(ef & BW_EDITOR_CAN_PASTE) != 0 && !selmenu.copy_only;
		want[SM_SELECT_ALL] = !selmenu.copy_only &&
			!(selmenu.editable && (selmenu.empty || selmenu.all));
		want[SM_COPY_LINK] = selmenu.link != NULL &&
			!selmenu.copy_only;
	}
	for (i = 0; i < SM_COUNT; i++)
		if (want[i])
			n++;

	if (webos_is_hybrid()) {
		/* the card shows it, as a system popup menu */
		char json[256];
		if (n == 0)
			return;
		snprintf(json, sizeof json, "{\"x\":%d,\"y\":%d,\"items\":[",
			 bx + fx, by + fy);
		for (i = 0, k = 0; i < SM_COUNT; i++) {
			if (!want[i])
				continue;
			if (k++ > 0)
				strcat(json, ",");
			strcat(json, "\"");
			strcat(json, selmenu_key[i]);
			strcat(json, "\"");
		}
		strcat(json, "]}");
		card_menu_open = true;
		webos_js_call("editMenu", json);
		return;
	}

	w = n * SELMENU_ITEM_W;
	x = bx + fx - w / 2;
	if (x < bx + 6)
		x = bx + 6;
	if (x + w > bx + bw - 6)
		x = bx + bw - 6 - w;
	/* above the finger, pointing down at it; below it near the top */
	y = by + fy - 50 - arrow - SELMENU_H;
	if (y < by + 6) {
		y = by + fy + 50 + arrow;
		down = false;
	}
	if (y + SELMENU_H > by + bh - 6)
		y = by + bh - 6 - SELMENU_H;
	ax = bx + fx;
	if (ax < x + 18)
		ax = x + 18;
	if (ax > x + w - 18)
		ax = x + w - 18;

	for (k = 1; k < n; k++)
		seps[k - 1] = x + k * SELMENU_ITEM_W - 1;
	webos_bubble_set(fbtk_get_nsfb(gw->browser), x, y, x + w,
			 y + SELMENU_H, ax, down, seps, n - 1);

	selmenu.win = fbtk_create_window(fbtk, x, down ? y : y - arrow,
					 w, SELMENU_H + arrow, FBTK_CHROME_BG);
	if (selmenu.win == NULL)
		return;
	for (i = 0, k = 0; i < SM_COUNT; i++) {
		fbtk_widget_t *b;
		if (!want[i])
			continue;
		b = fbtk_create_text_button(selmenu.win,
				k * SELMENU_ITEM_W, down ? 0 : arrow,
				SELMENU_ITEM_W - 1, SELMENU_H,
				FBTK_CHROME_BG, 0xFFFFFFFF,
				selmenu_click, (void *)(intptr_t)i);
		fbtk_set_text(b, selmenu_label[i]);
		k++;
	}
	fbtk_set_zorder(selmenu.win, INT_MIN);
	fbtk_set_mapping(selmenu.win, true);
	selmenu_mapped = true;
}

/* Copy for the page text selected with arrows, over the selection */
static void selh_menu(struct gui_window *gw)
{
	int x, y;

	if (!selh.on || !selh_ends(gw))
		return;
	/* above the selection's first line, clear of the text and the
	 * arrows (below the last line's arrow near the top) */
	x = (selh.py[1] != selh.py[0]) ? selh.px[0] :
		(selh.px[0] + selh.px[1]) / 2;
	/* the card centres the bar (40 px high) on x, its top at y */
	y = selh.py[0] - 50;
	if (y < 4)
		y = selh.py[1] + selh.ph[1] + SELH_H + 8;
	selmenu_forget_link();
	selmenu.editable = false;
	selmenu.url = false;
	selmenu.copy_only = true;
	selmenu_show(gw, x, y);
}

/*
 * Tap and hold in the address bar selects all of it and offers Cut / Copy /
 * Paste; just Paste when it is empty.
 */
static fbtk_callback url_text_click;
static struct gui_window *url_lp_gw;
static int url_lp_x;
static bool url_lp_fired;

static void url_longpress(void *p)
{
	struct gui_window *gw = url_lp_gw;
	int bx, by;

	if (gw == NULL)
		return;
	url_lp_fired = true;
	bx = fbtk_get_absx(gw->browser);
	by = fbtk_get_absy(gw->browser);
	selmenu_forget_link();
	selmenu.editable = false;
	selmenu.copy_only = false;
	selmenu.url = true;
	selmenu.url_sel = fbtk_text_select_all(gw->url);
	selmenu_show(gw, fbtk_get_absx(gw->url) + url_lp_x - bx,
		     WEBOS_TOOLBAR_HEIGHT + 4 - by);
}

static void webos_lift_update(void *p);

static int webos_url_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;

	if (cbi->event->type == NSFB_EVENT_KEY_DOWN) {
		/* the page need not stay moved up for its own field */
		framebuffer_schedule(200, webos_lift_update, NULL);
		selmenu_hide();
		if (selh.on)
			/* the page's selection goes */
			selh_clear(true);
		url_lp_gw = gw;
		url_lp_x = cbi->x;
		url_lp_fired = false;
		framebuffer_schedule(TOUCH_LONGPRESS, url_longpress, NULL);
	} else if (cbi->event->type == NSFB_EVENT_KEY_UP) {
		framebuffer_schedule(-1, url_longpress, NULL);
		if (url_lp_fired) {
			url_lp_fired = false;
			return 1;
		}
	}
	url_text_click(widget, cbi);
	if (fbtk_text_dragging(widget)) {
		/* an arrow, not a hold */
		framebuffer_schedule(-1, url_longpress, NULL);
	} else if (fbtk_text_take_menu(widget)) {
		/* the selection got arrows: Cut / Copy / Paste */
		int bx = fbtk_get_absx(gw->browser);
		int by = fbtk_get_absy(gw->browser);
		framebuffer_schedule(-1, url_longpress, NULL);
		selmenu_forget_link();
		selmenu.editable = false;
		selmenu.copy_only = false;
		selmenu.url = true;
		selmenu.url_sel = true;
		selmenu_show(gw, fbtk_get_absx(gw->url) + cbi->x - bx,
			     WEBOS_TOOLBAR_HEIGHT + 4 - by);
	}
	return 1;
}

/*
 * Tap and hold on a link or an image: the stock browser's menu (Open In
 * New Card, Share Link, Copy URL / Copy To Photos, Share Image, Set
 * Wallpaper), shown by the card.  The card asks for the image back with
 * the "saveImage" command; it is found again at the same place.
 */
static struct {
	struct gui_window *gw;
	int x, y;               /* content co-ordinates of the hold */
} ctxmenu;

/* append s to out as a JSON string body (no quotes) */
static void ctx_json_esc(char *out, size_t cap, const char *s)
{
	size_t n = strlen(out);
	for (; s != NULL && *s != '\0' && n + 7 < cap; s++) {
		unsigned char c = *s;
		if (c == '"' || c == '\\') {
			out[n++] = '\\';
			out[n++] = c;
		} else if (c < 0x20) {
			n += snprintf(out + n, 7, "\\u%04x", c);
		} else {
			out[n++] = c;
		}
	}
	out[n] = '\0';
}

static bool ctx_menu_open(struct gui_window *gw, int x, int y, int fx, int fy,
		struct browser_window_features *feat)
{
	const char *link = NULL, *img = NULL;
	char json[4600];

	if (!webos_is_hybrid())
		return false;
	if (feat->link != NULL) {
		link = nsurl_access(feat->link);
		if (strncasecmp(link, "javascript:", 11) == 0)
			link = NULL;
	}
	if (feat->object != NULL &&
	    content_get_type(feat->object) == CONTENT_IMAGE)
		img = nsurl_access(hlcache_handle_get_url(feat->object));
	if (img != NULL && strlen(img) > 2000)
		img = NULL;	/* a big data: url: not worth passing over */
	if (link != NULL && strlen(link) > 2000)
		link = NULL;
	if (link == NULL && img == NULL)
		return false;

	snprintf(json, sizeof json, "{\"x\":%d,\"y\":%d,\"link\":\"", fx, fy);
	ctx_json_esc(json, sizeof json, link != NULL ? link : "");
	strcat(json, "\",\"image\":\"");
	ctx_json_esc(json, sizeof json, img != NULL ? img : "");
	strcat(json, "\"");
	{
		/* held on the Home page: its tiles can be taken off it */
		nsurl *cur = browser_window_access_url(gw->bw);
		if (cur != NULL && webos_is_start_page(nsurl_access(cur)))
			strcat(json, ",\"home\":true");
	}
	strcat(json, "}");
	ctxmenu.gw = gw;
	ctxmenu.x = x;
	ctxmenu.y = y;
	card_menu_open = true;
	webos_js_call("contextMenu", json);
	return true;
}

/* the image the menu was opened on, saved into dir; the card is told
 * with "imageSaved" {op, ok, path, url} */
void webos_gui_save_image(const char *dir, const char *op)
{
	struct browser_window_features feat;
	struct gui_window *gw;
	const uint8_t *data = NULL;
	size_t size = 0;
	const char *url = "", *leaf, *q;
	char name[96], path[400], json[1200];
	bool ok = false;
	size_t n = 0;
	int i;

	for (gw = window_list; gw != NULL && gw != ctxmenu.gw; gw = gw->next)
		;
	memset(&feat, 0, sizeof(feat));
	if (gw != NULL && dir != NULL && op != NULL)
		browser_window_get_features(gw->bw, ctxmenu.x, ctxmenu.y,
					    &feat);
	if (feat.object != NULL &&
	    content_get_type(feat.object) == CONTENT_IMAGE) {
		url = nsurl_access(hlcache_handle_get_url(feat.object));
		data = content_get_source_data(feat.object, &size);
	}
	if (data != NULL && size > 0) {
		/* a leaf name from the url, made safe */
		leaf = strncmp(url, "data:", 5) == 0 ? "image" : url;
		q = strrchr(leaf, '/');
		if (q != NULL && q[1] != '\0')
			leaf = q + 1;
		for (; *leaf != '\0' && *leaf != '?' && *leaf != '#' &&
			     n < 60; leaf++) {
			char c = *leaf;
			if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
			    (c >= '0' && c <= '9') || c == '-' || c == '_' ||
			    (c == '.' && n > 0))
				name[n++] = c;
		}
		if (n == 0) {
			strcpy(name, "image");
			n = 5;
		}
		name[n] = '\0';
		if (strchr(name, '.') == NULL) {
			lwc_string *mime = content_get_mime_type(feat.object);
			const char *m = mime ? lwc_string_data(mime) : "";
			strcat(name, strstr(m, "png") ? ".png" :
			       strstr(m, "gif") ? ".gif" :
			       strstr(m, "webp") ? ".webp" :
			       strstr(m, "svg") ? ".svg" :
			       strstr(m, "bmp") ? ".bmp" : ".jpg");
			if (mime != NULL)
				lwc_string_unref(mime);
		}
		/* never overwrite: name-1.ext, name-2.ext ... */
		snprintf(path, sizeof path, "%s/%s", dir, name);
		for (i = 1; access(path, F_OK) == 0 && i < 1000; i++) {
			char *dot = strrchr(name, '.');
			snprintf(path, sizeof path, "%s/%.*s-%d%s", dir,
				 (int)(dot - name), name, i, dot);
		}
		{
			FILE *f = fopen(path, "wb");
			if (f != NULL) {
				ok = fwrite(data, 1, size, f) == size;
				if (fclose(f) != 0)
					ok = false;
				if (!ok)
					unlink(path);
			}
		}
	}
	snprintf(json, sizeof json, "{\"op\":\"");
	ctx_json_esc(json, sizeof json, op != NULL ? op : "");
	strcat(json, ok ? "\",\"ok\":true,\"path\":\"" :
	       "\",\"ok\":false,\"path\":\"");
	ctx_json_esc(json, sizeof json, ok ? path : "");
	strcat(json, "\",\"url\":\"");
	if (strlen(url) < 900)
		ctx_json_esc(json, sizeof json, url);
	strcat(json, "\"}");
	webos_js_call("imageSaved", json);
}

/* the menu is about to be for this place in the page: is it a text field */
static void selmenu_field(const struct browser_window_features *feat)
{
	selmenu.editable = feat->form_features == CTX_FORM_TEXT;
	selmenu.empty = feat->text_empty;
	selmenu.secret = feat->text_secret;
	selmenu.all = false;
}

/* a word of a text field was selected by tapping it twice: the menu */
static void double_tap_menu(struct gui_window *gw, int x, int y,
		int fx, int fy)
{
	struct browser_window_features feat;

	memset(&feat, 0, sizeof(feat));
	browser_window_get_features(gw->bw, x, y, &feat);
	if (feat.form_features != CTX_FORM_TEXT || feat.text_empty ||
	    !(browser_window_get_editor_flags(gw->bw) & BW_EDITOR_CAN_COPY))
		return;
	selmenu_hide();
	selmenu_forget_link();
	selmenu.url = false;
	selmenu.copy_only = false;
	selmenu_field(&feat);
	selmenu_show(gw, fx, fy);
}

static void touch_longpress(void *p)
{
	struct gui_window *gw = touch.gw;
	struct browser_widget_s *bwidget;
	struct browser_window_features feat;
	int x, y;

	if (touch.state != TOUCH_DOWN || gw == NULL)
		return;

	taphl_off(NULL);
	bwidget = fbtk_get_userpw(touch.widget);
	x = touch.sx + bwidget->scrollx;
	y = touch.sy + bwidget->scrolly + bwidget->lift;
	if (touch.page_may) {
		/* something to drag, held before it is moved */
		webos_note_activation();
		if (browser_window_webos_touch(gw->bw, 0, x, y, x, y) == 1) {
			touch.state = TOUCH_PAGE;
			return;
		}
		browser_window_webos_touch(gw->bw, 3, x, y, x, y);
		touch.page_may = false;
	}
	touch.state = TOUCH_LEGACY;

	selmenu_hide();
	selmenu_forget_link();
	selmenu.url = false;
	selmenu.copy_only = false;
	memset(&feat, 0, sizeof(feat));
	browser_window_get_features(gw->bw, x, y, &feat);
	selmenu_field(&feat);
	if (!selmenu.editable &&
	    ctx_menu_open(gw, x, y, fbtk_get_absx(touch.widget) + touch.sx,
			  fbtk_get_absy(touch.widget) + touch.sy, &feat)) {
		/* the card shows the menu: the lift does nothing */
		touch.state = TOUCH_HELD;
		return;
	}
	if (feat.link != NULL)
		selmenu.link = nsurl_ref(feat.link);

	if (selmenu.editable) {
		/* a text field: focus it and put the caret here first */
		browser_window_mouse_click(gw->bw, BROWSER_MOUSE_PRESS_1, x, y);
		browser_window_mouse_click(gw->bw, BROWSER_MOUSE_CLICK_1, x, y);
	}
	/* all of a one line field, else the word under the finger */
	selmenu.all = selmenu.editable && !feat.text_lines;
	browser_window_mouse_click(gw->bw, selmenu.all ?
			BROWSER_MOUSE_TRIPLE_CLICK :
			BROWSER_MOUSE_DOUBLE_CLICK, x, y);

	/* moving the finger now adjusts the selection */
	gui_drag.state = GUI_DRAG_PRESSED;
	gui_drag.button = 2;
	gui_drag.x = x;
	gui_drag.y = y;
}

static void touch_release_grab(void)
{
	if (touch.grabbed) {
		fbtk_tgrab_pointer(touch.widget);
		touch.grabbed = false;
	}
}

/*
 * Pinch zoom.
 *
 * While the fingers move, a snapshot of the page is scaled about the
 * pinch midpoint, which is instant. When a finger lifts the real scale
 * is applied once, keeping the document point that was under the
 * starting midpoint under the final midpoint.
 */
#define PINCH_MIN 0.5f
#define PINCH_MAX 4.0f
#define PINCH_FILL 0xFFD8D8D8

static struct {
	bool active;
	struct gui_window *gw;
	int f1x, f1y, f2x, f2y;     /* finger positions, widget relative */
	float d0;                   /* starting finger distance */
	float c0x, c0y;             /* starting midpoint */
	float cx, cy;               /* current midpoint */
	float s0;                   /* starting scale */
	float smin;                 /* smallest: the page fits the width */
	float sfit;                 /* the scale the page fits the width at */
	float ratio;                /* current zoom relative to s0 */
	uint32_t *snap;             /* page area at the start */
	int w, h;
	/* scroll to apply once the zoomed layout is known */
	bool scroll_pending;
	int want_x, want_y;
} pinch;

static void webos_set_scroll(struct gui_window *gw, int x, int y)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(gw->browser);
	int cw, ch;
	int w = fbtk_get_width(gw->browser);
	int h = fbtk_get_height(gw->browser);

	browser_window_get_extents(gw->bw, true, &cw, &ch);
	if (x > cw - w)
		x = cw - w;
	if (y > ch - h)
		y = ch - h;
	if (x < 0)
		x = 0;
	if (y < 0)
		y = 0;
	bwidget->panx = bwidget->pany = 0;
	bwidget->pan_required = false;
	bwidget->scrollx = x;
	bwidget->scrolly = y;
	fbtk_set_scroll_position(gw->hscroll, x);
	fbtk_set_scroll_position(gw->vscroll, y);
	fbtk_request_redraw(gw->browser);
	framebuffer_schedule(SCROLL_REST_MS, webos_scroll_rest, gw);
}

static void pinch_render(void)
{
	nsfb_t *nsfb = fbtk_get_nsfb(pinch.gw->browser);
	int ax = fbtk_get_absx(pinch.gw->browser);
	int ay = fbtk_get_absy(pinch.gw->browser);
	nsfb_bbox_t box = { ax, ay, ax + pinch.w, ay + pinch.h };
	uint8_t *fb;
	int linelen;
	int x, y;
	int32_t step = (int32_t)(65536.0f / pinch.ratio);
	int32_t qx0 = (int32_t)((pinch.c0x - pinch.cx / pinch.ratio) * 65536.0f);

	if (pinch.snap == NULL || !kept_fits(nsfb, &box) ||
	    nsfb_get_buffer(nsfb, &fb, &linelen) != 0)
		return;

	nsfb_claim(nsfb, &box);
	for (y = 0; y < pinch.h; y++) {
		uint32_t *dst = (uint32_t *)(fb + (ay + y) * linelen) + ax;
		int qy = (int)floorf(pinch.c0y + (y - pinch.cy) / pinch.ratio);
		const uint32_t *src;
		int32_t qx = qx0;

		if (qy < 0 || qy >= pinch.h) {
			for (x = 0; x < pinch.w; x++)
				dst[x] = PINCH_FILL;
			continue;
		}
		src = pinch.snap + qy * pinch.w;
		for (x = 0; x < pinch.w; x++, qx += step) {
			int ix = qx >> 16;
			dst[x] = (ix >= 0 && ix < pinch.w) ? src[ix] : PINCH_FILL;
		}
	}
	nsfb_update(nsfb, &box);
}

static void pinch_update(void)
{
	float dx = pinch.f2x - pinch.f1x;
	float dy = pinch.f2y - pinch.f1y;
	float d = sqrtf(dx * dx + dy * dy);
	float s;

	pinch.ratio = d / pinch.d0;
	s = pinch.s0 * pinch.ratio;
	if (s < pinch.smin)
		pinch.ratio = pinch.smin / pinch.s0;
	if (s > PINCH_MAX)
		pinch.ratio = PINCH_MAX / pinch.s0;
	pinch.cx = (pinch.f1x + pinch.f2x) / 2.0f;
	pinch.cy = (pinch.f1y + pinch.f2y) / 2.0f;
	pinch_render();
}

static void pinch_start(int f2x, int f2y)
{
	struct gui_window *gw = touch.gw;
	nsfb_t *nsfb = fbtk_get_nsfb(gw->browser);
	int ax = fbtk_get_absx(gw->browser);
	int ay = fbtk_get_absy(gw->browser);
	enum nsfb_format_e fmt;
	uint8_t *fb;
	int linelen;
	float dx, dy;
	int y;

	framebuffer_schedule(-1, touch_longpress, NULL);
	touch_stop_kinetic();
	sbi_hide();
	taphl_off(NULL);
	touch.state = TOUCH_PINCH;

	pinch.gw = gw;
	pinch.f1x = touch.lx;
	pinch.f1y = touch.ly;
	pinch.f2x = f2x - ax;
	pinch.f2y = f2y - ay;
	dx = pinch.f2x - pinch.f1x;
	dy = pinch.f2y - pinch.f1y;
	pinch.d0 = sqrtf(dx * dx + dy * dy);
	if (pinch.d0 < 20)
		pinch.d0 = 20;
	pinch.c0x = pinch.cx = (pinch.f1x + pinch.f2x) / 2.0f;
	pinch.c0y = pinch.cy = (pinch.f1y + pinch.f2y) / 2.0f;
	pinch.s0 = browser_window_get_scale(gw->bw);
	pinch.ratio = 1;
	pinch.w = fbtk_get_width(gw->browser);
	pinch.h = fbtk_get_height(gw->browser);
	/* as the stock browser: zoom out no further than the whole width
	 * of the page on screen (the layout itself never changes) */
	{
		int cw = 0, ch = 0;
		pinch.smin = 1.0f;
		if (browser_window_get_extents(gw->bw, false, &cw, &ch) ==
		    NSERROR_OK && cw > pinch.w)
			pinch.smin = (float)pinch.w / cw;
		pinch.sfit = pinch.smin;
		if (pinch.smin < PINCH_MIN)
			pinch.smin = PINCH_MIN;
		if (pinch.smin > pinch.s0)
			pinch.smin = pinch.s0;
	}

	/* snapshot the page (32bpp surfaces only; otherwise no preview) */
	free(pinch.snap);
	pinch.snap = NULL;
	nsfb_get_geometry(nsfb, NULL, NULL, &fmt);
	if ((fmt == NSFB_FMT_XBGR8888 || fmt == NSFB_FMT_ABGR8888 ||
	     fmt == NSFB_FMT_XRGB8888 || fmt == NSFB_FMT_ARGB8888) &&
	    nsfb_get_buffer(nsfb, &fb, &linelen) == 0) {
		pinch.snap = malloc(pinch.w * pinch.h * 4);
		if (pinch.snap != NULL) {
			for (y = 0; y < pinch.h; y++) {
				memcpy(pinch.snap + y * pinch.w,
				       fb + (ay + y) * linelen + ax * 4,
				       pinch.w * 4);
			}
		}
	}
	pinch.active = true;
	webos_pinching = true;
}

/* finger2_up: the second finger lifted while the first is still down */
static void pinch_end(bool finger2_up)
{
	struct gui_window *gw = pinch.gw;
	struct browser_widget_s *bwidget = fbtk_get_userpw(gw->browser);
	float s1 = pinch.s0 * pinch.ratio;
	float docx, docy;

	pinch.active = false;
	webos_pinching = false;
	free(pinch.snap);
	pinch.snap = NULL;

	/* close to the page fitting the width (or to 100%): snap to it,
	 * as a near miss leaves a sliver of sideways scrolling */
	if (fabsf(s1 - pinch.sfit) < 0.10f * pinch.sfit)
		s1 = pinch.sfit;
	else if (fabsf(s1 - 1.0f) < 0.10f)
		s1 = 1.0f;

	/* document point under the starting midpoint */
	docx = (bwidget->scrollx + bwidget->panx + pinch.c0x) / pinch.s0;
	docy = (bwidget->scrolly + bwidget->pany + bwidget->lift +
			pinch.c0y) / pinch.s0;

	if (fabsf(s1 - pinch.s0) > 0.001f)
		browser_window_set_scale(gw->bw, s1, true);
	s1 = browser_window_get_scale(gw->bw);

	pinch.want_x = (int)(docx * s1 - pinch.cx);
	pinch.want_y = (int)(docy * s1 - pinch.cy) - bwidget->lift;
	pinch.scroll_pending = true;
	webos_set_scroll(gw, pinch.want_x, pinch.want_y);

	if (finger2_up) {
		/* carry on panning with the remaining finger */
		touch.state = TOUCH_PAN;
		touch.lx = pinch.f1x;
		touch.ly = pinch.f1y;
		touch.vx = touch.vy = 0;
		nsu_getmonotonic_ms(&touch.lt);
	} else {
		touch_release_grab();
		touch.state = TOUCH_NONE;
	}
}

/* second finger event from libnsfb */
static void webos_touch2_event(void)
{
	if (nsfb_touch2.down) {
		if (pinch.active) {
			pinch.f2x = nsfb_touch2.x -
				fbtk_get_absx(pinch.gw->browser);
			pinch.f2y = nsfb_touch2.y -
				fbtk_get_absy(pinch.gw->browser);
			pinch_update();
		} else if (touch.gw != NULL &&
			   (touch.state == TOUCH_DOWN ||
			    touch.state == TOUCH_PAN)) {
			pinch_start(nsfb_touch2.x, nsfb_touch2.y);
		}
	} else if (pinch.active) {
		pinch_end(true);
	}
}
#endif

/* called back when click in browser window */
static int
fb_browser_window_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;
	struct browser_widget_s *bwidget = fbtk_get_userpw(widget);
	browser_mouse_state mouse;
	int x = cbi->x + bwidget->scrollx;
	int y = cbi->y + bwidget->scrolly + bwidget->lift;
	uint64_t time_now;
	static struct {
		enum { CLICK_SINGLE, CLICK_DOUBLE, CLICK_TRIPLE } type;
		uint64_t time;
#ifdef __webos__
		int x, y;
#endif
	} last_click;

	if (cbi->event->type != NSFB_EVENT_KEY_DOWN &&
	    cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	NSLOG(netsurf, DEEPDEBUG, "browser window clicked at %d,%d",
			cbi->x, cbi->y);

#ifdef __webos__
	if (cbi->event->value.keycode == NSFB_KEY_MOUSE_1) {
		if (cbi->event->type == NSFB_EVENT_KEY_DOWN) {
			touch_stop_kinetic();
			selmenu_hide();
			if (card_menu_open) {
				/* a touch on the page closes the card's menus */
				card_menu_open = false;
				webos_js_call("closeMenus", "");
			}
			{
				/* a finger on a selection arrow drags it */
				int end = selh_hit(gw, cbi->x, cbi->y);
				if (end >= 0) {
					touch.state = TOUCH_HANDLE;
					touch.gw = gw;
					touch.widget = widget;
					selh.drag = end;
					selh.gdx = cbi->x - selh.px[end];
					selh.gdy = cbi->y - (selh.py[end] +
						selh.ph[end] / 2);
					if (!touch.grabbed)
						touch.grabbed =
						    fbtk_tgrab_pointer(widget);
					return 1;
				}
			}
			touch.state = TOUCH_DOWN;
			touch.gw = gw;
			touch.widget = widget;
			touch.sx = touch.lx = cbi->x;
			touch.sy = touch.ly = cbi->y;
			touch.cx = x;
			touch.cy = y;
			touch.vx = touch.vy = 0;
			touch.rx = touch.ry = 0;
			nsu_getmonotonic_ms(&touch.lt);
			if (!touch.grabbed)
				touch.grabbed = fbtk_tgrab_pointer(widget);
			framebuffer_schedule(TOUCH_LONGPRESS,
					     touch_longpress, NULL);
			taphl_down(gw, x, y);
			touch.page_may = browser_window_webos_touch(gw->bw,
					-1, x, y, x, y) != 0;
			return 1;
		}

		/* finger lifted */
		framebuffer_schedule(-1, touch_longpress, NULL);
		switch (touch.state) {
		case TOUCH_DOWN:
			if (selh.on && selh.gw == gw) {
				/* a tap away from a selection ends it */
				touch_release_grab();
				touch.state = TOUCH_NONE;
				selh_clear(true);
				return 1;
			}
			/* a tap: press now, the click follows below */
			webos_note_activation();
			touch_release_grab();
			touch.state = TOUCH_NONE;
			taphl_tap();
			browser_window_mouse_track(gw->bw, 0, x, y);
			browser_window_mouse_click(gw->bw,
					BROWSER_MOUSE_PRESS_1, x, y);
			gui_drag.state = GUI_DRAG_PRESSED;
			gui_drag.button = 1;
			gui_drag.x = x;
			gui_drag.y = y;
			break;

		case TOUCH_PAN:
			touch_release_grab();
			touch.state = TOUCH_NONE;
			{
				uint64_t now;
				nsu_getmonotonic_ms(&now);
				/* only fling if the finger was still moving */
				if ((now - touch.lt) < 80 &&
				    (touch.vx * touch.vx +
				     touch.vy * touch.vy) > 0.01f) {
					touch.kinetic = true;
					touch.kinetic_start = true;
					framebuffer_schedule(KINETIC_TICK,
						touch_kinetic_step, NULL);
				}
			}
			return 1;

		case TOUCH_LEGACY:
			/* end of a long press (text selection) */
			touch_release_grab();
			touch.state = TOUCH_NONE;
			if (gui_drag.state == GUI_DRAG_DRAG) {
				if (gui_drag.grabbed_pointer) {
					fbtk_tgrab_pointer(widget);
					gui_drag.grabbed_pointer = false;
				}
				browser_window_mouse_track(gw->bw, 0, x, y);
			}
			gui_drag.state = GUI_DRAG_NONE;
			if (selmenu.editable) {
				selmenu_show(gw, cbi->x, cbi->y);
			} else if (browser_window_get_editor_flags(gw->bw) &
				   BW_EDITOR_CAN_COPY) {
				/* page text: arrows at its ends to change it,
				 * and Copy, as the webOS browser */
				selh.gw = gw;
				selh.on = true;
				selh.drag = -1;
				fbtk_request_redraw(gw->browser);
				selh_menu(gw);
			}
			return 1;

		case TOUCH_PAGE:
			touch_release_grab();
			touch.state = TOUCH_NONE;
			webos_note_activation();
			browser_window_webos_touch(gw->bw, 2, x, y, x, y);
			return 1;

		case TOUCH_HELD:
			touch_release_grab();
			touch.state = TOUCH_NONE;
			return 1;

		case TOUCH_HANDLE:
			/* an arrow let go: Copy comes back */
			touch_release_grab();
			touch.state = TOUCH_NONE;
			selh.drag = -1;
			selh_menu(gw);
			return 1;

		case TOUCH_PINCH:
			if (pinch.active)
				pinch_end(false);
			touch_release_grab();
			touch.state = TOUCH_NONE;
			return 1;

		default:
			break;
		}
	}
#endif

	switch (cbi->event->type) {
	case NSFB_EVENT_KEY_DOWN:
		switch (cbi->event->value.keycode) {
		case NSFB_KEY_MOUSE_1:
			browser_window_mouse_click(gw->bw,
					BROWSER_MOUSE_PRESS_1, x, y);
			gui_drag.state = GUI_DRAG_PRESSED;
			gui_drag.button = 1;
			gui_drag.x = x;
			gui_drag.y = y;
			break;

		case NSFB_KEY_MOUSE_3:
			browser_window_mouse_click(gw->bw,
					BROWSER_MOUSE_PRESS_2, x, y);
			gui_drag.state = GUI_DRAG_PRESSED;
			gui_drag.button = 2;
			gui_drag.x = x;
			gui_drag.y = y;
			break;

		case NSFB_KEY_MOUSE_4:
			/* scroll up */
			if (browser_window_scroll_at_point(gw->bw,
							   x, y,
							   0, -100) == false)
				widget_scroll_y(gw, -100, false);
			break;

		case NSFB_KEY_MOUSE_5:
			/* scroll down */
			if (browser_window_scroll_at_point(gw->bw,
							   x, y,
							   0, 100) == false)
				widget_scroll_y(gw, 100, false);
			break;

		default:
			break;

		}

		break;
	case NSFB_EVENT_KEY_UP:

		mouse = 0;
		nsu_getmonotonic_ms(&time_now);

		switch (cbi->event->value.keycode) {
		case NSFB_KEY_MOUSE_1:
			if (gui_drag.state == GUI_DRAG_DRAG) {
				/* End of a drag, rather than click */

				if (gui_drag.grabbed_pointer) {
					/* need to ungrab pointer */
					fbtk_tgrab_pointer(widget);
					gui_drag.grabbed_pointer = false;
				}

				gui_drag.state = GUI_DRAG_NONE;

				/* Tell core */
				browser_window_mouse_track(gw->bw, 0, x, y);
				break;
			}
			/* This is a click;
			 * clear PRESSED state and pass to core */
			gui_drag.state = GUI_DRAG_NONE;
			mouse = BROWSER_MOUSE_CLICK_1;
			break;

		case NSFB_KEY_MOUSE_3:
			if (gui_drag.state == GUI_DRAG_DRAG) {
				/* End of a drag, rather than click */
				gui_drag.state = GUI_DRAG_NONE;

				if (gui_drag.grabbed_pointer) {
					/* need to ungrab pointer */
					fbtk_tgrab_pointer(widget);
					gui_drag.grabbed_pointer = false;
				}

				/* Tell core */
				browser_window_mouse_track(gw->bw, 0, x, y);
				break;
			}
			/* This is a click;
			 * clear PRESSED state and pass to core */
			gui_drag.state = GUI_DRAG_NONE;
			mouse = BROWSER_MOUSE_CLICK_2;
			break;

		default:
			break;

		}

		/* Determine if it's a double or triple click, allowing
		 * 0.5 seconds (500ms) between clicks
		 */
		if ((time_now < (last_click.time + 500)) &&
#ifdef __webos__
		    /* (quick taps on two things are not one double tap) */
		    abs(cbi->x - last_click.x) < 40 &&
		    abs(cbi->y - last_click.y) < 40 &&
#endif
		    (cbi->event->value.keycode != NSFB_KEY_MOUSE_4) &&
		    (cbi->event->value.keycode != NSFB_KEY_MOUSE_5)) {
			if (last_click.type == CLICK_SINGLE) {
				/* Set double click */
				mouse |= BROWSER_MOUSE_DOUBLE_CLICK;
				last_click.type = CLICK_DOUBLE;

			} else if (last_click.type == CLICK_DOUBLE) {
				/* Set triple click */
				mouse |= BROWSER_MOUSE_TRIPLE_CLICK;
				last_click.type = CLICK_TRIPLE;
			} else {
				/* Set normal click */
				last_click.type = CLICK_SINGLE;
			}
		} else {
			last_click.type = CLICK_SINGLE;
		}

		if (mouse) {
			browser_window_mouse_click(gw->bw, mouse, x, y);
		}
#ifdef __webos__
		if (last_click.type == CLICK_DOUBLE &&
		    (mouse & BROWSER_MOUSE_CLICK_1))
			double_tap_menu(gw, x, y, cbi->x, cbi->y);
		last_click.x = cbi->x;
		last_click.y = cbi->y;
#endif

		last_click.time = time_now;

		break;
	default:
		break;

	}
	return 1;
}

/* called back when movement in browser window */
static int
fb_browser_window_move(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	browser_mouse_state mouse = 0;
	struct gui_window *gw = cbi->context;
	struct browser_widget_s *bwidget = fbtk_get_userpw(widget);
	int x = cbi->x + bwidget->scrollx;
	int y = cbi->y + bwidget->scrolly + bwidget->lift;

#ifdef __webos__
	if (touch.state == TOUCH_HANDLE) {
		selh_move(gw, cbi->x, cbi->y);
		return 0;
	}
	if (touch.state == TOUCH_PINCH) {
		if (pinch.active) {
			pinch.f1x = cbi->x;
			pinch.f1y = cbi->y;
			pinch_update();
		}
		return 0;
	}
	if (touch.state == TOUCH_DOWN &&
	    (abs(cbi->x - touch.sx) > TOUCH_SLOP ||
	     abs(cbi->y - touch.sy) > TOUCH_SLOP)) {
		framebuffer_schedule(-1, touch_longpress, NULL);
		taphl_off(NULL);
		touch.state = TOUCH_PAN;
		if (touch.page_may && !in_script_input) {
			int fx = touch.sx + bwidget->scrollx;
			int fy = touch.sy + bwidget->scrolly + bwidget->lift;
			if (browser_window_webos_touch(gw->bw, 0, x, y,
					fx, fy) == 1)
				touch.state = TOUCH_PAGE;
			else
				browser_window_webos_touch(gw->bw, 3, x, y,
						fx, fy);
			return 0;
		}
	}
	if (touch.state == TOUCH_PAGE) {
		if (!in_script_input)
			browser_window_webos_touch(gw->bw, 1, x, y, x, y);
		return 0;
	}
	if (touch.state == TOUCH_PAN) {
		uint64_t now;
		int dx = touch.lx - cbi->x;
		int dy = touch.ly - cbi->y;
		float dt;

		nsu_getmonotonic_ms(&now);
		dt = (float)(now - touch.lt);
		if (dt < 1)
			dt = 1;
		/* smoothed velocity in the scroll direction */
		touch.vx = 0.6f * (dx / dt) + 0.4f * touch.vx;
		touch.vy = 0.6f * (dy / dt) + 0.4f * touch.vy;
		touch.lt = now;
		touch.lx = cbi->x;
		touch.ly = cbi->y;
		touch_scroll(gw, dx, dy);
		return 0;
	}
	if (touch.state == TOUCH_DOWN || touch.state == TOUCH_HELD) {
		return 0;
	}
	if (in_script_input)
		return 0;
#endif

	if (gui_drag.state == GUI_DRAG_PRESSED &&
			(abs(x - gui_drag.x) > 5 ||
			 abs(y - gui_drag.y) > 5)) {
		/* Drag started */
		if (gui_drag.button == 1) {
			browser_window_mouse_click(gw->bw,
					BROWSER_MOUSE_DRAG_1,
					gui_drag.x, gui_drag.y);
		} else {
			browser_window_mouse_click(gw->bw,
					BROWSER_MOUSE_DRAG_2,
					gui_drag.x, gui_drag.y);
		}
		gui_drag.grabbed_pointer = fbtk_tgrab_pointer(widget);
		gui_drag.state = GUI_DRAG_DRAG;
	}

	if (gui_drag.state == GUI_DRAG_DRAG) {
		/* set up mouse state */
		mouse |= BROWSER_MOUSE_DRAG_ON;

		if (gui_drag.button == 1)
			mouse |= BROWSER_MOUSE_HOLDING_1;
		else
			mouse |= BROWSER_MOUSE_HOLDING_2;
	}

	browser_window_mouse_track(gw->bw, mouse, x, y);

	return 0;
}


#ifdef __webos__
static void webos_url_take_char(struct gui_window *gw, int ucs4);
extern bool html_has_password_field(struct hlcache_handle *h);
/* something was typed into a field of this page */
static bool webos_page_typed;
#endif

static int
fb_browser_window_input(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;
	static fbtk_modifier_type modifier = FBTK_MOD_CLEAR;
	int ucs4 = -1;

	NSLOG(netsurf, INFO, "got value %d", cbi->event->value.keycode);
#ifdef __webos__
	if (webos_is_paste_key(cbi->event))
		return 0;
	if (cbi->event->type == NSFB_EVENT_KEY_DOWN)
		webos_note_activation();
	/* a key typed: the keys held now (a release may have gone to the
	 * address bar) */
	if (cbi->event->type == NSFB_EVENT_KEY_DOWN &&
	    cbi->event->value.keycode != NSFB_KEY_LSHIFT &&
	    cbi->event->value.keycode != NSFB_KEY_RSHIFT &&
	    cbi->event->value.keycode != NSFB_KEY_LCTRL &&
	    cbi->event->value.keycode != NSFB_KEY_RCTRL)
		modifier = webos_key_mods();
#endif

	switch (cbi->event->type) {
	case NSFB_EVENT_KEY_DOWN:
		switch (cbi->event->value.keycode) {

		case NSFB_KEY_DELETE:
			browser_window_key_press(gw->bw, NS_KEY_DELETE_RIGHT);
			break;

		case NSFB_KEY_PAGEUP:
			if (browser_window_key_press(gw->bw,
					NS_KEY_PAGE_UP) == false)
				widget_scroll_y(gw, -fbtk_get_height(
						gw->browser), false);
			break;

		case NSFB_KEY_PAGEDOWN:
			if (browser_window_key_press(gw->bw,
					NS_KEY_PAGE_DOWN) == false)
				widget_scroll_y(gw, fbtk_get_height(
						gw->browser), false);
			break;

		case NSFB_KEY_RIGHT:
			if (modifier & FBTK_MOD_RCTRL ||
					modifier & FBTK_MOD_LCTRL) {
				/* CTRL held */
				if (browser_window_key_press(gw->bw,
						NS_KEY_LINE_END) == false)
					widget_scroll_x(gw, INT_MAX, true);

			} else if (modifier & FBTK_MOD_RSHIFT ||
					modifier & FBTK_MOD_LSHIFT) {
				/* SHIFT held */
				if (browser_window_key_press(gw->bw,
						NS_KEY_WORD_RIGHT) == false)
					widget_scroll_x(gw, fbtk_get_width(
						gw->browser), false);

			} else {
				/* no modifier */
				if (browser_window_key_press(gw->bw,
						NS_KEY_RIGHT) == false)
					widget_scroll_x(gw, 100, false);
			}
			break;

		case NSFB_KEY_LEFT:
			if (modifier & FBTK_MOD_RCTRL ||
					modifier & FBTK_MOD_LCTRL) {
				/* CTRL held */
				if (browser_window_key_press(gw->bw,
						NS_KEY_LINE_START) == false)
					widget_scroll_x(gw, 0, true);

			} else if (modifier & FBTK_MOD_RSHIFT ||
					modifier & FBTK_MOD_LSHIFT) {
				/* SHIFT held */
				if (browser_window_key_press(gw->bw,
						NS_KEY_WORD_LEFT) == false)
					widget_scroll_x(gw, -fbtk_get_width(
						gw->browser), false);

			} else {
				/* no modifier */
				if (browser_window_key_press(gw->bw,
						NS_KEY_LEFT) == false)
					widget_scroll_x(gw, -100, false);
			}
			break;

		case NSFB_KEY_UP:
			if (browser_window_key_press(gw->bw,
					NS_KEY_UP) == false)
				widget_scroll_y(gw, -100, false);
			break;

		case NSFB_KEY_DOWN:
			if (browser_window_key_press(gw->bw,
					NS_KEY_DOWN) == false)
				widget_scroll_y(gw, 100, false);
			break;

		case NSFB_KEY_RSHIFT:
			modifier |= FBTK_MOD_RSHIFT;
			break;

		case NSFB_KEY_LSHIFT:
			modifier |= FBTK_MOD_LSHIFT;
			break;

		case NSFB_KEY_RCTRL:
			modifier |= FBTK_MOD_RCTRL;
			break;

		case NSFB_KEY_LCTRL:
			modifier |= FBTK_MOD_LCTRL;
			break;

		case NSFB_KEY_MINUS:
		case NSFB_KEY_EQUALS: /* PLUS */
		case NSFB_KEY_0:
			if (modifier & FBTK_MOD_RCTRL ||
					modifier & FBTK_MOD_LCTRL) {
				/* zoom with CTRL held */
				int code = cbi->event->value.keycode;
				browser_window_set_scale(gw->bw,
						code == NSFB_KEY_0 ? 1.0 :
						code == NSFB_KEY_MINUS ?
							-0.1 : 0.1,
						code == NSFB_KEY_0);
				break;
			}
			/* typed without it: a character like any other */
			/* Fall through */

		case NSFB_KEY_y:
		case NSFB_KEY_z:
			if (cbi->event->value.keycode == NSFB_KEY_z &&
					(modifier & FBTK_MOD_RCTRL ||
					 modifier & FBTK_MOD_LCTRL) &&
					(modifier & FBTK_MOD_RSHIFT ||
					 modifier & FBTK_MOD_LSHIFT)) {
				/* Z pressed with CTRL and SHIFT held */
				browser_window_key_press(gw->bw, NS_KEY_REDO);
				break;

			} else if (cbi->event->value.keycode == NSFB_KEY_z &&
					(modifier & FBTK_MOD_RCTRL ||
					 modifier & FBTK_MOD_LCTRL)) {
				/* Z pressed with CTRL held */
				browser_window_key_press(gw->bw, NS_KEY_UNDO);
				break;

			} else if (cbi->event->value.keycode == NSFB_KEY_y &&
					(modifier & FBTK_MOD_RCTRL ||
					 modifier & FBTK_MOD_LCTRL)) {
				/* Y pressed with CTRL held */
				browser_window_key_press(gw->bw, NS_KEY_REDO);
				break;
			}
			/* Z or Y pressed but not undo or redo; */
			/* Fall through */

		default:
#ifdef __webos__
			ucs4 = webos_key_char(cbi->event->value.keycode);
#else
			ucs4 = fbtk_keycode_to_ucs4(cbi->event->value.keycode,
						    modifier);
#endif
			if (ucs4 != -1 &&
			    browser_window_key_press(gw->bw, ucs4)) {
#ifdef __webos__
				webos_page_typed = true;
#endif
			} else if (ucs4 != -1) {
#ifdef __webos__
				/* typing (a hardware keyboard) with no text
				 * field in use: it goes to the address bar,
				 * first letter included.  Space still
				 * scrolls; Ctrl keys are shortcuts.
				 * Not where it may be a password whose field
				 * was missed or has lost the focus: that
				 * would go to the search engine. */
				if (ucs4 > 32 && ucs4 != 127 &&
				    !webos_page_typed &&
				    !html_has_password_field(
					browser_window_get_content(gw->bw)) &&
				    !(modifier & (FBTK_MOD_LCTRL |
						  FBTK_MOD_RCTRL)))
					webos_url_take_char(gw, ucs4);
#endif
			}
			break;
		}
		break;

	case NSFB_EVENT_KEY_UP:
		switch (cbi->event->value.keycode) {
		case NSFB_KEY_RSHIFT:
			modifier &= ~FBTK_MOD_RSHIFT;
			break;

		case NSFB_KEY_LSHIFT:
			modifier &= ~FBTK_MOD_LSHIFT;
			break;

		case NSFB_KEY_RCTRL:
			modifier &= ~FBTK_MOD_RCTRL;
			break;

		case NSFB_KEY_LCTRL:
			modifier &= ~FBTK_MOD_LCTRL;
			break;

		default:
			break;
		}
		break;

	default:
		break;
	}

	return 0;
}

static void
fb_update_back_forward(struct gui_window *gw)
{
	struct browser_window *bw = gw->bw;

	fbtk_set_bitmap(gw->back,
#ifdef __webos__
			webos_back_available(gw) ?
#else
			(browser_window_back_available(bw)) ?
#endif
			&left_arrow : &left_arrow_g);
	fbtk_set_bitmap(gw->forward,
			(browser_window_forward_available(bw)) ?
			&right_arrow : &right_arrow_g);
}

/* left icon click routine */
static int
fb_leftarrow_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;
	struct browser_window *bw = gw->bw;

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	if (browser_window_page_history(bw, -1))
		;
	else if (browser_window_back_available(bw))
		browser_window_history_back(bw, false);
#ifdef __webos__
	else if (gw->next != NULL) {
		nsweb_popup_close(bw);
		return 1;
	}
#endif

	fb_update_back_forward(gw);

	return 1;
}

/* right arrow icon click routine */
static int
fb_rightarrow_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;
	struct browser_window *bw = gw->bw;

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	if (browser_window_page_history(bw, 1))
		;
	else if (browser_window_forward_available(bw))
		browser_window_history_forward(bw, false);

	fb_update_back_forward(gw);
	return 1;

}

/* home icon (webOS action bar): the start page */
static int
fb_home_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	const char *home = webos_home_page();

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;
	/* (from an opened window: that one is done with) */
	if (window_list != NULL && window_list->next != NULL)
		nsweb_popup_close(window_list->bw);
	else
	webos_gui_navigate(home[0] != '\0' ? home : webos_start_url());
	return 1;
}

/* reload icon click routine */
static int
fb_reload_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct browser_window *bw = cbi->context;

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	browser_window_reload(bw, true);
	return 1;
}

#ifdef __webos__
static void webos_progress_finish(struct gui_window *g);
#endif

/* stop icon click routine */
static int
fb_stop_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct browser_window *bw = cbi->context;

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

#ifdef __webos__
	{
		/* what is on the screen does nothing more by itself, be it
		 * the page that was loading or the one before it */
		extern void browser_window_webos_pause(
				struct browser_window *bw, bool pause);
		browser_window_webos_pause(bw, true);
		fprintf(stderr, "stopped by the user\n");
	}
#endif
	browser_window_stop(bw);
#ifdef __webos__
	if (window_list != NULL && window_list->bw == bw)
		webos_progress_finish(window_list);
#endif
	return 0;
}

static int
fb_osk_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

#ifdef __webos__
	webos_keyboard_toggle();
#else
	map_osk();
#endif

	return 0;
}

/* close browser window icon click routine */
static int
fb_close_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	fb_complete = true;

	return 0;
}

static int
fb_scroll_callback(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;

	switch (cbi->type) {
	case FBTK_CBT_SCROLLY:
		widget_scroll_y(gw, cbi->y, true);
		break;

	case FBTK_CBT_SCROLLX:
		widget_scroll_x(gw, cbi->x, true);
		break;

	default:
		break;
	}
	return 0;
}

#ifdef __webos__
#include <ctype.h>
#include <strings.h>

/*
 * Address bar history: as the address is typed, the rest of a site visited
 * before is filled in, selected (typing goes on over it, Enter takes it),
 * and the card lists the pages from history and the bookmarks that match, to
 * be tapped.  Enter goes by what the bar shows: once the filled in part is
 * erased, a word ("wi") is searched for and an address is gone to.
 */
#define UH_MAX 6

struct uh_cand {
	char *disp;		/* the address without scheme and "www." */
	char *url;
	char *title;
	int kind;		/* 3 address prefix, 2 host label, 1 title word */
	unsigned visits;
	time_t last;
};

static struct {
	char typed[256];	/* lower case, scheme and "www." stripped */
	size_t tl;
	struct uh_cand c[UH_MAX];
	int n;
	/* the best site the typed text is the start of (inline) */
	char host[256];
	unsigned host_visits;
	/* the site being counted (its pages come one after another) */
	char cur[256];
	unsigned cur_visits;
} uh;

static struct gui_window *uh_gw;
static bool uh_no_inline;	/* the last key typed nothing: no completion */

static const char *uh_strip(const char *s)
{
	if (strncasecmp(s, "https://", 8) == 0)
		s += 8;
	else if (strncasecmp(s, "http://", 7) == 0)
		s += 7;
	if (strncasecmp(s, "www.", 4) == 0)
		s += 4;
	return s;
}

static bool uh_better(const struct uh_cand *a, int kind, unsigned visits,
		time_t last, size_t dl)
{
	if (kind != a->kind)
		return kind > a->kind;
	if (visits != a->visits)
		return visits > a->visits;
	if (dl != strlen(a->disp))
		return dl < strlen(a->disp);
	return last > a->last;
}

/** a bookmark counts as this many visits more */
#define UH_BOOKMARK 5

static bool uh_add(nsurl *url, const char *title, unsigned visits,
		time_t last)
{
	const char *full, *disp, *p;
	lwc_string *hs;
	char host[256];
	size_t dl, hl;
	int kind = 0, i, at;

	full = nsurl_access(url);
	if (strncmp(full, "http://", 7) != 0 &&
	    strncmp(full, "https://", 8) != 0)
		return true;
	disp = uh_strip(full);
	dl = strlen(disp);
	hs = nsurl_get_component(url, NSURL_HOST);
	if (hs == NULL)
		return true;
	hl = lwc_string_length(hs);
	if (hl >= sizeof host)
		hl = sizeof host - 1;
	memcpy(host, lwc_string_data(hs), hl);
	host[hl] = '\0';
	lwc_string_unref(hs);
	p = uh_strip(host);

	if (strncasecmp(disp, uh.typed, uh.tl) == 0) {
		kind = 3;
		/* the site, when what is typed is still within its name */
		if (uh.tl <= strlen(p) &&
		    strncasecmp(p, uh.typed, uh.tl) == 0) {
			if (strcasecmp(uh.cur, p) != 0) {
				snprintf(uh.cur, sizeof uh.cur, "%s", p);
				uh.cur_visits = 0;
			}
			uh.cur_visits += visits;
			if (uh.cur_visits > uh.host_visits) {
				snprintf(uh.host, sizeof uh.host, "%s", p);
				uh.host_visits = uh.cur_visits;
			}
		}
	} else if (strchr(uh.typed, '.') == NULL &&
		   strchr(uh.typed, '/') == NULL) {
		/* the start of a later part of the host name */
		for (i = 0; host[i] != '\0'; i++) {
			if (host[i] == '.' &&
			    strncasecmp(host + i + 1, uh.typed, uh.tl) == 0)
				break;
		}
		if (host[i] != '\0') {
			kind = 2;
		} else if (uh.tl >= 3 && title != NULL) {
			/* a word of the page's title */
			const char *t = title;
			while (*t) {
				if ((t == title || !isalnum((unsigned char)t[-1])) &&
				    strncasecmp(t, uh.typed, uh.tl) == 0) {
					kind = 1;
					break;
				}
				t++;
			}
		}
	}
	if (kind == 0)
		return true;

	/* keep the best UH_MAX, no address twice */
	for (i = 0; i < uh.n; i++)
		if (strcmp(uh.c[i].disp, disp) == 0)
			return true;
	at = uh.n;
	if (uh.n == UH_MAX) {
		/* replace the worst, if this is better */
		int w = 0;
		for (i = 1; i < uh.n; i++)
			if (uh_better(&uh.c[w], uh.c[i].kind, uh.c[i].visits,
				      uh.c[i].last, strlen(uh.c[i].disp)))
				w = i;
		if (!uh_better(&uh.c[w], kind, visits, last, dl))
			return true;
		free(uh.c[w].disp);
		free(uh.c[w].url);
		free(uh.c[w].title);
		at = w;
	} else {
		uh.n++;
	}
	uh.c[at].disp = strdup(disp);
	uh.c[at].url = strdup(full);
	uh.c[at].title = strdup(title != NULL ? title : "");
	uh.c[at].kind = kind;
	uh.c[at].visits = visits;
	uh.c[at].last = last;
	if (uh.c[at].disp == NULL || uh.c[at].url == NULL ||
	    uh.c[at].title == NULL) {
		free(uh.c[at].disp);
		free(uh.c[at].url);
		free(uh.c[at].title);
		uh.c[at] = uh.c[--uh.n];
	}
	return true;
}

static bool uh_entry(nsurl *url, const struct url_data *d)
{
	if (d->visits == 0)
		return true;
	return uh_add(url, d->title, d->visits, d->last_visit);
}

static void uh_bookmark(const char *address, const char *title)
{
	const struct url_data *d;
	nsurl *url;

	if (nsurl_create(address, &url) != NSERROR_OK)
		return;
	d = urldb_get_url_data(url);
	uh_add(url, title[0] != '\0' || d == NULL ? title : d->title,
	       UH_BOOKMARK + (d != NULL ? d->visits : 0),
	       d != NULL ? d->last_visit : 0);
	nsurl_unref(url);
}

static void uh_reset(void)
{
	int i;
	for (i = 0; i < uh.n; i++) {
		free(uh.c[i].disp);
		free(uh.c[i].url);
		free(uh.c[i].title);
	}
	memset(&uh, 0, sizeof uh);
}

/* look text up in the bookmarks and history; false if there is nothing to look up */
static bool uh_match(const char *text)
{
	const char *t;
	size_t i;

	uh_reset();
	while (*text == ' ')
		text++;
	t = uh_strip(text);
	uh.tl = strlen(t);
	if (uh.tl == 0 || uh.tl >= sizeof uh.typed || strchr(t, ' ') != NULL)
		return false;
	for (i = 0; i <= uh.tl; i++)
		uh.typed[i] = tolower((unsigned char)t[i]);
	/* (first: an address is only taken once) */
	webos_bookmarks_each(uh_bookmark);
	urldb_iterate_entries(uh_entry);
	return true;
}

static int uh_cmp(const void *a, const void *b)
{
	const struct uh_cand *x = a, *y = b;
	if (uh_better(x, y->kind, y->visits, y->last, strlen(y->disp)))
		return 1;
	if (uh_better(y, x->kind, x->visits, x->last, strlen(x->disp)))
		return -1;
	return 0;
}

static void uh_close_list(void)
{
	if (uh_list_open) {
		uh_list_open = false;
		webos_js_call("urlSuggest", "");
	}
}

/* after typing in the address bar settles: complete it and list matches */
static void uh_update(void *p)
{
	struct gui_window *gw = uh_gw;
	const char *text;
	char json[4096];
	size_t n;
	int i, px0, px1;

	(void)p;
	if (gw == NULL || gw->url == NULL)
		return;
	if (!fbtk_text_typing_at_end(gw->url) ||
	    (text = fbtk_get_text(gw->url)) == NULL ||
	    !uh_match(text)) {
		uh_close_list();
		return;
	}
	/* (not after erasing: Enter then takes what is left) */
	if (!uh_no_inline && uh.host[0] != '\0' &&
	    strlen(uh.host) > uh.tl) {
		/* what was typed, then the rest of the site's name */
		char full[600];
		snprintf(full, sizeof full, "%s%s", text, uh.host + uh.tl);
		fbtk_text_complete(gw->url, full, strlen(text));
	}
	if (uh.n == 0) {
		uh_close_list();
		return;
	}
	qsort(uh.c, uh.n, sizeof uh.c[0], uh_cmp);
	webos_chrome_pill(&px0, &px1);
	n = snprintf(json, sizeof json, "{\"x\":%d,\"w\":%d,\"y\":%d,\"items\":[",
		     px0, px1 - px0, WEBOS_TOOLBAR_HEIGHT);
	for (i = 0; i < uh.n && n + 1200 < sizeof json; i++) {
		char t[512], u[700];
		t[0] = u[0] = '\0';
		ctx_json_esc(t, sizeof t, uh.c[i].title);
		ctx_json_esc(u, sizeof u, uh.c[i].url);
		n += snprintf(json + n, sizeof json - n,
			      "%s{\"t\":\"%s\",\"u\":\"%s\"}", i ? "," : "",
			      t, u);
	}
	snprintf(json + n, sizeof json - n, "]}");
	uh_list_open = true;
	webos_js_call("urlSuggest", json);
}

/* a key in the address bar */
static fbtk_callback url_text_input;
static int webos_url_input(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	int r, k;

	if (webos_is_paste_key(cbi->event))
		return 0;
	r = url_text_input(widget, cbi);
	if (cbi->event == NULL || cbi->event->type != NSFB_EVENT_KEY_DOWN)
		return r;
	k = cbi->event->value.keycode;
	if (k == NSFB_KEY_RETURN) {
		framebuffer_schedule(-1, uh_update, NULL);
		uh_close_list();
		return r;
	}
	if (k == NSFB_KEY_LSHIFT || k == NSFB_KEY_RSHIFT ||
	    k == NSFB_KEY_LCTRL || k == NSFB_KEY_RCTRL)
		return r;
	uh_gw = cbi->context;
	uh_no_inline = (k == NSFB_KEY_BACKSPACE || k == NSFB_KEY_DELETE ||
			k == NSFB_KEY_LEFT || k == NSFB_KEY_RIGHT ||
			k == NSFB_KEY_HOME || k == NSFB_KEY_END ||
			k == NSFB_KEY_UP || k == NSFB_KEY_DOWN);
	framebuffer_schedule(120, uh_update, NULL);
	return r;
}

/* a character typed at the page, which had no use for it: start editing
 * the address bar with it (everything there is replaced, as when the bar
 * is tapped and typed into) */
static void webos_url_take_char(struct gui_window *gw, int ucs4)
{
	nsfb_event_t ev;
	char buf[8];
	size_t n;

	if (gw == NULL || gw->url == NULL)
		return;
	memset(&ev, 0, sizeof(ev));
	ev.value.keycode = NSFB_KEY_MOUSE_1;
	fbtk_set_focus(gw->url);
	ev.type = NSFB_EVENT_KEY_DOWN;
	fbtk_post_callback(gw->url, FBTK_CBT_CLICK, &ev, 20, 10);
	ev.type = NSFB_EVENT_KEY_UP;
	fbtk_post_callback(gw->url, FBTK_CBT_CLICK, &ev, 20, 10);
	n = utf8_from_ucs4(ucs4, buf);
	buf[n] = '\0';
	fbtk_text_replace_selection(gw->url, buf);
	uh_gw = gw;
	uh_no_inline = false;
	framebuffer_schedule(120, uh_update, NULL);
}
#endif

#ifdef __webos__
static bool url_entered;	/* the address bar is left with Enter */

/* where typed text leads: an address (a bare host name will do), or a
 * search for it when it is just words or a search is asked for */
static nserror address_url(const char *t, bool search, nsurl **url)
{
	enum search_web_omni_flags flags = SEARCH_WEB_OMNI_NONE;

	while (*t == ' ')
		t++;
	if (search || strchr(t, ' ') != NULL ||
	    (strchr(t, '.') == NULL && strchr(t, ':') == NULL &&
	     strncmp(t, "localhost", 9) != 0)) {
		/* words, not an address: always a search (a site
		 * filled in from history is an address by now) */
		flags = SEARCH_WEB_OMNI_SEARCHONLY;
	}
	return search_web_omni(t, flags, url);
}
#endif
static int
fb_url_enter(void *pw, char *text)
{
	struct browser_window *bw = pw;
	nsurl *url;
	nserror error;

#ifdef __webos__
	/* accept bare host names and search terms as well as URLs */
	uh_close_list();
	error = address_url(text, false, &url);
#else
	error = nsurl_create(text, &url);
#endif
	if (error != NSERROR_OK) {
		fb_warn_user("Errorcode:", messages_get_errorcode(error));
	} else {
		browser_window_navigate(bw, url, NULL, BW_NAVIGATE_HISTORY,
				NULL, NULL, NULL);
		nsurl_unref(url);
#ifdef __webos__
		/* the address is done with: the page has the keys now */
		url_entered = true;
		if (webos_gui_url_focused())
			fbtk_set_focus(window_list->browser);
		url_entered = false;
		webos_keyboard_dismiss();
#endif
	}

	return 0;
}

static int
fb_url_move(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	framebuffer_set_cursor(&caret_image);
	return 0;
}

static int
set_ptr_default_move(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	framebuffer_set_cursor(&pointer_image);
	return 0;
}

static int
fb_localhistory_btn_clik(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;

	fb_local_history_present(fbtk, gw->bw);

	return 0;
}


/** Create a toolbar window and populate it with buttons. 
 *
 * The toolbar layout uses a character to define buttons type and position:
 * b - back
 * l - local history
 * f - forward
 * s - stop 
 * r - refresh
 * u - url bar expands to fit remaining space
 * t - throbber/activity indicator
 * c - close the current window
 *
 * The default layout is "blfsrut" there should be no more than a
 * single url bar entry or behaviour will be undefined.
 *
 * @param gw Parent window 
 * @param toolbar_height The height in pixels of the toolbar
 * @param padding The padding in pixels round each element of the toolbar
 * @param frame_col Frame colour.
 * @param toolbar_layout A string defining which buttons and controls
 *                       should be added to the toolbar. May be empty
 *                       string to disable the bar..
 * 
 */
static fbtk_widget_t *
create_toolbar(struct gui_window *gw, 
	       int toolbar_height, 
	       int padding, 
	       colour frame_col,
	       const char *toolbar_layout)
{
	fbtk_widget_t *toolbar;
	fbtk_widget_t *widget;

	int xpos; /* The position of the next widget. */
	int xlhs = 0; /* extent of the left hand side widgets */
	int xdir = 1; /* the direction of movement + or - 1 */
	const char *itmtype; /* type of the next item */

	if (toolbar_layout == NULL) {
		toolbar_layout = NSFB_TOOLBAR_DEFAULT_LAYOUT;
	}

	NSLOG(netsurf, INFO, "Using toolbar layout %s", toolbar_layout);

	itmtype = toolbar_layout;

	/* check for the toolbar being disabled */
	if ((*itmtype == 0) || (*itmtype == 'q')) {
		return NULL;
	}

	toolbar = fbtk_create_window(gw->window, 0, 0, 0, 
				     toolbar_height, 
				     frame_col);

	if (toolbar == NULL) {
		return NULL;
	}

	fbtk_set_handler(toolbar, 
			 FBTK_CBT_POINTERENTER, 
			 set_ptr_default_move, 
			 NULL);


	xpos = padding;

	/* loop proceeds creating widget on the left hand side until
	 * it runs out of layout or encounters a url bar declaration
	 * wherupon it works backwards from the end of the layout
	 * untill the space left is for the url bar
	 */
	while ((itmtype >= toolbar_layout) && 
	       (*itmtype != 0) && 
	       (xdir !=0)) {

		NSLOG(netsurf, INFO, "toolbar adding %c", *itmtype);


		switch (*itmtype) {

		case 'b': /* back */
			widget = fbtk_create_button(toolbar, 
						    (xdir == 1) ? xpos : 
						     xpos - left_arrow.width, 
						    padding, 
						    left_arrow.width, 
						    -padding, 
						    frame_col, 
						    &left_arrow, 
						    fb_leftarrow_click, 
						    gw);
			gw->back = widget; /* keep reference */
			break;

		case 'l': /* local history */
			widget = fbtk_create_button(toolbar,
						    (xdir == 1) ? xpos : 
						     xpos - history_image.width,
						    padding,
						    history_image.width,
						    -padding,
						    frame_col,
						    &history_image,
						    fb_localhistory_btn_clik,
						    gw);
			gw->history = widget;
			break;

		case 'f': /* forward */
			widget = fbtk_create_button(toolbar,
						    (xdir == 1)?xpos : 
						     xpos - right_arrow.width,
						    padding,
						    right_arrow.width,
						    -padding,
						    frame_col,
						    &right_arrow,
						    fb_rightarrow_click,
						    gw);
			gw->forward = widget;
			break;

		case 'c': /* close the current window */
			widget = fbtk_create_button(toolbar,
						    (xdir == 1)?xpos : 
						     xpos - stop_image_g.width,
						    padding,
						    stop_image_g.width,
						    -padding,
						    frame_col,
						    &stop_image_g,
						    fb_close_click,
						    gw->bw);
			gw->close = widget;
			break;

		case 's': /* stop  */
			widget = fbtk_create_button(toolbar,
						    (xdir == 1)?xpos : 
						     xpos - stop_image.width,
						    padding,
						    stop_image.width,
						    -padding,
						    frame_col,
						    &stop_image,
						    fb_stop_click,
						    gw->bw);
			gw->stop = widget;
			break;

		case 'r': /* reload */
			widget = fbtk_create_button(toolbar,
						    (xdir == 1)?xpos : 
						     xpos - reload.width,
						    padding,
						    reload.width,
						    -padding,
						    frame_col,
						    &reload,
						    fb_reload_click,
						    gw->bw);
			gw->reload = widget;
			break;

		case 't': /* throbber/activity indicator */
			widget = fbtk_create_bitmap(toolbar,
						    (xdir == 1)?xpos : 
						     xpos - throbber0.width,
						    padding,
						    throbber0.width,
						    -padding,
						    frame_col, 
						    &throbber0);
			gw->throbber = widget;
			break;


		case 'k': /* system keyboard toggle */
			widget = fbtk_create_button(toolbar,
						    (xdir == 1) ? xpos :
						     xpos - osk_image.width,
						    padding,
						    osk_image.width,
						    -padding,
						    frame_col,
						    &osk_image,
						    fb_osk_click,
						    gw);
			gw->kbd = widget;
			break;

		case 'u': /* url bar*/
			if (xdir == -1) {
				/* met the u going backwards add url
				 * now we know available extent 
				 */ 

				widget = fbtk_create_writable_text(toolbar,
						   xlhs,
						   padding,
						   xpos - xlhs,
						   -padding,
						   FB_COLOUR_WHITE,
						   FB_COLOUR_BLACK,
						   true,
						   fb_url_enter,
						   gw->bw);

				fbtk_set_handler(widget, 
						 FBTK_CBT_POINTERENTER, 
						 fb_url_move, gw->bw);

				gw->url = widget; /* keep reference */

				/* toolbar is complete */
				xdir = 0;
				break;
			}
			/* met url going forwards, note position and
			 * reverse direction 
			 */
			itmtype = toolbar_layout + strlen(toolbar_layout);
			xdir = -1;
			xlhs = xpos;
			xpos = (2 * fbtk_get_width(toolbar));
			widget = toolbar;
			break;

		default:
			widget = NULL;
			xdir = 0;
			NSLOG(netsurf, INFO,
			      "Unknown element %c in toolbar layout",
			      *itmtype);
		        break;

		}

		if (widget != NULL) {
			xpos += (xdir * (fbtk_get_width(widget) + padding));
		}

		NSLOG(netsurf, INFO, "xpos is %d", xpos);

		itmtype += xdir;
	}

	fbtk_set_mapping(toolbar, true);

	return toolbar;
}


/** Resize a toolbar.
 *
 * @param gw Parent window
 * @param toolbar_height The height in pixels of the toolbar
 * @param padding The padding in pixels round each element of the toolbar
 * @param toolbar_layout A string defining which buttons and controls
 *                       should be added to the toolbar. May be empty
 *                       string to disable the bar.
 */
static void
resize_toolbar(struct gui_window *gw,
	       int toolbar_height,
	       int padding,
	       const char *toolbar_layout)
{
	fbtk_widget_t *widget;

	int xpos; /* The position of the next widget. */
	int xlhs = 0; /* extent of the left hand side widgets */
	int xdir = 1; /* the direction of movement + or - 1 */
	const char *itmtype; /* type of the next item */
	int x = 0, y = 0, w = 0, h = 0;

	if (gw->toolbar == NULL) {
		return;
	}

	if (toolbar_layout == NULL) {
		toolbar_layout = NSFB_TOOLBAR_DEFAULT_LAYOUT;
	}

	itmtype = toolbar_layout;

	if (*itmtype == 0) {
		return;
	}

	fbtk_set_pos_and_size(gw->toolbar, 0, 0, 0, toolbar_height);

	xpos = padding;

	/* loop proceeds creating widget on the left hand side until
	 * it runs out of layout or encounters a url bar declaration
	 * wherupon it works backwards from the end of the layout
	 * untill the space left is for the url bar
	 */
	while (itmtype >= toolbar_layout && xdir != 0) {

		switch (*itmtype) {
		case 'b': /* back */
			widget = gw->back;
			x = (xdir == 1) ? xpos : xpos - left_arrow.width;
			y = padding;
			w = left_arrow.width;
			h = -padding;
			break;

		case 'l': /* local history */
			widget = gw->history;
			x = (xdir == 1) ? xpos : xpos - history_image.width;
			y = padding;
			w = history_image.width;
			h = -padding;
			break;

		case 'f': /* forward */
			widget = gw->forward;
			x = (xdir == 1) ? xpos : xpos - right_arrow.width;
			y = padding;
			w = right_arrow.width;
			h = -padding;
			break;

		case 'c': /* close the current window */
			widget = gw->close;
			x = (xdir == 1) ? xpos : xpos - stop_image_g.width;
			y = padding;
			w = stop_image_g.width;
			h = -padding;
			break;

		case 's': /* stop  */
			widget = gw->stop;
			x = (xdir == 1) ? xpos : xpos - stop_image.width;
			y = padding;
			w = stop_image.width;
			h = -padding;
			break;

		case 'r': /* reload */
			widget = gw->reload;
			x = (xdir == 1) ? xpos : xpos - reload.width;
			y = padding;
			w = reload.width;
			h = -padding;
			break;

		case 't': /* throbber/activity indicator */
			widget = gw->throbber;
			x = (xdir == 1) ? xpos : xpos - throbber0.width;
			y = padding;
			w = throbber0.width;
			h = -padding;
			break;


		case 'k': /* system keyboard toggle */
			widget = gw->kbd;
			x = (xdir == 1) ? xpos : xpos - osk_image.width;
			y = padding;
			w = osk_image.width;
			h = -padding;
			break;

		case 'u': /* url bar*/
			if (xdir == -1) {
				/* met the u going backwards add url
				 * now we know available extent
				 */
				widget = gw->url;
				x = xlhs;
				y = padding;
				w = xpos - xlhs;
				h = -padding;

				/* toolbar is complete */
				xdir = 0;
				break;
			}
			/* met url going forwards, note position and
			 * reverse direction
			 */
			itmtype = toolbar_layout + strlen(toolbar_layout);
			xdir = -1;
			xlhs = xpos;
			w = fbtk_get_width(gw->toolbar);
			xpos = 2 * w;
			widget = gw->toolbar;
			break;

		default:
			widget = NULL;
		        break;

		}

		if (widget != NULL) {
			if (widget != gw->toolbar)
				fbtk_set_pos_and_size(widget, x, y, w, h);
			xpos += xdir * (w + padding);
		}

		itmtype += xdir;
	}
}

/** Routine called when "stripped of focus" event occours for browser widget.
 *
 * @param widget The widget reciving "stripped of focus" event.
 * @param cbi The callback parameters.
 * @return The callback result.
 */
static int
fb_browser_window_strip_focus(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	fbtk_set_caret(widget, false, 0, 0, 0, NULL);

	return 0;
}

#ifdef __webos__
/* a stock action bar button: tell the app, which shows its menu/panel */
static int
webos_chrome_button_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	char json[96];

	if (cbi->event->type != NSFB_EVENT_KEY_UP)
		return 0;
	snprintf(json, sizeof json, "{\"button\":\"%s\",\"x\":%d}",
		 (const char *)cbi->context,
		 fbtk_get_absx(widget) + WEBOS_CHROME_BUTTON_W / 2);
	webos_js_call("chrome", json);
	return 0;
}

/* leaving the address bar: it shows the page's address again, unless
 * another was typed */
static fbtk_callback url_text_strip;
static void webos_update_lock(struct gui_window *gw, const char *url);
static int webos_url_strip(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	struct gui_window *gw = cbi->context;
	nsurl *u;
	int r = url_text_strip != NULL ? url_text_strip(widget, cbi) : 0;

	uh_close_list();
	if (gw == NULL || gw->bw == NULL)
		return r;
	/* (the page on its way, if one is) */
	u = browser_window_loading_url(gw->bw);
	if (u == NULL)
		u = browser_window_page_url(gw->bw);
	if (u == NULL)
		return r;
	free(gw->url_kept);
	gw->url_kept = NULL;
	{
		/* what was typed or pasted stays, for the user to come back
		 * to, until the page changes; an emptied bar does not */
		const char *t = fbtk_get_text(gw->url);
		const char *p = webos_is_start_page(nsurl_access(u)) ? "" :
				nsurl_access(u);
		if (!url_entered && t != NULL && t[strspn(t, " ")] != '\0' &&
		    strcmp(t, p) != 0 &&
		    (gw->url_kept = strdup(nsurl_access(u))) != NULL) {
			/* (the lock is not about this one) */
			webos_update_lock(gw, "");
			return r;
		}
		fbtk_set_text(gw->url, p);
	}
	webos_update_lock(gw, nsurl_access(u));
	return r;
}

/**
 * Create the webOS style action bar, as the stock browser's:
 *  back, forward, [lock url ...... reload/stop], share, new card, bookmarks
 */
static fbtk_widget_t *
create_webos_toolbar(struct gui_window *gw)
{
	fbtk_widget_t *toolbar;
	int width = fbtk_get_width(gw->window);
	int bh = WEBOS_TOOLBAR_HEIGHT;
	int px0, px1, rx;

	webos_chrome_set_width(width);
	webos_chrome_pill(&px0, &px1);

	toolbar = fbtk_create_window(gw->window, 0, 0, 0, bh, FBTK_CHROME_BG);
	if (toolbar == NULL) {
		return NULL;
	}

	gw->back = fbtk_create_button(toolbar, 8, 0,
			left_arrow.width, bh, FBTK_CHROME_BG,
			&left_arrow, fb_leftarrow_click, gw);
	gw->forward = fbtk_create_button(toolbar, 8 + left_arrow.width, 0,
			right_arrow.width, bh, FBTK_CHROME_BG,
			&right_arrow, fb_rightarrow_click, gw);
	gw->home = fbtk_create_button(toolbar,
			8 + left_arrow.width + right_arrow.width, 0,
			home_image.width, bh, FBTK_CHROME_BG,
			&home_image, fb_home_click, gw);

	/* share, new card, bookmarks: handled by the Enyo side */
	{
		static const char *names[3] = {"share", "newcard", "bookmarks"};
		struct fbtk_bitmap *icons[3] = {
			&share_image, &newcard_image, &bookmarks_image};
		int i, x = width - WEBOS_CHROME_BUTTONS_X;
		for (i = 0; i < 3; i++, x += WEBOS_CHROME_BUTTON_W) {
			gw->right[i] = fbtk_create_button(toolbar, x, 0,
				WEBOS_CHROME_BUTTON_W, bh, FBTK_CHROME_BG,
				icons[i], webos_chrome_button_click,
				(void *)names[i]);
		}
	}
	gw->kbd = NULL;
	gw->history = NULL;

	/* reload (stop while loading) sits inside the right end of the pill */
	rx = px1 - 8 - reload.width;
	gw->reload = fbtk_create_button(toolbar, rx, WEBOS_PILL_Y,
			reload.width, WEBOS_PILL_H, FBTK_CHROME_BG,
			&reload, fb_reload_click, gw->bw);
	gw->stop = NULL;
	gw->throbber = NULL;

	gw->lock = fbtk_create_bitmap(toolbar, px0 + 10, WEBOS_PILL_Y,
			lock_image.width, WEBOS_PILL_H, FBTK_CHROME_BG,
			&lock_image);
	fbtk_set_mapping(gw->lock, false);

	gw->url = fbtk_create_writable_text(toolbar,
			px0 + 16, WEBOS_PILL_Y,
			rx - px0 - 16, WEBOS_URL_H,
			FBTK_CHROME_BG, 0xFFCCCCCC,
			false, fb_url_enter, gw->bw);
	fbtk_set_handler(gw->url, FBTK_CBT_POINTERENTER, fb_url_move, gw->bw);
	url_text_click = fbtk_set_handler(gw->url, FBTK_CBT_CLICK,
					  webos_url_click, gw);
	url_text_input = fbtk_set_handler(gw->url, FBTK_CBT_INPUT,
					  webos_url_input, gw);
	url_text_strip = fbtk_set_handler(gw->url, FBTK_CBT_STRIP_FOCUS,
					  webos_url_strip, gw);

	fbtk_set_mapping(toolbar, true);

	return toolbar;
}


/* the card turned (or was resized): lay the action bar and the page out
 * for the new width; the page is reformatted for it */
static void webos_relayout_window(struct gui_window *gw, int width, int height)
{
	int bh = WEBOS_TOOLBAR_HEIGHT;
	int px0, px1, rx, i;
	const char *t;

	fbtk_set_pos_and_size(gw->window, 0, 0, width, height);
	webos_chrome_set_width(width);
	webos_chrome_pill(&px0, &px1);
	if (gw->toolbar != NULL) {
		fbtk_set_pos_and_size(gw->toolbar, 0, 0, width, bh);
		for (i = 0; i < 3; i++)
			if (gw->right[i] != NULL)
				fbtk_set_pos_and_size(gw->right[i],
					width - WEBOS_CHROME_BUTTONS_X +
					i * WEBOS_CHROME_BUTTON_W, 0,
					WEBOS_CHROME_BUTTON_W, bh);
		rx = px1 - 8 - reload.width;
		if (gw->reload != NULL)
			fbtk_set_pos_and_size(gw->reload, rx, WEBOS_PILL_Y,
					reload.width, WEBOS_PILL_H);
		if (gw->lock != NULL)
			fbtk_set_pos_and_size(gw->lock, px0 + 10, WEBOS_PILL_Y,
					lock_image.width, WEBOS_PILL_H);
		if (gw->url != NULL) {
			fbtk_set_pos_and_size(gw->url, px0 + 16, WEBOS_PILL_Y,
					rx - px0 - 16, WEBOS_URL_H);
			t = fbtk_get_text(gw->url);
			webos_update_lock(gw, t != NULL ? t : "");
		}
	}
	if (gw->browser != NULL) {
		sbi_hide();
	taphl_off(NULL);
		if (fbtk_get_width(gw->browser) != width)
			framebuffer_schedule(100, webos_start_turned, NULL);
		fbtk_set_pos_and_size(gw->browser, 0, bh, width, height - bh);
		browser_window_schedule_reformat(gw->bw);
	}
}

/** show the lock and move the url text for secure pages */
static void
webos_update_lock(struct gui_window *gw, const char *url)
{
	bool secure = (strncmp(url, "https://", 8) == 0);
	int px0, px1, x;

	if (gw->lock == NULL)
		return;

	webos_chrome_pill(&px0, &px1);
	x = secure ? px0 + 10 + lock_image.width : px0 + 16;
	fbtk_set_mapping(gw->lock, secure);
	fbtk_set_pos_and_size(gw->url, x, WEBOS_PILL_Y,
			fbtk_get_absx(gw->reload) - x, WEBOS_URL_H);
	fbtk_request_redraw(gw->toolbar);
}
#endif

static void
create_browser_widget(struct gui_window *gw, int toolbar_height, int furniture_width)
{
	struct browser_widget_s *browser_widget;
	browser_widget = calloc(1, sizeof(struct browser_widget_s));

	gw->browser = fbtk_create_user(gw->window,
				       0,
				       toolbar_height,
				       -furniture_width,
				       -furniture_width,
				       browser_widget);

	fbtk_set_handler(gw->browser, FBTK_CBT_REDRAW, fb_browser_window_redraw, gw);
	fbtk_set_handler(gw->browser, FBTK_CBT_DESTROY, fb_browser_window_destroy, gw);
	fbtk_set_handler(gw->browser, FBTK_CBT_INPUT, fb_browser_window_input, gw);
	fbtk_set_handler(gw->browser, FBTK_CBT_CLICK, fb_browser_window_click, gw);
	fbtk_set_handler(gw->browser, FBTK_CBT_STRIP_FOCUS, fb_browser_window_strip_focus, gw);
	fbtk_set_handler(gw->browser, FBTK_CBT_POINTERMOVE, fb_browser_window_move, gw);
}

static void
resize_browser_widget(struct gui_window *gw, int x, int y,
		int width, int height)
{
	fbtk_set_pos_and_size(gw->browser, x, y, width, height);
	browser_window_schedule_reformat(gw->bw);
}

static void
create_normal_browser_window(struct gui_window *gw, int furniture_width)
{
	fbtk_widget_t *widget;
	fbtk_widget_t *toolbar;
	int statusbar_width = 0;
	int toolbar_height = nsoption_int(fb_toolbar_size);

	NSLOG(netsurf, INFO, "Normal window");

	gw->window = fbtk_create_window(fbtk, 0, 0, 0, 0, 0);

	statusbar_width = nsoption_int(toolbar_status_size) *
		fbtk_get_width(gw->window) / 10000;

	/* toolbar */
#ifdef __webos__
	toolbar = create_webos_toolbar(gw);
	if (0)
#endif
	toolbar = create_toolbar(gw, 
				 toolbar_height, 
#ifdef __webos__
				 4,
#else
				 2,
#endif 
				 FB_FRAME_COLOUR, 
				 nsoption_charp(fb_toolbar_layout));
	gw->toolbar = toolbar;

	/* set the actually created toolbar height */
	if (toolbar != NULL) {
		toolbar_height = fbtk_get_height(toolbar);
	} else {
		toolbar_height = 0;
	}

	/* status bar */
	gw->status = fbtk_create_text(gw->window,
				      0,
				      fbtk_get_height(gw->window) - furniture_width,
				      statusbar_width, furniture_width,
				      FB_FRAME_COLOUR, FB_COLOUR_BLACK,
				      false);
	fbtk_set_handler(gw->status, FBTK_CBT_POINTERENTER, set_ptr_default_move, NULL);

	NSLOG(netsurf, INFO, "status bar %p at %d,%d", gw->status,
	      fbtk_get_absx(gw->status), fbtk_get_absy(gw->status));

	/* create horizontal scrollbar */
	gw->hscroll = fbtk_create_hscroll(gw->window,
					  statusbar_width,
					  fbtk_get_height(gw->window) - furniture_width,
					  fbtk_get_width(gw->window) - statusbar_width - furniture_width,
					  furniture_width,
					  FB_SCROLL_COLOUR,
					  FB_FRAME_COLOUR,
					  fb_scroll_callback,
					  gw);

	/* fill bottom right area */

	if (nsoption_bool(fb_osk) == true) {
		widget = fbtk_create_text_button(gw->window,
						 fbtk_get_width(gw->window) - furniture_width,
						 fbtk_get_height(gw->window) - furniture_width,
						 furniture_width,
						 furniture_width,
						 FB_FRAME_COLOUR, FB_COLOUR_BLACK,
						 fb_osk_click,
						 NULL);
		widget = fbtk_create_button(gw->window,
				fbtk_get_width(gw->window) - furniture_width,
				fbtk_get_height(gw->window) - furniture_width,
				furniture_width,
				furniture_width,
				FB_FRAME_COLOUR,
				&osk_image,
				fb_osk_click,
				NULL);
	} else {
		widget = fbtk_create_fill(gw->window,
					  fbtk_get_width(gw->window) - furniture_width,
					  fbtk_get_height(gw->window) - furniture_width,
					  furniture_width,
					  furniture_width,
					  FB_FRAME_COLOUR);

		fbtk_set_handler(widget, FBTK_CBT_POINTERENTER, set_ptr_default_move, NULL);
	}

	gw->bottom_right = widget;

	/* create vertical scrollbar */
	gw->vscroll = fbtk_create_vscroll(gw->window,
					  fbtk_get_width(gw->window) - furniture_width,
					  toolbar_height,
					  furniture_width,
					  fbtk_get_height(gw->window) - toolbar_height - furniture_width,
					  FB_SCROLL_COLOUR,
					  FB_FRAME_COLOUR,
					  fb_scroll_callback,
					  gw);

#ifdef __webos__
	/* Like the system browser: no scroll bars or status line, the
	 * page fills the screen under the action bar. The widgets still
	 * exist (unmapped) so the code updating them needs no changes.
	 */
	fbtk_set_mapping(gw->status, false);
	fbtk_set_mapping(gw->hscroll, false);
	fbtk_set_mapping(gw->vscroll, false);
	fbtk_set_mapping(gw->bottom_right, false);
	create_browser_widget(gw, toolbar_height, 0);
#else
	/* browser widget */
	create_browser_widget(gw, toolbar_height, nsoption_int(fb_furniture_size));
#endif

	/* Give browser_window's user widget input focus */
	fbtk_set_focus(gw->browser);
}

static void
resize_normal_browser_window(struct gui_window *gw, int furniture_width)
{
	bool resized;
	int width, height;
	int statusbar_width;
	int toolbar_height = fbtk_get_height(gw->toolbar);

	/* Resize the main window widget */
	resized = fbtk_set_pos_and_size(gw->window, 0, 0, 0, 0);
	if (!resized)
		return;

	width = fbtk_get_width(gw->window);
	height = fbtk_get_height(gw->window);
	statusbar_width = nsoption_int(toolbar_status_size) * width / 10000;

	resize_toolbar(gw, toolbar_height, 2,
			nsoption_charp(fb_toolbar_layout));
	fbtk_set_pos_and_size(gw->status,
			0, height - furniture_width,
			statusbar_width, furniture_width);
	fbtk_reposition_hscroll(gw->hscroll,
			statusbar_width, height - furniture_width,
			width - statusbar_width - furniture_width,
			furniture_width);
	fbtk_set_pos_and_size(gw->bottom_right,
			width - furniture_width, height - furniture_width,
			furniture_width, furniture_width);
	fbtk_reposition_vscroll(gw->vscroll,
			width - furniture_width,
			toolbar_height, furniture_width,
			height - toolbar_height - furniture_width);
	resize_browser_widget(gw,
			0, toolbar_height,
			width - furniture_width,
			height - furniture_width - toolbar_height);
}

static void gui_window_add_to_window_list(struct gui_window *gw)
{
	gw->next = NULL;
	gw->prev = NULL;

	if (window_list == NULL) {
		window_list = gw;
	} else {
		window_list->prev = gw;
		gw->next = window_list;
		window_list = gw;
	}
}

static void gui_window_remove_from_window_list(struct gui_window *gw)
{
	struct gui_window *list;

	for (list = window_list; list != NULL; list = list->next) {
		if (list != gw)
			continue;

		if (list == window_list) {
			window_list = list->next;
			if (window_list != NULL)
				window_list->prev = NULL;
		} else {
			list->prev->next = list->next;
			if (list->next != NULL) {
				list->next->prev = list->prev;
			}
		}
		break;
	}
}


#ifdef __webos__
/** see dukky_heap_covered in dukky.c */
static bool webos_heap_covered(void *heap)
{
	return window_list != NULL && window_list->next != NULL &&
		window_list->throbber_index >= 0 &&
		!browser_window_owns_heap(window_list->bw, heap);
}

/** What is going on in a window (touch, menus, handles) ends */
static void webos_window_let_go(struct gui_window *gw)
{
	touch_stop_kinetic();
	touch.state = TOUCH_NONE;
	touch.grabbed = false;
	if (touch.gw == gw) {
		touch.gw = NULL;
		touch.widget = NULL;
	}
	sbi_hide();
	taphl_off(NULL);
	if (sbi.gw == gw)
		sbi.gw = NULL;
	if (taphl.gw == gw)
		taphl.gw = NULL;
	if (selh.gw == gw) {
		selh.on = false;
		selh.n = 0;
		selh.gw = NULL;
	}
	if (selmenu.gw == gw)
		selmenu_hide();
	if (pinch.gw == gw) {
		pinch.scroll_pending = false;
		pinch.gw = NULL;
	}
	if (url_lp_gw == gw)
		url_lp_gw = NULL;
	uh_close_list();
	if (uh_gw == gw)
		uh_gw = NULL;
	if (webos_find_open) {
		webos_find_open = false;
		webos_js_call("findResult", "{\"gone\":1}");
	}
}

/** The window under the one on screen went: no going back to it */
static void webos_back_update(void *p)
{
	(void) p;
	if (window_list != NULL)
		fb_update_back_forward(window_list);
}

/** The window under a closed one is on screen again */
static void webos_window_show(struct gui_window *gw)
{
	nsurl *u = browser_window_page_url(gw->bw);

	webos_keyboard_dismiss();
	fbtk_set_mapping(gw->window, true);
	fbtk_set_focus(gw->browser);
	fb_queue_redraw(gw->browser, 0, 0, fbtk_get_width(gw->browser),
			fbtk_get_height(gw->browser));
	webos_chrome_set_progress(!gw->progress_capped ? gw->progress : -1);
	if (!gw->progress_capped)
		framebuffer_schedule(66, webos_progress_tick, gw);
	if (u != NULL) {
		webos_update_lock(gw, nsurl_access(u));
		webos_site_state(u);
	}
	fb_update_back_forward(gw);
}
#endif

static struct gui_window *
gui_window_create(struct browser_window *bw,
		struct gui_window *existing,
		gui_window_create_flags flags)
{
	struct gui_window *gw;

	gw = calloc(1, sizeof(struct gui_window));

	if (gw == NULL)
		return NULL;

	gw->throbber_index = -1; /* not loading */
	gw->progress_capped = true;

	/* associate the gui window with the underlying browser window
	 */
	gw->bw = bw;

#ifdef __webos__
	if (window_list != NULL) {
		extern bool (*dukky_heap_covered)(void *heap);
		dukky_heap_covered = webos_heap_covered;
		/* over the page that opens it */
		webos_window_let_go(window_list);
		webos_keyboard_dismiss();
		fbtk_set_mapping(window_list->window, false);
	}
#endif
	create_normal_browser_window(gw, nsoption_int(fb_furniture_size));

	/* map and request redraw of gui window */
	fbtk_set_mapping(gw->window, true);

	/* Add it to the window list */
	gui_window_add_to_window_list(gw);
#ifdef __webos__
	fb_update_back_forward(gw);
#endif

	return gw;
}

#ifdef __webos__
static void webos_screen_update(bool again);
#endif

static void
gui_window_destroy(struct gui_window *gw)
{
#ifdef __webos__
	if (sbi.gw == gw) {
		framebuffer_schedule(-1, sbi_fade, NULL);
		framebuffer_schedule(-1, sbi_start_fade, NULL);
		sbi.n = 0;
		sbi.alpha = 0;
		sbi.gw = NULL;
	}
	if (taphl.gw == gw) {
		taphl.drawn = taphl.on = false;
		taphl.gw = NULL;
	}
	if (ctxmenu.gw == gw)
		ctxmenu.gw = NULL;
	framebuffer_schedule(-1, webos_progress_tick, gw);
	framebuffer_schedule(-1, webos_progress_hide, gw);
	webos_window_let_go(gw);
	framebuffer_schedule(-1, webos_scroll_rest, gw);
	if (gw == window_list && gw->next != NULL)
		webos_window_show(gw->next);
	else if (gw->prev != NULL && gw->next == NULL)
		framebuffer_schedule(0, webos_back_update, NULL);
#endif
	gui_window_remove_from_window_list(gw);
#ifdef __webos__
	webos_screen_update(false);
#endif

	fbtk_destroy_widget(gw->window);

	free(gw->url_kept);
	free(gw);
}


/**
 * Invalidates an area of a framebuffer browser window
 *
 * \param g The netsurf window being invalidated.
 * \param rect area to redraw or NULL for the entire window area
 * \return NSERROR_OK on success or appropriate error code
 */
static nserror
fb_window_invalidate_area(struct gui_window *g, const struct rect *rect)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(g->browser);

	if (rect != NULL) {
		fb_queue_redraw(g->browser,
				rect->x0 - bwidget->scrollx,
				rect->y0 - bwidget->scrolly - bwidget->lift,
				rect->x1 - bwidget->scrollx,
				rect->y1 - bwidget->scrolly - bwidget->lift);
	} else {
		fb_queue_redraw(g->browser,
				0,
				0,
				fbtk_get_width(g->browser),
				fbtk_get_height(g->browser));
	}
	return NSERROR_OK;
}

static bool
gui_window_get_scroll(struct gui_window *g, int *sx, int *sy)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(g->browser);

	/* (and what the next redraw will scroll: a script that sets the
	 * position reads it back at once) */
	*sx = bwidget->scrollx + (bwidget->pan_required ? bwidget->panx : 0);
	*sy = bwidget->scrolly + (bwidget->pan_required ? bwidget->pany : 0);

	return true;
}

/**
 * Set the scroll position of a framebuffer browser window.
 *
 * Scrolls the viewport to ensure the specified rectangle of the
 *   content is shown. The framebuffer implementation scrolls the contents so
 *   the specified point in the content is at the top of the viewport.
 *
 * \param gw gui_window to scroll
 * \param rect The rectangle to ensure is shown.
 * \return NSERROR_OK on success or apropriate error code.
 */
static nserror
gui_window_set_scroll(struct gui_window *gw, const struct rect *rect)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(gw->browser);

	assert(bwidget);

#ifdef __webos__
	if (webos_finding)
		return NSERROR_OK;
#endif
	widget_scroll_x(gw, rect->x0, true);
	widget_scroll_y(gw, rect->y0, true);

	return NSERROR_OK;
}


/**
 * Find the current dimensions of a framebuffer browser window content area.
 *
 * \param gw The gui window to measure content area of.
 * \param width receives width of window
 * \param height receives height of window
 * \return NSERROR_OK on sucess and width and height updated.
 */
static nserror
gui_window_get_dimensions(struct gui_window *gw, int *width, int *height)
{
	*width = fbtk_get_width(gw->browser);
	*height = fbtk_get_height(gw->browser);

	return NSERROR_OK;
}

static void
gui_window_update_extent(struct gui_window *gw)
{
	int w, h;
	browser_window_get_extents(gw->bw, true, &w, &h);

	fbtk_set_scroll_parameters(gw->hscroll, 0, w,
			fbtk_get_width(gw->browser), 100);

	fbtk_set_scroll_parameters(gw->vscroll, 0, h,
			fbtk_get_height(gw->browser), 100);

#ifdef __webos__
	/* zoom finished laying out: put the pinch point back in place */
	if (pinch.scroll_pending && pinch.gw == gw) {
		pinch.scroll_pending = false;
		webos_set_scroll(gw, pinch.want_x, pinch.want_y);
	}
#endif
}

static void
gui_window_set_status(struct gui_window *g, const char *text)
{
	fbtk_set_text(g->status, text);
}

static void
gui_window_set_pointer(struct gui_window *g, gui_pointer_shape shape)
{
	switch (shape) {
	case GUI_POINTER_POINT:
		framebuffer_set_cursor(&hand_image);
		break;

	case GUI_POINTER_CARET:
		framebuffer_set_cursor(&caret_image);
		break;

	case GUI_POINTER_MENU:
		framebuffer_set_cursor(&menu_image);
		break;

	case GUI_POINTER_PROGRESS:
		framebuffer_set_cursor(&progress_image);
		break;

	case GUI_POINTER_MOVE:
		framebuffer_set_cursor(&move_image);
		break;

	default:
		framebuffer_set_cursor(&pointer_image);
		break;
	}
}

static nserror
gui_window_set_url(struct gui_window *g, nsurl *url)
{
#ifdef __webos__
	/* the start page leaves the address bar empty, ready to type in.
	 * An address being typed is left alone: webos_url_strip() shows the
	 * page's when it is given up */
	if (g->url_kept != NULL &&
	    strcmp(g->url_kept, nsurl_access(url)) != 0) {
		free(g->url_kept);
		g->url_kept = NULL;
	}
	if (fbtk_get_focus(fbtk) != g->url && g->url_kept == NULL)
		fbtk_set_text(g->url, webos_is_start_page(nsurl_access(url)) ?
			      "" : nsurl_access(url));
#else
	fbtk_set_text(g->url, nsurl_access(url));
#endif
#ifdef __webos__
	if (g->url_kept == NULL)
		webos_update_lock(g, nsurl_access(url));
	if (g == window_list || window_list == NULL)
		webos_site_state(url);
#endif
	return NSERROR_OK;
}

static void
throbber_advance(void *pw)
{
	struct gui_window *g = pw;
	struct fbtk_bitmap *image;

	switch (g->throbber_index) {
	case 0:
		image = &throbber1;
		g->throbber_index = 1;
		break;

	case 1:
		image = &throbber2;
		g->throbber_index = 2;
		break;

	case 2:
		image = &throbber3;
		g->throbber_index = 3;
		break;

	case 3:
		image = &throbber4;
		g->throbber_index = 4;
		break;

	case 4:
		image = &throbber5;
		g->throbber_index = 5;
		break;

	case 5:
		image = &throbber6;
		g->throbber_index = 6;
		break;

	case 6:
		image = &throbber7;
		g->throbber_index = 7;
		break;

	case 7:
		image = &throbber8;
		g->throbber_index = 0;
		break;

	default:
		return;
	}

	if (g->throbber_index >= 0) {
		fbtk_set_bitmap(g->throbber, image);
		framebuffer_schedule(100, throbber_advance, g);
	}
}

#ifdef __webos__
/* The load bar shows what has arrived out of what was asked for.  Until the
 * page is first drawn it stays in the first part; it completes when the load
 * is over and what the page's scripts went on to fetch is there too.
 * Something that never answers (an ad server) does not hold it for ever. */
#define WEBOS_PROGRESS_MS 66
#define WEBOS_PROGRESS_STALL (15000 / WEBOS_PROGRESS_MS)
#define WEBOS_PROGRESS_SETTLE (10000 / WEBOS_PROGRESS_MS)
#define WEBOS_PROGRESS_QUIET (800 / WEBOS_PROGRESS_MS)

static void webos_progress_hide(void *pw);


/* when the user last touched the page or a key, or asked for an address */
static uint64_t webos_user_time;

/* exported interface documented in webos.h */
void webos_gui_user_active(void)
{
	nsu_getmonotonic_ms(&webos_user_time);
}

/**
 * Keep the screen on for as long as the page in front loads: webOS starts to
 * count its time only after that.  Not for a page that goes on loading by
 * itself (a live page that reloads): WEBOS_SCREEN_MS after the last touch the
 * screen may go off all the same.  (app.js has the same limit for one load.)
 *
 * \param again  a load begins: tell the card even if it knows
 */
#define WEBOS_SCREEN_MS (180 * 1000)
static void webos_screen_update(bool again)
{
	static bool told;
	struct gui_window *g = window_list;
	bool on = g != NULL && (g->page_loading || !g->progress_capped);
	uint64_t now;

	nsu_getmonotonic_ms(&now);
	if (webos_user_time == 0)
		webos_user_time = now;	/* (just started) */
	if (on && now - webos_user_time > WEBOS_SCREEN_MS)
		on = false;
	if (on == told && !(again && on))
		return;
	told = on;
	webos_js_call("keepScreenOn", on ? "1" : "0");
}

/* The button in the address bar stops for as long as the page loads or the
 * load bar moves, and reloads after */
static void
webos_stop_button(struct gui_window *g)
{
	bool stop = g->page_loading || !g->progress_capped;

	webos_screen_update(false);
	if (stop == g->stop_shown || g->reload == NULL)
		return;
	g->stop_shown = stop;
	fbtk_set_bitmap(g->reload, stop ? &stop_image : &reload);
	fbtk_set_handler(g->reload, FBTK_CBT_CLICK,
			stop ? fb_stop_click : fb_reload_click, g->bw);
	fbtk_request_redraw(g->toolbar);
}

/* the bar runs to its end and goes */
static void
webos_progress_finish(struct gui_window *g)
{
	if (g->progress_capped)
		return;
	g->progress_capped = true;
	webos_stop_button(g);
	if (webos_chrome_set_progress(1))
		fbtk_request_redraw(g->toolbar);
	framebuffer_schedule(300, webos_progress_hide, g);
}

static void
webos_progress_tick(void *pw)
{
	struct gui_window *g = pw;
	unsigned int begun = fetch_count_begun - g->progress_base;
	unsigned int over = fetch_count_over - g->progress_base;
	bool loading = g->throbber_index >= 0, done;
	float to;

	if (g->progress_capped || g != window_list)
		return;		/* (goes on when it is on screen again) */

	/* (counted in ticks, not time: while a script runs nothing can
	 * arrive, and that is no stall) */
	if (begun + over != g->progress_seen) {
		g->progress_seen = begun + over;
		g->progress_quiet = 0;
	} else {
		g->progress_quiet++;
	}
	if (loading) {
		g->progress_settle = 0;
		done = g->progress_shown &&
				g->progress_quiet > WEBOS_PROGRESS_STALL;
	} else {
		g->progress_settle++;
		done = (begun == over &&
				g->progress_quiet > WEBOS_PROGRESS_QUIET) ||
			g->progress_settle > WEBOS_PROGRESS_SETTLE;
	}
	if (done) {
		{
			uint64_t now;
			nsu_getmonotonic_ms(&now);
			fprintf(stderr, "BENCH bar ms=%u fetches %u of %u%s\n",
				(unsigned) (now - webos_load_start), over,
				begun, loading ? " (stalled)" : "");
		}
		webos_progress_finish(g);
		return;
	}
	to = begun > 0 ? (float) over / begun : 0;
	to = g->progress_shown ? 0.35f + 0.6f * to : 0.08f + 0.27f * to;
	if (to > g->progress)	/* (never back, when more is asked for) */
		g->progress += (to - g->progress) * 0.15f;
	if (webos_chrome_set_progress(g->progress))
		fbtk_request_redraw(g->toolbar);
	framebuffer_schedule(WEBOS_PROGRESS_MS, webos_progress_tick, g);
}

static void
webos_progress_hide(void *pw)
{
	struct gui_window *g = pw;

	if (g->throbber_index >= 0 && !g->progress_capped)
		return;
	if (g != window_list)
		return;
	if (webos_chrome_set_progress(-1))
		fbtk_request_redraw(g->toolbar);
}
#endif

#ifdef __webos__

/* ---- reftest runner (debug injection: "reftests FILE") ----
 * FILE lists "test-url ref-url" pairs.  Each page is loaded, given
 * 700 ms to settle, and drawn off-screen into an 800x600 surface (the
 * WPT reftest viewport); the two drawings must match.  One line per
 * pair in the log: REFTEST PASS|FAIL|TIMEOUT ndiff test-url. */
#define RT_W 800
#define RT_H 600
static FILE *rt_list;
static int rt_state;		/* 0 idle, 1 test loading, 2 ref loading */
static char rt_test[1024], rt_ref[1024];
static uint32_t *rt_snap;
static int rt_pass, rt_fail, rt_gen;

static uint32_t *rt_draw(void)
{
	struct redraw_context ctx = {
		.interactive = false,
		.background_images = true,
		.plot = &fb_plotters
	};
	struct rect clip = { 0, 0, RT_W, RT_H };
	nsfb_t *bm, *cur;
	uint8_t *buf;
	int ll, y;
	uint32_t *out;

	if (window_list == NULL)
		return NULL;
	bm = nsfb_new(NSFB_SURFACE_RAM);
	if (bm == NULL)
		return NULL;
	nsfb_set_geometry(bm, RT_W, RT_H, NSFB_FMT_XBGR8888);
	if (nsfb_init(bm) == -1) {
		nsfb_free(bm);
		return NULL;
	}
	out = malloc(RT_W * RT_H * 4);
	if (out == NULL) {
		nsfb_free(bm);
		return NULL;
	}
	cur = framebuffer_set_surface(bm);
	nsfb_plot_rectangle_fill(bm, &(nsfb_bbox_t){0, 0, RT_W, RT_H},
			0xffffffff);
	browser_window_redraw(window_list->bw, 0, 0, &clip, &ctx);
	framebuffer_set_surface(cur);
	nsfb_get_buffer(bm, &buf, &ll);
	for (y = 0; y < RT_H; y++)
		memcpy(out + y * RT_W, buf + y * ll, RT_W * 4);
	nsfb_free(bm);
	return out;
}

static void rt_next(void *p);

static void rt_timeout(void *p)
{
	if ((int)(intptr_t) p != rt_gen || rt_state == 0)
		return;
	fprintf(stderr, "REFTEST TIMEOUT 0 %s\n", rt_test);
	rt_fail++;
	free(rt_snap);
	rt_snap = NULL;
	rt_state = 0;
	framebuffer_schedule(10, rt_next, NULL);
}

static void rt_settled(void *p)
{
	uint32_t *img;
	(void) p;
	if (rt_state == 0 || window_list == NULL)
		return;
	{
		/* the "done" of the page being left: wait for this one */
		const char *want = rt_state == 1 ? rt_test : rt_ref;
		nsurl *u = browser_window_has_content(window_list->bw) ?
			browser_window_access_url(window_list->bw) : NULL;
		if (u == NULL || strcmp(nsurl_access(u), want) != 0)
			return;
	}
	img = rt_draw();
	if (rt_state == 1) {
		rt_snap = img;
		rt_state = 2;
		rt_gen++;
		framebuffer_schedule(8000, rt_timeout,
				(void *)(intptr_t) rt_gen);
		webos_gui_navigate(rt_ref);
		return;
	}
	{
		int i, ndiff = 0;
		for (i = 0; img != NULL && rt_snap != NULL &&
				i < RT_W * RT_H; i++) {
			uint32_t a = img[i], b = rt_snap[i];
			if (a != b) {
				int d0 = abs((int)(a & 0xff) - (int)(b & 0xff));
				int d1 = abs((int)((a >> 8) & 0xff) -
						(int)((b >> 8) & 0xff));
				int d2 = abs((int)((a >> 16) & 0xff) -
						(int)((b >> 16) & 0xff));
				if (d0 > 24 || d1 > 24 || d2 > 24)
					ndiff++;
			}
		}
		if (img == NULL || rt_snap == NULL)
			ndiff = -1;
		fprintf(stderr, "REFTEST %s %d %s\n",
			ndiff == 0 ? "PASS" : "FAIL", ndiff, rt_test);
		if (ndiff != 0 && img != NULL && rt_snap != NULL &&
		    access(WEBOS_USER_DIR "/rt-dump", F_OK) == 0) {
			/* both drawings as PPM, named after the test */
			const char *b = strrchr(rt_test, '/');
			char fn[1200];
			int k;
			for (k = 0; k < 2; k++) {
				const uint32_t *px = k ? img : rt_snap;
				FILE *f;
				int i;
				snprintf(fn, sizeof fn, WEBOS_USER_DIR
					"/rt/%s.%s.ppm", b ? b + 1 : "x",
					k ? "ref" : "test");
				f = fopen(fn, "wb");
				if (f == NULL)
					continue;
				fprintf(f, "P6 %d %d 255\n", RT_W, RT_H);
				for (i = 0; i < RT_W * RT_H; i++) {
					uint8_t c[3] = { px[i] & 0xff,
						(px[i] >> 8) & 0xff,
						(px[i] >> 16) & 0xff };
					fwrite(c, 1, 3, f);
				}
				fclose(f);
			}
		}
		if (ndiff == 0) rt_pass++; else rt_fail++;
	}
	free(img);
	free(rt_snap);
	rt_snap = NULL;
	rt_state = 0;
	framebuffer_schedule(10, rt_next, NULL);
}

static void rt_next(void *p)
{
	char line[2100];
	(void) p;
	while (rt_list != NULL && fgets(line, sizeof line, rt_list) != NULL) {
		if (sscanf(line, "%1023s %1023s", rt_test, rt_ref) != 2)
			continue;
		rt_state = 1;
		rt_gen++;
		framebuffer_schedule(8000, rt_timeout,
				(void *)(intptr_t) rt_gen);
		webos_gui_navigate(rt_test);
		return;
	}
	if (rt_list != NULL) {
		fclose(rt_list);
		rt_list = NULL;
		fprintf(stderr, "REFTEST END pass=%d fail=%d\n",
			rt_pass, rt_fail);
	}
}

/* exported: start a reftest list */
void webos_reftests(const char *file)
{
	if (rt_list != NULL)
		fclose(rt_list);
	rt_list = fopen(file, "r");
	rt_pass = rt_fail = 0;
	rt_state = 0;
	if (rt_list == NULL)
		fprintf(stderr, "REFTEST END cannot open %s\n", file);
	else
		rt_next(NULL);
}

/* a page finished loading: let it settle, then draw it */
static void rt_loaded(void)
{
	if (rt_state != 0)
		framebuffer_schedule(700, rt_settled, NULL);
}

/* one line per page load in netsurf.log, for the test harness */
static void webos_log_load(struct gui_window *gw)
{
	uint64_t now;
	long rss = 0, hwm = 0;
	char line[256];
	FILE *f = fopen("/proc/self/status", "r");
	const char *u = fbtk_get_text(gw->url);

	if (f != NULL) {
		while (fgets(line, sizeof(line), f) != NULL) {
			if (strncmp(line, "VmRSS:", 6) == 0)
				rss = atol(line + 6);
			else if (strncmp(line, "VmHWM:", 6) == 0)
				hwm = atol(line + 6);
		}
		fclose(f);
	}
	nsu_getmonotonic_ms(&now);
	fprintf(stderr, "BENCH done ms=%llu rss=%ld hwm=%ld url=%s\n",
		(unsigned long long)(now - webos_load_start), rss, hwm,
		u ? u : "-");
	nscss_log_dropped();
	{
		extern void webos_fbstate_pub(void);
		webos_fbstate_pub();
	}
}
#endif

static void
gui_window_start_throbber(struct gui_window *g)
{
#ifdef __webos__
#endif
	g->throbber_index = 0;
#ifdef __webos__
	if (!browser_window_is_loading(g->bw)) {
		/* only a frame of the page is loading: the bar carries on
		 * as it was, and does not appear for a page already shown
		 * (ads reloading their frames would flash it) */
		return;
	}
	/* a navigation of the page itself.  The keyboard goes, unless the
	 * user is typing the next address meanwhile */
	if (!webos_gui_url_focused() &&
	    (g == window_list || window_list == NULL))
		webos_keyboard_dismiss();
	nsu_getmonotonic_ms(&webos_load_start);
	{
		nsurl *u = browser_window_loading_url(g->bw);
		if (u != NULL && webos_is_start_page(nsurl_access(u))) {
			/* the Home page is there at once: no bar, no stop */
			g->progress_capped = true;
			g->page_loading = false;
			webos_stop_button(g);
			framebuffer_schedule(-1, webos_progress_tick, g);
			webos_progress_hide(g);
			return;
		}
	}
	{
		/* (one that ends RadSurf never gets to "BENCH done") */
		nsurl *u = browser_window_loading_url(g->bw);
		char *at = NULL;
		size_t l;
		if (u != NULL && nsurl_get(u, NSURL_SCHEME | NSURL_HOST |
				NSURL_PORT | NSURL_PATH, &at, &l) ==
				NSERROR_OK)
			fprintf(stderr, "LOAD url=%.200s\n", at);
			fprintf(stderr, "ASKED as %s%s\n", user_agent_kind(),
				site_ads_page_allowed() ? ", ads allowed" : "");
		free(at);
	}
	g->progress_capped = false;
	g->page_loading = true;
	webos_stop_button(g);
	webos_screen_update(true);
	g->progress_shown = false;
	g->progress_base = fetch_count_over;
	g->progress_seen = g->progress_quiet = g->progress_settle = 0;
	framebuffer_schedule(-1, webos_progress_hide, g);
	g->progress = 0.08f;
	if ((g == window_list || window_list == NULL) &&
	    webos_chrome_set_progress(g->progress))
		fbtk_request_redraw(g->toolbar);
	framebuffer_schedule(WEBOS_PROGRESS_MS, webos_progress_tick, g);
	return;
#endif
	framebuffer_schedule(100, throbber_advance, g);
}

static void
gui_window_stop_throbber(struct gui_window *gw)
{
#ifdef __webos__
	if (gw->throbber_index < 0)
		return;		/* (nothing was loading) */
#endif
	gw->throbber_index = -1;
#ifdef __webos__
	webos_log_load(gw);
	rt_loaded();
	gw->page_loading = false;
	webos_stop_button(gw);	/* (the bar may have some way to go) */
	/* for the app's history list and share menu */
	if (gw == window_list || window_list == NULL)
		webos_page_loaded(
			nsurl_access(browser_window_access_url(gw->bw)),
			browser_window_get_title(gw->bw));
#else
	fbtk_set_bitmap(gw->throbber, &throbber0);
#endif

	fb_update_back_forward(gw);

}

static void
gui_window_remove_caret_cb(fbtk_widget_t *widget)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(widget);
	int c_x, c_y, c_h;

	if (fbtk_get_caret(widget, &c_x, &c_y, &c_h)) {
		/* browser window already had caret:
		 * redraw its area to remove it first */
		fb_queue_redraw(widget,
				c_x - bwidget->scrollx,
				c_y - bwidget->scrolly - bwidget->lift,
				c_x + 1 - bwidget->scrollx,
				c_y + c_h - bwidget->scrolly - bwidget->lift);
	}
}

#ifdef __webos__
static void webos_lift_set(struct gui_window *g, int lift)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(g->browser);

	if (lift == bwidget->lift)
		return;
	bwidget->lift = lift;
	taphl_off(NULL);
	fb_queue_redraw(g->browser, 0, 0, fbtk_get_width(g->browser),
			fbtk_get_height(g->browser));
}

/**
 * Keep the caret above the on screen keyboard, which covers the bottom of
 * the screen without resizing us.
 *
 * The page scrolls for it as far as it can.  Where that does not do (the end
 * of the page, one laid out to fill the screen, a bar fixed to the bottom)
 * the view as a whole moves up over the keyboard's height, as long as that is
 * there.  The page is not told: for it nothing moved.
 */
static void webos_caret_in_view(struct gui_window *g, int y, int height,
		bool scroll)
{
	extern bool html_webos_caret_fixed;
	struct browser_widget_s *bwidget = fbtk_get_userpw(g->browser);
	int visible = WEBOS_KEYBOARD_TOP - fbtk_get_absy(g->browser);
	int most = fbtk_get_height(g->browser) - visible;
	int lift = bwidget->lift, sy = bwidget->scrolly + bwidget->pany;

	if (scroll && !html_webos_caret_fixed && (y - sy - lift < 0 ||
			y + height - sy - lift > visible - 20)) {
		widget_scroll_y(g, y - visible / 3, true);
		sy = bwidget->scrolly + bwidget->pany;
		lift = 0;
	}
	if (!webos_keyboard_over()) {
		webos_lift_set(g, 0);
		return;
	}
	/* (some room under it: what belongs to the field, a send button) */
	if (y + height - sy - lift > visible - 20)
		lift = y + height - sy - visible + 80;
	if (lift > y - sy)
		lift = y - sy;
	webos_lift_set(g, max(0, min(lift, most)));
}

/* the keyboard came or went, or the caret did */
static void webos_lift_update(void *p)
{
	struct gui_window *g;
	int x, y, h;

	(void) p;
	for (g = window_list; g != NULL; g = g->next) {
		if (g == window_list && webos_keyboard_over() &&
		    !webos_gui_url_focused() &&
		    fbtk_get_caret(g->browser, &x, &y, &h))
			webos_caret_in_view(g, y, h, false);
		else
			webos_lift_set(g, 0);
	}
}

/* exported interface documented in webos.h */
void webos_gui_keyboard_over(void)
{
	webos_lift_update(NULL);
}
#endif

static void
gui_window_place_caret(struct gui_window *g, int x, int y, int height,
		const struct rect *clip)
{
	struct browser_widget_s *bwidget = fbtk_get_userpw(g->browser);

#ifdef __webos__
	if (g != window_list && window_list != NULL)
		return;		/* under an opened window */
#endif
	/* set new pos */
	fbtk_set_caret(g->browser, true, x, y, height,
			gui_window_remove_caret_cb);

#ifdef __webos__
	webos_caret_in_view(g, y, height, !webos_caret_restoring);
#endif

	/* redraw new caret pos */
	fb_queue_redraw(g->browser,
			x - bwidget->scrollx,
			y - bwidget->scrolly - bwidget->lift,
			x + 1 - bwidget->scrollx,
			y + height - bwidget->scrolly - bwidget->lift);
}

static void
gui_window_remove_caret(struct gui_window *g)
{
	int c_x, c_y, c_h;

	if (fbtk_get_caret(g->browser, &c_x, &c_y, &c_h)) {
		/* browser window owns the caret, so can remove it */
		fbtk_set_caret(g->browser, false, 0, 0, 0, NULL);
#ifdef __webos__
		/* (it may just be on its way to another field) */
		framebuffer_schedule(200, webos_lift_update, NULL);
#endif
	}
}

/**
 * process miscellaneous window events
 *
 * \param gw The window receiving the event.
 * \param event The event code.
 * \return NSERROR_OK when processed ok
 */
static nserror
gui_window_event(struct gui_window *gw, enum gui_window_event event)
{
	switch (event) {
	case GW_EVENT_UPDATE_EXTENT:
		gui_window_update_extent(gw);
		break;

	case GW_EVENT_REMOVE_CARET:
		gui_window_remove_caret(gw);
		break;

	case GW_EVENT_START_THROBBER:
		gui_window_start_throbber(gw);
		break;

	case GW_EVENT_STOP_THROBBER:
		gui_window_stop_throbber(gw);
		break;

#ifdef __webos__
	case GW_EVENT_NEW_CONTENT:
		if (gw != window_list && window_list != NULL)
			break;
		user_scroll_ms = 0;
		webos_page_typed = false;
		if (webos_find_open) {
			/* the matches went with the page */
			webos_find_open = false;
			webos_js_call("findResult", "{\"gone\":1}");
		}
		gw->progress_shown = true;
		break;
#endif

	case GW_EVENT_PAGE_INFO_CHANGE:
		/* (also when the page's own history entries change) */
		fb_update_back_forward(gw);
		break;

	default:
		break;
	}
	return NSERROR_OK;
}

#ifdef __webos__
/* page console output into netsurf.log, for debugging sites */
static void
webos_console_log(struct gui_window *gw, browser_window_console_source src,
		  const char *msg, size_t msglen,
		  browser_window_console_flags flags)
{
	(void)gw; (void)flags;
	fprintf(stderr, "JS console%s: %.*s\n",
		src == BW_CS_SCRIPT_ERROR ? " error" : "",
		(int)(msglen > 400 ? 400 : msglen), msg);
}
#endif

#ifdef __webos__
/* the page's favicon arrived: the Home page shows it */
static void webos_set_icon(struct gui_window *gw, struct hlcache_handle *icon)
{
	nsurl *u;

	if (gw == NULL || icon == NULL || gw->bw == NULL)
		return;
	u = browser_window_favicon_page(gw->bw);
	if (u != NULL)
		webos_save_favicon(nsurl_access(u), icon);
}
#endif

#ifdef __webos__
/* a file input was tapped */
static void webos_file_gadget_open(struct gui_window *gw,
		struct hlcache_handle *hl, struct form_control *gadget)
{
	(void) gw;
	(void) hl;
	webos_pick_files(form_control_get_node(gadget));
}
#endif

static struct gui_window_table framebuffer_window_table = {
#ifdef __webos__
	.console_log = webos_console_log,
	.set_icon = webos_set_icon,
	.file_gadget_open = webos_file_gadget_open,
#endif
	.create = gui_window_create,
	.destroy = gui_window_destroy,
	.invalidate = fb_window_invalidate_area,
	.get_scroll = gui_window_get_scroll,
	.set_scroll = gui_window_set_scroll,
	.get_dimensions = gui_window_get_dimensions,
	.event = gui_window_event,

	.set_url = gui_window_set_url,
	.set_status = gui_window_set_status,
	.set_pointer = gui_window_set_pointer,
	.place_caret = gui_window_place_caret,
};


static struct gui_misc_table framebuffer_misc_table = {
	.schedule = framebuffer_schedule,

	.quit = gui_quit,
};

/**
 * Entry point from OS.
 *
 * /param argc The number of arguments in the string vector.
 * /param argv The argument string vector.
 * /return The return code to the OS
 */
int
main(int argc, char** argv)
{
	struct browser_window *bw;
	char *options;
	char *messages;
	nsurl *url;
	nserror ret;
	nsfb_t *nsfb;
	struct netsurf_table framebuffer_table = {
		.misc = &framebuffer_misc_table,
		.window = &framebuffer_window_table,
		.clipboard = framebuffer_clipboard_table,
		.fetch = framebuffer_fetch_table,
		.utf8 = framebuffer_utf8_table,
		.bitmap = framebuffer_bitmap_table,
		.layout = framebuffer_layout_table,
#ifdef __webos__
		.download = webos_download_table,
		/* keep fetched pages, scripts and images between launches */
		.llcache = filesystem_llcache_table,
#endif
	};

#ifdef __webos__
	webos_early_init(&argc, argv);
	if (webos_private)
		framebuffer_table.llcache = null_llcache_table;
	nscss_log_dropped();	/* start counting, if switched on */
#endif

        ret = netsurf_register(&framebuffer_table);
        if (ret != NSERROR_OK) {
		die("NetSurf operation table failed registration");
        }

	respaths = fb_init_resource_path(NETSURF_FB_RESPATH":"NETSURF_FB_FONTPATH);

	/* initialise logging. Not fatal if it fails but not much we
	 * can do about it either.
	 */
	nslog_init(nslog_stream_configure, &argc, argv);

	/* user options setup */
	ret = nsoption_init(set_defaults, &nsoptions, &nsoptions_default);
	if (ret != NSERROR_OK) {
		die("Options failed to initialise");
	}
	options = filepath_find(respaths, "Choices");
	nsoption_read(options, nsoptions);
	free(options);
#ifdef __webos__
	webos_user_options();
#endif
	nsoption_commandline(&argc, argv, nsoptions);
#ifdef __webos__
	/* the disc cache: its own folder, and a size that suits the device
	 * (the stock default is 1 GB) */
	if (nsoption_charp(disc_cache_path) == NULL ||
			nsoption_charp(disc_cache_path)[0] == '\0')
		nsoption_set_charp(disc_cache_path,
				strdup("/media/internal/.netsurf/httpcache"));
	if (nsoption_uint(disc_cache_size) == 1024 * 1024 * 1024)
		nsoption_set_uint(disc_cache_size, 64 * 1024 * 1024);
#endif

	/* message init */
	messages = filepath_find(respaths, "Messages");
        ret = messages_add_from_file(messages);
	free(messages);
	if (ret != NSERROR_OK) {
		fprintf(stderr, "Message translations failed to load\n");
	}

	/* common initialisation */
	ret = netsurf_init(NULL);
	if (ret != NSERROR_OK) {
		die("NetSurf failed to initialise");
	}
#ifdef __webos__
	/* NetSurf assumes 90dpi, which makes a CSS pixel 90/96 of a screen
	 * pixel: pages then see a 1092px wide screen in media queries (and
	 * pick wrong layouts) while scripts see 1024. Use the standard. */
	browser_set_dpi(96);
#endif

#ifdef __webos__
	{
		/* web search from the url bar */
		char *se = filepath_find(respaths, "SearchEngines");
		search_web_init(se);
		free(se);
		search_web_select_provider(nsoption_int(search_provider));
	}
#endif

	/* Override, since we have no support for non-core SELECT menu */
	nsoption_set_bool(core_select_menu, true);

	if (process_cmdline(argc,argv) != true)
		die("unable to process command line.\n");

#ifdef __webos__
	webos_pdl_init();
#endif
	nsfb = framebuffer_initialise(fename, fewidth, feheight, febpp);
	if (nsfb == NULL)
		die("Unable to initialise framebuffer");
#ifdef __webos__
	webos_set_screen_height(feheight);
	/* SDL is up: the hybrid bridge can register its handlers */
	webos_js_init();
#endif
#ifdef __webos__
	touch_hold_init();
#endif

	framebuffer_set_cursor(&pointer_image);

	if (fb_font_init() == false)
		die("Unable to initialise the font system");

	fbtk = fbtk_init(nsfb);

	fbtk_enable_oskb(fbtk);

#ifdef __webos__
	if (!webos_private) {
		urldb_load_cookies(nsoption_charp(cookie_file));
		urldb_share_cookies(webos_private_path("Cookies.new"),
				nsoption_charp(cookie_jar));
		urldb_load(WEBOS_USER_DIR "/URLs");
	}
#else
	urldb_load_cookies(nsoption_charp(cookie_file));
#endif
#ifdef __webos__
	webos_debug_init();
#endif

	/* create an initial browser window */

	NSLOG(netsurf, INFO, "calling browser_window_create");

#ifdef __webos__
	/* what the card was opened with, as if typed in the address bar */
	if (webos_launch_url() != NULL) {
		ret = address_url(webos_launch_url(), webos_launch_search(),
				&url);
		if (ret != NSERROR_OK)
			ret = nsurl_create(webos_start_url(), &url);
	} else
#endif
	ret = nsurl_create(feurl, &url);
	if (ret == NSERROR_OK) {
		ret = browser_window_create(BW_CREATE_HISTORY,
					      url,
					      NULL,
					      NULL,
					      &bw);
		nsurl_unref(url);
	}
	if (ret != NSERROR_OK) {
		fb_warn_user("Errorcode:", messages_get_errorcode(ret));
	} else {
		framebuffer_run();

		browser_window_destroy(bw);
	}

	netsurf_exit();

	if (fb_font_finalise() == false)
		NSLOG(netsurf, INFO, "Font finalisation failed.");

	/* finalise options */
	nsoption_finalise(nsoptions, nsoptions_default);

	/* finalise logging */
	nslog_finalise();

	return 0;
}

void gui_resize(fbtk_widget_t *root, int width, int height)
{
	struct gui_window *gw;
	nsfb_t *nsfb = fbtk_get_nsfb(root);

	/* Enforce a minimum */
	if (width < 300)
		width = 300;
	if (height < 200)
		height = 200;

#ifdef __webos__
	fprintf(stderr, "screen %dx%d\n", width, height);
	/* what is kept of the old screen has no place on the new one, which
	 * is drawn afresh */
	sbi.n = 0;
	selh.n = 0;
	taphl.drawn = false;
	taphl.on = false;
	framebuffer_schedule(-1, taphl_show, NULL);
#endif

	if (framebuffer_resize(nsfb, width, height, febpp) == false) {
		return;
	}

	fbtk_set_pos_and_size(root, 0, 0, width, height);

	fewidth = width;
	feheight = height;

#ifndef __webos__
	/* the webOS chrome has a fixed layout */
	for (gw = window_list; gw != NULL; gw = gw->next) {
		resize_normal_browser_window(gw,
				nsoption_int(fb_furniture_size));
	}
#else
	(void)resize_normal_browser_window;
	webos_set_screen_height(height);
	for (gw = window_list; gw != NULL; gw = gw->next)
		webos_relayout_window(gw, width, height);
#endif

	fbtk_request_redraw(root);
}


/*
 * Local Variables:
 * c-basic-offset:8
 * End:
 */
