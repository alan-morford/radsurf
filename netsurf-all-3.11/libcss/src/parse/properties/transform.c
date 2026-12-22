/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 *
 * transform: only its translation is kept (-ns-translate-x/-y): the
 * translate*() functions and matrix()'s e, f; other functions add none.
 */

#include <assert.h>
#include <string.h>
#include <strings.h>
#include <math.h>
/* math.h error-code macros clash with property names */
#undef OVERFLOW
#undef UNDERFLOW
#undef DOMAIN
#undef SING
#undef TLOSS
#undef PLOSS

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"
#include "utils/utils.h"

static bool fn_is(const css_token *t, const char *name)
{
	size_t l = strlen(name);
	return lwc_string_length(t->idata) == l &&
		strncasecmp(lwc_string_data(t->idata), name, l) == 0;
}

/* one argument: a length or percentage (a number is px) */
static css_error arg(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_fixed *len, uint32_t *unit)
{
	css_error error;
	const css_token *t;

	consumeWhitespace(vector, ctx);
	t = parserutils_vector_peek(vector, *ctx);
	if (t != NULL && t->type == CSS_TOKEN_NUMBER) {
		size_t consumed = 0;
		*len = css__number_from_lwc_string(t->idata, false, &consumed);
		if (consumed != lwc_string_length(t->idata))
			return CSS_INVALID;
		*unit = UNIT_PX;
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
		return CSS_OK;
	}
	error = css__parse_unit_specifier(c, vector, ctx, UNIT_PX, len, unit);
	if (error != CSS_OK)
		return error;
	if (*unit & (UNIT_ANGLE | UNIT_TIME | UNIT_FREQ))
		return CSS_INVALID;
	consumeWhitespace(vector, ctx);
	return CSS_OK;
}

/* an optional comma, then whether the arguments end here (consumed) */
static bool next_or_end(const parserutils_vector *vector, int32_t *ctx,
		bool *end)
{
	const css_token *t;

	consumeWhitespace(vector, ctx);
	t = parserutils_vector_peek(vector, *ctx);
	if (t == NULL)
		return false;
	if (tokenIsChar(t, ')')) {
		parserutils_vector_iterate(vector, ctx);
		*end = true;
		return true;
	}
	if (tokenIsChar(t, ','))
		parserutils_vector_iterate(vector, ctx);
	*end = false;
	return true;
}

/* skip to the ')' closing a function whose name was consumed */
static bool skip_args(const parserutils_vector *vector, int32_t *ctx)
{
	const css_token *t;
	int depth = 1;

	while ((t = parserutils_vector_iterate(vector, ctx)) != NULL) {
		if (t->type == CSS_TOKEN_FUNCTION || tokenIsChar(t, '('))
			depth++;
		else if (tokenIsChar(t, ')') && --depth == 0)
			return true;
	}
	return false;
}

static void add(css_fixed *acc, uint32_t *acc_unit, bool *have,
		css_fixed v, uint32_t u)
{
	if (*have && *acc_unit == u && !(u == UNIT_PCT &&
			(css_calc_is(v) || css_calc_is(*acc)))) {
		*acc += v;
	} else if (v != 0 || !*have) {
		*acc = v;
		*acc_unit = u;
	}
	*have = true;
}

/* one angle argument, in degrees (a bare 0 is allowed) */
/* m = m * [a c; b d] (the functions apply right to left) */
static void mat_mul(float *ma, float *mb, float *mc, float *md,
		float a, float b, float c, float d)
{
	float na = *ma * a + *mc * b, nb = *mb * a + *md * b;
	float nc = *ma * c + *mc * d, nd = *mb * c + *md * d;
	*ma = na; *mb = nb; *mc = nc; *md = nd;
}

/* one plain number (a scale factor) */
static css_error num_arg(const parserutils_vector *vector, int32_t *ctx,
		float *v)
{
	const css_token *t;
	size_t consumed = 0;
	css_fixed f;
	consumeWhitespace(vector, ctx);
	t = parserutils_vector_peek(vector, *ctx);
	if (t == NULL || (t->type != CSS_TOKEN_NUMBER &&
			t->type != CSS_TOKEN_PERCENTAGE))
		return CSS_INVALID;
	f = css__number_from_lwc_string(t->idata, false, &consumed);
	if (consumed != lwc_string_length(t->idata))
		return CSS_INVALID;
	*v = FIXTOFLT(f);
	if (t->type == CSS_TOKEN_PERCENTAGE)
		*v /= 100;
	parserutils_vector_iterate(vector, ctx);
	consumeWhitespace(vector, ctx);
	return CSS_OK;
}

