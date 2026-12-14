/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 *
 * border-radius (and its corner longhands) and background-size.
 * Stored as plain lengths: -ns-radius-tl/tr/br/bl (horizontal radius
 * only) and -ns-bg-size-w/h, where auto, cover and contain are the
 * negative sentinels -1, -2 and -3 px.
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"
#include "utils/utils.h"

#define SZ_AUTO		INTTOFIX(-1)
#define SZ_COVER	INTTOFIX(-2)
#define SZ_CONTAIN	INTTOFIX(-3)

static bool is_ident(css_language *c, const css_token *t, int s)
{
	bool match;
	return t != NULL && t->type == CSS_TOKEN_IDENT &&
		lwc_string_caseless_isequal(t->idata, c->strings[s],
				&match) == lwc_error_ok && match;
}

static bool at_end(const css_token *t)
{
	return t == NULL || tokenIsChar(t, '!') || tokenIsChar(t, ';') ||
		tokenIsChar(t, ',') || tokenIsChar(t, '/');
}

/* a non-negative length or percentage (a bare number is px) */
static css_error len(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_fixed *v, uint32_t *unit)
{
	const css_token *t;
	css_error error;

	consumeWhitespace(vector, ctx);
	t = parserutils_vector_peek(vector, *ctx);
	if (t == NULL)
		return CSS_INVALID;
	if (t->type == CSS_TOKEN_NUMBER) {
		size_t consumed = 0;
		*v = css__number_from_lwc_string(t->idata, false, &consumed);
		if (consumed != lwc_string_length(t->idata))
			return CSS_INVALID;
		*unit = UNIT_PX;
		parserutils_vector_iterate(vector, ctx);
	} else {
		error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX,
				v, unit);
		if (error != CSS_OK)
			return error;
		if (*unit & (UNIT_ANGLE | UNIT_TIME | UNIT_FREQ))
			return CSS_INVALID;
	}
	if (*v < 0)
		return CSS_INVALID;
	consumeWhitespace(vector, ctx);
	return CSS_OK;
}

static css_error emit(css_style *result, uint32_t prop, css_fixed v,
		uint32_t unit)
{
	css_error error = css__stylesheet_style_appendOPV(result, prop, 0,
			NS_TRANSLATE_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_vappend(result, 2, v, unit);
	return error;
}

/* skip the rest of a value (other layers, the vertical radii) up to a
 * trailing !important */
static void skip_rest(const parserutils_vector *vector, int32_t *ctx)
{
	const css_token *t;
	while ((t = parserutils_vector_peek(vector, *ctx)) != NULL &&
			!tokenIsChar(t, '!'))
		parserutils_vector_iterate(vector, ctx);
}

static const uint32_t corner_props[4] = {
	CSS_PROP_NS_RADIUS_TL, CSS_PROP_NS_RADIUS_TR,
	CSS_PROP_NS_RADIUS_BR, CSS_PROP_NS_RADIUS_BL
};

css_error css__parse_border_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *t;
	enum flag_value flag_value;
	css_fixed v[4];
	uint32_t u[4];
	int n = 0, i;
	css_error error = CSS_OK;

	t = parserutils_vector_peek(vector, *ctx);
	if (t == NULL)
		return CSS_INVALID;
	flag_value = get_css_flag_value(c, t);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		for (i = 0; i < 4 && error == CSS_OK; i++)
			error = css_stylesheet_style_flag_value(result,
					flag_value, corner_props[i]);
		if (error != CSS_OK)
			*ctx = orig_ctx;
		return error;
	}

	while (n < 4) {
		consumeWhitespace(vector, ctx);
		t = parserutils_vector_peek(vector, *ctx);
		if (at_end(t))
			break;
		if (len(c, vector, ctx, &v[n], &u[n]) != CSS_OK)
			goto invalid;
		n++;
	}
	if (n == 0)
		goto invalid;
	t = parserutils_vector_peek(vector, *ctx);
	if (t != NULL && tokenIsChar(t, '/'))
		skip_rest(vector, ctx);
	else if (!at_end(t))
		goto invalid;

	if (n == 1) { v[1] = v[2] = v[3] = v[0]; u[1] = u[2] = u[3] = u[0]; }
	else if (n == 2) { v[2] = v[0]; u[2] = u[0]; v[3] = v[1]; u[3] = u[1]; }
	else if (n == 3) { v[3] = v[1]; u[3] = u[1]; }

	for (i = 0; i < 4 && error == CSS_OK; i++)
		error = emit(result, corner_props[i], v[i], u[i]);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;

