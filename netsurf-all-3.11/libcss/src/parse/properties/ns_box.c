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
#include "select/helpers.h"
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
#define SHADOW_LAYERS 4
static css_error parse_shadow(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, bool is_text)
{
	int32_t orig_ctx = *ctx;
	const css_token *t;
	enum flag_value flag_value;
	const opcode_t prop = is_text ? CSS_PROP_NS_TSHADOW :
			CSS_PROP_NS_SHADOW;
	float v[4];
	bool em[4], cur;
	int n = 0;
	bool inset = false, have_col = false;
	uint32_t col;
	/* the outer layers, first one on top; each "x y blur spread colour" */
	char buf[SHADOW_LAYERS * 64];
	size_t used = 0;
	int layers = 0;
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
				prop);
	}
	if (is_ident(c, t, NONE)) {
		parserutils_vector_iterate(vector, ctx);
		return css__stylesheet_style_appendOPV(result,
				prop, 0, GRID_RAW_NONE);
	}

	while (1) {
		n = 0;
		inset = false;
		have_col = false;
		col = 0xff000000;
		cur = true;
		while (1) {
			uint16_t value = 0;
			uint32_t cc = 0;
			int32_t p2;
			consumeWhitespace(vector, ctx);
			t = parserutils_vector_peek(vector, *ctx);
			if (t == NULL || tokenIsChar(t, '!') ||
					tokenIsChar(t, ','))
				break;
			if (!is_text && t->type == CSS_TOKEN_IDENT && lwc_string_length(
					t->idata) == 5 && strncasecmp(
					lwc_string_data(t->idata), "inset",
					5) == 0) {
				inset = true;
				parserutils_vector_iterate(vector, ctx);
				continue;
			}
			if (n < (is_text ? 3 : 4) && (t->type == CSS_TOKEN_NUMBER ||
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
				em[n] = is_text && unit == UNIT_EM;
				v[n] = FIXTOFLT(fv) *
					(unit == UNIT_PX || em[n] ? 1 : 16);
				n++;
				continue;
			}
			p2 = *ctx;
			if (!have_col && css__parse_colour_specifier(c, vector,
					&p2, &value, &cc) == CSS_OK) {
				*ctx = p2;
				have_col = true;
				cur = value == COLOR_CURRENT_COLOR;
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
		if (n < 3) { v[2] = 0; em[2] = false; }
		if (n < 4) v[3] = 0;
		/* (those that show nothing are left out: frameworks fill
		 * their lists with "0 0 #0000"; an inset one's colour has an
		 * "i" before it) */
		if ((col >> 24) != 0 && layers < SHADOW_LAYERS) {
			int w = is_text ? snprintf(buf + used,
					sizeof(buf) - used,
					"%s%g%s %g%s %g%s %s%08x",
					layers > 0 ? " " : "",
					v[0], em[0] ? "m" : "",
					v[1], em[1] ? "m" : "",
					v[2], em[2] ? "m" : "",
					cur ? "c" : "", col) :
				snprintf(buf + used, sizeof(buf) - used,
					"%s%g %g %g %g %s%08x",
					layers > 0 ? " " : "",
					v[0], v[1], v[2], v[3],
					inset ? "i" : "", col);
			if (w < 0 || (size_t) w >= sizeof(buf) - used)
				goto invalid;
			used += w;
			layers++;
		}
		t = parserutils_vector_peek(vector, *ctx);
		if (t == NULL || !tokenIsChar(t, ','))
			break;
		parserutils_vector_iterate(vector, ctx);
	}
	if (layers == 0)
		return css__stylesheet_style_appendOPV(result,
				prop, 0, GRID_RAW_NONE);
	if (lwc_intern_string(buf, used, &s) != lwc_error_ok)
		return CSS_NOMEM;
	error = css__stylesheet_string_add(c->sheet, s, &sn);
	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				prop, 0, GRID_RAW_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_append(result, sn);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
invalid:
	*ctx = orig_ctx;
	return CSS_INVALID;
}

css_error css__parse_box_shadow(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_shadow(c, vector, ctx, result, false);
}

css_error css__parse_text_shadow(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return parse_shadow(c, vector, ctx, result, true);
}

/* clip-path: inset(top right bottom left), stored as text "value unit" for
 * each side; none and the other shapes (not supported) clip nothing */
css_error css__parse_clip_path(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *t;
	enum flag_value flag_value;
	css_fixed v[4];
	uint32_t u[4], sn;
	int n = 0;
	char buf[128];
	lwc_string *s;
	css_error error;

	t = parserutils_vector_peek(vector, *ctx);
	if (t == NULL)
		return CSS_INVALID;
	flag_value = get_css_flag_value(c, t);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		return css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_NS_CLIP);
	}
	if (t->type != CSS_TOKEN_FUNCTION ||
	    lwc_string_length(t->idata) != 5 ||
	    strncasecmp(lwc_string_data(t->idata), "inset", 5) != 0) {
		if (t->type != CSS_TOKEN_FUNCTION &&
		    t->type != CSS_TOKEN_IDENT && t->type != CSS_TOKEN_URI)
			return CSS_INVALID;
		skip_rest(vector, ctx);
		return css__stylesheet_style_appendOPV(result,
				CSS_PROP_NS_CLIP, 0, GRID_RAW_NONE);
	}
	parserutils_vector_iterate(vector, ctx);
	while (1) {
		consumeWhitespace(vector, ctx);
		t = parserutils_vector_peek(vector, *ctx);
		if (t == NULL)
			goto invalid;
		if (tokenIsChar(t, ')') || t->type == CSS_TOKEN_IDENT)
			break;	/* (the end, or "round" and its radii) */
		if (n == 4)
			goto invalid;
		if (t->type == CSS_TOKEN_NUMBER) {
			size_t consumed = 0;
			v[n] = css__number_from_lwc_string(t->idata, false,
					&consumed);
			if (v[n] != 0)
				goto invalid;
			u[n] = UNIT_PX;
			parserutils_vector_iterate(vector, ctx);
		} else if (css__parse_unit_specifier(c, vector, ctx, UNIT_PX,
				&v[n], &u[n]) != CSS_OK ||
				!(u[n] & (UNIT_LENGTH | UNIT_PCT))) {
			goto invalid;
		}
		n++;
	}
	if (n == 0)
		goto invalid;
	skip_rest(vector, ctx);
	if (n < 2) { v[1] = v[0]; u[1] = u[0]; }
	if (n < 3) { v[2] = v[0]; u[2] = u[0]; }
	if (n < 4) { v[3] = v[1]; u[3] = u[1]; }
	snprintf(buf, sizeof(buf), "%d %d %d %d %d %d %d %d",
			(int) v[0], (int) css__to_css_unit(u[0]),
			(int) v[1], (int) css__to_css_unit(u[1]),
			(int) v[2], (int) css__to_css_unit(u[2]),
			(int) v[3], (int) css__to_css_unit(u[3]));
	if (lwc_intern_string(buf, strlen(buf), &s) != lwc_error_ok)
		return CSS_NOMEM;
	error = css__stylesheet_string_add(c->sheet, s, &sn);
	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_NS_CLIP, 0, GRID_RAW_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_append(result, sn);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
invalid:
	*ctx = orig_ctx;
	return CSS_INVALID;
}

