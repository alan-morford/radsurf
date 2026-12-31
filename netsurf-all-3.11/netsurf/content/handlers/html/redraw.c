/*
 * Copyright 2004-2008 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2004-2007 John M Bell <jmb202@ecs.soton.ac.uk>
 * Copyright 2004-2007 Richard Wilson <info@tinct.net>
 * Copyright 2005-2006 Adrian Lees <adrianl@users.sourceforge.net>
 * Copyright 2006 Rob Kendrick <rjek@netsurf-browser.org>
 * Copyright 2008 Michael Drake <tlsa@netsurf-browser.org>
 * Copyright 2009 Paul Blokus <paul_pl@users.sourceforge.net>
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

/**
 * \file
 *
 * Redrawing CONTENT_HTML implementation.
 */

#include "utils/config.h"
#include <assert.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <dom/dom.h>

#include "utils/log.h"
#include "utils/messages.h"
#include "utils/utils.h"
#include "utils/utf8.h"
#include "utils/nsoption.h"
#include "utils/corestrings.h"
#include "netsurf/content.h"
#include "netsurf/browser_window.h"
#include "netsurf/plotters.h"
#include "netsurf/bitmap.h"
#include "netsurf/layout.h"
#include "content/content.h"
#include "content/content_protected.h"
#include "content/textsearch.h"
#include "css/utils.h"
#include "desktop/selection.h"
#include "desktop/print.h"
#include "desktop/scrollbar.h"
#include "desktop/textarea.h"
#include "desktop/gui_internal.h"

#include "image/svg.h"
#include "html/box.h"
#include "html/box_inspect.h"
#include "html/box_manipulate.h"
#include "html/font.h"
#include "html/form_internal.h"
#include "html/html.h"
#include "html/private.h"
#include "html/layout.h"
#include "html/layout_internal.h"


bool html_redraw_debug = false;

/**
 * Determine if a box has a background that needs drawing
 *
 * \param box  Box to consider
 * \return True if box has a background, false otherwise.
 */
static bool html_redraw_box_has_background(struct box *box)
{
	if (box->background != NULL)
		return true;

	if (box->style != NULL) {
		css_color colour;

		css_computed_background_color(box->style, &colour);

		if (nscss_color_is_transparent(colour) == false)
			return true;

		/* a gradient alone */
		lwc_string *grad = NULL;
		css_computed_ns_gradient(box->style, &grad);
		if (grad != NULL)
			return true;
	}

	return false;
}

/**
 * Find the background box for a box
 *
 * \param box  Box to find background box for
 * \return Pointer to background box, or NULL if there is none
 */
static struct box *html_redraw_find_bg_box(struct box *box)
{
	/* Thanks to backwards compatibility, CSS defines the following:
	 *
	 * + If the box is for the root element and it has a background,
	 *   use that (and then process the body box with no special case)
	 * + If the box is for the root element and it has no background,
	 *   then use the background (if any) from the body element as if
	 *   it were specified on the root. Then, when the box for the body
	 *   element is processed, ignore the background.
	 * + For any other box, just use its own styling.
	 */
	if (box->parent == NULL) {
		/* Root box */
		if (html_redraw_box_has_background(box))
			return box;

		/* No background on root box: consider body box, if any */
		if (box->children != NULL) {
			if (html_redraw_box_has_background(box->children))
				return box->children;
		}
	} else if (box->parent != NULL && box->parent->parent == NULL) {
		/* Body box: only render background if root has its own */
		if (html_redraw_box_has_background(box) &&
				html_redraw_box_has_background(box->parent))
			return box;
	} else {
		/* Any other box */
		if (html_redraw_box_has_background(box))
			return box;
	}

	return NULL;
}

/**
 * Redraw a short text string, complete with highlighting
 * (for selection/search)
 *
 * \param utf8_text pointer to UTF-8 text string
 * \param utf8_len  length of string, in bytes
 * \param offset    byte offset within textual representation
 * \param space     width of space that follows string (0 = no space)
 * \param fstyle    text style to use (pass text size unscaled)
 * \param x         x ordinate at which to plot text
 * \param y         y ordinate at which to plot text
 * \param clip      pointer to current clip rectangle
 * \param height    height of text string
 * \param scale     current display scale (1.0 = 100%)
 * \param excluded  exclude this text string from the selection
 * \param c         Content being redrawn.
 * \param sel       Selection context
 * \param search    Search context
 * \param ctx	    current redraw context
 * \return true iff successful and redraw should proceed
 */

static bool
text_redraw(const char *utf8_text,
	    size_t utf8_len,
	    size_t offset,
	    int space,
	    const plot_font_style_t *fstyle,
	    int x,
	    int y,
	    const struct rect *clip,
	    int height,
	    float scale,
	    bool excluded,
	    struct content *c,
	    const struct selection *sel,
	    const struct redraw_context *ctx)
{
	bool highlighted = false;
	plot_font_style_t plot_fstyle = *fstyle;
	nserror res;
	/* the font size in px, for where the baseline is */
	int base = lh__text_baseline(height, FIXTOINT(FMUL(nscss_screen_dpi,
			FDIV(FDIV(INTTOFIX(fstyle->size),
			INTTOFIX(PLOT_STYLE_SCALE)), F_72)) +
			FLTTOFIX(0.06)));

	/* Need scaled text size to pass to plotters */
	plot_fstyle.layout_size = plot_fstyle.size;
	plot_fstyle.size *= scale;
	plot_fstyle.layout_key = PLOT_LAYOUT_KEY(plot_fstyle.layout_size,
						 plot_fstyle.size);

	/* is this box part of a selection? */
	if (!excluded && ctx->interactive == true) {
		unsigned len = utf8_len + (space ? 1 : 0);
		unsigned start_idx;
		unsigned end_idx;

		/* first try the browser window's current selection */
		if (selection_highlighted(sel,
					  offset,
					  offset + len,
					  &start_idx,
					  &end_idx)) {
			highlighted = true;
		}

		/* what about the current search operation, if any? */
		if (!highlighted &&
		    (c->textsearch.context != NULL) &&
		    content_textsearch_ishighlighted(c->textsearch.context,
						     offset,
						     offset + len,
						     &start_idx,
						     &end_idx)) {
			highlighted = true;
		}

		/* \todo make search terms visible within selected text */
		if (highlighted) {
			struct rect r;
			unsigned endtxt_idx = end_idx;
			bool clip_changed = false;
			bool text_visible = true;
			int startx, endx;
			plot_style_t pstyle_fill_hback = *plot_style_fill_white;
			plot_font_style_t fstyle_hback = plot_fstyle;

			if (end_idx > utf8_len) {
				/* adjust for trailing space, not present in
				 * utf8_text */
				assert(end_idx == utf8_len + 1);
				endtxt_idx = utf8_len;
			}

			res = guit->layout->width(fstyle,
						  utf8_text, start_idx,
						  &startx);
			if (res != NSERROR_OK) {
				startx = 0;
			}

			res = guit->layout->width(fstyle,
						  utf8_text, endtxt_idx,
						  &endx);
			if (res != NSERROR_OK) {
				endx = 0;
			}

			/* is there a trailing space that should be highlighted
			 * as well? */
			if (end_idx > utf8_len) {
					endx += space;
			}

			if (scale != 1.0) {
				startx *= scale;
				endx *= scale;
			}

			/* draw any text preceding highlighted portion */
			if ((start_idx > 0) &&
			    (ctx->plot->text(ctx,
					     &plot_fstyle,
					     x,
					     y + (int)(base * scale),
					     utf8_text,
					     start_idx) != NSERROR_OK))
				return false;

#ifdef __webos__
			/* yellow selection, as in the webOS browser */
			pstyle_fill_hback.fill_colour = 0x0066FEFE;
#else
			pstyle_fill_hback.fill_colour = fstyle->foreground;
#endif

			/* highlighted portion */
			r.x0 = x + startx;
			r.y0 = y;
			r.x1 = x + endx;
			r.y1 = y + height * scale;
			res = ctx->plot->rectangle(ctx, &pstyle_fill_hback, &r);
			if (res != NSERROR_OK) {
				return false;
			}

			if (start_idx > 0) {
				int px0 = max(x + startx, clip->x0);
				int px1 = min(x + endx, clip->x1);

				if (px0 < px1) {
					r.x0 = px0;
					r.y0 = clip->y0;
					r.x1 = px1;
					r.y1 = clip->y1;
					res = ctx->plot->clip(ctx, &r);
					if (res != NSERROR_OK) {
						return false;
					}

					clip_changed = true;
				} else {
					text_visible = false;
				}
			}

			fstyle_hback.background =
				pstyle_fill_hback.fill_colour;
#ifdef __webos__
			/* the text keeps its own colour on the yellow */
			fstyle_hback.foreground = fstyle->foreground;
#else
			fstyle_hback.foreground = colour_to_bw_furthest(
				pstyle_fill_hback.fill_colour);
#endif

			if (text_visible &&
			    (ctx->plot->text(ctx,
					     &fstyle_hback,
					     x,
					     y + (int)(base * scale),
					     utf8_text,
					     endtxt_idx) != NSERROR_OK)) {
				return false;
			}

			/* draw any text succeeding highlighted portion */
			if (endtxt_idx < utf8_len) {
				int px0 = max(x + endx, clip->x0);
				if (px0 < clip->x1) {

					r.x0 = px0;
					r.y0 = clip->y0;
					r.x1 = clip->x1;
					r.y1 = clip->y1;
					res = ctx->plot->clip(ctx, &r);
					if (res != NSERROR_OK) {
						return false;
					}

					clip_changed = true;

					res = ctx->plot->text(ctx,
							      &plot_fstyle,
							      x,
							      y + (int)(base * scale),
							      utf8_text,
							      utf8_len);
					if (res != NSERROR_OK) {
						return false;
					}
				}
			}

			if (clip_changed &&
			    (ctx->plot->clip(ctx, clip) != NSERROR_OK)) {
				return false;
			}
		}
	}

	if (!highlighted) {
		res = ctx->plot->text(ctx,
				      &plot_fstyle,
				      x,
				      y + (int)(base * scale),
				      utf8_text,
				      utf8_len);
		if (res != NSERROR_OK) {
			return false;
		}
	}
#ifdef __webos__
	/* what "Find in Page" found: black on yellow, the current match on
	 * orange, whatever the page's own colours */
	if (!excluded && ctx->interactive && c->textsearch.context != NULL) {
		unsigned from = 0, m0, m1;
		bool current;

		while (content_textsearch_match_in(c->textsearch.context,
				offset, offset + utf8_len + (space ? 1 : 0),
				&from, &m0, &m1, &current)) {
			plot_style_t fill = *plot_style_fill_white;
			plot_font_style_t fs = plot_fstyle;
			struct rect r, k;
			int x0 = 0, x1 = 0;

			guit->layout->width(fstyle, utf8_text,
					min(m0, utf8_len), &x0);
			guit->layout->width(fstyle, utf8_text,
					min(m1, utf8_len), &x1);
			if (m1 > utf8_len)
				x1 += space;
			fill.fill_colour = current ? 0x00329AFF : 0x0066FEFE;
			r.x0 = x + (int)(x0 * scale);
			r.x1 = x + (int)(x1 * scale);
			r.y0 = y;
			r.y1 = y + (int)(height * scale);
			k.x0 = max(r.x0, clip->x0);
			k.x1 = min(r.x1, clip->x1);
			k.y0 = max(r.y0, clip->y0);
			k.y1 = min(r.y1, clip->y1);
			if (k.x0 >= k.x1 || k.y0 >= k.y1)
				continue;
			fs.background = fill.fill_colour;
			fs.foreground = 0;
			if (ctx->plot->clip(ctx, &k) != NSERROR_OK ||
			    ctx->plot->rectangle(ctx, &fill, &r) !=
					NSERROR_OK ||
			    ctx->plot->text(ctx, &fs, x,
					y + (int)(base * scale),
					utf8_text, utf8_len) != NSERROR_OK ||
			    ctx->plot->clip(ctx, clip) != NSERROR_OK)
				return false;
		}
	}
#endif
	return true;
}


/**
 * Plot a checkbox.
 *
 * \param  x	     left coordinate
 * \param  y	     top coordinate
 * \param  width     dimensions of checkbox
 * \param  height    dimensions of checkbox
 * \param  selected  the checkbox is selected
 * \param  ctx	     current redraw context
 * \return true if successful, false otherwise
 */

static bool html_redraw_checkbox(int x, int y, int width, int height,
		bool selected, const struct redraw_context *ctx)
{
	double z;
	nserror res;
	struct rect rect;

	z = width * 0.15;
	if (z == 0) {
		z = 1;
	}

	rect.x0 = x;
	rect.y0 = y ;
	rect.x1 = x + width;
	rect.y1 = y + height;
	res = ctx->plot->rectangle(ctx, plot_style_fill_wbasec, &rect);
	if (res != NSERROR_OK) {
		return false;
	}

	/* dark line across top */
	rect.y1 = y;
	res = ctx->plot->line(ctx, plot_style_stroke_darkwbasec, &rect);
	if (res != NSERROR_OK) {
		return false;
	}

	/* dark line across left */
	rect.x1 = x;
	rect.y1 = y + height;
	res = ctx->plot->line(ctx, plot_style_stroke_darkwbasec, &rect);
	if (res != NSERROR_OK) {
		return false;
	}

	/* light line across right */
	rect.x0 = x + width;
	rect.x1 = x + width;
	res = ctx->plot->line(ctx, plot_style_stroke_lightwbasec, &rect);
	if (res != NSERROR_OK) {
		return false;
	}

	/* light line across bottom */
	rect.x0 = x;
	rect.y0 = y + height;
	res = ctx->plot->line(ctx, plot_style_stroke_lightwbasec, &rect);
	if (res != NSERROR_OK) {
		return false;
	}

	if (selected) {
		if (width < 12 || height < 12) {
			/* render a solid box instead of a tick */
			rect.x0 = x + z + z;
			rect.y0 = y + z + z;
			rect.x1 = x + width - z;
			rect.y1 = y + height - z;
			res = ctx->plot->rectangle(ctx, plot_style_fill_wblobc, &rect);
			if (res != NSERROR_OK) {
				return false;
			}
		} else {
			/* render a tick, as it'll fit comfortably */
			rect.x0 = x + width - z;
			rect.y0 = y + z;
			rect.x1 = x + (z * 3);
			rect.y1 = y + height - z;
			res = ctx->plot->line(ctx, plot_style_stroke_wblobc, &rect);
			if (res != NSERROR_OK) {
				return false;
			}

			rect.x0 = x + (z * 3);
			rect.y0 = y + height - z;
			rect.x1 = x + z + z;
			rect.y1 = y + (height / 2);
			res = ctx->plot->line(ctx, plot_style_stroke_wblobc, &rect);
			if (res != NSERROR_OK) {
				return false;
			}
		}
	}
	return true;
}


/**
 * Plot a radio icon.
 *
 * \param  x	     left coordinate
 * \param  y	     top coordinate
 * \param  width     dimensions of radio icon
 * \param  height    dimensions of radio icon
 * \param  selected  the radio icon is selected
 * \param  ctx	     current redraw context
 * \return true if successful, false otherwise
 */
static bool html_redraw_radio(int x, int y, int width, int height,
		bool selected, const struct redraw_context *ctx)
{
	nserror res;

	/* plot background of radio button */
	res = ctx->plot->disc(ctx,
			      plot_style_fill_wbasec,
			      x + width * 0.5,
			      y + height * 0.5,
			      width * 0.5 - 1);
	if (res != NSERROR_OK) {
		return false;
	}

	/* plot dark arc */
	res = ctx->plot->arc(ctx,
			     plot_style_fill_darkwbasec,
			     x + width * 0.5,
			     y + height * 0.5,
			     width * 0.5 - 1,
			     45,
			     225);
	if (res != NSERROR_OK) {
		return false;
	}

	/* plot light arc */
	res = ctx->plot->arc(ctx,
			     plot_style_fill_lightwbasec,
			     x + width * 0.5,
			     y + height * 0.5,
			     width * 0.5 - 1,
			     225,
			     45);
	if (res != NSERROR_OK) {
		return false;
	}

	if (selected) {
		/* plot selection blob */
		res = ctx->plot->disc(ctx,
				      plot_style_fill_wblobc,
				      x + width * 0.5,
				      y + height * 0.5,
				      width * 0.3 - 1);
		if (res != NSERROR_OK) {
			return false;
		}
	}

	return true;
}


/**
 * The play button in the middle of a <video>.
 */
static bool html_redraw_play(int x, int y, int width, int height,
		float scale, const struct redraw_context *ctx)
{
	static const float ident[6] = { 1, 0, 0, 1, 0, 0 };
	int least = width < height ? width : height;
	float rad = 32 * scale, cx = x + width / 2.0f, cy = y + height / 2.0f;
	plot_style_t st = *plot_style_fill_white;
	float path[10];

	if (rad > least * 0.4f)
		rad = least * 0.4f;
	if (rad < 6)
		return true;
	st.fill_colour = 0x00202020;
	st.stroke_type = PLOT_OP_TYPE_NONE;
	if (ctx->plot->disc(ctx, &st, cx, cy, rad) != NSERROR_OK)
		return false;
	st.fill_colour = 0x00ffffff;
	path[0] = PLOTTER_PATH_MOVE;
	path[1] = cx - rad * 0.30f;
	path[2] = cy - rad * 0.48f;
	path[3] = PLOTTER_PATH_LINE;
	path[4] = cx + rad * 0.54f;
	path[5] = cy;
	path[6] = PLOTTER_PATH_LINE;
	path[7] = cx - rad * 0.30f;
	path[8] = cy + rad * 0.48f;
	path[9] = PLOTTER_PATH_CLOSE;
	return ctx->plot->path(ctx, &st, path, 10, ident) == NSERROR_OK;
}


/** a number in an attribute, or what it is without one */
static double bar_number(dom_node *n, const char *name, double other)
{
	dom_string *k = NULL, *v = NULL;
	double d = other;
	char *end;

	if (dom_string_create((const uint8_t *) name, strlen(name), &k) !=
			DOM_NO_ERR)
		return other;
	if (dom_element_get_attribute(n, k, &v) == DOM_NO_ERR && v != NULL) {
		d = strtod(dom_string_data(v), &end);
		if (end == dom_string_data(v) || !isfinite(d))
			d = other;
		dom_string_unref(v);
	}
	dom_string_unref(k);
	return d;
}

/**
 * The filled part of a <progress> or <meter>
 *
 * It has the element's own text colour if that has one, as pages that style
 * their bars set it, or blue (green for a <meter>).
 */
static bool html_redraw_bar(struct box *box, bool meter, int x, int y,
		int width, int height, const struct redraw_context *ctx)
{
	plot_style_t st = *plot_style_fill_white;
	double from, to, at;
	css_color c = 0, up = 0;
	struct box *p = box->parent;
	struct rect rc;

	from = meter ? bar_number(box->node, "min", 0) : 0;
	to = bar_number(box->node, "max", 1);
	if (to <= from) {
		if (meter)
			return true;
		to = 1;
	}
	at = (bar_number(box->node, "value", from) - from) / (to - from);
	if (at <= 0)
		return true;
	if (at > 1)
		at = 1;
	while (p != NULL && p->style == NULL)
		p = p->parent;
	css_computed_color(box->style, &c);
	if (p != NULL)
		css_computed_color(p->style, &up);
	st.stroke_type = PLOT_OP_TYPE_NONE;
	st.fill_colour = p != NULL && c != up ? nscss_color_to_ns(c) :
			meter ? 0x0010a010 : 0x00ff7500;
	rc.x0 = x;
	rc.y0 = y;
	rc.x1 = x + (int) (width * at + 0.5);
	rc.y1 = y + height;
	return ctx->plot->rectangle(ctx, &st, &rc) == NSERROR_OK;
}

/**
 * The bar of an <audio controls>: modern.js knows its places too.
 */
static bool html_redraw_audio(const css_unit_ctx *unit_len_ctx,
		struct box *box, int x, int y, int width,
		int height, float scale, const struct redraw_context *ctx)
{
	extern int webos_audio_look(struct dom_node *n, double *t,
			double *dur);
	static const float ident[6] = { 1, 0, 0, 1, 0, 0 };
	plot_style_t st = *plot_style_fill_white;
	plot_font_style_t fs;
	double t, dur;
	int state = webos_audio_look(box->node, &t, &dur), i, n;
	float cx = x + 26 * scale, cy = y + height / 2.0f, r = 9 * scale;
	float p[13];
	struct rect rc;
	/* (the plotters keep the address and draw it later) */
	static char texts[32][28];
	static unsigned int turn;
	char *text = texts[turn++ % 32];

	st.stroke_type = PLOT_OP_TYPE_NONE;
	st.fill_colour = 0x00f4f3f1;
	rc.x0 = x;
	rc.y0 = y;
	rc.x1 = x + width;
	rc.y1 = y + height;
	if (ctx->plot->rectangle(ctx, &st, &rc) != NSERROR_OK)
		return false;
	st.fill_colour = 0x00202020;
	if (state == 2) {
		for (i = 0; i < 2; i++) {
			rc.x0 = (int) (cx + (i == 0 ? -0.8f : 0.2f) * r);
			rc.x1 = rc.x0 + (int) (0.6f * r + 0.5f);
			rc.y0 = (int) (cy - r);
			rc.y1 = (int) (cy + r);
			if (ctx->plot->rectangle(ctx, &st, &rc) != NSERROR_OK)
				return false;
		}
	} else {
		p[0] = PLOTTER_PATH_MOVE;
		p[1] = cx - r * 0.7f;
		p[2] = cy - r;
		p[3] = PLOTTER_PATH_LINE;
		p[4] = cx + r;
		p[5] = cy;
		p[6] = PLOTTER_PATH_LINE;
		p[7] = cx - r * 0.7f;
		p[8] = cy + r;
		p[9] = PLOTTER_PATH_CLOSE;
		if (ctx->plot->path(ctx, &st, p, 10, ident) != NSERROR_OK)
			return false;
	}
	if (width < 130 * scale)
		return true;
	if (state == 1) {
		n = snprintf(text, sizeof texts[0], "Loading");
	} else {
		int a = t > 0 && t < 360000 ? (int) t : 0;
		n = snprintf(text, sizeof texts[0], "%d:%02d", a / 60, a % 60);
		if (dur > 0 && dur < 360000) {
			a = (int) (dur + 0.5);
			n += snprintf(text + n, sizeof texts[0] - n, " / %d:%02d",
					a / 60, a % 60);
		}
	}
	font_plot_style_from_css(unit_len_ctx, box->style, &fs);
	fs.weight = 400;
	fs.size = (int) (13 * 0.75f * scale * PLOT_STYLE_SCALE);
	fs.background = 0x00f4f3f1;
	fs.foreground = 0x00202020;
	if (ctx->plot->text(ctx, &fs, (int) (x + 48 * scale),
			(int) (cy + 5 * scale), text, (size_t) n) != NSERROR_OK)
		return false;
	if (width < 220 * scale)
		return true;
	rc.x0 = (int) (x + 148 * scale);
	rc.x1 = (int) (x + width - 20 * scale);
	rc.y0 = (int) (cy - 2 * scale);
	rc.y1 = (int) (cy + 2 * scale);
	st.fill_colour = 0x00c0c0c0;
	if (ctx->plot->rectangle(ctx, &st, &rc) != NSERROR_OK)
		return false;
	if (dur > 0 && t > 0) {
		rc.x1 = rc.x0 + (int) ((rc.x1 - rc.x0) *
				(t < dur ? t / dur : 1));
		st.fill_colour = 0x00202020;
		if (ctx->plot->rectangle(ctx, &st, &rc) != NSERROR_OK ||
		    ctx->plot->disc(ctx, &st, rc.x1, (int) cy,
				(int) (6 * scale)) != NSERROR_OK)
			return false;
	}
	return true;
}


/**
 * Plot a file upload input.
 *
 * \param  x	     left coordinate
 * \param  y	     top coordinate
 * \param  width     dimensions of input
 * \param  height    dimensions of input
 * \param  box	     box of input
 * \param  scale     scale for redraw
 * \param  background_colour  current background colour
 * \param  unit_len_ctx   Length conversion context
 * \param  ctx	     current redraw context
 * \return true if successful, false otherwise
 */