invalid:
	*ctx = orig_ctx;
	return CSS_INVALID;
}

static css_error corner(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_style *result, uint32_t prop)
{
	int32_t orig_ctx = *ctx;
	const css_token *t;
	enum flag_value flag_value;
	css_fixed v, v2;
	uint32_t u, u2;
	css_error error;

	t = parserutils_vector_peek(vector, *ctx);
	if (t == NULL)
		return CSS_INVALID;
	flag_value = get_css_flag_value(c, t);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		return css_stylesheet_style_flag_value(result, flag_value,
				prop);
	}
	if (len(c, vector, ctx, &v, &u) != CSS_OK)
		goto invalid;
	t = parserutils_vector_peek(vector, *ctx);
	if (!at_end(t) && len(c, vector, ctx, &v2, &u2) != CSS_OK)
		goto invalid;
	error = emit(result, prop, v, u);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
invalid:
	*ctx = orig_ctx;
	return CSS_INVALID;
}

css_error css__parse_border_top_left_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return corner(c, vector, ctx, result, CSS_PROP_NS_RADIUS_TL);
}

css_error css__parse_border_top_right_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return corner(c, vector, ctx, result, CSS_PROP_NS_RADIUS_TR);
}

css_error css__parse_border_bottom_right_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return corner(c, vector, ctx, result, CSS_PROP_NS_RADIUS_BR);
}

css_error css__parse_border_bottom_left_radius(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return corner(c, vector, ctx, result, CSS_PROP_NS_RADIUS_BL);
}

/* one auto | length | percentage */
static css_error size_part(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_fixed *v, uint32_t *u)
{
	const css_token *t;
	consumeWhitespace(vector, ctx);
	t = parserutils_vector_peek(vector, *ctx);
	if (is_ident(c, t, AUTO)) {
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
		*v = SZ_AUTO;
		*u = UNIT_PX;
		return CSS_OK;
	}
	return len(c, vector, ctx, v, u);
}

/* background-size value of one layer, appended to \a result; with
 * \a in_shorthand the value ends at any token that is not part of it */
css_error css__parse_bg_size_value(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, bool in_shorthand)
{
	int32_t orig_ctx = *ctx;
	const css_token *t;
	css_fixed w, h = SZ_AUTO;
	uint32_t uw = UNIT_PX, uh = UNIT_PX;
	css_error error;

	consumeWhitespace(vector, ctx);
	t = parserutils_vector_peek(vector, *ctx);
	if (is_ident(c, t, COVER) || is_ident(c, t, CONTAIN)) {
		w = h = is_ident(c, t, COVER) ? SZ_COVER : SZ_CONTAIN;
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
	} else {
		if (size_part(c, vector, ctx, &w, &uw) != CSS_OK)
			goto invalid;
		t = parserutils_vector_peek(vector, *ctx);
		if (!at_end(t)) {
			int32_t save = *ctx;
			if (size_part(c, vector, ctx, &h, &uh) != CSS_OK) {
				if (!in_shorthand)
					goto invalid;
				*ctx = save;
				h = SZ_AUTO;
				uh = UNIT_PX;
			}
		}
	}
	error = emit(result, CSS_PROP_NS_BG_SIZE_W, w, uw);
	if (error == CSS_OK)
		error = emit(result, CSS_PROP_NS_BG_SIZE_H, h, uh);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
invalid:
	*ctx = orig_ctx;
	return CSS_INVALID;
}

css_error css__parse_background_size(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *t;
	enum flag_value flag_value;
	css_error error;

	t = parserutils_vector_peek(vector, *ctx);
	if (t == NULL)
		return CSS_INVALID;
	flag_value = get_css_flag_value(c, t);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_NS_BG_SIZE_W);
		if (error == CSS_OK)
			error = css_stylesheet_style_flag_value(result,
					flag_value, CSS_PROP_NS_BG_SIZE_H);
		return error;
	}
	error = css__parse_bg_size_value(c, vector, ctx, result, false);
	if (error != CSS_OK)
		return error;
	t = parserutils_vector_peek(vector, *ctx);
	if (t != NULL && tokenIsChar(t, ','))
		skip_rest(vector, ctx);	/* later layers */
	else if (t != NULL && !tokenIsChar(t, '!')) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}
	return CSS_OK;
}

