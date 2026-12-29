/*
 * Copyright 2003 James Bursa <bursa@users.sourceforge.net>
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
 * HTML layout private interface.
 */

#ifndef NETSURF_HTML_LAYOUT_INTERNAL_H
#define NETSURF_HTML_LAYOUT_INTERNAL_H

#define AUTO INT_MIN

/* Fixed point percentage (a) of an integer (b), to an integer */
#define FPCT_OF_INT_TOINT(a, b) (css_calc_is(a) ? \
		(int) css_calc_px(NULL, NULL, (a), (b)) : \
		(FIXTOINT(FDIV(((a) * (b)), F_100))))

/**
 * A length to whole pixels, towards zero: FIXTOINT takes -4.004 (that is
 * -0.2em at 20px) to -5, but 4.004 to 4.
 */
static inline int lh__toint(css_fixed v)
{
	return v < 0 ? -FIXTOINT(-v) : FIXTOINT(v);
}

/**
 * A percentage of base, which may be an expression such as 100% - 2em, for
 * a box with the given style; not below 0 when it is a size.
 */
static inline int lh__pct(const css_unit_ctx *ctx,
		const css_computed_style *style, css_fixed pct, int base,
		bool size)
{
	float v;
	if (!css_calc_is(pct))
		return FPCT_OF_INT_TOINT(pct, base);
	v = css_calc_px(style, ctx, pct, base);
	if (size && v < 0)
		v = 0;
	return (int) (v < 0 ? v - 0.02f : v + 0.02f);
}

/**
 * Layout a block formatting context.
 *
 * \param  block            BLOCK, INLINE_BLOCK, or TABLE_CELL to layout
 * \param  viewport_height  Height of viewport in pixels or -ve if unknown
 * \param  content          Memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 *
 * This function carries out layout of a block and its children, as described
 * in CSS 2.1 9.4.1.
 */
bool layout_block_context(
		struct box *block,
		int viewport_height,
		html_content *content);

/**
 * Make the text widget of a text control as large as its box, for whoever
 * gives the box another height after it was laid out.  Does nothing for any
 * other box.
 */
void layout_text_control_fit(struct box *block, html_content *content);

/** Number of the document layout under way, for layout_measured_height */
extern unsigned int layout_serial;

/**
 * Give a flex or grid item the automatic height it was measured to have
 * earlier in this layout, rather than lay its contents out to find it.
 *
 * Containers lay their items out to measure them and again at their final
 * height.  Were each nested container to measure its own items every time,
 * the work would double with every level of nesting.
 *
 * \param  b  item, with its width set
 * \return true if its height is set; it is then marked UNPLACED, and its
 *         contents must still be laid out
 */
static inline bool layout_measured_height(struct box *b)
{
	if (b->height != AUTO || b->measured_layout != layout_serial ||
			b->measured_width != b->width)
		return false;
	b->height = b->measured_height;
	b->flags |= UNPLACED;
	return true;
}

/** Remember the automatic height an item was just laid out to have */
static inline void layout_remember_height(struct box *b, int width)
{
	b->measured_layout = layout_serial;
	b->measured_width = width;
	b->measured_height = b->height;
}

/**
 * The ratio of a replaced box: its aspect-ratio's or its image's.
 *
 * \param  box  box
 * \param  rw   updated to the ratio's width part
 * \param  rh   updated to its height part
 * \return false when there is none
 */
bool layout_replaced_ratio(const struct box *box, int *rw, int *rh);

/**
 * Compute the size of a replaced box (CSS 2.1 10.3, 10.4 and 10.6).
 *
 * \param  box     Box with an object, or a canvas
 * \param  available_width  room for an image that has only a ratio, or 0
 * \param  width   Width value in px or AUTO.  Updated to value in px.
 * \param  height  Height value in px or AUTO.  Updated to value in px.
 * \param  min_width   Box's limits, as given by layout_find_dimensions.
 * \param  max_width   (negative for none)
 * \param  min_height
 * \param  max_height
 */
void layout_get_object_dimensions(struct box *box, int available_width,
		int *width, int *height, int min_width, int max_width,
		int min_height, int max_height);

/**
 * Where an absolutely positioned child of a flex (grid) container would be
 * placed as its only item (CSS Flexbox 4.1, CSS Grid 9): 0 at the start of
 * the container's content box, 1 in its middle, 2 at its end.
 */
void layout_flex_static_position(const struct box *flex,
		const struct box *b, int *fx, int *fy);
