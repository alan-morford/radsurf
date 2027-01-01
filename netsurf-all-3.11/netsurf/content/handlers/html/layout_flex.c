/*
 * Copyright 2022 Michael Drake <tlsa@netsurf-browser.org>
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
 * HTML layout implementation: display: flex.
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

#include <string.h>

#include "utils/log.h"
#include "utils/utils.h"
#include "netsurf/content.h"
#include "content/content.h"

#include "html/box.h"
#include "html/html.h"
#include "html/private.h"
#include "html/box_inspect.h"
#include "html/layout_internal.h"

/* exported, documented in html/layout_internal.h */
unsigned int layout_serial;

/**
 * Flex item data
 */
struct flex_item_data {
	enum css_flex_basis_e basis;
	css_fixed basis_length;
	css_unit basis_unit;
	struct box *box;

	css_fixed shrink;
	css_fixed grow;

	int min_main;
	int max_main;
	int min_cross;
	int max_cross;

	int target_main_size;
	int base_size;
	int forced_h;	/* height a column resolved for it, or -1 */
	int ratio_h;		/**< height a ratio's width follows from */
	int max_main_w;		/**< a row item's max-width, or -1 */
	int replaced_w;		/**< an image's width by its height, or AUTO */
	int auto_min_h;	/* column item: automatic minimum height (its
			 * content height, for min-height: auto) or 0 */
	size_t doc_index;
	int main_size;
	size_t line;

	bool freeze;
	bool min_violation;
	bool max_violation;
};

/**
 * Flex line data
 */
struct flex_line_data {
	int ascent;		/**< baseline of the items aligned by it */

	int main_size;
	int cross_size;

	int used_main_size;
	int main_auto_margin_count;
	int gaps;		/**< total main-axis gap between items */

	int pos;

	size_t first;
	size_t count;
	size_t frozen;
};

/**
 * Flex layout context
 */
struct flex_ctx {
	html_content *content;
	const struct box *flex;
	const css_unit_ctx *unit_len_ctx;

	int main_size;
	int cross_size;

	int available_main;
	int available_cross;
	/** column with an unset height: its min-height */
	int auto_min_main;

	bool horizontal;
	bool main_reversed;
	enum css_flex_wrap_e wrap;

	int main_gap;		/**< gap between items on a line */
	int cross_gap;		/**< gap between lines */

	struct flex_items {
		size_t count;
		struct flex_item_data *data;
	} item;

	struct flex_lines {
		size_t count;
		size_t alloc;
		struct flex_line_data *data;
	} line;
};

/**
 * Destroy a flex layout context
 *
 * \param[in] ctx  Flex layout context
 */
static void layout_flex_ctx__destroy(struct flex_ctx *ctx)
{
	if (ctx != NULL) {
		free(ctx->item.data);
		free(ctx->line.data);
		free(ctx);
	}
}

/**
 * Create a flex layout context
 *
 * \param[in] content  HTML content containing flex box
 * \param[in] flex     Box to create layout context for
 * \return flex layout context or NULL on error
 */
static struct flex_ctx *layout_flex_ctx__create(
		html_content *content,
		const struct box *flex)
{
	struct flex_ctx *ctx;

	ctx = calloc(1, sizeof(*ctx));
	if (ctx == NULL) {
		return NULL;
	}
	ctx->line.alloc = 1;

	ctx->item.count = box_count_children(flex);
	ctx->item.data = calloc(ctx->item.count, sizeof(*ctx->item.data));
	if (ctx->item.data == NULL) {
		layout_flex_ctx__destroy(ctx);
		return NULL;
	}

	ctx->line.alloc = 1;
	ctx->line.data = calloc(ctx->line.alloc, sizeof(*ctx->line.data));
	if (ctx->line.data == NULL) {
		layout_flex_ctx__destroy(ctx);
		return NULL;
	}

	ctx->flex = flex;
	ctx->content = content;
	ctx->unit_len_ctx = &content->unit_len_ctx;

	ctx->wrap = css_computed_flex_wrap(flex->style);
	ctx->horizontal = lh__flex_main_is_horizontal(flex);
	ctx->main_reversed = lh__flex_direction_reversed(flex);

	return ctx;
}

/**
 * Find box side representing the start of flex container in main direction.
 *
 * \param[in] ctx   Flex layout context.
 * \return the start side.
 */
static enum box_side layout_flex__main_start_side(
		const struct flex_ctx *ctx)
{
	if (ctx->horizontal) {
		return (ctx->main_reversed) ? RIGHT : LEFT;
	} else {
		return (ctx->main_reversed) ? BOTTOM : TOP;
	}
}

/**
 * Find box side representing the end of flex container in main direction.
 *
 * \param[in] ctx   Flex layout context.
 * \return the end side.
 */
static enum box_side layout_flex__main_end_side(
		const struct flex_ctx *ctx)
{
	if (ctx->horizontal) {
		return (ctx->main_reversed) ? LEFT : RIGHT;
	} else {
		return (ctx->main_reversed) ? TOP : BOTTOM;
	}
}

/**
 * Perform layout on a flex item
 *
 * \param[in] ctx              Flex layout context
 * \param[in] item             Item to lay out
 * \param[in] available_width  Available width for item in pixels
 * \return true on success false on failure
 */
/* a flex container being laid out again at the height its parent column
 * resolved for it (flex-grow/shrink): its height is then definite */
static struct box *layout_flex_forced_box;
static int layout_flex_forced_h;

static bool layout_flex_item_contents(
		const struct flex_ctx *ctx,
		const struct flex_item_data *item,
		int available_width)
{
	bool success;
	struct box *b = item->box;

	if (item->forced_h >= 0 && b->type == BOX_FLEX) {
		layout_flex_forced_box = b;
		layout_flex_forced_h = item->forced_h;
	}

	switch (b->type) {
	case BOX_BLOCK:
		success = layout_block_context(b, -1, ctx->content);
		break;
	case BOX_TABLE:
		b->float_container = b->parent;
		success = layout_table(b, available_width, ctx->content);
		b->float_container = NULL;
		break;
	case BOX_FLEX:
		b->float_container = b->parent;
		success = layout_flex(b, available_width, ctx->content);
		b->float_container = NULL;
		break;
	default:
		assert(0 && "Bad flex item back type");
		success = false;
		break;
	}

	layout_flex_forced_box = NULL;
	if (!success) {
		NSLOG(flex, ERROR, "box %p: layout failed", b);
	} else if (item->forced_h >= 0) {
		b->height = item->forced_h;
	}

	return success;
}

/**
 * Layout a flex item, or only set its height if that is what is wanted
 * (its height is automatic) and is known from before.
 */
static bool layout_flex_item(
		const struct flex_ctx *ctx,
		const struct flex_item_data *item,
		int available_width)
{
	struct box *b = item->box;
	int width = b->width;
	bool measure = b->height == AUTO && item->forced_h < 0 &&
			(b->type == BOX_BLOCK || b->type == BOX_FLEX);

	if (measure && layout_measured_height(b))
		return true;
	b->flags &= ~UNPLACED;
	if (!layout_flex_item_contents(ctx, item, available_width))
		return false;
	if (measure)
		layout_remember_height(b, width);
	return true;
}

/** Lay out the contents of an item that so far only had its height set */
static bool layout_flex__place_item(const struct flex_ctx *ctx,
		struct flex_item_data *item)
{
	struct box *b = item->box;
	int height = b->height, forced_h = item->forced_h;

	if ((b->flags & UNPLACED) == 0)
		return true;
	b->flags &= ~UNPLACED;
	item->forced_h = -1;
	b->height = AUTO;
	if (!layout_flex_item_contents(ctx, item, b->width))
		return false;
	item->forced_h = forced_h;
	b->height = height;
	return true;
}

