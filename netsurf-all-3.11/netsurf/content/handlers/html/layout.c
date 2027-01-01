/*
 * Copyright 2005 Richard Wilson <info@tinct.net>
 * Copyright 2006 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2008 Michael Drake <tlsa@netsurf-browser.org>
 * Copyright 2003 Phil Mellor <monkeyson@users.sourceforge.net>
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
 * HTML layout implementation.
 *
 * Layout is carried out in two stages:
 *
 * 1. + calculation of minimum / maximum box widths, and
 *    + determination of whether block level boxes will have >zero height
 *
 * 2. + layout (position and dimensions)
 *
 * In most cases the functions for the two stages are a corresponding pair
 * layout_minmax_X() and layout_X().
 */

#include <assert.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <dom/dom.h>

#include "utils/log.h"
#include "utils/webos_busy.h"
#include "utils/talloc.h"
#include "utils/utils.h"
#include "utils/utf8.h"
#include "utils/nsoption.h"
#include "utils/corestrings.h"
#include "utils/nsurl.h"
#include "netsurf/inttypes.h"
#include "netsurf/content.h"
#include "netsurf/browser_window.h"
#include "netsurf/layout.h"
#include "content/content.h"
#include "content/content_protected.h"
#include "css/utils.h"
#include "desktop/scrollbar.h"
#include "desktop/textarea.h"

#include "html/html.h"
#include "html/html_save.h"
#include "html/private.h"
#include "html/box.h"
#include "html/box_inspect.h"
#include "html/font.h"
#include "html/form_internal.h"
#include "html/layout.h"
#include "html/layout_internal.h"
#include "html/table.h"

/** Array of per-side access functions for computed style margins. */
const css_len_func margin_funcs[4] = {
	[TOP]    = css_computed_margin_top,
	[RIGHT]  = css_computed_margin_right,
	[BOTTOM] = css_computed_margin_bottom,
	[LEFT]   = css_computed_margin_left,
};

/** Array of per-side access functions for computed style paddings. */
const css_len_func padding_funcs[4] = {
	[TOP]    = css_computed_padding_top,
	[RIGHT]  = css_computed_padding_right,
	[BOTTOM] = css_computed_padding_bottom,
	[LEFT]   = css_computed_padding_left,
};

/** Array of per-side access functions for computed style border_widths. */
const css_len_func border_width_funcs[4] = {
	[TOP]    = css_computed_border_top_width,
	[RIGHT]  = css_computed_border_right_width,
	[BOTTOM] = css_computed_border_bottom_width,
	[LEFT]   = css_computed_border_left_width,
};

/** Array of per-side access functions for computed style border styles. */
const css_border_style_func border_style_funcs[4] = {
	[TOP]    = css_computed_border_top_style,
	[RIGHT]  = css_computed_border_right_style,
	[BOTTOM] = css_computed_border_bottom_style,
	[LEFT]   = css_computed_border_left_style,
};

/** Array of per-side access functions for computed style border colors. */
const css_border_color_func border_color_funcs[4] = {
	[TOP]    = css_computed_border_top_color,
	[RIGHT]  = css_computed_border_right_color,
	[BOTTOM] = css_computed_border_bottom_color,
	[LEFT]   = css_computed_border_left_color,
};

static bool layout_replaced_is_compressible(struct box *b);



/* forward declaration to break cycles */
static void layout_minmax_block(
		struct box *block,
		const struct gui_layout_table *font_func,
		const html_content *content);
static bool layout_is_multicol(const struct box *box);
static bool layout_flow_root(const struct box *box);

/**
 * The natural size of a replaced box: its image's or its canvas's.
 *
 * \param  box  box, with an object or not
 * \param  w    updated to its natural width
 * \param  h    updated to its natural height
 * \param  ratio_only  updated: only their ratio counts
 * \return false when it has none (not replaced, or an HTML object)
 */
static bool layout_natural_size(const struct box *box, int *w, int *h,
		bool *ratio_only)
{
	dom_html_element_type type;
	int *const out[2] = { w, h };

	*ratio_only = false;
	if (box->object != NULL) {
		*w = content_get_width(box->object);
		*h = content_get_height(box->object);
		*ratio_only = content_is_ratio_only(box->object);
		return true;
	}
	if (box->flags & IFRAME) {
		*w = 300;
		*h = 150;
		return true;
	}
	if ((box->flags & REPLACE_DIM) == 0 || box->node == NULL ||
	    dom_html_element_get_tag_type(box->node, &type) != DOM_NO_ERR ||
	    (type != DOM_HTML_ELEMENT_TYPE_CANVAS &&
	     type != DOM_HTML_ELEMENT_TYPE_AUDIO &&
	     type != DOM_HTML_ELEMENT_TYPE_VIDEO))
		return false;
	if (type == DOM_HTML_ELEMENT_TYPE_AUDIO) {
		*w = 300;
		*h = 54;
		return true;
	}
	*w = 300;
	*h = 150;
	if (type == DOM_HTML_ELEMENT_TYPE_VIDEO &&
	    (box->flags & PLAY_BUTTON)) {
		/* not known before it plays: the usual shape */
		*w = 640;
		*h = 360;
		return true;
	}
	for (int i = 0; i < 2; i++) {
		dom_string *k = i == 0 ? corestring_dom_width :
				corestring_dom_height, *v = NULL;
		if (dom_element_get_attribute(box->node, k, &v) ==
				DOM_NO_ERR && v != NULL) {
			char *end;
			long n = strtol(dom_string_data(v), &end, 10);
			if (end != dom_string_data(v) && n >= 0 && n < 32768)
				*out[i] = n;
			dom_string_unref(v);
		}
	}
	return true;
}

/* exported interface documented in html/layout_internal.h */
bool layout_replaced_ratio(const struct box *box, int *rw, int *rh)
{
	css_fixed ratio = 0;
	bool only;

	if (!layout_natural_size(box, rw, rh, &only))
		return false;
	if (box->object == NULL && (box->flags & IFRAME))
		*rw = *rh = 0;	/* (a size but no ratio) */
	if (box->style != NULL && css_computed_aspect_ratio(box->style,
			&ratio) == CSS_ASPECT_RATIO_SET && ratio > 0 &&
	    ((ratio & 1) == 0 || *rw <= 0 || *rh <= 0)) {
		/* (odd: "auto" was given too, the natural ratio wins) */
		*rw = ratio;
		*rh = INTTOFIX(1);
	}
	return *rw > 0 && *rh > 0;
}

/* exported interface documented in html/layout_internal.h */
int layout_keyword_width(const css_unit_ctx *ctx, const struct box *box,
		int available_width, int keyword, bool use_min)
{
	int fixed = 0, w;
	float frac = 0;

	/* min/max widths include margins (layout_minmax_block) */
	calculate_mbp_width(ctx, box->style, LEFT, true, true, true,
			&fixed, &frac);
	calculate_mbp_width(ctx, box->style, RIGHT, true, true, true,
			&fixed, &frac);
	if (keyword == CSS_SIZE_STRETCH)
		w = available_width - (int) (frac * available_width);
	else if (box->max_width == UNKNOWN_MAX_WIDTH)
		return AUTO;
	else
		w = use_min ? box->min_width : box->max_width;
	/* what fits, as a minimum: the room there is, if the contents want
	 * that much */
	if (use_min && keyword == CSS_SIZE_FIT_CONTENT)
		w = max(w, min(box->max_width, available_width));
	w -= fixed;
	return w < 0 ? 0 : w;
}

/** a * n / d, rounded */
static int layout_scale(int a, int n, int d)
{
	return (int) (((long long) a * n + d / 2) / d);
}

/* exported interface documented in html/layout_internal.h */
void
layout_get_object_dimensions(struct box *box, int available_width,
			     int *width, int *height,
			     int min_width, int max_width,
			     int min_height, int max_height)
{
	int iw = 0, ih = 0, rw = 0, rh = 0, w, h;
	int pw = 0, ph = 0;	/* padding and border the ratio includes */
	bool ratio_only = false, ratio;
	css_fixed ar = 0;

	assert(width != NULL && height != NULL);

	if (min_width < 0)
		min_width = 0;
	if (min_height < 0)
		min_height = 0;
	if (max_width < 0)
		max_width = INT_MAX;
	if (max_height < 0)
		max_height = INT_MAX;
	if (max_width < min_width)
		max_width = min_width;
	if (max_height < min_height)
		max_height = min_height;

	if (*width != AUTO && *height != AUTO) {
		*width = max(min(*width, max_width), min_width);
		*height = max(min(*height, max_height), min_height);
		return;
	}
	if (!layout_natural_size(box, &iw, &ih, &ratio_only))
		return;
	ratio = layout_replaced_ratio(box, &rw, &rh);
	if (box->style != NULL && css_computed_box_sizing(box->style) ==
			CSS_BOX_SIZING_BORDER_BOX &&
	    css_computed_aspect_ratio(box->style, &ar) ==
			CSS_ASPECT_RATIO_SET && (ar & 1) == 0) {
		/* a ratio the page gives is that of the box it sizes */
		pw = box->padding[LEFT] + box->padding[RIGHT] +
				box->border[LEFT].width +
				box->border[RIGHT].width;
		ph = box->padding[TOP] + box->padding[BOTTOM] +
				box->border[TOP].width +
				box->border[BOTTOM].width;
	}
#define W_OF(h) max(layout_scale((h) + ph, rw, rh) - pw, 0)
#define H_OF(w) max(layout_scale((w) + pw, rh, rw) - ph, 0)

	if (*height != AUTO) {
		/* the width follows from the height */
		h = max(min(*height, max_height), min_height);
		w = ratio ? W_OF(h) : iw;
		w = max(min(w, max_width), min_width);
	} else if (*width != AUTO) {
		/* the height follows from the width */
		w = max(min(*width, max_width), min_width);
		h = ratio ? H_OF(w) : ih;
		h = max(min(h, max_height), min_height);
	} else {
		w = iw;
		h = ih;
		/* a ratio but no size (an <svg> with a viewBox): as wide as
		 * there is room, so nothing where a box shrinks to fit */
		if (ratio_only)
			w = available_width > 0 ? available_width : 0;
		if (ratio && ratio_only && w == 0)
			w = min(max(min_width, min_height > 0 ?
					W_OF(min_height) : 0), max_width);
		if (ratio)
			h = H_OF(w);
		if (!ratio || w <= 0 || h <= 0) {
			w = max(min(w, max_width), min_width);
			h = max(min(h, max_height), min_height);
		} else if (w > max_width && h > max_height) {
			/* the table of CSS 2.1 10.4 */
			if ((long long) max_width * h <=
					(long long) max_height * w) {
				w = max_width;
				h = max(min_height, H_OF(w));
			} else {
				h = max_height;
				w = max(min_width, W_OF(h));
			}
		} else if (w < min_width && h < min_height) {
			if ((long long) min_width * h <=
					(long long) min_height * w) {
				h = min_height;
				w = min(max_width, W_OF(h));
			} else {
				w = min_width;
				h = min(max_height, H_OF(w));
			}
		} else if (w < min_width) {
			w = min_width;
			h = min(max_height, H_OF(w));
		} else if (w > max_width) {
			w = max_width;
			h = max(min_height, H_OF(w));
		} else if (h > max_height) {
			h = max_height;
			w = max(min_width, W_OF(h));
		} else if (h < min_height) {
			h = min_height;
			w = min(max_width, W_OF(h));
		}
	}
	*width = w;
	*height = h;
#undef W_OF
#undef H_OF
}


/**
 * Calculate the text-indent length.
 *
 * \param  style  style of block
 * \param  width  width of containing block
 * \return  length of indent
 */
static int layout_text_indent(
		const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style, int width)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	css_computed_text_indent(style, &value, &unit);

	if (unit == CSS_UNIT_PCT) {
		return FPCT_OF_INT_TOINT(value, width);
	} else {
		return FIXTOINT(css_unit_len2device_px(style, unit_len_ctx,
				value, unit));
	}
}


/**
 * Calculate minimum and maximum width of a table.
 *
 * \param table box of type TABLE
 * \param font_func Font functions
 * \param content  The HTML content we are laying out.
 * \post  table->min_width and table->max_width filled in,
 *        0 <= table->min_width <= table->max_width
 */
/**
 * The width an auto width table wants so its percentage columns get their
 * share (CSS 2.1 17.5.2.2, as browsers do it): a column of p% holding
 * content of max width m needs a table of m * 100 / p, and the other
 * columns need theirs to be the rest.  0 when there are no such columns.
 */
static int table_percent_max(const struct column *col, unsigned columns)
{
	int need = 0, other = 0, pct = 0;
	unsigned i;

	for (i = 0; i != columns; i++) {
		if (col[i].positioned)
			continue;
		if (col[i].type == COLUMN_WIDTH_PERCENT && col[i].width > 0) {
			int w = col[i].max * 100 / col[i].width;
			pct += col[i].width;
			if (need < w)
				need = w;
		} else {
			other += col[i].max;
		}
	}
	if (pct == 0)
		return 0;
	if (pct < 100) {
		int w = other * 100 / (100 - pct);
		if (need < w)
			need = w;
	}
	/* as WebKit, keep it finite */
	if (need > 1000000)
		need = 1000000;
	return need;
}

static void layout_minmax_table(struct box *table,
		const struct gui_layout_table *font_func,
		const html_content *content)
{
	unsigned int i, j;
	int border_spacing_h = 0;
	int table_min = 0, table_max = 0;
	int extra_fixed = 0;
	float extra_frac = 0;
	struct column *col;
	struct box *row_group, *row, *cell;
	enum css_width_e wtype;
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	bool fixed_layout;

	/* check if the widths have already been calculated */
	if (table->max_width != UNKNOWN_MAX_WIDTH)
		return;

	if (table_calculate_column_types(&content->unit_len_ctx, table) == false) {
		NSLOG(netsurf, ERROR,
				"Could not establish table column types.");
		return;
	}
	col = table->col;

	/* table-layout: fixed (with a width) sizes columns from the table's
	 * width, not from what the cells hold: cell content must not force
	 * such a table wider than its container */
	{
		css_fixed fv;
		css_unit fu;
		fixed_layout = css_computed_table_layout(table->style) ==
				CSS_TABLE_LAYOUT_FIXED &&
				css_computed_width(table->style, &fv, &fu) ==
				CSS_WIDTH_SET;
	}

	/* start with 0 except for fixed-width columns */
	for (i = 0; i != table->columns; i++) {
		if (col[i].type == COLUMN_WIDTH_FIXED)
			col[i].min = col[i].max = col[i].width;
		else
			col[i].min = col[i].max = 0;
	}

	/* border-spacing is used in the separated borders model */
	if (css_computed_border_collapse(table->style) ==
			CSS_BORDER_COLLAPSE_SEPARATE) {
		css_fixed h = 0, v = 0;
		css_unit hu = CSS_UNIT_PX, vu = CSS_UNIT_PX;

		css_computed_border_spacing(table->style, &h, &hu, &v, &vu);

		border_spacing_h = FIXTOINT(css_unit_len2device_px(
				table->style,
				&content->unit_len_ctx,
				h, hu));
	}

	/* 1st pass: consider cells with colspan 1 only */
	for (row_group = table->children; row_group; row_group =row_group->next)
	for (row = row_group->children; row; row = row->next)
	for (cell = row->children; cell; cell = cell->next) {
		assert(cell->type == BOX_TABLE_CELL);
		assert(cell->style);
		/** TODO: Handle colspan="0" correctly.
		 *        It's currently converted to 1 in box normaisation */
		assert(cell->columns != 0);

		if (cell->columns != 1)
			continue;

		layout_minmax_block(cell, font_func, content);
		if (lh__box_is_caption(cell))
			cell->max_width = cell->min_width; /* it wraps */
		i = cell->start_column;

		if (col[i].positioned)
			continue;

		/* update column min, max widths using cell widths */
		if (col[i].min < cell->min_width && !fixed_layout)
			col[i].min = cell->min_width;
		if (col[i].max < cell->max_width)
			col[i].max = cell->max_width;
	}

	/* 2nd pass: cells which span multiple columns */
	for (row_group = table->children; row_group; row_group =row_group->next)
	for (row = row_group->children; row; row = row->next)
	for (cell = row->children; cell; cell = cell->next) {
		unsigned int flexible_columns = 0;
		int min = 0, max = 0, fixed_width = 0, extra;

		if (cell->columns == 1)
			continue;

		layout_minmax_block(cell, font_func, content);
		if (lh__box_is_caption(cell))
			cell->max_width = cell->min_width; /* it wraps */
		i = cell->start_column;

		/* find min width so far of spanned columns, and count
		 * number of non-fixed spanned columns and total fixed width */
		for (j = 0; j != cell->columns; j++) {
			min += col[i + j].min;
			if (col[i + j].type == COLUMN_WIDTH_FIXED)
				fixed_width += col[i + j].width;
			else
				flexible_columns++;
		}
		min += (cell->columns - 1) * border_spacing_h;

		/* distribute extra min to spanned columns */
		if (min < cell->min_width && !fixed_layout) {
			if (flexible_columns == 0) {
				extra = 1 + (cell->min_width - min) /
						cell->columns;
				for (j = 0; j != cell->columns; j++) {
					col[i + j].min += extra;
					if (col[i + j].max < col[i + j].min)
						col[i + j].max = col[i + j].min;
				}
			} else {
				extra = 1 + (cell->min_width - min) /
						flexible_columns;
				for (j = 0; j != cell->columns; j++) {
					if (col[i + j].type !=
							COLUMN_WIDTH_FIXED) {
						col[i + j].min += extra;
						if (col[i + j].max <
								col[i + j].min)
							col[i + j].max =
								col[i + j].min;
					}
				}
			}
		}

		/* find max width so far of spanned columns */
		for (j = 0; j != cell->columns; j++)
			max += col[i + j].max;
		max += (cell->columns - 1) * border_spacing_h;

		/* distribute extra max to spanned columns */
		if (max < cell->max_width && flexible_columns) {
			extra = 1 + (cell->max_width - max) / flexible_columns;
			for (j = 0; j != cell->columns; j++)
				if (col[i + j].type != COLUMN_WIDTH_FIXED)
					col[i + j].max += extra;
		}
	}

	for (i = 0; i != table->columns; i++) {
		if (col[i].max < col[i].min) {
			box_dump(stderr, table, 0, true);
			assert(0);
		}
		table_min += col[i].min;
		table_max += col[i].max;
	}
	{
		int pm = table_percent_max(col, table->columns);
		if (table_max < pm)
			table_max = pm;
	}

	/* fixed width takes priority, unless it is too narrow */
	wtype = css_computed_width(table->style, &value, &unit);
	if (wtype == CSS_WIDTH_SET && unit != CSS_UNIT_PCT) {
		int width = FIXTOINT(css_unit_len2device_px(
					table->style,
					&content->unit_len_ctx,
					value, unit));
		if (table_min < width)
			table_min = width;
		if (table_max < width)
			table_max = width;
	}

	/* add margins, border, padding to min, max widths */
	calculate_mbp_width(&content->unit_len_ctx,
			table->style, LEFT, true, true, true,
			&extra_fixed, &extra_frac);
	calculate_mbp_width(&content->unit_len_ctx,
			table->style, RIGHT, true, true, true,
			&extra_fixed, &extra_frac);
	if (extra_fixed < 0)
		extra_fixed = 0;
	if (extra_frac < 0)
		extra_frac = 0;
	if (1.0 <= extra_frac)
		extra_frac = 0.9;
	table->min_width = (table_min + extra_fixed) / (1.0 - extra_frac);
	table->max_width = (table_max + extra_fixed) / (1.0 - extra_frac);
	table->min_width += (table->columns + 1) * border_spacing_h;
	table->max_width += (table->columns + 1) * border_spacing_h;

	assert(0 <= table->min_width && table->min_width <= table->max_width);
}

/**
 * Helper to check if a box has percentage max width.
 *
 * \param[in]  b  Box to check.
 * \return true iff box has percnetage max width.
 */
static inline bool box_has_percentage_max_width(struct box *b)
{
	css_unit unit = CSS_UNIT_PX;
	enum css_max_width_e type;
	css_fixed value = 0;

	assert(b != NULL);

	type = css_computed_max_width(b->style, &value, &unit);
	return ((type == CSS_MAX_WIDTH_SET) && (unit == CSS_UNIT_PCT));
}

/**
 * Width of the collapsed space that follows an atomic inline (inline-block,
 * inline-flex, image, form control): measured in the font of the text it
 * belongs to, i.e. the containing block's (a parent with font-size: 0
 * makes it vanish, as authors rely on).  0 if no space follows.
 */
static int layout_atomic_space(const html_content *content, struct box *b)
{
	if (b->space == 0)
		return 0;
	if (b->space == UNKNOWN_WIDTH) {
		const css_computed_style *st = b->style;
		plot_font_style_t fs;
		if (b->parent != NULL && b->parent->parent != NULL &&
		    b->parent->parent->style != NULL)
			st = b->parent->parent->style;
		if (st == NULL)
			return 0;
		font_plot_style_from_css(&content->unit_len_ctx, st, &fs);
		if (fs.size <= 0) {
			b->space = 0;
			return 0;
		}
		content->font_func->width(&fs, " ", 1, &b->space);
	}
	return b->space;
}

/* Where text may be broken inside a word (overflow-wrap, word-break) */
enum text_break {
	TEXT_BREAK_NONE,	/* only at spaces */
	TEXT_BREAK_WORD,	/* words too long for a line of their own */
	TEXT_BREAK_ANYWHERE,	/* the same, and min-content knows it */
	TEXT_BREAK_ALL		/* between any two characters */
};

static enum text_break layout_text_break(const css_computed_style *style)
{
	uint8_t wb, ow;

	if (style == NULL)
		return TEXT_BREAK_NONE;
	wb = css_computed_word_break(style);
	if (wb == CSS_WORD_BREAK_BREAK_ALL)
		return TEXT_BREAK_ALL;
	ow = css_computed_overflow_wrap(style);
	if (wb == CSS_WORD_BREAK_BREAK_WORD || ow == CSS_OVERFLOW_WRAP_ANYWHERE)
		return TEXT_BREAK_ANYWHERE;
	if (ow == CSS_OVERFLOW_WRAP_BREAK_WORD)
		return TEXT_BREAK_WORD;
	return TEXT_BREAK_NONE;
}

/* Undo the breaks an earlier layout made inside words of this box: this
 * layout may have another width.  (Breaks at spaces need no undoing: the
 * pieces flow like words.) */
static void layout_text_box_rejoin(struct box *b)
{
	struct box *n;

	while ((n = b->next) != NULL && (n->flags & CLONE) &&
	       n->type == b->type && b->text != NULL && b->space == 0 &&
	       n->style == b->style && n->text == b->text + b->length) {
		b->length += n->length;
		b->space = n->space;
		b->width = UNKNOWN_WIDTH;
		b->flags &= ~MEASURED;
		b->next = n->next;
		if (n->next != NULL)
			n->next->prev = b;
		else
			b->parent->last = b;
		/* n stays allocated until the box tree goes: others may
		 * still point at it */
	}
}

/** Take padding and border off a specified height, if it includes them */
static int layout_content_height(const css_unit_ctx *ctx,
		const css_computed_style *style, int height)
{
	int fixed = 0;
	float frac = 0;

	if (css_computed_box_sizing(style) != CSS_BOX_SIZING_BORDER_BOX)
		return height;
	calculate_mbp_width(ctx, style, TOP, false, true, true, &fixed, &frac);
	calculate_mbp_width(ctx, style, BOTTOM, false, true, true,
			&fixed, &frac);
	return height > fixed ? height - fixed : 0;
}

/**
 * The content height a block's own style gives it before layout, or AUTO.
 * Percentages are followed up to a containing block that has one (CSS 2.1
 * 10.5), or to the viewport.
 */
static int layout_style_height(const css_unit_ctx *ctx,
		const struct box *block, int depth)
{
	css_fixed value = 0, ratio = 0;
	css_unit unit = CSS_UNIT_PX;
	const struct box *cb;
	int height;

	if (block->style == NULL || depth > 12)
		return AUTO;
	if (css_computed_height(block->style, &value, &unit) !=
			CSS_HEIGHT_SET) {
		/* a stretched item of a row with a height has that height */
		cb = block->parent;
		if (cb != NULL && cb->style != NULL &&
		    (cb->type == BOX_FLEX || cb->type == BOX_INLINE_FLEX) &&
		    !layout_box_is_grid(cb) &&
		    lh__flex_main_is_horizontal(cb) &&
		    css_computed_flex_wrap(cb->style) ==
				CSS_FLEX_WRAP_NOWRAP &&
		    lh__box_align_self(cb, block) == CSS_ALIGN_SELF_STRETCH &&
		    !lh__box_is_absolute(block)) {
			height = layout_style_height(ctx, cb, depth + 1);
			if (height != AUTO) {
				int fixed = 0;
				float frac = 0;
				calculate_mbp_width(ctx, block->style, TOP,
						true, true, true, &fixed,
						&frac);
				calculate_mbp_width(ctx, block->style, BOTTOM,
						true, true, true, &fixed,
						&frac);
				return height > fixed ? height - fixed : 0;
			}
		}
		/* the height may follow from the width */
		if (css_computed_aspect_ratio(block->style, &ratio) !=
					CSS_ASPECT_RATIO_SET ||
				css_computed_width(block->style, &value,
					&unit) != CSS_WIDTH_SET ||
				unit == CSS_UNIT_PCT)
			return AUTO;
		return layout_aspect_height(block,
				FIXTOINT(css_unit_len2device_px(block->style,
						ctx, value, unit)));
	}
	if (unit != CSS_UNIT_PCT)
		return layout_content_height(ctx, block->style,
				FIXTOINT(css_unit_len2device_px(block->style,
						ctx, value, unit)));

	cb = block->parent;
	while (cb != NULL && (cb->type == BOX_INLINE_CONTAINER ||
			cb->type == BOX_FLOAT_LEFT ||
			cb->type == BOX_FLOAT_RIGHT))
		cb = cb->parent;
	if (cb != NULL)
		height = layout_style_height(ctx, cb, depth + 1);
	else
		height = FIXTOINT(css_unit_css2device_px(ctx->viewport_height,
				ctx->device_dpi));
	if (height == AUTO)
		return AUTO;
	return layout_content_height(ctx, block->style,
			lh__pct(ctx, block->style, value, height, true));
}

/**
 * The content height a replaced inline's width follows from while its
 * container's width is worked out, or AUTO.  A percentage counts when the
 * containing block has a height of its own (CSS 2.1 10.5).
 */
static int layout_replaced_minmax_height(const css_unit_ctx *ctx,
		const struct box *b, const struct box *block)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	int height;

	if (css_computed_height(b->style, &value, &unit) != CSS_HEIGHT_SET)
		return AUTO;
	if (unit == CSS_UNIT_PCT) {
		height = layout_style_height(ctx, block, 0);
		if (height == AUTO)
			return AUTO;
		height = lh__pct(ctx, b->style, value, height, true);
	} else {
		height = FIXTOINT(css_unit_len2device_px(b->style, ctx,
				value, unit));
	}
	return layout_content_height(ctx, b->style, height);
}

/**
 * The min/max-width and -height of a replaced box while its container's
 * width is worked out: lengths, and percentages of a height known by then.
 */
static void layout_replaced_limits(const css_unit_ctx *ctx,
		const struct box *b, int *min_width, int *max_width,
		int *min_height, int *max_height, const struct box *block)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	layout_find_dimensions(ctx, 0, -1, b, b->style, NULL, NULL,
			max_width, min_width, max_height, min_height,
			NULL, NULL, NULL);
	if (css_computed_max_width(b->style, &value, &unit) ==
			CSS_MAX_WIDTH_SET && unit == CSS_UNIT_PCT)
		*max_width = -1;
	if (css_computed_max_height(b->style, &value, &unit) ==
			CSS_MAX_HEIGHT_SET && unit == CSS_UNIT_PCT) {
		int h = layout_style_height(ctx, block, 0);
		*max_height = h == AUTO ? -1 : layout_content_height(ctx,
				b->style, lh__pct(ctx, b->style, value, h,
						true));
	}
}

/**
 * Calculate minimum and maximum width of a line.
 *
 * \param first       a box in an inline container
 * \param line_min    updated to minimum width of line starting at first
 * \param line_max    updated to maximum width of line starting at first
 * \param first_line  true iff this is the first line in the inline container
 * \param line_has_height  updated to true or false, depending on line
 * \param font_func Font functions.
 * \return  first box in next line, or 0 if no more lines
 * \post  0 <= *line_min <= *line_max
 */
static struct box *
layout_minmax_line(struct box *first,
		   int *line_min,
		   int *line_max,
		   bool first_line,
		   bool *line_has_height,
		   const struct gui_layout_table *font_func,
		   const html_content *content)
{
	int min = 0, max = 0, width, height, fixed;
	float frac;
	size_t i, j;
	struct box *b;
	struct box *block;
	plot_font_style_t fstyle;
	bool no_wrap;

	assert(first->parent);
	assert(first->parent->parent);
	assert(first->parent->parent->style);

	block = first->parent->parent;
	no_wrap = (css_computed_white_space(block->style) ==
			CSS_WHITE_SPACE_NOWRAP ||
			css_computed_white_space(block->style) ==
			CSS_WHITE_SPACE_PRE);

	*line_has_height = false;

	/* corresponds to the pass 1 loop in layout_line() */
	for (b = first; b; b = b->next) {
		enum css_width_e wtype;
		enum css_box_sizing_e bs;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		assert(lh__box_is_inline_content(b));

		NSLOG(layout, DEBUG, "%p: min %i, max %i", b, min, max);

		if (b->type == BOX_BR) {
			b = b->next;
			break;
		}

		if (lh__box_is_float_box(b)) {
			assert(b->children);
			if (b->children->type == BOX_TABLE)
				layout_minmax_table(b->children, font_func,
						content);
			else
				layout_minmax_block(b->children, font_func,
						content);
			b->min_width = b->children->min_width;
			b->max_width = b->children->max_width;
			if (min < b->min_width)
				min = b->min_width;
			max += b->max_width;
			continue;
		}

		if (b->type == BOX_INLINE_BLOCK || b->type == BOX_INLINE_FLEX) {
			layout_minmax_block(b, font_func, content);
			if (lh__box_is_absolute(b))
				continue;	/* takes no room */
			if (min < b->min_width)
				min = b->min_width;
			max += b->max_width;
			if (b->next)
				max += layout_atomic_space(content, b);

			/* (an empty one too makes a line: CSS 2.1 9.4.2) */
			*line_has_height = true;
			continue;
		}

		assert(b->style);
		font_plot_style_from_css(&content->unit_len_ctx, b->style, &fstyle);

		if (b->type == BOX_INLINE && !b->object &&
				!(b->flags & REPLACE_DIM) &&
				!(b->flags & IFRAME)) {
			fixed = frac = 0;
			calculate_mbp_width(&content->unit_len_ctx,
					b->style, LEFT, true, true, true,
					&fixed, &frac);
			if (!b->inline_end)
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, RIGHT,
						true, true, true,
						&fixed, &frac);
			if (0 < fixed)
				max += fixed;
			*line_has_height = true;
			/* \todo  update min width, consider fractional extra */
		} else if (b->type == BOX_INLINE_END) {
			fixed = frac = 0;
			calculate_mbp_width(&content->unit_len_ctx,
					b->inline_end->style, RIGHT,
					true, true, true,
					&fixed, &frac);
			if (0 < fixed)
				max += fixed;

			if (b->next) {
				if (b->space == UNKNOWN_WIDTH) {
					font_func->width(&fstyle, " ", 1,
							 &b->space);
				}
				max += b->space;
			}

			*line_has_height = true;
			continue;
		}

		if (lh__box_is_replace(b) == false) {
			/* inline non-replaced, 10.3.1 and 10.6.1 */
			bool no_wrap_box;
			if (!b->text)
				continue;
			layout_text_box_rejoin(b);

			no_wrap_box = (css_computed_white_space(b->style) ==
					CSS_WHITE_SPACE_NOWRAP ||
					css_computed_white_space(b->style) ==
					CSS_WHITE_SPACE_PRE);

			if (b->width == UNKNOWN_WIDTH) {
				/** \todo handle errors */

				/* If it's a select element, we must use the
				 * width of the widest option text */
				if (b->parent->parent->gadget &&
						b->parent->parent->gadget->type
						== GADGET_SELECT) {
					int opt_maxwidth = 0;
					struct form_option *o;

					for (o = b->parent->parent->gadget->
							data.select.items; o;
							o = o->next) {
						int opt_width;
						font_func->width(&fstyle,
								o->text,
								strlen(o->text),
								&opt_width);

						if (opt_maxwidth < opt_width)
							opt_maxwidth =opt_width;
					}

					b->width = opt_maxwidth;
					if (nsoption_bool(core_select_menu))
						b->width += SCROLLBAR_WIDTH;

				} else {
					font_func->width(&fstyle, b->text,
						b->length, &b->width);
					b->flags |= MEASURED;
				}
			}
			max += b->width;
			if (b->next) {
				if (b->space == UNKNOWN_WIDTH) {
					font_func->width(&fstyle, " ", 1,
							 &b->space);
				}
				max += b->space;
			}

			if (no_wrap) {
				/* Don't wrap due to block style,
				 * so min is the same as max */
				min = max;

			} else if (no_wrap_box) {
				/* This inline box can't be wrapped,
				 * for min, consider box's width */
				if (min < b->width)
					min = b->width;

			} else if (b->parent->flags & NEED_MIN) {
				/* If we care what the minimum width is,
				 * calculate it.  (It's only needed if we're
				 * shrinking-to-fit.) */
				/* min = widest single word, or character
				 * if words may be broken */
				if (layout_text_break(b->style) >=
						TEXT_BREAK_ANYWHERE) {
					for (i = 0; i < b->length; i = j) {
						j = utf8_next(b->text,
							b->length, i);
						font_func->width(&fstyle,
							b->text + i, j - i,
							&width);
						if (min < width)
							min = width;
					}
					*line_has_height = true;
					continue;
				}
				i = 0;
				do {
					for (j = i; j != b->length &&
							b->text[j] != ' '; j++)
						;
					font_func->width(&fstyle, b->text + i,
							 j - i, &width);
					if (min < width)
						min = width;
					i = j + 1;
				} while (j != b->length);
			}

			*line_has_height = true;

			continue;
		}

		/* inline replaced, 10.3.2 and 10.6.2 */
		assert(b->style);

		/* calculate box width */
		wtype = css_computed_width(b->style, &value, &unit);
		bs = wtype == CSS_WIDTH_SET && unit != CSS_UNIT_PCT ?
				css_computed_box_sizing(b->style) :
				CSS_BOX_SIZING_CONTENT_BOX;
		if (wtype == CSS_WIDTH_SET) {
			if (unit == CSS_UNIT_PCT) {
				width = AUTO;
			} else {
				width = FIXTOINT(css_unit_len2device_px(
						b->style,
						&content->unit_len_ctx,
						value, unit));

				if (bs == CSS_BOX_SIZING_BORDER_BOX) {
					fixed = frac = 0;
					calculate_mbp_width(&content->unit_len_ctx,
							b->style, LEFT,
							false, true, true,
							&fixed, &frac);
					calculate_mbp_width(&content->unit_len_ctx,
							b->style, RIGHT,
							false, true, true,
							&fixed, &frac);
					if (width < fixed) {
						width = fixed;
					}
				}
				if (width < 0)
					width = 0;
			}
		} else {
			width = AUTO;
		}

		/* height, of the content */
		height = layout_replaced_minmax_height(&content->unit_len_ctx,
				b, block);

		if (b->object || (b->flags & REPLACE_DIM)) {
			int temp_height = height;
			int minw, maxw, minh, maxh;
			layout_replaced_limits(&content->unit_len_ctx, b,
					&minw, &maxw, &minh, &maxh, block);
			if (bs == CSS_BOX_SIZING_BORDER_BOX && width != AUTO)
				width -= fixed;
			/* (one with a ratio but no size: nothing, but the 300
			 * of every replaced element if the page gives it a
			 * percentage of a width not known yet) */
			layout_get_object_dimensions(b,
					wtype == CSS_WIDTH_SET &&
					unit == CSS_UNIT_PCT ? 300 : 0,
					&width, &temp_height,
					minw, maxw, minh, maxh);
			if (bs == CSS_BOX_SIZING_BORDER_BOX && width != AUTO)
				width += fixed;
			if (width == AUTO)
				width = 0;

			fixed = frac = 0;
			if (bs == CSS_BOX_SIZING_BORDER_BOX) {
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, LEFT,
						true, false, false,
						&fixed, &frac);
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, RIGHT,
						true, false, false,
						&fixed, &frac);
			} else {
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, LEFT,
						true, true, true,
						&fixed, &frac);
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, RIGHT,
						true, true, true,
						&fixed, &frac);
			}
			if (0 < width + fixed)
				width += fixed;
		} else if (b->flags & IFRAME) {
			/* TODO: handle percentage widths properly */
			if (width == AUTO)
				width = 400;

			fixed = frac = 0;
			if (bs == CSS_BOX_SIZING_BORDER_BOX) {
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, LEFT,
						true, false, false,
						&fixed, &frac);
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, RIGHT,
						true, false, false,
						&fixed, &frac);
			} else {
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, LEFT,
						true, true, true,
						&fixed, &frac);
				calculate_mbp_width(&content->unit_len_ctx,
						b->style, RIGHT,
						true, true, true,
						&fixed, &frac);
			}

			if (0 < width + fixed)
				width += fixed;

		} else {
			/* form control with no object */
			if (width == AUTO)
				width = FIXTOINT(css_unit_len2device_px(
						b->style,
						&content->unit_len_ctx,
						INTTOFIX(1), CSS_UNIT_EM));
		}

		if (min < width && !layout_replaced_is_compressible(b))
			min = width;
		if (width > 0)
			max += width;
		if (b->next)
			max += layout_atomic_space(content, b);

		*line_has_height = true;
	}

	if (first_line) {
		/* todo: handle percentage values properly */
		/* todo: handle text-indent interaction with floats */
		int text_indent = layout_text_indent(&content->unit_len_ctx,
				first->parent->parent->style, 100);
		min = (min + text_indent < 0) ? 0 : min + text_indent;
		max = (max + text_indent < 0) ? 0 : max + text_indent;
	}

	*line_min = min;
	*line_max = max;

	NSLOG(layout, DEBUG,  "line_min %i, line_max %i", min, max);

	assert(b != first);
	assert(0 <= *line_min);
	assert(*line_min <= *line_max);
	return b;
}


