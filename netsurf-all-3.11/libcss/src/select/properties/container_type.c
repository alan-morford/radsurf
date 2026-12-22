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

css_error css__cascade_container_type(uint32_t opv, css_style *style, 
		css_select_state *state)
{
	uint16_t value = CSS_CONTAINER_TYPE_INHERIT;

	UNUSED(style);

	if (hasFlagValue(opv) == false) {
		switch (getValue(opv)) {
		case CONTAINER_TYPE_NORMAL:
			value = CSS_CONTAINER_TYPE_NORMAL;
			break;
		case CONTAINER_TYPE_INLINE_SIZE:
			value = CSS_CONTAINER_TYPE_INLINE_SIZE;
			break;
		case CONTAINER_TYPE_SIZE:
			value = CSS_CONTAINER_TYPE_SIZE;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv))) {
		return set_container_type(state->computed, value);
	}

	return CSS_OK;
}

css_error css__set_container_type_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_container_type(style, hint->status);
}

css_error css__initial_container_type(css_select_state *state)
{
	return set_container_type(state->computed, CSS_CONTAINER_TYPE_NORMAL);
}

css_error css__copy_container_type(
		const css_computed_style *from,
		css_computed_style *to)
{
	uint8_t type = get_container_type(from);

	if (from == to) {
		return CSS_OK;
	}

	return set_container_type(to, type);
}

css_error css__compose_container_type(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	uint8_t type = get_container_type(child);

	return css__copy_container_type(
			type == CSS_CONTAINER_TYPE_INHERIT ? parent : child,
			result);
}

