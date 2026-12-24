/* animation-name and animation-fill-mode: not kept in the computed style, only
 * looked at when the cascade is done (css__select_animations in select.c). */
#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

css_error css__cascade_ns_anim_name(uint32_t opv, css_style *style,
		css_select_state *state)
{
	lwc_string *name = NULL;

	if (hasFlagValue(opv) == false && getValue(opv) == GRID_RAW_SET) {
		css__stylesheet_string_get(style->sheet,
				*((css_code_t *) style->bytecode), &name);
		advance_bytecode(style, sizeof(css_code_t));
	}
	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv)))
		state->anim_name[state->current_pseudo] = name;
	return CSS_OK;
}

css_error css__set_ns_anim_name_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	UNUSED(hint);
	UNUSED(style);
	return CSS_OK;
}

css_error css__initial_ns_anim_name(css_select_state *state)
{
	UNUSED(state);
	return CSS_OK;
}

css_error css__copy_ns_anim_name(const css_computed_style *from,
		css_computed_style *to)
{
	UNUSED(from);
	UNUSED(to);
	return CSS_OK;
}

css_error css__compose_ns_anim_name(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	UNUSED(parent);
	UNUSED(child);
	UNUSED(result);
	return CSS_OK;
}

css_error css__cascade_ns_anim_fill(uint32_t opv, css_style *style,
		css_select_state *state)
{
	UNUSED(style);
	if (css__outranks_existing(getOpcode(opv), isImportant(opv), state,
			getFlagValue(opv)))
		state->anim_fill[state->current_pseudo] =
				hasFlagValue(opv) ? 0 : getValue(opv);
	return CSS_OK;
}

css_error css__set_ns_anim_fill_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	UNUSED(hint);
	UNUSED(style);
	return CSS_OK;
}

css_error css__initial_ns_anim_fill(css_select_state *state)
{
	UNUSED(state);
	return CSS_OK;
}

css_error css__copy_ns_anim_fill(const css_computed_style *from,
		css_computed_style *to)
{
	UNUSED(from);
	UNUSED(to);
	return CSS_OK;
}

css_error css__compose_ns_anim_fill(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	UNUSED(parent);
	UNUSED(child);
	UNUSED(result);
	return CSS_OK;
}