/**
 * Calculate minimum and maximum width of an inline container.
 *
 * \param inline_container  box of type INLINE_CONTAINER
 * \param[out] has_height set to true if container has height
 * \param font_func Font functions.
 * \post  inline_container->min_width and inline_container->max_width filled in,
 *        0 <= inline_container->min_width <= inline_container->max_width
 */
static void
layout_minmax_inline_container(struct box *inline_container,
			       bool *has_height,
			       const struct gui_layout_table *font_func,
			       const html_content *content)
{
	struct box *child;
	int line_min = 0, line_max = 0;
	int min = 0, max = 0;
	bool first_line = true;
	bool line_has_height;

	assert(inline_container->type == BOX_INLINE_CONTAINER);

	/* check if the widths have already been calculated */
	if (inline_container->max_width != UNKNOWN_MAX_WIDTH)
		return;

	*has_height = false;

	for (child = inline_container->children; child; ) {
		child = layout_minmax_line(child, &line_min, &line_max,
				first_line, &line_has_height, font_func,
				content);
		if (min < line_min)
			min = line_min;
		if (max < line_max)
			max = line_max;
		first_line = false;
		*has_height |= line_has_height;
	}

	inline_container->min_width = min;
	inline_container->max_width = max;

	assert(0 <= inline_container->min_width &&
			inline_container->min_width <=
			inline_container->max_width);
}

/**
 * Calculate minimum and maximum width of a block.
 *
 * \param block  box of type BLOCK, INLINE_BLOCK, or TABLE_CELL
 * \param font_func font functions
 * \param content The HTML content being layed out.
 * \post  block->min_width and block->max_width filled in,
 *        0 <= block->min_width <= block->max_width
 */
/**
 * A replaced element sized by percentage (width:100%, max-width:100%) can
 * shrink to its container, so it adds nothing to the container's minimum
 * width (CSS Sizing 3, "compressible replaced elements").  Otherwise a large
 * image in a responsive layout forces everything around it wider than the
 * screen.
 */
static bool layout_replaced_is_compressible(struct box *b)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	if (b->style == NULL)
		return false;
	if (box_has_percentage_max_width(b))
		return true;
	return css_computed_width(b->style, &value, &unit) ==
			CSS_WIDTH_SET && unit == CSS_UNIT_PCT;
}


/**
 * A flex item's contribution to its row container's intrinsic widths.
 *
 * The item's own min/max widths are its content's (the flex algorithm
 * shrinks it down to those), but a fixed width is what it contributes to
 * the container's size: an empty 18px icon makes an inline-flex 18px wide.
 */
static void layout_flex_item_contribution(struct box *child,
		const html_content *content, int *cmin, int *cmax)
{
	const css_unit_ctx *ctx = &content->unit_len_ctx;
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	int fixed = 0, inner = 0, base = AUTO, floor = 0;
	float frac = 0;
	bool border_box, basis = false;

	if (child->style == NULL)
		return;

	border_box = css_computed_box_sizing(child->style) ==
			CSS_BOX_SIZING_BORDER_BOX;
	calculate_mbp_width(ctx, child->style, LEFT,
			true, false, false, &fixed, &frac);
	calculate_mbp_width(ctx, child->style, RIGHT,
			true, false, false, &fixed, &frac);
	calculate_mbp_width(ctx, child->style, LEFT,
			false, true, true, &inner, &frac);
	calculate_mbp_width(ctx, child->style, RIGHT,
			false, true, true, &inner, &frac);

	/* (never less than its padding and border) */
#define OUTER(v, u) (max(FIXTOINT(css_unit_len2device_px(child->style, ctx, \
		(v), (u))) - (border_box ? inner : 0), 0) + inner + fixed)

	if (css_computed_flex_basis(child->style, &value, &unit) ==
			CSS_FLEX_BASIS_SET) {
		if (unit != CSS_UNIT_PCT) {
			base = OUTER(value, unit);
			basis = true;
		}
	} else if (css_computed_width(child->style, &value, &unit) ==
			CSS_WIDTH_SET && unit != CSS_UNIT_PCT) {
		base = OUTER(value, unit);
	}

	if (basis) {
		/* a basis limits what the content asks for, unless the item
		 * may grow or shrink from it (CSS Flexbox 9.9.1) */
		css_fixed grow = 0, shrink = 0;
		css_computed_flex_grow(child->style, &grow);
		css_computed_flex_shrink(child->style, &shrink);
		if (css_computed_min_width_is_auto(child->style) &&
		    box_overflow_x(child) ==
				CSS_OVERFLOW_VISIBLE)
			floor = *cmin;	/* the automatic minimum size */
		if (grow == 0) {
			*cmin = min(*cmin, base);
			*cmax = min(*cmax, base);
		}
		if (shrink == 0) {
			*cmin = max(*cmin, base);
			*cmax = max(*cmax, base);
		}
		if (*cmax < base && base < 4096)
			*cmax = base;
		*cmin = max(*cmin, floor);
		*cmax = max(*cmax, floor);
	} else if (base != AUTO) {
		*cmin = *cmax = max(base, 0);
	}

	if (css_computed_max_width(child->style, &value, &unit) ==
			CSS_MAX_WIDTH_SET && unit != CSS_UNIT_PCT) {
		int v = OUTER(value, unit);
		*cmin = min(*cmin, max(v, 0));
		*cmax = min(*cmax, max(v, 0));
	}
	if (css_computed_min_width(child->style, &value, &unit) ==
			CSS_MIN_WIDTH_SET && unit != CSS_UNIT_PCT &&
			value > 0) {
		int v = OUTER(value, unit);
		*cmin = max(*cmin, v);
		*cmax = max(*cmax, v);
	}
#undef OUTER
	if (*cmax < *cmin)
		*cmax = *cmin;

	if ((child->object || (child->flags & REPLACE_DIM)) &&
	    layout_replaced_is_compressible(child))
		*cmin = 0;
}


/* exported interface documented in layout_internal.h */
void layout_grid_item_contribution(struct box *child,
		const html_content *content, int *cmin, int *cmax)
{
	css_fixed v = 0;
	css_unit u = CSS_UNIT_PX;

	layout_flex_item_contribution(child, content, cmin, cmax);
	/* an <svg> with a viewBox but no size takes the room there is: it
	 * does not make its column wide */
	if (child->object != NULL && child->style != NULL &&
	    content_is_ratio_only(child->object) &&
	    css_computed_width(child->style, &v, &u) == CSS_WIDTH_AUTO &&
	    css_computed_height(child->style, &v, &u) == CSS_HEIGHT_AUTO)
		*cmin = 0;
}

/**
 * The content width of a block-level replaced box in its container's
 * intrinsic widths: from its own sizes and limits, or its natural size.
 */
static int layout_replaced_minmax(const html_content *content,
		struct box *b)
{
	const css_unit_ctx *ctx = &content->unit_len_ctx;
	const struct box *cb = b->parent;
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	int width = AUTO, height, minw, maxw, minh, maxh, room = 0;

	if (b->style == NULL)
		return b->object ? content_get_width(b->object) : 0;
	while (cb != NULL && cb->style == NULL && cb->parent != NULL)
		cb = cb->parent;
	if (cb == NULL)
		cb = b;
	layout_find_dimensions(ctx, 0, -1, b, b->style, &width, NULL,
			NULL, NULL, NULL, NULL, b->margin, b->padding,
			b->border);
	if (css_computed_width(b->style, &value, &unit) == CSS_WIDTH_SET &&
	    unit == CSS_UNIT_PCT) {
		width = AUTO;
		room = 300;	/* (see layout_minmax_line) */
	}
	height = layout_replaced_minmax_height(ctx, b, cb);
	layout_replaced_limits(ctx, b, &minw, &maxw, &minh, &maxh, cb);
	layout_get_object_dimensions(b, room, &width, &height,
			minw, maxw, minh, maxh);
	return width == AUTO || width < 0 ? 0 : width;
}

static void layout_minmax_block(
		struct box *block,
		const struct gui_layout_table *font_func,
		const html_content *content)
{
	struct box *child;
	int min = 0, max = 0;
	int extra_fixed = 0;
	float extra_frac = 0;
	enum css_width_e wtype = CSS_WIDTH_AUTO;
	css_fixed width = 0;
	css_unit wunit = CSS_UNIT_PX;
	enum css_height_e htype = CSS_HEIGHT_AUTO;
	css_fixed height = 0;
	css_unit hunit = CSS_UNIT_PX;
	enum css_box_sizing_e bs = CSS_BOX_SIZING_CONTENT_BOX;
	bool child_has_height = false;
	int flex_items = 0;
	int min_kw = 0, max_kw = 0;

	assert(block->type == BOX_BLOCK ||
			block->type == BOX_FLEX ||
			block->type == BOX_INLINE_FLEX ||
			block->type == BOX_INLINE_BLOCK ||
			block->type == BOX_TABLE_CELL);

	/* check if the widths have already been calculated */
	if (block->max_width != UNKNOWN_MAX_WIDTH)
		return;

	if (block->style != NULL) {
		wtype = css_computed_width(block->style, &width, &wunit);
		htype = css_computed_height(block->style, &height, &hunit);
		bs = css_computed_box_sizing(block->style);
	}

	/* set whether the minimum width is of any interest for this box */
	if (((block->parent && lh__box_is_float_box(block->parent)) ||
			block->type == BOX_INLINE_BLOCK ||
			block->type == BOX_INLINE_FLEX) &&
			wtype != CSS_WIDTH_SET) {
		/* box shrinks to fit; need minimum width */
		block->flags |= NEED_MIN;
	} else if (block->type == BOX_TABLE_CELL) {
		/* box shrinks to fit; need minimum width */
		block->flags |= NEED_MIN;
	} else if (block->parent && (block->parent->flags & NEED_MIN) &&
			wtype != CSS_WIDTH_SET) {
		/* box inside shrink-to-fit context; need minimum width */
		block->flags |= NEED_MIN;
	} else if (block->parent && (block->parent->type == BOX_FLEX)) {
		/* box is flex item */
		block->flags |= NEED_MIN;
	} else if (block->style &&
			(css_computed_width_keyword(block->style) ||
			 css_computed_min_width_keyword(block->style) ||
			 css_computed_max_width_keyword(block->style))) {
		/* width: fit-content shrinks to fit */
		block->flags |= NEED_MIN;
	}

	if (block->gadget && (block->gadget->type == GADGET_TEXTBOX ||
			block->gadget->type == GADGET_PASSWORD ||
			block->gadget->type == GADGET_FILE ||
			block->gadget->type == GADGET_TEXTAREA) &&
			block->style && (wtype == CSS_WIDTH_AUTO ||
			 wunit == CSS_UNIT_PCT)) {
		css_fixed size = INTTOFIX(block->gadget->type ==
				GADGET_FILE ? 17 : 10);
		css_unit unit = CSS_UNIT_EM;

		min = max = FIXTOINT(css_unit_len2device_px(block->style,
				&content->unit_len_ctx, size, unit));
		if (wtype == CSS_WIDTH_SET)
			min = 0;	/* a percentage: compressible */

		block->flags |= HAS_HEIGHT;
	}

	if (block->gadget && (block->gadget->type == GADGET_RADIO ||
			block->gadget->type == GADGET_CHECKBOX) &&
			block->style && wtype == CSS_WIDTH_AUTO) {
		css_fixed size = INTTOFIX(1);
		css_unit unit = CSS_UNIT_EM;

		/* form checkbox or radio button
		 * if width is AUTO, set it to 1em */
		min = max = FIXTOINT(css_unit_len2device_px(block->style,
				&content->unit_len_ctx, size, unit));

		block->flags |= HAS_HEIGHT;
	}

	if (block->object) {
		if (content_get_type(block->object) == CONTENT_HTML) {
			layout_minmax_block(html_get_box_tree(block->object),
					font_func, content);
			min = html_get_box_tree(block->object)->min_width;
			max = html_get_box_tree(block->object)->max_width;
		} else {
			min = max = layout_replaced_minmax(content, block);
			if (layout_replaced_is_compressible(block))
				min = 0;
		}

		block->flags |= HAS_HEIGHT;
	} else if ((block->flags & REPLACE_DIM) && block->style != NULL) {
		min = max = layout_replaced_minmax(content, block);
		if (layout_replaced_is_compressible(block))
			min = 0;
		block->flags |= HAS_HEIGHT;
	} else if (block->flags & IFRAME) {
		/** \todo do we need to know the min/max width of the iframe's
		 * content? */
		block->flags |= HAS_HEIGHT;
	} else {
		/* recurse through children */
		for (child = block->children; child; child = child->next) {
			switch (child->type) {
			case BOX_FLEX:
			case BOX_BLOCK:
				layout_minmax_block(child, font_func,
						content);
				if (child->flags & HAS_HEIGHT)
					child_has_height = true;
				break;
			case BOX_INLINE_CONTAINER:
				if (block->flags & NEED_MIN)
					child->flags |= NEED_MIN;

				layout_minmax_inline_container(child,
						&child_has_height, font_func,
						content);
				if (child_has_height &&
						child ==
						child->parent->children) {
					block->flags |= MAKE_HEIGHT;
				}
				break;
			case BOX_TABLE:
				layout_minmax_table(child, font_func,
						content);
				/* todo: fix for zero height tables */
				child_has_height = true;
				child->flags |= MAKE_HEIGHT;
				break;
			default:
				assert(0);
			}
			assert(child->max_width != UNKNOWN_MAX_WIDTH);

			if (child->style &&
					(css_computed_position(child->style) ==
							CSS_POSITION_ABSOLUTE ||
					css_computed_position(child->style) ==
							CSS_POSITION_FIXED)) {
				/* This child is positioned out of normal flow,
				 * so it will have no affect on width */
				continue;
			}

			if (lh__box_is_flex_container(block) &&
			    !layout_box_is_grid(block) &&
			    lh__flex_main_is_horizontal(block)) {
				/* the column gap goes between items */
				int gap = 0;
				if (flex_items++ > 0 && block->style != NULL) {
					css_fixed len = 0;
					css_unit unit = CSS_UNIT_PX;
					if (css_computed_column_gap(block->style,
							&len, &unit) ==
							CSS_COLUMN_GAP_SET &&
					    unit != CSS_UNIT_PCT)
						gap = FIXTOINT(css_unit_len2device_px(
							block->style, &content->unit_len_ctx,
							len, unit));
				}
				int cmin = child->min_width;
				int cmax = child->max_width;
				layout_flex_item_contribution(child, content,
						&cmin, &cmax);
				max += gap;
				if (block->style != NULL &&
				    css_computed_flex_wrap(block->style) ==
						CSS_FLEX_WRAP_NOWRAP) {
					min += cmin + gap;
				} else {
					if (min < cmin)
						min = cmin;
				}
				max += cmax;

			} else {
				if (min < child->min_width)
					min = child->min_width;
				if (max < child->max_width)
					max = child->max_width;
			}

			if (child_has_height)
				block->flags |= HAS_HEIGHT;
		}
	}

	if (layout_is_multicol(block) && !block->object) {
		int32_t n = 0;
		css_fixed len = 0;
		css_unit unit = CSS_UNIT_PX;
		int gap;
		if (css_computed_column_count(block->style, &n) ==
				CSS_COLUMN_COUNT_SET && FIXTOINT(n) > 1) {
			if (css_computed_column_gap(block->style, &len,
					&unit) != CSS_COLUMN_GAP_SET) {
				len = INTTOFIX(1);
				unit = CSS_UNIT_EM;
			}
			gap = unit == CSS_UNIT_PCT ? 0 : FIXTOINT(
					css_unit_len2device_px(block->style,
					&content->unit_len_ctx, len, unit));
			n = FIXTOINT(n) > 200 ? 200 : FIXTOINT(n);
			min = min * n + gap * (n - 1);
			max = max * n + gap * (n - 1);
		}
	}

	if (layout_box_is_grid(block) && !block->object) {
		/* the tracks' sizes, not the widest item */
		layout_grid_minmax(block, (html_content *) content,
				&min, &max);
	}

	if (block->style != NULL && block->object == NULL &&
	    block->type != BOX_TABLE_CELL &&
	    css_computed_container_type(block->style) !=
			CSS_CONTAINER_TYPE_NORMAL) {
		/* a container's width must not depend on its contents */
		min = max = 0;
	}

	if (max < min) {
		box_dump(stderr, block, 0, true);
		assert(0);
	}

	if (block->style != NULL) {
		/* sizing keywords: of the content's own widths */
		int cmin = min, cmax = max;

		switch (css_computed_width_keyword(block->style)) {
		case CSS_SIZE_MIN_CONTENT:
			max = min;
			break;
		case CSS_SIZE_MAX_CONTENT:
			min = max;
			break;
		default:
			break;
		}
		switch (css_computed_max_width_keyword(block->style)) {
		case CSS_SIZE_MIN_CONTENT:
			max = cmin;
			break;
		case CSS_SIZE_MAX_CONTENT:
		case CSS_SIZE_FIT_CONTENT:
			max = min > cmax ? min : cmax;
			break;
		default:
			break;
		}
		if (min > max)
			min = max;
		switch (css_computed_min_width_keyword(block->style)) {
		case CSS_SIZE_MIN_CONTENT:
		case CSS_SIZE_FIT_CONTENT:	/* (no less than this) */
			min_kw = cmin;
			if (css_computed_min_width_keyword(block->style) ==
					CSS_SIZE_FIT_CONTENT)
				max_kw = cmax;
			break;
		case CSS_SIZE_MAX_CONTENT:
			min_kw = cmax;
			break;
		default:
			break;
		}
	}

	/* fixed width takes priority (a row's or grid's items: see
	 * layout_flex_item_contribution) */
	if (block->type != BOX_TABLE_CELL && (!lh__box_is_flex_item(block) ||
			(!layout_box_is_grid(block->parent) &&
			 !lh__flex_main_is_horizontal(block->parent)))) {
		/* sizes that include padding and border are made content
		 * sizes first, so that they compare with the contents' */
		int inner = 0;
		float inner_frac = 0;
		enum css_max_width_e max_type;
		enum css_min_width_e min_type;
		css_unit unit = CSS_UNIT_PX;
		css_fixed value = 0;

		if (bs == CSS_BOX_SIZING_BORDER_BOX) {
			calculate_mbp_width(&content->unit_len_ctx,
					block->style, LEFT, false, true, true,
					&inner, &inner_frac);
			calculate_mbp_width(&content->unit_len_ctx,
					block->style, RIGHT, false, true, true,
					&inner, &inner_frac);
		}

		if (wtype == CSS_WIDTH_SET && wunit != CSS_UNIT_PCT) {
			min = max = FIXTOINT(
					css_unit_len2device_px(block->style,
					&content->unit_len_ctx, width, wunit)) -
					inner;
			if (max < 0)
				min = max = 0;
			/* <img width=1000> with max-width: 100% */
			if ((block->object || (block->flags & REPLACE_DIM)) &&
			    layout_replaced_is_compressible(block)) {
				min = 0;
			}
		}

		min_type = css_computed_min_width(block->style, &value, &unit);
		if (min_type == CSS_MIN_WIDTH_SET && unit != CSS_UNIT_PCT) {
			int val = FIXTOINT(css_unit_len2device_px(block->style,
					&content->unit_len_ctx, value, unit)) -
					inner;

			if (min < val)
				min = val;
			if (max < val)
				max = val;
		}

		max_type = css_computed_max_width(block->style, &value, &unit);
		if (max_type == CSS_MAX_WIDTH_SET && unit != CSS_UNIT_PCT) {
			int val = FIXTOINT(css_unit_len2device_px(block->style,
					&content->unit_len_ctx, value, unit));

			if (val >= 0 && max > val - inner)
				max = max(val - inner, 0);
		}
	}

	if (min_kw > 0) {
		if (min < min_kw)
			min = min_kw;
		if (max < min)
			max = min;
		if (max < max_kw)
			max = max_kw;
	}

	if (htype == CSS_HEIGHT_SET && hunit != CSS_UNIT_PCT &&
			height > INTTOFIX(0)) {
		block->flags |= MAKE_HEIGHT;
		block->flags |= HAS_HEIGHT;
	}

	/* add margins, border, padding to min, max widths */
	/* Note: we don't know available width here so percentage margin
	 * and paddings are wrong. */
	calculate_mbp_width(&content->unit_len_ctx, block->style, LEFT,
			false, true, true, &extra_fixed, &extra_frac);
	calculate_mbp_width(&content->unit_len_ctx, block->style, RIGHT,
			false, true, true, &extra_fixed, &extra_frac);

	if (max < min) {
		min = max;
	}

	calculate_mbp_width(&content->unit_len_ctx, block->style, LEFT,
			true, false, false, &extra_fixed, &extra_frac);
	calculate_mbp_width(&content->unit_len_ctx, block->style, RIGHT,
			true, false, false, &extra_fixed, &extra_frac);

	if (extra_fixed < 0)
		extra_fixed = 0;
	if (extra_frac < 0)
		extra_frac = 0;
	if (1.0 <= extra_frac)
		extra_frac = 0.9;
	if (block->style != NULL &&
			(css_computed_float(block->style) == CSS_FLOAT_LEFT ||
			css_computed_float(block->style) == CSS_FLOAT_RIGHT)) {
		/* floated boxs */
		block->min_width = min + extra_fixed;
		block->max_width = max + extra_fixed;
	} else {
		/* not floated */
		block->min_width = (min + extra_fixed) / (1.0 - extra_frac);
		block->max_width = (max + extra_fixed) / (1.0 - extra_frac);
	}

	assert(0 <= block->min_width);
	assert(block->min_width <= block->max_width);
}


/**
 * Find next block that current margin collapses to.
 *
 * \param  unit_len_ctx  Length conversion context
 * \param  box    box to start tree-order search from (top margin is included)
 * \param  block  box responsible for current block fromatting context
 * \param  viewport_height  height of viewport in px
 * \param  max_pos_margin  updated to to maximum positive margin encountered
 * \param  max_neg_margin  updated to to maximum negative margin encountered
 * \return  next box that current margin collapses to, or NULL if none.
 */
/** does a box put its contents in columns (column-count, column-width)? */
static bool layout_is_multicol(const struct box *box)
{
	int32_t n = 0;
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;

	return box->style != NULL && (box->type == BOX_BLOCK ||
			box->type == BOX_INLINE_BLOCK ||
			box->type == BOX_TABLE_CELL) &&
		(css_computed_column_count(box->style, &n) ==
				CSS_COLUMN_COUNT_SET ||
		 css_computed_column_width(box->style, &len, &unit) ==
				CSS_COLUMN_WIDTH_SET);
}

/** does a box in a multi-column one go across all the columns? */
static bool layout_is_spanner(const struct box *box)
{
	return box->style != NULL && css_computed_column_span(box->style) ==
			CSS_COLUMN_SPAN_ALL && layout_is_multicol(box->parent);
}

/** does a box make a block formatting context of its own (but for overflow)? */
static bool layout_flow_root(const struct box *box)
{
	return css_computed_flow_root(box->style) || layout_is_multicol(box) ||
			(box->parent != NULL && layout_is_spanner(box));
}

/**
 * Whether an in-flow box has a height of its own (aspect-ratio, or a
 * positive height or min-height): it is not empty, so margins cannot
 * collapse through it (CSS 2.1 8.3.1), whatever it contains.
 */
static bool layout_box_has_own_height(const struct box *box)
{
	css_fixed v = 0;
	css_unit u = CSS_UNIT_PX;

	if (box->style == NULL ||
	    (box->type != BOX_BLOCK && box->type != BOX_FLEX) ||
	    css_computed_position(box->style) == CSS_POSITION_ABSOLUTE ||
	    css_computed_position(box->style) == CSS_POSITION_FIXED)
		return false;
	if (css_computed_aspect_ratio(box->style, &v) ==
			CSS_ASPECT_RATIO_SET && v > 0)
		return true;
	if (css_computed_height(box->style, &v, &u) == CSS_HEIGHT_SET &&
	    u != CSS_UNIT_PCT && v > 0)
		return true;
	if (ns_computed_min_height(box->style, &v, &u) == CSS_MIN_HEIGHT_SET &&
	    u != CSS_UNIT_PCT && v > 0)
		return true;
	return false;
}

static bool layout_box_is_ancestor(const struct box *a,
		const struct box *d)
{
	for (d = d->parent; d != NULL; d = d->parent)
		if (d == a)
			return true;
	return false;
}

/* does something keep a block's bottom margin from its top one? */
static inline bool layout_box_has_foot(const struct box *box)
{
	return box->padding[BOTTOM] > 0 || box->border[BOTTOM].width > 0;
}

static void
layout_block_find_dimensions(const css_unit_ctx *unit_len_ctx,
			     int available_width,
			     int viewport_height,
			     int lm,
			     int rm,
			     struct box *box);

/**
 * Work out the widths of a block and the blocks around it that the layout
 * has not come to, for the percentages inside it.
 *
 * \param  box    block
 * \param  start  what the layout has come to: the blocks around it are done
 */
static void
layout_width_ahead(const css_unit_ctx *unit_len_ctx,
		   struct box *box,
		   const struct box *start,
		   int viewport_height)
{
	if (box->parent == NULL || box->style == NULL ||
	    layout_box_is_ancestor(box, start))
		return;
	layout_width_ahead(unit_len_ctx, box->parent, start, viewport_height);
	layout_block_find_dimensions(unit_len_ctx, box->parent->width,
			viewport_height, 0, 0, box);
}

/* are there percentages in what a block has above and below? */
static bool layout_box_has_pct_margin(const struct box *box)
{
	css_fixed v = 0;
	css_unit u = CSS_UNIT_PX;

	if (css_computed_margin_top(box->style, &v, &u) == CSS_MARGIN_SET &&
	    u == CSS_UNIT_PCT)
		return true;
	u = CSS_UNIT_PX;
	if (css_computed_margin_bottom(box->style, &v, &u) == CSS_MARGIN_SET &&
	    u == CSS_UNIT_PCT)
		return true;
	u = CSS_UNIT_PX;
	css_computed_padding_top(box->style, &v, &u);
	if (u == CSS_UNIT_PCT)
		return true;
	u = CSS_UNIT_PX;
	css_computed_padding_bottom(box->style, &v, &u);
	return u == CSS_UNIT_PCT;
}

static struct box*
layout_next_margin_block(const css_unit_ctx *unit_len_ctx,
			 struct box *box,
			 struct box *block,
			 int viewport_height,
			 int *max_pos_margin,
			 int *max_neg_margin)
{
	struct box *start = box;

	assert(block != NULL);

	while (box != NULL) {

		if (box->type == BOX_INLINE_CONTAINER || (box->style &&
				(css_computed_position(box->style) !=
					CSS_POSITION_ABSOLUTE &&
				 css_computed_position(box->style) !=
					CSS_POSITION_FIXED))) {
			/* Not positioned */

			/* Get margins */
			if (box->style) {
				if (box != start &&
				    layout_box_has_pct_margin(box))
					layout_width_ahead(unit_len_ctx,
							box->parent, start,
							viewport_height);
				layout_find_dimensions(unit_len_ctx,
						box->parent->width,
						viewport_height, box,
						box->style,
						NULL, NULL, NULL, NULL,
						NULL, NULL, box->margin,
						box->padding, box->border);

				/* Apply top margin */
				if (*max_pos_margin < box->margin[TOP])
					*max_pos_margin = box->margin[TOP];
				else if (*max_neg_margin < -box->margin[TOP])
					*max_neg_margin = -box->margin[TOP];
			}

			/* Check whether box is the box current margin collapses
			 * to */
			if (box->flags & MAKE_HEIGHT ||
					box->type == BOX_FLEX ||
					box->type == BOX_TABLE ||
					box->border[TOP].width ||
					box->padding[TOP] ||
					(box->style &&
					box_overflow_y(box) !=
					CSS_OVERFLOW_VISIBLE) ||
					(box->style &&
					layout_flow_root(box)) ||
					(box->type == BOX_INLINE_CONTAINER &&
					!box_is_first_child(box))) {
				/* Collapse to this box; return it */
				return box;
			}
		}


		/* Find next box (an absolutely positioned box is out of
		 * flow: its contents and margins never collapse with ours) */
		if (box->type == BOX_BLOCK && !box->object && box->children &&
				box->style &&
				css_computed_position(box->style) !=
					CSS_POSITION_ABSOLUTE &&
				css_computed_position(box->style) !=
					CSS_POSITION_FIXED &&
				!layout_flow_root(box) &&
				box_overflow_y(box) ==
				CSS_OVERFLOW_VISIBLE) {
			/* Down into children. */
			box = box->children;
		} else {
			/* a box with a height of its own ends the collapse,
			 * as does one with something at its bottom */
			if (layout_box_has_own_height(box) ||
			    (box->type == BOX_BLOCK && box->style != NULL &&
			     css_computed_position(box->style) !=
					CSS_POSITION_ABSOLUTE &&
			     css_computed_position(box->style) !=
					CSS_POSITION_FIXED &&
			     layout_box_has_foot(box)))
				return box;
			if (!box->next) {
				/* No more siblings:
				 * Go up to first ancestor with a sibling. */
				do {
					/* leaving a box with a height of its own,
					 * entered by this search (the start box or
					 * inside it): the margin stays with it */
					struct box *p = box->parent, *a;
					for (a = p; a != NULL && a != block &&
							a != start; a = a->parent)
						;
					if (a == start && p != block &&
					    (layout_box_has_own_height(p) ||
					     layout_box_has_foot(p)))
						return p;
					/* Apply bottom margin */
					if (*max_pos_margin <
							box->margin[BOTTOM])
						*max_pos_margin =
							box->margin[BOTTOM];
					else if (*max_neg_margin <
							-box->margin[BOTTOM])
						*max_neg_margin =
							-box->margin[BOTTOM];

					box = box->parent;
				} while (box != block && !box->next);

				if (box == block) {
					/* Margins don't collapse with stuff
					 * outside the block formatting context
					 */
					return block;
				}
			}

			/* Apply bottom margin (in-flow boxes only) */
			if (box->style == NULL ||
			    (css_computed_position(box->style) !=
					CSS_POSITION_ABSOLUTE &&
			     css_computed_position(box->style) !=
					CSS_POSITION_FIXED)) {
				if (*max_pos_margin < box->margin[BOTTOM])
					*max_pos_margin = box->margin[BOTTOM];
				else if (*max_neg_margin < -box->margin[BOTTOM])
					*max_neg_margin = -box->margin[BOTTOM];
			}

			/* To next sibling. */
			box = box->next;

			/* Get margins */
			if (box->style) {
				layout_find_dimensions(unit_len_ctx,
						box->parent->width,
						viewport_height, box,
						box->style,
						NULL, NULL, NULL, NULL,
						NULL, NULL, box->margin,
						box->padding, box->border);
			}
		}
	}

	return NULL;
}