/* animation, animation-name, animation-fill-mode: which animations there are
 * and which of them hold their last keyframe (see css__select_animations).
 * One that never ends, or runs backwards, holds nothing. */
#define ANIM_ALL 12	/* bits of the fill mask that a value sets */

static css_error anim_emit(css_language *c, css_style *result,
		const char *names, uint32_t mask, bool do_name, bool do_fill)
{
	css_error error = CSS_OK;
	lwc_string *s;
	uint32_t sn;

	if (do_name && names[0] == '\0') {
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_NS_ANIM_NAME, 0, GRID_RAW_NONE);
	} else if (do_name) {
		if (lwc_intern_string(names, strlen(names), &s) !=
				lwc_error_ok)
			return CSS_NOMEM;
		error = css__stylesheet_string_add(c->sheet, s, &sn);
		if (error == CSS_OK)
			error = css__stylesheet_style_appendOPV(result,
					CSS_PROP_NS_ANIM_NAME, 0, GRID_RAW_SET);
		if (error == CSS_OK)
			error = css__stylesheet_style_append(result, sn);
	}
	if (error == CSS_OK && do_fill)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_NS_ANIM_FILL, 0, mask);
	return error;
}

static bool anim_is(const css_token *t, const char *list)
{
	size_t l = lwc_string_length(t->idata), n;

	for (; *list != '\0'; list += n + (list[n] == ' ')) {
		n = strcspn(list, " ");
		if (n == l && strncasecmp(lwc_string_data(t->idata), list,
				n) == 0)
			return true;
	}
	return false;
}