/**
 * Layout the contents of the items that so far only had their height set.
 */
static bool layout_flex__place_contents(struct flex_ctx *ctx)
{
	for (size_t i = 0; i < ctx->item.count; i++) {
		if (!layout_flex__place_item(ctx, &ctx->item.data[i]))
			return false;
	}
	return true;
}

/** Whether a row's item is aligned by its baseline */
static bool layout_flex__by_baseline(const struct flex_ctx *ctx,
		const struct box *b)
{
	return ctx->horizontal &&
		lh__box_align_self(ctx->flex, b) == CSS_ALIGN_SELF_BASELINE &&
		b->margin[TOP] != AUTO && b->margin[BOTTOM] != AUTO;
}

/**
 * The automatic minimum width of a flex item: its content's minimum width,
 * except that a scroll container (overflow other than visible) has none.
 */
static inline int layout_flex__content_min_width(
		const struct flex_item_data *item)
{
	const struct box *b = item->box;

	if (b->style != NULL &&
	    box_overflow_x(b) != CSS_OVERFLOW_VISIBLE)
		return 0;
	/* only min-width: auto has an automatic minimum; an explicit
	 * min-width (min-width: 0 lets an item shrink below its content) is
	 * applied as min_main */
	if (b->style != NULL && !css_computed_min_width_is_auto(b->style))
		return 0;
	{
		/* a definite height and an aspect-ratio: the width that
		 * gives is its smallest (min-width: auto) */
		int aw = layout_aspect_width(b, item->ratio_h);
		if (aw != AUTO && aw + lh__delta_outer_width(b) > b->min_width)
			return aw + lh__delta_outer_width(b);
	}
	if (item->replaced_w != AUTO &&
	    item->replaced_w + lh__delta_outer_width(b) < b->min_width)
		return item->replaced_w + lh__delta_outer_width(b);
	{
		/* CSS Flexbox 4.5: with a definite width, the content-based
		 * minimum is the smaller of that width and the content's
		 * (a 60px icon box stays 60px whatever its content says;
		 * a percentage has been resolved by now) */
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;
		if (b->style != NULL && b->width != AUTO &&
		    css_computed_width(b->style, &value, &unit) ==
				CSS_WIDTH_SET &&
		    b->width + lh__delta_outer_width(b) < b->min_width)
			return b->width + lh__delta_outer_width(b);
	}
	return b->min_width;
}

/** The automatic minimum width, no more than max-width allows */
static inline int layout_flex__auto_min_width(
		const struct flex_item_data *item)
{
	int w = layout_flex__content_min_width(item);

	if (item->max_main_w >= 0 &&
	    w > item->max_main_w + lh__delta_outer_width(item->box))
		w = item->max_main_w + lh__delta_outer_width(item->box);
	return w;
}

/**
 * Calculate an item's base and target main sizes.
 *
 * \param[in] ctx              Flex layout context
 * \param[in] item             Item to get sizes of
 * \param[in] available_width  Available width in pixels
 * \return true on success false on failure
 */
static inline bool layout_flex__base_and_main_sizes(
		const struct flex_ctx *ctx,
		struct flex_item_data *item,
		int available_width)
{
	struct box *b = item->box;
	int content_min_width = layout_flex__auto_min_width(item);
	int content_max_width = b->max_width;
	int delta_outer_main = lh__delta_outer_main(ctx->flex, b);
	bool auto_height = b->height == AUTO;

	NSLOG(flex, DEEPDEBUG, "box %p: delta_outer_main: %i",
			b, delta_outer_main);

	if (item->basis == CSS_FLEX_BASIS_SET) {
		if (item->basis_unit == CSS_UNIT_PCT && ctx->horizontal) {
			item->base_size = lh__pct(ctx->unit_len_ctx,
					b->style, item->basis_length,
					available_width, true);
		} else if (item->basis_unit == CSS_UNIT_PCT) {
			/* a column's percentages are of its height; with
			 * no definite height the basis is the content
			 * (flex: 1, i.e. a basis of 0%, must not make a
			 * column's items collapse) */
			item->base_size = ctx->flex->height != AUTO ?
					lh__pct(ctx->unit_len_ctx, b->style,
						item->basis_length,
						ctx->flex->height, true) : AUTO;
		} else {
			item->base_size = FIXTOINT(css_unit_len2device_px(
					b->style, ctx->unit_len_ctx,
					item->basis_length,
					item->basis_unit));
		}
		if (item->base_size != AUTO && b->style != NULL &&
		    css_computed_box_sizing(b->style) ==
				CSS_BOX_SIZING_BORDER_BOX) {
			/* box-sizing: border-box: the basis is the border
			 * box (CSS Flexbox 7.2.3); it is kept as the content
			 * size here, padding and border are added below */
			int pb = ctx->horizontal ?
				b->padding[LEFT] + b->padding[RIGHT] +
				b->border[LEFT].width + b->border[RIGHT].width :
				b->padding[TOP] + b->padding[BOTTOM] +
				b->border[TOP].width + b->border[BOTTOM].width;
			item->base_size -= pb;
			if (item->base_size < 0)
				item->base_size = 0;
		}

	} else if (item->basis == CSS_FLEX_BASIS_AUTO) {
		item->base_size = ctx->horizontal ? b->width : b->height;
		if (!ctx->horizontal && item->base_size == AUTO &&
		    b->width != AUTO && layout_box_is_replaced(b)) {
			/* an image with one size given: the other follows
			 * its natural aspect ratio (CSS Flexbox 9.2.3 B) */
			int w = b->width, h = AUTO;
			layout_get_object_dimensions(b, 0, &w, &h, -1, -1,
					-1, -1);
			item->base_size = h;
		}
	} else {
		item->base_size = AUTO;
	}

	if (ctx->horizontal == false) {
		if (b->width == AUTO) {
			/* a stretched item of a single-line column is as
			 * wide as the container: measure it at that width,
			 * or its height (percentage padding, wrapped text)
			 * is that of a narrower box */
			if (ctx->wrap == CSS_FLEX_WRAP_NOWRAP &&
			    lh__box_align_self(ctx->flex, b) ==
					CSS_ALIGN_SELF_STRETCH &&
			    b->margin[LEFT] != AUTO &&
			    b->margin[RIGHT] != AUTO &&
			    !lh__box_is_absolute(b)) {
				/* (min-width: auto is no floor across the
				 * line: wide content overflows the item) */
				b->width = available_width -
						lh__delta_outer_width(b);
				if (item->max_cross >= 0 &&
				    b->width > item->max_cross)
					b->width = item->max_cross;
				if (b->width < item->min_cross)
					b->width = item->min_cross;
			} else if (layout_box_is_replaced(b)) {
				int h = b->height;
				layout_get_object_dimensions(b,
						available_width -
						lh__delta_outer_width(b),
						&b->width, &h,
						item->min_cross,
						item->max_cross,
						item->min_main,
						item->max_main);
			} else {
				b->width = min(max(content_min_width,
						available_width),
						content_max_width) -
						lh__delta_outer_width(b);
				if (item->max_cross >= 0 &&
				    b->width > item->max_cross)
					b->width = item->max_cross;
				if (b->width < item->min_cross)
					b->width = item->min_cross;
			}
		} else if (!layout_box_is_replaced(b)) {
			/* a width given is held to its limits as well
			 * (width: 0; min-width: 100%) */
			if (item->max_cross >= 0 &&
			    b->width > item->max_cross)
				b->width = item->max_cross;
			if (b->width < item->min_cross)
				b->width = item->min_cross;
		}

		if (!layout_flex_item(ctx, item, b->width)) {
			return false;
		}
		/* min-height: auto keeps a column's item from shrinking
		 * below its content (flex: 1 starts it at 0) */
		item->auto_min_h = 0;
		if ((item->basis == CSS_FLEX_BASIS_SET || auto_height) &&
		    b->style != NULL && b->height != AUTO &&
		    (css_computed_min_height_is_auto(b->style) ||
		     css_computed_min_height_keyword(b->style) !=
				CSS_SIZE_NO_KEYWORD) &&
		    box_overflow_y(b) ==
				CSS_OVERFLOW_VISIBLE)
			item->auto_min_h = b->height;
	}

	if (item->base_size == AUTO) {
		if (ctx->horizontal == false) {
			item->base_size = b->height;
		} else if (item->replaced_w != AUTO) {
			item->base_size = item->replaced_w;
		} else if (layout_aspect_width(b, item->ratio_h) != AUTO) {
			/* a definite height and an aspect-ratio: the width
			 * follows (its content is no wider than that) */
			item->base_size = layout_aspect_width(b,
					item->ratio_h);
		} else {
			item->base_size = (item->basis ==
					CSS_FLEX_BASIS_CONTENT &&
					css_computed_flex_basis_keyword(
						b->style) ==
					CSS_SIZE_MIN_CONTENT ? b->min_width :
					content_max_width) - delta_outer_main;
		}
	}

	item->base_size += delta_outer_main;

	item->target_main_size = item->base_size;
	item->main_size = item->base_size;
	if (ctx->horizontal && item->main_size < content_min_width)
		item->main_size = content_min_width;

	if (item->max_main > 0 &&
	    item->main_size > item->max_main + delta_outer_main) {
		item->main_size = item->max_main + delta_outer_main;
	}

	if (item->main_size < item->min_main + delta_outer_main) {
		item->main_size = item->min_main + delta_outer_main;
	}

	if (!ctx->horizontal &&
	    item->main_size < item->auto_min_h + delta_outer_main) {
		item->main_size = item->auto_min_h + delta_outer_main;
	}

	NSLOG(flex, DEEPDEBUG, "flex-item box: %p: base_size: %i, main_size %i",
			b, item->base_size, item->main_size);

	return true;
}