static css_error angle_arg(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, float *deg)
{
	css_error error;
	const css_token *t;
	css_fixed len = 0;
	uint32_t unit = UNIT_DEG;

	consumeWhitespace(vector, ctx);
	t = parserutils_vector_peek(vector, *ctx);
	if (t != NULL && t->type == CSS_TOKEN_NUMBER) {
		size_t consumed = 0;
		len = css__number_from_lwc_string(t->idata, false, &consumed);
		if (consumed != lwc_string_length(t->idata) || len != 0)
			return CSS_INVALID;
		parserutils_vector_iterate(vector, ctx);
		consumeWhitespace(vector, ctx);
		*deg = 0;
		return CSS_OK;
	}
	error = css__parse_unit_specifier(c, vector, ctx, UNIT_DEG, &len,
			&unit);
	if (error != CSS_OK)
		return error;
	if ((unit & UNIT_ANGLE) == 0)
		return CSS_INVALID;
	*deg = FIXTOFLT(len);
	switch (unit) {
	case UNIT_GRAD: *deg *= 0.9f; break;
	case UNIT_RAD: *deg *= 57.29578f; break;
	case UNIT_TURN: *deg *= 360.0f; break;
	default: break;
	}
	consumeWhitespace(vector, ctx);
	return CSS_OK;
}