void layout_grid_static_position(const struct box *grid,
		const struct box *b, int *fx, int *fy);

/** A laid out block's first baseline, from the top of its margin box */
int layout_item_baseline(const css_unit_ctx *ctx, const struct box *b);

/**
 * The content width that a box's own intrinsic sizes and a sizing keyword
 * give, or AUTO.  The box's min_width and max_width already follow the
 * keyword (layout_minmax_block).
 */
int layout_keyword_width(const css_unit_ctx *ctx, const struct box *box,
		int available_width, int keyword, bool use_min);

/**
 * Layout a flex or grid container that is an item of another one, at the
 * height that one gives it.
 *
 * \param  flex             container to layout
 * \param  available_width  width of containing block
 * \param  height           its content height, now definite
 * \param  content          memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 */
bool layout_flex_at_height(
		struct box *flex,
		int available_width,
		int height,
		html_content *content);

/**
 * Layout a table.
 *
 * \param  table            table to layout
 * \param  available_width  width of containing block
 * \param  content          memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 */
bool layout_table(
		struct box *table,
		int available_width,
		html_content *content);

/**
 * Layout a flex container.
 *
 * \param[in] flex             table to layout
 * \param[in] available_width  width of containing block
 * \param[in] content          memory pool for any new boxes
 * \return  true on success, false on memory exhaustion
 */
bool layout_flex(
		struct box *flex,
		int available_width,
		html_content *content);

/** Whether a (flex type) box is a CSS grid container. */
bool layout_box_is_grid(const struct box *b);

/** Degrees a box (which has a style) is rotated by transform and rotate. */
css_fixed layout_box_rotation(const struct box *box);

/** Lay out a grid container (called by layout_flex). */
bool layout_grid(struct box *grid, int available_width,
		html_content *content, int max_height, int min_height,
		bool grow);

/** Minimum and maximum content widths of a grid container's tracks. */
void layout_grid_minmax(struct box *grid, html_content *content,
		int *min_w, int *max_w);

/** A grid/flex item's min and max width contributions (outer). */
void layout_grid_item_contribution(struct box *child,
		const html_content *content, int *cmin, int *cmax);

typedef uint8_t (*css_len_func)(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);
typedef uint8_t (*css_border_style_func)(
		const css_computed_style *style);
typedef uint8_t (*css_border_color_func)(
		const css_computed_style *style,
		css_color *color);

/** Array of per-side access functions for computed style margins. */
extern const css_len_func margin_funcs[4];

/** Array of per-side access functions for computed style paddings. */
extern const css_len_func padding_funcs[4];

/** Array of per-side access functions for computed style border_widths. */
extern const css_len_func border_width_funcs[4];

/** Array of per-side access functions for computed style border styles. */
extern const css_border_style_func border_style_funcs[4];

/** Array of per-side access functions for computed style border colors. */
extern const css_border_color_func border_color_funcs[4];

/** Layout helper: Check whether box is a float. */
static inline bool lh__box_is_float_box(const struct box *b)
{
	return b->type == BOX_FLOAT_LEFT ||
	       b->type == BOX_FLOAT_RIGHT;
}

/** Layout helper: Check whether box takes part in inline flow. */
static inline bool lh__box_is_inline_flow(const struct box *b)
{
	return b->type == BOX_INLINE ||
	       b->type == BOX_INLINE_FLEX ||
	       b->type == BOX_INLINE_BLOCK ||
	       b->type == BOX_TEXT ||
	       b->type == BOX_INLINE_END;
}

/** Layout helper: Check whether box takes part in inline flow. */
static inline bool lh__box_is_flex_container(const struct box *b)
{
	return b->type == BOX_FLEX ||
	       b->type == BOX_INLINE_FLEX;
}

/** Layout helper: Check whether box takes part in inline flow. */
static inline bool lh__box_is_flex_item(const struct box *b)
{
	return (b->parent != NULL) && lh__box_is_flex_container(b->parent);
}

/** Layout helper: Check whether box is inline level. (Includes BR.) */
static inline bool lh__box_is_inline_level(const struct box *b)
{
	return lh__box_is_inline_flow(b) ||
	       b->type == BOX_BR;
}

/** Layout helper: Check whether box is inline level. (Includes BR, floats.) */
static inline bool lh__box_is_inline_content(const struct box *b)
{
	return lh__box_is_float_box(b) ||
	       lh__box_is_inline_level(b);
}

