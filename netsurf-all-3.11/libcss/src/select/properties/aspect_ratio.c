/*
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 *
 * aspect-ratio (width over height, fixed point).  Not inherited.
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

css_error css__cascade_aspect_ratio(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint16_t value = CSS_ASPECT_RATIO_INHERIT;
	css_fixed ratio = 0;

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case ASPECT_RATIO_SET:
			value = CSS_ASPECT_RATIO_SET;
			ratio = *((css_fixed *) style->bytecode);
			advance_bytecode(style, sizeof(ratio));
			break;
		default:
			value = CSS_ASPECT_RATIO_AUTO;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_aspect_ratio(state->computed, value, ratio);
	}

	return CSS_OK;
}

css_error css__set_aspect_ratio_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_aspect_ratio(style, hint->status, hint->data.fixed);
}

css_error css__initial_aspect_ratio(css_select_state *state)
{
	return set_aspect_ratio(state->computed, CSS_ASPECT_RATIO_AUTO, 0);
}

css_error css__copy_aspect_ratio(
		const css_computed_style *from,
		css_computed_style *to)
{
	css_fixed ratio = 0;
	uint8_t type = get_aspect_ratio(from, &ratio);

	if (from == to)
		return CSS_OK;

	return set_aspect_ratio(to, type, ratio);
}

css_error css__compose_aspect_ratio(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	css_fixed ratio = 0;
	uint8_t type = get_aspect_ratio(child, &ratio);

	return css__copy_aspect_ratio(
			type == CSS_ASPECT_RATIO_INHERIT ? parent : child,
			result);
}
