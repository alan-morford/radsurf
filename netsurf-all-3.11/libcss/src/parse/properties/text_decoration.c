/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#include <assert.h>
#include <string.h>
#include <strings.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"
#include "utils/utils.h"

/**
 * Parse text-decoration
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx     Pointer to vector iteration context
 * \param result  Pointer to location to receive resulting style
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion,
 *         CSS_INVALID if the input is not valid
 *
 * Post condition: \a *ctx is updated with the next token to process
 *                 If the input is invalid, then \a *ctx remains unchanged.
 */
css_error css__parse_text_decoration(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	css_error error = CSS_INVALID;
	const css_token *token;
	enum flag_value flag_value;
	bool match;

	/* IDENT([ underline || overline || line-through || blink ])
	 * | IDENT (none, inherit) */
	token = parserutils_vector_iterate(vector, ctx);
	if ((token == NULL) || (token->type != CSS_TOKEN_IDENT) ) {
		*ctx = orig_ctx;
		return CSS_INVALID;
	}

	flag_value = get_css_flag_value(c, token);

	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_TEXT_DECORATION);
	} else {
		static const char *const ignored[] = { "solid", "double",
			"dotted", "dashed", "wavy", "auto", "from-font" };
		uint16_t value = 0, bit;
		bool line = false;

		/* CSS Text Decoration 3: a line, and a style, colour and
		 * thickness, which are accepted but not drawn */
		*ctx = orig_ctx;
		while ((token = parserutils_vector_peek(vector, *ctx)) !=
				NULL && tokenIsChar(token, '!') == false) {
			uint16_t cv;
			uint32_t rgb;
			size_t i, l;

			bit = 0;
			if (token->type == CSS_TOKEN_IDENT) {
				if (lwc_string_caseless_isequal(token->idata,
						c->strings[UNDERLINE], &match)
						== lwc_error_ok && match)
					bit = TEXT_DECORATION_UNDERLINE;
				else if (lwc_string_caseless_isequal(
						token->idata,
						c->strings[OVERLINE], &match)
						== lwc_error_ok && match)
					bit = TEXT_DECORATION_OVERLINE;
				else if (lwc_string_caseless_isequal(
						token->idata,
						c->strings[LINE_THROUGH],
						&match)
						== lwc_error_ok && match)
					bit = TEXT_DECORATION_LINE_THROUGH;
				else if (lwc_string_caseless_isequal(
						token->idata,
						c->strings[BLINK], &match)
						== lwc_error_ok && match)
					bit = TEXT_DECORATION_BLINK;
			}
			if (bit != 0) {
				if ((value & bit) != 0 || (line && value == 0))
					goto invalid;
				value |= bit;
				line = true;
				goto next;
			}
			if (token->type == CSS_TOKEN_NUMBER ||
			    token->type == CSS_TOKEN_DIMENSION ||
			    token->type == CSS_TOKEN_PERCENTAGE)
				goto next;
			if (token->type == CSS_TOKEN_IDENT) {
				if (lwc_string_caseless_isequal(token->idata,
						c->strings[NONE], &match) ==
						lwc_error_ok && match) {
					if (line)
						goto invalid;
					line = true;
					goto next;
				}
				l = lwc_string_length(token->idata);
				for (i = 0; i < N_ELEMENTS(ignored); i++)
					if (l == strlen(ignored[i]) &&
					    strncasecmp(ignored[i],
						lwc_string_data(token->idata),
						l) == 0)
						break;
				if (i < N_ELEMENTS(ignored))
					goto next;
			}
			if (css__parse_colour_specifier(c, vector, ctx, &cv,
					&rgb) != CSS_OK)
				goto invalid;
			consumeWhitespace(vector, ctx);
			continue;
next:
			parserutils_vector_iterate(vector, ctx);
			consumeWhitespace(vector, ctx);
		}
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_TEXT_DECORATION, 0,
				value ? value : TEXT_DECORATION_NONE);
	}

	if (error != CSS_OK)
		*ctx = orig_ctx;

	return error;

invalid:
	*ctx = orig_ctx;
	return CSS_INVALID;
}