static css_error anim_parse(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, bool do_name, bool do_fill)
{
	const css_token *t;
	enum flag_value flag_value;
	char names[256];
	size_t used = 0;
	uint32_t mask = 0;
	int n = 0, depth = 0, i;
	bool name = false, fill = false, never = false;
	css_error error = CSS_OK;

	t = parserutils_vector_peek(vector, *ctx);
	if (t == NULL)
		return CSS_INVALID;
	flag_value = get_css_flag_value(c, t);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		if (do_name)
			error = css_stylesheet_style_flag_value(result,
					flag_value, CSS_PROP_NS_ANIM_NAME);
		if (error == CSS_OK && do_fill)
			error = css_stylesheet_style_flag_value(result,
					flag_value, CSS_PROP_NS_ANIM_FILL);
		return error;
	}
	while (1) {
		t = parserutils_vector_peek(vector, *ctx);
		if (t == NULL || (depth == 0 && (tokenIsChar(t, ',') ||
				tokenIsChar(t, '!')))) {
			/* the end of one */
			if (fill && !never && n < ANIM_ALL)
				mask |= 1u << n;
			n++;
			if (t == NULL || tokenIsChar(t, '!'))
				break;
			if (used < sizeof(names) - 1)
				names[used++] = ',';
			name = fill = never = false;
			parserutils_vector_iterate(vector, ctx);
			continue;
		}
		parserutils_vector_iterate(vector, ctx);
		if (t->type == CSS_TOKEN_FUNCTION || tokenIsChar(t, '(')) {
			depth++;
		} else if (tokenIsChar(t, ')')) {
			depth--;
		} else if (depth == 0 && (t->type == CSS_TOKEN_IDENT ||
				t->type == CSS_TOKEN_STRING)) {
			if (do_fill && t->type == CSS_TOKEN_IDENT &&
					anim_is(t, "forwards both")) {
				fill = true;
			} else if (do_fill && t->type == CSS_TOKEN_IDENT &&
					anim_is(t, "infinite reverse "
						"alternate-reverse")) {
				never = true;
			} else if (t->type == CSS_TOKEN_IDENT && anim_is(t,
					do_fill ? "none backwards normal "
					"alternate linear ease ease-in "
					"ease-out ease-in-out step-start "
					"step-end running paused auto" :
					"none")) {
				/* of no matter here */
			} else if (do_name && !name && used + 1 +
					lwc_string_length(t->idata) <
					sizeof(names)) {
				memcpy(names + used, lwc_string_data(t->idata),
						lwc_string_length(t->idata));
				used += lwc_string_length(t->idata);
				name = true;
			}
		}
	}
	names[used] = '\0';
	if (strspn(names, ",") == used)
		names[0] = '\0';
	/* a shorter list is repeated */
	if (!do_name)
		for (i = n; i < ANIM_ALL; i++)
			if (mask & (1u << (i % n)))
				mask |= 1u << i;
	return anim_emit(c, result, names, mask, do_name, do_fill);
}

css_error css__parse_animation(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return anim_parse(c, vector, ctx, result, true, true);
}

css_error css__parse_animation_name(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return anim_parse(c, vector, ctx, result, true, false);
}

css_error css__parse_animation_fill_mode(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return anim_parse(c, vector, ctx, result, false, true);
}

/* outline-offset: a length, which can be negative */
css_error css__parse_outline_offset(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *t = parserutils_vector_peek(vector, *ctx);
	enum flag_value flag_value;
	css_fixed v = 0;
	uint32_t unit = UNIT_PX;
	css_error error;

	if (t == NULL)
		return CSS_INVALID;
	flag_value = get_css_flag_value(c, t);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		return css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_NS_OUTLINE_OFFSET);
	}
	error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX, &v, &unit);
	if (error == CSS_OK && (unit & UNIT_LENGTH) == 0)
		error = CSS_INVALID;
	if (error == CSS_OK)
		error = emit(result, CSS_PROP_NS_OUTLINE_OFFSET, v, unit);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

/* exported function, documented in parse/properties/utils.h */
bool css__position_from_end(css_fixed *v, uint32_t *unit)
{
	static const uint32_t units[] = { UNIT_PX, UNIT_EM, UNIT_REM, UNIT_EX,
			UNIT_CH };
	css_calc calc;
	css_fixed f;
	size_t i;

	if (*unit == UNIT_PCT) {
		if (css_calc_is(*v))
			return false;
		*v = INTTOFIX(100) - *v;
		return true;
	}
	memset(&calc, 0, sizeof(calc));
	calc.kind = CSS_CALC_SUM;
	calc.n = 1;
	calc.v[0][5] = 100;	/* (the terms are those of css_calc) */
	for (i = 0; i < sizeof(units) / sizeof(units[0]); i++)
		if (*unit == units[i])
			break;
	if (i == sizeof(units) / sizeof(units[0]))
		return false;
	calc.v[0][i] = -FIXTOFLT(*v);
	f = css_calc_intern(&calc);
	if (f == 0)
		return false;
	*v = f;
	*unit = UNIT_PCT;
	return true;
}