/** Layout helper: Check whether box is an object. */
static inline bool lh__box_is_object(const struct box *b)
{
	return b->object ||
	       (b->flags & (IFRAME | REPLACE_DIM));
}

/** Layout helper: Check whether box is replaced. */
static inline bool lh__box_is_replace(const struct box *b)
{
	return b->gadget ||
	       lh__box_is_object(b);
}

/**
 * Layout helper: where text of a font size sits in a line of a height, from
 * the line's top: the text's content area is centred in the line (CSS 2.1
 * 10.8.1), with the ascent about 2/3 em more than the descent.  Text is
 * drawn there too (see redraw.c).
 */
static inline int lh__text_baseline(int height, int font_size)
{
	return (3 * height + 2 * font_size + 3) / 6;
}

/** Layout helper: Check for CSS border on given side. */
static inline bool lh__have_border(
		enum box_side side,
		const css_computed_style *style)
{
	return border_style_funcs[side](style) != CSS_BORDER_STYLE_NONE;
}

/** is a table cell box made for a caption? */
static inline bool lh__box_is_caption(const struct box *b)
{
	return b->type == BOX_TABLE_CELL && b->style != NULL &&
			css_computed_display_static(b->style) ==
			CSS_DISPLAY_TABLE_CAPTION;
}

static inline bool lh__box_is_absolute(const struct box *b)
{
	return css_computed_position(b->style) == CSS_POSITION_ABSOLUTE ||
	       css_computed_position(b->style) == CSS_POSITION_FIXED;
}

static inline bool lh__flex_main_is_horizontal(const struct box *flex)
{
	const css_computed_style *style = flex->style;

	assert(style != NULL);

	switch (css_computed_flex_direction(style)) {
	default:                        /* Fallthrough. */
	case CSS_FLEX_DIRECTION_ROW:    /* Fallthrough. */
	case CSS_FLEX_DIRECTION_ROW_REVERSE:
		return true;
	case CSS_FLEX_DIRECTION_COLUMN: /* Fallthrough. */
	case CSS_FLEX_DIRECTION_COLUMN_REVERSE:
		return false;
	}
}

/** row-reverse or column-reverse */
static inline bool lh__flex_order_reversed(const struct box *flex)
{
	switch (css_computed_flex_direction(flex->style)) {
	default:                             /* Fallthrough. */
	case CSS_FLEX_DIRECTION_ROW_REVERSE: /* Fallthrough. */
	case CSS_FLEX_DIRECTION_COLUMN_REVERSE:
		return true;
	case CSS_FLEX_DIRECTION_ROW: /* Fallthrough. */
	case CSS_FLEX_DIRECTION_COLUMN:
		return false;
	}
}

/** main axis from right to left or from the bottom up: a row follows the
 * direction property */
static inline bool lh__flex_direction_reversed(const struct box *flex)
{
	return lh__flex_order_reversed(flex) !=
			(lh__flex_main_is_horizontal(flex) &&
			 css_computed_direction(flex->style) ==
					CSS_DIRECTION_RTL);
}

static inline int lh__non_auto_margin(const struct box *b, enum box_side side)
{
	return (b->margin[side] == AUTO) ? 0 : b->margin[side];
}

static inline int lh__delta_outer_height(const struct box *b)
{
	return b->padding[TOP] +
	       b->padding[BOTTOM] +
	       b->border[TOP].width +
	       b->border[BOTTOM].width +
	       lh__non_auto_margin(b, TOP) +
	       lh__non_auto_margin(b, BOTTOM);
}

static inline int lh__delta_outer_width(const struct box *b)
{
	return b->padding[LEFT] +
	       b->padding[RIGHT] +
	       b->border[LEFT].width +
	       b->border[RIGHT].width +
	       lh__non_auto_margin(b, LEFT) +
	       lh__non_auto_margin(b, RIGHT);
}

static inline int lh__delta_outer_main(
		const struct box *flex,
		const struct box *b)
{
	if (lh__flex_main_is_horizontal(flex)) {
		return lh__delta_outer_width(b);
	} else {
		return lh__delta_outer_height(b);
	}
}

static inline int lh__delta_outer_cross(
		const struct box *flex,
		const struct box *b)
{
	if (lh__flex_main_is_horizontal(flex) == false) {
		return lh__delta_outer_width(b);
	} else {
		return lh__delta_outer_height(b);
	}
}