static bool html_redraw_file(int x, int y, int width, int height,
		struct box *box, float scale, colour background_colour,
		const css_unit_ctx *unit_len_ctx,
		const struct redraw_context *ctx)
{
	int text_width;
	const char *text;
	size_t length;
	plot_font_style_t fstyle;
	nserror res;

	const char *paths = html_file_input_paths(box->gadget->node);
	const char *label = "Choose File";
	char many[32];	/* (plotted later: kept in the control) */
	plot_style_t button = *plot_style_fill_white;
	struct rect r;
	size_t fit;
	int room;

	font_plot_style_from_css(unit_len_ctx, box->style, &fstyle);
	fstyle.background = background_colour;

	/* the button */
	res = guit->layout->width(&fstyle, label, strlen(label), &text_width);
	if (res != NSERROR_OK)
		return false;
	r.x0 = x;
	r.y0 = y;
	r.x1 = x + (int)((text_width + 16) * scale);
	r.y1 = y + height;
	button.fill_colour = 0x00e6e6e6;
	button.stroke_type = PLOT_OP_TYPE_SOLID;
	button.stroke_width = plot_style_int_to_fixed(1);
	button.stroke_colour = 0x00808080;
	if (ctx->plot->rectangle(ctx, &button, &r) != NSERROR_OK)
		return false;
	{
		plot_font_style_t bs = fstyle;
		bs.background = button.fill_colour;
		bs.foreground = 0;
		if (ctx->plot->text(ctx, &bs, x + (int)(8 * scale),
				y + height * 0.72, label, strlen(label)) !=
				NSERROR_OK)
			return false;
	}

	/* the file's name, or how many there are */
	if (paths == NULL) {
		text = "No file chosen";
	} else if (strchr(paths, '\n') != NULL) {
		int n = 1;
		for (text = paths; *text != 0; text++)
			n += *text == '\n';
		snprintf(many, sizeof many, "%d files", n);
		if (box->gadget->value == NULL ||
		    strcmp(box->gadget->value, many) != 0) {
			free(box->gadget->value);
			box->gadget->value = strdup(many);
		}
		text = box->gadget->value != NULL ? box->gadget->value : "";
	} else {
		text = strrchr(paths, '/');
		text = text != NULL ? text + 1 : paths;
	}
	length = strlen(text);
	x = r.x1 + (int)(8 * scale);
	room = (width - (r.x1 - r.x0)) / scale - 8;
	res = guit->layout->width(&fstyle, text, length, &text_width);
	if (res != NSERROR_OK)
		return false;
	if (text_width > room) {
		if (room <= 0 || guit->layout->position(&fstyle, text, length,
				room, &fit, &text_width) != NSERROR_OK)
			return true;
		length = min(length, fit);
	}
	res = ctx->plot->text(ctx, &fstyle, x, y + height * 0.72, text, length);
	if (res != NSERROR_OK) {
		return false;
	}
	return true;
}


/**
 * Is the box's background image really a CSS mask (see libcss)?  A mask is
 * drawn as its shape painted in the background colour, and nothing at all
 * if the mask image is not available.
 */
static bool html_redraw_bg_is_mask(const css_computed_style *style)
{
	lwc_string *u = NULL;
	size_t len;

	if (style == NULL || css_computed_background_image(style, &u) !=
			CSS_BACKGROUND_IMAGE_IMAGE || u == NULL)
		return false;
	len = lwc_string_length(u);
	return len >= 8 &&
		memcmp(lwc_string_data(u) + len - 8, "#ns-mask", 8) == 0;
}

/**
 * The part of an SVG image that a background's address asks for,
 * "image.svg#svgView(viewBox(x,y,width,height))"; NULL if it does not.
 */
static const float *html_bg_svg_view(const css_computed_style *style)
{
	static float v[4];
	lwc_string *u = NULL;
	const char *p;
	char *end;
	int i;

	if (style == NULL || css_computed_background_image(style, &u) !=
			CSS_BACKGROUND_IMAGE_IMAGE || u == NULL)
		return NULL;
	p = strstr(lwc_string_data(u), "#svgView(");
	if (p == NULL || (p = strstr(p, "viewBox(")) == NULL)
		return NULL;
	p += 8;
	for (i = 0; i < 4; i++) {
		while (*p == ',' || *p == ' ' || strncmp(p, "%20", 3) == 0)
			p += *p == '%' ? 3 : 1;
		v[i] = strtof(p, &end);
		if (end == p)
			return NULL;
		p = end;
	}
	return v[2] > 0 && v[3] > 0 ? v : NULL;
}

/* plot a mask image: shape of the content in the colour */
static void html_redraw_mask(struct hlcache_handle *h,
		struct content_redraw_data *data, const struct rect *r,
		const struct redraw_context *ctx, css_color bgcol)
{
	struct redraw_context mctx = *ctx;

	if (nscss_color_is_transparent(bgcol))
		return;
	mctx.mask = true;
	mctx.mask_colour = nscss_color_to_ns(bgcol);
	content_redraw(h, data, r, &mctx);
}



/* ---- border-radius ------------------------------------------------ */

/** corner radii in device px: tl, tr, br, bl */
struct html_radii {
	float rx[4], ry[4];
};

/** the box whose background/border is being drawn rounded */
static struct {
	struct box *box;
	struct rect bb;		/**< unclipped border box */
	struct html_radii rad;
} html_rr;

static bool html_box_radii(const struct box *box, float w, float h,
		float scale, const css_unit_ctx *uctx, struct html_radii *rad)
{
	uint8_t (*get[4])(const css_computed_style *, css_fixed *,
			css_unit *) = {
		css_computed_ns_radius_tl, css_computed_ns_radius_tr,
		css_computed_ns_radius_br, css_computed_ns_radius_bl
	};
	bool any = false;
	float f = 1;
	int i;

	if (box->style == NULL || w <= 0 || h <= 0)
		return false;
	for (i = 0; i < 4; i++) {
		css_fixed v = 0;
		css_unit u = CSS_UNIT_PX;
		get[i](box->style, &v, &u);
		rad->rx[i] = rad->ry[i] = 0;
		if (v <= 0)
			continue;
		if (u == CSS_UNIT_PCT) {
			rad->rx[i] = w * FIXTOFLT(v) / 100.f;
			rad->ry[i] = h * FIXTOFLT(v) / 100.f;
		} else {
			rad->rx[i] = rad->ry[i] = FIXTOFLT(
				css_unit_len2device_px(box->style, uctx,
						v, u)) * scale;
		}
		if (rad->rx[i] >= 0.5f && rad->ry[i] >= 0.5f)
			any = true;
		else
			rad->rx[i] = rad->ry[i] = 0;
	}
	if (!any)
		return false;
	/* overlapping curves scale down together */
#define FIT(len, a, b) if ((a) + (b) > 0 && (len) / ((a) + (b)) < f) \
		f = (len) / ((a) + (b))
	FIT(w, rad->rx[0], rad->rx[1]);
	FIT(w, rad->rx[3], rad->rx[2]);
	FIT(h, rad->ry[0], rad->ry[3]);
	FIT(h, rad->ry[1], rad->ry[2]);
#undef FIT
	if (f < 1) {
		for (i = 0; i < 4; i++) {
			rad->rx[i] *= f;
			rad->ry[i] *= f;
		}
	}
	return true;
}

/* append a rounded rectangle contour; reverse: anticlockwise (a hole) */
static unsigned int html_rr_path(float *p, float x0, float y0,
		float x1, float y1, const struct html_radii *r, bool reverse)
{
	const float k = 0.5523f;
	/* corner points going clockwise from the top left */
	float c[4][2][2], cp[4][2][2];
	unsigned int n = 0;
	int i;

	/* corner i: start point, end point (clockwise) and controls */
	c[0][0][0] = x0;		c[0][0][1] = y0 + r->ry[0];
	c[0][1][0] = x0 + r->rx[0];	c[0][1][1] = y0;
	c[1][0][0] = x1 - r->rx[1];	c[1][0][1] = y0;
	c[1][1][0] = x1;		c[1][1][1] = y0 + r->ry[1];
	c[2][0][0] = x1;		c[2][0][1] = y1 - r->ry[2];
	c[2][1][0] = x1 - r->rx[2];	c[2][1][1] = y1;
	c[3][0][0] = x0 + r->rx[3];	c[3][0][1] = y1;
	c[3][1][0] = x0;		c[3][1][1] = y1 - r->ry[3];
	cp[0][0][0] = x0;		cp[0][0][1] = y0 + r->ry[0] * (1 - k);
	cp[0][1][0] = x0 + r->rx[0] * (1 - k); cp[0][1][1] = y0;
	cp[1][0][0] = x1 - r->rx[1] * (1 - k); cp[1][0][1] = y0;
	cp[1][1][0] = x1;		cp[1][1][1] = y0 + r->ry[1] * (1 - k);
	cp[2][0][0] = x1;		cp[2][0][1] = y1 - r->ry[2] * (1 - k);
	cp[2][1][0] = x1 - r->rx[2] * (1 - k); cp[2][1][1] = y1;
	cp[3][0][0] = x0 + r->rx[3] * (1 - k); cp[3][0][1] = y1;
	cp[3][1][0] = x0;		cp[3][1][1] = y1 - r->ry[3] * (1 - k);

	if (!reverse) {
		p[n++] = PLOTTER_PATH_MOVE;
		p[n++] = c[0][0][0]; p[n++] = c[0][0][1];
		for (i = 0; i < 4; i++) {
			if (i > 0) {
				p[n++] = PLOTTER_PATH_LINE;
				p[n++] = c[i][0][0]; p[n++] = c[i][0][1];
			}
			p[n++] = PLOTTER_PATH_BEZIER;
			p[n++] = cp[i][0][0]; p[n++] = cp[i][0][1];
			p[n++] = cp[i][1][0]; p[n++] = cp[i][1][1];
			p[n++] = c[i][1][0]; p[n++] = c[i][1][1];
		}
	} else {
		p[n++] = PLOTTER_PATH_MOVE;
		p[n++] = c[0][0][0]; p[n++] = c[0][0][1];
		for (i = 3; i >= 0; i--) {
			p[n++] = PLOTTER_PATH_LINE;
			p[n++] = c[i][1][0]; p[n++] = c[i][1][1];
			p[n++] = PLOTTER_PATH_BEZIER;
			p[n++] = cp[i][1][0]; p[n++] = cp[i][1][1];
			p[n++] = cp[i][0][0]; p[n++] = cp[i][0][1];
			p[n++] = c[i][0][0]; p[n++] = c[i][0][1];
		}
	}
	p[n++] = PLOTTER_PATH_CLOSE;
	return n;
}

static bool html_rr_clip(const struct rect *a, const struct rect *b,
		struct rect *o)
{
	o->x0 = a->x0 > b->x0 ? a->x0 : b->x0;
	o->y0 = a->y0 > b->y0 ? a->y0 : b->y0;
	o->x1 = a->x1 < b->x1 ? a->x1 : b->x1;
	o->y1 = a->y1 < b->y1 ? a->y1 : b->y1;
	return o->x0 < o->x1 && o->y0 < o->y1;
}

/**
 * Fill a rounded rectangle (inset NULL) or a rounded ring of the given
 * border widths (t, r, b, l).  Only the top and bottom bands, which hold
 * the curves, are path-filled; the rest is plain rectangles.  The plot
 * clip is left at \a clip.
 */
static bool html_redraw_rounded(const struct redraw_context *ctx,
		const struct rect *bb, const struct html_radii *rad,
		const int *inset, colour c, const struct rect *clip)
{
	static const float ident[6] = { 1, 0, 0, 1, 0, 0 };
	float path[2 * 48];
	unsigned int n;
	int top = 0, bot = 0, h = bb->y1 - bb->y0;
	struct rect band, o;
	plot_style_t ps = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.fill_colour = c,
		.stroke_type = PLOT_OP_TYPE_NONE,
		.stroke_colour = NS_TRANSPARENT,
	};

	top = (int) ceilf(rad->ry[0] > rad->ry[1] ? rad->ry[0] : rad->ry[1]);
	bot = (int) ceilf(rad->ry[3] > rad->ry[2] ? rad->ry[3] : rad->ry[2]);
	if (inset) {
		if (inset[0] > top) top = inset[0];
		if (inset[2] > bot) bot = inset[2];
	}
	if (top + bot > h) {
		top = h / 2 + (h & 1);
		bot = h - top;
	}

	n = html_rr_path(path, bb->x0, bb->y0, bb->x1, bb->y1, rad, false);
	if (inset) {
		struct html_radii ir;
		int i;
		float ix0 = bb->x0 + inset[3], iy0 = bb->y0 + inset[0];
		float ix1 = bb->x1 - inset[1], iy1 = bb->y1 - inset[2];
		for (i = 0; i < 4; i++) {
			float bx = (i == 0 || i == 3) ? inset[3] : inset[1];
			float by = (i < 2) ? inset[0] : inset[2];
			ir.rx[i] = rad->rx[i] - bx;
			ir.ry[i] = rad->ry[i] - by;
			if (ir.rx[i] < 0 || ir.ry[i] < 0)
				ir.rx[i] = ir.ry[i] = 0;
		}
		if (ix0 < ix1 && iy0 < iy1)
			n += html_rr_path(path + n, ix0, iy0, ix1, iy1,
					&ir, true);
	}

	/* top and bottom bands: the path */
	band = *bb;
	band.y1 = bb->y0 + top;
	if (top > 0 && html_rr_clip(&band, clip, &o)) {
		ctx->plot->clip(ctx, &o);
		ctx->plot->path(ctx, &ps, path, n, ident);
	}
	band = *bb;
	band.y0 = bb->y1 - bot;
	if (bot > 0 && html_rr_clip(&band, clip, &o)) {
		ctx->plot->clip(ctx, &o);
		ctx->plot->path(ctx, &ps, path, n, ident);
	}
	ctx->plot->clip(ctx, clip);

	/* the middle */
	band = *bb;
	band.y0 = bb->y0 + top;
	band.y1 = bb->y1 - bot;
	if (band.y0 < band.y1) {
		if (inset == NULL) {
			if (html_rr_clip(&band, clip, &o))
				ctx->plot->rectangle(ctx, &ps, &o);
		} else {
			struct rect side = band;
			side.x1 = bb->x0 + inset[3];
			if (inset[3] > 0 && html_rr_clip(&side, clip, &o))
				ctx->plot->rectangle(ctx, &ps, &o);
			side = band;
			side.x0 = bb->x1 - inset[1];
			if (inset[1] > 0 && html_rr_clip(&side, clip, &o))
				ctx->plot->rectangle(ctx, &ps, &o);
		}
	}
	return true;
}

/* rounded border when every side is the same visible solid-ish border */
static bool html_redraw_rounded_border(struct box *box,
		const struct redraw_context *ctx, const struct rect *clip,
		float scale)
{
	int w[4], i;
	css_color c = box->border[TOP].c;

	for (i = 0; i < 4; i++) {
		const struct box_border *b = &box->border[i];
		if (b->width <= 0 || b->c != c ||
				b->style == CSS_BORDER_STYLE_NONE ||
				b->style == CSS_BORDER_STYLE_HIDDEN)
			return false;
		w[i] = (int) (b->width * scale + 0.5f);
		if (w[i] < 1)
			w[i] = 1;
	}
	if (nscss_color_is_transparent(c))
		return true;
	return html_redraw_rounded(ctx, &html_rr.bb, &html_rr.rad, w,
			nscss_color_to_ns(c), clip);
}

/** a point of a rounded contour: corner i, \a t of the way along it */
static void html_rr_point(const struct rect *bb, const struct html_radii *rad,
		const int *inset, int i, float t, float *x, float *y)
{
	/* from the middle of the left edge's end, clockwise */
	float a = (float) M_PI * (1 + i / 2.f + t / 2.f);
	float bx = (i == 0 || i == 3) ? inset[3] : inset[1];
	float by = (i < 2) ? inset[0] : inset[2];
	float rx = rad->rx[i] - bx, ry = rad->ry[i] - by;

	if (rx < 0 || ry < 0)
		rx = ry = 0;
	*x = ((i == 0 || i == 3) ? bb->x0 + bx + rx : bb->x1 - bx - rx) +
		cosf(a) * rx;
	*y = ((i < 2) ? bb->y0 + by + ry : bb->y1 - by - ry) + sinf(a) * ry;
}

/* rounded border whose sides differ (a spinner has one or two of them
 * coloured): each side by itself, up to the middle of its corners */
static bool html_redraw_rounded_sides(struct box *box,
		const struct redraw_context *ctx, const struct rect *clip,
		float scale)
{
	static const float ident[6] = { 1, 0, 0, 1, 0, 0 };
	static const int none[4] = { 0, 0, 0, 0 };
	float path[3 * 4 * 9 + 1];
	int w[4], i, j;

	for (i = 0; i < 4; i++) {
		const struct box_border *b = &box->border[i];
		bool shown = b->width > 0 && b->style != CSS_BORDER_STYLE_NONE &&
				b->style != CSS_BORDER_STYLE_HIDDEN;
		if (shown && b->style != CSS_BORDER_STYLE_SOLID)
			return false;
		w[i] = shown ? (int) (b->width * scale + 0.5f) : 0;
		if (shown && w[i] < 1)
			w[i] = 1;
	}
	ctx->plot->clip(ctx, clip);
	for (i = 0; i < 4; i++) {
		unsigned int n = 0;
		plot_style_t ps = {
			.fill_type = PLOT_OP_TYPE_SOLID,
			.fill_colour = nscss_color_to_ns(box->border[i].c),
			.stroke_type = PLOT_OP_TYPE_NONE,
			.stroke_colour = NS_TRANSPARENT,
		};
		if (w[i] == 0 || nscss_color_is_transparent(box->border[i].c))
			continue;
		/* out along the outer edge, back along the inner one */
		for (j = 0; j < 36; j++) {
			int k = j < 18 ? j : 35 - j;
			path[n] = n == 0 ? PLOTTER_PATH_MOVE :
					PLOTTER_PATH_LINE;
			html_rr_point(&html_rr.bb, &html_rr.rad,
					j < 18 ? none : w,
					k < 9 ? i : (i + 1) % 4,
					k < 9 ? 0.5f + k / 16.f :
					(k - 9) / 16.f,
					&path[n + 1], &path[n + 2]);
			n += 3;
		}
		path[n++] = PLOTTER_PATH_CLOSE;
		ctx->plot->path(ctx, &ps, path, n, ident);
	}
	return true;
}


/* ---- linear gradients ---------------------------------------------- */

#define GRAD_MAX_STOPS 16

struct grad_stop {
	float pos;		/**< px along the gradient line */
	float r, g, b, a;	/**< premultiplied, 0..1 */
};

struct grad {
	char flag;		/**< A, O or U (see libcss language.c) */
	float dx, dy;		/**< unit direction */
	float len;		/**< gradient line length (device px) */
	bool repeats;
	bool conic;		/**< dx is where it starts, degrees */
	bool radial;
	float cx, cy;		/**< centre, from the area's */
	float rx, ry;		/**< radial: where 100% is */
	int n;
	struct grad_stop st[GRAD_MAX_STOPS];
};

/* parse the compact text for an area of w x h device px */
/** the "shape extent, sizes, centre" of a radial one (see language.c) */
static void grad_parse_radial(const char *p, float w, float h, float scale,
		struct grad *g)
{
	const char shape = p[0], ext = p[1], to = p[2];
	float v[4], dx[2], dy[2], x, y;
	int i;

	p += 3;
	for (i = 0; i < 4; i++) {
		char *e;
		v[i] = strtof(*p == ',' ? p + 1 : p, &e);
		if (*e == '%')
			v[i] *= (i & 1 ? h : w) / 100.f;
		else
			v[i] *= scale;
		p = *e != '\0' ? e + 1 : e;
	}
	g->radial = true;
	g->cx = v[2] - w / 2;
	g->cy = v[3] - h / 2;
	/* the nearer and the farther side, each way */
	x = fabsf(v[2]);
	y = fabsf(w - v[2]);
	dx[0] = x < y ? x : y;
	dx[1] = x < y ? y : x;
	x = fabsf(v[3]);
	y = fabsf(h - v[3]);
	dy[0] = x < y ? x : y;
	dy[1] = x < y ? y : x;
	i = ext == 'f';
	if (ext == 'L') {
		g->rx = v[0];
		g->ry = v[1];
	} else if (shape == 'c') {
		if (to == 'C')
			g->rx = hypotf(dx[i], dy[i]);
		else
			g->rx = (i ? dx[i] > dy[i] : dx[i] < dy[i]) ?
					dx[i] : dy[i];
		g->ry = g->rx;
	} else {
		/* (an ellipse through a corner is that through the sides,
		 * the square root of 2 larger) */
		g->rx = dx[i] * (to == 'C' ? 1.41421356f : 1);
		g->ry = dy[i] * (to == 'C' ? 1.41421356f : 1);
	}
	if (g->rx < 0.01f)
		g->rx = 0.01f;
	if (g->ry < 0.01f)
		g->ry = 0.01f;
}

static bool grad_parse(const char *t, float w, float h, float scale,
		struct grad *g)
{
	float ang, a;
	const char *p;
	float raw[GRAD_MAX_STOPS];
	bool set[GRAD_MAX_STOPS];
	int i, j;

	g->flag = t[0];
	g->radial = g->conic = false;
	p = t + 1;
	g->repeats = *p == 'R';
	if (g->repeats)
		p++;
	ang = 0;
	if (*p == 'k') {
		char *e;
		g->conic = true;
		g->dx = strtof(p + 1, &e);
		g->cx = strtof(e + 1, &e);
		g->cx = *e == '%' ? g->cx * w / 100.f : g->cx * scale;
		g->cy = strtof(e + 2, &e);
		g->cy = *e == '%' ? g->cy * h / 100.f : g->cy * scale;
		g->cx -= w / 2;
		g->cy -= h / 2;
	} else if (*p == 'r') {
		grad_parse_radial(p + 1, w, h, scale, g);
	} else if (*p == 'c') {
		float d = atan2f(h, w) * 180.f / (float) M_PI;
		switch (p[1]) {
		case '1': ang = d; break;
		case '2': ang = 180.f - d; break;
		case '3': ang = 180.f + d; break;
		default: ang = 360.f - d; break;
		}
	} else {
		ang = strtof(p, NULL);
	}
	a = ang * (float) M_PI / 180.f;
	if (g->conic) {
		g->dy = 0;
		g->len = 360;
	} else {
		g->dx = sinf(a);
		g->dy = -cosf(a);
		g->len = fabsf(w * g->dx) + fabsf(h * g->dy);
	}
	if (g->radial)
		g->len = g->rx;
	if (g->len < 1)
		g->len = 1;
	g->n = 0;
	while ((p = strchr(p, ';')) != NULL && g->n < GRAD_MAX_STOPS) {
		unsigned long c;
		char *e;
		struct grad_stop *st = &g->st[g->n];
		p++;
		c = strtoul(p, &e, 16);
		if (*e != '@')
			return false;
		st->a = ((c >> 24) & 0xff) / 255.f;
		st->r = ((c >> 16) & 0xff) / 255.f * st->a;
		st->g = ((c >> 8) & 0xff) / 255.f * st->a;
		st->b = (c & 0xff) / 255.f * st->a;
		e++;
		set[g->n] = (*e != '?');
		if (set[g->n]) {
			float v = strtof(e, &e);
			raw[g->n] = (*e == '%') ? v * g->len / 100.f :
				v * scale;
		}
		g->n++;
	}
	if (g->n < 2)
		return false;
	/* auto positions: ends at 0 and len, others spread evenly */
	if (!set[0]) { raw[0] = 0; set[0] = true; }
	if (!set[g->n - 1]) { raw[g->n - 1] = g->len; set[g->n - 1] = true; }
	for (i = 1; i < g->n; i++) {
		if (raw[i] < raw[i - 1] && set[i])
			raw[i] = raw[i - 1];
		if (!set[i]) {
			for (j = i + 1; !set[j]; j++)
				;
			raw[i] = raw[i - 1] + (raw[j] - raw[i - 1]) / (j - i + 1);
			set[i] = true;
		}
	}
	for (i = 0; i < g->n; i++)
		g->st[i].pos = raw[i];
	return true;
}