/**
 * Fill out all item's data in a flex container.
 *
 * \param[in] ctx              Flex layout context
 * \param[in] flex             Flex box
 * \param[in] available_width  Available width in pixels
 */
/** justify-content, with the physical and writing-mode sides as flex ones */
static uint8_t layout_flex__justify(const struct box *flex, bool overflow)
{
	uint8_t jc = css_computed_justify_content(flex->style);
	bool reversed = lh__flex_order_reversed(flex);

	if (jc == CSS_JUSTIFY_CONTENT_SAFE_CENTER)
		jc = overflow ? CSS_JUSTIFY_CONTENT_START :
				CSS_JUSTIFY_CONTENT_CENTER;
	else if (jc == CSS_JUSTIFY_CONTENT_SAFE_END)
		jc = overflow ? CSS_JUSTIFY_CONTENT_START :
				CSS_JUSTIFY_CONTENT_FLEX_END;

	/* a column has no left and right: start */
	if (jc == CSS_JUSTIFY_CONTENT_RIGHT || jc == CSS_JUSTIFY_CONTENT_LEFT)
		jc = !lh__flex_main_is_horizontal(flex) ||
		     (jc == CSS_JUSTIFY_CONTENT_RIGHT) ==
				(css_computed_direction(flex->style) ==
					CSS_DIRECTION_RTL) ?
				CSS_JUSTIFY_CONTENT_START :
				CSS_JUSTIFY_CONTENT_END;
	switch (jc) {
	case CSS_JUSTIFY_CONTENT_START:
		return reversed ? CSS_JUSTIFY_CONTENT_FLEX_END :
				CSS_JUSTIFY_CONTENT_FLEX_START;
	case CSS_JUSTIFY_CONTENT_END:
		return reversed ? CSS_JUSTIFY_CONTENT_FLEX_START :
				CSS_JUSTIFY_CONTENT_FLEX_END;
	default:
		return jc;
	}
}

/* exported interface, documented in html/layout_internal.h */
void layout_flex_static_position(const struct box *flex,
		const struct box *b, int *fx, int *fy)
{
	int main_pos, cross_pos;

	switch (layout_flex__justify(flex, false)) {
	case CSS_JUSTIFY_CONTENT_CENTER:
	case CSS_JUSTIFY_CONTENT_SPACE_AROUND:
	case CSS_JUSTIFY_CONTENT_SPACE_EVENLY:
		main_pos = 1;
		break;
	case CSS_JUSTIFY_CONTENT_FLEX_END:
		main_pos = 2;
		break;
	default:
		main_pos = 0;
		break;
	}
	if (lh__flex_direction_reversed(flex))
		main_pos = 2 - main_pos;
	switch (lh__box_align_self(flex, b)) {
	case CSS_ALIGN_SELF_CENTER:
		cross_pos = 1;
		break;
	case CSS_ALIGN_SELF_FLEX_END:
		cross_pos = 2;
		break;
	default:
		cross_pos = 0;
		break;
	}
	if (css_computed_flex_wrap(flex->style) == CSS_FLEX_WRAP_WRAP_REVERSE)
		cross_pos = 2 - cross_pos;
	*fx = lh__flex_main_is_horizontal(flex) ? main_pos : cross_pos;
	*fy = lh__flex_main_is_horizontal(flex) ? cross_pos : main_pos;
}

/**
 * Resolve a row-gap/column-gap value to pixels ("normal" is 0 in flex).
 */
static int layout_flex__gap(const struct flex_ctx *ctx, bool row,
		int pct_base)
{
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type = row ?
			css_computed_row_gap(ctx->flex->style, &len, &unit) :
			css_computed_column_gap(ctx->flex->style, &len, &unit);

	if (type != CSS_COLUMN_GAP_SET)
		return 0;
	if (unit == CSS_UNIT_PCT) {
		if (pct_base == AUTO || pct_base == UNKNOWN_WIDTH ||
		    pct_base < 0)
			return 0;
		return FPCT_OF_INT_TOINT(len, pct_base);
	}
	return FIXTOINT(css_unit_len2device_px(ctx->flex->style,
			ctx->unit_len_ctx, len, unit));
}

static int layout_flex__order_cmp(const void *a, const void *b)
{
	const struct flex_item_data *ia = a, *ib = b;
	int32_t oa = 0, ob = 0;

	css_computed_order(ia->box->style, &oa);
	css_computed_order(ib->box->style, &ob);
	if (oa != ob)
		return oa < ob ? -1 : 1;
	/* stable: keep document order */
	return ia->doc_index < ib->doc_index ? -1 :
			ia->doc_index > ib->doc_index;
}

