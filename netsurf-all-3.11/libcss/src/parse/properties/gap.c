/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

#include <assert.h>
#include <string.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/**
 * Parse gap shorthand: <row-gap> [<column-gap>]
 *
 * One value sets both gaps.
 *
 * Post condition: \a *ctx is updated with the next token to process
 *		   If the input is invalid, then \a *ctx remains unchanged.
 */
css_error css__parse_gap(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	int32_t orig_ctx = *ctx;
	int32_t first_ctx;
	const css_token *token;
	css_style *row_style = NULL, *col_style = NULL;
	enum flag_value flag_value;
	css_error error;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	flag_value = get_css_flag_value(c, token);
	if (flag_value != FLAG_VALUE__NONE) {
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_ROW_GAP);
		if (error != CSS_OK)
			return error;
		error = css_stylesheet_style_flag_value(result, flag_value,
				CSS_PROP_COLUMN_GAP);
		if (error == CSS_OK)
			parserutils_vector_iterate(vector, ctx);
		return error;
	}

	error = css__stylesheet_style_create(c->sheet, &row_style);
	if (error != CSS_OK)
		return error;
	error = css__stylesheet_style_create(c->sheet, &col_style);
	if (error != CSS_OK)
		goto cleanup;

	first_ctx = *ctx;
	error = css__parse_row_gap(c, vector, ctx, row_style);
	if (error != CSS_OK)
		goto cleanup;

	consumeWhitespace(vector, ctx);
	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL || tokenIsChar(token, '!')) {
		/* one value: the column gap is the same */
		int32_t again = first_ctx;
		error = css__parse_column_gap(c, vector, &again, col_style);
	} else {
		error = css__parse_column_gap(c, vector, ctx, col_style);
	}
	if (error != CSS_OK)
		goto cleanup;

	error = css__stylesheet_merge_style(result, row_style);
	if (error != CSS_OK)
		goto cleanup;
	error = css__stylesheet_merge_style(result, col_style);

cleanup:
	if (col_style != NULL)
		css__stylesheet_style_destroy(col_style);
	if (row_style != NULL)
		css__stylesheet_style_destroy(row_style);
	if (error != CSS_OK)
		*ctx = orig_ctx;
	return error;
}