/* colour (NetSurf: top byte 255 - alpha) at distance t along the line */
static colour grad_colour(const struct grad *g, float t)
{
	const struct grad_stop *a, *b;
	float f, r, gg, bb, al;
	int i;
	unsigned int ir, ig, ib, ia;

	if (g->repeats) {
		const float first = g->st[0].pos;
		const float period = g->st[g->n - 1].pos - first;
		if (period > 0.001f) {
			t = fmodf(t - first, period);
			t += t < 0 ? first + period : first;
		}
	}
	if (t <= g->st[0].pos) {
		a = b = &g->st[0];
		f = 0;
	} else if (t >= g->st[g->n - 1].pos) {
		a = b = &g->st[g->n - 1];
		f = 0;
	} else {
		for (i = 1; i < g->n && g->st[i].pos < t; i++)
			;
		a = &g->st[i - 1];
		b = &g->st[i];
		f = (b->pos > a->pos) ? (t - a->pos) / (b->pos - a->pos) : 1;
	}
	al = a->a + (b->a - a->a) * f;
	if (al <= 0.002f)
		return NS_TRANSPARENT;
	r = (a->r + (b->r - a->r) * f) / al;
	gg = (a->g + (b->g - a->g) * f) / al;
	bb = (a->b + (b->b - a->b) * f) / al;
	ir = r * 255 + 0.5f; ig = gg * 255 + 0.5f; ib = bb * 255 + 0.5f;
	ia = al * 255 + 0.5f;
	if (ir > 255) ir = 255;
	if (ig > 255) ig = 255;
	if (ib > 255) ib = 255;
	if (ia > 255) ia = 255;
	return ((255 - ia) << 24) | (ib << 16) | (ig << 8) | ir;
}

/** the distance along the gradient of a point, from the middle of the area */
static float grad_at(const struct grad *g, float px, float py)
{
	if (g->conic) {
		float a = atan2f(px - g->cx, g->cy - py) * 180.f /
				(float) M_PI - g->dx;
		a = fmodf(a, 360.f);
		return a < 0 ? a + 360.f : a;
	}
	if (g->radial)
		return hypotf((px - g->cx) / g->rx, (py - g->cy) / g->ry) *
				g->len;
	return px * g->dx + py * g->dy + g->len / 2;
}

/** the mean colour of a pixel (rx, ry: half its size) with hard edges */
static colour grad_mean(const struct grad *g, float px, float py,
		float rx, float ry)
{
	unsigned int r = 0, gg = 0, b = 0, a = 0;
	int i;

	for (i = 0; i < 4; i++) {
		colour c = grad_colour(g, grad_at(g,
				px + (i & 1 ? rx : -rx) / 2,
				py + (i & 2 ? ry : -ry) / 2));
		unsigned int o = 255 - (c >> 24);
		r += (c & 0xff) * o;
		gg += ((c >> 8) & 0xff) * o;
		b += ((c >> 16) & 0xff) * o;
		a += o;
	}
	if (a < 4)
		return NS_TRANSPARENT;
	return ((255 - a / 4) << 24) | ((b / a) << 16) | ((gg / a) << 8) |
			(r / a);
}

/* gradients are drawn as a small stretched bitmap; the plot may be
 * deferred (knockout), so bitmaps live in a cache and are only freed when
 * not used in the current redraw */
#define GRAD_CACHE 24
static struct {
	lwc_string *text;
	int w, h;		/**< area size */
	void *bitmap;
	unsigned int frame;
} grad_cache[GRAD_CACHE];
static unsigned int html_redraw_frame;

static void *grad_bitmap(lwc_string *text, const struct grad *g, int w,
		int h, bool vert, bool horz)
{
	int i, victim = -1, bw, bh, x, y;
	unsigned char *buf;
	size_t stride;
	void *bm;

	for (i = 0; i < GRAD_CACHE; i++) {
		if (grad_cache[i].bitmap && grad_cache[i].text == text &&
				grad_cache[i].w == w && grad_cache[i].h == h) {
			grad_cache[i].frame = html_redraw_frame;
			return grad_cache[i].bitmap;
		}
	}
	for (i = 0; i < GRAD_CACHE; i++) {
		if (grad_cache[i].bitmap == NULL) {
			victim = i;
			break;
		}
		if (grad_cache[i].frame != html_redraw_frame &&
				(victim < 0 || grad_cache[i].frame <
				 grad_cache[victim].frame))
			victim = i;
	}
	if (victim < 0)
		return NULL;
	if (grad_cache[victim].bitmap) {
		guit->bitmap->destroy(grad_cache[victim].bitmap);
		lwc_string_unref(grad_cache[victim].text);
		grad_cache[victim].bitmap = NULL;
	}
	if (vert) {
		bw = 1;
		bh = h < 512 ? h : 512;
	} else if (horz) {
		bw = w < 512 ? w : 512;
		bh = 1;
	} else {
		/* (backgrounds several screens wide show their steps) */
		int cw = w > 1200 ? 384 : w > 400 ? 192 : 96;
		int ch = h > 1200 ? 256 : 96;
		if ((g->radial || g->conic) && ch < 192)
			ch = 192;
		if ((g->radial || g->conic) && cw < 192)
			cw = 192;
		if (g->repeats)
			cw = ch = 400;	/* (its stripes would blur) */
		bw = w < cw ? w : cw;
		bh = h < ch ? h : ch;
	}
	if (bw < 1) bw = 1;
	if (bh < 1) bh = 1;
	bm = guit->bitmap->create(bw, bh, BITMAP_NONE);
	if (bm == NULL)
		return NULL;
	buf = guit->bitmap->get_buffer(bm);
	stride = guit->bitmap->get_rowstride(bm);
	for (y = 0; y < bh; y++) {
		unsigned char *row = buf + y * stride;
		float py = ((y + 0.5f) * h / bh) - h / 2.f;
		for (x = 0; x < bw; x++) {
			float px = ((x + 0.5f) * w / bw) - w / 2.f;
			colour c = g->repeats || g->conic ?
				grad_mean(g, px, py, w / (2.f * bw),
						h / (2.f * bh)) :
				grad_colour(g, grad_at(g, px, py));
			if (c == NS_TRANSPARENT) {
				memset(row + x * 4, 0, 4);
				continue;
			}
			row[x * 4 + 0] = c & 0xff;
			row[x * 4 + 1] = (c >> 8) & 0xff;
			row[x * 4 + 2] = (c >> 16) & 0xff;
			row[x * 4 + 3] = 255 - ((c >> 24) & 0xff);
		}
	}
	guit->bitmap->set_opaque(bm, false);
	guit->bitmap->modified(bm);
	grad_cache[victim].bitmap = bm;
	grad_cache[victim].text = lwc_string_ref(text);
	grad_cache[victim].w = w;
	grad_cache[victim].h = h;
	grad_cache[victim].frame = html_redraw_frame;
	return bm;
}

/** Where a gradient with a background-size goes (device px) */
struct grad_tile {
	int x, y, w, h;
	bool repeat_x, repeat_y;
};

/** most copies of a gradient drawn in one background */
#define GRAD_MAX_TILES 4000

/**
 * Work out the size, place and repetition of a gradient.
 *
 * \param style  the background's style
 * \param uctx   length conversion context
 * \param x, y   padding edge of the box (device px)
 * \param bw, bh its padding box (CSS px)
 * \param t      filled in when true is returned
 * \return false when it simply fills the box
 */
static bool html_grad_tile(const css_computed_style *style,
		const css_unit_ctx *uctx, int x, int y, float bw, float bh,
		float scale, struct grad_tile *t)
{
	css_fixed lw = INTTOFIX(-1), lh = INTTOFIX(-1), hp = 0, vp = 0;
	css_unit uw = CSS_UNIT_PX, uh = CSS_UNIT_PX;
	css_unit hu = CSS_UNIT_PX, vu = CSS_UNIT_PX;
	lwc_string *url = NULL;
	float w = bw, h = bh;

	css_computed_ns_bg_size_w(style, &lw, &uw);
	css_computed_ns_bg_size_h(style, &lh, &uh);
	/* auto, cover and contain: a gradient has no size or ratio of its
	 * own, so each fills the box */
	if (lw < 0 && lh < 0)
		return false;
	/* the size is the image's, when there is one */
	if (css_computed_background_image(style, &url) ==
			CSS_BACKGROUND_IMAGE_IMAGE && url != NULL)
		return false;
	if (lw >= 0)
		w = (uw == CSS_UNIT_PCT) ? bw * FIXTOFLT(lw) / 100.f :
			FIXTOFLT(css_unit_len2device_px(style, uctx, lw, uw));
	if (lh >= 0)
		h = (uh == CSS_UNIT_PCT) ? bh * FIXTOFLT(lh) / 100.f :
			FIXTOFLT(css_unit_len2device_px(style, uctx, lh, uh));
	if (w == bw && h == bh)
		return false;

	css_computed_background_position(style, &hp, &hu, &vp, &vu);
	t->x = x + (hu == CSS_UNIT_PCT ? css_calc_px(style, uctx, hp, bw - w) :
		FIXTOFLT(css_unit_len2device_px(style, uctx, hp, hu))) * scale;
	t->y = y + (vu == CSS_UNIT_PCT ? css_calc_px(style, uctx, vp, bh - h) :
		FIXTOFLT(css_unit_len2device_px(style, uctx, vp, vu))) * scale;
	/* (none at all is drawn of one of size 0) */
	t->w = w > 0 && w * scale < 1 ? 1 : (int) (w * scale + 0.5f);
	t->h = h > 0 && h * scale < 1 ? 1 : (int) (h * scale + 0.5f);
	switch (css_computed_background_repeat(style)) {
	case CSS_BACKGROUND_REPEAT_REPEAT_X:
		t->repeat_x = true;
		t->repeat_y = false;
		break;
	case CSS_BACKGROUND_REPEAT_REPEAT_Y:
		t->repeat_x = false;
		t->repeat_y = true;
		break;
	case CSS_BACKGROUND_REPEAT_NO_REPEAT:
		t->repeat_x = t->repeat_y = false;
		break;
	default:
		t->repeat_x = t->repeat_y = true;
		break;
	}
	return true;
}

/**
 * A repeating linear gradient over a whole box is the same again after a
 * period along the line, so also after some way across and down: draw it as
 * a gradient of that size, repeated.
 *
 * \param g   the gradient for the area w x h; made one for the tile
 * \param t   filled in: its size, and its place from the area's corner
 * \return false if that would not do
 */
static bool grad_period(struct grad *g, int w, int h, struct grad_tile *t)
{
	const float period = g->st[g->n - 1].pos - g->st[0].pos;
	const float ax = fabsf(g->dx), ay = fabsf(g->dy);
	float at, pw, ph;
	int i;

	if (!g->repeats || g->radial || g->conic || period < 1)
		return false;
	/* (straight ones: any size will do for the other side) */
	pw = ax < 0.001f ? 32 : period / ax;
	ph = ay < 0.001f ? 32 : period / ay;
	if (pw > 300 || ph > 300 || pw >= w || ph >= h)
		return false;
	at = grad_at(g, -w / 2.f, -h / 2.f);	/* at the area's corner */
	t->x = t->y = 0;
	t->w = (int) (pw + 0.5f);
	t->h = (int) (ph + 0.5f);
	t->repeat_x = t->repeat_y = true;
	if (t->w < 1)
		t->w = 1;
	if (t->h < 1)
		t->h = 1;
	/* one period across and down, exactly, in whole pixels */
	g->dx = ax < 0.001f ? 0 : (g->dx < 0 ? -period : period) / t->w;
	g->dy = ay < 0.001f ? 0 : (g->dy < 0 ? -period : period) / t->h;
	/* grad_at() measures from the middle, plus half the length */
	at += (t->w * g->dx + t->h * g->dy) / 2 - g->len / 2;
	for (i = 0; i < g->n; i++)
		g->st[i].pos -= at;
	return true;
}

/**
 * Draw a gradient over \a area (device px), within \a clip, cut to
 * the rounded corners \a rad (or NULL).  The plot clip is left at clip.
 * \a tile: its own size and place in there, or NULL.
 */
static void html_redraw_gradient(const struct redraw_context *ctx,
		lwc_string *text, const struct rect *area,
		const struct html_radii *rad, float scale,
		const struct rect *clip, const struct grad_tile *tile)
{
	struct grad g;
	int w = area->x1 - area->x0, h = area->y1 - area->y0;
	struct rect o;
	bool vert, horz;
	int tx0 = area->x0, ty0 = area->y0, tx1, ty1, tx, ty;
	struct grad_tile period;

	if (w <= 0 || h <= 0 || !html_rr_clip(area, clip, &o))
		return;
	if (tile != NULL) {
		w = tile->w;
		h = tile->h;
		tx0 = tile->x;
		ty0 = tile->y;
		if (w <= 0 || h <= 0 || w > 32000 || h > 32000)
			return;
	}
	if (!grad_parse(lwc_string_data(text), w, h, scale, &g))
		return;
	if (tile == NULL && grad_period(&g, w, h, &period)) {
		tile = &period;
		w = period.w;
		h = period.h;
	}
	/* (few rows of a repeating one would have to be stretched far) */
	vert = !g.radial && !g.conic && fabsf(g.dx) < 0.001f &&
			tile != &period;
	horz = !g.radial && !g.conic && fabsf(g.dy) < 0.001f &&
			tile != &period;

	/* the copies that show: from the first to the last in the clip */
	tx1 = tx0 + 1;
	ty1 = ty0 + 1;
	if (tile != NULL && tile->repeat_x) {
		tx0 -= ((tx0 - o.x0) / w + (tx0 > o.x0 ? 1 : 0)) * w;
		tx1 = o.x1;
	}
	if (tile != NULL && tile->repeat_y) {
		ty0 -= ((ty0 - o.y0) / h + (ty0 > o.y0 ? 1 : 0)) * h;
		ty1 = o.y1;
	}
	if ((long) ((tx1 - tx0) / w + 1) * ((ty1 - ty0) / h + 1) >
			GRAD_MAX_TILES)
		return;

	/* one stretched bitmap: a column for vertical gradients, a row for
	 * horizontal ones, else a small square */
	{
		void *bm = grad_bitmap(text, &g, w, h, vert, horz);
		bool rc = rad != NULL && ctx->plot->rounded_clip != NULL;
		float rr[8];
		int k;
		if (bm == NULL)
			return;
		if (rc) {
			for (k = 0; k < 4; k++) {
				rr[k * 2] = rad->rx[k];
				rr[k * 2 + 1] = rad->ry[k];
			}
			ctx->plot->rounded_clip(ctx, area, rr, true);
		}
		ctx->plot->clip(ctx, &o);
		for (ty = ty0; ty < ty1; ty += h) {
			for (tx = tx0; tx < tx1; tx += w)
				ctx->plot->bitmap(ctx, bm, tx, ty, w, h,
						0xffffff, BITMAPF_NONE);
		}
		if (rc)
			ctx->plot->rounded_clip(ctx, area, NULL, false);
	}
	ctx->plot->clip(ctx, clip);
}

/** Draw the gradients of a background that go over its image, or under it.
 * The text has them with a | between: one, then the others, topmost first
 * (see libcss, add_gradient_layers()). */
static void html_redraw_gradients(const struct redraw_context *ctx,
		lwc_string *text, bool over, const struct rect *area,
		const struct html_radii *rad, float scale,
		const struct rect *clip, const struct grad_tile *tile)
{
	const char *t = lwc_string_data(text);
	const char *const end = t + lwc_string_length(text);
	const char *e = end;
	/* the first is the lowest of those over, or the topmost of those
	 * under the image: a | of the others is that of a layer on it */
	const char *first = strchr(t, '|');
	const bool first_over = t[0] == 'O';

	if (first == NULL) {
		if (first_over == over)
			html_redraw_gradient(ctx, text, area, rad, scale,
					clip, tile);
		return;
	}
	for (int pass = 0; pass < 2; pass++) {
		if (pass == (over ? 0 : 1)) {
			lwc_string *one;
			if (first_over == over && lwc_intern_substring(text,
					0, first - t, &one) == lwc_error_ok) {
				html_redraw_gradient(ctx, one, area, rad,
						scale, clip, tile);
				lwc_string_unref(one);
			}
			continue;
		}
		while (e > first) {
			const char *s = e - 1;
			lwc_string *one;
			while (*s != '|')
				s--;
			if ((s[1] == 'O') == over && lwc_intern_substring(
					text, s + 1 - t, e - s - 1, &one) ==
					lwc_error_ok) {
				html_redraw_gradient(ctx, one, area, rad,
						scale, clip, tile);
				lwc_string_unref(one);
			}
			e = s;
		}
	}
}


#ifdef __webos__
int fb_webfont_baseline_shift(const plot_font_style_t *fstyle);
#endif

/** how far outlines and shadows may hang out of the boxes round them, px */
#define INK_ROOM 40

/* ---- box-shadow ------------------------------------------------------ */

/**
 * The colour of layer i of the n that make a blurred shadow's edge: where
 * layers 0 to i overlap, their alphas add up to (i + 1) / n of the shadow's.
 */
static colour html_shadow_colour(unsigned long col, float al, int i, int n)
{
	const float below = 1 - al * i / n;
	const float a = below <= 0 ? 1 : 1 - (1 - al * (i + 1) / n) / below;

	return ((255 - (unsigned int) (a * 255 + 0.5f)) << 24) |
		((col & 0xff) << 16) | (col & 0xff00) | ((col >> 16) & 0xff);
}

/**
 * Draw an outer box shadow around border box \a bb as up to three soft
 * rings (outside the box only), within \a clip.
 */
static void html_redraw_shadow_layer(const struct redraw_context *ctx,
		const struct box *box, const char *text, const struct rect *bb,
		float scale, const css_unit_ctx *uctx, const struct rect *clip)
{
	float ox, oy, blur, spread, al;
	unsigned long col;
	struct html_radii rad, lr;
	bool rounded;
	struct rect sr;
	int n, i, k;
	colour c;

	if (sscanf(text, "%f %f %f %f %lx", &ox, &oy, &blur,
			&spread, &col) != 5)
		return;
	al = ((col >> 24) & 0xff) / 255.f;
	if (al <= 0.01f || blur < 0)
		return;
	ox *= scale; oy *= scale; blur *= scale; spread *= scale;
	if (blur > 60 * scale)
		blur = 60 * scale;
	sr.x0 = bb->x0 + ox - spread;
	sr.y0 = bb->y0 + oy - spread;
	sr.x1 = bb->x1 + ox + spread;
	sr.y1 = bb->y1 + oy + spread;
	rounded = html_box_radii(box, bb->x1 - bb->x0, bb->y1 - bb->y0,
			scale, uctx, &rad);
	/* a layer per px of blur, up to 10 */
	n = (int) (blur + 0.5f);
	if (n < 1)
		n = 1;
	if (n > 10)
		n = 10;

	for (i = 0; i < n; i++) {
		float e = n == 1 ? 0 : blur / 2 - blur * i / (n - 1);
		c = html_shadow_colour(col, al, i, n);
		struct rect L;
		int ins[4];
		L.x0 = (int) floorf(sr.x0 - e);
		L.y0 = (int) floorf(sr.y0 - e);
		L.x1 = (int) ceilf(sr.x1 + e);
		L.y1 = (int) ceilf(sr.y1 + e);
		if (L.x0 >= L.x1 || L.y0 >= L.y1)
			continue;
		ins[0] = bb->y0 - L.y0;
		ins[1] = L.x1 - bb->x1;
		ins[2] = L.y1 - bb->y1;
		ins[3] = bb->x0 - L.x0;
		if (ins[0] <= 0 && ins[1] <= 0 && ins[2] <= 0 && ins[3] <= 0)
			continue;	/* hidden under the box */
		for (k = 0; k < 4; k++) {
			if (ins[k] < 0)
				ins[k] = 0;
		}
		for (k = 0; k < 4; k++) {
			float base = rounded ? rad.rx[k] : 0;
			float r = base + spread + e;
			if (!rounded)
				r = e > 0 ? e : 0;
			if (r < 0)
				r = 0;
			lr.rx[k] = lr.ry[k] = r;
		}
		{
			/* curves fit the layer */
			float w = L.x1 - L.x0, h = L.y1 - L.y0;
			for (k = 0; k < 4; k++) {
				if (lr.rx[k] > w / 2) lr.rx[k] = w / 2;
				if (lr.ry[k] > h / 2) lr.ry[k] = h / 2;
				if (lr.rx[k] < lr.ry[k]) lr.ry[k] = lr.rx[k];
				else lr.rx[k] = lr.ry[k];
			}
		}
		html_redraw_rounded(ctx, &L, &lr, ins, c, clip);
	}
}

/**
 * Draw an inset box shadow, inside padding box \a pb with corners \a pr.
 */
static void html_redraw_shadow_inset(const struct redraw_context *ctx,
		const char *text, const struct rect *pb,
		const struct html_radii *pr, float scale,
		const struct rect *clip)
{
	float ox, oy, blur, spread, al;
	const int w = pb->x1 - pb->x0, h = pb->y1 - pb->y0;
	unsigned long col;
	int n, i, k;
	colour c;

	if (sscanf(text, "%f %f %f %f i%lx", &ox, &oy, &blur,
			&spread, &col) != 5)
		return;
	al = ((col >> 24) & 0xff) / 255.f;
	if (al <= 0.01f || blur < 0 || w <= 0 || h <= 0)
		return;
	ox *= scale; oy *= scale; blur *= scale; spread *= scale;
	if (blur > 60 * scale)
		blur = 60 * scale;
	n = (int) (blur + 0.5f);
	if (n < 1)
		n = 1;
	if (n > 10)
		n = 10;

	for (i = 0; i < n; i++) {
		float e = spread + (n == 1 ? 0 :
				blur / 2 - blur * i / (n - 1));
		int ins[4];
		c = html_shadow_colour(col, al, i, n);
		ins[0] = (int) lroundf(e + oy);
		ins[1] = (int) lroundf(e - ox);
		ins[2] = (int) lroundf(e - oy);
		ins[3] = (int) lroundf(e + ox);
		for (k = 0; k < 4; k++) {
			if (ins[k] < 0)
				ins[k] = 0;
			if (ins[k] > (k & 1 ? w : h))
				ins[k] = k & 1 ? w : h;
		}
		if (ins[0] + ins[1] + ins[2] + ins[3] == 0)
			continue;
		if (ins[0] + ins[2] >= h || ins[1] + ins[3] >= w)
			html_redraw_rounded(ctx, pb, pr, NULL, c, clip);
		else
			html_redraw_rounded(ctx, pb, pr, ins, c, clip);
	}
}

/** the start of the next layer of a box-shadow's text, or NULL */
static const char *html_shadow_next(const char *s)
{
	int i;

	for (i = 0; s != NULL && i < 5; i++) {
		s = strchr(s, ' ');
		if (s != NULL)
			s++;
	}
	return s;
}

/** All the layers, the first one on top */
static void html_redraw_shadow(const struct redraw_context *ctx,
		const struct box *box, lwc_string *text, const struct rect *bb,
		float scale, const css_unit_ctx *uctx, const struct rect *clip)
{
	const char *layer[8], *s;
	int n = 0;

	for (s = lwc_string_data(text); s != NULL && n < 8;
			s = html_shadow_next(s))
		layer[n++] = s;
	while (n-- > 0)
		html_redraw_shadow_layer(ctx, box, layer[n], bb, scale, uctx,
				clip);
}

/** The inset layers, over the background of a box with border edge \a bb */
static void html_redraw_shadows_inset(const struct redraw_context *ctx,
		const struct box *box, const struct rect *bb, float scale,
		const css_unit_ctx *uctx, const struct rect *clip)
{
	const char *layer[8], *s;
	lwc_string *text = NULL;
	struct html_radii rad;
	struct rect pb;
	int n = 0, k, b[4];

	css_computed_ns_shadow(box->style, &text);
	if (text == NULL || strchr(lwc_string_data(text), 'i') == NULL)
		return;
	if (!html_box_radii(box, bb->x1 - bb->x0, bb->y1 - bb->y0,
			scale, uctx, &rad))
		memset(&rad, 0, sizeof(rad));
	for (k = 0; k < 4; k++)
		b[k] = (int) (box->border[k].width * scale);
	pb.x0 = bb->x0 + b[LEFT];
	pb.y0 = bb->y0 + b[TOP];
	pb.x1 = bb->x1 - b[RIGHT];
	pb.y1 = bb->y1 - b[BOTTOM];
	for (k = 0; k < 4; k++) {
		rad.rx[k] -= (k == 0 || k == 3) ? b[LEFT] : b[RIGHT];
		rad.ry[k] -= k < 2 ? b[TOP] : b[BOTTOM];
		if (rad.rx[k] < 0 || rad.ry[k] < 0)
			rad.rx[k] = rad.ry[k] = 0;
	}
	for (s = lwc_string_data(text); s != NULL && n < 8;
			s = html_shadow_next(s))
		layer[n++] = s;
	while (n-- > 0)
		html_redraw_shadow_inset(ctx, layer[n], &pb, &rad, scale,
				clip);
}