css_error css__parse_transform(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	enum flag_value flag_value;
	css_fixed tx = 0, ty = 0;
	uint32_t ux = UNIT_PX, uy = UNIT_PX;
	bool hx = false, hy = false, match;
	/* the linear part of the transform: [ma mc; mb md] */
	float ma = 1, mb = 0, mc = 0, md = 1;
	float rot = 0, sx = 1, sy = 1, sk = 0;
	css_error error;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_NS_TRANSLATE_X);
		if (error == CSS_OK)
			error = css_stylesheet_style_flag_value(result,
					flag_value, CSS_PROP_NS_TRANSLATE_Y);
		if (error == CSS_OK)
			error = css_stylesheet_style_flag_value(result,
					flag_value, CSS_PROP_NS_ROTATE);
		if (error == CSS_OK)
			error = css_stylesheet_style_flag_value(result,
					flag_value, CSS_PROP_NS_TSCALE_X);
		if (error == CSS_OK)
			error = css_stylesheet_style_flag_value(result,
					flag_value, CSS_PROP_NS_TSCALE_Y);
		if (error == CSS_OK)
			error = css_stylesheet_style_flag_value(result,
					flag_value, CSS_PROP_NS_TSKEW);
		if (error != CSS_OK)
			*ctx = orig_ctx;
		return error;
	}

	if (token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[NONE], &match) == lwc_error_ok &&
			match) {
		parserutils_vector_iterate(vector, ctx);
	} else {
		while (true) {
			css_fixed a = 0, b = 0;
			uint32_t ua = UNIT_PX, ub = UNIT_PX;
			bool end = false;

			consumeWhitespace(vector, ctx);
			token = parserutils_vector_peek(vector, *ctx);
			if (token == NULL || tokenIsChar(token, '!'))
				break;
			if (token->type != CSS_TOKEN_FUNCTION)
				goto invalid;
			parserutils_vector_iterate(vector, ctx);

			if (fn_is(token, "translate") ||
					fn_is(token, "translate3d")) {
				bool three = fn_is(token, "translate3d");
				if (arg(c, vector, ctx, &a, &ua) != CSS_OK ||
					!next_or_end(vector, ctx, &end))
					goto invalid;
				if (!end) {
					if (arg(c, vector, ctx, &b, &ub) !=
							CSS_OK ||
						!next_or_end(vector, ctx, &end))
						goto invalid;
				}
				if (!end && (!three || !skip_args(vector, ctx)))
					goto invalid;
				add(&tx, &ux, &hx, a, ua);
				add(&ty, &uy, &hy, b, ub);
			} else if (fn_is(token, "translatex") ||
					fn_is(token, "translatey")) {
				bool isx = fn_is(token, "translatex");
				if (arg(c, vector, ctx, &a, &ua) != CSS_OK ||
					!next_or_end(vector, ctx, &end) ||
					!end)
					goto invalid;
				if (isx)
					add(&tx, &ux, &hx, a, ua);
				else
					add(&ty, &uy, &hy, a, ua);
			} else if (fn_is(token, "matrix")) {
				css_fixed m[6];
				uint32_t mu;
				int i;
				for (i = 0; i < 6; i++) {
					if (arg(c, vector, ctx, &m[i], &mu) !=
							CSS_OK ||
						!next_or_end(vector, ctx, &end) ||
						(end != (i == 5)))
						goto invalid;
				}
				add(&tx, &ux, &hx, m[4], UNIT_PX);
				add(&ty, &uy, &hy, m[5], UNIT_PX);
				mat_mul(&ma, &mb, &mc, &md, FIXTOFLT(m[0]),
					FIXTOFLT(m[1]), FIXTOFLT(m[2]),
					FIXTOFLT(m[3]));
			} else if (fn_is(token, "rotate") ||
					fn_is(token, "rotatez")) {
				float d;
				if (angle_arg(c, vector, ctx, &d) != CSS_OK ||
					!next_or_end(vector, ctx, &end) ||
					!end)
					goto invalid;
				d *= 0.017453293f;
				mat_mul(&ma, &mb, &mc, &md, cosf(d), sinf(d),
						-sinf(d), cosf(d));
			} else if (fn_is(token, "scale") ||
					fn_is(token, "scale3d")) {
				float a1, a2;
				bool three = fn_is(token, "scale3d");
				if (num_arg(vector, ctx, &a1) != CSS_OK ||
					!next_or_end(vector, ctx, &end))
					goto invalid;
				a2 = a1;
				if (!end) {
					if (num_arg(vector, ctx, &a2) != CSS_OK ||
						!next_or_end(vector, ctx, &end))
						goto invalid;
				}
				if (!end && (!three || !skip_args(vector, ctx)))
					goto invalid;
				mat_mul(&ma, &mb, &mc, &md, a1, 0, 0, a2);
			} else if (fn_is(token, "scalex") ||
					fn_is(token, "scaley")) {
				float a1;
				bool isx = fn_is(token, "scalex");
				if (num_arg(vector, ctx, &a1) != CSS_OK ||
					!next_or_end(vector, ctx, &end) ||
					!end)
					goto invalid;
				if (isx)
					mat_mul(&ma, &mb, &mc, &md, a1, 0, 0, 1);
				else
					mat_mul(&ma, &mb, &mc, &md, 1, 0, 0, a1);
			} else if (fn_is(token, "skew") ||
					fn_is(token, "skewx") ||
					fn_is(token, "skewy")) {
				float d1 = 0, d2 = 0;
				bool two = fn_is(token, "skew");
				if (angle_arg(c, vector, ctx, &d1) != CSS_OK ||
					!next_or_end(vector, ctx, &end))
					goto invalid;
				if (!end) {
					if (!two || angle_arg(c, vector, ctx,
							&d2) != CSS_OK ||
						!next_or_end(vector, ctx, &end) ||
						!end)
						goto invalid;
				}
				d1 = tanf(d1 * 0.017453293f);
				d2 = tanf(d2 * 0.017453293f);
				if (fn_is(token, "skewy"))
					mat_mul(&ma, &mb, &mc, &md, 1, d1, 0, 1);
				else
					mat_mul(&ma, &mb, &mc, &md, 1, d2, d1, 1);
			} else {
				/* scale, rotate, skew, perspective, ... */
				if (!skip_args(vector, ctx))
					goto invalid;
			}
		}
	}

	/* the linear part as rotate(rot) * [sx sk; 0 sy] */
	sx = sqrtf(ma * ma + mb * mb);
	if (sx > 1e-6f) {
		rot = atan2f(mb, ma) * 57.29578f;
		sk = (ma * mc + mb * md) / sx;
		sy = (ma * md - mb * mc) / sx;
		sk /= sx;	/* as a shear factor: [sx sk*sx; 0 sy] */
	} else {
		rot = 0;
		sx = 0;
		sk = 0;
		sy = md;
	}

	error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_NS_TRANSLATE_X, 0, NS_TRANSLATE_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_vappend(result, 2, tx, ux);
	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_NS_TRANSLATE_Y, 0, NS_TRANSLATE_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_vappend(result, 2, ty, uy);
	if (error == CSS_OK) {
		rot = fmodf(rot, 360.0f);
		if (rot < 0)
			rot += 360.0f;
		if (rot > 359.95f)
			rot = 0;
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_NS_ROTATE, 0, NS_TRANSLATE_SET);
		if (error == CSS_OK)
			error = css__stylesheet_style_vappend(result, 2,
					FLTTOFIX(rot), (css_fixed) UNIT_PX);
	}
	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_NS_TSCALE_X, 0, NS_TRANSLATE_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_vappend(result, 2,
				FLTTOFIX(sx), (css_fixed) UNIT_PX);
	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_NS_TSCALE_Y, 0, NS_TRANSLATE_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_vappend(result, 2,
				FLTTOFIX(sy), (css_fixed) UNIT_PX);
	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_NS_TSKEW, 0, NS_TRANSLATE_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_vappend(result, 2,
				FLTTOFIX(sk), (css_fixed) UNIT_PX);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;

