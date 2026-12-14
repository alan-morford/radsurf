/* -ns-shadow: compact first outer box-shadow (not inherited). */
#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

css_error css__cascade_ns_shadow(uint32_t opv, css_style *style,
		css_select_state *state)
{
	return css__cascade_uri_none(opv, style, state, set_ns_shadow);
}

css_error css__set_ns_shadow_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	css_error error = set_ns_shadow(style, hint->status, hint->data.string);
	if (hint->data.string != NULL)
		lwc_string_unref(hint->data.string);
	return error;
}

css_error css__initial_ns_shadow(css_select_state *state)
{
	return set_ns_shadow(state->computed, CSS_GRID_RAW_SET, NULL);
}

css_error css__copy_ns_shadow(const css_computed_style *from,
		css_computed_style *to)
{
	lwc_string *t;
	uint8_t type = get_ns_shadow(from, &t);
	if (from == to)
		return CSS_OK;
	return set_ns_shadow(to, type, t);
}

css_error css__compose_ns_shadow(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	lwc_string *t;
	uint8_t type = get_ns_shadow(child, &t);
	return css__copy_ns_shadow(
			type == CSS_GRID_RAW_INHERIT ? parent : child,
			result);
}