static void layout_flex_ctx__populate_item_data(
		const struct flex_ctx *ctx,
		const struct box *flex,
		int available_width)
{
	size_t i = 0;
	bool horizontal = ctx->horizontal;

	for (struct box *b = flex->children; b != NULL; b = b->next) {
		struct flex_item_data *item = &ctx->item.data[i++];

		item->forced_h = -1;
		item->auto_min_h = 0;

		b->flags &= ~DEFINITE_H;
		b->float_container = b->parent;
		layout_find_dimensions(ctx->unit_len_ctx, available_width, -1,
				b, b->style, &b->width, &b->height,
				horizontal ? &item->max_main : &item->max_cross,
				horizontal ? &item->min_main : &item->min_cross,
				horizontal ? &item->max_cross : &item->max_main,
				horizontal ? &item->min_cross : &item->min_main,
				b->margin, b->padding, b->border);
		b->float_container = NULL;

		NSLOG(flex, DEEPDEBUG, "flex-item box: %p: width: %i",
				b, b->width);

		item->box = b;
		item->doc_index = i;
		item->basis = css_computed_flex_basis(b->style,
				&item->basis_length, &item->basis_unit);

		css_computed_flex_shrink(b->style, &item->shrink);
		css_computed_flex_grow(b->style, &item->grow);

		/* a height known before layout, that a width follows from
		 * by an aspect ratio: its own or the row's it is stretched
		 * to (CSS Flexbox 9.8) */
		item->ratio_h = AUTO;
		item->replaced_w = AUTO;
		item->max_main_w = horizontal ? item->max_main : -1;
		if (horizontal) {
			item->ratio_h = b->height;
			if (b->height == AUTO && flex->height != AUTO &&
			    ctx->wrap == CSS_FLEX_WRAP_NOWRAP &&
			    b->margin[TOP] != AUTO &&
			    b->margin[BOTTOM] != AUTO &&
			    !lh__box_is_absolute(b) &&
			    lh__box_align_self(flex, b) ==
					CSS_ALIGN_SELF_STRETCH) {
				int h = flex->height - lh__delta_outer_height(b);
				if (item->max_cross >= 0 && h > item->max_cross)
					h = item->max_cross;
				if (h < item->min_cross)
					h = item->min_cross;
				item->ratio_h = h < 0 ? 0 : h;
			}
			if (layout_box_is_replaced(b) && b->width == AUTO) {
				int w = AUTO, h = item->ratio_h;
				/* (one with a ratio but no size takes the
				 * room there is) */
				layout_get_object_dimensions(b,
						max(available_width -
						lh__delta_outer_width(b), 0),
						&w, &h,
						-1, -1, item->min_cross,
						item->max_cross);
				item->replaced_w = w;
			}
		}

		layout_flex__base_and_main_sizes(ctx, item, available_width);
	}

	/* "order" changes the order items are laid out in */
	{
		bool ordered = false;
		for (size_t j = 0; j < ctx->item.count; j++) {
			int32_t o = 0;
			css_computed_order(ctx->item.data[j].box->style, &o);
			if (o != 0) {
				ordered = true;
				break;
			}
		}
		if (ordered)
			qsort(ctx->item.data, ctx->item.count,
			      sizeof(*ctx->item.data), layout_flex__order_cmp);
	}
}

/**
 * Ensure context's lines array has a free space
 *
 * \param[in] ctx  Flex layout context
 * \return true on success false on out of memory
 */
static bool layout_flex_ctx__ensure_line(struct flex_ctx *ctx)
{
	struct flex_line_data *temp;
	size_t line_alloc = ctx->line.alloc * 2;

	if (ctx->line.alloc > ctx->line.count) {
		return true;
	}

	temp = realloc(ctx->line.data, sizeof(*ctx->line.data) * line_alloc);
	if (temp == NULL) {
		return false;
	}
	ctx->line.data = temp;

	memset(ctx->line.data + ctx->line.alloc, 0,
	       sizeof(*ctx->line.data) * (line_alloc - ctx->line.alloc));
	ctx->line.alloc = line_alloc;

	return true;
}

/**
 * Assigns flex items to the line and returns the line
 *
 * \param[in] ctx         Flex layout context
 * \param[in] item_index  Index to first item to assign to this line
 * \return Pointer to the new line, or NULL on error.
 */
static struct flex_line_data *layout_flex__build_line(struct flex_ctx *ctx,
		size_t item_index)
{
	enum box_side start_side = layout_flex__main_start_side(ctx);
	enum box_side end_side = layout_flex__main_end_side(ctx);
	struct flex_line_data *line;
	int used_main = 0;
	bool placed = false;	/* an in-flow item is on the line */

	if (!layout_flex_ctx__ensure_line(ctx)) {
		return NULL;
	}

	line = &ctx->line.data[ctx->line.count];
	line->first = item_index;

	NSLOG(flex, DEEPDEBUG, "flex container %p: available main: %i",
			ctx->flex, ctx->available_main);

	while (item_index < ctx->item.count) {
		struct flex_item_data *item = &ctx->item.data[item_index];
		struct box *b = item->box;
		int pos_main;

		pos_main = ctx->horizontal ?
				item->main_size :
				b->height + lh__delta_outer_main(ctx->flex, b);

		int gap = (placed && !lh__box_is_absolute(b)) ?
				ctx->main_gap : 0;

		if (ctx->wrap == CSS_FLEX_WRAP_NOWRAP ||
		    pos_main + gap + used_main <= ctx->available_main ||
		    lh__box_is_absolute(item->box) ||
		    ctx->available_main == AUTO ||
		    line->count == 0 ||
		    pos_main == 0) {
			if (lh__box_is_absolute(item->box) == false) {
				line->gaps += gap;
				line->main_size += gap;
				used_main += gap;
				placed = true;
				line->main_size += item->main_size;
				used_main += pos_main;

				if (b->margin[start_side] == AUTO) {
					line->main_auto_margin_count++;
				}
				if (b->margin[end_side] == AUTO) {
					line->main_auto_margin_count++;
				}
			}
			item->line = ctx->line.count;
			line->count++;
			item_index++;
		} else {
			break;
		}
	}

	if (line->count > 0) {
		ctx->line.count++;
	} else {
		NSLOG(layout, ERROR, "Failed to fit any flex items");
	}

	return line;
}

/**
 * Freeze an item on a line
 *
 * \param[in] line  Line to containing item
 * \param[in] item  Item to freeze
 */
static inline void layout_flex__item_freeze(
		struct flex_line_data *line,
		struct flex_item_data *item)
{
	item->freeze = true;
	line->frozen++;

	if (!lh__box_is_absolute(item->box)){
		line->used_main_size += item->target_main_size;
	}

	NSLOG(flex, DEEPDEBUG, "flex-item box: %p: "
			"Frozen at target_main_size: %i",
			item->box, item->target_main_size);
}

/**
 * Calculate remaining free space and unfrozen item factor sum
 *
 * \param[in]  ctx                  Flex layout context
 * \param[in]  line                 Line to calculate free space on
 * \param[out] unfrozen_factor_sum  Returns sum of unfrozen item's flex factors
 * \param[in]  initial_free_main    Initial free space in main direction
 * \param[in]  available_main       Available space in main direction
 * \param[in]  grow                 Whether to grow or shrink
 * return remaining free space on line
 */
static inline int layout_flex__remaining_free_main(
		struct flex_ctx *ctx,
		struct flex_line_data *line,
		css_fixed *unfrozen_factor_sum,
		int initial_free_main,
		int available_main,
		bool grow)
{
	int remaining_free_main = available_main;
	size_t item_count = line->first + line->count;

	*unfrozen_factor_sum = 0;

	for (size_t i = line->first; i < item_count; i++) {
		struct flex_item_data *item = &ctx->item.data[i];

		if (lh__box_is_absolute(item->box)) {
			continue;	/* out of flow: takes no space */
		}
		if (item->freeze) {
			remaining_free_main -= item->target_main_size;
		} else {
			remaining_free_main -= item->base_size;

			*unfrozen_factor_sum += grow ?
					item->grow : item->shrink;
		}
	}

	if (*unfrozen_factor_sum < F_1) {
		int free_space = FIXTOINT(FMUL(INTTOFIX(initial_free_main),
				*unfrozen_factor_sum));

		if (free_space < remaining_free_main) {
			remaining_free_main = free_space;
		}
	}

	NSLOG(flex, DEEPDEBUG, "Remaining free space: %i",
			remaining_free_main);

	return remaining_free_main;
}

/**
 * Clamp flex item target main size and get min/max violations
 *
 * \param[in] ctx   Flex layout context
 * \param[in] line  Line to align items on
 * return total violation in pixels
 */
static inline int layout_flex__get_min_max_violations(
		struct flex_ctx *ctx,
		struct flex_line_data *line)
{

	int total_violation = 0;
	size_t item_count = line->first + line->count;