/**
 * Find y coordinate which clears all floats on left and/or right.
 *
 * \param  fl	  first float in float list
 * \param  clear  type of clear
 * \return  y coordinate relative to ancestor box for floats
 */
static int layout_clear(struct box *fl, enum css_clear_e clear)
{
	int y = 0;
	for (; fl; fl = fl->next_float) {
		if ((clear == CSS_CLEAR_LEFT || clear == CSS_CLEAR_BOTH) &&
				fl->type == BOX_FLOAT_LEFT)
			if (y < fl->y + fl->height)
				y = fl->y + fl->height;
		if ((clear == CSS_CLEAR_RIGHT || clear == CSS_CLEAR_BOTH) &&
				fl->type == BOX_FLOAT_RIGHT)
			if (y < fl->y + fl->height)
				y = fl->y + fl->height;
	}
	return y;
}


/**
 * Find left and right edges in a vertical range.
 *
 * \param  fl	  first float in float list
 * \param  y0	  start of y range to search
 * \param  y1	  end of y range to search
 * \param  x0	  start left edge, updated to available left edge
 * \param  x1	  start right edge, updated to available right edge
 * \param  left	  returns float on left if present
 * \param  right  returns float on right if present
 */
static void
find_sides(struct box *fl,
	   int y0, int y1,
	   int *x0, int *x1,
	   struct box **left,
	   struct box **right)
{
	int fy0, fy1, fx0, fx1;

	NSLOG(layout, DEBUG, "y0 %i, y1 %i, x0 %i, x1 %i", y0, y1, *x0, *x1);

	*left = *right = 0;
	for (; fl; fl = fl->next_float) {
		fy1 = fl->y + fl->height;
		if (fy1 < y0) {
			/* Floats are sorted in order of decreasing bottom pos.
			 * Past here, all floats will be too high to concern us.
			 */
			return;
		}
		fy0 = fl->y;
		if (y0 < fy1 && fy0 <= y1) {
			if (fl->type == BOX_FLOAT_LEFT) {
				fx1 = fl->x + fl->width;
				if (*x0 < fx1) {
					*x0 = fx1;
					*left = fl;
				}
			} else {
				fx0 = fl->x;
				if (fx0 < *x1) {
					*x1 = fx0;
					*right = fl;
				}
			}
		}
	}

	NSLOG(layout, DEBUG,  "x0 %i, x1 %i, left %p, right %p", *x0, *x1,
	      *left, *right);
}




/**
 * Solve the width constraint as given in CSS 2.1 section 10.3.3.
 *
 * \param  box              Box to solve constraint for
 * \param  available_width  Max width available in pixels
 * \param  width	    Current box width
 * \param  lm		    Min left margin required to avoid floats in px.
 *				zero if not applicable
 * \param  rm		    Min right margin required to avoid floats in px.
 *				zero if not applicable
 * \param  max_width	    Box max-width ( -ve means no max-width to apply)
 * \param  min_width	    Box min-width ( <=0 means no min-width to apply)
 * \return		    New box width
 *
 * \post \a box's left/right margins will be updated.
 */
static int
layout_solve_width(struct box *box,
		   int available_width,
		   int width,
		   int lm,
		   int rm,
		   int max_width,
		   int min_width)
{
	bool auto_width = false;

	/* Increase specified left/right margins */
	if (box->margin[LEFT] != AUTO && box->margin[LEFT] < lm &&
			box->margin[LEFT] >= 0)
		box->margin[LEFT] = lm;
	if (box->margin[RIGHT] != AUTO && box->margin[RIGHT] < rm &&
			box->margin[RIGHT] >= 0)
		box->margin[RIGHT] = rm;

	/* Find width */
	if (width == AUTO) {
		int margin_left = box->margin[LEFT];
		int margin_right = box->margin[RIGHT];

		if (margin_left == AUTO) {
			margin_left = lm;
		}
		if (margin_right == AUTO) {
			margin_right = rm;
		}

		width = available_width -
				(margin_left + box->border[LEFT].width +
				box->padding[LEFT] + box->padding[RIGHT] +
				box->border[RIGHT].width + margin_right);
		width = width < 0 ? 0 : width;
		auto_width = true;
	}

	if (max_width >= 0 && width > max_width) {
		/* max-width is admissable and width exceeds max-width */
		width = max_width;
		auto_width = false;
	}

	if (min_width > 0 && width < min_width) {
		/* min-width is admissable and width is less than max-width */
		width = min_width;
		auto_width = false;
	}

	/* Width was auto, and unconstrained by min/max width, so we're done */
	if (auto_width) {
		/* any other 'auto' become 0 or the minimum required values */
		if (box->margin[LEFT] == AUTO) {
			box->margin[LEFT] = lm;
		}
		if (box->margin[RIGHT] == AUTO) {
			box->margin[RIGHT] = rm;
		}
		return width;
	}

	/* Width was not auto, or was constrained by min/max width
	 * Need to compute left/right margins */

	/* HTML alignment (only applies to over-constrained boxes) */
	if (box->margin[LEFT] != AUTO && box->margin[RIGHT] != AUTO &&
			box->parent != NULL && box->parent->style != NULL) {
		switch (css_computed_text_align(box->parent->style)) {
		case CSS_TEXT_ALIGN_LIBCSS_RIGHT:
			box->margin[LEFT] = AUTO;
			box->margin[RIGHT] = 0;
			break;
		case CSS_TEXT_ALIGN_LIBCSS_CENTER:
			box->margin[LEFT] = box->margin[RIGHT] = AUTO;
			break;
		case CSS_TEXT_ALIGN_LIBCSS_LEFT:
			box->margin[LEFT] = 0;
			box->margin[RIGHT] = AUTO;
			break;
		default:
			/* Leave it alone; no HTML alignment */
			break;
		}
	}

	if (box->margin[LEFT] == AUTO && box->margin[RIGHT] == AUTO) {
		/* make the margins equal, centering the element */
		box->margin[LEFT] = box->margin[RIGHT] =
				(available_width - lm - rm -
				(box->border[LEFT].width + box->padding[LEFT] +
				width + box->padding[RIGHT] +
				box->border[RIGHT].width)) / 2;

		if (box->margin[LEFT] < 0) {
			box->margin[RIGHT] += box->margin[LEFT];
			box->margin[LEFT] = 0;
		}

		box->margin[LEFT] += lm;

	} else if (box->margin[LEFT] == AUTO) {
		box->margin[LEFT] = available_width - lm -
				(box->border[LEFT].width + box->padding[LEFT] +
				width + box->padding[RIGHT] +
				box->border[RIGHT].width + box->margin[RIGHT]);
		box->margin[LEFT] = box->margin[LEFT] < lm
				? lm : box->margin[LEFT];
	} else {
		/* margin-right auto or "over-constrained" */
		box->margin[RIGHT] = available_width - rm -
				(box->margin[LEFT] + box->border[LEFT].width +
				 box->padding[LEFT] + width +
				 box->padding[RIGHT] +
				 box->border[RIGHT].width);
	}

	return width;
}


/**
 * Compute dimensions of box, margins, paddings, and borders for a block-level
 * element.
 *
 * \param  unit_len_ctx          Length conversion context
 * \param  available_width  Max width available in pixels
 * \param  viewport_height  Height of viewport in pixels or -ve if unknown
 * \param  lm		    min left margin required to avoid floats in px.
 *				zero if not applicable
 * \param  rm		    min right margin required to avoid floats in px.
 *				zero if not applicable
 * \param  box		    box to find dimensions of. updated with new width,
 *			    height, margins, borders and paddings
 *
 * See CSS 2.1 10.3.3, 10.3.4, 10.6.2, and 10.6.3.
 */
static void
layout_block_find_dimensions(const css_unit_ctx *unit_len_ctx,
			     int available_width,
			     int viewport_height,
			     int lm,
			     int rm,
			     struct box *box)
{
	int width, max_width, min_width;
	int height, max_height, min_height;
	int *margin = box->margin;
	int *padding = box->padding;
	struct box_border *border = box->border;
	const css_computed_style *style = box->style;

	layout_find_dimensions(unit_len_ctx, available_width, viewport_height, box,
			style, &width, &height, &max_width, &min_width,
			&max_height, &min_height, margin, padding, border);

	if (layout_box_is_replaced(box)) {
		/* block-level replaced element, see 10.3.4 and 10.6.2 */
		layout_get_object_dimensions(box, available_width -
				(margin[LEFT] == AUTO ? 0 : margin[LEFT]) -
				(margin[RIGHT] == AUTO ? 0 : margin[RIGHT]) -
				padding[LEFT] - padding[RIGHT] -
				border[LEFT].width - border[RIGHT].width,
				&width, &height,
				min_width, max_width, min_height, max_height);
	}

	if (width == AUTO && style != NULL && box->object == NULL &&
			(css_computed_width_fit_content(style) ||
			 (box->type == BOX_BLOCK && box->gadget != NULL &&
			  (box->gadget->type == GADGET_BUTTON ||
			   box->gadget->type == GADGET_SUBMIT ||
			   box->gadget->type == GADGET_RESET ||
			   box->gadget->type == GADGET_SELECT))) &&
			box->max_width != UNKNOWN_MAX_WIDTH) {
		/* width: fit-content (max-content), or a button's or
		 * select's auto: shrink-to-fit, as a float (CSS 2.1
		 * 10.3.5); auto margins then centre it */
		int fixed = 0;
		float frac = 0;
		int avail = available_width - lm - rm;
		/* min/max widths include margins (layout_minmax_block) */
		calculate_mbp_width(unit_len_ctx, style, LEFT,
				true, true, true, &fixed, &frac);
		calculate_mbp_width(unit_len_ctx, style, RIGHT,
				true, true, true, &fixed, &frac);
		width = min(max(box->min_width, avail), box->max_width);
		width -= fixed + (int)(frac * available_width);
		if (width < 0)
			width = 0;
	}
	if (width == AUTO && style != NULL &&
			(height != AUTO || max_height >= 0)) {
		/* a height and an aspect-ratio give the width; a maximum
		 * height limits it */
		int aw = layout_aspect_width(box, height != AUTO ? height :
				max_height);
		if (aw != AUTO && height != AUTO)
			width = aw;
		else if (aw != AUTO && (max_width < 0 || aw < max_width))
			max_width = aw;
	}
	box->width = layout_solve_width(box, available_width, width, lm, rm,
			max_width, min_width);
	if (height == AUTO) {
		/* aspect-ratio: the height follows the width */
		int ah = layout_aspect_height(box, box->width);
		if (ah != AUTO) {
			if (max_height >= 0 && ah > max_height)
				ah = max_height;
			if (min_height > 0 && ah < min_height)
				ah = min_height;
			height = ah;
		}
	}
	box->height = height;

	if (margin[TOP] == AUTO)
		margin[TOP] = 0;
	if (margin[BOTTOM] == AUTO)
		margin[BOTTOM] = 0;
}


/**
 * Manipulate a block's [RB]padding/height/width to accommodate scrollbars
 *
 * \param  box	  Box to apply scrollbar space too. Must be BOX_BLOCK.
 * \param  which  Which scrollbar to make space for. Must be RIGHT or BOTTOM.
 */
static void layout_block_add_scrollbar(struct box *box, int which)
{
	enum css_overflow_e overflow_x, overflow_y;

	assert(box->type == BOX_BLOCK && (which == RIGHT || which == BOTTOM));

	if (box->style == NULL)
		return;
	if (!box_shows_scrollbars(box))
		return;

	overflow_x = box_overflow_x(box);
	overflow_y = box_overflow_y(box);

	if (which == BOTTOM &&
			(overflow_x == CSS_OVERFLOW_SCROLL ||
			 overflow_x == CSS_OVERFLOW_AUTO ||
			(box->object &&
			 content_get_type(box->object) == CONTENT_HTML))) {
		/* make space for scrollbar, unless height is AUTO */
		if (box->height != AUTO &&
				(overflow_x == CSS_OVERFLOW_SCROLL ||
				box_hscrollbar_present(box))) {
			box->padding[BOTTOM] += SCROLLBAR_WIDTH;
		}

	} else if (which == RIGHT &&
			(overflow_y == CSS_OVERFLOW_SCROLL ||
			 overflow_y == CSS_OVERFLOW_AUTO ||
			(box->object &&
			 content_get_type(box->object) == CONTENT_HTML))) {
		/* make space for scrollbars, unless width is AUTO */
		enum css_height_e htype;
		css_fixed height = 0;
		css_unit hunit = CSS_UNIT_PX;
		htype = css_computed_height(box->style, &height, &hunit);

		if (which == RIGHT && box->width != AUTO &&
				htype == CSS_HEIGHT_SET &&
				(overflow_y == CSS_OVERFLOW_SCROLL ||
				box_vscrollbar_present(box))) {
			box->width -= SCROLLBAR_WIDTH;
			box->padding[RIGHT] += SCROLLBAR_WIDTH;
		}
	}
}


/**
 * How ready a table row is to take spare height: 2 for a body row of
 * automatic height, 1 for a body row with a height, 0 for header and footer.
 */
static int layout_table_row_class(const struct box *group,
		const struct box *row)
{
	const struct box *c;
	css_fixed v;
	css_unit u;

	if (group->style != NULL) {
		uint8_t d = css_computed_display_static(group->style);
		if (d == CSS_DISPLAY_TABLE_HEADER_GROUP ||
		    d == CSS_DISPLAY_TABLE_FOOTER_GROUP)
			return 0;
	}
	if (row->style != NULL && css_computed_height(row->style, &v, &u) ==
			CSS_HEIGHT_SET)
		return 1;
	for (c = row->children; c != NULL; c = c->next)
		if (c->rows == 1 && c->style != NULL &&
		    css_computed_height(c->style, &v, &u) == CSS_HEIGHT_SET)
			return 1;
	return 2;
}


/**
 * Share a table's spare height out over its rows as browsers do: over the
 * body rows of automatic height, in proportion to their heights; without
 * any, over the other body rows, else over all.
 *
 * \param table  table whose rows have been laid out
 * \param spare  height to add, more than 0
 */
static void layout_table_share_height(struct box *table, int spare)
{
	struct box *group, *row, *c, *r, *q;
	int cls = 0, total = 0, rows = 0, left = spare, y = 0;

	for (group = table->children; group; group = group->next)
		for (row = group->children; row; row = row->next) {
			int k = layout_table_row_class(group, row);
			if (k < cls)
				continue;
			if (k > cls) {
				cls = k;
				total = rows = 0;
			}
			total += row->height;
			rows++;
		}

	for (group = table->children; group && rows > 0; group = group->next) {
		int in_group = 0;
		group->y += y;
		for (row = group->children; row; row = row->next) {
			int more;
			row->y += in_group;
			if (rows == 0 ||
			    layout_table_row_class(group, row) != cls)
				continue;
			/* (the last takes what the divisions left over) */
			if (rows == 1)
				more = left;
			else if (total > 0)
				more = (int) ((long long) spare *
						row->height / total);
			else
				more = left / rows;
			rows--;
			left -= more;
			row->height += more;
			in_group += more;
			for (c = row->children; c; c = c->next)
				c->padding[BOTTOM] += more;
			/* cells from rows above that reach into this one */
			for (r = group->children; r != row; r = r->next) {
				unsigned int n = 0;
				for (q = r; q != row; q = q->next)
					n++;
				for (c = r->children; c; c = c->next)
					if (c->rows > n)
						c->padding[BOTTOM] += more;
			}
		}
		group->height += in_group;
		y += in_group;
		/* the groups after the last growing row move too */
		if (rows == 0)
			for (q = group->next; q; q = q->next)
				q->y += y;
	}
}


/**
 * Moves the children of a box by a specified amount
 *
 * \param  box  top of tree of boxes
 * \param  x	the amount to move children by horizontally
 * \param  y	the amount to move children by vertically
 */
static void layout_move_children(struct box *box, int x, int y)
{
	assert(box);

	for (box = box->children; box; box = box->next) {
		box->x += x;
		box->y += y;
	}
}


/* Documented in layout_internal.h */
bool layout_table(
		struct box *table,
		int available_width,
		html_content *content)
{
	unsigned int columns = table->columns;  /* total columns */
	unsigned int i;
	unsigned int *row_span;
	int *excess_y;
	int table_width, min_width = 0, max_width = 0;
	int required_width = 0;
	int x, remainder = 0, count = 0;
	int table_height = 0;
	int min_height = 0;
	int *xs;  /* array of column x positions */
	int auto_width;
	int pct_table_width = 0;
	int spare_width;
	int relative_sum = 0;
	int border_spacing_h = 0, border_spacing_v = 0;
	int spare_height;
	int positioned_columns = 0;
	struct box *containing_block = NULL;
	struct box *c;
	struct box *row;
	struct box *row_group;
	struct box **row_span_cell;
	struct column *col;
	const css_computed_style *style = table->style;
	enum css_width_e wtype;
	enum css_height_e htype;
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	assert(table->type == BOX_TABLE);
	assert(style);
	assert(table->children && table->children->children);
	assert(columns);

	/* allocate working buffers */
	col = malloc(columns * sizeof col[0]);
	excess_y = malloc(columns * sizeof excess_y[0]);
	row_span = malloc(columns * sizeof row_span[0]);
	row_span_cell = malloc(columns * sizeof row_span_cell[0]);
	xs = malloc((columns + 1) * sizeof xs[0]);
	if (!col || !xs || !row_span || !excess_y || !row_span_cell) {
		free(col);
		free(excess_y);
		free(row_span);
		free(row_span_cell);
		free(xs);
		return false;
	}

	memcpy(col, table->col, sizeof(col[0]) * columns);

	/* find margins, paddings, and borders for table and cells */
	layout_find_dimensions(&content->unit_len_ctx, available_width, -1, table,
			style, 0, 0, 0, 0, 0, 0, table->margin, table->padding,
			table->border);
	for (row_group = table->children; row_group;
			row_group = row_group->next) {
		for (row = row_group->children; row; row = row->next) {
			for (c = row->children; c; c = c->next) {
				enum css_overflow_e overflow_x;
				enum css_overflow_e overflow_y;

				assert(c->style);
				table_used_border_for_cell(
						&content->unit_len_ctx, c);
				layout_find_dimensions(&content->unit_len_ctx,
						available_width, -1, c,
						c->style, 0, 0, 0, 0, 0, 0,
						0, c->padding, c->border);

				overflow_x = box_overflow_x(c);
				overflow_y = box_overflow_y(c);

				if (overflow_x == CSS_OVERFLOW_SCROLL ||
						overflow_x ==
						CSS_OVERFLOW_AUTO) {
					c->padding[BOTTOM] += SCROLLBAR_WIDTH;
				}
				if (overflow_y == CSS_OVERFLOW_SCROLL ||
						overflow_y ==
						CSS_OVERFLOW_AUTO) {
					c->padding[RIGHT] += SCROLLBAR_WIDTH;
				}
			}
		}
	}

	/* border-spacing is used in the separated borders model */
	if (css_computed_border_collapse(style) ==
			CSS_BORDER_COLLAPSE_SEPARATE) {
		css_fixed h = 0, v = 0;
		css_unit hu = CSS_UNIT_PX, vu = CSS_UNIT_PX;

		css_computed_border_spacing(style, &h, &hu, &v, &vu);

		border_spacing_h = FIXTOINT(css_unit_len2device_px(
				style, &content->unit_len_ctx, h, hu));
		border_spacing_v = FIXTOINT(css_unit_len2device_px(
				style, &content->unit_len_ctx, v, vu));
	}

	/* find specified table width, or available width if auto-width */
	wtype = css_computed_width(style, &value, &unit);
	if (wtype == CSS_WIDTH_SET) {
		if (unit == CSS_UNIT_PCT) {
			table_width = lh__pct(&content->unit_len_ctx, style,
					value, available_width, true);
		} else {
			table_width =
				FIXTOINT(css_unit_len2device_px(
						style, &content->unit_len_ctx,
						value, unit));
		}

		/* specified width includes border */
		table_width -= table->border[LEFT].width +
				table->border[RIGHT].width;
		table_width = table_width < 0 ? 0 : table_width;

		auto_width = table_width;
	} else {
		table_width = AUTO;
		auto_width = available_width -
				((table->margin[LEFT] == AUTO ? 0 :
						table->margin[LEFT]) +
				 table->border[LEFT].width +
				 table->padding[LEFT] +
				 table->padding[RIGHT] +
				 table->border[RIGHT].width +
				 (table->margin[RIGHT] == AUTO ? 0 :
						table->margin[RIGHT]));
		/* width: min-content or max-content: as if there were just
		 * that much room (fit-content is what auto does) */
		{
			int kw = css_computed_width_keyword(style);
			int w = kw != CSS_SIZE_MIN_CONTENT &&
				kw != CSS_SIZE_MAX_CONTENT ? AUTO :
				layout_keyword_width(&content->unit_len_ctx,
					table, available_width, kw,
					kw == CSS_SIZE_MIN_CONTENT);
			if (w != AUTO)
				auto_width = w;
		}
	}

	/* Find any table height specified within CSS/HTML */
	htype = css_computed_height(style, &value, &unit);
	if (htype == CSS_HEIGHT_SET) {
		if (unit == CSS_UNIT_PCT) {
			/* This is the minimum height for the table
			 * (see 17.5.3) */
			if (css_computed_position(table->style) ==
					CSS_POSITION_ABSOLUTE) {
				/* Table is absolutely positioned */
				assert(table->float_container);
				containing_block = table->float_container;
			} else if (table->float_container &&
					css_computed_position(table->style) !=
						CSS_POSITION_ABSOLUTE &&
					(css_computed_float(table->style) ==
						CSS_FLOAT_LEFT ||
					css_computed_float(table->style) ==
						CSS_FLOAT_RIGHT)) {
				/* Table is a float */
				assert(table->parent && table->parent->parent &&
						table->parent->parent->parent);
				containing_block =
						table->parent->parent->parent;
			} else if (table->parent && table->parent->type !=
					BOX_INLINE_CONTAINER) {
				/* Table is a block level element */
				containing_block = table->parent;
			} else if (table->parent && table->parent->type ==
					BOX_INLINE_CONTAINER) {
				/* Table is an inline block */
				assert(table->parent->parent);
				containing_block = table->parent->parent;
			}

			if (containing_block) {
				css_fixed ignored = 0;

				htype = css_computed_height(
						containing_block->style,
						&ignored, &unit);
			}

			if (containing_block &&
					containing_block->height != AUTO &&
					(css_computed_position(table->style) ==
							CSS_POSITION_ABSOLUTE ||
					htype == CSS_HEIGHT_SET)) {
				/* Table is absolutely positioned or its
				 * containing block has a valid specified
				 * height. (CSS 2.1 Section 10.5) */
				min_height = lh__pct(&content->unit_len_ctx,
						style, value,
						containing_block->height, true);
			}
		} else {
			/* This is the minimum height for the table
			 * (see 17.5.3) */
			min_height = FIXTOINT(css_unit_len2device_px(
					style, &content->unit_len_ctx,
					value, unit));
		}
	}

	/* calculate width required by cells */
	for (i = 0; i != columns; i++) {

		NSLOG(layout, DEBUG,
		      "table %p, column %u: type %s, width %i, min %i, max %i",
		      table,
		      i,
		      ((const char *[]){
			      "UNKNOWN",
				      "FIXED",
				      "AUTO",
				      "PERCENT",
				      "RELATIVE",
				      })[col[i].type],
		      col[i].width,
		      col[i].min,
		      col[i].max);


		if (col[i].positioned) {
			positioned_columns++;
			continue;
		} else if (col[i].type == COLUMN_WIDTH_FIXED) {
			if (col[i].width < col[i].min)
				col[i].width = col[i].max = col[i].min;
			else
				col[i].min = col[i].max = col[i].width;
			required_width += col[i].width;
		} else if (col[i].type == COLUMN_WIDTH_PERCENT) {
			int width = col[i].width * auto_width / 100;
			required_width += col[i].min < width ? width :
					col[i].min;
		} else
			required_width += col[i].min;

		NSLOG(layout, DEBUG,  "required_width %i", required_width);
	}
	required_width += (columns + 1 - positioned_columns) *
			border_spacing_h;

	/* an auto width table with percentage columns is as wide as they
	 * need, up to the space there is */
	if (table_width == AUTO) {
		int pm = table_percent_max(col, columns);
		if (pm > 0) {
			pm += (columns + 1) * border_spacing_h;
			pct_table_width = pm < auto_width ? pm : auto_width;
		}
	}

	NSLOG(layout, DEBUG,
	      "width %i, min %i, max %i, auto %i, required %i", table_width,
	      table->min_width, table->max_width, auto_width, required_width);

	if (auto_width < required_width) {
		/* table narrower than required width for columns:
		 * treat percentage widths as maximums */
		for (i = 0; i != columns; i++) {
			if (col[i].type == COLUMN_WIDTH_RELATIVE)
				continue;
			if (col[i].type == COLUMN_WIDTH_PERCENT) {
				col[i].max = auto_width * col[i].width / 100;
				if (col[i].max < col[i].min)
					col[i].max = col[i].min;
			}
			min_width += col[i].min;
			max_width += col[i].max;
		}
	} else {
		/* take percentages exactly */
		for (i = 0; i != columns; i++) {
			if (col[i].type == COLUMN_WIDTH_RELATIVE)
				continue;
			if (col[i].type == COLUMN_WIDTH_PERCENT) {
				int width = auto_width * col[i].width / 100;
				if (width < col[i].min)
					width = col[i].min;
				col[i].min = col[i].width = col[i].max = width;
				col[i].type = COLUMN_WIDTH_FIXED;
			}
			min_width += col[i].min;
			max_width += col[i].max;
		}
	}

	/* allocate relative widths */
	spare_width = auto_width;
	for (i = 0; i != columns; i++) {
		if (col[i].type == COLUMN_WIDTH_RELATIVE)
			relative_sum += col[i].width;
		else if (col[i].type == COLUMN_WIDTH_FIXED)
			spare_width -= col[i].width;
		else
			spare_width -= col[i].min;
	}
	spare_width -= (columns + 1) * border_spacing_h;
	if (relative_sum != 0) {
		if (spare_width < 0)
			spare_width = 0;
		for (i = 0; i != columns; i++) {
			if (col[i].type == COLUMN_WIDTH_RELATIVE) {
				col[i].min = ceil(col[i].max =
						(float) spare_width
						* (float) col[i].width
						/ relative_sum);
				min_width += col[i].min;
				max_width += col[i].max;
			}
		}
	}
	min_width += (columns + 1) * border_spacing_h;
	max_width += (columns + 1) * border_spacing_h;

	if (table_width == AUTO && pct_table_width > max_width &&
	    max_width <= auto_width)
		/* sized for its percentage columns (see above): the other
		 * columns share the rest */
		table_width = pct_table_width;

	if (auto_width <= min_width) {
		/* not enough space: minimise column widths */
		for (i = 0; i < columns; i++) {
			col[i].width = col[i].min;
		}
		table_width = min_width;
	} else if (max_width <= auto_width) {
		/* more space than maximum width */
		if (table_width == AUTO) {
			/* for auto-width tables, make columns max width */
			for (i = 0; i < columns; i++) {
				col[i].width = col[i].max;
			}
			table_width = max_width;
		} else {
			/* for fixed-width tables, distribute the extra space
			 * too */
			unsigned int flexible_columns = 0;
			for (i = 0; i != columns; i++)
				if (col[i].type != COLUMN_WIDTH_FIXED)
					flexible_columns++;
			if (flexible_columns == 0) {
				int extra = (table_width - max_width) / columns;
				remainder = (table_width - max_width) -
						(extra * columns);
				for (i = 0; i != columns; i++) {
					col[i].width = col[i].max + extra;
					count -= remainder;
					if (count < 0) {
						col[i].width++;
						count += columns;
					}
				}

			} else {
				int extra = (table_width - max_width) /
						flexible_columns;
				remainder = (table_width - max_width) -
						(extra * flexible_columns);
				for (i = 0; i != columns; i++)
					if (col[i].type != COLUMN_WIDTH_FIXED) {
						col[i].width = col[i].max +
								extra;
						count -= remainder;
						if (count < 0) {
							col[i].width++;
							count += flexible_columns;
						}
					}
			}
		}
	} else {
		/* space between min and max: fill it exactly */
		float scale = (float) (auto_width - min_width) /
				(float) (max_width - min_width);
		/* fprintf(stderr, "filling, scale %f\n", scale); */
		for (i = 0; i < columns; i++) {
			col[i].width = col[i].min + (int) (0.5 +
					(col[i].max - col[i].min) * scale);
		}
		table_width = auto_width;
	}

	xs[0] = x = border_spacing_h;
	for (i = 0; i != columns; i++) {
		if (!col[i].positioned)
			x += col[i].width + border_spacing_h;
		xs[i + 1] = x;
		row_span[i] = 0;
		excess_y[i] = 0;
		row_span_cell[i] = 0;
	}

	/* position cells */
	table_height = border_spacing_v;
	for (row_group = table->children; row_group;
			row_group = row_group->next) {
		int row_group_height = 0;
		for (row = row_group->children; row; row = row->next) {
			int row_height = 0;

			htype = css_computed_height(row->style, &value, &unit);
			if (htype == CSS_HEIGHT_SET && unit != CSS_UNIT_PCT) {
				row_height = FIXTOINT(css_unit_len2device_px(
						row->style,
						&content->unit_len_ctx,
						value, unit));
			}
			for (c = row->children; c; c = c->next) {
				assert(c->style);
				c->width = xs[c->start_column + c->columns] -
						xs[c->start_column] -
						border_spacing_h -
						c->border[LEFT].width -
						c->padding[LEFT] -
						c->padding[RIGHT] -
						c->border[RIGHT].width;
				c->float_children = 0;
				c->cached_place_below_level = 0;

				c->height = AUTO;
				if (!layout_block_context(c, -1, content)) {
					free(col);
					free(excess_y);
					free(row_span);
					free(row_span_cell);
					free(xs);
					return false;
				}
				/* warning: c->descendant_y0 and
				 * c->descendant_y1 used as temporary storage
				 * until after vertical alignment is complete */
				c->descendant_y0 = c->height;
				c->descendant_y1 = c->padding[BOTTOM];

				htype = css_computed_height(c->style,
						&value, &unit);

				if (htype == CSS_HEIGHT_SET &&
						unit != CSS_UNIT_PCT) {
					/* some sites use height="1" or similar
					 * to attempt to make cells as small as
					 * possible, so treat it as a minimum */
					int h = FIXTOINT(css_unit_len2device_px(
							c->style,
							&content->unit_len_ctx,
							value, unit));
					if (c->height < h)
						c->height = h;
				}
				/* specified row height is treated as a minimum
				 */
				if (c->height < row_height)
					c->height = row_height;
				c->x = xs[c->start_column] +
						c->border[LEFT].width;
				c->y = c->border[TOP].width;
				for (i = 0; i != c->columns; i++) {
					row_span[c->start_column + i] = c->rows;
					excess_y[c->start_column + i] =
							c->border[TOP].width +
							c->padding[TOP] +
							c->height +
							c->padding[BOTTOM] +
							c->border[BOTTOM].width;
					row_span_cell[c->start_column + i] = 0;
				}
				row_span_cell[c->start_column] = c;
				c->padding[BOTTOM] = -border_spacing_v -
						c->border[TOP].width -
						c->padding[TOP] -
						c->height -
						c->border[BOTTOM].width;
			}
			for (i = 0; i != columns; i++)
				if (row_span[i] != 0)
					row_span[i]--;
				else
					row_span_cell[i] = 0;
			if (row->next || row_group->next) {
				/* row height is greatest excess of a cell
				 * which ends in this row */
				for (i = 0; i != columns; i++)
					if (row_span[i] == 0 && row_height <
							excess_y[i])
						row_height = excess_y[i];
			} else {
				/* except in the last row */
				for (i = 0; i != columns; i++)
					if (row_height < excess_y[i])
						row_height = excess_y[i];
			}
			for (i = 0; i != columns; i++) {
				if (row_height < excess_y[i])
					excess_y[i] -= row_height;
				else
					excess_y[i] = 0;
				if (row_span_cell[i] != 0)
					row_span_cell[i]->padding[BOTTOM] +=
							row_height +
							border_spacing_v;
			}

			row->x = 0;
			row->y = row_group_height;
			row->width = table_width;
			row->height = row_height;
			row_group_height += row_height + border_spacing_v;
		}
		row_group->x = 0;
		row_group->y = table_height;
		row_group->width = table_width;
		row_group->height = row_group_height;
		table_height += row_group_height;
	}
	/* Table height is either the height of the contents, or specified
	 * height if greater */
	if (min_height > table_height)
		layout_table_share_height(table, min_height - table_height);
	table_height = max(table_height, min_height);

	/* perform vertical alignment */
	for (row_group = table->children; row_group;
			row_group = row_group->next) {
		for (row = row_group->children; row; row = row->next) {
			for (c = row->children; c; c = c->next) {
				enum css_vertical_align_e vertical_align;

				/* unextended bottom padding is in
				 * c->descendant_y1, and unextended
				 * cell height is in c->descendant_y0 */
				spare_height = (c->padding[BOTTOM] -
						c->descendant_y1) +
						(c->height - c->descendant_y0);

				vertical_align = css_computed_vertical_align(
						c->style, &value, &unit);

				switch (vertical_align) {
				case CSS_VERTICAL_ALIGN_SUB:
				case CSS_VERTICAL_ALIGN_SUPER:
				case CSS_VERTICAL_ALIGN_TEXT_TOP:
				case CSS_VERTICAL_ALIGN_TEXT_BOTTOM:
				case CSS_VERTICAL_ALIGN_SET:
				case CSS_VERTICAL_ALIGN_BASELINE:
					/* todo: baseline alignment, for now
					 * just use ALIGN_TOP */
				case CSS_VERTICAL_ALIGN_TOP:
					break;
				case CSS_VERTICAL_ALIGN_MIDDLE:
					c->padding[TOP] += spare_height / 2;
					c->padding[BOTTOM] -= spare_height / 2;
					layout_move_children(c, 0,
							spare_height / 2);
					break;
				case CSS_VERTICAL_ALIGN_BOTTOM:
					c->padding[TOP] += spare_height;
					c->padding[BOTTOM] -= spare_height;
					layout_move_children(c, 0,
							spare_height);
					break;
				case CSS_VERTICAL_ALIGN_INHERIT:
					assert(0);
					break;
				}
			}
		}
	}

	/* Top and bottom margins of 'auto' are set to 0.  CSS2.1 10.6.3 */
	if (table->margin[TOP] == AUTO)
		table->margin[TOP] = 0;
	if (table->margin[BOTTOM] == AUTO)
		table->margin[BOTTOM] = 0;

	free(col);
	free(excess_y);
	free(row_span);
	free(row_span_cell);
	free(xs);

	table->width = table_width;
	table->height = table_height;

	return true;
}


