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

css_error css__cascade_line_clamp(uint32_t opv, css_style *style, 
		css_select_state *state)
{
	uint16_t value = CSS_LINE_CLAMP_INHERIT;

	UNUSED(style);

	/* the number of lines, or CSS_LINE_CLAMP_NONE */
	if (hasFlagValue(opv) == false)
		value = getValue(opv);

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_line_clamp(state->computed, value);
	}

	return CSS_OK;
}

css_error css__set_line_clamp_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_line_clamp(style, hint->status);
}

css_error css__initial_line_clamp(css_select_state *state)
{
	return set_line_clamp(state->computed, CSS_LINE_CLAMP_NONE);
}

css_error css__copy_line_clamp(
		const css_computed_style *from,
		css_computed_style *to)
{
	uint8_t type = get_line_clamp(from);

	if (from == to) {
		return CSS_OK;
	}

	return set_line_clamp(to, type);
}

css_error css__compose_line_clamp(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_line_clamp(child);

	return css__copy_line_clamp(
			type == CSS_LINE_CLAMP_INHERIT ? parent : child,
			result);
}