invalid:
	*ctx = orig_ctx;
	return CSS_INVALID;
}


/* the end of a value? */
static bool at_end(const parserutils_vector *vector, int32_t *ctx)
{
	const css_token *t;
	consumeWhitespace(vector, ctx);
	t = parserutils_vector_peek(vector, *ctx);
	return t == NULL || tokenIsChar(t, '!');
}

static bool take_none(css_language *c, const parserutils_vector *vector,
		int32_t *ctx)
{
	bool match;
	const css_token *t = parserutils_vector_peek(vector, *ctx);
	if (t == NULL || t->type != CSS_TOKEN_IDENT ||
	    lwc_string_caseless_isequal(t->idata, c->strings[NONE],
			&match) != lwc_error_ok || !match)
		return false;
	parserutils_vector_iterate(vector, ctx);
	return true;
}

/* inherit, initial, ... for each of the n properties from op */
static css_error ind_flag(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_style *result, opcode_t op, int n,
		bool *done)
{
	const css_token *t = parserutils_vector_peek(vector, *ctx);
	enum flag_value flag;
	css_error error = CSS_OK;
	int i;

	*done = false;
	if (t == NULL)
		return CSS_INVALID;
	flag = get_css_flag_value(c, t);
	if (flag == FLAG_VALUE__NONE)
		return CSS_OK;
	*done = true;
	parserutils_vector_iterate(vector, ctx);
	for (i = 0; i < n && error == CSS_OK; i++)
		error = css_stylesheet_style_flag_value(result, flag, op + i);
	return error;
}