static inline int *lh__box_size_main_ptr(
		bool horizontal,
		struct box *b)
{
	return horizontal ? &b->width : &b->height;
}

static inline int *lh__box_size_cross_ptr(
		bool horizontal,
		struct box *b)
{
	return horizontal ? &b->height : &b->width;
}

static inline int lh__box_size_main(
		bool horizontal,
		const struct box *b)
{
	return horizontal ? b->width : b->height;
}

static inline int lh__box_size_cross(
		bool horizontal,
		const struct box *b)
{
	return horizontal ? b->height : b->width;
}

static inline bool lh__box_size_cross_is_auto(
		bool horizontal,
		struct box *b)
{
	css_fixed length;
	css_unit unit;

	if (horizontal) {
		return css_computed_height(b->style,
				&length, &unit) == CSS_HEIGHT_AUTO;
	} else {
		return css_computed_width(b->style,
				&length, &unit) == CSS_WIDTH_AUTO;
	}
}

static inline enum css_align_self_e lh__box_align_self(
		const struct box *flex,
		const struct box *item)
{
	enum css_align_self_e align_self = css_computed_align_self(item->style);

	if (align_self == CSS_ALIGN_SELF_AUTO) {
		align_self = css_computed_align_items(flex->style);
	}
	if (align_self == CSS_ALIGN_SELF_SAFE_CENTER)
		return CSS_ALIGN_SELF_CENTER;
	if (align_self == CSS_ALIGN_SELF_SAFE_END)
		return CSS_ALIGN_SELF_FLEX_END;

	return align_self;
}

/** Is an item at the start instead if there is no room ("safe center")? */
static inline bool lh__box_align_is_safe(
		const struct box *flex,
		const struct box *item)
{
	uint8_t align = css_computed_align_self(item->style);

	if (align == CSS_ALIGN_SELF_AUTO)
		align = css_computed_align_items(flex->style);
	return align == CSS_ALIGN_SELF_SAFE_CENTER ||
			align == CSS_ALIGN_SELF_SAFE_END;
}

/** Add a percentage, or an expression with one, to fixed + frac * base. */
static inline void lh__pct_parts(const css_unit_ctx *ctx,
		const css_computed_style *style, css_fixed pct,
		int *fixed, float *frac)
{
	float at0;
	if (!css_calc_is(pct)) {
		*frac += FIXTOFLT(FDIV(pct, F_100));
		return;
	}
	at0 = css_calc_px(style, ctx, pct, 0);
	*fixed += (int) at0;
	*frac += (css_calc_px(style, ctx, pct, 1000) - at0) / 1000;
}

/**
 * Determine width of margin, borders, and padding on one side of a box.
 *
 * \param unit_len_ctx  CSS length conversion context for document
 * \param style    style to measure
 * \param side     side of box to measure
 * \param margin   whether margin width is required
 * \param border   whether border width is required
 * \param padding  whether padding width is required
 * \param fixed    increased by sum of fixed margin, border, and padding
 * \param frac     increased by sum of fractional margin and padding
 */
static inline void calculate_mbp_width(
		const css_unit_ctx *unit_len_ctx,
		const css_computed_style *style,
		unsigned int side,
		bool margin,
		bool border,
		bool padding,
		int *fixed,
		float *frac)
{
	css_fixed value = 0;
	css_unit unit = CSS_UNIT_PX;

	assert(style);

	/* margin */
	if (margin) {
		enum css_margin_e type;

		type = margin_funcs[side](style, &value, &unit);
		if (type == CSS_MARGIN_SET) {
			if (unit == CSS_UNIT_PCT) {
				lh__pct_parts(unit_len_ctx, style, value,
						fixed, frac);
			} else {
				*fixed += FIXTOINT(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit));
			}
		}
	}

	/* border */
	if (border) {
		if (lh__have_border(side, style)) {
			border_width_funcs[side](style, &value, &unit);

			*fixed += FIXTOINT(css_unit_len2device_px(
					style, unit_len_ctx,
					value, unit));
		}
	}

	/* padding */
	if (padding) {
		padding_funcs[side](style, &value, &unit);
		if (unit == CSS_UNIT_PCT) {
			lh__pct_parts(unit_len_ctx, style, value, fixed, frac);
		} else {
			*fixed += FIXTOINT(css_unit_len2device_px(
					style, unit_len_ctx,
					value, unit));
		}
	}
}