/**
 * Manimpulate box height according to CSS min-height and max-height properties
 *
 * \param  unit_len_ctx      CSS length conversion context for document.
 * \param  box		block to modify with any min-height or max-height
 * \param  container	containing block for absolutely positioned elements, or
 *			NULL for non absolutely positioned elements.
 * \return		whether the height has been changed
 */
static bool layout_apply_minmax_height(
		const css_unit_ctx *unit_len_ctx,
		struct box *box,
		struct box *container)
{
	int h, not_content = 0;
	struct box *containing_block = NULL;
	bool updated = false;

	/* Find containing block for percentage heights */
	if (box->style != NULL && css_computed_position(box->style) ==
			CSS_POSITION_ABSOLUTE) {
		/* Box is absolutely positioned */
		assert(container);
		containing_block = container;
	} else if (box->float_container && box->style != NULL &&
			(css_computed_float(box->style) == CSS_FLOAT_LEFT ||
			 css_computed_float(box->style) == CSS_FLOAT_RIGHT)) {
		/* Box is a float */
		assert(box->parent && box->parent->parent &&
				box->parent->parent->parent);
		containing_block = box->parent->parent->parent;
	} else if (box->parent && box->parent->type != BOX_INLINE_CONTAINER) {
		/* Box is a block level element */
		containing_block = box->parent;
	} else if (box->parent && box->parent->type == BOX_INLINE_CONTAINER) {
		/* Box is an inline block */
		assert(box->parent->parent);
		containing_block = box->parent->parent;
	}

	/* box-sizing: border-box: the limits include padding and border */
	if (box->style && box->type != BOX_TABLE &&
			css_computed_box_sizing(box->style) ==
				CSS_BOX_SIZING_BORDER_BOX)
		not_content = box->padding[TOP] + box->padding[BOTTOM] +
				box->border[TOP].width +
				box->border[BOTTOM].width;

	if (box->style) {
		enum css_height_e htype = CSS_HEIGHT_AUTO;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		if (containing_block) {
			htype = css_computed_height(containing_block->style,
					&value, &unit);
		}

		/* max-height */
		if (css_computed_max_height(box->style, &value, &unit) ==
				CSS_MAX_HEIGHT_SET) {
			if (unit == CSS_UNIT_PCT) {
				if (containing_block &&
					containing_block->height != AUTO &&
					(css_computed_position(box->style) ==
							CSS_POSITION_ABSOLUTE ||
						htype == CSS_HEIGHT_SET ||
						(containing_block->flags &
						 DEFINITE_H))) {
					/* Box is absolutely positioned or its
					 * containing block has a valid
					 * specified height. (CSS 2.1
					 * Section 10.5) */
					h = lh__pct(unit_len_ctx, box->style, value,
						containing_block->height, true) -
						not_content;
					if (h < 0)
					h = 0;
				if (h < box->height) {
						box->height = h;
						updated = true;
					}
				}
			} else {
				h = FIXTOINT(css_unit_len2device_px(
						box->style, unit_len_ctx,
						value, unit)) - not_content;
				if (h < 0)
					h = 0;
				if (h < box->height) {
					box->height = h;
					updated = true;
				}
			}
		}

		/* min-height */
		if (ns_computed_min_height(box->style, &value, &unit) ==
				CSS_MIN_HEIGHT_SET) {
			if (unit == CSS_UNIT_PCT) {
				if (containing_block &&
					containing_block->height != AUTO &&
					(css_computed_position(box->style) ==
							CSS_POSITION_ABSOLUTE ||
						htype == CSS_HEIGHT_SET ||
						(containing_block->flags &
						 DEFINITE_H))) {
					/* Box is absolutely positioned or its
					 * containing block has a valid
					 * specified height. (CSS 2.1
					 * Section 10.5) */
					h = lh__pct(unit_len_ctx, box->style, value,
						containing_block->height, true) -
						not_content;
					if (h > box->height) {
						box->height = h;
						updated = true;
					}
				}
			} else {
				h = FIXTOINT(css_unit_len2device_px(
						box->style, unit_len_ctx,
						value, unit)) - not_content;
				if (h > box->height) {
					box->height = h;
					updated = true;
				}
			}
		}
	}
	return updated;
}


/**
 * Layout a block which contains an object.
 *
 * \param  block  box of type BLOCK, INLINE_BLOCK, TABLE, or TABLE_CELL
 * \return  true on success, false on memory exhaustion
 */
static bool layout_block_object(struct box *block)
{
	assert(block);
	assert(block->type == BOX_BLOCK ||
			block->type == BOX_FLEX ||
			block->type == BOX_INLINE_BLOCK ||
			block->type == BOX_INLINE_FLEX ||
			block->type == BOX_TABLE ||
			block->type == BOX_TABLE_CELL);
	assert(block->object);

	NSLOG(layout, DEBUG,  "block %p, object %p, width %i", block,
	      hlcache_handle_get_url(block->object), block->width);

	if (content_can_reformat(block->object)) {
		/* an HTML object is laid out to its width (its height
		 * follows); an image (SVG) is drawn into its box: give it
		 * the box's height too, or it is fitted into one pixel */
		int h = 1;
		if (content_get_type(block->object) != CONTENT_HTML &&
				block->height != AUTO && block->height > 0)
			h = block->height;
		content_reformat(block->object, false, block->width, h);
	} else {
		/* Non-HTML objects */
		/* this case handled already in
		 * layout_block_find_dimensions() */
	}

	return true;
}


/**
 * Insert a float into a container.
 *
 * \param  cont	  block formatting context block, used to contain float
 * \param  b      box to add to float
 *
 * This sorts floats in order of descending bottom edges.
 */
static void add_float_to_container(struct box *cont, struct box *b)
{
	struct box *box = cont->float_children;
	int b_bottom = b->y + b->height;

	assert(b->type == BOX_FLOAT_LEFT || b->type == BOX_FLOAT_RIGHT);

	if (box == NULL) {
		/* No other float children */
		b->next_float = NULL;
		cont->float_children = b;
		return;
	} else if (b_bottom >= box->y + box->height) {
		/* Goes at start of list */
		b->next_float = cont->float_children;
		cont->float_children = b;
	} else {
		struct box *prev = NULL;
		while (box != NULL && b_bottom < box->y + box->height) {
			prev = box;
			box = box->next_float;
		}
		if (prev != NULL) {
			b->next_float = prev->next_float;
			prev->next_float = b;
		}
	}
}


/**
 * Split a text box.
 *
 * \param  content     memory pool for any new boxes
 * \param  fstyle      style for text in text box
 * \param  split_box   box with text to split
 * \param  new_length  new length for text in split_box, after splitting
 * \param  new_width   new width for text in split_box, after splitting
 * \return  true on success, false on memory exhaustion
 *
 * A new box is created and inserted into the box tree after split_box,
 * containing the text after new_length excluding the initial space character.
 */
/**
 * Find where to break text that may be broken inside words.
 *
 * \param avail  width the text has to fit in
 * \param alone  nothing else is on the line, so something must be placed
 * \param split  updated to the length to keep, 0 to put all on the next line
 * \param w      updated to the width of that length
 */
static void
layout_text_find_break(const struct gui_layout_table *font_func,
		       const plot_font_style_t *fstyle,
		       const struct box *b,
		       enum text_break mode,
		       int avail,
		       bool alone,
		       size_t *split,
		       int *w)
{
	size_t fit = 0, s;
	int actual;

	if (avail > 0)
		font_func->position(fstyle, b->text, b->length, avail,
				&fit, &actual);
	if (fit > b->length)
		fit = b->length;

	s = fit;
	if (mode != TEXT_BREAK_ALL) {
		/* a break at a space comes first */
		if (s < b->length)
			while (s > 0 && b->text[s] != ' ')
				s--;
		if (s == 0 && alone)
			s = fit;
	} else if (s > 1 && s < b->length && b->text[s] != ' ' &&
		   b->text[s - 1] == ' ') {
		/* the space goes with the break */
		s--;
	}
	if (s == 0 && alone)
		s = utf8_next(b->text, b->length, 0);

	*split = s;
	*w = b->width;
	if (s != 0)
		font_func->width(fstyle, b->text, s, w);
}

static bool
layout_text_box_split(html_content *content,
		      plot_font_style_t *fstyle,
		      struct box *split_box,
		      size_t new_length,
		      int new_width)
{
	int space_width = split_box->space;
	struct box *c2;
	const struct gui_layout_table *font_func = content->font_func;
	bool space = (split_box->text[new_length] == ' ');
	int used_length = new_length + (space ? 1 : 0);

	if ((space && space_width == 0) || space_width == UNKNOWN_WIDTH) {
		/* We're need to add a space, and we don't know how big
		 * it's to be, OR we have a space of unknown width anyway;
		 * Calculate space width */
		font_func->width(fstyle, " ", 1, &space_width);
	}

	if (split_box->space == UNKNOWN_WIDTH)
		split_box->space = space_width;
	if (!space)
		space_width = 0;

	/* Create clone of split_box, c2 */
	c2 = talloc_memdup(content->bctx, split_box, sizeof *c2);
	if (!c2)
		return false;
	c2->flags |= CLONE;

	/* Set remaining text in c2 */
	c2->text += used_length;

	/* Set c2 according to the remaining text */
	c2->width -= new_width + space_width;
	c2->flags &= ~MEASURED; /* width has been estimated */
	c2->length = split_box->length - used_length;

	/* Update split_box for its reduced text */
	split_box->width = new_width;
	split_box->flags |= MEASURED;
	split_box->length = new_length;
	split_box->space = space_width;

	/* Insert c2 into box list */
	c2->next = split_box->next;
	split_box->next = c2;
	c2->prev = split_box;
	if (c2->next)
		c2->next->prev = c2;
	else
		c2->parent->last = c2;

	NSLOG(layout, DEBUG,
	      "split_box %p len: %" PRIsizet " \"%.*s\"",
	      split_box,
	      split_box->length,
	      (int)split_box->length,
	      split_box->text);
	NSLOG(layout, DEBUG,
	      "  new_box %p len: %" PRIsizet " \"%.*s\"",
	      c2,
	      c2->length,
	      (int)c2->length,
	      c2->text);

	return true;
}


/**
 * Compute dimensions of box, margins, paddings, and borders for a floating
 * element using shrink-to-fit. Also used for inline-blocks.
 *
 * \param  unit_len_ctx          CSS length conversion context for document.
 * \param  available_width  Max width available in pixels
 * \param  style	    Box's style
 * \param  box		    Box for which to find dimensions
 *				Box margins, borders, paddings, width and
 *				height are updated.
 */
static void
layout_float_find_dimensions(
		const css_unit_ctx *unit_len_ctx,
		int available_width,
		const css_computed_style *style,
		struct box *box)
{
	int width, height, max_width, min_width, max_height, min_height;
	int *margin = box->margin;
	int *padding = box->padding;
	struct box_border *border = box->border;
	enum css_overflow_e overflow_x = (box->flags & VIEWPORT_OVERFLOW) ?
			CSS_OVERFLOW_VISIBLE : css_computed_overflow_x(style);
	enum css_overflow_e overflow_y = (box->flags & VIEWPORT_OVERFLOW) ?
			CSS_OVERFLOW_VISIBLE : css_computed_overflow_y(style);
	int scrollbar_width_x =
			(overflow_x == CSS_OVERFLOW_SCROLL ||
			 overflow_x == CSS_OVERFLOW_AUTO) ?
			SCROLLBAR_WIDTH : 0;
	int scrollbar_width_y =
			(overflow_y == CSS_OVERFLOW_SCROLL ||
			 overflow_y == CSS_OVERFLOW_AUTO) ?
			SCROLLBAR_WIDTH : 0;

	layout_find_dimensions(unit_len_ctx, available_width, -1, box, style,
			&width, &height, &max_width, &min_width,
			&max_height, &min_height, margin, padding, border);

	if (margin[LEFT] == AUTO)
		margin[LEFT] = 0;
	if (margin[RIGHT] == AUTO)
		margin[RIGHT] = 0;

	if (box->gadget == NULL) {
		padding[RIGHT] += scrollbar_width_y;
		padding[BOTTOM] += scrollbar_width_x;
	}

	if (layout_box_is_replaced(box)) {
		/* Floating replaced element, with intrinsic width or height.
		 * See 10.3.6 and 10.6.2 */
		layout_get_object_dimensions(box, max(available_width -
				margin[LEFT] - margin[RIGHT] -
				border[LEFT].width - border[RIGHT].width -
				padding[LEFT] - padding[RIGHT], 0),
				&width, &height,
				min_width, max_width, min_height, max_height);
	} else if (box->gadget && (box->gadget->type == GADGET_TEXTBOX ||
			box->gadget->type == GADGET_PASSWORD ||
			box->gadget->type == GADGET_FILE ||
			box->gadget->type == GADGET_TEXTAREA)) {
		css_fixed size = 0;
		css_unit unit = CSS_UNIT_EM;

		/* Give sensible dimensions to gadgets, with auto width/height,
		 * that don't shrink to fit contained text. */
		assert(box->style);

		if (box->gadget->type == GADGET_TEXTBOX ||
				box->gadget->type == GADGET_PASSWORD ||
				box->gadget->type == GADGET_FILE) {
			if (width == AUTO) {
				size = INTTOFIX(box->gadget->type ==
						GADGET_FILE ? 17 : 10);
				width = FIXTOINT(css_unit_len2device_px(
						box->style, unit_len_ctx,
						size, unit));
			}
			if (box->gadget->type == GADGET_FILE &&
					height == AUTO) {
				size = FLTTOFIX(1.5);
				height = FIXTOINT(css_unit_len2device_px(
						box->style, unit_len_ctx,
						size, unit));
			}
		}
		if (box->gadget->type == GADGET_TEXTAREA) {
			if (width == AUTO) {
				size = INTTOFIX(10);
				width = FIXTOINT(css_unit_len2device_px(
						box->style, unit_len_ctx,
						size, unit));
			}
			if (height == AUTO) {
				size = INTTOFIX(4);
				height = FIXTOINT(css_unit_len2device_px(
						box->style, unit_len_ctx,
						size, unit));
			}
		}
	} else if (width == AUTO) {
		/* CSS 2.1 section 10.3.5 */
		width = min(max(box->min_width, available_width),
				box->max_width);

		/* width includes margin, borders and padding */
		if (width == available_width) {
			width -= box->margin[LEFT] + box->border[LEFT].width +
					box->padding[LEFT] +
					box->padding[RIGHT] +
					box->border[RIGHT].width +
					box->margin[RIGHT];
		} else {
			/* width was obtained from a min_width or max_width
			 * value, so need to use the same method for calculating
			 * mbp as was used in layout_minmax_block() */
			int fixed = 0;
			float frac = 0;
			calculate_mbp_width(unit_len_ctx, box->style, LEFT,
					true, true, true, &fixed, &frac);
			calculate_mbp_width(unit_len_ctx, box->style, RIGHT,
					true, true, true, &fixed, &frac);
			if (fixed < 0)
				fixed = 0;

			width -= fixed;
		}

		if (max_width >= 0 && width > max_width) width = max_width;
		if (min_width >  0 && width < min_width) width = min_width;

	} else {
		if (max_width >= 0 && width > max_width) width = max_width;
		if (min_width >  0 && width < min_width) width = min_width;
		width -= scrollbar_width_y;
	}

	box->width = width;
	box->height = height;

	if (margin[TOP] == AUTO)
		margin[TOP] = 0;
	if (margin[BOTTOM] == AUTO)
		margin[BOTTOM] = 0;
}


/**
 * Layout the contents of a float or inline block.
 *
 * \param  b	  float or inline block box
 * \param  width  available width
 * \param  content  memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 */
static bool layout_float(struct box *b, int width, html_content *content);

/* The run over a line container under way.  A box can come up for several
 * lines before one has room for it: it is laid out for the first only, or the
 * work would double with every such box that is inside another. */
static unsigned int layout_inline_run;

static bool layout_float_once(struct box *b, int width, html_content *content)
{
	if (b->laid_run == layout_inline_run && layout_inline_run != 0)
		return true;
	if (!layout_float(b, width, content))
		return false;
	b->laid_run = layout_inline_run;
	return true;
}

static bool layout_float(struct box *b, int width, html_content *content)
{
	assert(b->type == BOX_TABLE ||
	       b->type == BOX_BLOCK ||
	       b->type == BOX_INLINE_BLOCK ||
	       b->type == BOX_FLEX ||
	       b->type == BOX_INLINE_FLEX);
	layout_float_find_dimensions(&content->unit_len_ctx, width, b->style, b);
	if (b->type == BOX_TABLE || b->type == BOX_INLINE_FLEX ||
	    b->type == BOX_FLEX) {
		if (b->type == BOX_TABLE) {
			if (!layout_table(b, width, content))
				return false;
		} else {
			if (!layout_flex(b, width, content))
				return false;
		}
		if (b->margin[LEFT] == AUTO)
			b->margin[LEFT] = 0;
		if (b->margin[RIGHT] == AUTO)
			b->margin[RIGHT] = 0;
		if (b->margin[TOP] == AUTO)
			b->margin[TOP] = 0;
		if (b->margin[BOTTOM] == AUTO)
			b->margin[BOTTOM] = 0;
	} else {
		return layout_block_context(b, -1, content);
	}
	return true;
}


/**
 * Position a float in the first available space.
 *
 * \param  c	  float box to position
 * \param  width  available width
 * \param  cx	  x coordinate relative to cont to place float right of
 * \param  y	  y coordinate relative to cont to place float below
 * \param  cont	  ancestor box which defines horizontal space, for floats
 */
static void
place_float_below(struct box *c, int width, int cx, int y, struct box *cont)
{
	int x0, x1, yy;
	struct box *left;
	struct box *right;

	yy = y > cont->cached_place_below_level ?
			y : cont->cached_place_below_level;

	NSLOG(layout, DEBUG,
	      "c %p, width %i, cx %i, y %i, cont %p", c,
	      width, cx, y, cont);

	do {
		y = yy;
		x0 = cx;
		x1 = cx + width;
		find_sides(cont->float_children, y, y + c->height, &x0, &x1,
				&left, &right);
		if (left != 0 && right != 0) {
			yy = (left->y + left->height <
					right->y + right->height ?
					left->y + left->height :
					right->y + right->height);
		} else if (left == 0 && right != 0) {
			yy = right->y + right->height;
		} else if (left != 0 && right == 0) {
			yy = left->y + left->height;
		}
	} while ((left != 0 || right != 0) && (c->width > x1 - x0));

	if (c->type == BOX_FLOAT_LEFT) {
		c->x = x0;
	} else {
		c->x = x1 - c->width;
	}
	c->y = y;
	cont->cached_place_below_level = y;
}


/**
 * Calculate line height from a style.
 */
static int line_height(
		const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style)
{
	enum css_line_height_e lhtype;
	css_fixed lhvalue = 0;
	css_unit lhunit = CSS_UNIT_PX;
	css_fixed line_height;

	assert(style);

	lhtype = css_computed_line_height(style, &lhvalue, &lhunit);
	if (lhtype == CSS_LINE_HEIGHT_NORMAL) {
		/* Normal => use a constant of 1.3 * font-size */
		lhvalue = FLTTOFIX(1.3);
		lhtype = CSS_LINE_HEIGHT_NUMBER;
	}

	if (lhtype == CSS_LINE_HEIGHT_NUMBER ||
			lhunit == CSS_UNIT_PCT) {
		line_height = css_unit_len2device_px(style, unit_len_ctx,
				lhvalue, CSS_UNIT_EM);

		if (lhtype != CSS_LINE_HEIGHT_NUMBER)
			line_height = FDIV(line_height, F_100);
	} else {
		assert(lhunit != CSS_UNIT_PCT);

		line_height = css_unit_len2device_px(style, unit_len_ctx,
				lhvalue, lhunit);
	}

	return FIXTOINT(line_height);
}


/**
 * Position a line of boxes in inline formatting context.
 *
 * \param  first   box at start of line
 * \param  width   available width on input, updated with actual width on output
 *                 (may be incorrect if the line gets split?)
 * \param  y	   coordinate of top of line, updated on exit to bottom
 * \param  cx	   coordinate of left of line relative to cont
 * \param  cy	   coordinate of top of line relative to cont
 * \param  cont	   ancestor box which defines horizontal space, for floats
 * \param  indent  apply any first-line indent
 * \param  has_text_children  at least one TEXT in the inline_container
 * \param  next_box  updated to first box for next line, or 0 at end
 * \param  content  memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 */

#define LAYOUT_NO_BASELINE INT_MIN

/** text ascent of an inline/text box of the given height (its line height) */
static int layout_text_ascent(const css_unit_ctx *ctx, const struct box *b)
{
	int fs = FIXTOINT(css_unit_len2device_px(b->style, ctx, INTTOFIX(1),
			CSS_UNIT_EM));
	return lh__text_baseline(b->height, fs);
}

static int layout_line_baseline(const css_unit_ctx *ctx,
		const struct box *lines, bool last);

/**
 * First or last baseline of a box, relative to its padding edge (its x, y),
 * or LAYOUT_NO_BASELINE: that of the first or last line in it (CSS 2.1
 * 10.8.1), descending only a few levels.
 */
static int layout_box_baseline(const css_unit_ctx *ctx, const struct box *b,
		bool last, int depth)
{
	const struct box *c;

	if (depth > 8)
		return LAYOUT_NO_BASELINE;
	/* a one-line text input draws its text in its middle */
	if (b->gadget != NULL && b->style != NULL &&
			(b->gadget->type == GADGET_TEXTBOX ||
			 b->gadget->type == GADGET_PASSWORD))
		return b->padding[TOP] + layout_text_ascent(ctx, b);
	for (c = last ? b->last : b->children; c != NULL;
			c = last ? c->prev : c->next) {
		int bl;
		if (c->style != NULL && (css_computed_position(c->style) ==
					CSS_POSITION_ABSOLUTE ||
				css_computed_position(c->style) ==
					CSS_POSITION_FIXED ||
				css_computed_float(c->style) == CSS_FLOAT_LEFT ||
				css_computed_float(c->style) == CSS_FLOAT_RIGHT))
			continue;
		switch (c->type) {
		case BOX_TEXT:
			if (c->style == NULL || c->height <= 0 || c->text == NULL ||
					c->length == 0)
				continue;
			return c->y + layout_text_ascent(ctx, c);
		case BOX_INLINE:
			if (lh__box_is_replace(c))
				return c->y + c->padding[TOP] + c->height +
						c->padding[BOTTOM];
			continue;
		case BOX_INLINE_CONTAINER:
			bl = layout_line_baseline(ctx, c, last);
			if (bl != LAYOUT_NO_BASELINE)
				return c->y + bl;
			continue;
		case BOX_BLOCK:
		case BOX_FLEX:
		case BOX_INLINE_BLOCK:
		case BOX_INLINE_FLEX:
			if (c->type == BOX_INLINE_BLOCK && c->style != NULL &&
					c->gadget == NULL &&
					box_overflow_y(c) !=
						CSS_OVERFLOW_VISIBLE)
				return c->y + c->padding[TOP] + c->height +
					c->padding[BOTTOM] +
					c->border[BOTTOM].width +
					c->margin[BOTTOM];
			bl = layout_box_baseline(ctx, c,
					last && c->type != BOX_FLEX, depth + 1);
			if (bl != LAYOUT_NO_BASELINE)
				return c->y + bl;
			continue;
		default:
			continue;
		}
	}
	return LAYOUT_NO_BASELINE;
}

/* Whether white-space forbids every break in the line from this box on.
 * Lines with floats keep the general path, which moves them down. */
static bool layout_line_unbreakable(const struct box *first)
{
	const struct box *b;
	uint8_t ws = css_computed_white_space(first->parent->parent->style);

	if (ws != CSS_WHITE_SPACE_NOWRAP && ws != CSS_WHITE_SPACE_PRE)
		return false;
	for (b = first; b != NULL && b->type != BOX_BR; b = b->next) {
		if (b->type == BOX_FLOAT_LEFT || b->type == BOX_FLOAT_RIGHT)
			return false;
		if (b->style == NULL || (b->type != BOX_TEXT &&
				b->type != BOX_INLINE))
			continue;
		ws = css_computed_white_space(b->style);
		if (ws != CSS_WHITE_SPACE_NOWRAP && ws != CSS_WHITE_SPACE_PRE)
			return false;
	}
	return true;
}

/** The kinds of box vertical alignment tells apart */
enum layout_valign_kind {
	VALIGN_SKIP,	/**< floats and positioned boxes: not in the line */
	VALIGN_INLINE,	/**< inline starts and ends, breaks: placed only */
	VALIGN_TEXT,	/**< text */
	VALIGN_ATOMIC	/**< inline-blocks and replaced boxes */
};

static enum layout_valign_kind layout_valign_kind(const struct box *d)
{
	switch (d->type) {
	case BOX_TEXT:
		if (d->object == NULL)
			return VALIGN_TEXT;
		return VALIGN_ATOMIC;
	case BOX_BR:
	case BOX_INLINE_END:
		return VALIGN_INLINE;
	case BOX_INLINE:
		return lh__box_is_replace(d) || (d->flags & (IFRAME |
				REPLACE_DIM)) ? VALIGN_ATOMIC : VALIGN_INLINE;
	case BOX_INLINE_BLOCK:
	case BOX_INLINE_FLEX:
		if (d->style != NULL && lh__box_is_absolute(d))
			return VALIGN_SKIP;
		return VALIGN_ATOMIC;
	default:
		return VALIGN_SKIP;
	}
}

static int layout_margin_height(const struct box *d)
{
	return d->margin[TOP] + d->border[TOP].width + d->padding[TOP] +
			d->height + d->padding[BOTTOM] +
			d->border[BOTTOM].width + d->margin[BOTTOM];
}

/** An inline-level box's baseline, from the top of its margin box */
static int layout_atomic_ascent(const css_unit_ctx *ctx, const struct box *d)
{
	int bl = LAYOUT_NO_BASELINE;

	if ((d->type == BOX_INLINE_BLOCK || d->type == BOX_INLINE_FLEX) &&
			d->style != NULL && d->object == NULL &&
			(d->gadget != NULL ||
			 box_overflow_y(d) ==
				CSS_OVERFLOW_VISIBLE))
		bl = layout_box_baseline(ctx, d, d->type == BOX_INLINE_BLOCK &&
				(d->gadget == NULL ||
				 d->gadget->type != GADGET_TEXTAREA), 0);
	if (bl == LAYOUT_NO_BASELINE)
		/* none, as for an image: its bottom margin edge */
		return layout_margin_height(d);
	return d->margin[TOP] + d->border[TOP].width + bl;
}

/* exported interface documented in html/layout_internal.h */
int layout_item_baseline(const css_unit_ctx *ctx, const struct box *b)
{
	int bl = b->object == NULL ? layout_box_baseline(ctx, b,
			false, 0) :
			LAYOUT_NO_BASELINE;
	int top = lh__non_auto_margin(b, TOP) + b->border[TOP].width;

	if (bl == LAYOUT_NO_BASELINE)
		/* none: its bottom border edge */
		return top + b->padding[TOP] + b->height +
				b->padding[BOTTOM] + b->border[BOTTOM].width;
	return top + bl;
}

/**
 * How far a box's top is above the line's baseline.
 *
 * \param  ctx   length conversion context
 * \param  d     box to place
 * \param  kind  what it is
 * \param  ps    style of the block the line is in
 * \param  pfs   its font size
 * \param[out] edge  -1 for a box aligned to the line's top, 1 to its
 *                   bottom, else 0
 */
static int layout_valign_ascent(const css_unit_ctx *ctx, const struct box *d,
		enum layout_valign_kind kind, const css_computed_style *ps,
		int pfs, int *edge)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;
	int height, ascent;

	*edge = 0;
	if (kind == VALIGN_ATOMIC) {
		height = layout_margin_height(d);
		ascent = layout_atomic_ascent(ctx, d);
	} else {
		height = d->height;
		ascent = d->style != NULL ? layout_text_ascent(ctx, d) :
				lh__text_baseline(height, pfs);
	}
	/* a block's own text has the block's style, whose vertical-align is
	 * for the block (a table cell, an inline-block), not for its text */
	if (d->style == NULL || (kind != VALIGN_ATOMIC && d->style == ps))
		return ascent;

	switch (css_computed_vertical_align(d->style, &value, &unit)) {
	case CSS_VERTICAL_ALIGN_SUPER:
		return ascent + pfs / 3;
	case CSS_VERTICAL_ALIGN_SUB:
		return ascent - pfs / 5;
	case CSS_VERTICAL_ALIGN_TOP:
		*edge = -1;
		return ascent;
	case CSS_VERTICAL_ALIGN_BOTTOM:
		*edge = 1;
		return ascent;
	case CSS_VERTICAL_ALIGN_TEXT_TOP:
		return lh__text_baseline(pfs, pfs);
	case CSS_VERTICAL_ALIGN_TEXT_BOTTOM:
		return height - (pfs - lh__text_baseline(pfs, pfs));
	case CSS_VERTICAL_ALIGN_MIDDLE:
		/* its middle half an x-height above the baseline */
		return height / 2 + pfs / 4;
	case CSS_VERTICAL_ALIGN_SET:
		if (unit == CSS_UNIT_PCT)
			return ascent + FIXTOINT(FDIV(FMUL(value, INTTOFIX(
					line_height(ctx, d->style))), F_100));
		return ascent + FIXTOINT(css_unit_len2device_px(d->style,
				ctx, value, unit));
	default:
		return ascent;
	}
}

/**
 * The baseline that the first or last line of an inline container was laid
 * out on, from the container's top, or LAYOUT_NO_BASELINE.  Any box in the
 * line tells, as its vertical-align says how far above it that is: a link
 * may start with an icon that is centred on its text.
 */
static int layout_line_baseline(const css_unit_ctx *ctx,
		const struct box *lines, bool last)
{
	const struct box *d;
	const css_computed_style *ps = lines->parent->style;
	int bl = LAYOUT_NO_BASELINE;
	bool found = false;	/* in this line */
	int pfs;

	if (ps == NULL)
		return LAYOUT_NO_BASELINE;
	pfs = FIXTOINT(css_unit_len2device_px(ps, ctx, INTTOFIX(1),
			CSS_UNIT_EM));

	for (d = lines->children; d != NULL; d = d->next) {
		enum layout_valign_kind kind = layout_valign_kind(d);
		int a, edge;

		if (d->flags & NEW_LINE)
			found = false;
		if (found || (kind != VALIGN_TEXT && kind != VALIGN_ATOMIC))
			continue;
		if (kind == VALIGN_TEXT && (d->style == NULL ||
				d->height <= 0 || d->text == NULL ||
				d->length == 0))
			continue;
		a = layout_valign_ascent(ctx, d, kind, ps, pfs, &edge);
		if (edge != 0) {
			/* at the line's top or bottom: says nothing, but is
			 * better than nothing */
			if (bl == LAYOUT_NO_BASELINE)
				bl = d->y + d->padding[TOP] + d->height +
						d->padding[BOTTOM];
			continue;
		}
		if (kind == VALIGN_ATOMIC)
			a -= d->margin[TOP] + d->border[TOP].width;
		else
			a += d->padding[TOP];
		bl = d->y + a;
		if (!last)
			return bl;
		found = true;
	}
	return bl;
}

/**
 * Align the boxes of a line vertically (CSS 2.1 10.8).
 *
 * \param  ctx    length conversion context
 * \param  first  first box of the line
 * \param  end    box after the last one
 * \param  y      top of the line
 * \param  ps     style of the block the line is in
 * \param  strut  whether the line is at least the block's line-height
 * \return the line's height
 */