/** Draw the lines between the columns of a box, whose padding edge is at
 * x, y */
static void html_redraw_column_rules(const struct redraw_context *ctx,
		const struct box *box, int x, int y, float scale,
		const css_unit_ctx *uctx, const struct rect *clip)
{
	struct rect rule[32];
	plot_style_t ps = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.stroke_type = PLOT_OP_TYPE_NONE,
	};
	const uint8_t st = css_computed_column_rule_style(box->style);
	css_color col;
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	int n, i, k, w;

	switch (css_computed_column_rule_width(box->style, &len, &unit)) {
	case CSS_COLUMN_RULE_WIDTH_THIN:
		w = 1;
		break;
	case CSS_COLUMN_RULE_WIDTH_WIDTH:
		w = FIXTOINT(css_unit_len2device_px(box->style, uctx, len,
				unit));
		if (len > 0 && w == 0)
			w = 1;
		break;
	case CSS_COLUMN_RULE_WIDTH_THICK:
		w = 5;
		break;
	default:
		w = 3;
		break;
	}
	if (w <= 0)
		return;
	if (css_computed_column_rule_color(box->style, &col) !=
			CSS_COLUMN_RULE_COLOR_COLOR)
		css_computed_color(box->style, &col);
	if (nscss_color_is_transparent(col))
		return;
	ps.fill_colour = nscss_color_to_ns(col);
	n = layout_column_rules(box, uctx, rule, 32);
	if (n == 0)
		return;
	w = max(1, (int) (w * scale + 0.5f));
	ctx->plot->clip(ctx, clip);
	for (i = 0; i < n; i++) {
		const int mid = x + (int) (rule[i].x0 * scale) - w / 2;
		const int top = y + (int) (rule[i].y0 * scale);
		const int bottom = y + (int) (rule[i].y1 * scale);
		/* one line, or pieces of one, or two */
		const int part = st == CSS_COLUMN_RULE_STYLE_DOTTED ? w :
				st == CSS_COLUMN_RULE_STYLE_DASHED ? 2 * w :
				bottom - top;
		const int step = part == bottom - top ? part + 1 : part + w;
		const bool two = st == CSS_COLUMN_RULE_STYLE_DOUBLE && w > 2;

		if (part <= 0 || (bottom - top) / step > 4000)
			continue;
		for (k = top; k < bottom; k += step) {
			struct rect q = { mid, k, mid + w,
					min(k + part, bottom) }, v;
			if (two)
				q.x1 = mid + w / 3;
			if (html_rr_clip(&q, clip, &v))
				ctx->plot->rectangle(ctx, &ps, &v);
			if (two) {
				q.x0 = mid + w - w / 3;
				q.x1 = mid + w;
				if (html_rr_clip(&q, clip, &v))
					ctx->plot->rectangle(ctx, &ps, &v);
			}
		}
	}
}

/** how wide a box's outline is, 0 if it has none that shows */
static int html_outline_width(const struct box *box, float scale,
		const css_unit_ctx *uctx, css_color *col)
{
	uint8_t st = css_computed_outline_style(box->style);
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	int w;

	if (st == CSS_OUTLINE_STYLE_NONE || st == CSS_OUTLINE_STYLE_INHERIT)
		return 0;
	switch (css_computed_outline_width(box->style, &len, &unit)) {
	case CSS_OUTLINE_WIDTH_THIN:
		w = 1;
		break;
	case CSS_OUTLINE_WIDTH_WIDTH:
		w = FIXTOINT(css_unit_len2device_px(box->style, uctx,
				len, unit));
		break;
	case CSS_OUTLINE_WIDTH_THICK:
		w = 5;
		break;
	default:
		w = 3;
		break;
	}
	if (w <= 0)
		return 0;
	/* (the initial colour, invert, is the text's in browsers now) */
	if (css_computed_outline_color(box->style, col) !=
			CSS_OUTLINE_COLOR_COLOR)
		css_computed_color(box->style, col);
	if (nscss_color_is_transparent(*col))
		return 0;
	w = (int) (w * scale + 0.5f);
	return w < 1 ? 1 : w > 100 ? 100 : w;
}

/** how far a box's outline is from its border edge (outline-offset) */
static int html_outline_offset(const struct box *box, float scale,
		const css_unit_ctx *uctx)
{
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	float d;

	css_computed_ns_outline_offset(box->style, &len, &unit);
	if (len == 0)
		return 0;
	d = FIXTOFLT(css_unit_len2device_px(box->style, uctx, len, unit)) *
			scale;
	return d > 100 ? 100 : d < -10000 ? -10000 : lroundf(d);
}

/** Draw an outline around border edge \a bb */
static void html_redraw_outline(const struct redraw_context *ctx,
		const struct box *box, const struct rect *bb, int w,
		css_color col, float scale, const css_unit_ctx *uctx,
		const struct rect *clip)
{
	uint8_t st = css_computed_outline_style(box->style);
	const colour c = nscss_color_to_ns(col);
	struct html_radii rad;
	const int ins[4] = { w, w, w, w };
	/* (one moved inwards gets no smaller than itself) */
	const int least = -(min(bb->x1 - bb->x0, bb->y1 - bb->y0) / 2);
	const int out = max(html_outline_offset(box, scale, uctx), least) + w;
	struct rect o = { bb->x0 - out, bb->y0 - out,
			bb->x1 + out, bb->y1 + out };
	int k;

	if (st == CSS_OUTLINE_STYLE_DASHED || st == CSS_OUTLINE_STYLE_DOTTED) {
		plot_style_t ps = {
			.fill_type = PLOT_OP_TYPE_SOLID,
			.fill_colour = c,
			.stroke_type = PLOT_OP_TYPE_NONE,
		};
		const int dash = st == CSS_OUTLINE_STYLE_DASHED ? 2 * w : w;

		for (k = 0; k < 4; k++) {
			/* top, right, bottom, left: whole dashes, one at
			 * each end */
			const int len = k & 1 ? o.y1 - o.y0 : o.x1 - o.x0;
			int d, m = (len - dash) / (dash + w);
			const float step = m > 0 ? (len - dash) / (float) m :
					len;
			if (m > 2000)
				return;
			for (d = 0; d <= (m > 0 ? m : 0); d++) {
				const int at = (int) (d * step + 0.5f);
				struct rect q = o, v;
				if (k & 1) {
					q.y0 = o.y0 + at;
					q.y1 = min(q.y0 + dash, o.y1);
					if (k == 1)
						q.x0 = o.x1 - w;
					else
						q.x1 = o.x0 + w;
				} else {
					q.x0 = o.x0 + at;
					q.x1 = min(q.x0 + dash, o.x1);
					if (k == 0)
						q.y1 = o.y0 + w;
					else
						q.y0 = o.y1 - w;
				}
				if (html_rr_clip(&q, clip, &v))
					ctx->plot->rectangle(ctx, &ps, &v);
			}
		}
		return;
	}
	if (html_box_radii(box, bb->x1 - bb->x0, bb->y1 - bb->y0,
			scale, uctx, &rad)) {
		for (k = 0; k < 4; k++)
			if (rad.rx[k] > 0) {
				rad.rx[k] = max(rad.rx[k] + out, 0);
				rad.ry[k] = max(rad.ry[k] + out, 0);
			}
	} else {
		memset(&rad, 0, sizeof(rad));
	}
	html_redraw_rounded(ctx, &o, &rad, ins, c, clip);
}


/**
 * Size of a background image after background-size, in CSS px.
 * \param bw, bh  background positioning area size (CSS px)
 */
static void html_bg_size(const css_computed_style *style,
		struct hlcache_handle *bg, float bw, float bh,
		const css_unit_ctx *uctx, float *w, float *h)
{
	float iw = content_get_width(bg), ih = content_get_height(bg);
	css_fixed lw = INTTOFIX(-1), lh = INTTOFIX(-1);
	css_unit uw = CSS_UNIT_PX, uh = CSS_UNIT_PX;
	float w2 = -1, h2 = -1;

	*w = iw;
	*h = ih;
	css_computed_ns_bg_size_w(style, &lw, &uw);
	css_computed_ns_bg_size_h(style, &lh, &uh);
	if (lw == INTTOFIX(-1) && lh == INTTOFIX(-1))
		return;
	if (iw <= 0 || ih <= 0) {
		/* no intrinsic size: fill the area */
		iw = bw > 0 ? bw : 1;
		ih = bh > 0 ? bh : 1;
	}
	if (lw == INTTOFIX(-2) || lw == INTTOFIX(-3)) {
		float sx = bw / iw, sy = bh / ih, sc;
		if (lw == INTTOFIX(-2))
			sc = sx > sy ? sx : sy;
		else
			sc = sx < sy ? sx : sy;
		*w = iw * sc;
		*h = ih * sc;
		return;
	}
	if (lw >= 0)
		w2 = (uw == CSS_UNIT_PCT) ? bw * FIXTOFLT(lw) / 100.f :
			FIXTOFLT(css_unit_len2device_px(style, uctx, lw, uw));
	if (lh >= 0)
		h2 = (uh == CSS_UNIT_PCT) ? bh * FIXTOFLT(lh) / 100.f :
			FIXTOFLT(css_unit_len2device_px(style, uctx, lh, uh));
	if (w2 < 0 && h2 < 0)
		return;
	if (w2 < 0)
		w2 = iw * h2 / ih;
	if (h2 < 0)
		h2 = ih * w2 / iw;
	*w = w2;
	*h = h2;
}

/* a background image size that can be drawn */
static bool html_bg_size_ok(float w, float h)
{
	return w >= 0.5f && h >= 0.5f && w < 100000 && h < 100000;
}

/**
 * Plot background images.
 *
 * The reason for the presence of \a background is the backwards compatibility
 * mess that is backgrounds on &lt;body&gt;. The background will be drawn relative
 * to \a box, using the background information contained within \a background.
 *
 * \param  x	  coordinate of box
 * \param  y	  coordinate of box
 * \param  box	  box to draw background image of
 * \param  scale  scale for redraw
 * \param  clip   current clip rectangle
 * \param  background_colour  current background colour
 * \param  background  box containing background details (usually \a box)
 * \param  unit_len_ctx  Length conversion context
 * \param  ctx      current redraw context
 * \return true if successful, false otherwise
 */

/* plot origin of the document being drawn: the initial containing block,
 * which a background-attachment: fixed image is positioned in */
static int html_fixed_ox, html_fixed_oy;

static bool html_redraw_background(int x, int y, struct box *box, float scale,
		const struct rect *clip, colour *background_colour,
		struct box *background,
		const css_unit_ctx *unit_len_ctx,
		const struct redraw_context *ctx)
{
	bool repeat_x = false;
	bool repeat_y = false;
	bool plot_colour = true;
	bool plot_content;
	bool mask;
	bool clip_to_children = false;
	struct box *clip_box = box;
	int ox = x, oy = y;
	int width, height;
	css_fixed hpos = 0, vpos = 0;
	css_unit hunit = CSS_UNIT_PX, vunit = CSS_UNIT_PX;
	struct box *parent;
	struct rect r = *clip;
	css_color bgcol;
	float img_w = 0, img_h = 0;
	lwc_string *grad = NULL;
	struct rect garea;
	struct grad_tile gtile, *gt = NULL;
	plot_style_t pstyle_fill_bg = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.fill_colour = *background_colour,
	};
	nserror res;

	if (ctx->background_images == false)
		return true;

	mask = html_redraw_bg_is_mask(background->style);
	plot_content = (background->background != NULL);
	if (mask && !plot_content)
		return true;

	if (!mask && box->type != BOX_TABLE_ROW)
		css_computed_ns_gradient(background->style, &grad);
	if (grad != NULL) {
		if (html_rr.box == box) {
			garea = html_rr.bb;
		} else {
			garea.x0 = x;
			garea.y0 = y;
			garea.x1 = x + (box->padding[LEFT] + box->width +
					box->padding[RIGHT]) * scale;
			garea.y1 = y + (box->padding[TOP] + box->height +
					box->padding[BOTTOM]) * scale;
			if (!box->parent) {
				/* the canvas: whole clip */
				garea = *clip;
			}
		}
		if (html_grad_tile(background->style, unit_len_ctx, x, y,
				box->padding[LEFT] + box->width +
					box->padding[RIGHT],
				box->padding[TOP] + box->height +
					box->padding[BOTTOM],
				scale, &gtile))
			gt = &gtile;
	}

	if (plot_content && css_computed_background_attachment(
			background->style) == CSS_BACKGROUND_ATTACHMENT_FIXED &&
			unit_len_ctx->viewport_width > 0 &&
			unit_len_ctx->viewport_height > 0) {
		/* positioned in the viewport (taken at the top of the
		 * page, as position: fixed is), not in the box */
		x = html_fixed_ox;
		y = html_fixed_oy;
		width = FIXTOINT(unit_len_ctx->viewport_width);
		height = FIXTOINT(unit_len_ctx->viewport_height);
		goto bg_repeat;
	}
	if (plot_content) {
		if (!box->parent) {
			/* Root element, special case:
			 * background origin calc. is based on margin box */
			x -= box->margin[LEFT] * scale;
			y -= box->margin[TOP] * scale;
			width = box->margin[LEFT] + box->padding[LEFT] +
					box->width + box->padding[RIGHT] +
					box->margin[RIGHT];
			height = box->margin[TOP] + box->padding[TOP] +
					box->height + box->padding[BOTTOM] +
					box->margin[BOTTOM];
		} else {
			width = box->padding[LEFT] + box->width +
					box->padding[RIGHT];
			height = box->padding[TOP] + box->height +
					box->padding[BOTTOM];
		}
bg_repeat:
		/* handle background-repeat */
		switch (css_computed_background_repeat(background->style)) {
		case CSS_BACKGROUND_REPEAT_REPEAT:
			repeat_x = repeat_y = true;
			/* optimisation: only plot the colour if
			 * bitmap is not opaque */
			plot_colour = !content_get_opaque(background->background);
			break;

		case CSS_BACKGROUND_REPEAT_REPEAT_X:
			repeat_x = true;
			break;

		case CSS_BACKGROUND_REPEAT_REPEAT_Y:
			repeat_y = true;
			break;

		case CSS_BACKGROUND_REPEAT_NO_REPEAT:
			break;

		default:
			break;
		}

		html_bg_size(background->style, background->background,
				width, height, unit_len_ctx, &img_w, &img_h);
		if (!html_bg_size_ok(img_w, img_h))
			plot_content = false;

		/* handle background-position */
		css_computed_background_position(background->style,
				&hpos, &hunit, &vpos, &vunit);
		if (hunit == CSS_UNIT_PCT) {
			x += (int) lroundf(css_calc_px(background->style,
				unit_len_ctx, hpos, width - img_w) * scale);
		} else {
			x += (int) (FIXTOFLT(css_unit_len2device_px(
					background->style, unit_len_ctx,
					hpos, hunit)) * scale);
		}

		if (vunit == CSS_UNIT_PCT) {
			y += (int) lroundf(css_calc_px(background->style,
				unit_len_ctx, vpos, height - img_h) * scale);
		} else {
			y += (int) (FIXTOFLT(css_unit_len2device_px(
					background->style, unit_len_ctx,
					vpos, vunit)) * scale);
		}
	}

	/* special case for table rows as their background needs
	 * to be clipped to all the cells */
	if (box->type == BOX_TABLE_ROW) {
		css_fixed h = 0, v = 0;
		css_unit hu = CSS_UNIT_PX, vu = CSS_UNIT_PX;

		for (parent = box->parent;
			((parent) && (parent->type != BOX_TABLE));
				parent = parent->parent);
		assert(parent && (parent->style));

		css_computed_border_spacing(parent->style, &h, &hu, &v, &vu);

		clip_to_children = (h > 0) || (v > 0);

		if (clip_to_children)
			clip_box = box->children;
	}

	for (; clip_box; clip_box = clip_box->next) {
		/* clip to child boxes if needed */
		if (clip_to_children) {
			assert(clip_box->type == BOX_TABLE_CELL);

			/* update clip.* to the child cell */
			r.x0 = ox + (clip_box->x * scale);
			r.y0 = oy + (clip_box->y * scale);
			r.x1 = r.x0 + (clip_box->padding[LEFT] +
					clip_box->width +
					clip_box->padding[RIGHT]) * scale;
			r.y1 = r.y0 + (clip_box->padding[TOP] +
					clip_box->height +
					clip_box->padding[BOTTOM]) * scale;

			if (r.x0 < clip->x0) r.x0 = clip->x0;
			if (r.y0 < clip->y0) r.y0 = clip->y0;
			if (r.x1 > clip->x1) r.x1 = clip->x1;
			if (r.y1 > clip->y1) r.y1 = clip->y1;

			css_computed_background_color(clip_box->style, &bgcol);

			/* <td> attributes override <tr> */
			/* if the background content is opaque there
			 * is no need to plot underneath it.
			 */
			if ((r.x0 >= r.x1) ||
			    (r.y0 >= r.y1) ||
			    (nscss_color_is_transparent(bgcol) == false) ||
			    ((clip_box->background != NULL) &&
			     content_get_opaque(clip_box->background)))
				continue;
		}

		/* plot the background colour */
		css_computed_background_color(background->style, &bgcol);

		if (!mask && nscss_color_is_transparent(bgcol) == false &&
				!(grad != NULL &&
				  lwc_string_data(grad)[0] == 'A')) {
			*background_colour = nscss_color_to_ns(bgcol);
			pstyle_fill_bg.fill_colour = *background_colour;
			if (plot_colour && html_rr.box == box &&
					!clip_to_children) {
				html_redraw_rounded(ctx, &html_rr.bb,
						&html_rr.rad, NULL,
						*background_colour, &r);
			} else if (plot_colour) {
				res = ctx->plot->rectangle(ctx, &pstyle_fill_bg, &r);
				if (res != NSERROR_OK) {
					return false;
				}
			}
		}
		/* a gradient under the image (or the only one) */
		if (grad != NULL)
			html_redraw_gradients(ctx, grad, false, &garea,
					html_rr.box == box ? &html_rr.rad :
					NULL, scale, &r, gt);
		/* and plot the image */
		if (plot_content) {
			/* ensure clip area only as large as required */
			if (!repeat_x) {
				if (r.x0 < x)
					r.x0 = x;
				if (r.x1 > x + img_w * scale)
					r.x1 = x + img_w * scale;
			}
			if (!repeat_y) {
				if (r.y0 < y)
					r.y0 = y;
				if (r.y1 > y + img_h * scale)
					r.y1 = y + img_h * scale;
			}
			/* valid clipping rectangles only */
			if ((r.x0 < r.x1) && (r.y0 < r.y1)) {
				struct content_redraw_data bg_data = { 0 };

				res = ctx->plot->clip(ctx, &r);
				if (res != NSERROR_OK) {
					return false;
				}

				bg_data.x = x;
				bg_data.y = y;
				bg_data.width = ceilf(img_w * scale);
				bg_data.height = ceilf(img_h * scale);
				bg_data.background_colour = *background_colour;
				bg_data.scale = scale;
				bg_data.repeat_x = repeat_x;
				bg_data.repeat_y = repeat_y;

				svg_redraw_view = html_bg_svg_view(
						background->style);
				/* We just continue if redraw fails */
				if (mask)
					html_redraw_mask(background->background,
							&bg_data, &r, ctx,
							bgcol);
				else
					content_redraw(background->background,
							&bg_data, &r, ctx);
				svg_redraw_view = NULL;
			}
		}
		/* a gradient over the image */
		if (grad != NULL && (lwc_string_data(grad)[0] == 'O' ||
				strstr(lwc_string_data(grad), "|O") != NULL)) {
			struct rect gc = *clip;
			ctx->plot->clip(ctx, &gc);
			html_redraw_gradients(ctx, grad, true, &garea,
					html_rr.box == box ? &html_rr.rad :
					NULL, scale, &gc, gt);
		}

		/* only <tr> rows being clipped to child boxes loop */
		if (!clip_to_children)
			return true;
	}
	return true;
}


/**
 * Plot an inline's background and/or background image.
 *
 * \param  x	  coordinate of box
 * \param  y	  coordinate of box
 * \param  box	  BOX_INLINE which created the background
 * \param  scale  scale for redraw
 * \param  clip	  coordinates of clip rectangle
 * \param  b	  coordinates of border edge rectangle
 * \param  first  true if this is the first rectangle associated with the inline
 * \param  last   true if this is the last rectangle associated with the inline
 * \param  background_colour  updated to current background colour if plotted
 * \param  unit_len_ctx  Length conversion context
 * \param  ctx      current redraw context
 * \return true if successful, false otherwise
 */

static bool html_redraw_inline_background(int x, int y, struct box *box,
		float scale, const struct rect *clip, struct rect b,
		bool first, bool last, colour *background_colour,
		const css_unit_ctx *unit_len_ctx,
		const struct redraw_context *ctx)
{
	struct rect r = *clip;
	bool repeat_x = false;
	bool repeat_y = false;
	bool plot_colour = true;
	bool plot_content;
	css_fixed hpos = 0, vpos = 0;
	css_unit hunit = CSS_UNIT_PX, vunit = CSS_UNIT_PX;
	css_color bgcol;
	float img_w = 0, img_h = 0;
	plot_style_t pstyle_fill_bg = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.fill_colour = *background_colour,
	};
	nserror res;

	plot_content = (box->background != NULL);
	if (plot_content)
		html_bg_size(box->style, box->background,
				(b.x1 - b.x0) / scale, (b.y1 - b.y0) / scale,
				unit_len_ctx, &img_w, &img_h);
	if (plot_content && !html_bg_size_ok(img_w, img_h))
		plot_content = false;

	if (html_redraw_printing && nsoption_bool(remove_backgrounds))
		return true;

	if (plot_content) {
		/* handle background-repeat */
		switch (css_computed_background_repeat(box->style)) {
		case CSS_BACKGROUND_REPEAT_REPEAT:
			repeat_x = repeat_y = true;
			/* optimisation: only plot the colour if
			 * bitmap is not opaque
			 */
			plot_colour = !content_get_opaque(box->background);
			break;

		case CSS_BACKGROUND_REPEAT_REPEAT_X:
			repeat_x = true;
			break;

		case CSS_BACKGROUND_REPEAT_REPEAT_Y:
			repeat_y = true;
			break;

		case CSS_BACKGROUND_REPEAT_NO_REPEAT:
			break;

		default:
			break;
		}

		/* handle background-position */
		css_computed_background_position(box->style,
				&hpos, &hunit, &vpos, &vunit);
		if (hunit == CSS_UNIT_PCT) {
			x += css_calc_px(box->style, unit_len_ctx, hpos,
					(b.x1 - b.x0) / scale - img_w) * scale;

			if (!repeat_x && ((hpos < 2 && !first) ||
					(hpos > 98 && !last))){
				plot_content = false;
			}
		} else {
			x += (int) (FIXTOFLT(css_unit_len2device_px(
					box->style, unit_len_ctx,
					hpos, hunit)) * scale);
		}

		if (vunit == CSS_UNIT_PCT) {
			y += css_calc_px(box->style, unit_len_ctx, vpos,
					(b.y1 - b.y0) / scale - img_h) * scale;
		} else {
			y += (int) (FIXTOFLT(css_unit_len2device_px(
					box->style, unit_len_ctx,
					vpos, vunit)) * scale);
		}
	}

	/* plot the background colour */
	css_computed_background_color(box->style, &bgcol);

	if (html_redraw_bg_is_mask(box->style)) {
		if (plot_content)
			plot_colour = false;
		else
			return true;
	}
	if (plot_colour && nscss_color_is_transparent(bgcol) == false) {
		*background_colour = nscss_color_to_ns(bgcol);
		pstyle_fill_bg.fill_colour = *background_colour;

		if (plot_colour) {
			res = ctx->plot->rectangle(ctx, &pstyle_fill_bg, &r);
			if (res != NSERROR_OK) {
				return false;
			}
		}
	}
	/* and plot the image */
	if (plot_content) {
		float width = img_w;
		float height = img_h;

		if (!repeat_x) {
			if (r.x0 < x)
				r.x0 = x;
			if (r.x1 > x + width * scale)
				r.x1 = x + width * scale;
		}
		if (!repeat_y) {
			if (r.y0 < y)
				r.y0 = y;
			if (r.y1 > y + height * scale)
				r.y1 = y + height * scale;
		}
		/* valid clipping rectangles only */
		if ((r.x0 < r.x1) && (r.y0 < r.y1)) {
			struct content_redraw_data bg_data = { 0 };

			res = ctx->plot->clip(ctx, &r);
			if (res != NSERROR_OK) {
				return false;
			}

			bg_data.x = x;
			bg_data.y = y;
			bg_data.width = ceilf(width * scale);
			bg_data.height = ceilf(height * scale);
			bg_data.background_colour = *background_colour;
			bg_data.scale = scale;
			bg_data.repeat_x = repeat_x;
			bg_data.repeat_y = repeat_y;

			svg_redraw_view = html_bg_svg_view(box->style);
			/* We just continue if redraw fails */
			if (html_redraw_bg_is_mask(box->style))
				html_redraw_mask(box->background, &bg_data,
						&r, ctx, bgcol);
			else
				content_redraw(box->background, &bg_data,
						&r, ctx);
			svg_redraw_view = NULL;
		}
	}

	return true;
}