/**
 * Adjust a specified width or height for the box-sizing property.
 *
 * This turns the specified dimension into a content-box dimension.
 *
 * \param  unit_len_ctx          Length conversion context
 * \param  box		    gadget to adjust dimensions of
 * \param  available_width  width of containing block
 * \param  setwidth	    set true if the dimension to be tweaked is a width,
 *				else set false for a height
 * \param  dimension	    current value for given width/height dimension.
 *				updated to new value after consideration of
 *				gadget properties.
 */
static inline void layout_handle_box_sizing(
		const css_unit_ctx *unit_len_ctx,
		const struct box *box,
		int available_width,
		bool setwidth,
		int *dimension)
{
	enum css_box_sizing_e bs;

	assert(box && box->style);

	bs = css_computed_box_sizing(box->style);

	if (bs == CSS_BOX_SIZING_BORDER_BOX) {
		int orig = *dimension;
		int fixed = 0;
		float frac = 0;

		calculate_mbp_width(unit_len_ctx, box->style,
				setwidth ? LEFT : TOP,
				false, true, true, &fixed, &frac);
		calculate_mbp_width(unit_len_ctx, box->style,
				setwidth ? RIGHT : BOTTOM,
				false, true, true, &fixed, &frac);
		orig -= frac * available_width + fixed;
		*dimension = orig > 0 ? orig : 0;
	}
}

/** whether a box is sized by a natural size: an image or a canvas */
static inline bool layout_box_is_replaced(const struct box *box)
{
	if (box->object != NULL)
		return content_get_type(box->object) != CONTENT_HTML;
	return (box->flags & REPLACE_DIM) != 0;
}

/**
 * The height an aspect-ratio gives a box of this content width, or AUTO
 * (no ratio, a replaced box, or a height set).  With box-sizing:
 * border-box the ratio is of the border box.  Padding and borders must
 * be known (layout_find_dimensions).
 */
static inline int layout_aspect_height(const struct box *box, int width)
{
	css_fixed ratio = 0, hv = 0;
	css_unit hu = CSS_UNIT_PX;
	int h;

	if (box->style == NULL || width == AUTO || width < 0 ||
	    box->object != NULL || (box->flags & REPLACE_DIM) ||
	    css_computed_aspect_ratio(box->style, &ratio) !=
			CSS_ASPECT_RATIO_SET || ratio <= 0)
		return AUTO;
	if (css_computed_height(box->style, &hv, &hu) == CSS_HEIGHT_SET &&
	    hu != CSS_UNIT_PCT)
		return AUTO;
	if (css_computed_box_sizing(box->style) == CSS_BOX_SIZING_BORDER_BOX) {
		int bw = width + box->padding[LEFT] + box->padding[RIGHT] +
			box->border[LEFT].width + box->border[RIGHT].width;
		h = (int)((long long)bw * 1024 / ratio) -
			(box->padding[TOP] + box->padding[BOTTOM] +
			 box->border[TOP].width + box->border[BOTTOM].width);
	} else {
		h = (int)((long long)width * 1024 / ratio);
	}
	return h < 0 ? 0 : h;
}

/**
 * Whether a height that came from an aspect-ratio grows to hold the box's
 * content: min-height: auto, unless it scrolls or clips (css-sizing-4 5.2).
 */
static inline bool layout_aspect_grows(const struct box *box)
{
	return box->style != NULL &&
		css_computed_overflow_y(box->style) == CSS_OVERFLOW_VISIBLE &&
		css_computed_min_height_is_auto(box->style) &&
		layout_aspect_height(box, 1000) != AUTO;
}

/**
 * The width an aspect-ratio gives a box of this (definite) content height,
 * or AUTO (no ratio, a replaced box, or a width set): a flex item with a
 * height and no width, as a 75px-high square thumbnail.
 */
static inline int layout_aspect_width(const struct box *box, int height)
{
	css_fixed ratio = 0, wv = 0;
	css_unit wu = CSS_UNIT_PX;
	int w;

	if (box->style == NULL || height == AUTO || height <= 0 ||
	    box->object != NULL || (box->flags & REPLACE_DIM) ||
	    css_computed_aspect_ratio(box->style, &ratio) !=
			CSS_ASPECT_RATIO_SET || ratio <= 0)
		return AUTO;
	if (css_computed_width(box->style, &wv, &wu) == CSS_WIDTH_SET)
		return AUTO;
	if (css_computed_box_sizing(box->style) == CSS_BOX_SIZING_BORDER_BOX) {
		int bh = height + box->padding[TOP] + box->padding[BOTTOM] +
			box->border[TOP].width + box->border[BOTTOM].width;
		w = (int)((long long)bh * ratio / 1024) -
			(box->padding[LEFT] + box->padding[RIGHT] +
			 box->border[LEFT].width + box->border[RIGHT].width);
	} else {
		w = (int)((long long)height * ratio / 1024);
	}
	return w < 0 ? 0 : w;
}