static int layout_line_valign(const css_unit_ctx *ctx, struct box *first,
		struct box *end, int y, const css_computed_style *ps,
		bool strut)
{
	struct box *d;
	int above = INT_MIN, below = INT_MIN; /* extent from the baseline */
	int height, base, edge, edge_height = 0;
	int pfs = FIXTOINT(css_unit_len2device_px(ps, ctx, INTTOFIX(1),
			CSS_UNIT_EM));

	if (strut) {
		int lh = line_height(ctx, ps);
		above = lh__text_baseline(lh, pfs);
		below = lh - above;
	}

	for (d = first; d != end; d = d->next) {
		enum layout_valign_kind kind = layout_valign_kind(d);
		int a, h;

		if (kind != VALIGN_TEXT && kind != VALIGN_ATOMIC)
			continue;
		h = kind == VALIGN_ATOMIC ? layout_margin_height(d) : d->height;
		a = layout_valign_ascent(ctx, d, kind, ps, pfs, &edge);
		if (edge != 0) {
			if (h > edge_height)
				edge_height = h;
			continue;
		}
		if (a > above)
			above = a;
		if (h - a > below)
			below = h - a;
	}

	if (above == INT_MIN)
		above = below = 0;
	height = above + below;
	if (height < edge_height)
		height = edge_height;
	base = above;

	for (d = first; d != end; d = d->next) {
		enum layout_valign_kind kind = layout_valign_kind(d);
		int a, h, top;

		if (kind == VALIGN_SKIP)
			continue;
		h = kind == VALIGN_ATOMIC ? layout_margin_height(d) : d->height;
		a = layout_valign_ascent(ctx, d, kind, ps, pfs, &edge);
		top = edge < 0 ? 0 : edge > 0 ? height - h : base - a;
		if (kind == VALIGN_ATOMIC)
			d->y = y + top + d->margin[TOP] + d->border[TOP].width;
		else
			d->y = y + top - d->padding[TOP];
	}
	return height;
}

/**
 * Whether a line has nothing in it that shows: it then has no height (CSS 2.1
 * 9.4.2).  What is left after a br at the end of an inline is one.
 */
static bool layout_line_empty(const struct box *first, const struct box *end)
{
	const struct box *d;

	for (d = first; d != end; d = d->next) {
		switch (layout_valign_kind(d)) {
		case VALIGN_SKIP:
			continue;
		case VALIGN_ATOMIC:
			return false;
		case VALIGN_TEXT:
			if (d->length > 1 || (d->length == 1 &&
					d->text[0] != ' '))
				return false;
			break;
		case VALIGN_INLINE:
			if (d->type == BOX_BR ||
			    d->margin[LEFT] != 0 || d->margin[RIGHT] != 0 ||
			    d->padding[LEFT] != 0 || d->padding[RIGHT] != 0 ||
			    d->border[LEFT].width != 0 ||
			    d->border[RIGHT].width != 0)
				return false;
			break;
		}
		if (d->style != NULL) {
			uint8_t ws = css_computed_white_space(d->style);
			if (ws != CSS_WHITE_SPACE_NORMAL &&
			    ws != CSS_WHITE_SPACE_NOWRAP)
				return false;
		}
	}
	return true;
}

static bool
layout_line(struct box *first,
	    int *width,
	    int *y,
	    int cx,
	    int cy,
	    struct box *cont,
	    bool indent,
	    bool has_text_children,
	    html_content *content,
	    struct box **next_box)
{
	int height, used_height;
	int x0 = 0;
	int x1 = *width;
	int x, h, x_previous;
	int fy = cy;
	struct box *left;
	struct box *right;
	struct box *b;
	struct box *split_box = 0;
	struct box *d;
	struct box *br_box = 0;
	bool move_y = false;
	bool no_break;
	bool place_below = false;
	int space_before = 0, space_after = 0;
	unsigned int inline_count = 0;
	/* opening tags of inlines counted in inline_count: no break
	 * opportunity comes between one and the content that follows it */
	unsigned int inline_opens = 0;
	unsigned int i;
	const struct gui_layout_table *font_func = content->font_func;
	plot_font_style_t fstyle;
	bool beside = false;

	NSLOG(layout, DEBUG,
	      "first %p, first->text '%.*s', width %i, y %i, cx %i, cy %i",
	      first,
	      (int)first->length,
	      first->text,
	      *width,
	      *y,
	      cx,
	      cy);

	/* find sides at top of line */
	x0 += cx;
	x1 += cx;
	find_sides(cont->float_children, cy, cy, &x0, &x1, &left, &right);
	x0 -= cx;
	x1 -= cx;

	if (indent)
		x0 += layout_text_indent(&content->unit_len_ctx,
				first->parent->parent->style, *width);

	if (x1 < x0)
		x1 = x0;

	/* get minimum line height from containing block.
	 * this is the line-height if there are text children and also in the
	 * case of an initially empty text input */
	if (has_text_children || first->parent->parent->gadget)
		used_height = height = line_height(&content->unit_len_ctx,
				first->parent->parent->style);
	else
		/* inline containers with no text are usually for layout and
		 * look better with no minimum line-height */
		used_height = height = 0;

	no_break = layout_line_unbreakable(first);

	/* pass 1: find height of line assuming sides at top of line: loop
	 * body executed at least once
	 * keep in sync with the loop in layout_minmax_line() */

	NSLOG(layout, DEBUG,  "x0 %i, x1 %i, x1 - x0 %i", x0, x1, x1 - x0);


	for (x = 0, b = first; (no_break || x <= x1 - x0) && b != 0;
			b = b->next) {
		int min_width, max_width, min_height, max_height;

		assert(lh__box_is_inline_content(b));

		NSLOG(layout, DEBUG,  "pass 1: b %p, x %i", b, x);

		if (b->type == BOX_BR)
			break;

		if (lh__box_is_float_box(b))
			continue;
		if (b->type == BOX_INLINE_BLOCK &&
				(css_computed_position(b->style) ==
						CSS_POSITION_ABSOLUTE ||
				 css_computed_position(b->style) ==
						CSS_POSITION_FIXED))
			continue;

		assert(b->style != NULL);
		font_plot_style_from_css(&content->unit_len_ctx, b->style, &fstyle);

		x += space_after;

		if (b->type == BOX_INLINE_BLOCK ||
		    b->type == BOX_INLINE_FLEX) {
			if (b->max_width != UNKNOWN_WIDTH)
				if (!layout_float_once(b, *width, content))
					return false;
			h = b->border[TOP].width + b->padding[TOP] + b->height +
					b->padding[BOTTOM] +
					b->border[BOTTOM].width;
			if (height < h)
				height = h;
			x += b->margin[LEFT] + b->border[LEFT].width +
					b->padding[LEFT] + b->width +
					b->padding[RIGHT] +
					b->border[RIGHT].width +
					b->margin[RIGHT];
			space_after = layout_atomic_space(content, b);
			continue;
		}

		if (b->type == BOX_INLINE) {
			/* calculate borders, margins, and padding */
			layout_find_dimensions(&content->unit_len_ctx,
					*width, -1, b, b->style, 0, 0, 0, 0,
					0, 0, b->margin, b->padding, b->border);
			for (i = 0; i != 4; i++)
				if (b->margin[i] == AUTO)
					b->margin[i] = 0;
			x += b->margin[LEFT] + b->border[LEFT].width +
					b->padding[LEFT];
			if (b->inline_end) {
				b->inline_end->margin[RIGHT] = b->margin[RIGHT];
				b->inline_end->padding[RIGHT] =
						b->padding[RIGHT];
				b->inline_end->border[RIGHT] =
						b->border[RIGHT];
			} else {
				x += b->padding[RIGHT] +
						b->border[RIGHT].width +
						b->margin[RIGHT];
			}
		} else if (b->type == BOX_INLINE_END) {
			b->width = 0;
			if (b->space == UNKNOWN_WIDTH) {
				font_func->width(&fstyle, " ", 1, &b->space);
				/** \todo handle errors */
			}
			space_after = b->space;

			x += b->padding[RIGHT] + b->border[RIGHT].width +
					b->margin[RIGHT];
			continue;
		}

		if (lh__box_is_replace(b) == false) {
			/* inline non-replaced, 10.3.1 and 10.6.1 */
			b->height = line_height(&content->unit_len_ctx,
					b->style ? b->style :
					b->parent->parent->style);
			if (height < b->height)
				height = b->height;

			if (!b->text) {
				b->width = 0;
				space_after = 0;
				continue;
			}
			layout_text_box_rejoin(b);

			if (b->width == UNKNOWN_WIDTH) {
				/** \todo handle errors */

				/* If it's a select element, we must use the
				 * width of the widest option text */
				if (b->parent->parent->gadget &&
						b->parent->parent->gadget->type
						== GADGET_SELECT) {
					int opt_maxwidth = 0;
					struct form_option *o;

					for (o = b->parent->parent->gadget->
							data.select.items; o;
							o = o->next) {
						int opt_width;
						font_func->width(&fstyle,
								o->text,
								strlen(o->text),
								&opt_width);

						if (opt_maxwidth < opt_width)
							opt_maxwidth =opt_width;
					}
					b->width = opt_maxwidth;
					if (nsoption_bool(core_select_menu))
						b->width += SCROLLBAR_WIDTH;
				} else {
					font_func->width(&fstyle, b->text,
							b->length, &b->width);
					b->flags |= MEASURED;
				}
			}

			/* If the current text has not been measured (i.e. its
			 * width was estimated after splitting), and it fits on
			 * the line, measure it properly, so next box is placed
			 * correctly. */
			if (b->text && (x + b->width < x1 - x0) &&
					!(b->flags & MEASURED) &&
					b->next) {
				font_func->width(&fstyle, b->text,
						 b->length, &b->width);
				b->flags |= MEASURED;
			}

			x += b->width;
			if (b->space == UNKNOWN_WIDTH) {
				font_func->width(&fstyle, " ", 1, &b->space);
				/** \todo handle errors */
			}
			space_after = b->space;
			continue;
		}

		space_after = 0;

		/* inline replaced, 10.3.2 and 10.6.2 */
		assert(b->style);

		layout_find_dimensions(&content->unit_len_ctx,
				*width, -1, b, b->style,
				&b->width, &b->height,
				&max_width, &min_width,
				&max_height, &min_height,
				NULL, NULL, NULL);

		if (b->object || (b->flags & REPLACE_DIM)) {
			layout_get_object_dimensions(b, *width -
					(b->style ? lh__delta_outer_width(b) :
					 0), &b->width, &b->height,
					min_width, max_width,
					min_height, max_height);
		} else if (b->flags & IFRAME) {
			/* TODO: should we look at the content dimensions? */
			if (b->width == AUTO)
				b->width = 400;
			if (b->height == AUTO)
				b->height = 300;

			/* We reformat the iframe browser window to new
			 * dimensions in pass 2 */
		} else {
			/* form control with no object */
			if (b->width == AUTO)
				b->width = FIXTOINT(css_unit_len2device_px(
						b->style,
						&content->unit_len_ctx, INTTOFIX(1),
						CSS_UNIT_EM));
			if (b->height == AUTO)
				b->height = FIXTOINT(css_unit_len2device_px(
						b->style,
						&content->unit_len_ctx, INTTOFIX(1),
						CSS_UNIT_EM));
		}

		/* Reformat object to new box size */
		if (b->object && content_can_reformat(b->object) &&
				b->width !=
				content_get_available_width(b->object)) {
			css_fixed value = 0;
			css_unit unit = CSS_UNIT_PX;
			enum css_height_e htype = css_computed_height(b->style,
					&value, &unit);

			content_reformat(b->object, false, b->width, b->height);

			if (htype == CSS_HEIGHT_AUTO &&
			    content_get_type(b->object) == CONTENT_HTML)
				b->height = content_get_height(b->object);
		}

		if (height < b->height)
			height = b->height;

		x += b->width;
		space_after = layout_atomic_space(content, b);
	}

	/* find new sides using this height */
	x0 = cx;
	x1 = cx + *width;
	find_sides(cont->float_children, cy, cy + height, &x0, &x1,
			&left, &right);
	x0 -= cx;
	x1 -= cx;

	if (indent)
		x0 += layout_text_indent(&content->unit_len_ctx,
				first->parent->parent->style, *width);

	if (x1 < x0)
		x1 = x0;

	space_after = space_before = 0;

	/* pass 2: place boxes in line: loop body executed at least once */

	NSLOG(layout, DEBUG,  "x0 %i, x1 %i, x1 - x0 %i", x0, x1, x1 - x0);

	for (x = x_previous = 0, b = first; (no_break || x <= x1 - x0) && b;
			b = b->next) {

		NSLOG(layout, DEBUG,  "pass 2: b %p, x %i", b, x);

		if (b->type == BOX_INLINE_BLOCK &&
				(css_computed_position(b->style) ==
						CSS_POSITION_ABSOLUTE ||
				 css_computed_position(b->style) ==
						CSS_POSITION_FIXED)) {
			b->x = x + space_after;

		} else if (lh__box_is_inline_flow(b)) {
			if (b->width == UNKNOWN_WIDTH && b != first) {
				/* pass 1 ended the line before this box, so
				 * it was not measured: end the line here too */
				NSLOG(layout, WARNING,
				      "box %p not measured in pass 1", b);
				break;
			}
			assert(b->width != UNKNOWN_WIDTH);

			x_previous = x;
			x += space_after;
			b->x = x;

			if ((b->type == BOX_INLINE && !b->inline_end) ||
					b->type == BOX_INLINE_BLOCK ||
					b->type == BOX_INLINE_FLEX) {
				b->x += b->margin[LEFT] + b->border[LEFT].width;
				x = b->x + b->padding[LEFT] + b->width +
						b->padding[RIGHT] +
						b->border[RIGHT].width +
						b->margin[RIGHT];
			} else if (b->type == BOX_INLINE) {
				b->x += b->margin[LEFT] + b->border[LEFT].width;
				x = b->x + b->padding[LEFT] + b->width;
			} else if (b->type == BOX_INLINE_END) {
				b->height = b->inline_end->height;
				x += b->padding[RIGHT] +
						b->border[RIGHT].width +
						b->margin[RIGHT];
			} else {
				x += b->width;
			}

			space_before = space_after;
			/* (the same space as in pass 1, also after a checkbox:
			 * or this pass gets further than the boxes measured) */
			if ((b->type != BOX_INLINE_END &&
					lh__box_is_replace(b)) ||
					b->type == BOX_INLINE_BLOCK ||
					b->type == BOX_INLINE_FLEX)
				space_after = layout_atomic_space(content, b);
			else if (b->text || b->type == BOX_INLINE_END) {
				if (b->space == UNKNOWN_WIDTH) {
					font_plot_style_from_css(
							&content->unit_len_ctx,
							b->style, &fstyle);
					/** \todo handle errors */
					font_func->width(&fstyle, " ", 1,
							 &b->space);
				}
				space_after = b->space;
			} else {
				space_after = 0;
			}
			split_box = b;
			move_y = true;
			inline_count++;
			if (b->type == BOX_INLINE && !b->object &&
			    !(b->flags & REPLACE_DIM) &&
			    !(b->flags & IFRAME) && !b->gadget && !b->text)
				inline_opens++;
		} else if (b->type == BOX_BR) {
			b->x = x;
			b->width = 0;
			br_box = b;
			b = b->next;
			split_box = 0;
			move_y = true;
			break;

		} else {
			/* float */
			NSLOG(layout, DEBUG,  "float %p", b);

			d = b->children;
			if (d->laid_run != layout_inline_run) {
				d->float_children = 0;
				d->cached_place_below_level = 0;
			}
			b->float_container = d->float_container = cont;

			if (!layout_float_once(d, *width, content))
				return false;

			NSLOG(layout, DEBUG,
			      "%p : %d %d",
			      d,
			      d->margin[TOP],
			      d->border[TOP].width);

			d->x = d->margin[LEFT] + d->border[LEFT].width;
			d->y = d->margin[TOP] + d->border[TOP].width;
			b->width = d->margin[LEFT] + d->border[LEFT].width +
					d->padding[LEFT] + d->width +
					d->padding[RIGHT] +
					d->border[RIGHT].width +
					d->margin[RIGHT];
			b->height = d->margin[TOP] + d->border[TOP].width +
					d->padding[TOP] + d->height +
					d->padding[BOTTOM] +
					d->border[BOTTOM].width +
					d->margin[BOTTOM];

			if (b->width > (x1 - x0) - x)
				place_below = true;
			if (d->style && (css_computed_clear(d->style) ==
						CSS_CLEAR_NONE ||
					(css_computed_clear(d->style) ==
						CSS_CLEAR_LEFT && left == 0) ||
					(css_computed_clear(d->style) ==
						CSS_CLEAR_RIGHT &&
						right == 0) ||
					(css_computed_clear(d->style) ==
						CSS_CLEAR_BOTH &&
						left == 0 && right == 0)) &&
					(!place_below ||
					(left == 0 && right == 0 && x == 0)) &&
					cy >= cont->clear_level &&
					cy >= cont->cached_place_below_level) {
				/* + not cleared or,
				 *   cleared and there are no floats to clear
				 * + fits without needing to be placed below or,
				 *   this line is empty with no floats
				 * + current y, cy, is below the clear level
				 *
				 * Float affects current line */
				if (b->type == BOX_FLOAT_LEFT) {
					b->x = cx + x0;
					if (b->width > 0)
						x0 += b->width;
					left = b;
				} else {
					b->x = cx + x1 - b->width;
					if (b->width > 0)
						x1 -= b->width;
					right = b;
				}
				b->y = cy;
			} else {
				/* cleared or doesn't fit on line */
				/* place below into next available space */
				int fcy = (cy > cont->clear_level) ? cy :
						cont->clear_level;
				fcy = (fcy > cont->cached_place_below_level) ?
						fcy :
						cont->cached_place_below_level;
				/* below other floats, with nothing on the line
				 * before it: it need not be below the line */
				bool first_on_line = x == 0 &&
					inline_count == inline_opens &&
					d->style != NULL &&
					((left != 0 && css_computed_clear(
						d->style) != CSS_CLEAR_RIGHT) ||
					 (right != 0 && css_computed_clear(
						d->style) != CSS_CLEAR_LEFT)) &&
					css_computed_clear(d->style) !=
						CSS_CLEAR_NONE;
				fy = (fy > fcy) ? fy : fcy;
				if (fy == cy && !first_on_line)
					fy += height;

				place_float_below(b, *width, cx, fy, cont);
				fy = b->y;
				if (d->style && (
						(css_computed_clear(d->style) ==
						CSS_CLEAR_LEFT && left != 0) ||
						(css_computed_clear(d->style) ==
						CSS_CLEAR_RIGHT &&
						right != 0) ||
						(css_computed_clear(d->style) ==
						CSS_CLEAR_BOTH &&
						(left != 0 || right != 0)))) {
					/* to be cleared below existing
					 * floats */
					if (b->type == BOX_FLOAT_LEFT)
						b->x = cx;
					else
						b->x = cx + *width - b->width;

					fcy = layout_clear(cont->float_children,
						css_computed_clear(d->style));
					if (fcy > cont->clear_level)
						cont->clear_level = fcy;
					if (b->y < fcy)
						b->y = fcy;
				}
				if (b->type == BOX_FLOAT_LEFT)
					left = b;
				else
					right = b;
				beside = first_on_line;
			}
			add_float_to_container(cont, b);
			if (beside) {
				/* what the line has room for between them */
				beside = false;
				x0 = cx;
				x1 = cx + *width;
				find_sides(cont->float_children, cy,
						cy + height, &x0, &x1,
						&left, &right);
				x0 -= cx;
				x1 -= cx;
				if (indent)
					x0 += layout_text_indent(
						&content->unit_len_ctx,
						first->parent->parent->style,
						*width);
				if (x1 < x0)
					x1 = x0;
			}

			split_box = 0;
		}
	}

	if (x1 - x0 < x && split_box && !no_break) {
		/* the last box went over the end */
		size_t split = 0;
		int w;
		bool over;
		bool no_wrap = css_computed_white_space(
				split_box->style) == CSS_WHITE_SPACE_NOWRAP ||
				css_computed_white_space(
				split_box->style) == CSS_WHITE_SPACE_PRE;

		/* (with its margins, borders and paddings) */
		int w_outer = x - x_previous - space_before;

		x = x_previous;

		if (!no_wrap &&
		    (split_box->type == BOX_INLINE ||
		     split_box->type == BOX_TEXT) &&
		    !split_box->object &&
		    !(split_box->flags & REPLACE_DIM) &&
		    !(split_box->flags & IFRAME) &&
		    !split_box->gadget && split_box->text) {

			enum text_break brk =
					layout_text_break(split_box->style);

			font_plot_style_from_css(&content->unit_len_ctx,
					split_box->style, &fstyle);
			/** \todo handle errors */
			if (brk != TEXT_BREAK_NONE)
				layout_text_find_break(font_func, &fstyle,
						split_box, brk,
						x1 - x0 - x - space_before,
						!left && !right &&
						inline_count - inline_opens <= 1,
						&split, &w);
			else
				font_func->split(&fstyle,
					 split_box->text,
					 split_box->length,
					 x1 - x0 - x - space_before,
					 &split,
					 &w);
		}

		/* split == 0 implies that text can't be split */

		if (split == 0)
			w = w_outer;

		/* (exactly filling the line fits) */
		over = split == 0 || x1 - x0 < x + space_before + w;


		NSLOG(layout, DEBUG,
		      "splitting: split_box %p \"%.*s\", spilt %"PRIsizet
		      ", w %i, left %p, right %p, inline_count %u",
		      split_box,
		      (int)split_box->length,
		      split_box->text,
		      split,
		      w,
		      left,
		      right,
		      inline_count);

		if (over &&
				((!left && !right &&
				inline_count - inline_opens <= 1) ||
				split_box->type == BOX_INLINE_END)) {
			/* (an inline's end has no break before it: it stays
			 * with the content it closes) */
			/* first word of box doesn't fit, but no floats and
			 * first box on line so force in */
			if (split == 0 || split == split_box->length) {
				/* only one word in this box, or not text
				 * or white-space:nowrap */
				b = split_box->next;
			} else {
				/* cut off first word for this line */
				if (!layout_text_box_split(content, &fstyle,
						split_box, split, w))
					return false;
				b = split_box->next;
			}
			x += space_before + w;
			/* the ends of inlines that close right after it have
			 * no break before them: keep them on this line */
			while (b != NULL && b->type == BOX_INLINE_END) {
				b->x = x;
				b->width = 0;
				b->height = b->inline_end->height;
				x += b->padding[RIGHT] +
						b->border[RIGHT].width +
						b->margin[RIGHT];
				b = b->next;
			}
			/* a forced break after it ends this line, it does not
			 * make an empty one */
			if (b != NULL && b->type == BOX_BR) {
				b->x = x;
				b->width = 0;
				br_box = b;
				b = b->next;
			}

			NSLOG(layout, DEBUG,  "forcing");

		} else if (over &&
				inline_count - inline_opens <= 1) {
			/* first word of first box doesn't fit, but a float is
			 * taking some of the width so move below it */
			assert(left || right);
			used_height = 0;
			if (left) {

				NSLOG(layout, DEBUG,
				      "cy %i, left->y %i, left->height %i",
				      cy,
				      left->y,
				      left->height);

				used_height = left->y + left->height - cy + 1;

				NSLOG(layout, DEBUG,  "used_height %i",
				      used_height);

			}
			if (right && used_height <
					right->y + right->height - cy + 1)
				used_height = right->y + right->height - cy + 1;

			if (used_height < 0)
				used_height = 0;

			b = split_box;

			NSLOG(layout, DEBUG,  "moving below float");

		} else if (over) {
			/* first word of box doesn't fit so leave box for next
			 * line */
			b = split_box;

			NSLOG(layout, DEBUG,  "leaving for next line");

		} else {
			/* fit as many words as possible */
			assert(split != 0);

			NSLOG(layout, DEBUG,
			      "'%.*s' %i %"PRIsizet" %i",
			      (int)split_box->length, split_box->text,
			      x1 - x0, split, w);

			if (split != split_box->length) {
				if (!layout_text_box_split(content, &fstyle,
						split_box, split, w))
					return false;
				b = split_box->next;
			}
			x += space_before + w;

			NSLOG(layout, DEBUG,  "fitting words");

		}
		move_y = true;
	}

	/* set positions */
	switch (css_computed_text_align(first->parent->parent->style)) {
	case CSS_TEXT_ALIGN_RIGHT:
	case CSS_TEXT_ALIGN_LIBCSS_RIGHT:
		/* a line too long for its box is start-aligned */
		if (x < x1 - x0 || css_computed_direction(
				first->parent->parent->style) ==
				CSS_DIRECTION_RTL)
			x0 = x1 - x;
		break;
	case CSS_TEXT_ALIGN_CENTER:
	case CSS_TEXT_ALIGN_LIBCSS_CENTER:
		if (x < x1 - x0 || css_computed_direction(
				first->parent->parent->style) ==
				CSS_DIRECTION_RTL)
			x0 = (x0 + (x1 - x)) / 2;
		break;
	case CSS_TEXT_ALIGN_LEFT:
	case CSS_TEXT_ALIGN_LIBCSS_LEFT:
	case CSS_TEXT_ALIGN_JUSTIFY:
		/* leave on left */
		break;
	case CSS_TEXT_ALIGN_END:
		if (css_computed_direction(first->parent->parent->style) ==
				CSS_DIRECTION_LTR && x < x1 - x0)
			x0 = x1 - x;
		break;
	case CSS_TEXT_ALIGN_DEFAULT:
		/* None; consider text direction */
		switch (css_computed_direction(first->parent->parent->style)) {
		case CSS_DIRECTION_LTR:
			/* leave on left */
			break;
		case CSS_DIRECTION_RTL:
			x0 = x1 - x;
			break;
		}
		break;
	}

	for (d = first; d != b; d = d->next) {
		d->flags &= ~(NEW_LINE | CLAMPED);

		if (d->type == BOX_INLINE_BLOCK &&
				(css_computed_position(d->style) ==
						CSS_POSITION_ABSOLUTE ||
				 css_computed_position(d->style) ==
						CSS_POSITION_FIXED)) {
			/* positioned inline-blocks:
			 * set static position (x,y) only, rest of positioning
			 * is handled later */
			d->x += x0;
			d->y = *y;
			continue;
		} else if ((d->type == BOX_INLINE &&
				lh__box_is_replace(d) == false) ||
				d->type == BOX_BR ||
				d->type == BOX_TEXT ||
				d->type == BOX_INLINE_END) {
			/* regular (non-replaced) inlines */
			d->x += x0;
			d->y = *y - d->padding[TOP];

			if (d->type == BOX_TEXT && d->height > used_height) {
				/* text */
				used_height = d->height;
			}
		} else if ((d->type == BOX_INLINE) ||
				d->type == BOX_INLINE_BLOCK ||
				d->type == BOX_INLINE_FLEX) {
			/* replaced inlines, inline-blocks and inline-flex */
			d->x += x0;
			d->y = *y + d->border[TOP].width + d->margin[TOP];
			h = d->margin[TOP] + d->border[TOP].width +
					d->padding[TOP] + d->height +
					d->padding[BOTTOM] +
					d->border[BOTTOM].width +
					d->margin[BOTTOM];
			if (used_height < h)
				used_height = h;
		}
	}

	first->flags |= NEW_LINE;

	assert(b != first || (move_y && 0 < used_height && (left || right)));

	/* vertical-align; a line that only moves down past a float is empty */
	if (first != b)
		used_height = layout_line_valign(&content->unit_len_ctx,
				first, b, *y, first->parent->parent->style,
				(has_text_children &&
				 !layout_line_empty(first, b)) ||
				first->parent->parent->gadget != NULL);

	/* handle clearance for br */
	if (br_box && css_computed_clear(br_box->style) != CSS_CLEAR_NONE) {
		int clear_y = layout_clear(cont->float_children,
				css_computed_clear(br_box->style));
		if (used_height < clear_y - cy)
			used_height = clear_y - cy;
	}

	if (move_y)
		*y += used_height;
	*next_box = b;
	*width = x; /* return actual width */
	return true;
}


/**
 * Layout lines of text or inline boxes with floats.
 *
 * \param box inline container box
 * \param width horizontal space available
 * \param cont ancestor box which defines horizontal space, for floats
 * \param cx box position relative to cont
 * \param cy box position relative to cont
 * \param content  memory pool for any new boxes
 * \return true on success, false on memory exhaustion
 */
static bool layout_inline_container(struct box *inline_container, int width,
		struct box *cont, int cx, int cy, html_content *content)
{
	bool first_line = true;
	bool has_text_children;
	struct box *c, *next;
	int y = 0;
	int curwidth,maxwidth = width;
	static unsigned int runs;
	const unsigned int outer_run = layout_inline_run;
	unsigned int run;

	assert(inline_container->type == BOX_INLINE_CONTAINER);
	if (++runs == 0)
		runs = 1;
	run = runs;

	inline_container->flags &= ~CLAMPED;

	NSLOG(layout, DEBUG,
	      "inline_container %p, width %i, cont %p, cx %i, cy %i",
	      inline_container,
	      width,
	      cont,
	      cx,
	      cy);


	has_text_children = false;
	for (c = inline_container->children; c; c = c->next) {
		bool is_pre = false;

		if (c->style) {
			enum css_white_space_e whitespace;

			whitespace = css_computed_white_space(c->style);

			is_pre = (whitespace == CSS_WHITE_SPACE_PRE ||
				whitespace == CSS_WHITE_SPACE_PRE_LINE ||
				whitespace == CSS_WHITE_SPACE_PRE_WRAP);
		}

		if ((lh__box_is_object(c) == false &&
				c->text && (c->length || is_pre)) ||
				c->type == BOX_BR)
			has_text_children = true;
		else if (content->quirks == DOM_DOCUMENT_QUIRKS_MODE_NONE &&
				c->style != NULL &&
				css_computed_position(c->style) !=
						CSS_POSITION_ABSOLUTE &&
				css_computed_position(c->style) !=
						CSS_POSITION_FIXED &&
				(c->type == BOX_INLINE_BLOCK ||
				 c->type == BOX_INLINE_FLEX ||
				 (c->type == BOX_INLINE &&
				  lh__box_is_replace(c))))
			/* an image alone on a line sits on a baseline too,
			 * with the line height around it (CSS 2.1 10.8.1);
			 * not so in quirks mode */
			has_text_children = true;
	}

	/** \todo fix wrapping so that a box with horizontal scrollbar will
	 * shrink back to 'width' if no word is wider than 'width' (Or just set
	 * curwidth = width and have the multiword lines wrap to the min width)
	 */
	for (c = inline_container->children; c; ) {

		NSLOG(layout, DEBUG, "c %p", c);

		curwidth = inline_container->width;
		layout_inline_run = run;
		if (!layout_line(c, &curwidth, &y, cx, cy + y, cont, first_line,
				has_text_children, content, &next)) {
			layout_inline_run = outer_run;
			return false;
		}
		maxwidth = max(maxwidth,curwidth);
		c = next;
		first_line = false;
	}

	layout_inline_run = outer_run;
	inline_container->width = maxwidth;
	inline_container->height = y;

	return true;
}


/** Progress of layout_clamp_lines */
struct layout_clamp_state {
	int left;		/**< lines still to show */
	int bottom;		/**< bottom of the last shown line */
	struct box *line;	/**< first box of that line */
};

/**
 * Find where line-clamp cuts a block: after its first so many lines, those
 * of blocks in it included.
 *
 * \param  b   laid out block
 * \param  y   its offset in the clamped block
 * \param  st  progress, updated
 * \return true if more lines follow: st->bottom is the cut
 */
static bool layout_clamp_lines(struct box *b, int y,
		struct layout_clamp_state *st)
{
	struct box *c, *d;

	for (c = b->children; c != NULL; c = c->next) {
		if (c->style != NULL && lh__box_is_absolute(c))
			continue;
		if (c->type == BOX_BLOCK && c->object == NULL) {
			if (layout_clamp_lines(c, y + c->y, st))
				return true;
		} else if (c->type == BOX_INLINE_CONTAINER) {
			for (d = c->children; d != NULL; d = d->next) {
				int bottom;

				if (d->flags & NEW_LINE) {
					if (st->left == 0) {
						st->line->flags |= CLAMPED;
						st->line->parent->flags |=
								CLAMPED;
						return true;
					}
					st->left--;
					st->line = d;
				}
				if (layout_valign_kind(d) != VALIGN_TEXT &&
						layout_valign_kind(d) !=
							VALIGN_ATOMIC)
					continue;
				bottom = y + c->y + d->y + d->padding[TOP] +
						d->height +
						d->padding[BOTTOM] +
						d->border[BOTTOM].width +
						d->margin[BOTTOM];
				if (bottom > st->bottom)
					st->bottom = bottom;
			}
		}
	}
	return false;
}

/*
 * CSS multi-column layout.  The contents are laid out as one tall column, as
 * wide as a column is; that is then cut between lines (and between boxes that
 * must not be cut), and the pieces moved side by side.
 */

/** something that stays in one column: a line, an image, a table... */
struct mc_piece {
	int top, bottom;	/**< in the tall column */
	int dx, dy;		/**< how far it moves */
	bool span;		/**< column-span: all */
	bool glued;		/**< not to be parted from the one before */
};

/** a box that can be cut: the pieces in it */
struct mc_cut {
	int first, last;
};

struct mc_state {
	struct mc_piece *p;
	int n, alloc;
	struct mc_cut *c;
	int cn, calloc_, ci;
	bool failed;
};

/**
 * The columns a box makes.
 *
 * \param  w    updated to the width of a column
 * \param  gap  updated to the space between two
 * \return number of columns, 0 if it is not a multi-column box
 */
static int layout_columns_of(const struct box *block,
		const css_unit_ctx *unit_len_ctx, int *w, int *gap)
{
	int32_t count = 0;
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	int n = 0, cw;

	if (!layout_is_multicol(block) || block->width <= 0)
		return 0;
	if (css_computed_column_gap(block->style, &len, &unit) !=
			CSS_COLUMN_GAP_SET) {
		len = INTTOFIX(1);
		unit = CSS_UNIT_EM;
	}
	*gap = unit == CSS_UNIT_PCT ? FPCT_OF_INT_TOINT(len, block->width) :
			FIXTOINT(css_unit_len2device_px(block->style,
					unit_len_ctx, len, unit));
	if (*gap < 0)
		*gap = 0;
	if (css_computed_column_count(block->style, &count) ==
			CSS_COLUMN_COUNT_SET)
		n = FIXTOINT(count);
	if (css_computed_column_width(block->style, &len, &unit) ==
			CSS_COLUMN_WIDTH_SET) {
		cw = FIXTOINT(css_unit_len2device_px(block->style,
				unit_len_ctx, len, unit));
		if (cw < 1)
			cw = 1;
		cw = (block->width + *gap) / (cw + *gap);
		if (n == 0 || cw < n)
			n = cw;
	}
	if (n < 1)
		n = 1;
	if (n > 200)
		n = 200;
	*w = (block->width - (n - 1) * *gap) / n;
	if (*w < 1)
		*w = 1;
	return n;
}