static css_error ind_set(css_style *result, opcode_t op, css_fixed v,
		uint32_t unit)
{
	css_error error = css__stylesheet_style_appendOPV(result, op, 0,
			NS_TRANSLATE_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_vappend(result, 2, v, unit);
	return error;
}

/* translate: none | x [y [z]] (z is ignored) */
css_error css__parse_translate(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_fixed v[3] = { 0, 0, 0 };
	uint32_t u[3] = { UNIT_PX, UNIT_PX, UNIT_PX };
	bool done;
	int n;
	css_error error = ind_flag(c, vector, ctx, result,
			CSS_PROP_NS_ITRANS_X, 2, &done);

	if (error == CSS_OK && !done) {
		if (!take_none(c, vector, ctx)) {
			for (n = 0; n < 3 && !at_end(vector, ctx); n++)
				if (arg(c, vector, ctx, &v[n], &u[n]) !=
						CSS_OK)
					break;
			if (n == 0 || !at_end(vector, ctx))
				error = CSS_INVALID;
		}
		if (error == CSS_OK)
			error = ind_set(result, CSS_PROP_NS_ITRANS_X,
					v[0], u[0]);
		if (error == CSS_OK)
			error = ind_set(result, CSS_PROP_NS_ITRANS_Y,
					v[1], u[1]);
	}
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

/* rotate: none | [z] <angle> (around the other axes: not drawn) */
css_error css__parse_rotate(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *t;
	float deg = 0;
	bool done;
	css_error error = ind_flag(c, vector, ctx, result,
			CSS_PROP_NS_IROTATE, 1, &done);

	if (error == CSS_OK && !done) {
		if (!take_none(c, vector, ctx)) {
			bool flat = false;
			t = parserutils_vector_peek(vector, *ctx);
			if (t != NULL && t->type == CSS_TOKEN_IDENT &&
			    lwc_string_length(t->idata) == 1) {
				char a = lwc_string_data(t->idata)[0] | 0x20;
				if (a < 'x' || a > 'z')
					error = CSS_INVALID;
				flat = a != 'z';
				parserutils_vector_iterate(vector, ctx);
			}
			if (error == CSS_OK)
				error = angle_arg(c, vector, ctx, &deg);
			if (error == CSS_OK && !at_end(vector, ctx))
				error = CSS_INVALID;
			if (flat)
				deg = 0;
			deg = fmodf(deg, 360.0f);
			if (deg < 0)
				deg += 360.0f;
			if (deg > 359.95f)
				deg = 0;
		}
		if (error == CSS_OK)
			error = ind_set(result, CSS_PROP_NS_IROTATE,
					FLTTOFIX(deg), UNIT_PX);
	}
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

/* scale: none | x [y [z]] (z is ignored) */
css_error css__parse_scale(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	float v[3] = { 1, 1, 1 };
	bool done;
	int n;
	css_error error = ind_flag(c, vector, ctx, result,
			CSS_PROP_NS_ISCALE_X, 2, &done);

	if (error == CSS_OK && !done) {
		if (!take_none(c, vector, ctx)) {
			for (n = 0; n < 3 && !at_end(vector, ctx); n++)
				if (num_arg(vector, ctx, &v[n]) != CSS_OK)
					break;
			if (n == 0 || !at_end(vector, ctx))
				error = CSS_INVALID;
			if (n == 1)
				v[1] = v[0];
		}
		if (error == CSS_OK)
			error = ind_set(result, CSS_PROP_NS_ISCALE_X,
					FLTTOFIX(v[0]), UNIT_PX);
		if (error == CSS_OK)
			error = ind_set(result, CSS_PROP_NS_ISCALE_Y,
					FLTTOFIX(v[1]), UNIT_PX);
	}
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}

/* transform-origin: x [y [z]] as -ns-torigin-x/-y (z is ignored) */
static int origin_kw(css_language *c, const css_token *t)
{
	bool m;
	if (t->type != CSS_TOKEN_IDENT)
		return -1;
	if (lwc_string_caseless_isequal(t->idata, c->strings[LEFT], &m) ==
			lwc_error_ok && m)
		return 0;	/* x 0% */
	if (lwc_string_caseless_isequal(t->idata, c->strings[RIGHT], &m) ==
			lwc_error_ok && m)
		return 1;	/* x 100% */
	if (lwc_string_caseless_isequal(t->idata, c->strings[TOP], &m) ==
			lwc_error_ok && m)
		return 2;	/* y 0% */
	if (lwc_string_caseless_isequal(t->idata, c->strings[BOTTOM], &m) ==
			lwc_error_ok && m)
		return 3;	/* y 100% */
	if (lwc_string_caseless_isequal(t->idata, c->strings[CENTER], &m) ==
			lwc_error_ok && m)
		return 4;	/* 50% */
	return -1;
}

css_error css__parse_transform_origin(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	const css_token *token;
	enum flag_value flag_value;
	css_fixed v[2] = { INTTOFIX(50), INTTOFIX(50) };
	uint32_t u[2] = { UNIT_PCT, UNIT_PCT };
	int kw[2] = { -1, -1 };
	int n = 0, i;
	css_fixed ox, oy;
	uint32_t uox, uoy;
	css_error error;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;
	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		parserutils_vector_iterate(vector, ctx);
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_NS_TORIGIN_X);
		if (error == CSS_OK)
			error = css_stylesheet_style_flag_value(result,
					flag_value, CSS_PROP_NS_TORIGIN_Y);
		if (error != CSS_OK)
			*ctx = orig_ctx;
		return error;
	}

	while (n < 3) {
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, '!'))
			break;
		if (n == 2) {
			/* z: a length, ignored */
			css_fixed z; uint32_t zu;
			if (arg(c, vector, ctx, &z, &zu) != CSS_OK)
				goto invalid;
			n++;
			break;
		}
		i = origin_kw(c, token);
		if (i >= 0) {
			parserutils_vector_iterate(vector, ctx);
			kw[n] = i;
			v[n] = INTTOFIX(i == 0 || i == 2 ? 0 :
					i == 4 ? 50 : 100);
			u[n] = UNIT_PCT;
		} else if (arg(c, vector, ctx, &v[n], &u[n]) != CSS_OK) {
			goto invalid;
		}
		n++;
	}
	if (n == 0)
		goto invalid;

	/* which value is which: keywords may come y first */
	if ((kw[0] == 2 || kw[0] == 3) || (n > 1 && (kw[1] == 0 ||
			kw[1] == 1))) {
		ox = v[1]; uox = u[1];
		oy = v[0]; uoy = u[0];
		if (n == 1) {
			ox = INTTOFIX(50); uox = UNIT_PCT;
		}
	} else {
		ox = v[0]; uox = u[0];
		oy = n > 1 ? v[1] : INTTOFIX(50);
		uoy = n > 1 ? u[1] : UNIT_PCT;
	}

	error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_NS_TORIGIN_X, 0, NS_TRANSLATE_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_vappend(result, 2, ox, uox);
	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_NS_TORIGIN_Y, 0, NS_TRANSLATE_SET);
	if (error == CSS_OK)
		error = css__stylesheet_style_vappend(result, 2, oy, uoy);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;

invalid:
	*ctx = orig_ctx;
	return CSS_INVALID;
}