static inline int lh__pct_height_base(const css_unit_ctx *unit_len_ctx,
		const struct box *box, int viewport_height);

/**
 * A box's height within its min-height and max-height.  While its contents
 * are laid out it still has the height it was given; percentages are of
 * the height that it will have.
 */
static inline int lh__height_limited(const css_unit_ctx *unit_len_ctx,
		const struct box *box)
{
	int h = box->height, not_content = 0, lim, base, i;

	if (box->style == NULL || h == AUTO || box->type == BOX_TABLE_CELL)
		return h;
	if (css_computed_box_sizing(box->style) == CSS_BOX_SIZING_BORDER_BOX)
		not_content = box->padding[TOP] + box->padding[BOTTOM] +
				box->border[TOP].width +
				box->border[BOTTOM].width;
	for (i = 0; i < 2; i++) {
		css_fixed v = 0;
		css_unit u = CSS_UNIT_PX;

		if (i == 0 ? css_computed_max_height(box->style, &v, &u) !=
				CSS_MAX_HEIGHT_SET :
		    ns_computed_min_height(box->style, &v, &u) !=
				CSS_MIN_HEIGHT_SET)
			continue;
		if (u == CSS_UNIT_PCT) {
			base = lh__pct_height_base(unit_len_ctx, box, -1);
			if (base == AUTO)
				continue;
			lim = lh__pct(unit_len_ctx, box->style, v, base, true);
		} else {
			lim = FIXTOINT(css_unit_len2device_px(box->style,
					unit_len_ctx, v, u));
		}
		lim -= not_content;
		if (lim < 0)
			lim = 0;
		if (i == 0 ? h > lim : h < lim)
			h = lim;
	}
	return h;
}

/**
 * The height that a box's percentage heights are of, or AUTO when its
 * containing block has none of its own (CSS 2.1 10.5).
 */
static inline int lh__pct_height_base(const css_unit_ctx *unit_len_ctx,
		const struct box *box, int viewport_height)
{
	const struct box *cb = NULL;

	if (css_computed_position(box->style) == CSS_POSITION_ABSOLUTE &&
			box->parent) {
		/* Box is absolutely positioned */
		cb = box->float_container;
		return cb != NULL ? cb->height : AUTO;
	} else if (box->float_container &&
			css_computed_float(box->style) != CSS_FLOAT_NONE &&
			box->parent && box->parent->parent &&
			box->parent->parent->parent) {
		/* Box is a float */
		cb = box->parent->parent->parent;
	} else if (box->parent && box->parent->type == BOX_INLINE_CONTAINER) {
		/* Box is an inline block */
		cb = box->parent->parent;
	} else {
		cb = box->parent;
	}
	if (cb != NULL && cb->height != AUTO) {
		css_fixed v = 0;
		css_unit u = CSS_UNIT_PX;
		if ((cb->flags & DEFINITE_H) || (cb->style != NULL &&
		    (css_computed_height(cb->style, &v, &u) ==
				CSS_HEIGHT_SET ||
		     css_computed_aspect_ratio(cb->style, &v) ==
				CSS_ASPECT_RATIO_SET)))
			return lh__height_limited(unit_len_ctx, cb);
	}
	/* the root element or its child (HTML or BODY) */
	if ((!box->parent || !box->parent->parent) && viewport_height >= 0)
		return viewport_height;
	return AUTO;
}

/**
 * Calculate width, height, and thickness of margins, paddings, and borders.
 *
 * \param  unit_len_ctx     Length conversion context
 * \param  available_width  width of containing block
 * \param  viewport_height  height of viewport in pixels or -ve if unknown
 * \param  box              current box
 * \param  style            style giving width, height, margins, paddings,
 *                          and borders
 * \param  width            updated to width, may be NULL
 * \param  height           updated to height, may be NULL
 * \param  max_width        updated to max-width, may be NULL
 * \param  min_width        updated to min-width, may be NULL
 * \param  max_height       updated to max-height, may be NULL
 * \param  min_height       updated to min-height, may be NULL
 * \param  margin           filled with margins, may be NULL
 * \param  padding          filled with paddings, may be NULL
 * \param  border           filled with border widths, may be NULL
 */
