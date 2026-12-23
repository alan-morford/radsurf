/*
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 *
 * aspect-ratio: auto | <ratio> | auto && <ratio>
 * <ratio> is <number> [ / <number> ]?  Kept as one fixed-point number,
 * width over height; "auto <ratio>" is kept as the ratio.
 */

#include <assert.h>
#include <string.h>
#include <strings.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

static bool ar_number(const css_token *t, css_fixed *out)
{
	size_t consumed = 0;
	if (t == NULL || t->type != CSS_TOKEN_NUMBER)
		return false;
	*out = css__number_from_lwc_string(t->idata, false, &consumed);
	return consumed == lwc_string_length(t->idata) && *out >= 0;
}

static bool ar_auto(css_language *c, const css_token *t)
{
	bool match;
	return t != NULL && t->type == CSS_TOKEN_IDENT &&
		lwc_string_caseless_isequal(t->idata, c->strings[AUTO],
				&match) == lwc_error_ok && match;
}

css_error css__parse_aspect_ratio(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_error error;
	const css_token *token;
	enum flag_value flag_value;
	css_fixed w = 0, h = INTTOFIX(1);
	bool have_ratio = false, have_auto = false;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT) {
		flag_value = get_css_flag_value(c, token);
		if (flag_value != FLAG_VALUE__NONE) {
			parserutils_vector_iterate(vector, ctx);
			error = css_stylesheet_style_flag_value(result,
					flag_value, CSS_PROP_ASPECT_RATIO);
			if (error != CSS_OK)
				*ctx = orig_ctx;
			return error;
		}
	}

	/* up to two parts: auto, and a ratio, either order */
	for (int part = 0; part < 2; part++) {
		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL)
			break;
		if (!have_auto && ar_auto(c, token)) {
			parserutils_vector_iterate(vector, ctx);
			have_auto = true;
			continue;
		}
		if (!have_ratio && ar_number(token, &w)) {
			int32_t save;
			parserutils_vector_iterate(vector, ctx);
			have_ratio = true;
			save = *ctx;
			consumeWhitespace(vector, ctx);
			token = parserutils_vector_peek(vector, *ctx);
			if (token != NULL && tokenIsChar(token, '/')) {
				parserutils_vector_iterate(vector, ctx);
				consumeWhitespace(vector, ctx);
				token = parserutils_vector_iterate(vector, ctx);
				if (!ar_number(token, &h)) {
					*ctx = orig_ctx;
					return CSS_INVALID;
				}
			} else {
				*ctx = save;
			}
			continue;
		}
		break;
	}
	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);
	if ((!have_ratio && !have_auto) ||
	    (token != NULL && !tokenIsChar(token, '!') &&
	     !tokenIsChar(token, ';'))) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	/* a degenerate ratio (0 / 0, n / 0, 0 / n) behaves as auto */
	if (!have_ratio || w <= 0 || h <= 0) {
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_ASPECT_RATIO, 0, ASPECT_RATIO_AUTO);
	} else {
		css_fixed r = FDIV(w, h);
		/* the lowest bit says "auto" was given as well (an image's
		 * own ratio then wins) */
		r = (r & ~1) | (have_auto ? 1 : 0);
		if (r <= 0)
			r = 2;
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_ASPECT_RATIO, 0, ASPECT_RATIO_SET);
		if (error == CSS_OK)
			error = css__stylesheet_style_append(result, r);
	}
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}
