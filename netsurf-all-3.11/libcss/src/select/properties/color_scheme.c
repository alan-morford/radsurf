/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

static bool prefer_dark;

void css_set_prefer_dark(bool dark)
{
	prefer_dark = dark;
}

bool css_get_prefer_dark(void)
{
	return prefer_dark;
}

css_error css__cascade_color_scheme(uint32_t opv, css_style *style, 
		css_select_state *state)
{
	uint16_t value = CSS_COLOR_SCHEME_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false)
		value = getValue(opv);
	if (value == CSS_COLOR_SCHEME_LIGHT_DARK)
		value = prefer_dark ? CSS_COLOR_SCHEME_DARK :
				CSS_COLOR_SCHEME_LIGHT;

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_color_scheme(state->computed, value);
	}

	return CSS_OK;
}

css_error css__set_color_scheme_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_color_scheme(style, hint->status);
}

css_error css__initial_color_scheme(css_select_state *state)
{
	return set_color_scheme(state->computed, CSS_COLOR_SCHEME_LIGHT);
}

css_error css__copy_color_scheme(
		const css_computed_style *from,
		css_computed_style *to)
{
	uint8_t type = get_color_scheme(from);

	if (from == to) {
		return CSS_OK;
	}

	return set_color_scheme(to, type);
}

css_error css__compose_color_scheme(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_color_scheme(child);

	return css__copy_color_scheme(
			type == CSS_COLOR_SCHEME_INHERIT ? parent : child,
			result);
}