/** Offset of a decoration line from the top of a text box */
static float html_redraw_line_offset(const struct box *c, float ratio,
		const css_unit_ctx *uc)
{
	int fs = FIXTOINT(css_unit_len2device_px(c->style, uc, INTTOFIX(1),
			CSS_UNIT_EM));

	return lh__text_baseline(c->height, fs) + fs * ratio;
}

/**
 * Plot text decoration for an inline box.
 *
 * \param  box     box to plot decorations for, of type BOX_INLINE
 * \param  x       x coordinate of parent of box
 * \param  y       y coordinate of parent of box
 * \param  scale   scale for redraw
 * \param  colour  colour for decorations
 * \param  ratio   position of line below the baseline, in ems
 * \param  uc      length conversion context
 * \param  ctx	   current redraw context
 * \return true if successful, false otherwise
 */

static bool
html_redraw_text_decoration_inline(struct box *box,
				   int x, int y,
				   float scale,
				   colour colour,
				   float ratio,
				   const css_unit_ctx *uc,
				   const struct redraw_context *ctx)
{
	struct box *c;
	plot_style_t plot_style_box = {
		.stroke_type = PLOT_OP_TYPE_SOLID,
		.stroke_colour = colour,
	};
	nserror res;
	struct rect rect;

	for (c = box->next;
	     c && c != box->inline_end;
	     c = c->next) {
		if (c->type != BOX_TEXT) {
			continue;
		}
		rect.x0 = (x + c->x) * scale;
		rect.y0 = (y + c->y + html_redraw_line_offset(c, ratio, uc)) * scale;
		rect.x1 = (x + c->x + c->width) * scale;
		rect.y1 = (y + c->y + html_redraw_line_offset(c, ratio, uc)) * scale;
		res = ctx->plot->line(ctx, &plot_style_box, &rect);
		if (res != NSERROR_OK) {
			return false;
		}
	}
	return true;
}


/**
 * Plot text decoration for an non-inline box.
 *
 * \param  box     box to plot decorations for, of type other than BOX_INLINE
 * \param  x       x coordinate of box
 * \param  y       y coordinate of box
 * \param  scale   scale for redraw
 * \param  colour  colour for decorations
 * \param  ratio   position of line below the baseline, in ems
 * \param  uc      length conversion context
 * \param  ctx	   current redraw context
 * \return true if successful, false otherwise
 */

static bool
html_redraw_text_decoration_block(struct box *box,
				  int x, int y,
				  float scale,
				  colour colour,
				  float ratio,
				  const css_unit_ctx *uc,
				  const struct redraw_context *ctx)
{
	struct box *c;
	plot_style_t plot_style_box = {
		.stroke_type = PLOT_OP_TYPE_SOLID,
		.stroke_colour = colour,
	};
	nserror res;
	struct rect rect;

	/* draw through text descendants */
	for (c = box->children; c; c = c->next) {
		if (c->type == BOX_TEXT) {
			rect.x0 = (x + c->x) * scale;
			rect.y0 = (y + c->y + html_redraw_line_offset(c, ratio, uc)) * scale;
			rect.x1 = (x + c->x + c->width) * scale;
			rect.y1 = (y + c->y + html_redraw_line_offset(c, ratio, uc)) * scale;
			res = ctx->plot->line(ctx, &plot_style_box, &rect);
			if (res != NSERROR_OK) {
				return false;
			}
		} else if ((c->type == BOX_INLINE_CONTAINER) || (c->type == BOX_BLOCK)) {
			/* decorations do not propagate to out-of-flow
			 * descendants (CSS 2.1 16.3.1): skip absolutely
			 * positioned and floated blocks, such as a link's
			 * visually hidden "sr-only" label */
			if (c->type == BOX_BLOCK && c->style != NULL &&
			    (css_computed_position(c->style) ==
					CSS_POSITION_ABSOLUTE ||
			     css_computed_position(c->style) ==
					CSS_POSITION_FIXED ||
			     css_computed_float(c->style) != CSS_FLOAT_NONE))
				continue;
			if (!html_redraw_text_decoration_block(c,
					x + c->x, y + c->y,
					scale, colour, ratio, uc, ctx))
				return false;
		}
	}
	return true;
}


/**
 * Plot text decoration for a box.
 *
 * \param  box       box to plot decorations for
 * \param  x_parent  x coordinate of parent of box
 * \param  y_parent  y coordinate of parent of box
 * \param  scale     scale for redraw
 * \param  background_colour  current background colour
 * \param  ctx	     current redraw context
 * \return true if successful, false otherwise
 */

static bool html_redraw_text_decoration(struct box *box,
		int x_parent, int y_parent, float scale,
		colour background_colour, const css_unit_ctx *uc,
		const struct redraw_context *ctx)
{
	static const enum css_text_decoration_e decoration[] = {
		CSS_TEXT_DECORATION_UNDERLINE, CSS_TEXT_DECORATION_OVERLINE,
		CSS_TEXT_DECORATION_LINE_THROUGH };
	static const float line_ratio[] = { 0.15, -0.85, -0.27 };
	colour fgcol;
	unsigned int i;
	css_color col;

	css_computed_color(box->style, &col);
	fgcol = nscss_color_to_ns(col);

	/* antialias colour for under/overline */
	if (html_redraw_printing == false)
		fgcol = blend_colour(background_colour, fgcol);

	if (box->type == BOX_INLINE) {
		if (!box->inline_end)
			return true;
		for (i = 0; i != NOF_ELEMENTS(decoration); i++)
			if (css_computed_text_decoration(box->style) &
					decoration[i])
				if (!html_redraw_text_decoration_inline(box,
						x_parent, y_parent, scale,
						fgcol, line_ratio[i], uc, ctx))
					return false;
	} else {
		for (i = 0; i != NOF_ELEMENTS(decoration); i++)
			if (css_computed_text_decoration(box->style) &
					decoration[i])
				if (!html_redraw_text_decoration_block(box,
						x_parent + box->x,
						y_parent + box->y,
						scale,
						fgcol, line_ratio[i], uc, ctx))
					return false;
	}

	return true;
}


/**
 * Redraw the text content of a box, possibly partially highlighted
 * because the text has been selected, or matches a search operation.
 *
 * \param html The html content to redraw text within.
 * \param  box      box with text content
 * \param  x        x co-ord of box
 * \param  y        y co-ord of box
 * \param  clip     current clip rectangle
 * \param  scale    current scale setting (1.0 = 100%)
 * \param  current_background_color
 * \param  ctx	    current redraw context
 * \return true iff successful and redraw should proceed
 */

/**
 * The text-shadow of a text box, under its text.
 */
static void html_redraw_text_shadow(const struct redraw_context *ctx,
		const struct box *box, size_t length,
		const plot_font_style_t *fstyle, int x, int y, float scale,
		const css_unit_ctx *uctx)
{
	/* where the copies that make a blurred one go: rings of eight, at a
	 * radius (in blur radii), the outer ones fainter */
	static const float ring[3][2] = { { .3f, 1 }, { .6f, .6f }, { .95f, .25f } };
	static const float dir[8][2] = {
		{ 1, 0 }, { .71f, .71f }, { 0, 1 }, { -.71f, .71f },
		{ -1, 0 }, { -.71f, -.71f }, { 0, -1 }, { .71f, -.71f }
	};
	const char *layer[4], *p;
	lwc_string *text = NULL;
	plot_font_style_t fs = *fstyle;
	css_fixed size = 0;
	css_unit unit = CSS_UNIT_PX;
	float em;
	int n = 0, i, base;

	if (box->style == NULL || length == 0)
		return;
	css_computed_ns_tshadow(box->style, &text);
	if (text == NULL)
		return;
	css_computed_font_size(box->style, &size, &unit);
	em = FIXTOFLT(css_unit_len2device_px(box->style, uctx, size, unit));
	base = (int) (lh__text_baseline(box->height, (int) (em + 0.06f)) *
			scale);
	fs.layout_size = fs.size;
	fs.size *= scale;
	fs.layout_key = PLOT_LAYOUT_KEY(fs.layout_size, fs.size);

	for (p = lwc_string_data(text); p != NULL && n < 4; ) {
		layer[n++] = p;
		for (i = 0; p != NULL && i < 4; i++) {
			p = strchr(p, ' ');
			if (p != NULL)
				p++;
		}
	}
	while (n-- > 0) {
		float v[3], al;
		css_color col = 0;
		int taps;
		p = layer[n];
		for (i = 0; i < 3; i++) {
			char *e;
			v[i] = strtof(p, &e);
			if (*e == 'm') {
				v[i] *= em;
				e++;
			}
			v[i] *= scale;
			p = *e == ' ' ? e + 1 : e;
		}
		if (*p == 'c')
			css_computed_color(box->style, &col);
		else
			col = strtoul(p, NULL, 16);
		if (v[2] > 40)
			v[2] = 40;
		al = (col >> 24) / 255.f;
		if (al > .98f && v[2] >= 1)
			al = .98f;
		taps = v[2] < 1 ? 0 : v[2] < 5 ? 1 : 3;
		/* what each adds, for the middle of a wide stroke to have the
		 * shadow's opacity */
		if (taps > 0)
			al = 1 - powf(1 - al, taps == 1 ? 1 / 5.f : 1 / 18.f);
		for (i = taps * 8; i >= 0; i--) {
			const float *d = dir[i % 8];
			float rr = 0, a = al;
			if (i > 0) {
				rr = taps == 1 ? .5f : ring[(i - 1) / 8][0];
				a *= taps == 1 ? .5f : ring[(i - 1) / 8][1];
			}
			if (a * 255 < 1)
				continue;
			fs.foreground = (nscss_color_to_ns(col) & 0xffffff) |
				((255 - (unsigned int) (a * 255)) << 24);
			ctx->plot->text(ctx, &fs,
				x + (int) lroundf(v[0] + d[0] * rr * v[2]),
				y + base + (int) lroundf(v[1] +
						d[1] * rr * v[2]),
				box->text, length);
		}
	}
}

/**
 * text-overflow: ellipsis.  If the box's line is too long for a container
 * that hides the rest, how much of the box's text to draw.
 *
 * \param length    updated to the length of the text to draw
 * \param ellipsis  updated to where the ellipsis goes, from the box's left
 *                  edge, or -1 if this box is not the one it goes in
 * \return true if the box is affected
 */
static bool html_redraw_ellipsis(struct box *box,
		const plot_font_style_t *fstyle, size_t *length, int *ellipsis)
{
	const css_computed_style *style;
	struct box *line = box->parent, *b;
	int edge, end, dots, actual;
	size_t fit = 0;
	bool clamped = false, last = true;

	if (line == NULL || line->type != BOX_INLINE_CONTAINER ||
	    line->parent == NULL || (style = line->parent->style) == NULL)
		return false;
	if (line->flags & CLAMPED) {
		/* is this the last line line-clamp shows? */
		for (b = box; b->prev != NULL && !(b->flags & NEW_LINE); )
			b = b->prev;
		clamped = (b->flags & CLAMPED) != 0;
	}
	if (css_computed_direction(style) == CSS_DIRECTION_RTL ||
	    (!clamped &&
	     (css_computed_text_overflow(style) !=
			CSS_TEXT_OVERFLOW_ELLIPSIS ||
	      css_computed_overflow_x(style) == CSS_OVERFLOW_VISIBLE)))
		return false;

	/* does the line go over the edge of the block?
	 * (the line container is as wide as its content) */
	edge = line->parent->width;
	end = box->x + box->width;
	for (b = box->next; (clamped || end <= edge) && b != NULL &&
			!(b->flags & NEW_LINE) && b->type != BOX_BR;
			b = b->next)
		if (b->type != BOX_FLOAT_LEFT && b->type != BOX_FLOAT_RIGHT &&
		    !(b->type == BOX_INLINE_BLOCK && b->style != NULL &&
		      (css_computed_position(b->style) ==
				CSS_POSITION_ABSOLUTE ||
		       css_computed_position(b->style) ==
				CSS_POSITION_FIXED))) {
			end = b->x + b->width;
			if (b->type == BOX_TEXT)
				last = false;
		}
	if (end <= edge && !clamped)
		return false;

	guit->layout->width(fstyle, "\xe2\x80\xa6", 3, &dots);
	edge -= dots;
	if (box->x + box->width + (clamped ? 0 : box->space) <= edge) {
		if (clamped && last) {
			/* room for it after the text */
			*length = box->length;
			*ellipsis = box->width;
			return true;
		}
		return false;	/* it is further on */
	}

	*ellipsis = -1;
	*length = 0;
	if (box->x > edge && !(box->flags & NEW_LINE) && box->prev != NULL)
		return true;	/* it was further back */

	if (edge > box->x)
		guit->layout->position(fstyle, box->text, box->length,
				edge - box->x, &fit, &actual);
	if (fit > box->length)
		fit = box->length;
	/* the line's first character is always shown */
	if (fit == 0 && box->length > 0 &&
	    (box->prev == NULL || (box->flags & NEW_LINE)))
		fit = utf8_next(box->text, box->length, 0);
	*length = fit;
	guit->layout->width(fstyle, box->text, fit, ellipsis);
	return true;
}

static bool html_redraw_text_box(const html_content *html, struct box *box,
		int x, int y, const struct rect *clip, float scale,
		colour current_background_color,
		const struct redraw_context *ctx)
{
	bool excluded = (box->object != NULL);
	plot_font_style_t fstyle;
	css_color col = 0xff000000;
	size_t length = box->length;
	int space = box->space, ellipsis = -1;

	/* color: transparent (or any fully transparent colour) draws nothing;
	 * the plotters ignore alpha and would draw it opaque */
	if (box->style != NULL &&
	    css_computed_color(box->style, &col) == CSS_COLOR_COLOR &&
	    (col >> 24) == 0 &&
	    (html->sel == NULL || selection_active(html->sel) == false))
		return true;

	/* text of a masked element (an icon's alt text): the mask shows
	 * only the icon's shape, so the text is never seen */
	if (box->style != NULL && html_redraw_bg_is_mask(box->style))
		return true;

	font_plot_style_from_css(&html->unit_len_ctx, box->style, &fstyle);
	fstyle.background = current_background_color;

#ifdef __webos__
	/* a line in a page font (an icon, mostly) by that font's metrics */
	if (box->parent != NULL && box->parent->parent != NULL &&
	    box->parent->type == BOX_INLINE_CONTAINER &&
	    box->parent->parent->style != NULL && fstyle.families != NULL) {
		lwc_string **fam = NULL;
		css_computed_font_family(box->parent->parent->style, &fam);
		if (fam != NULL && fam[0] == fstyle.families[0])
			y += (int) (fb_webfont_baseline_shift(&fstyle) *
					scale);
	}
#endif

	if (html_redraw_ellipsis(box, &fstyle, &length, &ellipsis)) {
		space = 0;
		if (ellipsis >= 0 && !text_redraw("\xe2\x80\xa6", 3, 0, 0,
				&fstyle, x + (int)(ellipsis * scale), y, clip,
				box->height, scale, true,
				(struct content *)html, html->sel, ctx))
			return false;
		if (length == 0)
			return true;
	}

	html_redraw_text_shadow(ctx, box, length, &fstyle, x, y, scale,
			&html->unit_len_ctx);

	if (!text_redraw(box->text,
			 length,
			 box->byte_offset,
			 space,
			 &fstyle,
			 x, y,
			 clip,
			 box->height,
			 scale,
			 excluded,
			 (struct content *)html,
			 html->sel,
			 ctx))
		return false;

	return true;
}

bool html_redraw_box(const html_content *html, struct box *box,
		int x_parent, int y_parent,
		const struct rect *clip, float scale,
		colour current_background_color,
		const struct redraw_context *ctx);

/**
 * Draw the various children of a box.
 *
 * \param  html	     html content
 * \param  box	     box to draw children of
 * \param  x_parent  coordinate of parent box
 * \param  y_parent  coordinate of parent box
 * \param  clip      clip rectangle
 * \param  scale     scale for redraw
 * \param  current_background_color  background colour under this box
 * \param  ctx	     current redraw context
 * \return true if successful, false otherwise
 */

/* a flex or grid item: z-index applies to it without positioning */
static inline bool redraw_is_flex_item(const struct box *c)
{
	return c->parent != NULL && (c->parent->type == BOX_FLEX ||
			c->parent->type == BOX_INLINE_FLEX);
}

/* does opacity or a transform make b a stacking context? */
static bool redraw_is_group(const struct box *b)
{
	css_fixed v = 0;
	css_unit u = CSS_UNIT_PX;

	if (css_computed_opacity(b->style, &v) == CSS_OPACITY_SET &&
	    v < INTTOFIX(1))
		return true;
#define GIVEN(prop, none) (css_computed_ns_##prop(b->style, &v, &u) == \
			CSS_NS_TRANSLATE_SET && v != INTTOFIX(none))
	return GIVEN(translate_x, 0) || GIVEN(translate_y, 0) ||
		GIVEN(rotate, 0) || GIVEN(tscale_x, 1) || GIVEN(tscale_y, 1);
#undef GIVEN
}

static inline bool redraw_clips(const struct box *b)
{
	return box_overflow_x(b) != CSS_OVERFLOW_VISIBLE ||
		box_overflow_y(b) != CSS_OVERFLOW_VISIBLE;
}

/* the most boxes looked at for that (once per box and layout: each box is
 * seen from its few nearest ancestors only, so this just bounds the worst) */
#define Z_SEARCH_MAX 2000

/* the highest positive z-index among the descendants of a box that has no
 * stacking context of its own (they belong to its parent's): searched a
 * few levels deep, stopping at boxes that make one */
static int redraw_hoisted_z(const struct box *b, int depth, int *budget)
{
	const struct box *c;
	int best = 0;

	for (c = b->children; c != NULL && *budget > 0; c = c->next) {
		int z;
		(*budget)--;
		if (c->style == NULL) {
			/* a line, or a block made up around some: looked
			 * through (a menu in a table cell is in one) */
			z = redraw_hoisted_z(c, depth, budget);
			if (z > best)
				best = z;
			continue;
		}
		if ((css_computed_position(c->style) != CSS_POSITION_STATIC ||
		     redraw_is_flex_item(c)) &&
		    css_computed_z_index(c->style, &z) == CSS_Z_INDEX_SET) {
			if (z > best)
				best = z;
			continue;	/* a stacking context: stop */
		}
		if (depth > 0 && !redraw_is_group(c)) {
			z = redraw_hoisted_z(c, depth - 1, budget);
			if (z > best)
				best = z;
		}
	}
	return best;
}

/**
 * Where a child is painted among its siblings.
 *
 * \return false for in-flow, non-layered children; else true and *z its
 *	z level: its z-index, or for a positioned box with z-index auto, the
 *	highest z-index inside it (CSS 2.1 appendix E places those in the
 *	enclosing stacking context, above lower siblings)
 */
static bool redraw_child_layer(const struct box *c, int *z)
{
	bool pos;
	int budget = Z_SEARCH_MAX;

	*z = 0;
	if (c->style == NULL || c->type == BOX_FLOAT_LEFT ||
			c->type == BOX_FLOAT_RIGHT)
		return false;
	pos = css_computed_position(c->style) != CSS_POSITION_STATIC;
	if (css_computed_z_index(c->style, z) == CSS_Z_INDEX_SET &&
	    (pos || redraw_is_flex_item(c)))
		return true;
	*z = 0;
	if (!(c->flags & HOIST_Z_DONE)) {
		int hz = redraw_is_group(c) ? 0 :
				redraw_hoisted_z(c, 3, &budget);
		((struct box *) c)->hoist_z = hz;
		((struct box *) c)->flags |= HOIST_Z_DONE;
	}
	if (!pos) {
		/* a plain box: a positive z-index inside it (a site header
		 * with z-index over the page) is painted above the in-flow
		 * siblings after it (CSS 2.1 appendix E); the box is painted
		 * at that level with it */
		if (c->hoist_z > 0 && c->type != BOX_INLINE_CONTAINER &&
		    c->type != BOX_TEXT) {
			*z = c->hoist_z;
			return true;
		}
		return false;
	}
	*z = c->hoist_z;
	return true;
}

/* The boxes with a z-index of their own inside a positioned box with z-index
 * auto are layers beside it, not part of it: when a sibling comes between
 * (the buttons over a text box that has one raised icon), the box is drawn at
 * its own level without them, and they at theirs.  The
 * same goes for those in a plain box (a page with a raised card in it, and a
 * cookie bar beside the page with a level between the two). */
#define Z_HELD_MAX 8
struct z_held {
	struct box *b;
	int x, y;	/* position of its parent */
	int z;
};
/* those left out at the moment (a box drawn without its layers may have
 * another such box in it) */
struct z_held_set {
	const struct z_held *held;
	int n;
	const struct z_held_set *outer;
};
static const struct z_held_set *z_held_now;

static inline bool redraw_is_held(const struct box *b)
{
	const struct z_held_set *s;
	int i;

	for (s = z_held_now; s != NULL; s = s->outer)
		for (i = 0; i < s->n; i++)
			if (s->held[i].b == b)
				return true;
	return false;
}

/* list the layers inside b, as redraw_hoisted_z() finds them; x, y: the
 * position of b.  Returns the new count, or -1 to leave b as it is */
static int redraw_hold(const struct box *b, int x, int y, int depth,
		int *budget, struct z_held *held, int n)
{
	struct box *c, *p;

	for (c = b->children; c != NULL && *budget > 0; c = c->next) {
		int z, px = x, py = y;
		(*budget)--;
		/* a float is placed in its formatting context */
		if ((c->type == BOX_FLOAT_LEFT || c->type == BOX_FLOAT_RIGHT) &&
		    c->float_container != NULL) {
			for (p = c->parent; p != NULL &&
					p != c->float_container; p = p->parent) {
				px -= p->x;
				py -= p->y;
			}
		}
		if (c->style == NULL) {
			n = redraw_hold(c, px + c->x, py + c->y, depth, budget,
					held, n);
			if (n < 0)
				return -1;
			continue;
		}
		if ((css_computed_position(c->style) != CSS_POSITION_STATIC ||
		     redraw_is_flex_item(c)) &&
		    css_computed_z_index(c->style, &z) == CSS_Z_INDEX_SET) {
			int i;
			if (z <= 0)
				continue;
			if (n == Z_HELD_MAX)
				return -1;
			for (i = n; i > 0 && held[i - 1].z > z; i--)
				held[i] = held[i - 1];
			held[i].b = c;
			held[i].x = px;
			held[i].y = py;
			held[i].z = z;
			n++;
			continue;
		}
		if (depth > 0 && !redraw_is_group(c)) {
			int m = redraw_hold(c, px + c->x, py + c->y, depth - 1,
					budget, held, n);
			if (m < 0 || (m > n && redraw_clips(c)))
				return -1;
			n = m;
		}
	}
	return n;
}