/* box-shadow: the first outer shadow, stored as text
 * "x y blur spread aarrggbb" in px (em/rem count as 16px) */
css_error css__parse_box_shadow(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *t;
	enum flag_value flag_value;
	float v[4];
	int n = 0;
	bool inset = false, have_col = false, found = false;
	uint32_t col = 0x40000000;	/* default: currentColor-ish */
	char buf[96];
	lwc_string *s;
	uint32_t sn;
	css_error error;

	t = parserutils_vector_peek(vector, *ctx);
	if (t == NULL)
		return CSS_INVALID;
	flag_value = get_css_flag_value(c, t);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		return css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_NS_SHADOW);
	}
	if (is_ident(c, t, NONE)) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_NS_SHADOW, 0, GRID_RAW_NONE);
	}

	/* layers until the first outer one */
	while (!found) {
		n = 0;
		inset = false;
		have_col = false;
		col = 0xff000000;
		while (1) {
			uint16_t value = 0;
			uint32_t cc = 0;
			int32_t p2;
			consumeWhitespace(vector, ctx);
			t = parserutils_vector_peek(vector, *ctx);
			if (t == NULL || tokenIsChar(t, '!') ||
					tokenIsChar(t, ','))
				break;
			if (t->type == CSS_TOKEN_IDENT && lwc_string_length(
					t->idata) == 5 && strncasecmp(
					lwc_string_data(t->idata), "inset",
					5) == 0) {
				inset = true;
				parserutils_vector_iterate(vector, ctx);
				continue;
			}
			if (n < 4 && (t->type == CSS_TOKEN_NUMBER ||
					t->type == CSS_TOKEN_DIMENSION)) {
				css_fixed fv = 0;
				uint32_t unit = UNIT_PX;
				if (t->type == CSS_TOKEN_NUMBER) {
					size_t consumed = 0;
					fv = css__number_from_lwc_string(
						t->idata, false, &consumed);
					parserutils_vector_iterate(vector, ctx);
				} else if (css__parse_unit_specifier(c, vector,
						ctx, UNIT_PX, &fv, &unit) !=
						CSS_OK || !(unit & UNIT_LENGTH)) {
					goto invalid;
				}
				v[n++] = FIXTOFLT(fv) *
					(unit == UNIT_PX ? 1 : 16);
				continue;
			}
			p2 = *ctx;
			if (!have_col && css__parse_colour_specifier(c, vector,
					&p2, &value, &cc) == CSS_OK) {
				*ctx = p2;
				have_col = true;
				if (value == COLOR_TRANSPARENT)
					cc = 0;
				else if (value == COLOR_CURRENT_COLOR)
					cc = 0xff000000;
				col = cc;
				continue;
			}
			goto invalid;
		}
		if (n < 2)
			goto invalid;
		if (!inset)
			found = true;
		t = parserutils_vector_peek(vector, *ctx);
		if (t != NULL && tokenIsChar(t, ',')) {
			parserutils_vector_iterate(vector, ctx);
			if (found) {
				/* skip the other layers */
				while ((t = parserutils_vector_peek(vector,
						*ctx)) != NULL &&
						!tokenIsChar(t, '!'))
					parserutils_vector_iterate(vector,
							ctx);
			}
		} else {
			break;
		}
	}
	if (!found)
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_NS_SHADOW, 0, GRID_RAW_NONE);
	if (n < 3) v[2] = 0;
	if (n < 4) v[3] = 0;
	snprintf(buf, sizeof(buf), "%g %g %g %g %08x", v[0], v[1], v[2],
			v[3], col);
	if (lwc_intern_string(buf, strlen(buf), &s) != lwc_error_ok)
		return CSS_NOMEM;
	error = css__stylesheet_string_add(c->sheet, s, &sn);
	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_NS_SHADOW, 0, GRID_RAW_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_append(result, sn);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
invalid:
	*ctx = orig_ctx;
	return CSS_INVALID;
}