static bool mc_out_of_flow(const struct box *b)
{
	return b->type == BOX_FLOAT_LEFT || b->type == BOX_FLOAT_RIGHT ||
			(b->style != NULL && lh__box_is_absolute(b));
}

/** can a box be cut between columns? */
static bool mc_can_cut(const struct box *b)
{
	return b->type == BOX_BLOCK && b->object == NULL &&
			b->gadget == NULL && b->children != NULL &&
			!(b->flags & (IFRAME | REPLACE_DIM)) &&
			(b->style == NULL ||
			 (css_computed_break_inside(b->style) ==
					CSS_BREAK_INSIDE_AUTO &&
			  box_overflow_x(b) ==
					CSS_OVERFLOW_VISIBLE &&
			  box_overflow_y(b) ==
					CSS_OVERFLOW_VISIBLE &&
			  !layout_flow_root(b)));
}

static struct mc_piece *mc_add(struct mc_state *m, int top, int bottom)
{
	struct mc_piece *p;

	if (m->n == m->alloc) {
		int a = m->alloc == 0 ? 64 : m->alloc * 2;
		p = realloc(m->p, a * sizeof(*p));
		if (p == NULL) {
			m->failed = true;
			return NULL;
		}
		m->p = p;
		m->alloc = a;
	}
	p = &m->p[m->n++];
	memset(p, 0, sizeof(*p));
	p->top = top;
	p->bottom = bottom;
	return p;
}

static int mc_cut_begin(struct mc_state *m)
{
	if (m->cn == m->calloc_) {
		int a = m->calloc_ == 0 ? 32 : m->calloc_ * 2;
		struct mc_cut *c = realloc(m->c, a * sizeof(*c));
		if (c == NULL) {
			m->failed = true;
			return -1;
		}
		m->c = c;
		m->calloc_ = a;
	}
	m->c[m->cn].first = m->n;
	return m->cn++;
}

/** list the pieces in b; y: where b is in the tall column */
static void mc_collect(struct mc_state *m, const struct box *b, int y,
		bool top_level)
{
	struct box *c, *d;
	struct mc_piece *p;
	int k;

	for (c = b->children; c != NULL && !m->failed; c = c->next) {
		int cy = y + c->y;

		if (mc_out_of_flow(c))
			continue;
		if (c->type == BOX_INLINE_CONTAINER) {
			int first = m->n;
			p = NULL;
			k = mc_cut_begin(m);
			for (d = c->children; d != NULL && !m->failed;
					d = d->next) {
				int t = cy + d->y, e;
				if (mc_out_of_flow(d))
					continue;
				if (p == NULL || (d->flags & NEW_LINE)) {
					p = mc_add(m, t, t);
					if (p == NULL)
						break;
				}
				if (layout_valign_kind(d) != VALIGN_TEXT &&
				    layout_valign_kind(d) != VALIGN_ATOMIC)
					continue;
				t -= d->border[TOP].width + d->margin[TOP];
				e = cy + d->y + d->padding[TOP] + d->height +
						d->padding[BOTTOM] +
						d->border[BOTTOM].width +
						d->margin[BOTTOM];
				if (p->top == p->bottom) {
					p->top = t;
					p->bottom = e;
				}
				if (t < p->top)
					p->top = t;
				if (e > p->bottom)
					p->bottom = e;
			}
			if (m->failed)
				return;
			/* orphans: 2; widows: 2 */
			if (m->n - first > 1)
				m->p[first + 1].glued =
						m->p[m->n - 1].glued = true;
			m->c[k].last = m->n;
			continue;
		}
		if (mc_can_cut(c) && !(top_level && layout_is_spanner(c))) {
			int t = cy - c->border[TOP].width;
			int e = cy + c->padding[TOP] + c->height +
					c->padding[BOTTOM];
			k = mc_cut_begin(m);
			if (k < 0)
				return;
			mc_collect(m, c, cy, false);
			if (m->failed)
				return;
			if (m->n == m->c[k].first)
				mc_add(m, t, e);
			else {
				if (t < m->p[m->c[k].first].top)
					m->p[m->c[k].first].top = t;
				e += c->border[BOTTOM].width;
				if (e > m->p[m->n - 1].bottom)
					m->p[m->n - 1].bottom = e;
			}
			m->c[k].last = m->n;
			continue;
		}
		p = mc_add(m, cy - c->border[TOP].width,
				cy + c->padding[TOP] + c->height +
				c->padding[BOTTOM] + c->border[BOTTOM].width);
		if (p != NULL)
			p->span = top_level && layout_is_spanner(c);
	}
}

/** fill columns of height h, the first from start in the tall column; \return how many; step < 0: only count them */
static int mc_fill(struct mc_state *m, int a, int b, int start, int h, int y,
		int step, int *end)
{
	int i, j, n = 1;

	for (i = a; i < b; i = j) {
		int bottom = m->p[i].bottom;
		/* what is glued together goes together */
		for (j = i + 1; j < b && m->p[j].glued; j++)
			if (m->p[j].bottom > bottom)
				bottom = m->p[j].bottom;
		if (bottom - start > h && i > a && m->p[i].top > start) {
			n++;
			start = m->p[i].top;
		}
		if (step >= 0) {
			int k;
			for (k = i; k < j; k++) {
				m->p[k].dx = (n - 1) * step;
				m->p[k].dy = y - start;
			}
			if (bottom - start + y > *end)
				*end = bottom - start + y;
		}
	}
	return n;
}

/** move b's children; sx, sy: how far b itself has moved */
static void mc_move(struct mc_state *m, int *i, struct box *b, int sx, int sy,
		bool top_level)
{
	struct box *c, *d;

	for (c = b->children; c != NULL; c = c->next) {
		int x0, x1, y0, y1, k, cx, cy, bt;
		const struct mc_cut *cut;
		const struct mc_piece *p;

		if (mc_out_of_flow(c))
			continue;
		if (c->type != BOX_INLINE_CONTAINER && (!mc_can_cut(c) ||
				(top_level && layout_is_spanner(c)))) {
			p = &m->p[(*i)++];
			c->x += p->dx - sx;
			c->y += p->dy - sy;
			continue;
		}
		cut = &m->c[m->ci++];
		if (cut->first == cut->last)
			continue;
		p = &m->p[cut->first];
		x0 = x1 = p->dx;
		y0 = p->top + p->dy;
		y1 = p->bottom + p->dy;
		for (k = cut->first + 1; k < cut->last; k++) {
			const struct mc_piece *q = &m->p[k];
			if (q->dx < x0) x0 = q->dx;
			if (q->dx > x1) x1 = q->dx;
			if (q->top + q->dy < y0) y0 = q->top + q->dy;
			if (q->bottom + q->dy > y1) y1 = q->bottom + q->dy;
		}
		cx = p->dx;
		cy = p->dy;
		if (x0 != x1) {
			/* cut: it covers all its parts */
			bt = c->border[TOP].width;
			cx = x0;
			cy = y0 - p->top;
			c->width += x1 - x0;
			c->height = y1 - y0 - bt - c->padding[TOP] -
					c->padding[BOTTOM] -
					c->border[BOTTOM].width;
			if (c->height < 0)
				c->height = 0;
		}
		c->x += cx - sx;
		c->y += cy - sy;
		if (c->type == BOX_INLINE_CONTAINER) {
			bool any = false;
			p = NULL;
			for (d = c->children; d != NULL; d = d->next) {
				if (mc_out_of_flow(d))
					continue;
				if (!any || (d->flags & NEW_LINE)) {
					p = &m->p[(*i)++];
					any = true;
				}
				d->x += p->dx - cx;
				d->y += p->dy - cy;
			}
		} else if (*i == cut->first) {
			int before = *i;
			mc_move(m, i, c, cx, cy, false);
			if (*i == before)
				(*i)++;	/* nothing in it: one piece */
		}
	}
}

/**
 * Put the contents of a block, laid out as one column, side by side.
 *
 * \param  block  the block, its width its own again
 * \param  n      number of columns
 * \param  step   from one column to the next
 * \param  bottom  where the contents end
 * \return where they end now
 */
static int layout_columns(struct box *block, int n, int step, int bottom)
{
	struct mc_state m;
	struct box *f;
	int i, a, b, y, end;

	memset(&m, 0, sizeof(m));
	mc_collect(&m, block, 0, true);
	if (m.failed || m.n == 0) {
		free(m.p);
		free(m.c);
		return bottom;
	}

	/* a float stays with the lines beside it */
	for (f = block->float_children; f != NULL; f = f->next_float) {
		int t = f->y - f->border[TOP].width - f->margin[TOP];
		int e = f->y + f->padding[TOP] + f->height +
				f->padding[BOTTOM] + f->border[BOTTOM].width +
				f->margin[BOTTOM];
		int last = -1;
		for (i = 0; i < m.n; i++) {
			if (m.p[i].top >= e || (m.p[i].bottom <= t &&
					i + 1 < m.n && m.p[i + 1].top <= t))
				continue;
			if (last >= 0 && !m.p[i].span)
				m.p[i].glued = true;
			last = i;
		}
		if (last >= 0 && m.p[last].bottom < e)
			m.p[last].bottom = e;
	}

	y = end = block->padding[TOP];
	for (a = 0; a < m.n; a = b) {
		int lo = 0, hi = 0, limit = 0, start;

		if (m.p[a].span) {
			/* across all the columns, below what came before */
			if (a > 0)
				y += m.p[a].top - m.p[a - 1].bottom;
			m.p[a].dy = y - m.p[a].top;
			y = end = m.p[a].bottom + m.p[a].dy;
			b = a + 1;
			if (b < m.n && !m.p[b].span)
				y += m.p[b].top - m.p[a].bottom;
			continue;
		}
		for (b = a; b < m.n && !m.p[b].span; b++)
			if (m.p[b].bottom > hi || b == a)
				hi = m.p[b].bottom;
		/* (the first box's top margin stays, those at a cut go) */
		start = a == 0 && block->padding[TOP] < m.p[a].top ?
				block->padding[TOP] : m.p[a].top;
		hi -= start;
		if (hi < 0)
			hi = 0;
		if (block->height != AUTO)
			limit = block->height - (y - block->padding[TOP]);
		if (limit > 0 && css_computed_column_fill(block->style) ==
				CSS_COLUMN_FILL_AUTO) {
			lo = hi = limit;
		}
		/* the lowest columns that hold it all */
		while (lo < hi) {
			int mid = lo + (hi - lo) / 2;
			if (mc_fill(&m, a, b, start, mid, y, -1, NULL) <= n) {
				/* each piece must fit too */
				int k, j, tall = 0;
				for (k = a; k < b; k = j) {
					int e = m.p[k].bottom;
					for (j = k + 1; j < b &&
							m.p[j].glued; j++)
						if (m.p[j].bottom > e)
							e = m.p[j].bottom;
					if (e - m.p[k].top > tall)
						tall = e - m.p[k].top;
				}
				if (tall <= mid)
					hi = mid;
				else
					lo = tall < hi ? tall : hi;
			} else
				lo = mid + 1;
		}
		if (limit > 0 && lo > limit)
			lo = limit;
		mc_fill(&m, a, b, start, lo, y, step, &end);
		y = end;
	}

	for (f = block->float_children; f != NULL; f = f->next_float) {
		int t = f->y - f->border[TOP].width - f->margin[TOP];
		const struct mc_piece *p = &m.p[0];
		for (i = 1; i < m.n && m.p[i].top <= t; i++)
			p = &m.p[i];
		f->x += p->dx;
		f->y += p->dy;
	}
	i = 0;
	mc_move(&m, &i, block, 0, 0, true);
	free(m.p);
	free(m.c);
	return end;
}

/** is a box at least as high as its contents (min-height: min-content and
 * the like), whatever its height says? */
static bool layout_height_keyword(const struct box *box)
{
	return box->style != NULL &&
			css_computed_min_height_keyword(box->style) !=
			CSS_SIZE_NO_KEYWORD;
}

/** what is in the columns of a box, between two that go across them all */
struct mc_extent {
	int left;		/**< of the first column */
	int step;		/**< from one to the next */
	int top, bottom;	/**< of all of it */
	int last;		/**< last column with something in it */
	int budget;		/**< boxes still to look at */
};

/** add what is inside a box at x, y */
static void mc_extent_add(struct mc_extent *e, const struct box *box,
		int x, int y)
{
	const struct box *c;
	int col;

	if (e->budget-- <= 0)
		return;
	if (box->children != NULL && !box->object &&
	    (box->type == BOX_BLOCK || box->type == BOX_INLINE_CONTAINER)) {
		for (c = box->children; c != NULL; c = c->next)
			if (!lh__box_is_float_box(c) && (c->style == NULL ||
			    !lh__box_is_absolute(c)))
				mc_extent_add(e, c, x + c->x, y + c->y);
		return;
	}
	if (box->height <= 0)
		return;
	col = (x - e->left + 1) / e->step;
	if (col > e->last)
		e->last = col;
	if (y < e->top)
		e->top = y;
	if (y + box->height > e->bottom)
		e->bottom = y + box->height;
}

/* exported interface documented in html/layout.h */
int layout_column_rules(const struct box *box,
		const css_unit_ctx *uctx, struct rect *r, int max)
{
	const struct box *c = box->children;
	int w = 0, gap = 0, k, out = 0;
	const int n = layout_columns_of(box, uctx, &w, &gap);

	if (n < 2)
		return 0;
	while (c != NULL) {
		struct mc_extent e = { box->padding[LEFT], w + gap,
				INT_MAX, INT_MIN, 0, 5000 };
		for (; c != NULL && !layout_is_spanner(c); c = c->next)
			if (!lh__box_is_float_box(c) && (c->style == NULL ||
			    !lh__box_is_absolute(c)))
				mc_extent_add(&e, c, c->x, c->y);
		if (css_computed_column_fill(box->style) ==
				CSS_COLUMN_FILL_AUTO && c == NULL &&
		    box->padding[TOP] + box->height > e.bottom &&
		    e.last > 0)
			e.bottom = box->padding[TOP] + box->height;
		for (k = 1; k <= e.last && k < n && out < max; k++, out++) {
			r[out].x0 = r[out].x1 = e.left + k * e.step - gap / 2;
			r[out].y0 = e.top;
			r[out].y1 = e.bottom;
		}
		if (c != NULL)
			c = c->next;
	}
	return out;
}

/** is it a button, with contents that are not a flex or grid container? */
static bool layout_box_is_button(const struct box *box)
{
	return box->gadget != NULL && (box->gadget->type == GADGET_BUTTON ||
			box->gadget->type == GADGET_SUBMIT ||
			box->gadget->type == GADGET_RESET) &&
			(box->type == BOX_BLOCK ||
			 box->type == BOX_INLINE_BLOCK);
}

/* exported interface documented in layout_internal.h */
void layout_text_control_fit(struct box *block, html_content *content)
{
	if (block->gadget &&
			(block->gadget->type == GADGET_TEXTAREA ||
			block->gadget->type == GADGET_PASSWORD ||
			block->gadget->type == GADGET_TEXTBOX)) {
		plot_font_style_t fstyle;
		int ta_width = block->padding[LEFT] + block->width +
				block->padding[RIGHT];
		int ta_height = block->padding[TOP] + block->height +
				block->padding[BOTTOM];
		font_plot_style_from_css(&content->unit_len_ctx,
				block->style, &fstyle);
		fstyle.background = NS_TRANSPARENT;
		textarea_set_layout(block->gadget->data.text.ta,
				&fstyle, ta_width, ta_height,
				block->padding[TOP], block->padding[RIGHT],
				block->padding[BOTTOM], block->padding[LEFT]);
	}
}

/* Documented in layout_intertnal.h */
bool layout_block_context(
		struct box *block,
		int viewport_height,
		html_content *content)
{
	struct box *box;
	int cx, cy;  /**< current coordinates */
	int max_pos_margin = 0;
	int max_neg_margin = 0;
	int y = 0;
	int lm, rm;
	struct box *margin_collapse = NULL;
	bool in_margin = false;
	/* a block that margins collapse through, and how far down it is all
	 * the same: the margins up to its own top one (CSS 2.1 8.3.1) */
	struct box *through = NULL;
	int through_y = 0, th_pos = 0, th_neg = 0;
	css_fixed gadget_size;
	css_unit gadget_unit; /* Checkbox / radio buttons */
	int mc_n, mc_w = 0, mc_gap = 0; /* columns */
	const int full_width = block->width;

	assert(block->type == BOX_BLOCK ||
			block->type == BOX_INLINE_BLOCK ||
			block->type == BOX_TABLE_CELL ||
			block->type == BOX_FLEX ||
			block->type == BOX_INLINE_FLEX);
	assert(block->width != UNKNOWN_WIDTH);
	assert(block->width != AUTO);

	WEBOS_BUSY();
	block->float_children = NULL;
	block->cached_place_below_level = 0;
	block->clear_level = 0;

	/* special case if the block contains an object */
	if (block->object) {
		int temp_width = block->width;
		if (!layout_block_object(block))
			return false;
		layout_get_object_dimensions(block, block->width, &temp_width,
				&block->height, INT_MIN, INT_MAX,
				INT_MIN, INT_MAX);
		return true;
	} else if (block->flags & REPLACE_DIM) {
		int temp_width = block->width;
		layout_get_object_dimensions(block, block->width, &temp_width,
				&block->height, INT_MIN, INT_MAX,
				INT_MIN, INT_MAX);
		return true;
	}

	/* special case if the block contains an radio button or checkbox */
	if (block->gadget && (block->gadget->type == GADGET_RADIO ||
			block->gadget->type == GADGET_CHECKBOX)) {
		/* form checkbox or radio button
		 * if width or height is AUTO, set it to 1em */
		gadget_unit = CSS_UNIT_EM;
		gadget_size = INTTOFIX(1);
		if (block->height == AUTO)
			block->height = FIXTOINT(css_unit_len2device_px(
					block->style,
					&content->unit_len_ctx,
					gadget_size, gadget_unit));
	}

	/* aspect-ratio: the height follows the width (inline-blocks,
	 * floats, flex and grid items get here with it unset) */
	if (block->height == AUTO) {
		int ah = layout_aspect_height(block, block->width);
		if (ah != AUTO)
			block->height = ah;
	}

	/* (its contents are laid out as one column first) */
	mc_n = layout_columns_of(block, &content->unit_len_ctx, &mc_w, &mc_gap);
	if (mc_n > 1)
		block->width = mc_w;

	box = block->children;
	/* set current coordinates to top-left of the block */
	cx = 0;
	y = cy = block->padding[TOP];
	if (box)
		box->y = block->padding[TOP];

	/* Step through the descendants of the block in depth-first order, but
	 * not into the children of boxes which aren't blocks. For example, if
	 * the tree passed to this function looks like this (box->type shown):
	 *
	 *  block -> BOX_BLOCK
	 *             BOX_BLOCK * (1)
	 *               BOX_INLINE_CONTAINER * (2)
	 *                 BOX_INLINE
	 *                 BOX_TEXT
	 *                 ...
	 *             BOX_BLOCK * (3)
	 *               BOX_TABLE * (4)
	 *                 BOX_TABLE_ROW
	 *                   BOX_TABLE_CELL
	 *                     ...
	 *                   BOX_TABLE_CELL
	 *                     ...
	 *               BOX_BLOCK * (5)
	 *                 BOX_INLINE_CONTAINER * (6)
	 *                   BOX_TEXT
	 *                   ...
	 * then the while loop will visit each box marked with *, setting box
	 * to each in the order shown. */
	while (box) {
		enum css_overflow_e overflow_x = CSS_OVERFLOW_VISIBLE;
		enum css_overflow_e overflow_y = CSS_OVERFLOW_VISIBLE;

		assert(box->type == BOX_BLOCK ||
				box->type == BOX_FLEX ||
				box->type == BOX_TABLE ||
				box->type == BOX_INLINE_CONTAINER);

		/* Tables are laid out before being positioned, because the
		 * position depends on the width which is calculated in
		 * table layout. Blocks and inline containers are positioned
		 * before being laid out, because width is not dependent on
		 * content, and the position is required during layout for
		 * correct handling of floats.
		 */

		if (box->style &&
				(css_computed_position(box->style) ==
					CSS_POSITION_ABSOLUTE ||
				 css_computed_position(box->style) ==
					CSS_POSITION_FIXED)) {
			box->x = box->parent->padding[LEFT];
			/* its static position is below the previous block's
			 * bottom margin (where a static box would start once
			 * the margins collapsed), not on its border edge */
			if (box->prev != NULL && margin_collapse == NULL &&
			    box->prev->style != NULL &&
			    css_computed_position(box->prev->style) !=
					CSS_POSITION_ABSOLUTE &&
			    css_computed_position(box->prev->style) !=
					CSS_POSITION_FIXED)
				box->y += max_pos_margin - max_neg_margin;
			/* absolute positioned; this element will establish
			 * its own block context when it gets laid out later,
			 * so no need to look at its children now. */
			goto advance_to_next_box;
		}

		/* If we don't know which box the current margin collapses
		 * through to, find out.  Update the pos/neg margin values. */
		if (margin_collapse == NULL) {
			th_pos = max_pos_margin;
			th_neg = max_neg_margin;
			margin_collapse = layout_next_margin_block(
					&content->unit_len_ctx, box, block,
					viewport_height,
					&max_pos_margin, &max_neg_margin);
			/* We have a margin that has not yet been applied. */
			in_margin = true;
		}

		/* Clearance. */
		y = 0;
		if (box->style && css_computed_clear(box->style) !=
				CSS_CLEAR_NONE)
			y = layout_clear(block->float_children,
					css_computed_clear(box->style));

		/* Find box's overflow properties */
		if (box->style) {
			overflow_x = box_overflow_x(box);
			overflow_y = box_overflow_y(box);
		}

		/* Blocks establishing a block formatting context get minimum
		 * left and right margins to avoid any floats. */
		lm = rm = 0;

		if (box->type == BOX_FLEX ||
		    box->type == BOX_BLOCK ||
		    box->flags & IFRAME) {
			if (lh__box_is_object(box) == false &&
					box->style &&
					(layout_flow_root(box) ||
					 overflow_x != CSS_OVERFLOW_VISIBLE ||
					 overflow_y != CSS_OVERFLOW_VISIBLE)) {
				/* box establishes new block formatting context
				 * so available width may be diminished due to
				 * floats. */
				int x0, x1, top;
				struct box *left, *right;
				top = cy + max_pos_margin - max_neg_margin;
				top = (top > y) ? top : y;
				x0 = cx;
				x1 = cx + box->parent->width -
						box->parent->padding[LEFT] -
						box->parent->padding[RIGHT];
				find_sides(block->float_children, top, top,
						&x0, &x1, &left, &right);
				/* calculate min required left & right margins
				 * needed to avoid floats */
				lm = x0 - cx;
				rm = cx + box->parent->width -
						box->parent->padding[LEFT] -
						box->parent->padding[RIGHT] -
						x1;
			}
			layout_block_find_dimensions(&content->unit_len_ctx,
					mc_n > 1 && box->parent == block &&
						layout_is_spanner(box) ?
						full_width : box->parent->width,
					viewport_height, lm, rm, box);
			if (box->type == BOX_BLOCK && !(box->flags & IFRAME)) {
				layout_block_add_scrollbar(box, RIGHT);
				layout_block_add_scrollbar(box, BOTTOM);
			}
		} else if (box->type == BOX_TABLE) {
			if (box->style != NULL) {
				enum css_width_e wtype;
				css_fixed width = 0;
				css_unit unit = CSS_UNIT_PX;

				wtype = css_computed_width(box->style, &width,
						&unit);

				if (wtype == CSS_WIDTH_AUTO) {
					/* max available width may be
					 * diminished due to floats. */
					int x0, x1, top;
					struct box *left, *right;
					top = cy + max_pos_margin -
							max_neg_margin;
					top = (top > y) ? top : y;
					x0 = cx;
					x1 = cx + box->parent->width -
						box->parent->padding[LEFT] -
						box->parent->padding[RIGHT];
					find_sides(block->float_children,
						top, top, &x0, &x1,
						&left, &right);
					/* calculate min required left & right
					 * margins needed to avoid floats */
					lm = x0 - cx;
					rm = cx + box->parent->width -
						box->parent->padding[LEFT] -
						box->parent->padding[RIGHT] -
						x1;
				}
			}
			if (!layout_table(box, box->parent->width - lm - rm,
					content))
				return false;
			layout_solve_width(box, box->parent->width, box->width,
					lm, rm, -1, -1);
		}

		/* Position box: horizontal. */
		box->x = box->parent->padding[LEFT] + box->margin[LEFT] +
				box->border[LEFT].width;
		cx += box->x;

		/* Position box: vertical. */
		if (box->border[TOP].width) {
			box->y += box->border[TOP].width;
			cy += box->border[TOP].width;
		}

		/* Vertical margin */
		if (((box->type == BOX_BLOCK && (box->flags & HAS_HEIGHT)) ||
		     box->type == BOX_FLEX ||
		     box->type == BOX_TABLE ||
		     (box->type == BOX_INLINE_CONTAINER &&
		      !box_is_first_child(box)) ||
		     margin_collapse == box ||
		     /* the margin collapses through this block into a
		      * descendant: it lies above this block's border edge
		      * (CSS 2.1 8.3.1), not inside it */
		     (box->type == BOX_BLOCK && margin_collapse != NULL &&
		      layout_box_is_ancestor(box, margin_collapse))) &&
		    in_margin == true) {
			/* Margin goes above this box. */
			cy += max_pos_margin - max_neg_margin;
			box->y += max_pos_margin - max_neg_margin;

			/* Current margin has been applied. */
			in_margin = false;
			max_pos_margin = max_neg_margin = 0;
		} else if (in_margin == true && through == NULL &&
				box->type == BOX_BLOCK && box->style != NULL) {
			th_pos = max(th_pos, box->margin[TOP]);
			th_neg = max(th_neg, -box->margin[TOP]);
			through = box;
			through_y = th_pos - th_neg;
		}

		/* Handle clearance */
		if (box->type != BOX_INLINE_CONTAINER &&
				(y > 0) && (cy < y)) {
			/* box clears something*/
			box->y += y - cy;
			cy = y;
		}

		/* Unless the box has an overflow style of visible, the box
		 * establishes a new block context. */
		if (box->type == BOX_FLEX ||
				(box->type == BOX_BLOCK && box->style &&
				 (layout_flow_root(box) ||
				  layout_box_is_button(box) ||
				  overflow_x != CSS_OVERFLOW_VISIBLE ||
				  overflow_y != CSS_OVERFLOW_VISIBLE))) {

			if (box->type == BOX_FLEX) {
				if (!layout_flex(box, box->width, content)) {
					return false;
				}
			} else {
				layout_block_context(box,
						viewport_height, content);
			}

			cy += box->padding[TOP];

			if (box->height == AUTO) {
				box->height = 0;
				layout_block_add_scrollbar(box, BOTTOM);
			}

			cx -= box->x;
			cy += box->height + box->padding[BOTTOM] +
					box->border[BOTTOM].width;
			y = box->y + box->padding[TOP] + box->height +
					box->padding[BOTTOM] +
					box->border[BOTTOM].width;

			/* Skip children, because they are done in the new
			 * block context */
			goto advance_to_next_box;
		}

		NSLOG(layout, DEBUG,  "box %p, cx %i, cy %i, width %i",
				box, cx, cy, box->width);

		/* Layout (except tables). */
		if (box->object) {
			if (!layout_block_object(box))
				return false;

		} else if (box->type == BOX_INLINE_CONTAINER) {
			box->width = box->parent->width;
			if (!layout_inline_container(box, box->width, block,
					cx, cy, content))
				return false;

		} else if (box->type == BOX_TABLE) {
			/* Move down to avoid floats if necessary. */
			int x0, x1;
			struct box *left, *right;
			y = cy;
			while (1) {
				enum css_width_e wtype;
				css_fixed width = 0;
				css_unit unit = CSS_UNIT_PX;

				wtype = css_computed_width(box->style,
						&width, &unit);

				x0 = cx;
				x1 = cx + box->parent->width;
				find_sides(block->float_children, y,
						y + box->height,
						&x0, &x1, &left, &right);
				if (wtype == CSS_WIDTH_AUTO)
					break;
				if (box->width <= x1 - x0)
					break;
				if (!left && !right)
					break;
				else if (!left)
					y = right->y + right->height + 1;
				else if (!right)
					y = left->y + left->height + 1;
				else if (left->y + left->height <
						right->y + right->height)
					y = left->y + left->height + 1;
				else
					y = right->y + right->height + 1;
			}
			box->x += x0 - cx;
			cx = x0;
			box->y += y - cy;
			cy = y;
		}

		/* Advance to next box. */
		if (box->type == BOX_BLOCK && !box->object && !(box->iframe) &&
				box->children) {
			/* Down into children. */

			if (box == margin_collapse) {
				/* Current margin collapsed though to this box.
				 * Unset margin_collapse. */
				margin_collapse = NULL;
			}

			y = box->padding[TOP];
			box = box->children;
			box->y = y;
			cy += y;
			continue;
		} else if (box->type == BOX_BLOCK || box->object ||
				box->flags & IFRAME)
			cy += box->padding[TOP];

		if (box->type == BOX_BLOCK && box->height == AUTO) {
			box->height = 0;
			layout_block_add_scrollbar(box, BOTTOM);
		}
		/* an empty block still has its min- and max-height */
		if (box->type == BOX_BLOCK && box->style && !box->object &&
				!(box->flags & IFRAME))
			layout_apply_minmax_height(&content->unit_len_ctx,
					box, NULL);

		cy += box->height + box->padding[BOTTOM] +
				box->border[BOTTOM].width;
		cx -= box->x;
		y = box->y + box->padding[TOP] + box->height +
				box->padding[BOTTOM] +
				box->border[BOTTOM].width;
		if (box == through) {
			if (in_margin && box->height == 0)
				box->y += through_y;
			through = NULL;
		}

	advance_to_next_box:
		if (!box->next) {
			/* No more siblings:
			 * up to first ancestor with a sibling. */

			do {
				if (box == margin_collapse) {
					/* Current margin collapsed though to
					 * this box.  Unset margin_collapse. */
					margin_collapse = NULL;
				}

				/* Apply bottom margin */
				if (max_pos_margin < box->margin[BOTTOM])
					max_pos_margin = box->margin[BOTTOM];
				else if (max_neg_margin < -box->margin[BOTTOM])
					max_neg_margin = -box->margin[BOTTOM];

				box = box->parent;
				if (box == block)
					break;

				/* Margin is invalidated if this is a box
				 * margins can't collapse through. */
				if (box->type == BOX_BLOCK &&
						box->flags & MAKE_HEIGHT) {
					margin_collapse = NULL;
					in_margin = false;
					max_pos_margin = max_neg_margin = 0;
				}

				if (box->height == AUTO) {
					box->height = y - box->padding[TOP];

					if (box->type == BOX_BLOCK)
						layout_block_add_scrollbar(box,
								BOTTOM);
				} else if (y - box->padding[TOP] > box->height &&
						(layout_aspect_grows(box) ||
						 layout_height_keyword(box))) {
					box->height = y - box->padding[TOP];
				} else
					cy += box->height -
							(y - box->padding[TOP]);

				/* Apply any min-height and max-height to
				 * boxes in normal flow */
				if (box->style &&
					css_computed_position(box->style) !=
						CSS_POSITION_ABSOLUTE &&
						layout_apply_minmax_height(
							&content->unit_len_ctx,
							box, NULL)) {
					/* Height altered */
					/* Set current cy */
					cy += box->height -
							(y - box->padding[TOP]);
				}

				cy += box->padding[BOTTOM] +
						box->border[BOTTOM].width;
				cx -= box->x;
				y = box->y + box->padding[TOP] + box->height +
						box->padding[BOTTOM] +
						box->border[BOTTOM].width;
				if (box == through) {
					if (in_margin && box->height == 0)
						box->y += through_y;
					through = NULL;
				}

			} while (box->next == NULL);
			if (box == block)
				break;
		}

		/* To next sibling. */

		if (box == margin_collapse) {
			/* Current margin collapsed though to this box.
			 * Unset margin_collapse. */
			margin_collapse = NULL;
		}

		if (max_pos_margin < box->margin[BOTTOM])
			max_pos_margin = box->margin[BOTTOM];
		else if (max_neg_margin < -box->margin[BOTTOM])
			max_neg_margin = -box->margin[BOTTOM];
		if (in_margin) {
			th_pos = max(th_pos, box->margin[BOTTOM]);
			th_neg = max(th_neg, -box->margin[BOTTOM]);
		}

		box = box->next;
		box->y = y;
	}

	/* Account for bottom margin of last contained block */
	cy += max_pos_margin - max_neg_margin;

	/* Increase height to contain any floats inside (CSS 2.1 10.6.7). */
	for (box = block->float_children; box; box = box->next_float) {
		y = box->y + box->height + box->padding[BOTTOM] +
				box->border[BOTTOM].width + box->margin[BOTTOM];
		if (cy < y)
			cy = y;
	}

	if (mc_n > 1) {
		block->width = full_width;
		cy = layout_columns(block, mc_n, mc_w + mc_gap, cy);
	}

	if (block->height == AUTO) {
		int clamp = block->style == NULL ? CSS_LINE_CLAMP_NONE :
				css_computed_line_clamp(block->style);
		if (clamp != CSS_LINE_CLAMP_NONE &&
				block->type != BOX_TABLE_CELL) {
			struct layout_clamp_state st = { clamp, 0, NULL };
			if (layout_clamp_lines(block, 0, &st))
				cy = st.bottom;
		}
		block->height = cy - block->padding[TOP];
		if (block->type == BOX_BLOCK)
			layout_block_add_scrollbar(block, BOTTOM);
	} else if (cy - block->padding[TOP] > block->height &&
			((layout_aspect_grows(block) &&
			  !(block->flags & DEFINITE_H)) ||
			 layout_height_keyword(block))) {
		block->height = cy - block->padding[TOP];
	}

	if (block->style && css_computed_position(block->style) !=
			CSS_POSITION_ABSOLUTE) {
		/* Block is in normal flow */
		layout_apply_minmax_height(&content->unit_len_ctx, block, NULL);
	}

	/* what a button holds is centred in its height (HTML 15.5.2) */
	if (layout_box_is_button(block) &&
			block->height > cy - block->padding[TOP]) {
		int dy = (block->height - (cy - block->padding[TOP])) / 2;
		for (box = block->children; box != NULL; box = box->next)
			if (!lh__box_is_float_box(box))
				box->y += dy;
		for (box = block->float_children; box != NULL;
				box = box->next_float)
			box->y += dy;
	}

	layout_text_control_fit(block, content);

	return true;
}