/* is one of the floats that box paints inside its child c? */
static bool redraw_has_floats(const struct box *box, const struct box *c)
{
	const struct box *f, *p;

	for (f = box->float_children; f != NULL; f = f->next_float) {
		if (f->flags & FLOAT_IN_LAYER)
			continue;
		for (p = f->parent; p != NULL && p != box; p = p->parent)
			if (p == c)
				return true;
	}
	for (f = box->layer_floats; f != NULL; f = f->next_layer_float) {
		if (f->type != BOX_FLOAT_LEFT && f->type != BOX_FLOAT_RIGHT)
			continue;
		for (p = f->parent; p != NULL && p != box; p = p->parent)
			if (p == c)
				return true;
	}
	return false;
}

/* the layers to draw apart from c, 0 if it is drawn in one; x, y: the
 * position of its parent; low: the lowest level, 0 or more, that a
 * positioned box beside c has */
static int redraw_split(const struct box *c, int x, int y, int low,
		struct z_held *held)
{
	const struct box *s;
	int z, n, budget = Z_SEARCH_MAX;

	if (!(c->flags & HOIST_Z_DONE) || c->hoist_z <= 0 ||
	    c->style == NULL || c->layer_floats != NULL ||
	    c->scroll_x != NULL || c->scroll_y != NULL)
		return 0;
	if (css_computed_position(c->style) == CSS_POSITION_STATIC) {
		/* (one with a z-index is a flex item that has its level) */
		/* (a box beside c at the same level may come before it: a
		 * site's black bar, its menu in c, both at the highest) */
		if (low > c->hoist_z || redraw_clips(c) ||
		    (redraw_is_flex_item(c) &&
		     css_computed_z_index(c->style, &z) == CSS_Z_INDEX_SET))
			return 0;
		n = redraw_hold(c, x + c->x, y + c->y, 3, &budget, held, 0);
		return n > 0 ? n : 0;
	}
	if (css_computed_z_index(c->style, &z) == CSS_Z_INDEX_SET)
		return 0;
	for (s = c->next; s != NULL; s = s->next)
		if (redraw_child_layer(s, &z) && z >= 0 && z < c->hoist_z &&
		    css_computed_position(s->style) != CSS_POSITION_STATIC)
			break;
	if (s == NULL)
		return 0;
	n = redraw_hold(c, x + c->x, y + c->y, 3, &budget, held, 0);
	return n > 0 ? n : 0;
}

/* paint the floats a positioned box carries for its formatting context
 * (box->layer_floats, see layout.c); x, y: the box's own position */
static bool redraw_layer_floats(const html_content *html, struct box *box,
		int x, int y, const struct rect *clip, float scale,
		colour current_background_color,
		const struct redraw_context *ctx)
{
	struct box *f;

	for (f = box->layer_floats; f != NULL; f = f->next_layer_float) {
		struct box *p;
		int ox = 0, oy = 0;
		if (f->type != BOX_FLOAT_LEFT && f->type != BOX_FLOAT_RIGHT)
			continue;	/* see redraw_lifted_fixed() */
		/* floats have coordinates in their formatting context */
		for (p = box; p != NULL && p != f->float_container;
				p = p->parent) {
			ox += p->x;
			oy += p->y;
		}
		if (p == NULL)
			continue;
		if (!html_redraw_box(html, f, x + box->x - ox, y + box->y - oy,
				clip, scale, current_background_color, ctx))
			return false;
	}
	/* a float box leaves its own clip set (html_redraw_box puts the
	 * clip back only for some box types): what follows is unclipped */
	if (box->layer_floats != NULL &&
	    ctx->plot->clip(ctx, clip) != NSERROR_OK)
		return false;
	return true;
}

/* paint the fixed boxes listed with a plain child (layout_lift_fixed() in
 * layout.c); x, y: the position of the child's parent */
static bool redraw_lifted_fixed(const html_content *html, struct box *child,
		int x, int y, const struct rect *clip, float scale,
		colour current_background_color,
		const struct redraw_context *ctx)
{
	struct box *f, *p;

	for (f = child->layer_floats; f != NULL; f = f->next_layer_float) {
		int ox = x, oy = y;
		if (f->type == BOX_FLOAT_LEFT || f->type == BOX_FLOAT_RIGHT)
			continue;
		for (p = f->parent; p != NULL && p != child->parent;
				p = p->parent) {
			ox += p->x - scrollbar_get_offset(p->scroll_x);
			oy += p->y - scrollbar_get_offset(p->scroll_y);
		}
		if (ctx->plot->clip(ctx, clip) != NSERROR_OK ||
		    !html_redraw_box(html, f, ox, oy, clip, scale,
				current_background_color, ctx))
			return false;
	}
	return true;
}

/* is b placed below the text of its stacking context, and how far */
static inline bool redraw_below(const struct box *b, int *z)
{
	return b->style != NULL &&
		css_computed_position(b->style) != CSS_POSITION_STATIC &&
		css_computed_z_index(b->style, z) == CSS_Z_INDEX_SET && *z < 0;
}

/* The boxes in a line that go below the text (a backdrop made with ::before
 * or ::after and z-index: -1) go below the lines and blocks beside it too:
 * the line's parent draws them.  Whether a line has any is kept with it. */
static bool redraw_line_below(const struct box *line)
{
	const struct box *b;
	int z;

	if (line->type != BOX_INLINE_CONTAINER)
		return false;
	if (!(line->flags & HOIST_Z_DONE)) {
		for (b = line->children; b != NULL; b = b->next)
			if (redraw_below(b, &z))
				break;
		((struct box *) line)->hoist_z = b != NULL;
		((struct box *) line)->flags |= HOIST_Z_DONE;
	}
	return line->hoist_z != 0;
}

static bool html_redraw_box_children(const html_content *html, struct box *box,
		int x_parent, int y_parent,
		const struct rect *clip, float scale,
		colour current_background_color,
		const struct redraw_context *ctx)
{
	struct box *c, *b;
	bool positioned = false;
	int zmin = 0, zmax = 0, low = INT_MAX;

	/* painting order among siblings (CSS 2.1 appendix E, within one
	 * parent): negative z-index, in-flow, floats, z-index auto/0, then
	 * positive z-index.  Most parents have no positioned child. */
	for (c = box->children; c; c = c->next) {
		int z;
		if (redraw_line_below(c)) {
			positioned = true;
			for (b = c->children; b != NULL; b = b->next)
				if (redraw_below(b, &z) && z < zmin)
					zmin = z;
		}
		if (!redraw_child_layer(c, &z))
			continue;
		positioned = true;
		if (z < zmin) zmin = z;
		if (z > zmax) zmax = z;
		if (z >= 0 && z < low && c->style != NULL &&
		    css_computed_position(c->style) != CSS_POSITION_STATIC)
			low = z;
	}
	if (positioned) {
		const int dx = x_parent + box->x -
				scrollbar_get_offset(box->scroll_x);
		const int dy = y_parent + box->y -
				scrollbar_get_offset(box->scroll_y);
		int pass, z, lo;
		/* passes: 0 negative z, 1 in-flow, 2 floats, 3 auto/0,
		 * 4 positive z (each z level in turn, lowest first) */
		for (pass = box->type == BOX_INLINE_CONTAINER ? 1 : 0;
				pass < 5; pass++) {
			if (pass == 2) {
				for (c = box->float_children; c; c = c->next_float)
					if (!(c->flags & FLOAT_IN_LAYER) &&
					    !html_redraw_box(html, c, dx, dy,
							clip, scale,
							current_background_color,
							ctx))
						return false;
				if (!redraw_layer_floats(html, box, x_parent,
						y_parent, clip, scale,
						current_background_color, ctx))
					return false;
				continue;
			}
			lo = pass == 0 ? zmin : pass == 4 ? 1 : 0;
			for (z = lo; z <= (pass == 0 ? -1 : pass == 4 ? zmax : 0); ) {
				/* the next z level up: "none yet" is a flag, as
				 * any int is a z level (z-index comes in libcss's
				 * fixed point, so huge ones are INT_MAX) */
				int next = 0;
				bool have_next = false;
				for (c = box->children; c; c = c->next) {
					int cz = 0, nh = 0;
					bool pos;
					struct z_held held[Z_HELD_MAX];
					if (c->type == BOX_FLOAT_LEFT ||
							c->type == BOX_FLOAT_RIGHT ||
							(c->flags & FLOAT_IN_LAYER))
						continue;
					for (b = pass == 0 && redraw_line_below(c) ?
							c->children : NULL;
							b != NULL; b = b->next) {
						int bz;
						if (!redraw_below(b, &bz) || bz < z)
							continue;
						if (bz == z) {
							if (!html_redraw_box(html, b,
								dx + c->x, dy + c->y,
								clip, scale,
								current_background_color,
								ctx))
								return false;
						} else if (!have_next || bz < next) {
							next = bz;
							have_next = true;
						}
					}
					if (redraw_is_held(c))
						continue;
					pos = redraw_child_layer(c, &cz);
					if (pos && cz > 0 && pass >= 1) {
						/* a plain box is not raised over
						 * its own floats, which are
						 * painted before the layers: its
						 * background would hide them */
						const bool under =
							css_computed_position(c->style) ==
							CSS_POSITION_STATIC &&
							redraw_has_floats(box, c);
						nh = redraw_split(c, dx, dy,
								under ? 0 : low,
								held);
						if (under && nh == 0) {
							pos = false;
							cz = 0;
						}
					}
					if (nh > 0 && pass < 4 && pass !=
					    (css_computed_position(c->style) ==
						CSS_POSITION_STATIC ? 1 : 3))
						continue;
					if (nh > 0 && pass < 4) {
						const struct z_held_set set = {
							held, nh, z_held_now };
						bool ok;
						z_held_now = &set;
						ok = html_redraw_box(html, c, dx, dy,
							clip, scale,
							current_background_color,
							ctx);
						z_held_now = set.outer;
						if (!ok)
							return false;
						continue;
					}
					if (nh > 0) {
						int i;
						struct rect hc = *clip;
						if (redraw_clips(c)) {
							/* c's padding box */
							struct rect p;
							p.x0 = (dx + c->x) * scale;
							p.y0 = (dy + c->y) * scale;
							p.x1 = (dx + c->x + c->padding[LEFT] +
								c->width +
								c->padding[RIGHT]) * scale;
							p.y1 = (dy + c->y + c->padding[TOP] +
								c->height +
								c->padding[BOTTOM]) * scale;
							hc.x0 = max(hc.x0, p.x0);
							hc.y0 = max(hc.y0, p.y0);
							hc.x1 = min(hc.x1, p.x1);
							hc.y1 = min(hc.y1, p.y1);
							if (hc.x0 >= hc.x1 || hc.y0 >= hc.y1)
								continue;
						}
						for (i = 0; i < nh; i++) {
							if (held[i].z > z &&
							    (!have_next ||
							     held[i].z < next)) {
								next = held[i].z;
								have_next = true;
							}
							if (held[i].z == z &&
							    !redraw_is_held(held[i].b) &&
							    (ctx->plot->clip(ctx,
								&hc) != NSERROR_OK ||
							    !html_redraw_box(html,
								held[i].b, held[i].x,
								held[i].y, &hc, scale,
								current_background_color,
								ctx)))
								return false;
						}
						if (ctx->plot->clip(ctx, clip) !=
								NSERROR_OK)
							return false;
						continue;
					}
					if (pass == 3 && !pos &&
					    c->layer_floats != NULL &&
					    !redraw_lifted_fixed(html, c,
							dx, dy, clip, scale,
							current_background_color,
							ctx))
						return false;
					if (pass == 1 ? pos :
							(!pos || (pass == 3 ?
							cz != 0 : cz != z))) {
						/* the next z level wanted */
						if (pos && (pass == 0 || pass == 4) &&
								cz > z &&
								(!have_next || cz < next) &&
								(pass == 4 || cz < 0)) {
							next = cz;
							have_next = true;
						}
						continue;
					}
					if (!html_redraw_box(html, c, dx, dy,
							clip, scale,
							current_background_color,
							ctx))
						return false;
					if (pass != 1 && c->layer_floats != NULL &&
					    !redraw_lifted_fixed(html, c,
							dx, dy, clip, scale,
							current_background_color,
							ctx))
						return false;
				}
				if (pass == 1 || pass == 3 || !have_next)
					break;
				z = next;
			}
		}
		return true;
	}

	for (c = box->children; c; c = c->next) {

		if (c->type != BOX_FLOAT_LEFT && c->type != BOX_FLOAT_RIGHT &&
				!(c->flags & FLOAT_IN_LAYER))
			if (!html_redraw_box(html, c,
					x_parent + box->x -
					scrollbar_get_offset(box->scroll_x),
					y_parent + box->y -
					scrollbar_get_offset(box->scroll_y),
					clip, scale, current_background_color,
					ctx))
				return false;
	}
	if (box->layer_floats != NULL &&
	    !redraw_layer_floats(html, box, x_parent, y_parent, clip, scale,
			current_background_color, ctx))
		return false;
	for (c = box->float_children; c; c = c->next_float)
		if (!(c->flags & FLOAT_IN_LAYER) &&
		    !html_redraw_box(html, c,
				x_parent + box->x -
				scrollbar_get_offset(box->scroll_x),
				y_parent + box->y -
				scrollbar_get_offset(box->scroll_y),
				clip, scale, current_background_color,
				ctx))
			return false;

	return true;
}

/**
 * A replaced box's CSS rotation (transform: rotate()) and its origin
 * (transform-origin, on the border box) in plot coordinates.
 * \param bx, by  border box top left;  bw, bh its size
 */
static bool redraw_box_rotation(const html_content *html,
		const struct box *box, int bx, int by, int bw, int bh,
		float scale, float *deg, int *ox, int *oy)
{
	css_fixed rv = 0, ov = 0;
	css_unit ou = CSS_UNIT_PX;
	int oxp = bw / 2, oyp = bh / 2;

	if (box->style == NULL || box->object == NULL)
		return false;
	rv = layout_box_rotation(box);
	if (rv == 0)
		return false;
	if (css_computed_ns_torigin_x(box->style, &ov, &ou) ==
			CSS_NS_TRANSLATE_SET)
		oxp = ou == CSS_UNIT_PCT ?
			FIXTOINT(FMUL(ov, INTTOFIX(bw))) / 100 :
			FIXTOINT(css_unit_len2device_px(box->style,
				&html->unit_len_ctx, ov, ou)) * scale;
	if (css_computed_ns_torigin_y(box->style, &ov, &ou) ==
			CSS_NS_TRANSLATE_SET)
		oyp = ou == CSS_UNIT_PCT ?
			FIXTOINT(FMUL(ov, INTTOFIX(bh))) / 100 :
			FIXTOINT(css_unit_len2device_px(box->style,
				&html->unit_len_ctx, ov, ou)) * scale;
	*deg = FIXTOFLT(rv);
	*ox = bx + oxp;
	*oy = by + oyp;
	return true;
}

/* the box being drawn into a transform layer (layers do not nest) */
static const struct box *redraw_layer_box;

/**
 * The 2D transform (about transform-origin) and the opacity a box is drawn
 * with, as m[7] for plot->transform_layer.  False when neither applies.
 * *hidden is set when the transform squashes the box to nothing
 * (scale(0): a common way to hide a closed menu).
 */
static bool redraw_box_layer(const html_content *html,
		const struct box *box, int bx, int by, int bw, int bh,
		float scale, float m[7], bool *hidden)
{
	css_fixed v = 0;
	css_unit u = CSS_UNIT_PX;
	float rot = 0, sx = 1, sy = 1, k = 0, op = 1, c, sn, ox, oy;
	float l00, l01, l10, l11, irot = 0, isx = 1, isy = 1;

	*hidden = false;
	if (box->style == NULL)
		return false;
	if (css_computed_opacity(box->style, &v) == CSS_OPACITY_SET)
		op = FIXTOFLT(v);
	if (css_computed_ns_rotate(box->style, &v, &u) ==
			CSS_NS_TRANSLATE_SET)
		rot = FIXTOFLT(v);
	if (css_computed_ns_tscale_x(box->style, &v, &u) ==
			CSS_NS_TRANSLATE_SET)
		sx = FIXTOFLT(v);
	if (css_computed_ns_tscale_y(box->style, &v, &u) ==
			CSS_NS_TRANSLATE_SET)
		sy = FIXTOFLT(v);
	if (css_computed_ns_tskew(box->style, &v, &u) ==
			CSS_NS_TRANSLATE_SET)
		k = FIXTOFLT(v);
	/* the rotate and scale properties */
	if (css_computed_ns_irotate(box->style, &v, &u) ==
			CSS_NS_TRANSLATE_SET)
		irot = FIXTOFLT(v);
	if (css_computed_ns_iscale_x(box->style, &v, &u) ==
			CSS_NS_TRANSLATE_SET)
		isx = FIXTOFLT(v);
	if (css_computed_ns_iscale_y(box->style, &v, &u) ==
			CSS_NS_TRANSLATE_SET)
		isy = FIXTOFLT(v);
	if (fabsf(irot) < 0.01f && fabsf(isx - 1) < 0.002f &&
	    fabsf(isy - 1) < 0.002f && fabsf(rot) < 0.01f && fabsf(sx - 1) < 0.002f &&
	    fabsf(sy - 1) < 0.002f && fabsf(k) < 0.002f && op >= 0.995f)
		return false;
	if (fabsf(sx * isx) < 0.002f || fabsf(sy * isy) < 0.002f) {
		*hidden = true;
		return true;
	}
	ox = bx + bw / 2.0f;
	oy = by + bh / 2.0f;
	if (css_computed_ns_torigin_x(box->style, &v, &u) ==
			CSS_NS_TRANSLATE_SET)
		ox = bx + (u == CSS_UNIT_PCT ? FIXTOFLT(v) * bw / 100 :
			FIXTOFLT(css_unit_len2device_px(box->style,
				&html->unit_len_ctx, v, u)) * scale);
	if (css_computed_ns_torigin_y(box->style, &v, &u) ==
			CSS_NS_TRANSLATE_SET)
		oy = by + (u == CSS_UNIT_PCT ? FIXTOFLT(v) * bh / 100 :
			FIXTOFLT(css_unit_len2device_px(box->style,
				&html->unit_len_ctx, v, u)) * scale);
	c = cosf(rot * 0.017453293f);
	sn = sinf(rot * 0.017453293f);
	/* rotate(rot) * [sx k*sx; 0 sy] */
	l00 = c * sx;
	l01 = c * k * sx - sn * sy;
	l10 = sn * sx;
	l11 = sn * k * sx + c * sy;
	/* rotate(irot) * scale(isx, isy) * that */
	l00 *= isx; l01 *= isx;
	l10 *= isy; l11 *= isy;
	if (irot != 0) {
		float a = l00, b = l01;
		c = cosf(irot * 0.017453293f);
		sn = sinf(irot * 0.017453293f);
		l00 = c * a - sn * l10;
		l01 = c * b - sn * l11;
		l10 = sn * a + c * l10;
		l11 = sn * b + c * l11;
	}
	m[0] = l00; m[1] = l10; m[2] = l01; m[3] = l11;
	m[4] = ox - (l00 * ox + l01 * oy);
	m[5] = oy - (l10 * ox + l11 * oy);
	m[6] = op < 0 ? 0 : op > 1 ? 1 : op;
	return true;
}

/* the bounding box of rect a mapped through m (or its inverse) */
static void redraw_map_rect(const float *m, bool inverse,
		const struct rect *a, struct rect *out)
{
	float t[6];
	int k;
	if (inverse) {
		float det = m[0] * m[3] - m[1] * m[2];
		t[0] = m[3] / det; t[1] = -m[1] / det;
		t[2] = -m[2] / det; t[3] = m[0] / det;
		t[4] = -(t[0] * m[4] + t[2] * m[5]);
		t[5] = -(t[1] * m[4] + t[3] * m[5]);
	} else {
		memcpy(t, m, sizeof t);
	}
	out->x0 = out->y0 = INT_MAX;
	out->x1 = out->y1 = INT_MIN;
	for (k = 0; k < 4; k++) {
		float x = (k & 1) ? a->x1 : a->x0, y = (k & 2) ? a->y1 : a->y0;
		int px = (int) floorf(t[0] * x + t[2] * y + t[4]);
		int py = (int) floorf(t[1] * x + t[3] * y + t[5]);
		if (px < out->x0) out->x0 = px;
		if (py < out->y0) out->y0 = py;
		if (px + 2 > out->x1) out->x1 = px + 2;
		if (py + 2 > out->y1) out->y1 = py + 2;
	}
}

/* the rectangle clip-path: inset() leaves of a box; x, y, w, h: its border
 * box on the screen */
static bool redraw_clip_inset(const html_content *html, const struct box *box,
		int x, int y, int w, int h, float scale, struct rect *out)
{
	lwc_string *text = NULL;
	int v[4], u[4], d[4], i;

	css_computed_ns_clip(box->style, &text);
	if (text == NULL || sscanf(lwc_string_data(text),
			"%d %d %d %d %d %d %d %d", &v[0], &u[0], &v[1], &u[1],
			&v[2], &u[2], &v[3], &u[3]) != 8)
		return false;
	for (i = 0; i < 4; i++) {
		if (u[i] == CSS_UNIT_PCT)
			d[i] = (int) (FIXTOFLT((css_fixed) v[i]) *
					((i & 1) ? w : h) / 100);
		else
			d[i] = (int) (FIXTOFLT(css_unit_len2device_px(
					box->style, &html->unit_len_ctx,
					(css_fixed) v[i], (css_unit) u[i])) *
					scale);
	}
	out->x0 = x + d[3];
	out->y0 = y + d[0];
	out->x1 = x + w - d[1];
	out->y1 = y + h - d[2];
	return true;
}

/**
 * Recursively draw a box.
 *
 * \param  html	     html content
 * \param  box	     box to draw
 * \param  x_parent  coordinate of parent box
 * \param  y_parent  coordinate of parent box
 * \param  clip      clip rectangle
 * \param  scale     scale for redraw
 * \param  current_background_color  background colour under this box
 * \param  ctx	     current redraw context
 * \return true if successful, false otherwise
 *
 * x, y, clip_[xy][01] are in target coordinates.
 */

/* object-position on one axis in plot pixels; room: what the image leaves of
 * its box */
static int html_object_offset(const css_computed_style *style,
		const css_unit_ctx *uctx, css_fixed v, css_unit unit, int room,
		float scale)
{
	float at;

	if (unit != CSS_UNIT_PCT)
		at = FIXTOFLT(css_unit_len2device_px(style, uctx, v, unit)) *
				scale;
	else if (css_calc_is(v))
		at = css_calc_px(style, uctx, v, room / scale) * scale;
	else
		at = room * FIXTOFLT(v) / 100;
	return (int) floorf(at + 0.5f);
}