static inline void layout_find_dimensions(
		const css_unit_ctx *unit_len_ctx,
		int available_width,
		int viewport_height,
		const struct box *box,
		const css_computed_style *style,
		int *width,
		int *height,
		int *max_width,
		int *min_width,
		int *max_height,
		int *min_height,
		int margin[4],
		int padding[4],
		struct box_border border[4])
{
	unsigned int i;

	if (width) {
		enum css_width_e wtype;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		wtype = css_computed_width(style, &value, &unit);

		if (wtype == CSS_WIDTH_SET) {
			if (unit == CSS_UNIT_PCT) {
				*width = lh__pct(unit_len_ctx, style,
						value, available_width, true);
			} else {
				*width = FIXTOINT(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit));
			}
		} else {
			*width = AUTO;
		}

		if (*width != AUTO) {
			layout_handle_box_sizing(unit_len_ctx, box,
					available_width, true, width);
		} else {
			int kw = css_computed_width_keyword(style);
			if (kw != CSS_SIZE_NO_KEYWORD &&
			    kw != CSS_SIZE_FIT_CONTENT)
				*width = layout_keyword_width(unit_len_ctx,
						box, available_width, kw,
						false);
		}
	}

	if (height) {
		enum css_height_e htype;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		htype = css_computed_height(style, &value, &unit);

		if (htype == CSS_HEIGHT_SET) {
			if (unit == CSS_UNIT_PCT &&
			    css_computed_position(box->style) ==
					CSS_POSITION_FIXED && box->parent &&
			    unit_len_ctx->viewport_height > 0) {
				/* fixed: its containing block is the
				 * viewport (CSS 2.1 10.1, 10.5) */
				*height = lh__pct(unit_len_ctx, style, value,
					FIXTOINT(unit_len_ctx->viewport_height),
					true);
			} else if (unit == CSS_UNIT_PCT) {
				int base = lh__pct_height_base(unit_len_ctx,
						box, viewport_height);
				/* percentage height not permissible: treat
				 * height as auto */
				*height = base == AUTO ? AUTO :
					lh__pct(unit_len_ctx, style, value,
						base, true);
			} else {
				*height = FIXTOINT(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit));
			}
		} else {
			*height = AUTO;
		}

		if (*height != AUTO) {
			layout_handle_box_sizing(unit_len_ctx, box,
					available_width, false, height);
		}
	}

	if (width && height && *width == AUTO && *height != AUTO &&
	    box->object == NULL && !(box->flags & REPLACE_DIM)) {
		css_fixed ratio = 0;
		if (css_computed_aspect_ratio(style, &ratio) ==
				CSS_ASPECT_RATIO_SET && ratio > 0 &&
		    (css_computed_position(style) == CSS_POSITION_ABSOLUTE ||
		     css_computed_position(style) == CSS_POSITION_FIXED ||
		     css_computed_float(style) != CSS_FLOAT_NONE ||
		     css_computed_display(style, false) ==
				CSS_DISPLAY_INLINE_BLOCK))
			/* shrink-to-fit width: from the height */
			*width = (int)((long long)*height * ratio / 1024);
	}

	if (max_width) {
		enum css_max_width_e type;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		type = css_computed_max_width(style, &value, &unit);

		if (type == CSS_MAX_WIDTH_SET) {
			if (unit == CSS_UNIT_PCT) {
				*max_width = lh__pct(unit_len_ctx, style, value,
						available_width, true);
			} else {
				*max_width = FIXTOINT(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit));
			}
		} else {
			/* Inadmissible */
			*max_width = -1;
		}

		if (*max_width != -1) {
			layout_handle_box_sizing(unit_len_ctx, box,
					available_width, true, max_width);
		}
		if (css_computed_max_width_keyword(style) !=
				CSS_SIZE_NO_KEYWORD) {
			int w = layout_keyword_width(unit_len_ctx, box,
				available_width,
				css_computed_max_width_keyword(style), false);
			if (w != AUTO)
				*max_width = w;
		}
	}

	if (min_width) {
		enum css_min_width_e type;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		type = ns_computed_min_width(style, &value, &unit);

		if (type == CSS_MIN_WIDTH_SET) {
			if (unit == CSS_UNIT_PCT) {
				*min_width = lh__pct(unit_len_ctx, style, value,
						available_width, true);
			} else {
				*min_width = FIXTOINT(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit));
			}
		} else {
			/* Inadmissible */
			*min_width = 0;
		}

		if (*min_width != 0) {
			layout_handle_box_sizing(unit_len_ctx, box,
					available_width, true, min_width);
		}
		if (css_computed_min_width_keyword(style) !=
				CSS_SIZE_NO_KEYWORD) {
			int w = layout_keyword_width(unit_len_ctx, box,
				available_width,
				css_computed_min_width_keyword(style), true);
			if (w != AUTO)
				*min_width = w;
		}
	}

	if (max_height) {
		enum css_max_height_e type;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		type = css_computed_max_height(style, &value, &unit);

		if (type == CSS_MAX_HEIGHT_SET) {
			if (unit == CSS_UNIT_PCT) {
				int base = lh__pct_height_base(unit_len_ctx,
						box, -1);
				*max_height = base == AUTO ? -1 :
					lh__pct(unit_len_ctx, style, value,
						base, true);
			} else {
				*max_height = FIXTOINT(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit));
			}
		} else {
			/* Inadmissible */
			*max_height = -1;
		}

		if (*max_height != -1) {
			layout_handle_box_sizing(unit_len_ctx, box,
					available_width, false, max_height);
		}
	}

	if (min_height) {
		enum css_min_height_e type;
		css_fixed value = 0;
		css_unit unit = CSS_UNIT_PX;

		type = ns_computed_min_height(style, &value, &unit);

		if (type == CSS_MIN_HEIGHT_SET) {
			if (unit == CSS_UNIT_PCT) {
				int base = lh__pct_height_base(unit_len_ctx,
						box, -1);
				*min_height = base == AUTO ? 0 :
					lh__pct(unit_len_ctx, style, value,
						base, true);
			} else {
				*min_height = FIXTOINT(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit));
			}
		} else {
			/* Inadmissible */
			*min_height = 0;
		}

		if (*min_height != 0) {
			layout_handle_box_sizing(unit_len_ctx, box,
					available_width, false, min_height);
		}
	}

	for (i = 0; i != 4; i++) {
		if (margin) {
			enum css_margin_e type = CSS_MARGIN_AUTO;
			css_fixed value = 0;
			css_unit unit = CSS_UNIT_PX;

			type = margin_funcs[i](style, &value, &unit);

			if (type == CSS_MARGIN_SET) {
				if (unit == CSS_UNIT_PCT) {
					margin[i] = lh__pct(unit_len_ctx, style, value,
							available_width, false);
				} else {
					margin[i] = lh__toint(css_unit_len2device_px(
							style, unit_len_ctx,
							value, unit));
				}
			} else {
				margin[i] = AUTO;
			}
		}

		if (padding) {
			css_fixed value = 0;
			css_unit unit = CSS_UNIT_PX;

			padding_funcs[i](style, &value, &unit);

			if (unit == CSS_UNIT_PCT) {
				padding[i] = lh__pct(unit_len_ctx, style, value,
						available_width, true);
			} else {
				padding[i] = FIXTOINT(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit));
			}
		}

		/* Table cell borders are populated in table.c */
		if (border && box->type != BOX_TABLE_CELL) {
			enum css_border_style_e bstyle = CSS_BORDER_STYLE_NONE;
			css_color color = 0;
			css_fixed value = 0;
			css_unit unit = CSS_UNIT_PX;

			border_width_funcs[i](style, &value, &unit);
			bstyle = border_style_funcs[i](style);
			border_color_funcs[i](style, &color);

			border[i].style = bstyle;
			border[i].c = color;

			if (bstyle == CSS_BORDER_STYLE_HIDDEN ||
					bstyle == CSS_BORDER_STYLE_NONE)
				/* spec unclear: following Mozilla */
				border[i].width = 0;
			else
				border[i].width = FIXTOINT(css_unit_len2device_px(
						style, unit_len_ctx,
						value, unit));

			/* Special case for border-collapse: make all borders
			 * on table/table-row-group/table-row zero width. */
			if (css_computed_border_collapse(style) ==
					CSS_BORDER_COLLAPSE_COLLAPSE &&
					(box->type == BOX_TABLE ||
					 box->type == BOX_TABLE_ROW_GROUP ||
					 box->type == BOX_TABLE_ROW))
				border[i].width = 0;
		}
	}
}

#endif
