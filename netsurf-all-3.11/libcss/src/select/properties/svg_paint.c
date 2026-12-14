/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 *
 * fill / stroke: SVG paint, for inline <svg> drawn by the host.
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

css_error css__cascade_fill(uint32_t opv, css_style *style,
		css_select_state *state)
{
	enum flag_value flag_value = getFlagValue(opv);
	uint16_t value = CSS_FILL_INHERIT;
	css_color color = 0;

	if (flag_value == FLAG_VALUE__NONE) {
		switch (getValue(opv)) {
		case FILL_TRANSPARENT:
		case FILL_NONE:
			value = CSS_FILL_NONE;
			break;
		case FILL_CURRENT_COLOR:
			value = CSS_FILL_CURRENT_COLOR;
			break;
		case FILL_SET:
			value = CSS_FILL_COLOR;
			color = *((css_color *) style->bytecode);
			advance_bytecode(style, sizeof(color));
			/* 0 means "never set" */
			if (color == 0)
				value = CSS_FILL_NONE;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			flag_value)) {
		return set_fill(state->computed, value, color);
	}

	return CSS_OK;
}

css_error css__set_fill_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_fill(style, hint->status, hint->data.color);
}

css_error css__initial_fill(css_select_state *state)
{
	return set_fill(state->computed, CSS_FILL_COLOR, 0);
}

css_error css__copy_fill(
		const css_computed_style *from,
		css_computed_style *to)
{
	css_color color;
	uint8_t type = get_fill(from, &color);

	if (from == to)
		return CSS_OK;

	return set_fill(to, type, color);
}

css_error css__compose_fill(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	css_color color;
	uint8_t type = get_fill(child, &color);

	return css__copy_fill(type == CSS_FILL_INHERIT ? parent : child,
			result);
}

css_error css__cascade_stroke(uint32_t opv, css_style *style,
		css_select_state *state)
{
	enum flag_value flag_value = getFlagValue(opv);
	uint16_t value = CSS_STROKE_INHERIT;
	css_color color = 0;

	if (flag_value == FLAG_VALUE__NONE) {
		switch (getValue(opv)) {
		case STROKE_TRANSPARENT:
		case STROKE_NONE:
			value = CSS_STROKE_NONE;
			break;
		case STROKE_CURRENT_COLOR:
			value = CSS_STROKE_CURRENT_COLOR;
			break;
		case STROKE_SET:
			value = CSS_STROKE_COLOR;
			color = *((css_color *) style->bytecode);
			advance_bytecode(style, sizeof(color));
			/* 0 means "never set" */
			if (color == 0)
				value = CSS_STROKE_NONE;
			break;
		}
	}

	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			flag_value)) {
		return set_stroke(state->computed, value, color);
	}

	return CSS_OK;
}

css_error css__set_stroke_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	return set_stroke(style, hint->status, hint->data.color);
}

css_error css__initial_stroke(css_select_state *state)
{
	return set_stroke(state->computed, CSS_STROKE_COLOR, 0);
}

css_error css__copy_stroke(
		const css_computed_style *from,
		css_computed_style *to)
{
	css_color color;
	uint8_t type = get_stroke(from, &color);

	if (from == to)
		return CSS_OK;

	return set_stroke(to, type, color);
}

css_error css__compose_stroke(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	css_color color;
	uint8_t type = get_stroke(child, &color);

	return css__copy_stroke(type == CSS_STROKE_INHERIT ? parent : child,
			result);
}