bool html_redraw_box(const html_content *html, struct box *box,
		int x_parent, int y_parent,
		const struct rect *clip, const float scale,
		colour current_background_color,
		const struct redraw_context *ctx)
{
	bool rclipped;
	const struct plotter_table *plot = ctx->plot;
	int x, y;
	int width, height;
	int padding_left, padding_top, padding_width, padding_height;
	int border_left, border_top, border_right, border_bottom;
	bool have_rot = false;
	float rot_deg = 0;
	int rot_ox = 0, rot_oy = 0;
	struct rect r, clip_inset;
	int outline = 0;
	css_color outline_col = 0;
	struct rect rect;
	int x_scrolled, y_scrolled;
	struct box *bg_box = NULL;
	css_computed_clip_rect css_rect;
	enum css_overflow_e overflow_x = CSS_OVERFLOW_VISIBLE;
	enum css_overflow_e overflow_y = CSS_OVERFLOW_VISIBLE;
	dom_exception exc;
	dom_html_element_type tag_type, media;


	if (html_redraw_printing && (box->flags & PRINTED))
		return true;

	/* opacity: 0 hides a box and its descendants (partial opacity is
	 * not supported: it would need off-screen compositing) */
	if (box->style != NULL) {
		css_fixed op = F_1;
		if (css_computed_opacity(box->style, &op) == CSS_OPACITY_SET &&
				op <= 0)
			return true;
	}

	if (box->style != NULL) {
		overflow_x = box_overflow_x(box);
		overflow_y = box_overflow_y(box);
	}

	/* avoid trivial FP maths */
	if (scale == 1.0) {
		x = x_parent + box->x;
		y = y_parent + box->y;
		width = box->width;
		height = box->height;
		padding_left = box->padding[LEFT];
		padding_top = box->padding[TOP];
		padding_width = padding_left + box->width + box->padding[RIGHT];
		padding_height = padding_top + box->height +
				box->padding[BOTTOM];
		border_left = box->border[LEFT].width;
		border_top = box->border[TOP].width;
		border_right = box->border[RIGHT].width;
		border_bottom = box->border[BOTTOM].width;
	} else {
		x = (x_parent + box->x) * scale;
		y = (y_parent + box->y) * scale;
		width = box->width * scale;
		height = box->height * scale;
		/* left and top padding values are normally zero,
		 * so avoid trivial FP maths */
		padding_left = box->padding[LEFT] ? box->padding[LEFT] * scale
				: 0;
		padding_top = box->padding[TOP] ? box->padding[TOP] * scale
				: 0;
		padding_width = (box->padding[LEFT] + box->width +
				box->padding[RIGHT]) * scale;
		padding_height = (box->padding[TOP] + box->height +
				box->padding[BOTTOM]) * scale;
		border_left = box->border[LEFT].width * scale;
		border_top = box->border[TOP].width * scale;
		border_right = box->border[RIGHT].width * scale;
		border_bottom = box->border[BOTTOM].width * scale;
	}

	/* calculate rectangle covering this box and descendants */
	if (box->style && overflow_x != CSS_OVERFLOW_VISIBLE &&
			box->parent != NULL) {
		/* box contents clipped to box size */
		r.x0 = x - border_left;
		r.x1 = x + padding_width + border_right;
	} else {
		/* box contents can hang out of the box; use descendant box */
		if (scale == 1.0) {
			r.x0 = x + box->descendant_x0;
			r.x1 = x + box->descendant_x1 + 1;
		} else {
			r.x0 = x + box->descendant_x0 * scale;
			r.x1 = x + box->descendant_x1 * scale + 1;
		}
		if (!box->parent) {
			/* root element */
			int margin_left, margin_right;
			if (scale == 1.0) {
				margin_left = box->margin[LEFT];
				margin_right = box->margin[RIGHT];
			} else {
				margin_left = box->margin[LEFT] * scale;
				margin_right = box->margin[RIGHT] * scale;
			}
			r.x0 = x - border_left - margin_left < r.x0 ?
					x - border_left - margin_left : r.x0;
			r.x1 = x + padding_width + border_right +
					margin_right > r.x1 ?
					x + padding_width + border_right +
					margin_right : r.x1;
		}
	}

	/* calculate rectangle covering this box and descendants */
	if (box->style && overflow_y != CSS_OVERFLOW_VISIBLE &&
			box->parent != NULL) {
		/* box contents clipped to box size */
		r.y0 = y - border_top;
		r.y1 = y + padding_height + border_bottom;
	} else {
		/* box contents can hang out of the box; use descendant box */
		if (scale == 1.0) {
			r.y0 = y + box->descendant_y0;
			r.y1 = y + box->descendant_y1 + 1;
		} else {
			r.y0 = y + box->descendant_y0 * scale;
			r.y1 = y + box->descendant_y1 * scale + 1;
		}
		if (!box->parent) {
			/* root element */
			int margin_top, margin_bottom;
			if (scale == 1.0) {
				margin_top = box->margin[TOP];
				margin_bottom = box->margin[BOTTOM];
			} else {
				margin_top = box->margin[TOP] * scale;
				margin_bottom = box->margin[BOTTOM] * scale;
			}
			r.y0 = y - border_top - margin_top < r.y0 ?
					y - border_top - margin_top : r.y0;
			r.y1 = y + padding_height + border_bottom +
					margin_bottom > r.y1 ?
					y + padding_height + border_bottom +
					margin_bottom : r.y1;
		}
	}

	/* a rotated object is drawn over its rotated box */
	have_rot = redraw_box_rotation(html, box, x - border_left,
			y - border_top, border_left + padding_width + border_right,
			border_top + padding_height + border_bottom, scale,
			&rot_deg, &rot_ox, &rot_oy);
	if (have_rot) {
		float rad = rot_deg * 0.017453293f, cs = cosf(rad), sn = sinf(rad);
		int cx[4] = { x - border_left, x + padding_width + border_right,
				x - border_left, x + padding_width + border_right };
		int cy[4] = { y - border_top, y - border_top,
				y + padding_height + border_bottom,
				y + padding_height + border_bottom };
		int k;
		for (k = 0; k < 4; k++) {
			float dx = cx[k] - rot_ox, dy = cy[k] - rot_oy;
			int px = (int) (cs * dx - sn * dy + rot_ox);
			int py = (int) (sn * dx + cs * dy + rot_oy);
			if (px < r.x0) r.x0 = px;
			if (px + 1 > r.x1) r.x1 = px + 1;
			if (py < r.y0) r.y0 = py;
			if (py + 1 > r.y1) r.y1 = py + 1;
		}
	}

	/* so do letters, when line-height is less than their height (for
	 * the top see layout_get_box_bbox()) */
	if (box->type == BOX_BLOCK && box->style != NULL &&
	    box->object == NULL && box_overflow_y(box) ==
			CSS_OVERFLOW_VISIBLE) {
		css_fixed fs = 0;
		css_unit fu = CSS_UNIT_PX;
		css_computed_font_size(box->style, &fs, &fu);
		r.y1 += FIXTOINT(css_unit_len2device_px(box->style,
				&html->unit_len_ctx, fs, fu)) * 3 / 4 * scale;
	}

	/* a box-shadow hangs out of the box too */
	if (box->style != NULL && box->parent != NULL) {
		lwc_string *sh = NULL;
		float sv[4];
		css_computed_ns_shadow(box->style, &sh);
		if (sh != NULL) {
			const char *ss = lwc_string_data(sh);
			int m = 0;
			for (; ss != NULL && sscanf(ss, "%f %f %f %f", &sv[0],
					&sv[1], &sv[2], &sv[3]) == 4;
					ss = html_shadow_next(ss)) {
				int k = (int) ((fabsf(sv[0]) + fabsf(sv[1]) +
					fabsf(sv[2]) + fabsf(sv[3])) *
					scale) + 2;
				if (k > m)
					m = k;
			}
			if (m > 200)
				m = 200;
			r.x0 -= m; r.y0 -= m; r.x1 += m; r.y1 += m;
		}
	}

	/* and an outline */
	if (box->style != NULL && box->parent != NULL &&
	    box->type != BOX_TEXT && box->type != BOX_INLINE_END) {
		outline = html_outline_width(box, scale, &html->unit_len_ctx,
				&outline_col);
		if (outline > 0) {
			const int out = max(0, outline + html_outline_offset(
					box, scale, &html->unit_len_ctx));
			r.x0 -= out; r.y0 -= out;
			r.x1 += out; r.y1 += out;
		}
	}

	/* and so do those of what is in it, which the descendant box (it is
	 * for scrolling too) leaves out: room for them.  What overflow cuts
	 * is cut below. */
	if (box->style != NULL && box->parent != NULL && box->object == NULL &&
	    box->iframe == NULL && box->gadget == NULL &&
	    box->children != NULL && !html_redraw_printing) {
		const int room = (int) (INK_ROOM * scale);
		if (overflow_x == CSS_OVERFLOW_VISIBLE) {
			r.x0 -= room;
			r.x1 += room;
		}
		if (overflow_y == CSS_OVERFLOW_VISIBLE) {
			r.y0 -= room;
			r.y1 += room;
		}
	}

	/* clip-path: inset() cuts the box, what hangs out of it and its
	 * shadow to a rectangle (which may be larger than the box) */
	if (box->parent != NULL && box->style != NULL &&
	    box->type != BOX_TEXT && box->type != BOX_INLINE_END &&
	    redraw_clip_inset(html, box, x - border_left, y - border_top,
			border_left + padding_width + border_right,
			border_top + padding_height + border_bottom,
			scale, &clip_inset)) {
		if (clip_inset.x0 < clip->x0) clip_inset.x0 = clip->x0;
		if (clip_inset.y0 < clip->y0) clip_inset.y0 = clip->y0;
		if (clip_inset.x1 > clip->x1) clip_inset.x1 = clip->x1;
		if (clip_inset.y1 > clip->y1) clip_inset.y1 = clip->y1;
		if (clip_inset.x0 >= clip_inset.x1 ||
		    clip_inset.y0 >= clip_inset.y1)
			return true;
		clip = &clip_inset;
		if (r.x0 < clip->x0) r.x0 = clip->x0;
		if (r.y0 < clip->y0) r.y0 = clip->y0;
		if (r.x1 > clip->x1) r.x1 = clip->x1;
		if (r.y1 > clip->y1) r.y1 = clip->y1;
		if (r.x0 >= r.x1 || r.y0 >= r.y1)
			return true;
		if (ctx->plot->clip(ctx, clip) != NSERROR_OK)
			return false;
	}

	/* a transformed or translucent box: drawn off-screen, then put
	 * on the page through its transform */
	if (box->parent != NULL && redraw_layer_box == NULL &&
	    ctx->plot->transform_layer != NULL && !have_rot &&
	    box->type != BOX_TEXT && box->type != BOX_INLINE &&
	    box->type != BOX_INLINE_END && !html_redraw_printing) {
		float m[7];
		bool hidden;
		if (redraw_box_layer(html, box, x - border_left,
				y - border_top,
				border_left + padding_width + border_right,
				border_top + padding_height + border_bottom,
				scale, m, &hidden)) {
			struct rect dst, src, ic;
			bool ok;
			if (hidden)
				return true;
			redraw_map_rect(m, false, &r, &dst);
			if (dst.x0 < clip->x0) dst.x0 = clip->x0;
			if (dst.y0 < clip->y0) dst.y0 = clip->y0;
			if (dst.x1 > clip->x1) dst.x1 = clip->x1;
			if (dst.y1 > clip->y1) dst.y1 = clip->y1;
			if (dst.x1 <= dst.x0 || dst.y1 <= dst.y0)
				return true;
			/* only the part of the box that lands in the clip */
			redraw_map_rect(m, true, &dst, &src);
			ic = r;
			if (ic.x0 < src.x0) ic.x0 = src.x0;
			if (ic.y0 < src.y0) ic.y0 = src.y0;
			if (ic.x1 > src.x1) ic.x1 = src.x1;
			if (ic.y1 > src.y1) ic.y1 = src.y1;
			if (ic.x1 <= ic.x0 || ic.y1 <= ic.y0)
				return true;
			if (ctx->plot->transform_layer(ctx, &ic, NULL, 0) ==
					NSERROR_OK) {
				redraw_layer_box = box;
				ok = html_redraw_box(html, box, x_parent,
						y_parent, &ic, scale,
						0xffffff, ctx);
				ctx->plot->transform_layer(ctx, &ic, NULL, 1);
				ok = html_redraw_box(html, box, x_parent,
						y_parent, &ic, scale,
						0x000000, ctx) && ok;
				redraw_layer_box = NULL;
				ctx->plot->clip(ctx, clip);
				ctx->plot->transform_layer(ctx, &dst, m, 2);
				ctx->plot->clip(ctx, clip);
				return ok;
			}
			/* no layer (no memory): drawn as it is */
		}
	}

	/* return if the rectangle is completely outside the clip rectangle */
	if (clip->y1 < r.y0 || r.y1 < clip->y0 ||
			clip->x1 < r.x0 || r.x1 < clip->x0)
		return true;

	/*if the rectangle is under the page bottom but it can fit in a page,
	don't print it now*/
	if (html_redraw_printing) {
		if (r.y1 > html_redraw_printing_border) {
			if (r.y1 - r.y0 <= html_redraw_printing_border &&
					(box->type == BOX_TEXT ||
					box->type == BOX_TABLE_CELL
					|| box->object || box->gadget)) {
				/*remember the highest of all points from the
				not printed elements*/
				if (r.y0 < html_redraw_printing_top_cropped)
					html_redraw_printing_top_cropped = r.y0;
				return true;
			}
		}
		else box->flags |= PRINTED; /*it won't be printed anymore*/
	}

	/* if visibility is hidden render children only */
	if (box->style && css_computed_visibility(box->style) ==
			CSS_VISIBILITY_HIDDEN) {
		/* only what is in the clip: an area off the screen can't be
		 * clipped to, and the error would end the whole redraw */
		if (r.x0 < clip->x0) r.x0 = clip->x0;
		if (r.y0 < clip->y0) r.y0 = clip->y0;
		if (clip->x1 < r.x1) r.x1 = clip->x1;
		if (clip->y1 < r.y1) r.y1 = clip->y1;
		if (r.x0 >= r.x1 || r.y0 >= r.y1)
			return true;
		if ((ctx->plot->group_start) &&
		    (ctx->plot->group_start(ctx, "hidden box") != NSERROR_OK))
			return false;
		if (!html_redraw_box_children(html, box, x_parent, y_parent,
				&r, scale, current_background_color, ctx))
			return false;
		return ((!ctx->plot->group_end) || (ctx->plot->group_end(ctx) == NSERROR_OK));
	}

	if ((ctx->plot->group_start) &&
	    (ctx->plot->group_start(ctx,"vis box") != NSERROR_OK)) {
		return false;
	}

	if (box->style != NULL &&
			css_computed_position(box->style) ==
					CSS_POSITION_ABSOLUTE &&
			css_computed_clip(box->style, &css_rect) ==
					CSS_CLIP_RECT) {
		/* We have an absolutly positioned box with a clip rect */
		if (css_rect.left_auto == false)
			r.x0 = x - border_left + FIXTOINT(css_unit_len2device_px(
					box->style, &html->unit_len_ctx,
					css_rect.left, css_rect.lunit));

		if (css_rect.top_auto == false)
			r.y0 = y - border_top + FIXTOINT(css_unit_len2device_px(
					box->style, &html->unit_len_ctx,
					css_rect.top, css_rect.tunit));

		if (css_rect.right_auto == false)
			r.x1 = x - border_left + FIXTOINT(css_unit_len2device_px(
					box->style, &html->unit_len_ctx,
					css_rect.right, css_rect.runit));

		if (css_rect.bottom_auto == false)
			r.y1 = y - border_top + FIXTOINT(css_unit_len2device_px(
					box->style, &html->unit_len_ctx,
					css_rect.bottom, css_rect.bunit));

		/* find intersection of clip rectangle and box */
		if (r.x0 < clip->x0) r.x0 = clip->x0;
		if (r.y0 < clip->y0) r.y0 = clip->y0;
		if (clip->x1 < r.x1) r.x1 = clip->x1;
		if (clip->y1 < r.y1) r.y1 = clip->y1;
		/* Nothing to do for invalid rectangles */
		if (r.x0 >= r.x1 || r.y0 >= r.y1)
			/* not an error */
			return ((!ctx->plot->group_end) ||
				(ctx->plot->group_end(ctx) == NSERROR_OK));
		/* clip to it */
		if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
			return false;

	} else if (box->type == BOX_BLOCK || box->type == BOX_INLINE_BLOCK ||
			box->type == BOX_TABLE_CELL || box->object) {
		/* find intersection of clip rectangle and box */
		if (r.x0 < clip->x0) r.x0 = clip->x0;
		if (r.y0 < clip->y0) r.y0 = clip->y0;
		if (clip->x1 < r.x1) r.x1 = clip->x1;
		if (clip->y1 < r.y1) r.y1 = clip->y1;
		/* no point trying to draw 0-width/height boxes */
		if (r.x0 >= r.x1 || r.y0 >= r.y1)
			/* not an error */
			return ((!ctx->plot->group_end) ||
				(ctx->plot->group_end(ctx) == NSERROR_OK));
		/* clip to it */
		if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
			return false;
	} else {
		/* clip box is fine, clip to it */
		r = *clip;
		if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
			return false;
	}

	/* box-shadow, under the box (drawn within the parent's clip) */
	if (box->parent != NULL && box->style != NULL &&
			(box->type == BOX_BLOCK ||
			 box->type == BOX_INLINE_BLOCK ||
			 box->type == BOX_FLEX ||
			 box->type == BOX_INLINE_FLEX ||
			 box->type == BOX_TABLE ||
			 box->type == BOX_TABLE_CELL || box->object)) {
		lwc_string *sh = NULL;
		css_computed_ns_shadow(box->style, &sh);
		if (sh != NULL) {
			struct rect bb;
			bb.x0 = x - border_left;
			bb.y0 = y - border_top;
			bb.x1 = x + padding_width + border_right;
			bb.y1 = y + padding_height + border_bottom;
			html_redraw_shadow(ctx, box, sh, &bb, scale,
					&html->unit_len_ctx, clip);
			ctx->plot->clip(ctx, &r);
		}
	}

	/* background colour and image for block level content and replaced
	 * inlines */

	bg_box = html_redraw_find_bg_box(box);

	/* bg_box == NULL implies that this box should not have
	* its background rendered. Otherwise filter out linebreaks,
	* optimize away non-differing inlines, only plot background
	* for BOX_TEXT it's in an inline */
	if (bg_box && bg_box->type != BOX_BR &&
			bg_box->type != BOX_TEXT &&
			bg_box->type != BOX_INLINE_END &&
			(bg_box->type != BOX_INLINE || bg_box->object ||
			bg_box->flags & IFRAME || box->flags & REPLACE_DIM ||
			(bg_box->gadget != NULL &&
			(bg_box->gadget->type == GADGET_TEXTAREA ||
			bg_box->gadget->type == GADGET_TEXTBOX ||
			bg_box->gadget->type == GADGET_PASSWORD)))) {
		/* find intersection of clip box and border edge */
		struct rect p;
		p.x0 = x - border_left < r.x0 ? r.x0 : x - border_left;
		p.y0 = y - border_top < r.y0 ? r.y0 : y - border_top;
		p.x1 = x + padding_width + border_right < r.x1 ?
				x + padding_width + border_right : r.x1;
		p.y1 = y + padding_height + border_bottom < r.y1 ?
				y + padding_height + border_bottom : r.y1;
		if ((box->flags & FILLS_VIEW) && bg_box == box)
			p.y1 = r.y1;
		if (!box->parent) {
			/* Root element, special case:
			 * background covers margins too */
			int m_left, m_top, m_right, m_bottom;
			if (scale == 1.0) {
				m_left = box->margin[LEFT];
				m_top = box->margin[TOP];
				m_right = box->margin[RIGHT];
				m_bottom = box->margin[BOTTOM];
			} else {
				m_left = box->margin[LEFT] * scale;
				m_top = box->margin[TOP] * scale;
				m_right = box->margin[RIGHT] * scale;
				m_bottom = box->margin[BOTTOM] * scale;
			}
			p.x0 = p.x0 - m_left < r.x0 ? r.x0 : p.x0 - m_left;
			p.y0 = p.y0 - m_top < r.y0 ? r.y0 : p.y0 - m_top;
			p.x1 = p.x1 + m_right < r.x1 ? p.x1 + m_right : r.x1;
			p.y1 = p.y1 + m_bottom < r.y1 ? p.y1 + m_bottom : r.y1;
		}
		/* valid clipping rectangles only */
		if ((p.x0 < p.x1) && (p.y0 < p.y1)) {
			html_rr.box = NULL;
			if (box->parent && bg_box == box) {
				html_rr.bb.x0 = x - border_left;
				html_rr.bb.y0 = y - border_top;
				html_rr.bb.x1 = x + padding_width + border_right;
				html_rr.bb.y1 = y + padding_height +
					border_bottom;
				if (html_box_radii(box,
						html_rr.bb.x1 - html_rr.bb.x0,
						html_rr.bb.y1 - html_rr.bb.y0,
						scale, &html->unit_len_ctx,
						&html_rr.rad))
					html_rr.box = box;
			}
			/* plot background */
			if (!html_redraw_background(x, y, box, scale, &p,
					&current_background_color, bg_box,
					&html->unit_len_ctx, ctx))
				return false;
			/* restore previous graphics window */
			if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
				return false;
		}
	}

	/* inset shadows, over the background */
	if (box->parent != NULL && box->style != NULL &&
			(box->type == BOX_BLOCK ||
			 box->type == BOX_INLINE_BLOCK ||
			 box->type == BOX_FLEX ||
			 box->type == BOX_INLINE_FLEX ||
			 box->type == BOX_TABLE ||
			 box->type == BOX_TABLE_CELL)) {
		const struct rect bb = { x - border_left, y - border_top,
				x + padding_width + border_right,
				y + padding_height + border_bottom };
		html_redraw_shadows_inset(ctx, box, &bb, scale,
				&html->unit_len_ctx, &r);
	}

	/* the lines between its columns */
	if (box->style != NULL && box->children != NULL &&
	    css_computed_column_rule_style(box->style) !=
			CSS_COLUMN_RULE_STYLE_NONE &&
	    css_computed_column_rule_style(box->style) !=
			CSS_COLUMN_RULE_STYLE_HIDDEN)
		html_redraw_column_rules(ctx, box, x, y, scale,
				&html->unit_len_ctx, &r);

	/* outline (not of a text's inline element) */
	if (outline > 0 && (box->type != BOX_INLINE || box->object ||
			box->flags & (IFRAME | REPLACE_DIM))) {
		const struct rect bb = { x - border_left, y - border_top,
				x + padding_width + border_right,
				y + padding_height + border_bottom };
		if (ctx->plot->clip(ctx, clip) != NSERROR_OK)
			return false;
		html_redraw_outline(ctx, box, &bb, outline, outline_col, scale,
				&html->unit_len_ctx, clip);
		if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
			return false;
	}

	/* borders for block level content and replaced inlines */
	if (box->style &&
	    box->type != BOX_TEXT &&
	    box->type != BOX_INLINE_END &&
	    (box->type != BOX_INLINE || box->object ||
	     box->flags & IFRAME || box->flags & REPLACE_DIM ||
	     (box->gadget != NULL &&
	      (box->gadget->type == GADGET_TEXTAREA ||
	       box->gadget->type == GADGET_TEXTBOX ||
	       box->gadget->type == GADGET_PASSWORD))) &&
	    (border_top || border_right || border_bottom || border_left)) {
		bool rounded = false;
		if (box->parent) {
			struct rect bb;
			bb.x0 = x - border_left;
			bb.y0 = y - border_top;
			bb.x1 = x + padding_width + border_right;
			bb.y1 = y + padding_height + border_bottom;
			if (html_rr.box != box || html_rr.bb.x0 != bb.x0 ||
					html_rr.bb.y0 != bb.y0) {
				html_rr.bb = bb;
				html_rr.box = html_box_radii(box,
						bb.x1 - bb.x0, bb.y1 - bb.y0,
						scale, &html->unit_len_ctx,
						&html_rr.rad) ? box : NULL;
			}
			if (html_rr.box == box)
				rounded = html_redraw_rounded_border(box,
						ctx, &r, scale) ||
					html_redraw_rounded_sides(box,
						ctx, &r, scale);
		}
		if (!rounded && !html_redraw_borders(box, x_parent, y_parent,
				padding_width, padding_height, &r,
				scale, ctx))
			return false;
	}

	/* backgrounds and borders for non-replaced inlines */
	if (box->style && box->type == BOX_INLINE && box->inline_end &&
			(html_redraw_box_has_background(box) ||
			border_top || border_right ||
			border_bottom || border_left)) {
		/* inline backgrounds and borders span other boxes and may
		 * wrap onto separate lines */
		struct box *ib;
		struct rect b; /* border edge rectangle */
		struct rect p; /* clipped rect */
		bool first = true;
		int ib_x;
		int ib_y = y;
		int ib_p_width;
		int ib_b_left, ib_b_right;

		b.x0 = x - border_left;
		b.x1 = x + padding_width + border_right;
		b.y0 = y - border_top;
		b.y1 = y + padding_height + border_bottom;

		p.x0 = b.x0 < r.x0 ? r.x0 : b.x0;
		p.x1 = b.x1 < r.x1 ? b.x1 : r.x1;
		p.y0 = b.y0 < r.y0 ? r.y0 : b.y0;
		p.y1 = b.y1 < r.y1 ? b.y1 : r.y1;
		for (ib = box; ib; ib = ib->next) {
			/* to get extents of rectangle(s) associated with
			 * inline, cycle though all boxes in inline, skipping
			 * over floats */
			if (ib->type == BOX_FLOAT_LEFT ||
					ib->type == BOX_FLOAT_RIGHT)
				continue;
			if (scale == 1.0) {
				ib_x = x_parent + ib->x;
				ib_y = y_parent + ib->y;
				ib_p_width = ib->padding[LEFT] + ib->width +
						ib->padding[RIGHT];
				ib_b_left = ib->border[LEFT].width;
				ib_b_right = ib->border[RIGHT].width;
			} else {
				ib_x = (x_parent + ib->x) * scale;
				ib_y = (y_parent + ib->y) * scale;
				ib_p_width = (ib->padding[LEFT] + ib->width +
						ib->padding[RIGHT]) * scale;
				ib_b_left = ib->border[LEFT].width * scale;
				ib_b_right = ib->border[RIGHT].width * scale;
			}

			if ((ib->flags & NEW_LINE) && ib != box) {
				/* inline element has wrapped, plot background
				 * and borders */
				if (!html_redraw_inline_background(
						x, y, box, scale, &p, b,
						first, false,
						&current_background_color,
						&html->unit_len_ctx, ctx))
					return false;
				/* restore previous graphics window */
				if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
					return false;
				if (!html_redraw_inline_borders(box, b, &r,
						scale, first, false, ctx))
					return false;
				/* reset coords */
				b.x0 = ib_x - ib_b_left;
				b.y0 = ib_y - border_top - padding_top;
				b.y1 = ib_y + padding_height - padding_top +
						border_bottom;

				p.x0 = b.x0 < r.x0 ? r.x0 : b.x0;
				p.y0 = b.y0 < r.y0 ? r.y0 : b.y0;
				p.y1 = b.y1 < r.y1 ? b.y1 : r.y1;

				first = false;
			}

			/* increase width for current box */
			b.x1 = ib_x + ib_p_width + ib_b_right;
			p.x1 = b.x1 < r.x1 ? b.x1 : r.x1;

			if (ib == box->inline_end)
				/* reached end of BOX_INLINE span */
				break;
		}
		/* plot background and borders for last rectangle of
		 * the inline */
		if (!html_redraw_inline_background(x, ib_y, box, scale, &p, b,
				first, true, &current_background_color,
				&html->unit_len_ctx, ctx))
			return false;
		/* restore previous graphics window */
		if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
			return false;
		if (!html_redraw_inline_borders(box, b, &r, scale, first, true,
				ctx))
			return false;

	}

	/* Debug outlines */
	if (html_redraw_debug) {
		int margin_left, margin_right;
		int margin_top, margin_bottom;
		if (scale == 1.0) {
			/* avoid trivial fp maths */
			margin_left = box->margin[LEFT];
			margin_top = box->margin[TOP];
			margin_right = box->margin[RIGHT];
			margin_bottom = box->margin[BOTTOM];
		} else {
			margin_left = box->margin[LEFT] * scale;
			margin_top = box->margin[TOP] * scale;
			margin_right = box->margin[RIGHT] * scale;
			margin_bottom = box->margin[BOTTOM] * scale;
		}
		/* Content edge -- blue */
		rect.x0 = x + padding_left;
		rect.y0 = y + padding_top;
		rect.x1 = x + padding_left + width;
		rect.y1 = y + padding_top + height;
		if (ctx->plot->rectangle(ctx, plot_style_content_edge, &rect) != NSERROR_OK)
			return false;

		/* Padding edge -- red */
		rect.x0 = x;
		rect.y0 = y;
		rect.x1 = x + padding_width;
		rect.y1 = y + padding_height;
		if (ctx->plot->rectangle(ctx, plot_style_padding_edge, &rect) != NSERROR_OK)
			return false;

		/* Margin edge -- yellow */
		rect.x0 = x - border_left - margin_left;
		rect.y0 = y - border_top - margin_top;
		rect.x1 = x + padding_width + border_right + margin_right;
		rect.y1 = y + padding_height + border_bottom + margin_bottom;
		if (ctx->plot->rectangle(ctx, plot_style_margin_edge, &rect) != NSERROR_OK)
			return false;
	}

	/* clip to the padding edge for objects, or boxes with overflow hidden
	 * or scroll, unless it's the root element */
	if (box->parent != NULL) {
		bool need_clip = false;
		if (box->object || box->flags & IFRAME ||
				(overflow_x != CSS_OVERFLOW_VISIBLE &&
				 overflow_y != CSS_OVERFLOW_VISIBLE)) {
			r.x0 = x;
			r.y0 = y;
			r.x1 = x + padding_width;
			r.y1 = y + padding_height;
			if (have_rot) {
				/* the padding box as rotated */
				float rad = rot_deg * 0.017453293f;
				float cs = cosf(rad), sn = sinf(rad);
				int k, x0 = r.x0, y0 = r.y0, x1 = r.x1, y1 = r.y1;
				r.x0 = r.y0 = INT_MAX;
				r.x1 = r.y1 = INT_MIN;
				for (k = 0; k < 4; k++) {
					float dx = (k & 1 ? x1 : x0) - rot_ox;
					float dy = (k & 2 ? y1 : y0) - rot_oy;
					int px = (int) (cs * dx - sn * dy + rot_ox);
					int py = (int) (sn * dx + cs * dy + rot_oy);
					if (px < r.x0) r.x0 = px;
					if (px + 1 > r.x1) r.x1 = px + 1;
					if (py < r.y0) r.y0 = py;
					if (py + 1 > r.y1) r.y1 = py + 1;
				}
			}
			if (r.x0 < clip->x0) r.x0 = clip->x0;
			if (r.y0 < clip->y0) r.y0 = clip->y0;
			if (clip->x1 < r.x1) r.x1 = clip->x1;
			if (clip->y1 < r.y1) r.y1 = clip->y1;
			if (r.x1 <= r.x0 || r.y1 <= r.y0) {
				return (!ctx->plot->group_end ||
					(ctx->plot->group_end(ctx) == NSERROR_OK));
			}
			need_clip = true;

		} else if (overflow_x != CSS_OVERFLOW_VISIBLE) {
			r.x0 = x;
			r.y0 = clip->y0;
			r.x1 = x + padding_width;
			r.y1 = clip->y1;
			if (r.x0 < clip->x0) r.x0 = clip->x0;
			if (clip->x1 < r.x1) r.x1 = clip->x1;
			if (r.x1 <= r.x0) {
				return (!ctx->plot->group_end ||
					(ctx->plot->group_end(ctx) == NSERROR_OK));
			}
			need_clip = true;

		} else if (overflow_y != CSS_OVERFLOW_VISIBLE) {
			r.x0 = clip->x0;
			r.y0 = y;
			r.x1 = clip->x1;
			r.y1 = y + padding_height;
			if (r.y0 < clip->y0) r.y0 = clip->y0;
			if (clip->y1 < r.y1) r.y1 = clip->y1;
			if (r.y1 <= r.y0) {
				return (!ctx->plot->group_end ||
					(ctx->plot->group_end(ctx) == NSERROR_OK));
			}
			need_clip = true;
		}

		if (need_clip &&
		    (box->type == BOX_BLOCK ||
		     box->type == BOX_INLINE_BLOCK ||
		     box->type == BOX_TABLE_CELL || box->object)) {
			if (ctx->plot->clip(ctx, &r) != NSERROR_OK)
				return false;
		}
	}

	/* text decoration */
	if ((box->type != BOX_TEXT) &&
	    box->style &&
	    css_computed_text_decoration(box->style) !=	CSS_TEXT_DECORATION_NONE) {
		if (!html_redraw_text_decoration(box, x_parent, y_parent,
				scale, current_background_color,
				&html->unit_len_ctx, ctx))
			return false;
	}

	if (box->node != NULL) {
		exc = dom_html_element_get_tag_type(box->node, &tag_type);
		if (exc != DOM_NO_ERR) {
			tag_type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
		}
	} else {
		tag_type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
	}

	/* rounded corners clip images and overflow:hidden content */
	rclipped = false;
	if (box->parent != NULL && ctx->plot->rounded_clip != NULL &&
			box->style != NULL &&
			(box->object || (overflow_x != CSS_OVERFLOW_VISIBLE &&
					 overflow_y != CSS_OVERFLOW_VISIBLE))) {
		struct html_radii rr;
		int bw = padding_width + border_left + border_right;
		int bh = padding_height + border_top + border_bottom;
		if (html_box_radii(box, bw, bh, scale, &html->unit_len_ctx,
				&rr)) {
			float rad[8];
			struct rect pb;
			int i;
			for (i = 0; i < 4; i++) {
				float ex = (i == 0 || i == 3) ? border_left :
					border_right;
				float ey = (i < 2) ? border_top : border_bottom;
				rad[i * 2] = rr.rx[i] - ex;
				rad[i * 2 + 1] = rr.ry[i] - ey;
				if (rad[i * 2] < 0.5f || rad[i * 2 + 1] < 0.5f)
					rad[i * 2] = rad[i * 2 + 1] = 0;
			}
			pb.x0 = x;
			pb.y0 = y;
			pb.x1 = x + padding_width;
			pb.y1 = y + padding_height;
			ctx->plot->rounded_clip(ctx, &pb, rad, true);
			rclipped = true;
		}
	}

	if (box->flags & PLAY_BUTTON) {
		/* where the poster does not reach, or there is none */
		plot_style_t dark = *plot_style_fill_white;
		struct rect vr = { x + padding_left, y + padding_top,
			x + padding_left + width, y + padding_top + height };
		dark.fill_colour = 0x00000000;
		if (ctx->plot->rectangle(ctx, &dark, &vr) != NSERROR_OK)
			return false;
	}

	if (box->object && width != 0 && height != 0) {
		struct content_redraw_data obj_data = { 0 };

		x_scrolled = x - scrollbar_get_offset(box->scroll_x) * scale;
		y_scrolled = y - scrollbar_get_offset(box->scroll_y) * scale;

		obj_data.x = x_scrolled + padding_left;
		obj_data.y = y_scrolled + padding_top;
		obj_data.width = width;
		obj_data.height = height;
		obj_data.background_colour = current_background_color;
		obj_data.scale = scale;
		obj_data.repeat_x = false;
		obj_data.repeat_y = false;

		if (content_get_type(box->object) == CONTENT_HTML) {
			obj_data.x /= scale;
			obj_data.y /= scale;
		}

		/* object-fit and object-position: size and place the image
		 * within its box, clipped to it */
		struct rect obj_clip = r;
		bool obj_clipped = false;
		if (content_get_type(box->object) != CONTENT_HTML &&
		    box->style != NULL) {
			uint8_t fit = css_computed_object_fit(box->style);
			int iw = content_get_width(box->object);
			int ih = content_get_height(box->object);
			css_fixed px = 0, py = 0;
			css_unit ux = CSS_UNIT_PCT, uy = CSS_UNIT_PCT;
			bool fill = fit == CSS_OBJECT_FIT_FILL ||
					fit == CSS_OBJECT_FIT_INHERIT;
			css_computed_ns_objpos_x(box->style, &px, &ux);
			css_computed_ns_objpos_y(box->style, &py, &uy);
			/* (a percentage of no room left moves it nowhere) */
			if ((!fill || ux != CSS_UNIT_PCT || css_calc_is(px) ||
			     uy != CSS_UNIT_PCT || css_calc_is(py)) &&
			    iw > 0 && ih > 0) {
				float sx = (float) width / iw;
				float sy = (float) height / ih;
				float f = scale;
				int dw, dh;
				switch (fit) {
				case CSS_OBJECT_FIT_CONTAIN:
					f = sx < sy ? sx : sy;
					break;
				case CSS_OBJECT_FIT_COVER:
					f = sx > sy ? sx : sy;
					break;
				case CSS_OBJECT_FIT_SCALE_DOWN:
					f = sx < sy ? sx : sy;
					if (f > scale)
						f = scale;
					break;
				default: /* none */
					break;
				}
				dw = fill ? width : (int) (iw * f + 0.5f);
				dh = fill ? height : (int) (ih * f + 0.5f);
				if (dw < 1)
					dw = 1;
				if (dh < 1)
					dh = 1;
				px = html_object_offset(box->style,
						&html->unit_len_ctx, px, ux,
						width - dw, scale);
				py = html_object_offset(box->style,
						&html->unit_len_ctx, py, uy,
						height - dh, scale);
				obj_data.x += px;
				obj_data.y += py;
				obj_data.width = dw;
				obj_data.height = dh;
				if (px < 0 || py < 0 || px + dw > width ||
				    py + dh > height) {
					int cx0 = x_scrolled + padding_left;
					int cy0 = y_scrolled + padding_top;
					if (obj_clip.x0 < cx0)
						obj_clip.x0 = cx0;
					if (obj_clip.y0 < cy0)
						obj_clip.y0 = cy0;
					if (obj_clip.x1 > cx0 + width)
						obj_clip.x1 = cx0 + width;
					if (obj_clip.y1 > cy0 + height)
						obj_clip.y1 = cy0 + height;
					if (obj_clip.x0 < obj_clip.x1 &&
					    obj_clip.y0 < obj_clip.y1) {
						ctx->plot->clip(ctx, &obj_clip);
						obj_clipped = true;
					}
				}
			}
		}

		if (have_rot) {
			obj_data.rotate = rot_deg;
			obj_data.rot_ox = rot_ox;
			obj_data.rot_oy = rot_oy;
		}

		bool obj_ok = content_redraw(box->object, &obj_data,
				obj_clipped ? &obj_clip : &r, ctx);
		if (obj_clipped)
			ctx->plot->clip(ctx, &r);

		if (!obj_ok) {
			/* Show image fail */
			/* Unicode (U+FFFC) 'OBJECT REPLACEMENT CHARACTER' */
			const char *obj = "\xef\xbf\xbc";
			int obj_width;
			int obj_x = x + padding_left;
			nserror res;

			rect.x0 = x + padding_left;
			rect.y0 = y + padding_top;
			rect.x1 = x + padding_left + width - 1;
			rect.y1 = y + padding_top + height - 1;
			res = ctx->plot->rectangle(ctx, plot_style_broken_object, &rect);
			if (res != NSERROR_OK) {
				return false;
			}

			res = guit->layout->width(plot_fstyle_broken_object,
						  obj,
						  sizeof(obj) - 1,
						  &obj_width);
			if (res != NSERROR_OK) {
				obj_x += 1;
			} else {
				obj_x += width / 2 - obj_width / 2;
			}

			if (ctx->plot->text(ctx,
					    plot_fstyle_broken_object,
					    obj_x, y + padding_top + (int)(height * 0.75),
					    obj, sizeof(obj) - 1) != NSERROR_OK)
				return false;
		}
	} else if (tag_type == DOM_HTML_ELEMENT_TYPE_CANVAS &&
		   box->node != NULL &&
		   box->flags & REPLACE_DIM) {
		/* Canvas to draw */
		struct bitmap *bitmap = NULL;
		exc = dom_node_get_user_data(box->node,
					     corestring_dom___ns_key_canvas_node_data,
					     &bitmap);
		if (exc != DOM_NO_ERR) {
			bitmap = NULL;
		}
		if (bitmap != NULL &&
		    ctx->plot->bitmap(ctx, bitmap, x + padding_left, y + padding_top,
				      width, height, current_background_color,
				      BITMAPF_NONE) != NSERROR_OK)
			return false;
	} else if (box->node != NULL && box->style != NULL &&
		   (tag_type == DOM_HTML_ELEMENT_TYPE_PROGRESS ||
		    tag_type == DOM_HTML_ELEMENT_TYPE_METER)) {
		if (!html_redraw_bar(box,
				tag_type == DOM_HTML_ELEMENT_TYPE_METER,
				x + padding_left, y + padding_top,
				width, height, ctx))
			return false;
	} else if (tag_type == DOM_HTML_ELEMENT_TYPE_VIDEO) {
		/* (the button is drawn below) */
	} else if (box->iframe) {
		/* Offset is passed to browser window redraw unscaled */
		browser_window_redraw(box->iframe,
				x + padding_left,
				y + padding_top, &r, ctx);

	} else if (box->gadget && box->gadget->type == GADGET_CHECKBOX) {
		if (!html_redraw_checkbox(x + padding_left, y + padding_top,
				width, height, box->gadget->selected, ctx))
			return false;

	} else if (box->gadget && box->gadget->type == GADGET_RADIO) {
		if (!html_redraw_radio(x + padding_left, y + padding_top,
				width, height, box->gadget->selected, ctx))
			return false;

	} else if (box->gadget && box->gadget->type == GADGET_FILE) {
		if (!html_redraw_file(x + padding_left, y + padding_top,
				width, height, box, scale,
				current_background_color, &html->unit_len_ctx, ctx))
			return false;

	} else if (box->gadget &&
			(box->gadget->type == GADGET_TEXTAREA ||
			box->gadget->type == GADGET_PASSWORD ||
			box->gadget->type == GADGET_TEXTBOX)) {
		textarea_redraw(box->gadget->data.text.ta, x, y,
				current_background_color, scale, &r, ctx);

	} else if (box->text) {
		if (!html_redraw_text_box(html, box, x, y, &r, scale,
				current_background_color, ctx))
			return false;

	} else {
		if (!html_redraw_box_children(html, box, x_parent, y_parent, &r,
				scale, current_background_color, ctx))
			return false;
	}

	if ((box->flags & PLAY_BUTTON) && box->node != NULL &&
	    dom_html_element_get_tag_type(box->node, &media) == DOM_NO_ERR &&
	    media == DOM_HTML_ELEMENT_TYPE_AUDIO) {
		if (!html_redraw_audio(&html->unit_len_ctx, box,
				x + padding_left, y + padding_top,
				width, height, scale, ctx))
			return false;
	} else if ((box->flags & PLAY_BUTTON) &&
	    !html_redraw_play(x + padding_left, y + padding_top, width,
			height, scale, ctx))
		return false;

	if (rclipped)
		ctx->plot->rounded_clip(ctx, &r, NULL, false);

	if (box->type == BOX_BLOCK || box->type == BOX_INLINE_BLOCK ||
			box->type == BOX_TABLE_CELL || box->type == BOX_INLINE)
		if (ctx->plot->clip(ctx, clip) != NSERROR_OK)
			return false;

	/* list marker */
	if (box->list_marker) {
		if (!html_redraw_box(html, box->list_marker,
				x_parent + box->x -
				scrollbar_get_offset(box->scroll_x),
				y_parent + box->y -
				scrollbar_get_offset(box->scroll_y),
				clip, scale, current_background_color, ctx))
			return false;
	}

	/* scrollbars */
	if (((box->style && box->type != BOX_BR &&
	      box->type != BOX_TABLE && box->type != BOX_INLINE &&
	      (box->gadget == NULL || box->gadget->type != GADGET_TEXTAREA) &&
	      (overflow_x == CSS_OVERFLOW_SCROLL ||
	       overflow_x == CSS_OVERFLOW_AUTO ||
	       overflow_y == CSS_OVERFLOW_SCROLL ||
	       overflow_y == CSS_OVERFLOW_AUTO)) ||
	     (box->object && content_get_type(box->object) ==
	      CONTENT_HTML)) && box->parent != NULL) {
		nserror res;
		bool has_x_scroll = (overflow_x == CSS_OVERFLOW_SCROLL);
		bool has_y_scroll = (overflow_y == CSS_OVERFLOW_SCROLL);

		has_x_scroll |= (overflow_x == CSS_OVERFLOW_AUTO) &&
				box_hscrollbar_present(box);
		has_y_scroll |= (overflow_y == CSS_OVERFLOW_AUTO) &&
				box_vscrollbar_present(box);

		res = box_handle_scrollbars((struct content *)html,
					    box, has_x_scroll, has_y_scroll);
		if (res != NSERROR_OK) {
			NSLOG(netsurf, INFO, "%s", messages_get_errorcode(res));
			return false;
		}

		/* (with scrollbar-width: none it scrolls, and shows no bars) */
		if (box->scroll_x != NULL && box_shows_scrollbars(box))
			scrollbar_redraw(box->scroll_x,
					x_parent + box->x,
					y_parent + box->y + box->padding[TOP] +
					box->height + box->padding[BOTTOM] -
					SCROLLBAR_WIDTH, clip, scale, ctx);
		if (box->scroll_y != NULL && box_shows_scrollbars(box))
			scrollbar_redraw(box->scroll_y,
					x_parent + box->x + box->padding[LEFT] +
					box->width + box->padding[RIGHT] -
					SCROLLBAR_WIDTH,
					y_parent + box->y, clip, scale, ctx);
	}

	if (box->type == BOX_BLOCK || box->type == BOX_INLINE_BLOCK ||
	    box->type == BOX_TABLE_CELL || box->type == BOX_INLINE) {
		if (ctx->plot->clip(ctx, clip) != NSERROR_OK)
			return false;
	}

	return ((!plot->group_end) || (ctx->plot->group_end(ctx) == NSERROR_OK));
}