	for (size_t i = line->first; i < item_count; i++) {
		struct flex_item_data *item = &ctx->item.data[i];
		int target_main_size = item->target_main_size;

		NSLOG(flex, DEEPDEBUG, "item %p: target_main_size: %i",
					item->box, target_main_size);

		if (item->freeze) {
			continue;
		}

		/* min/max are content sizes (box-sizing applied); the
		 * target is an outer size */
		int delta = lh__delta_outer_main(ctx->flex, item->box);

		if (item->max_main > 0 &&
		    target_main_size > item->max_main + delta) {
			target_main_size = item->max_main + delta;
			item->max_violation = true;
			NSLOG(flex, DEEPDEBUG, "Violation: max_main: %i",
					item->max_main);
		}

		if (item->min_main > 0 &&
		    target_main_size < item->min_main + delta) {
			target_main_size = item->min_main + delta;
			item->min_violation = true;
			NSLOG(flex, DEEPDEBUG, "Violation: min_main: %i",
					item->min_main);
		}

		if (ctx->horizontal && target_main_size <
				layout_flex__auto_min_width(item)) {
			target_main_size = layout_flex__auto_min_width(
					item);
			item->min_violation = true;
			NSLOG(flex, DEEPDEBUG, "Violation: box min_width: %i",
					item->box->min_width);
		}

		if (!ctx->horizontal && item->auto_min_h > 0 &&
		    target_main_size < item->auto_min_h + delta) {
			target_main_size = item->auto_min_h + delta;
			item->min_violation = true;
		}

		if (target_main_size < 0) {
			target_main_size = 0;
			item->min_violation = true;
			NSLOG(flex, DEEPDEBUG, "Violation: less than 0");
		}

		total_violation += target_main_size - item->target_main_size;
		item->target_main_size = target_main_size;
	}

	NSLOG(flex, DEEPDEBUG, "Total violation: %i", total_violation);

	return total_violation;
}

/**
 * Distribute remaining free space proportional to the flex factors.
 *
 * Remaining free space may be negative.
 *
 * \param[in] ctx                  Flex layout context
 * \param[in] line                 Line to distribute free space on
 * \param[in] unfrozen_factor_sum  Sum of unfrozen item's flex factors
 * \param[in] remaining_free_main  Remaining free space in main direction
 * \param[in] grow                 Whether to grow or shrink
 */
static inline void layout_flex__distribute_free_main(
		struct flex_ctx *ctx,
		struct flex_line_data *line,
		css_fixed unfrozen_factor_sum,
		int remaining_free_main,
		bool grow)
{
	size_t item_count = line->first + line->count;

	if (grow) {
		css_fixed remainder = 0;
		for (size_t i = line->first; i < item_count; i++) {
			struct flex_item_data *item = &ctx->item.data[i];
			css_fixed result;
			css_fixed ratio;

			if (item->freeze) {
				continue;
			}

			ratio = FDIV(item->grow, unfrozen_factor_sum);
			result = FMUL(INTTOFIX(remaining_free_main), ratio) +
					remainder;

			item->target_main_size = item->base_size +
					FIXTOINT(result);
			remainder = FIXFRAC(result);
		}
	} else {
		css_fixed scaled_shrink_factor_sum = 0;
		css_fixed remainder = 0;

		for (size_t i = line->first; i < item_count; i++) {
			struct flex_item_data *item = &ctx->item.data[i];
			css_fixed scaled_shrink_factor;

			if (item->freeze) {
				continue;
			}

			scaled_shrink_factor = FMUL(
					item->shrink,
					INTTOFIX(item->base_size));
			scaled_shrink_factor_sum += scaled_shrink_factor;
		}

		for (size_t i = line->first; i < item_count; i++) {
			struct flex_item_data *item = &ctx->item.data[i];
			css_fixed scaled_shrink_factor;
			css_fixed result;
			css_fixed ratio;

			if (item->freeze) {
				continue;
			} else if (scaled_shrink_factor_sum == 0) {
				item->target_main_size = item->main_size;
				layout_flex__item_freeze(line, item);
				continue;
			}

			scaled_shrink_factor = FMUL(
					item->shrink,
					INTTOFIX(item->base_size));
			ratio = FDIV(scaled_shrink_factor,
			             scaled_shrink_factor_sum);
			result = FMUL(INTTOFIX(abs(remaining_free_main)),
			              ratio) + remainder;

			item->target_main_size = item->base_size -
					FIXTOINT(result);
			remainder = FIXFRAC(result);
		}
	}
}

/**
 * Resolve flexible item lengths along a line.
 *
 * See 9.7 of Tests CSS Flexible Box Layout Module Level 1.
 *
 * \param[in] ctx   Flex layout context
 * \param[in] line  Line to resolve
 * \return true on success, false on failure.
 */
static bool layout_flex__resolve_line(
		struct flex_ctx *ctx,
		struct flex_line_data *line)
{
	size_t item_count = line->first + line->count;
	int available_main = ctx->available_main;
	int initial_free_main;
	bool grow;

	if (available_main == AUTO) {
		/* an unset height (column): the container is as tall as its
		 * items, or its min-height; growing items share only what
		 * min-height adds, not an unbounded space */
		available_main = line->main_size - line->gaps;
		if (ctx->auto_min_main > available_main)
			available_main = ctx->auto_min_main;
	} else {
		available_main -= line->gaps;
	}

	grow = (line->main_size - line->gaps < available_main);
	initial_free_main = available_main;

	NSLOG(flex, DEEPDEBUG, "box %p: line %zu: first: %zu, count: %zu",
			ctx->flex, line - ctx->line.data,
			line->first, line->count);
	NSLOG(flex, DEEPDEBUG, "Line main_size: %i, available_main: %i",
			line->main_size, available_main);

	for (size_t i = line->first; i < item_count; i++) {
		struct flex_item_data *item = &ctx->item.data[i];

		/* out of flow (absolutely positioned): no part in sizing */
		if (lh__box_is_absolute(item->box)) {
			if (!item->freeze) {
				item->target_main_size = item->main_size;
				layout_flex__item_freeze(line, item);
			}
			continue;
		}

		/* 3. Size inflexible items */
		if (grow) {
			if (item->grow == 0 ||
			    item->base_size > item->main_size) {
				item->target_main_size = item->main_size;
				layout_flex__item_freeze(line, item);
			}
		} else {
			if (item->shrink == 0 ||
			    item->base_size < item->main_size) {
				item->target_main_size = item->main_size;
				layout_flex__item_freeze(line, item);
			}
		}

		/* 4. Calculate initial free space */
		if (item->freeze) {
			initial_free_main -= item->target_main_size;
		} else {
			initial_free_main -= item->base_size;
		}
	}

	/* 5. Loop */
	while (line->frozen < line->count) {
		css_fixed unfrozen_factor_sum;
		int remaining_free_main;
		int total_violation;

		NSLOG(flex, DEEPDEBUG, "flex-container: %p: Resolver pass",
				ctx->flex);

		/* b */
		remaining_free_main = layout_flex__remaining_free_main(ctx,
				line, &unfrozen_factor_sum, initial_free_main,
				available_main, grow);

		/* c */
		if (remaining_free_main != 0) {
			layout_flex__distribute_free_main(ctx,
					line, unfrozen_factor_sum,
					remaining_free_main, grow);
		}

		/* d */
		total_violation = layout_flex__get_min_max_violations(
				ctx, line);

		/* e */
		for (size_t i = line->first; i < item_count; i++) {
			struct flex_item_data *item = &ctx->item.data[i];

			if (item->freeze) {
				continue;
			}

			if (total_violation == 0 ||
			    (total_violation > 0 && item->min_violation) ||
			    (total_violation < 0 && item->max_violation)) {
				layout_flex__item_freeze(line, item);
			}
		}
	}

	return true;
}