/* object-position: one or two of a keyword or a distance, or two distances
 * from given edges */
css_error css__parse_object_position(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	enum { K_NONE, K_LEFT, K_RIGHT, K_TOP, K_BOTTOM, K_CENTER };
	static const int names[] = { 0, LEFT, RIGHT, TOP, BOTTOM, CENTER };
	const int32_t orig_ctx = *ctx;
	const css_token *t = parserutils_vector_peek(vector, *ctx);
	enum flag_value flag_value;
	int kw[4], n = 0, k, i;
	css_fixed v[4], pos[2] = { INTTOFIX(50), INTTOFIX(50) };
	uint32_t u[4], unit[2] = { UNIT_PCT, UNIT_PCT };
	css_error error;

	if (t == NULL)
		return CSS_INVALID;
	flag_value = get_css_flag_value(c, t);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_NS_OBJPOS_X);
		if (error == CSS_OK)
			error = css_stylesheet_style_flag_value(result,
					flag_value, CSS_PROP_NS_OBJPOS_Y);
		return error;
	}

	while (n < 4) {
		consumeWhitespace(vector, ctx);
		t = parserutils_vector_peek(vector, *ctx);
		if (t == NULL || tokenIsChar(t, '!'))
			break;
		kw[n] = K_NONE;
		v[n] = 0;
		u[n] = UNIT_PCT;
		if (t->type == CSS_TOKEN_IDENT) {
			for (k = K_LEFT; k <= K_CENTER; k++) {
				bool m = false;
				if (lwc_string_caseless_isequal(t->idata,
						c->strings[names[k]], &m) ==
						lwc_error_ok && m)
					break;
			}
			if (k > K_CENTER)
				goto invalid;
			kw[n] = k;
			v[n] = INTTOFIX(k == K_CENTER ? 50 :
					k == K_RIGHT || k == K_BOTTOM ?
					100 : 0);
			parserutils_vector_iterate(vector, ctx);
		} else if (css__parse_unit_specifier(c, vector, ctx, UNIT_PX,
				&v[n], &u[n]) != CSS_OK ||
				(u[n] & (UNIT_LENGTH | UNIT_PCT)) == 0) {
			goto invalid;
		}
		n++;
	}
#define ACROSS(k) ((k) == K_LEFT || (k) == K_RIGHT)
#define DOWN(k) ((k) == K_TOP || (k) == K_BOTTOM)
	if (n == 4) {
		if (!((ACROSS(kw[0]) && DOWN(kw[2])) ||
		      (DOWN(kw[0]) && ACROSS(kw[2]))) ||
		    kw[1] != K_NONE || kw[3] != K_NONE)
			goto invalid;
		for (i = 0; i < 4; i += 2) {
			k = DOWN(kw[i]);
			if ((kw[i] == K_RIGHT || kw[i] == K_BOTTOM) &&
			    !css__position_from_end(&v[i + 1], &u[i + 1]))
				goto invalid;
			pos[k] = v[i + 1];
			unit[k] = u[i + 1];
		}
	} else if (n == 1) {
		k = DOWN(kw[0]);
		pos[k] = v[0];
		unit[k] = u[0];
	} else if (n == 2) {
		/* two keywords can come in either order */
		k = (DOWN(kw[0]) && kw[1] != K_NONE) ||
				(ACROSS(kw[1]) && kw[0] != K_NONE);
		if (DOWN(kw[k]) || ACROSS(kw[!k]))
			goto invalid;
		pos[0] = v[k];
		unit[0] = u[k];
		pos[1] = v[!k];
		unit[1] = u[!k];
	} else {
		goto invalid;
	}
#undef ACROSS
#undef DOWN
	error = emit(result, CSS_PROP_NS_OBJPOS_X, pos[0], unit[0]);
	if (error == CSS_OK)
		error = emit(result, CSS_PROP_NS_OBJPOS_Y, pos[1], unit[1]);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;

invalid:
	*ctx = orig_ctx;
	return CSS_INVALID;
}
