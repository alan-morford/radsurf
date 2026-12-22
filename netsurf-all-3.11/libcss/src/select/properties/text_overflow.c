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

css_error css__cascade_text_overflow(uint32_t opv, css_style *style, 
		css_select_state *state)
{
	uint16_t value = CSS_TEXT_OVERFLOW_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case TEXT_OVERFLOW_CLIP:
			value = CSS_TEXT_OVERFLOW_CLIP;
			break;
		case TEXT_OVERFLOW_ELLIPSIS:
			value = CSS_TEXT_OVERFLOW_ELLIPSIS;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_text_overflow(state->computed, value);
	}

	return CSS_OK;
}

css_error css__set_text_overflow_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_text_overflow(style, hint->status);
}

css_error css__initial_text_overflow(css_select_state *state)
{
	return set_text_overflow(state->computed, CSS_TEXT_OVERFLOW_CLIP);
}

css_error css__copy_text_overflow(
		const css_computed_style *from,
		css_computed_style *to)
{
	uint8_t type = get_text_overflow(from);

	if (from == to) {
		return CSS_OK;
	}

	return set_text_overflow(to, type);
}

css_error css__compose_text_overflow(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_text_overflow(child);

	return css__copy_text_overflow(
			type == CSS_TEXT_OVERFLOW_INHERIT ? parent : child,
			result);
}