/**
 * Get a dom node's element tag type.
 *
 * \param[in]  node  Node to get tag type of.
 * \param[in]  type  Returns element tag type on success.
 * \return true if on success, false otherwise.
 */
static bool
layout__get_element_tag(
		const dom_node *node,
		dom_html_element_type *type)
{
	dom_html_element_type element_type;
	dom_node_type node_type;
	dom_exception exc;

	exc = dom_node_get_node_type(node, &node_type);
	if (exc != DOM_NO_ERR ||
	    node_type != DOM_ELEMENT_NODE) {
		return false;
	}

	exc = dom_html_element_get_tag_type(node, &element_type);
	if (exc != DOM_NO_ERR) {
		return false;
	}

	*type = element_type;
	return true;
}


/**
 * Check a node's tag type.
 *
 * \param[in]  node  Node to check tag type of.
 * \param[in]  type  Tag type to test for.
 * \return true if if node has given type, false otherwise.
 */
static inline bool
layout__check_element_type(
		const dom_node *node,
		dom_html_element_type type)
{
	dom_html_element_type element_type;

	if (!layout__get_element_tag(node, &element_type)) {
		return false;
	}

	return element_type == type;
}


/**
 * Helper to get attribute value from a LI node.
 *
 * \param[in]  li_node    DOM node for the LI element;
 * \param[out] value_out  Returns the value on success.
 * \return true if node has value, otherwise false.
 */
static bool
layout__get_li_value(dom_node *li_node, dom_long *value_out)
{
	dom_exception exc;
	dom_long value;
	bool has_value;

	/** \todo
	 * dom_html_li_element_get_value() is rubbish and we can't tell
	 * a lack of value attribute or invalid value from a perfectly
	 * valid '-1'.
	 *
	 * This helps for the common case of no value.  However we should
	 * fix libdom to have some kind of sane interface to get numerical
	 * attributes.
	 */
	exc = dom_element_has_attribute(li_node,
			corestring_dom_value,
			&has_value);
	if (exc != DOM_NO_ERR || has_value == false) {
		return false;
	}

	exc = dom_html_li_element_get_value(
			(dom_html_li_element *)li_node,
			&value);
	if (exc != DOM_NO_ERR) {
		return false;
	}

	*value_out = value;
	return true;
}


/**
 * Helper to get start attribute value from a OL node.
 *
 * \param[in]  ol_node    DOM node for the OL element;
 * \param[out] start_out  Returns the value on success.
 * \return true if node has value, otherwise false.
 */
static bool
layout__get_ol_start(dom_node *ol_node, dom_long *start_out)
{
	dom_exception exc;
	dom_long start;
	bool has_start;

	/** \todo
	 * see layout__get_li_value().
	 */
	exc = dom_element_has_attribute(ol_node,
			corestring_dom_start,
			&has_start);
	if (exc != DOM_NO_ERR || has_start == false) {
		return false;
	}

	exc = dom_html_olist_element_get_start(
			(dom_html_olist_element *)ol_node,
			&start);
	if (exc != DOM_NO_ERR) {
		return false;
	}

	*start_out = start;
	return true;
}


/**
 * Helper to get reversed attribute value from a OL node.
 *
 * \param[in]  ol_node    DOM node for the OL element;
 * \return true if node has reversed, otherwise false.
 */
static bool
layout__get_ol_reversed(dom_node *ol_node)
{
	dom_exception exc;
	bool has_reversed;

	exc = dom_element_has_attribute(ol_node,
			corestring_dom_reversed,
			&has_reversed);
	if (exc != DOM_NO_ERR) {
		return false;
	}

	return has_reversed;
}


/**
 * Get the number of list items for a list owner.
 *
 * \param[in]  list_owner  DOM node to count list items for.
 * \param[in]  count_out   Returns list item count on success.
 * \return true on success, otherwise false.
 */
static bool
layout__get_list_item_count(
		dom_node *list_owner, dom_long *count_out)
{
	dom_html_element_type tag_type;
	dom_exception exc;
	dom_node *child;
	int count;

	if (list_owner == NULL) {
		return false;
	}

	if (!layout__get_element_tag(list_owner, &tag_type)) {
		return false;
	}

	if (tag_type != DOM_HTML_ELEMENT_TYPE_OL &&
	    tag_type != DOM_HTML_ELEMENT_TYPE_UL) {
		return false;
	}

	exc = dom_node_get_first_child(list_owner, &child);
	if (exc != DOM_NO_ERR) {
		return false;
	}

	count = 0;
	while (child != NULL) {
		dom_node *temp_node;

		if (layout__check_element_type(child,
				DOM_HTML_ELEMENT_TYPE_LI)) {
			struct box *child_box;
			if (dom_node_get_user_data(child,
					corestring_dom___ns_key_box_node_data,
					&child_box) != DOM_NO_ERR) {
				dom_node_unref(child);
				return false;
			}

			if (child_box != NULL &&
			    child_box->list_marker != NULL) {
				count++;
			}
		}

		exc = dom_node_get_next_sibling(child, &temp_node);
		dom_node_unref(child);
		if (exc != DOM_NO_ERR) {
			return false;
		}

		child = temp_node;
	}

	*count_out = count;
	return true;
}


/**
 * Handle list item counting, if this is a list owner box.
 *
 * \param[in]  box  Box to do list item counting for.
 */
static void
layout__ordered_list_count(
		struct box *box)
{
	dom_html_element_type tag_type;
	dom_exception exc;
	dom_node *child;
	int step = 1;
	dom_long next;

	if (box->node == NULL) {
		return;
	}

	if (!layout__get_element_tag(box->node, &tag_type)) {
		return;
	}

	if (tag_type != DOM_HTML_ELEMENT_TYPE_OL &&
	    tag_type != DOM_HTML_ELEMENT_TYPE_UL) {
		return;
	}

	next = 1;
	if (tag_type == DOM_HTML_ELEMENT_TYPE_OL) {
		bool have_start = layout__get_ol_start(box->node, &next);
		bool have_reversed = layout__get_ol_reversed(box->node);

		if (have_reversed) {
			step = -1;
		}

		if (!have_start && have_reversed) {
			layout__get_list_item_count(box->node, &next);
		}
	}

	exc = dom_node_get_first_child(box->node, &child);
	if (exc != DOM_NO_ERR) {
		return;
	}

	while (child != NULL) {
		dom_node *temp_node;

		if (layout__check_element_type(child,
				DOM_HTML_ELEMENT_TYPE_LI)) {
			struct box *child_box;

			if (dom_node_get_user_data(child,
					corestring_dom___ns_key_box_node_data,
					&child_box) != DOM_NO_ERR) {
				dom_node_unref(child);
				return;
			}

			if (child_box != NULL &&
			    child_box->list_marker != NULL) {
				dom_long value;
				struct box *marker = child_box->list_marker;
				if (layout__get_li_value(child, &value)) {
					marker->list_value = value;
					next = marker->list_value;
				} else {
					marker->list_value = next;
				}
				next += step;
			}
		}

		exc = dom_node_get_next_sibling(child, &temp_node);
		dom_node_unref(child);
		if (exc != DOM_NO_ERR) {
			return;
		}

		child = temp_node;
	}
}

/**
 * Set up the marker text for a numerical list item.
 *
 * \param[in]  content  The HTML content.
 * \param[in]  box      The list item's main box.
 */
static void
layout__set_numerical_marker_text(
		const html_content *content,
		struct box *box)
{
	struct box *marker = box->list_marker;
	size_t counter_len;
	css_error css_res;
	enum {
		/**
		 * initial length of a list marker buffer
		 *
		 * enough for 9,999,999,999,999,999,999 in decimal
		 * or five characters for 4-byte UTF-8.
		 */
		LIST_MARKER_SIZE = 20,
	};

	marker->text = talloc_array(content->bctx, char, LIST_MARKER_SIZE);
	if (marker->text == NULL) {
		return;
	}

	css_res = css_computed_format_list_style(box->style, marker->list_value,
			marker->text, LIST_MARKER_SIZE, &counter_len);
	if (css_res == CSS_OK) {
		if (counter_len > LIST_MARKER_SIZE) {
			/* Use computed size as marker did not fit in
			 * default allocation. */
			marker->text = talloc_realloc(content->bctx,
					marker->text,
					char,
					counter_len);
			if (marker->text == NULL) {
				return;
			}
			css_computed_format_list_style(box->style,
					marker->list_value, marker->text,
					counter_len, &counter_len);
		}
		marker->length = counter_len;
	}
}

/**
 * Find out if box's style represents a numerical list style type.
 *
 * \param[in]  b  Box with style to test.
 * \return true if box has numerical list style type, false otherwise.
 */
static bool
layout__list_item_is_numerical(
		const struct box *b)
{
	enum css_list_style_type_e t = css_computed_list_style_type(b->style);

	switch (t) {
	case CSS_LIST_STYLE_TYPE_DISC:   /* Fall through. */
	case CSS_LIST_STYLE_TYPE_CIRCLE: /* Fall through. */
	case CSS_LIST_STYLE_TYPE_SQUARE: /* Fall through. */
	case CSS_LIST_STYLE_TYPE_NONE:
		return false;

	default:
		return true;
	}
}

/**
 * How far below the top of a list item its first line of text is: the item's
 * padding, and that of blocks around the text.  The marker goes beside it.
 */
static int layout__first_line_y(const struct box *box, int marker_height)
{
	const struct box *c;
	int y = 0, depth;

	for (depth = 0; depth < 32; depth++) {
		for (c = box->children; c != NULL; c = c->next)
			if (c->height > 0 && c->type != BOX_FLOAT_LEFT &&
			    c->type != BOX_FLOAT_RIGHT &&
			    (c->style == NULL || !lh__box_is_absolute(c)))
				break;
		if (c == NULL)
			return 0;	/* no text: the item's own top */
		y += c->y;
		if (c->type == BOX_INLINE_CONTAINER) {
			for (c = c->children; c != NULL; c = c->next)
				if (c->type == BOX_TEXT && c->height > 0)
					break;
			if (c != NULL)
				y += c->y + (c->height - marker_height) / 2;
			return y;
		}
		if (c->type != BOX_BLOCK && c->type != BOX_FLEX)
			return y;
		box = c;
	}
	return 0;
}

/**
 * Layout list markers.
 */
static void
layout_lists(const html_content *content, struct box *box)
{
	struct box *child;

	layout__ordered_list_count(box);

	for (child = box->children; child; child = child->next) {
		if (child->list_marker) {
			struct box *marker = child->list_marker;

			if (layout__list_item_is_numerical(child)) {
				if (marker->text == NULL) {
					layout__set_numerical_marker_text(
							content, child);
				}
			}
			if (marker->object) {
				marker->width =
					content_get_width(marker->object);
				marker->x = -marker->width;
				marker->height =
					content_get_height(marker->object);
				marker->y = (line_height(
						&content->unit_len_ctx,
						marker->style) -
						marker->height) / 2;
			} else if (marker->text) {
				if (marker->width == UNKNOWN_WIDTH) {
					plot_font_style_t fstyle;
					font_plot_style_from_css(
							&content->unit_len_ctx,
							marker->style,
							&fstyle);
					content->font_func->width(&fstyle,
							marker->text,
							marker->length,
							&marker->width);
					marker->flags |= MEASURED;
				}
				marker->x = -marker->width;
				marker->y = 0;
				marker->height = line_height(
						&content->unit_len_ctx,
						marker->style);
			} else {
				marker->x = 0;
				marker->y = 0;
				marker->width = 0;
				marker->height = 0;
			}
			if (marker->height > 0)
				marker->y += layout__first_line_y(child,
						line_height(&content->unit_len_ctx,
							marker->style));
			/* Gap between marker and content */
			marker->x -= 4;
		}
		layout_lists(content, child);
	}
}


/**
 * Compute box offsets for a relatively or absolutely positioned box with
 * respect to a box.
 *
 * \param  unit_len_ctx           Length conversion context
 * \param  box               box to compute offsets for
 * \param  containing_block  box to compute percentages with respect to
 * \param  top               updated to top offset, or AUTO
 * \param  right             updated to right offset, or AUTO
 * \param  bottom            updated to bottom offset, or AUTO
 * \param  left              updated to left offset, or AUTO
 *
 * See CSS 2.1 9.3.2. containing_block must have width and height.
 */
static void
layout_compute_offsets(const css_unit_ctx *unit_len_ctx,
		       struct box *box,
		       struct box *containing_block,
		       int *top,
		       int *right,
		       int *bottom,
		       int *left)
{
	uint32_t type;
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	assert(containing_block->width != UNKNOWN_WIDTH);
	assert(containing_block->width != AUTO);
	assert(containing_block->height != AUTO);

	/* left */
	type = css_computed_left(box->style, &value, &unit);
	if (type == CSS_LEFT_SET) {
		if (unit == CSS_UNIT_PCT) {
			*left = lh__pct(unit_len_ctx, box->style, value,
					containing_block->width, false);
		} else {
			*left = lh__toint(css_unit_len2device_px(
					box->style, unit_len_ctx,
					value, unit));
		}
	} else {
		*left = AUTO;
	}

	/* right */
	type = css_computed_right(box->style, &value, &unit);
	if (type == CSS_RIGHT_SET) {
		if (unit == CSS_UNIT_PCT) {
			*right = lh__pct(unit_len_ctx, box->style, value,
					containing_block->width, false);
		} else {
			*right = lh__toint(css_unit_len2device_px(
					box->style, unit_len_ctx,
					value, unit));
		}
	} else {
		*right = AUTO;
	}

	/* top */
	type = css_computed_top(box->style, &value, &unit);
	if (type == CSS_TOP_SET) {
		if (unit == CSS_UNIT_PCT) {
			*top = lh__pct(unit_len_ctx, box->style, value,
					containing_block->height, false);
		} else {
			*top = lh__toint(css_unit_len2device_px(
					box->style, unit_len_ctx,
					value, unit));
		}
	} else {
		*top = AUTO;
	}

	/* bottom */
	type = css_computed_bottom(box->style, &value, &unit);
	if (type == CSS_BOTTOM_SET) {
		if (unit == CSS_UNIT_PCT) {
			*bottom = lh__pct(unit_len_ctx, box->style, value,
					containing_block->height, false);
		} else {
			*bottom = lh__toint(css_unit_len2device_px(
					box->style, unit_len_ctx,
					value, unit));
		}
	} else {
		*bottom = AUTO;
	}
}


/**
 * How much wider than their natural size the images in a row are when they
 * are stretched to a height of the row that is known.
 *
 * \param  box     flex container
 * \param  height  its height
 */
static int layout_flex_images_grow(const struct box *box, int height)
{
	struct box *c;
	int grow = 0;

	if ((box->type != BOX_FLEX && box->type != BOX_INLINE_FLEX) ||
	    layout_box_is_grid(box) || !lh__flex_main_is_horizontal(box) ||
	    css_computed_flex_wrap(box->style) != CSS_FLEX_WRAP_NOWRAP)
		return 0;
	for (c = box->children; c != NULL; c = c->next) {
		css_fixed v;
		css_unit u;
		int w0 = AUTO, h0 = AUTO, w1 = AUTO, h1 = height;

		if (c->style == NULL || !layout_box_is_replaced(c) ||
		    lh__box_is_absolute(c) ||
		    css_computed_width(c->style, &v, &u) != CSS_WIDTH_AUTO ||
		    css_computed_height(c->style, &v, &u) !=
				CSS_HEIGHT_AUTO ||
		    lh__box_align_self(box, c) != CSS_ALIGN_SELF_STRETCH)
			continue;
		layout_get_object_dimensions(c, 0, &w0, &h0, -1, -1, -1, -1);
		layout_get_object_dimensions(c, 0, &w1, &h1, -1, -1, -1, -1);
		grow += w1 - w0;
	}
	return grow;
}

/**
 * Layout and position an absolutely positioned box.
 *
 * \param  box               absolute box to layout and position
 * \param  containing_block  containing block
 * \param  cx                position of box relative to containing_block
 * \param  cy                position of box relative to containing_block
 * \param  content           memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 */
static bool
layout_absolute(struct box *box,
		struct box *containing_block,
		int cx, int cy,
		html_content *content)
{
	int static_left, static_top;  /* static position */
	int top, right, bottom, left;
	int width, height, max_width, min_width;
	int *margin = box->margin;
	int *padding = box->padding;
	struct box_border *border = box->border;
	int max_height, min_height;
	int available_width;
	int space;
	bool cb_padding = containing_block->type == BOX_BLOCK ||
			containing_block->type == BOX_INLINE_BLOCK ||
			containing_block->type == BOX_FLEX ||
			containing_block->type == BOX_INLINE_FLEX ||
			containing_block->type == BOX_TABLE_CELL;
	bool forced_height = false;
	int grow = 0;
	bool static_x, static_y, from_bottom;
	int fx = 0, fy = 0;	/* static position: half free spaces */
	const struct box *parent = box->parent;

	assert(box->type == BOX_BLOCK || box->type == BOX_TABLE ||
			box->type == BOX_INLINE_BLOCK ||
			box->type == BOX_FLEX ||
			box->type == BOX_INLINE_FLEX);

	/* The static position is where the box would be if it was not
	 * absolutely positioned. The x and y are filled in by
	 * layout_block_context(). */
	static_left = cx + box->x;
	static_top = cy + box->y;

	if (cb_padding) {
		/* Block level container => temporarily increase containing
		 * block dimensions to include padding (we restore this
		 * again at the end) */
		containing_block->width += containing_block->padding[LEFT] +
				containing_block->padding[RIGHT];
		containing_block->height += containing_block->padding[TOP] +
				containing_block->padding[BOTTOM];
	}

	available_width = containing_block->width;

	layout_compute_offsets(&content->unit_len_ctx, box, containing_block,
			&top, &right, &bottom, &left);

	static_x = left == AUTO && right == AUTO;
	static_y = top == AUTO && bottom == AUTO;
	from_bottom = top == AUTO && bottom != AUTO;
	if ((static_x || static_y) && parent != NULL && parent->style != NULL) {
		if (parent->type == BOX_FLEX ||
				parent->type == BOX_INLINE_FLEX) {
			if (layout_box_is_grid(parent))
				layout_grid_static_position(parent, box,
						&fx, &fy);
			else
				layout_flex_static_position(parent, box,
						&fx, &fy);
		} else if (parent->type == BOX_BLOCK && css_computed_direction(
				parent->style) == CSS_DIRECTION_RTL) {
			fx = 2;
		}
	}

	/* Pass containing block into layout_find_dimensions via the float
	 * containing block box member. This is unused for absolutely positioned
	 * boxes because a box can't be floated and absolutely positioned. */
	box->float_container = containing_block;
	layout_find_dimensions(&content->unit_len_ctx, available_width, -1,
			box, box->style, &width, &height,
			&max_width, &min_width, &max_height, &min_height,
			margin, padding, border);
	box->float_container = NULL;
	box->flags &= ~DEFINITE_H;

	if (layout_box_is_replaced(box)) {
		/* 10.3.8, 10.6.5; one with a ratio but no size (an <svg> with
		 * a viewBox) is as wide as there is room */
		int room = containing_block->width -
				(left == AUTO ? 0 : left) -
				(right == AUTO ? 0 : right) -
				(margin[LEFT] == AUTO ? 0 : margin[LEFT]) -
				(margin[RIGHT] == AUTO ? 0 : margin[RIGHT]) -
				border[LEFT].width - border[RIGHT].width -
				padding[LEFT] - padding[RIGHT];
		layout_get_object_dimensions(box, max(room, 0),
				&width, &height,
				min_width, max_width, min_height, max_height);
	} else if (height == AUTO && top != AUTO && bottom != AUTO &&
			box->type != BOX_TABLE &&
			containing_block->height != AUTO &&
			(layout_aspect_height(box, 1000) == AUTO ||
			 (width == AUTO && (left == AUTO || right == AUTO)))) {
		/* its height follows from its offsets: known before its
		 * contents are laid out, which are placed in it (a centred
		 * dialog in an inset: 0 overlay) */
		height = containing_block->height - top - bottom -
				(margin[TOP] == AUTO ? 0 : margin[TOP]) -
				(margin[BOTTOM] == AUTO ? 0 :
				 margin[BOTTOM]) -
				border[TOP].width - border[BOTTOM].width -
				padding[TOP] - padding[BOTTOM];
		if (max_height >= 0 && height > max_height)
			height = max_height;
		if (height < min_height)
			height = min_height;
		if (height < 0)
			height = 0;
		forced_height = true;
		box->flags |= DEFINITE_H;
		if (width == AUTO)
			width = layout_aspect_width(box, height);
		if (width == AUTO)
			grow = layout_flex_images_grow(box, height);
		box->min_width += grow;
		box->max_width += grow;
	}

	if (width == AUTO && left != AUTO && right != AUTO &&
			box->style != NULL && box->max_width != UNKNOWN_MAX_WIDTH &&
			css_computed_width_fit_content(box->style)) {
		/* between its offsets, but no wider than its contents (a
		 * dialog); auto margins then centre it */
		int mbp = (margin[LEFT] == AUTO ? 0 : margin[LEFT]) +
				border[LEFT].width + padding[LEFT] +
				padding[RIGHT] + border[RIGHT].width +
				(margin[RIGHT] == AUTO ? 0 : margin[RIGHT]);

		width = min(max(box->min_width, containing_block->width -
				left - right), box->max_width) - mbp;
		if (width < 0)
			width = 0;
	}

	/* 10.3.7 */
	NSLOG(layout, DEBUG,
	      "%i + %i + %i + %i + %i + %i + %i + %i + %i = %i",
	      left, margin[LEFT], border[LEFT].width, padding[LEFT], width,
	      padding[RIGHT], border[RIGHT].width, margin[RIGHT], right,
	      containing_block->width);


	if (left == AUTO && width == AUTO && right == AUTO) {
		if (margin[LEFT] == AUTO)
			margin[LEFT] = 0;
		if (margin[RIGHT] == AUTO)
			margin[RIGHT] = 0;
		left = static_left;

		width = min(max(box->min_width, available_width),
			box->max_width);
		width -= box->margin[LEFT] + box->border[LEFT].width +
			box->padding[LEFT] + box->padding[RIGHT] +
			box->border[RIGHT].width + box->margin[RIGHT];

		/* Adjust for {min|max}-width */
		if (max_width >= 0 && width > max_width) width = max_width;
		if (width < min_width) width = min_width;

		right = containing_block->width -
			left -
			margin[LEFT] - border[LEFT].width - padding[LEFT] -
			width -
			padding[RIGHT] - border[RIGHT].width - margin[RIGHT];
	} else if (left != AUTO && width != AUTO && right != AUTO) {

		/* Adjust for {min|max}-width */
		if (max_width >= 0 && width > max_width) width = max_width;
		if (min_width >  0 && width < min_width) width = min_width;

		if (margin[LEFT] == AUTO && margin[RIGHT] == AUTO) {
			space = containing_block->width -
					left - border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - right;
			if (space < 0) {
				margin[LEFT] = 0;
				margin[RIGHT] = space;
			} else {
				margin[LEFT] = margin[RIGHT] = space / 2;
			}
		} else if (margin[LEFT] == AUTO) {
			margin[LEFT] = containing_block->width -
					left - border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - margin[RIGHT] -
					right;
		} else if (margin[RIGHT] == AUTO) {
			margin[RIGHT] = containing_block->width -
					left - margin[LEFT] -
					border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - right;
		} else {
			right = containing_block->width -
					left - margin[LEFT] -
					border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - margin[RIGHT];
		}
	} else {
		if (margin[LEFT] == AUTO)
			margin[LEFT] = 0;
		if (margin[RIGHT] == AUTO)
			margin[RIGHT] = 0;

		if (left == AUTO && width == AUTO && right != AUTO) {
			available_width -= right;

			width = min(max(box->min_width, available_width),
				box->max_width);
			width -= box->margin[LEFT] + box->border[LEFT].width +
				box->padding[LEFT] + box->padding[RIGHT] +
				box->border[RIGHT].width + box->margin[RIGHT];

			/* Adjust for {min|max}-width */
			if (max_width >= 0 && width > max_width)
				width = max_width;
			if (width < min_width)
				width = min_width;

			left = containing_block->width -
					margin[LEFT] - border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - margin[RIGHT] -
					right;
		} else if (left == AUTO && width != AUTO && right == AUTO) {

			/* Adjust for {min|max}-width */
			if (max_width >= 0 && width > max_width)
				width = max_width;
			if (min_width >  0 && width < min_width)
				width = min_width;

			left = static_left;
			right = containing_block->width -
					left - margin[LEFT] -
					border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - margin[RIGHT];
		} else if (left != AUTO && width == AUTO && right == AUTO) {
			available_width -= left;

			width = min(max(box->min_width, available_width),
				box->max_width);
			width -= box->margin[LEFT] + box->border[LEFT].width +
				box->padding[LEFT] + box->padding[RIGHT] +
				box->border[RIGHT].width + box->margin[RIGHT];

			/* Adjust for {min|max}-width */
			if (max_width >= 0 && width > max_width)
				width = max_width;
			if (width < min_width)
				width = min_width;

			right = containing_block->width -
					left - margin[LEFT] -
					border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - margin[RIGHT];
		} else if (left == AUTO && width != AUTO && right != AUTO) {

			/* Adjust for {min|max}-width */
			if (max_width >= 0 && width > max_width)
				width = max_width;
			if (width < min_width)
				width = min_width;

			left = containing_block->width -
					margin[LEFT] - border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - margin[RIGHT] -
					right;
		} else if (left != AUTO && width == AUTO && right != AUTO) {
			width = containing_block->width -
					left - margin[LEFT] -
					border[LEFT].width -
					padding[LEFT] - padding[RIGHT] -
					border[RIGHT].width - margin[RIGHT] -
					right;

			/* Adjust for {min|max}-width */
			if (max_width >= 0 && width > max_width)
				width = max_width;
			if (width < min_width)
				width = min_width;

		} else if (left != AUTO && width != AUTO && right == AUTO) {

			/* Adjust for {min|max}-width */
			if (max_width >= 0 && width > max_width)
				width = max_width;
			if (width < min_width)
				width = min_width;

			right = containing_block->width -
					left - margin[LEFT] -
					border[LEFT].width -
					padding[LEFT] - width - padding[RIGHT] -
					border[RIGHT].width - margin[RIGHT];
		}
	}

	NSLOG(layout, DEBUG,
	      "%i + %i + %i + %i + %i + %i + %i + %i + %i = %i",
	      left, margin[LEFT], border[LEFT].width, padding[LEFT], width,
	      padding[RIGHT], border[RIGHT].width, margin[RIGHT], right,
	      containing_block->width);

	if (static_x && fx != 0 && parent->width >= 0)
		left += (parent->width - (margin[LEFT] + border[LEFT].width +
				padding[LEFT] + width + padding[RIGHT] +
				border[RIGHT].width + margin[RIGHT])) * fx / 2;

	box->x = left + margin[LEFT] + border[LEFT].width - cx;
	if (cb_padding) {
		/* Block-level ancestor => reset container's width */
		containing_block->width -= containing_block->padding[LEFT] +
				containing_block->padding[RIGHT];
	} else {
		/** \todo inline ancestors */
	}
	box->min_width -= grow;
	box->max_width -= grow;
	box->width = width;
	box->height = height;

	if (box->type == BOX_BLOCK || box->type == BOX_INLINE_BLOCK ||
			box->object || box->flags & IFRAME) {
		if (!layout_block_context(box, -1, content))
			return false;
	} else if (box->type == BOX_TABLE) {
		/* layout_table also expects the containing block to be
		 * stored in the float_container field */
		box->float_container = containing_block;
		/* \todo  layout_table considers margins etc. again */
		if (!layout_table(box, width, content))
			return false;
		box->float_container = NULL;
		layout_solve_width(box, box->parent->width, box->width, 0, 0,
				-1, -1);
	} else if (box->type == BOX_FLEX || box->type == BOX_INLINE_FLEX) {
		/* layout_table also expects the containing block to be
		 * stored in the float_container field */
		box->float_container = containing_block;
		if (forced_height) {
			if (!layout_flex_at_height(box, width, height,
					content))
				return false;
		} else if (!layout_flex(box, width, content)) {
			return false;
		}
		box->float_container = NULL;
	}
	if (height == AUTO && layout_aspect_height(box, width) != AUTO)
		/* the offsets do not stretch it */
		height = box->height;

	/* 10.6.4 */
	NSLOG(layout, DEBUG,
	      "%i + %i + %i + %i + %i + %i + %i + %i + %i = %i",
	      top, margin[TOP], border[TOP].width, padding[TOP], height,
	      padding[BOTTOM], border[BOTTOM].width, margin[BOTTOM], bottom,
	      containing_block->height);

	if (top == AUTO && height == AUTO && bottom == AUTO) {
		top = static_top;
		height = box->height;
		if (margin[TOP] == AUTO)
			margin[TOP] = 0;
		if (margin[BOTTOM] == AUTO)
			margin[BOTTOM] = 0;
		bottom = containing_block->height -
				top - margin[TOP] - border[TOP].width -
				padding[TOP] - height - padding[BOTTOM] -
				border[BOTTOM].width - margin[BOTTOM];
	} else if (top != AUTO && height != AUTO && bottom != AUTO) {
		if (margin[TOP] == AUTO && margin[BOTTOM] == AUTO) {
			space = containing_block->height -
					top - border[TOP].width - padding[TOP] -
					height - padding[BOTTOM] -
					border[BOTTOM].width - bottom;
			margin[TOP] = margin[BOTTOM] = space / 2;
		} else if (margin[TOP] == AUTO) {
			margin[TOP] = containing_block->height -
					top - border[TOP].width - padding[TOP] -
					height - padding[BOTTOM] -
					border[BOTTOM].width - margin[BOTTOM] -
					bottom;
		} else if (margin[BOTTOM] == AUTO) {
			margin[BOTTOM] = containing_block->height -
					top - margin[TOP] - border[TOP].width -
					padding[TOP] - height -
					padding[BOTTOM] - border[BOTTOM].width -
					bottom;
		} else {
			bottom = containing_block->height -
					top - margin[TOP] - border[TOP].width -
					padding[TOP] - height -
					padding[BOTTOM] - border[BOTTOM].width -
					margin[BOTTOM];
		}
	} else {
		if (margin[TOP] == AUTO)
			margin[TOP] = 0;
		if (margin[BOTTOM] == AUTO)
			margin[BOTTOM] = 0;
		if (top == AUTO && height == AUTO && bottom != AUTO) {
			height = box->height;
			top = containing_block->height -
					margin[TOP] - border[TOP].width -
					padding[TOP] - height -
					padding[BOTTOM] - border[BOTTOM].width -
					margin[BOTTOM] - bottom;
		} else if (top == AUTO && height != AUTO && bottom == AUTO) {
			top = static_top;
			bottom = containing_block->height -
					top - margin[TOP] - border[TOP].width -
					padding[TOP] - height -
					padding[BOTTOM] - border[BOTTOM].width -
					margin[BOTTOM];
		} else if (top != AUTO && height == AUTO && bottom == AUTO) {
			height = box->height;
			bottom = containing_block->height -
					top - margin[TOP] - border[TOP].width -
					padding[TOP] - height -
					padding[BOTTOM] - border[BOTTOM].width -
					margin[BOTTOM];
		} else if (top == AUTO && height != AUTO && bottom != AUTO) {
			top = containing_block->height -
					margin[TOP] - border[TOP].width -
					padding[TOP] - height -
					padding[BOTTOM] - border[BOTTOM].width -
					margin[BOTTOM] - bottom;
		} else if (top != AUTO && height == AUTO && bottom != AUTO) {
			height = containing_block->height -
					top - margin[TOP] - border[TOP].width -
					padding[TOP] - padding[BOTTOM] -
					border[BOTTOM].width - margin[BOTTOM] -
					bottom;
		} else if (top != AUTO && height != AUTO && bottom == AUTO) {
			bottom = containing_block->height -
					top - margin[TOP] - border[TOP].width -
					padding[TOP] - height -
					padding[BOTTOM] - border[BOTTOM].width -
					margin[BOTTOM];
		}
	}

	NSLOG(layout, DEBUG,
	      "%i + %i + %i + %i + %i + %i + %i + %i + %i = %i",
	      top, margin[TOP], border[TOP].width, padding[TOP], height,
	      padding[BOTTOM], border[BOTTOM].width, margin[BOTTOM], bottom,
	      containing_block->height);

	if (static_y && fy != 0 && parent->height != AUTO)
		top += (parent->height - (margin[TOP] + border[TOP].width +
				padding[TOP] + height + padding[BOTTOM] +
				border[BOTTOM].width + margin[BOTTOM])) *
				fy / 2;

	box->y = top + margin[TOP] + border[TOP].width - cy;
	box->height = height;
	/* (percentages are of the padding box) */
	if (layout_apply_minmax_height(&content->unit_len_ctx, box,
			containing_block) && from_bottom)
		box->y += height - box->height;
	if (box->gadget != NULL)
		layout_text_control_fit(box, content);
	if (cb_padding) {
		/* Block-level ancestor => reset container's height */
		containing_block->height -= containing_block->padding[TOP] +
				containing_block->padding[BOTTOM];
	} else {
		/** \todo Inline ancestors */
	}

	return true;
}


/* a transform other than none: such a box is the containing block of its
 * absolute and fixed descendants (CSS Transforms 1).  One that changes
 * nothing (translateZ(0)) counts as none, also for getComputedStyle */