/**
 * Draw a CONTENT_HTML using the current set of plotters (plot).
 *
 * \param  c	 content of type CONTENT_HTML
 * \param  data	 redraw data for this content redraw
 * \param  clip	 current clip region
 * \param  ctx	 current redraw context
 * \return true if successful, false otherwise
 *
 * x, y, clip_[xy][01] are in target coordinates.
 */

bool html_redraw(struct content *c, struct content_redraw_data *data,
		const struct rect *clip, const struct redraw_context *ctx)
{
	html_content *html = (html_content *) c;
	struct box *box;
	bool result = true;
	bool select, select_only;
	plot_style_t pstyle_fill_bg = {
		.fill_type = PLOT_OP_TYPE_SOLID,
		.fill_colour = data->background_colour,
	};

	box = html->layout;
	assert(box);

	/* The select menu needs special treating because, when opened, it
	 * reaches beyond its layout box.
	 */
	select = false;
	select_only = false;
	if (ctx->interactive && html->visible_select_menu != NULL) {
		struct form_control *control = html->visible_select_menu;
		select = true;
		/* check if the redraw rectangle is completely inside of the
		   select menu */
		select_only = form_clip_inside_select_menu(control,
				data->scale, clip);
	}

	if (!select_only) {
		/* clear to background colour */
		result = (ctx->plot->clip(ctx, clip) == NSERROR_OK);

		if (html->background_colour != NS_TRANSPARENT)
			pstyle_fill_bg.fill_colour = html->background_colour;

		/* a page embedded by <object> with no background of its own
		 * is transparent: the embedding page shows through */
		/* the canvas under a top-level page is opaque white: a
		 * partly transparent page background is blended onto it,
		 * not onto what was on screen before */
		if (html->page == NULL &&
				(pstyle_fill_bg.fill_colour >> 24) != 0) {
			plot_style_t base = {
				.fill_type = PLOT_OP_TYPE_SOLID,
				.fill_colour = 0xFFFFFF,
			};
			result &= (ctx->plot->rectangle(ctx, &base,
					clip) == NSERROR_OK);
		}
		if (html->page == NULL ||
				html->background_colour != NS_TRANSPARENT)
			result &= (ctx->plot->rectangle(ctx, &pstyle_fill_bg,
					clip) == NSERROR_OK);

		{
			static int depth;
			int sox = html_fixed_ox, soy = html_fixed_oy;
			if (depth++ == 0)
				html_redraw_frame++;
			html_fixed_ox = data->x;
			html_fixed_oy = data->y;
			result &= html_redraw_box(html, box, data->x, data->y, clip,
					data->scale, pstyle_fill_bg.fill_colour, ctx);
			html_fixed_ox = sox;
			html_fixed_oy = soy;
			depth--;
			if (depth == 0 && ctx->plot->rounded_clip != NULL)
				ctx->plot->rounded_clip(ctx, NULL, NULL,
						false);
		}
	}

	if (select) {
		int menu_x, menu_y;
		box = html->visible_select_menu->box;
		box_coords(box, &menu_x, &menu_y);

		menu_x -= box->border[LEFT].width;
		menu_y += box->height + box->border[BOTTOM].width +
				box->padding[BOTTOM] + box->padding[TOP];
		result &= form_redraw_select_menu(html->visible_select_menu,
				data->x + menu_x, data->y + menu_y,
				data->scale, clip, ctx);
	}

	return result;

}