/**
 * Position items along a line
 *
 * \param[in] ctx   Flex layout context
 * \param[in] line  Line to resolve
 * \return true on success, false on failure.
 */
static bool layout_flex__place_line_items_main(
		struct flex_ctx *ctx,
		struct flex_line_data *line)
{
	int main_pos = ctx->flex->padding[layout_flex__main_start_side(ctx)];
	int post_multiplier = ctx->main_reversed ? 0 : 1;
	int pre_multiplier = ctx->main_reversed ? -1 : 0;
	size_t item_count = line->first + line->count;
	int available_main = ctx->available_main;
	int extra_remainder = 0;
	int extra = 0;

	if (ctx->main_reversed) {
		int size = lh__box_size_main(ctx->horizontal, ctx->flex);
		if (size == AUTO) {
			/* an auto-sized container (column-reverse with
			 * height: auto) becomes as big as its content */
			size = line->main_size;
			if (!ctx->horizontal && size < ctx->auto_min_main)
				size = ctx->auto_min_main;
		}
		main_pos = size - main_pos;
	}

	int dir = ctx->main_reversed ? -1 : 1;
	int between = 0;	/* justify-content space between items */
	int between_rem = 0;

	/* a column of auto height has the space its min-height adds */
	if (available_main == AUTO && !ctx->horizontal &&
	    ctx->auto_min_main > line->used_main_size + line->gaps)
		available_main = ctx->auto_min_main;

	if (available_main != AUTO && available_main != UNKNOWN_WIDTH) {
		int free_main = available_main - line->used_main_size -
				line->gaps;
		size_t n = 0;

		for (size_t i = line->first; i < item_count; i++)
			if (!lh__box_is_absolute(ctx->item.data[i].box))
				n++;

		if (free_main > 0 && line->main_auto_margin_count > 0) {
			extra = free_main;

			extra_remainder = extra % line->main_auto_margin_count;
			extra /= line->main_auto_margin_count;
		} else if (n > 0) {
			int lead = 0;

			switch (layout_flex__justify(ctx->flex,
					free_main < 0)) {
			case CSS_JUSTIFY_CONTENT_FLEX_END:
				lead = free_main;
				break;
			case CSS_JUSTIFY_CONTENT_CENTER:
				lead = free_main / 2;
				break;
			case CSS_JUSTIFY_CONTENT_SPACE_BETWEEN:
				if (free_main > 0 && n > 1) {
					between = free_main / (int)(n - 1);
					between_rem = free_main % (int)(n - 1);
				}
				break;
			case CSS_JUSTIFY_CONTENT_SPACE_AROUND:
				if (free_main > 0) {
					between = free_main / (int)n;
					lead = between / 2;
				}	/* (else start: no overflow to the left) */
				break;
			case CSS_JUSTIFY_CONTENT_SPACE_EVENLY:
				if (free_main > 0) {
					between = free_main / (int)(n + 1);
					lead = between;
				}	/* (else start: no overflow to the left) */
				break;
			default:
				break;
			}
			main_pos += dir * lead;
		}
	}

	line->ascent = 0;
	for (size_t i = line->first; i < item_count; i++) {
		enum box_side main_end = ctx->horizontal ? RIGHT : BOTTOM;
		enum box_side main_start = ctx->horizontal ? LEFT : TOP;
		struct flex_item_data *item = &ctx->item.data[i];
		struct box *b = item->box;
		int extra_total = 0;
		int extra_post = 0;
		int extra_pre = 0;
		int box_size_main;
		int *box_pos_main;

		if (ctx->horizontal) {
			b->width = item->target_main_size -
					lh__delta_outer_width(b);

			if (!layout_flex_item(ctx, item, b->width)) {
				return false;
			}
		} else if (!lh__box_is_absolute(b)) {
			/* a column's items take their resolved height */
			int h = item->target_main_size -
					lh__delta_outer_height(b);
			if (h < 0)
				h = 0;
			if (h != b->height) {
				item->forced_h = h;
				if (ctx->flex->height != AUTO &&
				    b->type == BOX_BLOCK) {
					/* the container's height is definite,
					 * so is the item's flexed height
					 * (CSS Flexbox 9.8): lay its content
					 * out again for percentages of it */
					b->height = h;
					b->flags |= DEFINITE_H;
					if (!layout_flex_item(ctx, item, b->width))
						return false;
				} else if (b->type == BOX_FLEX) {
					if (ctx->flex->height != AUTO)
						b->flags |= DEFINITE_H;
					if (!layout_flex_item(ctx, item, b->width))
						return false;
				}
				b->height = h;
				if (b->gadget != NULL)
					layout_text_control_fit(b, ctx->content);
			}
		}

		box_size_main = lh__box_size_main(ctx->horizontal, b);
		box_pos_main = ctx->horizontal ? &b->x : &b->y;

		if (!lh__box_is_absolute(b)) {
			if (b->margin[main_start] == AUTO) {
				extra_pre = extra + extra_remainder;
			}
			if (b->margin[main_end] == AUTO) {
				extra_post = extra + extra_remainder;
			}
			extra_total = extra_pre + extra_post;

			main_pos += pre_multiplier *
					(extra_total + box_size_main +
					 lh__delta_outer_main(ctx->flex, b));
		}

		*box_pos_main = main_pos + lh__non_auto_margin(b, main_start) +
				extra_pre + b->border[main_start].width;

		if (!lh__box_is_absolute(b)) {
			int cross_size;
			int box_size_cross = lh__box_size_cross(
					ctx->horizontal, b);

			main_pos += post_multiplier *
					(extra_total + box_size_main +
					 lh__delta_outer_main(ctx->flex, b));

			/* space to the next item */
			main_pos += dir * (ctx->main_gap + between +
					(between_rem > 0 ? 1 : 0));
			if (between_rem > 0)
				between_rem--;

			cross_size = box_size_cross + lh__delta_outer_cross(
					ctx->flex, b);
			if (line->cross_size < cross_size) {
				line->cross_size = cross_size;
			}
		}
	}

	/* items aligned by their first baselines (CSS Flexbox 8.3) */
	if (ctx->horizontal) {
		int above = 0, below = INT_MIN;

		for (size_t i = line->first; i < item_count; i++) {
			struct flex_item_data *item = &ctx->item.data[i];
			struct box *b = item->box;
			int bl, h;

			if (lh__box_is_absolute(b) ||
			    !layout_flex__by_baseline(ctx, b))
				continue;
			if (!layout_flex__place_item(ctx, item))
				return false;
			bl = layout_item_baseline(ctx->unit_len_ctx, b);
			h = b->height + lh__delta_outer_height(b);
			above = max(above, bl);
			below = max(below, h - bl);
		}
		line->ascent = above;
		if (below != INT_MIN && line->cross_size < above + below)
			line->cross_size = above + below;
	}

	return true;
}

/**
 * Collect items onto lines and place items along the lines
 *
 * \param[in] ctx   Flex layout context
 * \return true on success, false on failure.
 */
static bool layout_flex__collect_items_into_lines(
		struct flex_ctx *ctx)
{
	size_t pos = 0;

	while (pos < ctx->item.count) {
		struct flex_line_data *line;

		line = layout_flex__build_line(ctx, pos);
		if (line == NULL) {
			return false;
		}

		pos += line->count;

		NSLOG(flex, DEEPDEBUG, "flex-container: %p: "
				"fitted: %zu (total: %zu/%zu)",
				ctx->flex, line->count,
				pos, ctx->item.count);

		if (!layout_flex__resolve_line(ctx, line)) {
			return false;
		}

		if (!layout_flex__place_line_items_main(ctx, line)) {
			return false;
		}

		if (ctx->line.count > 1)
			ctx->cross_size += ctx->cross_gap;
		ctx->cross_size += line->cross_size;
		if (ctx->main_size < line->main_size) {
			ctx->main_size = line->main_size;
		}
	}