static bool layout_box_transformed(const struct box *box)
{
	css_fixed l = 0;
	css_unit u = CSS_UNIT_PX;
	const css_computed_style *s = box->style;

	if (s == NULL || box->type == BOX_INLINE ||
			box->type == BOX_INLINE_END || box->type == BOX_TEXT ||
			box->type == BOX_BR)
		return false;
#define NOT(f, d) (css_computed_ns_##f(s, &l, &u) == CSS_NS_TRANSLATE_SET && \
		l != INTTOFIX(d))
	return NOT(translate_x, 0) || NOT(translate_y, 0) || NOT(rotate, 0) ||
			NOT(tscale_x, 1) || NOT(tscale_y, 1) || NOT(tskew, 0) ||
			NOT(itrans_x, 0) || NOT(itrans_y, 0) ||
			NOT(irotate, 0) || NOT(iscale_x, 1) || NOT(iscale_y, 1);
#undef NOT
}

/**
 * Recursively layout and position absolutely positioned boxes.
 *
 * \param  box               tree of boxes to layout
 * \param  containing_block  current containing block
 * \param  cx                position of box relative to containing_block
 * \param  cy                position of box relative to containing_block
 * \param  content           memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 */
static bool
layout_position_absolute(struct box *box,
			 struct box *containing_block,
			 int cx, int cy,
			 html_content *content)
{
	struct box *c;

	for (c = box->children; c; c = c->next) {
		if ((c->type == BOX_BLOCK || c->type == BOX_TABLE ||
				c->type == BOX_INLINE_BLOCK ||
				c->type == BOX_FLEX ||
				c->type == BOX_INLINE_FLEX) &&
				(css_computed_position(c->style) ==
						CSS_POSITION_ABSOLUTE ||
				 css_computed_position(c->style) ==
						CSS_POSITION_FIXED)) {
			struct box *cb = containing_block;
			int x = cx, y = cy;
			int cb_height = 0, cb_top = 0, cb_bottom = 0;
			bool ok;
			if (css_computed_position(c->style) ==
					CSS_POSITION_FIXED) {
				/* fixed: against the viewport (the canvas,
				 * as for boxes with no positioned ancestor),
				 * not the nearest positioned ancestor */
				cb = box;
				while (cb->parent != NULL &&
						!layout_box_transformed(cb))
					cb = cb->parent;
				box_coords(box, &x, &y);
				if (cb->parent != NULL) {
					int tx, ty;
					box_coords(cb, &tx, &ty);
					x -= tx;
					y -= ty;
				}
			}
			if (cb->parent == NULL) {
				/* the initial containing block is as high as
				 * the viewport, not as the page: a dialog is
				 * centred on the screen */
				cb_height = cb->height;
				cb_top = cb->padding[TOP];
				cb_bottom = cb->padding[BOTTOM];
				cb->height = FIXTOINT(css_unit_css2device_px(
					content->unit_len_ctx.viewport_height,
					content->unit_len_ctx.device_dpi));
				cb->padding[TOP] = cb->padding[BOTTOM] = 0;
			}
			ok = layout_absolute(c, cb, x, y, content);
			c->flags &= ~FILLS_VIEW;
			if (ok && css_computed_position(c->style) ==
					CSS_POSITION_FIXED &&
			    x + c->x <= 0 && y + c->y <= 0 &&
			    c->padding[LEFT] + c->width + c->padding[RIGHT] >=
					cb->width &&
			    c->padding[TOP] + c->height + c->padding[BOTTOM] >=
					cb->height)
				c->flags |= FILLS_VIEW;
			if (cb->parent == NULL) {
				cb->height = cb_height;
				cb->padding[TOP] = cb_top;
				cb->padding[BOTTOM] = cb_bottom;
			}
			if (!ok)
				return false;
			if (!layout_position_absolute(c, c, 0, 0, content))
				return false;
		} else if (c->style && (css_computed_position(c->style) ==
				CSS_POSITION_RELATIVE ||
				css_computed_position(c->style) ==
				CSS_POSITION_STICKY ||
				layout_box_transformed(c))) {
			if (!layout_position_absolute(c, c, 0, 0, content))
				return false;
		} else {
			int px, py;
			if (c->style && (css_computed_float(c->style) ==
						CSS_FLOAT_LEFT ||
					css_computed_float(c->style) ==
						CSS_FLOAT_RIGHT)) {
				/* Float x/y coords are relative to nearest
				 * ansestor with float_children, rather than
				 * relative to parent. Need to get x/y relative
				 * to parent */
				struct box *p;
				px = c->x;
				py = c->y;
				for (p = box->parent; p && !p->float_children;
						p = p->parent) {
					px -= p->x;
					py -= p->y;
				}
			} else {
				/* Not a float, so box x/y coords are relative
				 * to parent */
				px = c->x;
				py = c->y;
			}
			if (!layout_position_absolute(c, containing_block,
					cx + px, cy + py, content))
				return false;
		}
	}

	return true;
}


/**
 * Whether percentages of a block's height resolve (CSS 2.1 10.5): its height
 * is set, or a percentage of one that is.
 */
static bool layout_height_resolves(const struct box *b)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	for (; b != NULL; b = b->parent) {
		if (b->style == NULL || b->type == BOX_INLINE_CONTAINER)
			continue;	/* anonymous */
		if (b->flags & DEFINITE_H)
			return true;
		if (css_computed_height(b->style, &value, &unit) !=
				CSS_HEIGHT_SET)
			return false;
		if (unit != CSS_UNIT_PCT ||
		    css_computed_position(b->style) == CSS_POSITION_ABSOLUTE ||
		    css_computed_position(b->style) == CSS_POSITION_FIXED)
			return true;
	}
	return true;	/* of the viewport */
}

/**
 * Compute a box's relative offset as per CSS 2.1 9.4.3
 *
 * \param  unit_len_ctx  Length conversion context
 * \param  box	Box to compute relative offsets for.
 * \param  x	Receives relative offset in x.
 * \param  y	Receives relative offset in y.
 */
static void layout_compute_relative_offset(
		const css_unit_ctx *unit_len_ctx,
		struct box *box,
		int *x,
		int *y)
{
	int left, right, top, bottom;
	struct box *containing_block;

	assert(box && box->parent && box->style &&
			css_computed_position(box->style) ==
			CSS_POSITION_RELATIVE);

	if (box->float_container &&
			(css_computed_float(box->style) == CSS_FLOAT_LEFT ||
			css_computed_float(box->style) == CSS_FLOAT_RIGHT)) {
		containing_block = box->float_container;
	} else {
		containing_block = box->parent;
	}

	/* percentages are of the block around the line */
	while (containing_block->type == BOX_INLINE_CONTAINER &&
			containing_block->parent != NULL)
		containing_block = containing_block->parent;

	layout_compute_offsets(unit_len_ctx, box, containing_block,
			&top, &right, &bottom, &left);

	/* CSS 2.1 9.3.2: a percentage top or bottom is auto when the height
	 * of the containing block depends on its content */
	if ((top != AUTO || bottom != AUTO) &&
	    !layout_height_resolves(containing_block)) {
		css_fixed v = 0;
		css_unit t = CSS_UNIT_PX, b = CSS_UNIT_PX;
		/* (libcss gives one as minus the other if only one is set) */
		if ((css_computed_top(box->style, &v, &t) == CSS_TOP_SET &&
				t == CSS_UNIT_PCT) ||
		    (css_computed_bottom(box->style, &v, &b) ==
				CSS_BOTTOM_SET && b == CSS_UNIT_PCT))
			top = bottom = AUTO;
	}

	if (left == AUTO && right == AUTO)
		left = right = 0;
	else if (left == AUTO)
		/* left is auto => computed = -right */
		left = -right;
	else if (right == AUTO)
		/* right is auto => computed = -left */
		right = -left;
	else {
		/* over constrained => examine direction property
		 * of containing block */
		if (containing_block->style &&
				css_computed_direction(
				containing_block->style) ==
				CSS_DIRECTION_RTL) {
			/* right wins */
			left = -right;
		} else {
			/* assume LTR in all other cases */
			right = -left;
		}
	}

	assert(left == -right);

	if (top == AUTO && bottom == AUTO) {
		top = bottom = 0;
	} else if (top == AUTO) {
		top = -bottom;
	} else {
		/* bottom is AUTO, or neither are AUTO */
		bottom = -top;
	}

	NSLOG(layout, DEBUG,  "left %i, right %i, top %i, bottom %i", left,
	      right, top, bottom);

	*x = left;
	*y = top;
}


/* exported function documented in html/layout_internal.h */
css_fixed layout_box_rotation(const struct box *box)
{
	css_fixed r = 0, v = 0;
	css_unit u = CSS_UNIT_PX;
	if (css_computed_ns_rotate(box->style, &v, &u) ==
			CSS_NS_TRANSLATE_SET)
		r = v;
	if (css_computed_ns_irotate(box->style, &v, &u) ==
			CSS_NS_TRANSLATE_SET)
		r += v;
	return r >= INTTOFIX(360) ? r - INTTOFIX(360) : r;
}

/* a translation in px: percentages are of size */
static int layout_translate_px(const css_unit_ctx *unit_len_ctx,
		const struct box *box, uint8_t type, css_fixed l, css_unit u,
		int size)
{
	if (type != CSS_NS_TRANSLATE_SET || l == 0)
		return 0;
	if (u == CSS_UNIT_PCT)
		return css_calc_is(l) ?
			lh__pct(unit_len_ctx, box->style, l, size, false) :
			FIXTOINT(FDIV(FMUL(l, INTTOFIX(size)), F_100));
	return FIXTOINT(css_unit_len2device_px(box->style, unit_len_ctx,
			l, u));
}

/**
 * A box's translation (transform and translate), in px: percentages are of
 * its own border box.  Not for inline boxes (transforms do not apply to them).
 */
static void layout_translate_offset(const css_unit_ctx *unit_len_ctx,
		const struct box *box, int *x, int *y)
{
	css_fixed l = 0;
	css_unit u = CSS_UNIT_PX;
	uint8_t t;
	int w, h;

	if (box->style == NULL || box->type == BOX_INLINE ||
			box->type == BOX_INLINE_END || box->type == BOX_TEXT ||
			box->type == BOX_BR)
		return;
	w = box->border[LEFT].width + box->padding[LEFT] + box->width +
			box->padding[RIGHT] + box->border[RIGHT].width;
	h = box->border[TOP].width + box->padding[TOP] + box->height +
			box->padding[BOTTOM] + box->border[BOTTOM].width;
	t = css_computed_ns_translate_x(box->style, &l, &u);
	*x += layout_translate_px(unit_len_ctx, box, t, l, u, w);
	t = css_computed_ns_itrans_x(box->style, &l, &u);
	*x += layout_translate_px(unit_len_ctx, box, t, l, u, w);
	t = css_computed_ns_translate_y(box->style, &l, &u);
	*y += layout_translate_px(unit_len_ctx, box, t, l, u, h);
	t = css_computed_ns_itrans_y(box->style, &l, &u);
	*y += layout_translate_px(unit_len_ctx, box, t, l, u, h);
}


/**
 * Adjust positions of relatively positioned boxes.
 *
 * \param  unit_len_ctx  Length conversion context
 * \param  root  box to adjust the position of
 * \param  fp    box which forms the block formatting context for children of
 *		 "root" which are floats
 * \param  fx    x offset due to intervening relatively positioned boxes
 *               between current box, "root", and the block formatting context
 *               box, "fp", for float children of "root"
 * \param  fy    y offset due to intervening relatively positioned boxes
 *               between current box, "root", and the block formatting context
 *               box, "fp", for float children of "root"
 */
static void
layout_position_relative(
		const css_unit_ctx *unit_len_ctx,
		struct box *root,
		struct box *fp,
		int fx,
		int fy)
{
	struct box *box; /* for children of "root" */
	struct box *fn;  /* for block formatting context box for children of
			  * "box" */
	struct box *fc;  /* for float children of the block formatting context,
			  * "fp" */
	int x, y;	 /* for the offsets resulting from any relative
			  * positioning on the current block */
	int fnx, fny;    /* for affsets which apply to flat children of "box" */

	/**\todo ensure containing box is large enough after moving boxes */

	assert(root);

	/* Normal children */
	for (box = root->children; box; box = box->next) {

		if (box->type == BOX_TEXT)
			continue;

		/* If relatively positioned, get offsets */
		if (box->style && css_computed_position(box->style) ==
				CSS_POSITION_RELATIVE)
			layout_compute_relative_offset(
					unit_len_ctx, box, &x, &y);
		else
			x = y = 0;
		/* plus any transform translation */
		layout_translate_offset(unit_len_ctx, box, &x, &y);

		/* Adjust float coordinates.
		 * (note float x and y are relative to their block formatting
		 * context box and not their parent) */
		if (box->style && (css_computed_float(box->style) ==
					CSS_FLOAT_LEFT ||
				css_computed_float(box->style) ==
					CSS_FLOAT_RIGHT) &&
				(fx != 0 || fy != 0)) {
			/* box is a float and there is a float offset to
			 * apply */
			for (fc = fp->float_children; fc; fc = fc->next_float) {
				if (box == fc->children) {
					/* Box is floated in the block
					 * formatting context block, fp.
					 * Apply float offsets. */
					box->x += fx;
					box->y += fy;
					fx = fy = 0;
				}
			}
		}

		if (box->float_children) {
			fn = box;
			fnx = fny = 0;
		} else {
			fn = fp;
			fnx = fx + x;
			fny = fy + y;
		}

		/* recurse first */
		layout_position_relative(unit_len_ctx, box, fn, fnx, fny);

		/* Ignore things we're not interested in. */
		if (x == 0 && y == 0)
			continue;

		box->x += x;
		box->y += y;

		/* Handle INLINEs - their "children" are in fact
		 * the sibling boxes between the INLINE and
		 * INLINE_END boxes */
		if (box->type == BOX_INLINE && box->inline_end) {
			struct box *b;
			for (b = box->next; b && b != box->inline_end;
					b = b->next) {
				b->x += x;
				b->y += y;
			}
		}
	}
}


/**
 * Find a box's bounding box relative to itself, i.e. the box's border edge box
 *
 * \param  unit_len_ctx  Length conversion context
 * \param  box      box find bounding box of
 * \param  desc_x0  updated to left of box's bbox
 * \param  desc_y0  updated to top of box's bbox
 * \param  desc_x1  updated to right of box's bbox
 * \param  desc_y1  updated to bottom of box's bbox
 */
static void
layout_get_box_bbox(
		const css_unit_ctx *unit_len_ctx,
		struct box *box,
		int *desc_x0, int *desc_y0,
		int *desc_x1, int *desc_y1)
{
	*desc_x0 = -box->border[LEFT].width;
	*desc_y0 = -box->border[TOP].width;
	*desc_x1 = box->padding[LEFT] + box->width + box->padding[RIGHT] +
			box->border[RIGHT].width;
	*desc_y1 = box->padding[TOP] + box->height + box->padding[BOTTOM] +
			box->border[BOTTOM].width;

	/* To stop the top of text getting clipped when css line-height is
	 * reduced, we increase the top of the descendant bbox. */
	if (box->type == BOX_BLOCK && box->style != NULL &&
			box_overflow_y(box) ==
					CSS_OVERFLOW_VISIBLE &&
			box->object == NULL) {
		css_fixed font_size = 0;
		css_unit font_unit = CSS_UNIT_PT;
		int text_height;

		css_computed_font_size(box->style, &font_size, &font_unit);
		text_height = css_unit_len2device_px(box->style, unit_len_ctx,
				font_size, font_unit);
		text_height = FIXTOINT(text_height * 3 / 4);
		*desc_y0 = (*desc_y0 < -text_height) ? *desc_y0 : -text_height;
	}
}


/**
 * Apply changes to box descendant_[xy][01] values due to given child.
 *
 * \param  unit_len_ctx  Length conversion context
 * \param  box      box to update
 * \param  child    a box, which may affect box's descendant bbox
 * \param  off_x    offset to apply to child->x coord to treat as child of box
 * \param  off_y    offset to apply to child->y coord to treat as child of box
 */
static void
layout_update_descendant_bbox(
		const css_unit_ctx *unit_len_ctx,
		struct box *box,
		struct box *child,
		int off_x,
		int off_y)
{
	int child_desc_x0, child_desc_y0, child_desc_x1, child_desc_y1;

	/* get coordinates of child relative to box */
	int child_x = child->x - off_x;
	int child_y = child->y - off_y;

	bool html_object = (child->object &&
			content_get_type(child->object) == CONTENT_HTML);

	enum css_overflow_e overflow_x = CSS_OVERFLOW_VISIBLE;
	enum css_overflow_e overflow_y = CSS_OVERFLOW_VISIBLE;

	if (child->style != NULL) {
		overflow_x = box_overflow_x(child);
		overflow_y = box_overflow_y(child);
	}

	/* Get child's border edge */
	layout_get_box_bbox(unit_len_ctx, child,
			&child_desc_x0, &child_desc_y0,
			&child_desc_x1, &child_desc_y1);

	if (overflow_x == CSS_OVERFLOW_VISIBLE &&
			html_object == false) {
		/* get child's descendant bbox relative to box */
		child_desc_x0 = child->descendant_x0;
		child_desc_x1 = child->descendant_x1;
	}
	if (overflow_y == CSS_OVERFLOW_VISIBLE &&
			html_object == false) {
		/* get child's descendant bbox relative to box */
		child_desc_y0 = child->descendant_y0;
		child_desc_y1 = child->descendant_y1;
	}

	child_desc_x0 += child_x;
	child_desc_y0 += child_y;
	child_desc_x1 += child_x;
	child_desc_y1 += child_y;

	/* increase box's descendant bbox to contain descendants */
	if (child_desc_x0 < box->descendant_x0)
		box->descendant_x0 = child_desc_x0;
	if (child_desc_y0 < box->descendant_y0)
		box->descendant_y0 = child_desc_y0;
	if (box->descendant_x1 < child_desc_x1)
		box->descendant_x1 = child_desc_x1;
	if (box->descendant_y1 < child_desc_y1)
		box->descendant_y1 = child_desc_y1;
}


/**
 * A position: fixed box is painted by its stacking context, after the
 * positioned boxes that come before it in the tree. Painting goes parent by
 * parent, so a fixed box deep in plain boxes (a dialog) would be covered by an
 * earlier positioned sibling of one of those (its backdrop): list it with the
 * outermost such box, to be painted after it at that level (redraw.c).
 */
static void layout_lift_fixed(struct box *box)
{
	struct box *a, *b, *target = NULL, **end;
	int32_t z;

	if (css_computed_z_index(box->style, &z) == CSS_Z_INDEX_SET && z != 0)
		return;
	for (a = box->parent; a != NULL && a->parent != NULL; a = a->parent) {
		css_fixed op = INTTOFIX(1);
		if (a->type == BOX_FLOAT_LEFT || a->type == BOX_FLOAT_RIGHT)
			return;
		if (a->style != NULL) {
			if (css_computed_position(a->style) !=
					CSS_POSITION_STATIC)
				break;
			css_computed_opacity(a->style, &op);
			if (op != INTTOFIX(1))
				break;
			if ((a->parent->type == BOX_FLEX ||
			     a->parent->type == BOX_INLINE_FLEX) &&
			    css_computed_z_index(a->style, &z) ==
					CSS_Z_INDEX_SET)
				break;
		}
		for (b = a->prev; b != NULL; b = b->prev) {
			if (b->style != NULL && b->type != BOX_INLINE &&
			    b->type != BOX_INLINE_END && b->type != BOX_TEXT &&
			    css_computed_position(b->style) !=
					CSS_POSITION_STATIC &&
			    (css_computed_z_index(b->style, &z) !=
					CSS_Z_INDEX_SET || z == 0)) {
				target = a;
				break;
			}
		}
	}
	if (target == NULL)
		return;
	for (end = &target->layer_floats; *end != NULL;
			end = &(*end)->next_layer_float)
		;
	*end = box;
	box->next_layer_float = NULL;
	box->flags |= FLOAT_IN_LAYER;
}


/** is box the containing block of the absolute boxes in it? */
static bool layout_places_absolute(struct box *box)
{
	return box->style != NULL &&
		(css_computed_position(box->style) != CSS_POSITION_STATIC ||
		 layout_box_transformed(box));
}

/* the right and bottom of what can be scrolled to inside box (relative
 * to it): its descendant box, but position: fixed boxes do not count, as
 * they belong to the viewport (an off-screen fixed drawer or tab must not
 * widen the page).  \a escape: absolute boxes are placed by a box further
 * out (there was no positioned one yet), and do not count either */
static void layout_scroll_extent_box(const css_unit_ctx *unit_len_ctx,
		struct box *box, int *x1, int *y1, bool escape, int depth)
{
	struct box *child;
	int bx0, by0, bx1, by1;

	layout_get_box_bbox(unit_len_ctx, box, &bx0, &by0, &bx1, &by1);
	*x1 = bx1;
	*y1 = by1;
	if (box->type == BOX_INLINE || box->type == BOX_TEXT ||
	    box->type == BOX_INLINE_END || (box->flags & REPLACE_DIM) ||
	    depth > 200) {
		if (box->descendant_x1 > *x1) *x1 = box->descendant_x1;
		if (box->descendant_y1 > *y1) *y1 = box->descendant_y1;
		return;
	}
	if (box->list_marker != NULL) {
		child = box->list_marker;
		if (child->x - 0 + child->descendant_x1 > *x1)
			*x1 = child->x + child->descendant_x1;
		if (child->y + child->descendant_y1 > *y1)
			*y1 = child->y + child->descendant_y1;
	}
	for (child = box->children; child != NULL; child = child->next) {
		int cx1, cy1;
		if (child->type == BOX_FLOAT_LEFT ||
		    child->type == BOX_FLOAT_RIGHT)
			continue;
		if (child->style != NULL && css_computed_position(child->style)
				== CSS_POSITION_FIXED)
			continue;
		if (escape && child->style != NULL &&
		    css_computed_position(child->style) ==
				CSS_POSITION_ABSOLUTE)
			continue;
		if (box->style && box_overflow_x(box) ==
				CSS_OVERFLOW_HIDDEN &&
		    box_overflow_y(box) ==
				CSS_OVERFLOW_HIDDEN)
			break;
		if (child->style != NULL &&
		    (box_overflow_x(child) !=
				CSS_OVERFLOW_VISIBLE ||
		     box_overflow_y(child) !=
				CSS_OVERFLOW_VISIBLE)) {
			/* clips its content: as layout_update_descendant_bbox */
			cx1 = child->descendant_x1;
			cy1 = child->descendant_y1;
			layout_get_box_bbox(unit_len_ctx, child,
					&bx0, &by0, &bx1, &by1);
			if (box_overflow_x(child) !=
					CSS_OVERFLOW_VISIBLE)
				cx1 = bx1;
			if (box_overflow_y(child) !=
					CSS_OVERFLOW_VISIBLE)
				cy1 = by1;
		} else {
			layout_scroll_extent_box(unit_len_ctx, child,
					&cx1, &cy1, escape &&
					!layout_places_absolute(child),
					depth + 1);
		}
		if (child->x + cx1 > *x1) *x1 = child->x + cx1;
		if (child->y + cy1 > *y1) *y1 = child->y + cy1;
	}
	for (child = box->float_children; child != NULL;
			child = child->next_float) {
		int cx1, cy1;
		layout_scroll_extent_box(unit_len_ctx, child, &cx1, &cy1,
				escape && !layout_places_absolute(child),
				depth + 1);
		if (child->x + cx1 > *x1) *x1 = child->x + cx1;
		if (child->y + cy1 > *y1) *y1 = child->y + cy1;
	}
}

/**
 * A scroller that is not positioned: does it have more to show than absolute
 * boxes which are not its own to place?
 */
static void layout_scroller_flags(const css_unit_ctx *unit_len_ctx,
		struct box *box)
{
	int x1, y1;
	uint8_t ox, oy;
	bool h, v;

	box->flags &= ~(NO_HSCROLL | NO_VSCROLL);
	if (box->style == NULL || box->children == NULL)
		return;
	ox = box_overflow_x(box);
	oy = box_overflow_y(box);
	h = ox == CSS_OVERFLOW_AUTO && box_hscrollbar_present(box);
	v = oy == CSS_OVERFLOW_AUTO && box_vscrollbar_present(box);
	if ((!h && !v) || layout_places_absolute(box))
		return;
	layout_scroll_extent_box(unit_len_ctx, box, &x1, &y1, true, 0);
	if (h && x1 <= box->padding[LEFT] + box->width + box->padding[RIGHT] +
			box->border[RIGHT].width)
		box->flags |= NO_HSCROLL;
	if (v && y1 <= box->padding[TOP] + box->height + box->padding[BOTTOM] +
			box->border[BOTTOM].width)
		box->flags |= NO_VSCROLL;
}


/**
 * Recursively calculate the descendant_[xy][01] values for a laid-out box tree
 * and inform iframe browser windows of their size and position.
 *
 * \param  unit_len_ctx  Length conversion context
 * \param  box      tree of boxes to update
 */
static void layout_calculate_descendant_bboxes(
		const css_unit_ctx *unit_len_ctx,
		struct box *box)
{
	struct box *child;

	assert(box->width != UNKNOWN_WIDTH);
	assert(box->height != AUTO);
	/* assert((box->width >= 0) && (box->height >= 0)); */

	box->layer_floats = NULL;
	box->flags &= ~FLOAT_IN_LAYER;

	/* Initialise box's descendant box to border edge box */
	layout_get_box_bbox(unit_len_ctx, box,
			&box->descendant_x0, &box->descendant_y0,
			&box->descendant_x1, &box->descendant_y1);

	/* Extend it to contain HTML contents if box is replaced */
	if (box->object && content_get_type(box->object) == CONTENT_HTML) {
		if (box->descendant_x1 < content_get_width(box->object))
			box->descendant_x1 = content_get_width(box->object);
		if (box->descendant_y1 < content_get_height(box->object))
			box->descendant_y1 = content_get_height(box->object);
	}

	/* and down the page */
	if (box->flags & FILLS_VIEW) {
		struct box *root = box;
		int y = 0, h;
		for (; root->parent != NULL; root = root->parent)
			y += root->y;
		h = root->padding[TOP] + root->height + root->padding[BOTTOM];
		if (box->descendant_y1 < h - y)
			box->descendant_y1 = h - y;
	}

	/* and to cover its rotated box when rotated (transform: rotate()
	 * is drawn for replaced content, see redraw.c) */
	if (box->object && box->style != NULL) {
		css_fixed rv = layout_box_rotation(box), ov = 0;
		css_unit ou = CSS_UNIT_PX;
		if (rv != 0) {
			int bx = -box->border[LEFT].width;
			int by = -box->border[TOP].width;
			int bw = box->border[LEFT].width + box->padding[LEFT] +
				box->width + box->padding[RIGHT] +
				box->border[RIGHT].width;
			int bh = box->border[TOP].width + box->padding[TOP] +
				box->height + box->padding[BOTTOM] +
				box->border[BOTTOM].width;
			float ox = bx + bw / 2.0f, oy = by + bh / 2.0f;
			float rad = FIXTOFLT(rv) * 0.017453293f;
			float cs = cosf(rad), sn = sinf(rad);
			int k;
			if (css_computed_ns_torigin_x(box->style, &ov, &ou) ==
					CSS_NS_TRANSLATE_SET)
				ox = bx + (ou == CSS_UNIT_PCT ?
					FIXTOFLT(ov) * bw / 100 :
					FIXTOFLT(css_unit_len2device_px(
						box->style, unit_len_ctx,
						ov, ou)));
			if (css_computed_ns_torigin_y(box->style, &ov, &ou) ==
					CSS_NS_TRANSLATE_SET)
				oy = by + (ou == CSS_UNIT_PCT ?
					FIXTOFLT(ov) * bh / 100 :
					FIXTOFLT(css_unit_len2device_px(
						box->style, unit_len_ctx,
						ov, ou)));
			for (k = 0; k < 4; k++) {
				float dx = (k & 1 ? bx + bw : bx) - ox;
				float dy = (k & 2 ? by + bh : by) - oy;
				int px = (int) (cs * dx - sn * dy + ox);
				int py = (int) (sn * dx + cs * dy + oy);
				if (px < box->descendant_x0)
					box->descendant_x0 = px;
				if (px + 1 > box->descendant_x1)
					box->descendant_x1 = px + 1;
				if (py < box->descendant_y0)
					box->descendant_y0 = py;
				if (py + 1 > box->descendant_y1)
					box->descendant_y1 = py + 1;
			}
		}
	}

	if (box->iframe != NULL) {
		int x, y;
		box_coords(box, &x, &y);

		browser_window_set_position(box->iframe, x, y);
		browser_window_set_dimensions(box->iframe,
				box->width, box->height);
		browser_window_reformat(box->iframe, true,
				box->width, box->height);
	}

	if (box->type == BOX_INLINE || box->type == BOX_TEXT)
		return;

	if (box->type == BOX_INLINE_END) {
		box = box->inline_end;
		for (child = box->next; child;
				child = child->next) {
			if (child->type == BOX_FLOAT_LEFT ||
					child->type == BOX_FLOAT_RIGHT)
				continue;

			layout_update_descendant_bbox(unit_len_ctx, box, child,
					box->x, box->y);

			if (child == box->inline_end)
				break;
		}
		return;
	}

	if (box->flags & REPLACE_DIM)
		/* Box's children aren't displayed if the box is replaced */
		return;

	for (child = box->children; child; child = child->next) {
		if (child->type == BOX_FLOAT_LEFT ||
				child->type == BOX_FLOAT_RIGHT)
			continue;

		layout_calculate_descendant_bboxes(unit_len_ctx, child);
		if (child->style != NULL && css_computed_position(
				child->style) == CSS_POSITION_FIXED)
			layout_lift_fixed(child);

		if (box->style && box_overflow_x(box) ==
				CSS_OVERFLOW_HIDDEN &&
				box_overflow_y(box) ==
				CSS_OVERFLOW_HIDDEN)
			continue;

		layout_update_descendant_bbox(unit_len_ctx, box, child, 0, 0);
	}

	for (child = box->float_children; child; child = child->next_float) {
		assert(child->type == BOX_FLOAT_LEFT ||
				child->type == BOX_FLOAT_RIGHT);

		layout_calculate_descendant_bboxes(unit_len_ctx, child);

		layout_update_descendant_bbox(unit_len_ctx, box, child, 0, 0);

		/* the boxes between the float and its block formatting
		 * context cover it too; the nearest positioned one paints
		 * it (it paints after the context's floats, see redraw.c),
		 * and must not be culled without it */
		if (child->parent != NULL && child->parent != box) {
			struct box *a, *layer = NULL;
			int ox = 0, oy = 0;
			for (a = child->parent; a != NULL && a != box;
					a = a->parent) {
				ox += a->x;
				oy += a->y;
				if (layer == NULL && a->style != NULL &&
				    css_computed_position(a->style) !=
						CSS_POSITION_STATIC)
					layer = a;
			}
			if (a == box) {
				for (a = child->parent; a != box;
						a = a->parent) {
					layout_update_descendant_bbox(
							unit_len_ctx, a,
							child, ox, oy);
					ox -= a->x;
					oy -= a->y;
				}
				if (layer != NULL) {
					child->flags |= FLOAT_IN_LAYER;
					child->next_layer_float =
							layer->layer_floats;
					layer->layer_floats = child;
				}
			}
		}
	}

	if (box->list_marker) {
		child = box->list_marker;
		layout_calculate_descendant_bboxes(unit_len_ctx, child);

		layout_update_descendant_bbox(unit_len_ctx, box, child, 0, 0);
	}
	layout_scroller_flags(unit_len_ctx, box);
}


/* exported function documented in html/layout.h */
void layout_scroll_extent(const css_unit_ctx *unit_len_ctx,
		struct box *box, int *x1, int *y1)
{
	layout_scroll_extent_box(unit_len_ctx, box, x1, y1, false, 0);
}

/* exported function documented in html/layout.h */
bool layout_document(html_content *content, int width, int height)
{
	bool ret;
	struct box *doc = content->layout;
	const struct gui_layout_table *font_func = content->font_func;

	NSLOG(layout, DEBUG, "Doing layout to %ix%i of %s",
			width, height, nsurl_access(content_get_url(
					&content->base)));

	layout_serial++;

	layout_minmax_block(doc, font_func, content);

	layout_block_find_dimensions(&content->unit_len_ctx,
			width, height, 0, 0, doc);
	doc->x = doc->margin[LEFT] + doc->border[LEFT].width;
	doc->y = doc->margin[TOP] + doc->border[TOP].width;
	width -= doc->margin[LEFT] + doc->border[LEFT].width +
			doc->padding[LEFT] + doc->padding[RIGHT] +
			doc->border[RIGHT].width + doc->margin[RIGHT];
	if (width < 0) {
		width = 0;
	}
	doc->width = width;

	ret = layout_block_context(doc, height, content);

	/* make <html> and <body> fill available height */
	if (doc->y + doc->padding[TOP] + doc->height + doc->padding[BOTTOM] +
			doc->border[BOTTOM].width + doc->margin[BOTTOM] <
			height) {
		doc->height = height - (doc->y + doc->padding[TOP] +
				doc->padding[BOTTOM] +
				doc->border[BOTTOM].width +
				doc->margin[BOTTOM]);
		if (doc->children)
			doc->children->height = doc->height -
					(doc->children->margin[TOP] +
					 doc->children->border[TOP].width +
					 doc->children->padding[TOP] +
					 doc->children->padding[BOTTOM] +
					 doc->children->border[BOTTOM].width +
					 doc->children->margin[BOTTOM]);
	}

	layout_lists(content, doc);
	/* boxes with no positioned ancestor are placed against the initial
	 * containing block (the canvas origin), not the root element's box,
	 * which may have a margin or border */
	layout_position_absolute(doc, doc, doc->x, doc->y, content);
	layout_position_relative(&content->unit_len_ctx, doc, doc, 0, 0);

	layout_calculate_descendant_bboxes(&content->unit_len_ctx, doc);

	return ret;
}
