/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#ifndef libcss_computed_h_
#define libcss_computed_h_

#ifdef __cplusplus
extern "C"
{
#endif

#include <libwapcaplet/libwapcaplet.h>

#include <libcss/errors.h>
#include <libcss/functypes.h>
#include <libcss/properties.h>
#include <libcss/types.h>
#include <libcss/unit.h>

struct css_hint;
struct css_select_handler;

typedef struct css_computed_counter {
	lwc_string *name;
	css_fixed value;
} css_computed_counter;

typedef struct css_computed_clip_rect {
	css_fixed top;
	css_fixed right;
	css_fixed bottom;
	css_fixed left;

	css_unit tunit;
	css_unit runit;
	css_unit bunit;
	css_unit lunit;

	bool top_auto;
	bool right_auto;
	bool bottom_auto;
	bool left_auto;
} css_computed_clip_rect;

enum css_computed_content_type {
	CSS_COMPUTED_CONTENT_NONE		= 0,
	CSS_COMPUTED_CONTENT_STRING		= 1,
	CSS_COMPUTED_CONTENT_URI		= 2,
	CSS_COMPUTED_CONTENT_COUNTER		= 3,
	CSS_COMPUTED_CONTENT_COUNTERS		= 4,
	CSS_COMPUTED_CONTENT_ATTR		= 5,
	CSS_COMPUTED_CONTENT_OPEN_QUOTE		= 6,
	CSS_COMPUTED_CONTENT_CLOSE_QUOTE	= 7,
	CSS_COMPUTED_CONTENT_NO_OPEN_QUOTE	= 8,
	CSS_COMPUTED_CONTENT_NO_CLOSE_QUOTE	= 9
};

typedef struct css_computed_content_item {
	uint8_t type;
	union {
		lwc_string *string;
		lwc_string *uri;
		lwc_string *attr;
		struct {
			lwc_string *name;
			uint8_t style;
		} counter;
		struct {
			lwc_string *name;
			lwc_string *sep;
			uint8_t style;
		} counters;
	} data;
} css_computed_content_item;

css_error css_computed_style_destroy(css_computed_style *style);

css_error css_computed_style_compose(
		const css_computed_style *restrict parent,
		const css_computed_style *restrict child,
		const css_unit_ctx *unit_ctx,
		css_computed_style **restrict result);

/******************************************************************************
 * speciality formatters                                                      *
 ******************************************************************************/

/**
 * Format a value into a text string controled by a list style
 *
 * \param[in] style The computed style to use for formatting
 * \param[in] value The value to format
 * \param[out] buffer The buffer to recive the formatted result
 * \param[in] buffer_length The length of the buffer
 * \param[out] format_length The complete length of the formatted result which
 *                             may exceed buffer_length in which case the
 *                             buffer data will not be complete.
 * \return CSS_OK on success and the buffer and format_length updated
 */
css_error css_computed_format_list_style(
		const css_computed_style *style,
		int value,
		char *buffer,
		size_t buffer_length,
		size_t *format_length);

/******************************************************************************
 * Property accessors                                                         *
 ******************************************************************************/

uint8_t css_computed_letter_spacing(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_outline_color(
		const css_computed_style *style, css_color *color);

uint8_t css_computed_outline_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_border_spacing(
		const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit);

uint8_t css_computed_word_spacing(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_counter_increment(
		const css_computed_style *style,
		const css_computed_counter **counters);

uint8_t css_computed_counter_reset(
		const css_computed_style *style,
		const css_computed_counter **counters);

uint8_t css_computed_cursor(
		const css_computed_style *style,
		lwc_string ***urls);

uint8_t css_computed_clip(
		const css_computed_style *style,
		css_computed_clip_rect *rect);

uint8_t css_computed_content(
		const css_computed_style *style,
		const css_computed_content_item **content);

uint8_t css_computed_vertical_align(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_font_size(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_border_top_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_border_right_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_border_bottom_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_border_left_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_background_image(
		const css_computed_style *style,
		lwc_string **url);

uint8_t css_computed_color(
		const css_computed_style *style,
		css_color *color);

uint8_t css_computed_list_style_image(
		const css_computed_style *style,
		lwc_string **url);

uint8_t css_computed_quotes(
		const css_computed_style *style,
		lwc_string ***quotes);

uint8_t css_computed_top(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_right(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_bottom(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_left(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_border_top_color(
		const css_computed_style *style,
		css_color *color);

uint8_t css_computed_border_right_color(
		const css_computed_style *style,
		css_color *color);

uint8_t css_computed_border_bottom_color(
		const css_computed_style *style,
		css_color *color);

uint8_t css_computed_border_left_color(
		const css_computed_style *style,
		css_color *color);

uint8_t css_computed_box_sizing(
		const css_computed_style *style);

uint8_t css_computed_height(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_line_height(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_background_color(
		const css_computed_style *style,
		css_color *color);

uint8_t css_computed_z_index(
		const css_computed_style *style,
		int32_t *z_index);

uint8_t css_computed_margin_top(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_margin_right(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_margin_bottom(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_margin_left(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_background_attachment(
		const css_computed_style *style);

uint8_t css_computed_border_collapse(
		const css_computed_style *style);

uint8_t css_computed_caption_side(
		const css_computed_style *style);

uint8_t css_computed_direction(
		const css_computed_style *style);

uint8_t css_computed_max_height(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_max_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

/* width: fit-content; css_computed_width says auto */
bool css_computed_width_fit_content(const css_computed_style *style);

/* The sizing keywords of width, min-width and max-width, which
 * css_computed_width and the like see as auto (none) */
enum css_size_keyword_e {
	CSS_SIZE_NO_KEYWORD	= 0,
	CSS_SIZE_FIT_CONTENT	= 1,
	CSS_SIZE_MIN_CONTENT	= 2,
	CSS_SIZE_MAX_CONTENT	= 3,
	CSS_SIZE_STRETCH	= 4
};
int css_computed_width_keyword(const css_computed_style *style);
int css_computed_min_width_keyword(const css_computed_style *style);
int css_computed_max_width_keyword(const css_computed_style *style);
int css_computed_min_height_keyword(const css_computed_style *style);
/* which of them a flex-basis that says content is, or none */
int css_computed_flex_basis_keyword(const css_computed_style *style);

/* display: flow-root; css_computed_display says block */
bool css_computed_flow_root(const css_computed_style *style);

uint8_t css_computed_empty_cells(
		const css_computed_style *style);

uint8_t css_computed_float(
		const css_computed_style *style);

uint8_t css_computed_writing_mode(
		const css_computed_style *style);

uint8_t css_computed_font_style(
		const css_computed_style *style);

uint8_t css_computed_min_height(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

/** whether min-width is auto as specified (css_computed_min_width gives 0
 * for it on boxes that are not flex containers) */
bool css_computed_min_width_is_auto(const css_computed_style *style);
bool css_computed_min_height_is_auto(const css_computed_style *style);
uint8_t css_computed_min_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_background_repeat(
		const css_computed_style *style);

uint8_t css_computed_clear(
		const css_computed_style *style);

uint8_t css_computed_padding_top(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_padding_right(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_padding_bottom(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_padding_left(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_overflow_x(
		const css_computed_style *style);

uint8_t css_computed_overflow_y(
		const css_computed_style *style);

uint8_t css_computed_position(
		const css_computed_style *style);

uint8_t css_computed_opacity(
		const css_computed_style *style,
		css_fixed *opacity);

/** transform's translation: CSS_NS_TRANSLATE_SET, length (px or %) */
uint8_t css_computed_ns_translate_x(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
/** border-radius corners (horizontal radius) and background-size
 * (auto, cover, contain = -1, -2, -3 px): CSS_NS_TRANSLATE_SET, length */
uint8_t css_computed_ns_radius_tl(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
uint8_t css_computed_ns_radius_tr(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
uint8_t css_computed_ns_radius_br(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
uint8_t css_computed_ns_radius_bl(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
uint8_t css_computed_ns_bg_size_w(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
uint8_t css_computed_ns_bg_size_h(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
/** transform rotation (degrees, 0 <= r < 360: CSS_NS_TRANSLATE_SET) and
 * transform-origin (length or %) */
uint8_t css_computed_ns_rotate(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
uint8_t css_computed_ns_torigin_x(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
uint8_t css_computed_ns_torigin_y(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
uint8_t css_computed_ns_translate_y(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
/** the rest of transform's linear part: rotate(r) * [sx k*sx; 0 sy];
 * CSS_NS_TRANSLATE_SET when given (else 1, 1, 0) */
uint8_t css_computed_ns_tscale_x(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
uint8_t css_computed_ns_tscale_y(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
uint8_t css_computed_ns_tskew(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
/** the translate, rotate and scale properties: applied outside transform */
uint8_t css_computed_ns_itrans_x(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
uint8_t css_computed_ns_itrans_y(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
uint8_t css_computed_ns_irotate(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
uint8_t css_computed_ns_iscale_x(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
uint8_t css_computed_ns_iscale_y(const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_fill(const css_computed_style *style,
		css_color *color);
/**
 * Report the custom properties (--name) a computed style has, nearest
 * definition first, each name once; value is the text of its tokens.
 */
typedef void (*css_custom_property_cb)(void *pw, const char *name,
		size_t name_len, const char *value, size_t value_len);
css_error css_computed_custom_properties(const css_computed_style *style,
		css_custom_property_cb cb, void *pw);

uint8_t css_computed_stroke(const css_computed_style *style,
		css_color *color);

uint8_t css_computed_fill_opacity(
		const css_computed_style *style,
		css_fixed *fill_opacity);

uint8_t css_computed_aspect_ratio(
		const css_computed_style *style,
		css_fixed *ratio);

uint8_t css_computed_stroke_opacity(
		const css_computed_style *style,
		css_fixed *stroke_opacity);

uint8_t css_computed_text_transform(
		const css_computed_style *style);

uint8_t css_computed_text_indent(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_white_space(
		const css_computed_style *style);

uint8_t css_computed_background_position(
		const css_computed_style *style,
		css_fixed *hlength, css_unit *hunit,
		css_fixed *vlength, css_unit *vunit);

uint8_t css_computed_break_after(
		const css_computed_style *style);

uint8_t css_computed_break_before(
		const css_computed_style *style);

uint8_t css_computed_break_inside(
		const css_computed_style *style);

uint8_t css_computed_column_count(
		const css_computed_style *style,
		int32_t *column_count);

uint8_t css_computed_column_fill(
		const css_computed_style *style);

uint8_t css_computed_column_gap(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_row_gap(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_column_rule_color(
		const css_computed_style *style,
		css_color *color);

uint8_t css_computed_column_rule_style(
		const css_computed_style *style);

uint8_t css_computed_column_rule_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_column_span(
		const css_computed_style *style);

uint8_t css_computed_column_width(
		const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_display(
		const css_computed_style *style, bool root);

uint8_t css_computed_display_static(
		const css_computed_style *style);

uint8_t css_computed_font_variant(
		const css_computed_style *style);

uint8_t css_computed_text_decoration(
		const css_computed_style *style);

uint8_t css_computed_font_family(
		const css_computed_style *style,
		lwc_string ***names);

uint8_t css_computed_border_top_style(
		const css_computed_style *style);

uint8_t css_computed_border_right_style(
		const css_computed_style *style);

uint8_t css_computed_border_bottom_style(
		const css_computed_style *style);

uint8_t css_computed_border_left_style(
		const css_computed_style *style);

uint8_t css_computed_font_weight(
		const css_computed_style *style);

uint8_t css_computed_list_style_type(
		const css_computed_style *style);

uint8_t css_computed_outline_style(
		const css_computed_style *style);

uint8_t css_computed_table_layout(
		const css_computed_style *style);

uint8_t css_computed_unicode_bidi(
		const css_computed_style *style);

uint8_t css_computed_visibility(
		const css_computed_style *style);

uint8_t css_computed_list_style_position(
		const css_computed_style *style);

uint8_t css_computed_text_align(
		const css_computed_style *style);

uint8_t css_computed_page_break_after(
		const css_computed_style *style);

uint8_t css_computed_page_break_before(
		const css_computed_style *style);

uint8_t css_computed_page_break_inside(
		const css_computed_style *style);

uint8_t css_computed_orphans(
		const css_computed_style *style,
		int32_t *orphans);

uint8_t css_computed_widows(
		const css_computed_style *style,
		int32_t *widows);

uint8_t css_computed_align_content(
		const css_computed_style *style);

uint8_t css_computed_align_items(
		const css_computed_style *style);

uint8_t css_computed_align_self(
		const css_computed_style *style);

uint8_t css_computed_flex_basis(
		const css_computed_style *style,
		css_fixed *length,
		css_unit *unit);

uint8_t css_computed_flex_direction(
		const css_computed_style *style);

uint8_t css_computed_flex_grow(
		const css_computed_style *style,
		css_fixed *number);

uint8_t css_computed_flex_shrink(
		const css_computed_style *style,
		css_fixed *number);

uint8_t css_computed_flex_wrap(
		const css_computed_style *style);

uint8_t css_computed_grid_template_columns(
		const css_computed_style *style, lwc_string **text);
uint8_t css_computed_grid_template_rows(
		const css_computed_style *style, lwc_string **text);
uint8_t css_computed_grid_template_areas(
		const css_computed_style *style, lwc_string **text);
uint8_t css_computed_grid_auto_columns(
		const css_computed_style *style, lwc_string **text);
uint8_t css_computed_grid_auto_rows(
		const css_computed_style *style, lwc_string **text);
/** linear-gradient background in compact form, or NULL:
 * "<flag><angle>;<aarrggbb>@<pos>;..." (see libcss language.c) */
uint8_t css_computed_ns_gradient(const css_computed_style *style,
		lwc_string **text);
/** first outer box-shadow "x y blur spread aarrggbb" (px), or NULL */
uint8_t css_computed_ns_shadow(const css_computed_style *style,
		lwc_string **text);
/** clip-path: inset() as "top unit right unit bottom unit left unit" (each a
 * css_fixed and a css_unit), or NULL */
uint8_t css_computed_ns_clip(const css_computed_style *style,
		lwc_string **text);
uint8_t css_computed_grid_auto_flow(
		const css_computed_style *style, lwc_string **text);
uint8_t css_computed_grid_column_start(
		const css_computed_style *style, lwc_string **text);
uint8_t css_computed_grid_column_end(
		const css_computed_style *style, lwc_string **text);
uint8_t css_computed_grid_row_start(
		const css_computed_style *style, lwc_string **text);
uint8_t css_computed_grid_row_end(
		const css_computed_style *style, lwc_string **text);
uint8_t css_computed_justify_items(
		const css_computed_style *style, lwc_string **text);
uint8_t css_computed_justify_self(
		const css_computed_style *style, lwc_string **text);
uint8_t css_computed_text_overflow(const css_computed_style *style);
uint8_t css_computed_overflow_wrap(const css_computed_style *style);
uint8_t css_computed_word_break(const css_computed_style *style);
uint8_t css_computed_container_type(const css_computed_style *style);

uint8_t css_computed_pointer_events(const css_computed_style *style);

uint8_t css_computed_scrollbar_width(const css_computed_style *style);
uint8_t css_computed_color_scheme(const css_computed_style *style);

/* does the user prefer dark pages, where a page has both looks?  For
 * color-scheme: light dark and light-dark() */
void css_set_prefer_dark(bool dark);
bool css_get_prefer_dark(void);
/** text-shadow "x y blur aarrggbb ..." (px, or em where an m follows; a c
 * for the colour is the text's own), or NULL */
uint8_t css_computed_ns_tshadow(const css_computed_style *style,
		lwc_string **text);

/** outline-offset: can be negative */
uint8_t css_computed_ns_outline_offset(const css_computed_style *style,
		css_fixed *length, css_unit *unit);

/** object-position */
uint8_t css_computed_ns_objpos_x(const css_computed_style *style,
		css_fixed *length, css_unit *unit);
uint8_t css_computed_ns_objpos_y(const css_computed_style *style,
		css_fixed *length, css_unit *unit);

uint8_t css_computed_line_clamp(const css_computed_style *style);
/** space-separated names as written ("none" too), or NULL */
uint8_t css_computed_container_name(const css_computed_style *style,
		lwc_string **text);
uint8_t css_computed_object_fit(
		const css_computed_style *style);

uint8_t css_computed_justify_content(
		const css_computed_style *style);

uint8_t css_computed_order(
		const css_computed_style *style,
		int32_t *order);

#ifdef __cplusplus
}
#endif

#endif