	return true;
}

/* does a box have a child whose height is a percentage (of it)? */
static bool layout_flex__pct_height_child(const struct box *b)
{
	const struct box *c;
	for (c = b->children; c != NULL; c = c->next) {
		css_fixed v = 0;
		css_unit u = CSS_UNIT_PX;
		if (c->style != NULL &&
		    css_computed_height(c->style, &v, &u) == CSS_HEIGHT_SET &&
		    u == CSS_UNIT_PCT)
			return true;
		/* (0%, as "flex: 1" says, comes to the same) */
		if (c->style != NULL && b->type == BOX_FLEX &&
		    !lh__flex_main_is_horizontal(b) &&
		    css_computed_flex_basis(c->style, &v, &u) ==
				CSS_FLEX_BASIS_SET &&
		    u == CSS_UNIT_PCT && v != 0)
			return true;
	}
	return false;
}

/**
 * Align items on a line.
 *
 * \param[in] ctx    Flex layout context
 * \param[in] line   Line to align items on
 * \param[in] extra  Extra line width in pixels
 */
/** cross axis from the far side: wrap-reverse, or a column that is rtl */
static bool layout_flex__cross_reversed(const struct flex_ctx *ctx)
{
	return (ctx->wrap == CSS_FLEX_WRAP_WRAP_REVERSE) !=
			(!ctx->horizontal &&
			 css_computed_direction(ctx->flex->style) ==
					CSS_DIRECTION_RTL);
}

static void layout_flex__place_line_items_cross(struct flex_ctx *ctx,
		struct flex_line_data *line, int extra)
{
	enum box_side cross_start = ctx->horizontal ? TOP : LEFT;
	enum box_side cross_end = ctx->horizontal ? BOTTOM : RIGHT;
	size_t item_count = line->first + line->count;
	bool reversed = layout_flex__cross_reversed(ctx);

	for (size_t i = line->first; i < item_count; i++) {
		struct flex_item_data *item = &ctx->item.data[i];
		struct box *b = item->box;
		int cross_free_space;
		int *box_size_cross;
		int *box_pos_cross;

		box_pos_cross = ctx->horizontal ? &b->y : &b->x;
		box_size_cross = lh__box_size_cross_ptr(ctx->horizontal, b);

		cross_free_space = line->cross_size + extra - *box_size_cross -
				lh__delta_outer_cross(ctx->flex, b);

		if (lh__box_is_absolute(b) && b->style != NULL) {
			/* the static position of an absolutely positioned
			 * child: its percentage size is not resolved yet, so
			 * resolve it here (height:100% centres at the top) */
			css_fixed v = 0;
			css_unit u = CSS_UNIT_PX;
			int sz = *box_size_cross;
			uint8_t t = ctx->horizontal ?
				css_computed_height(b->style, &v, &u) :
				css_computed_width(b->style, &v, &u);
			if (t == CSS_HEIGHT_SET && u == CSS_UNIT_PCT)
				sz = lh__pct(ctx->unit_len_ctx, b->style, v,
						line->cross_size + extra, true);
			if (sz == AUTO || sz < 0)
				sz = 0;
			cross_free_space = line->cross_size + extra - sz -
					lh__delta_outer_cross(ctx->flex, b);
		}

		if (line->ascent > 0 && !lh__box_is_absolute(b) &&
		    layout_flex__by_baseline(ctx, b)) {
			*box_pos_cross = ctx->flex->padding[cross_start] +
					line->pos + line->ascent -
					layout_item_baseline(
						ctx->unit_len_ctx, b) +
					lh__non_auto_margin(b, cross_start) +
					b->border[cross_start].width;
			continue;
		}

		/* auto margins across the line take its free space, before
		 * align-self (CSS Flexbox 9.6) */
		if (!lh__box_is_absolute(b) &&
		    (b->margin[cross_start] == AUTO ||
		     b->margin[cross_end] == AUTO)) {
			int lead = 0;
			if (cross_free_space > 0 &&
			    b->margin[cross_start] == AUTO)
				lead = b->margin[cross_end] == AUTO ?
						cross_free_space / 2 :
						cross_free_space;
			*box_pos_cross = ctx->flex->padding[cross_start] +
					line->pos + lead +
					lh__non_auto_margin(b, cross_start) +
					b->border[cross_start].width;
			continue;
		}

		switch (cross_free_space < 0 &&
				lh__box_align_is_safe(ctx->flex, b) ?
				CSS_ALIGN_SELF_FLEX_START :
				lh__box_align_self(ctx->flex, b)) {
		default:
			/* Fall through. */
		case CSS_ALIGN_SELF_STRETCH:
			if (!lh__box_is_absolute(b) &&
					lh__box_size_cross_is_auto(ctx->horizontal, b) &&
					b->margin[ctx->horizontal ? TOP : LEFT] != AUTO &&
					b->margin[ctx->horizontal ? BOTTOM : RIGHT] != AUTO &&
					(cross_free_space > 0 ||
					 (cross_free_space < 0 &&
					  ctx->horizontal &&
					  !layout_box_is_replaced(b)) ||
					 (cross_free_space == 0 &&
					  ctx->horizontal &&
					  layout_flex__pct_height_child(b)))) {
				*box_size_cross += cross_free_space;
				if (item->max_cross >= 0 &&
				    *box_size_cross > item->max_cross)
					*box_size_cross = item->max_cross;
				if (*box_size_cross < 0)
					*box_size_cross = 0;
				if (cross_free_space < 0 &&
				    *box_size_cross < item->min_cross)
					*box_size_cross = item->min_cross;
				/* a stretched item's height is definite: its
				 * children's percentage heights resolve */
				if (ctx->horizontal) {
					b->flags |= DEFINITE_H;
					if (b->type == BOX_FLEX)
						item->forced_h = b->height;
				}

				/* Relayout children for stretch. */
				if (!layout_flex_item(ctx, item, b->width)) {
					return;
				}
			} else if (cross_free_space == 0 && ctx->horizontal &&
					!lh__box_is_absolute(b) &&
					lh__box_size_cross_is_auto(true, b)) {
				/* definite all the same, for the offsets of
				 * relatively positioned boxes in it */
				b->flags |= DEFINITE_H;
			}
			/* Fall through. */
		case CSS_ALIGN_SELF_BASELINE:
			/* most baseline-aligned rows hold like items: their
			 * baselines line up when their tops do */
		case CSS_ALIGN_SELF_FLEX_START:
			*box_pos_cross = ctx->flex->padding[cross_start] +
					line->pos + (reversed ? line->cross_size +
						extra - *box_size_cross -
						lh__delta_outer_cross(
							ctx->flex, b) : 0) +
					lh__non_auto_margin(b, cross_start) +
					b->border[cross_start].width;
			break;

		case CSS_ALIGN_SELF_FLEX_END:
			*box_pos_cross = ctx->flex->padding[cross_start] +
					line->pos +
					(reversed ? 0 : cross_free_space) +
					lh__non_auto_margin(b, cross_start) +
					b->border[cross_start].width;
			break;

		case CSS_ALIGN_SELF_CENTER:
			*box_pos_cross = ctx->flex->padding[cross_start] +
					line->pos + cross_free_space / 2 +
					lh__non_auto_margin(b, cross_start) +
					b->border[cross_start].width;
			break;
		}
	}
}

/**
 * Place the lines and align the items on the line.
 *
 * \param[in] ctx  Flex layout context
 */
static void layout_flex__place_lines(struct flex_ctx *ctx)
{
	bool reversed = layout_flex__cross_reversed(ctx);
	size_t n = ctx->line.count;
	int free_cross = 0;
	int lead = 0, between = 0;
	int stretch = 0, stretch_rem = 0;
	int total, pos;

	if (ctx->available_cross != AUTO && n > 0)
		free_cross = ctx->available_cross - ctx->cross_size;

	if (n == 1 && ctx->wrap == CSS_FLEX_WRAP_NOWRAP) {
		/* a single-line container's line is its cross size, even
		 * when smaller than the items (height: 0 with centred
		 * items centres them on that line) */
		if (free_cross != 0)
			stretch = free_cross;
	} else if (n > 0) {
		switch (css_computed_align_content(ctx->flex->style)) {
		case CSS_ALIGN_CONTENT_FLEX_START:
			break;
		case CSS_ALIGN_CONTENT_SAFE_END:
			lead = max(free_cross, 0);
			break;
		case CSS_ALIGN_CONTENT_SAFE_CENTER:
			lead = max(free_cross, 0) / 2;
			break;
		case CSS_ALIGN_CONTENT_FLEX_END:
			lead = free_cross;
			break;
		case CSS_ALIGN_CONTENT_CENTER:
			lead = free_cross / 2;
			break;
		case CSS_ALIGN_CONTENT_SPACE_BETWEEN:
			if (free_cross > 0 && n > 1)
				between = free_cross / (int)(n - 1);
			break;
		case CSS_ALIGN_CONTENT_SPACE_AROUND:
			if (free_cross > 0) {
				between = free_cross / (int)n;
				lead = between / 2;
			} else {
				lead = free_cross / 2;
			}
			break;
		case CSS_ALIGN_CONTENT_SPACE_EVENLY:
			if (free_cross > 0) {
				between = free_cross / (int)(n + 1);
				lead = between;
			} else {
				lead = free_cross / 2;
			}
			break;
		default: /* stretch */
			if (free_cross > 0) {
				stretch = free_cross / (int)n;
				stretch_rem = free_cross % (int)n;
			}
			break;
		}
	}

	/* the extent the lines are placed in, for wrap-reverse */
	total = ctx->cross_size + free_cross;

	pos = lead;
	for (size_t i = 0; i < n; i++) {
		struct flex_line_data *line = &ctx->line.data[i];
		int extra = stretch + (stretch_rem > 0 ? 1 : 0);
		int size = line->cross_size + extra;

		if (stretch_rem > 0)
			stretch_rem--;

		line->pos = reversed ? total - pos - size : pos;
		pos += size + ctx->cross_gap + between;

		layout_flex__place_line_items_cross(ctx, line, extra);
	}
}

/* exported interface, documented in html/layout_internal.h */
bool layout_flex_at_height(struct box *flex, int available_width, int height,
		html_content *content)
{
	bool ok;

	layout_flex_forced_box = flex;
	layout_flex_forced_h = height;
	flex->flags |= DEFINITE_H;
	flex->float_container = flex->parent;
	ok = layout_flex(flex, available_width, content);
	flex->float_container = NULL;
	layout_flex_forced_box = NULL;
	flex->height = height;
	return ok;
}

/**
 * Layout a flex container.
 *
 * \param[in] flex             table to layout
 * \param[in] available_width  width of containing block
 * \param[in] content          memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 */
bool layout_flex(struct box *flex, int available_width,
		html_content *content)
{
	int max_height, min_height;
	struct flex_ctx *ctx;
	bool success = false;
	bool ratio_height = false; /* the height comes from aspect-ratio */

	ctx = layout_flex_ctx__create(content, flex);
	if (ctx == NULL) {
		return false;
	}

	NSLOG(flex, DEEPDEBUG, "box %p: %s, available_width %i, width: %i",
			flex, ctx->horizontal ? "horizontal" : "vertical",
			available_width, flex->width);

	/* the viewport height, for a percentage height on <html> or <body>
	 * (height: 100% app layouts, where the flex items grow into it) */
	layout_find_dimensions(
			ctx->unit_len_ctx, available_width,
			FIXTOINT(css_unit_css2device_px(
					ctx->unit_len_ctx->viewport_height,
					ctx->unit_len_ctx->device_dpi)),
			flex, flex->style, NULL, &flex->height,
			NULL, NULL, &max_height, &min_height,
			flex->margin, flex->padding, flex->border);

	available_width = min(available_width, flex->width);
	if (flex == layout_flex_forced_box) {
		flex->height = layout_flex_forced_h;
		layout_flex_forced_box = NULL;
	} else if (flex->height == AUTO && flex->width >= 0) {
		int h = layout_aspect_height(flex, flex->width);
		if (h != AUTO) {
			if (max_height >= 0 && h > max_height)
				h = max_height;
			if (min_height > 0 && h < min_height)
				h = min_height;
			flex->height = h;
			/* unless it scrolls or clips, it still grows to
			 * hold its content (css-sizing-4 5.2) */
			ratio_height = box_overflow_y(flex) ==
					CSS_OVERFLOW_VISIBLE;
		}
	}

	if (layout_box_is_grid(flex)) {
		success = layout_grid(flex, available_width, content,
				max_height, min_height, ratio_height);
		goto cleanup;
	}

	if (ctx->horizontal) {
		ctx->available_main = available_width;
		ctx->available_cross = ctx->flex->height;
	} else {
		ctx->available_main = ctx->flex->height;
		ctx->available_cross = available_width;
		ctx->auto_min_main = min_height > 0 ? min_height : 0;
	}

	NSLOG(flex, DEEPDEBUG, "box %p: available_main: %i",
			flex, ctx->available_main);
	NSLOG(flex, DEEPDEBUG, "box %p: available_cross: %i",
			flex, ctx->available_cross);

	/* percentages resolve against the content box: width for both,
	 * as heights are mostly not known yet */
	{
		int col = layout_flex__gap(ctx, false, available_width);
		int row = layout_flex__gap(ctx, true,
				ctx->horizontal ? ctx->available_cross :
				ctx->available_main);
		ctx->main_gap = ctx->horizontal ? col : row;
		ctx->cross_gap = ctx->horizontal ? row : col;
	}

	layout_flex_ctx__populate_item_data(ctx, flex, available_width);

	/* Place items onto lines. */
	success = layout_flex__collect_items_into_lines(ctx);
	if (!success) {
		goto cleanup;
	}

	/* an auto height still obeys min/max-height, and a row's lines
	 * (and align-items) work within that clamped height */
	if (ctx->horizontal && flex->height == AUTO) {
		int h = ctx->cross_size;
		if (max_height >= 0 && h > max_height)
			h = max_height;
		if (min_height > 0 && h < min_height)
			h = min_height;
		if (h != ctx->cross_size)
			ctx->available_cross = h;
	}

	layout_flex__place_lines(ctx);

	success = layout_flex__place_contents(ctx);
	if (!success) {
		goto cleanup;
	}

	/* the static position of its absolutely positioned children is taken
	 * from here by layout_flex_static_position */
	for (struct box *b = flex->children; b != NULL; b = b->next) {
		if (lh__box_is_absolute(b)) {
			b->x = flex->padding[LEFT];
			b->y = flex->padding[TOP];
		}
	}

	if (flex->height == AUTO) {
		flex->height = ctx->horizontal ?
				ctx->cross_size :
				ctx->main_size;
	}

	if (ratio_height) {
		int h = ctx->horizontal ? ctx->cross_size : ctx->main_size;
		if (h > flex->height)
			flex->height = h;
	}

	if (flex->height != AUTO) {
		if (max_height >= 0 && flex->height > max_height) {
			flex->height = max_height;
		}
		if (min_height >  0 && flex->height < min_height) {
			flex->height = min_height;
		}
	}

	success = true;

cleanup:
	layout_flex_ctx__destroy(ctx);

	NSLOG(flex, DEEPDEBUG, "box %p: %s: w: %i, h: %i", flex,
			success ? "success" : "failure",
			flex->width, flex->height);
	return success;
}
