/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 *
 * border-radius corners and background-size (see parse ns_box.c).
 * Not inherited.
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

#define NS_LEN_FUNCS(A, INIT)						\
css_error css__cascade_ns_##A(uint32_t opv, css_style *style,	\
		css_select_state *state)				\
{									\
	return css__cascade_length(opv, style, state,			\
			set_ns_##A);				\
}									\
									\
css_error css__set_ns_##A##_from_hint(const css_hint *hint,	\
		css_computed_style *style)				\
{									\
	return set_ns_##A(style, hint->status,		\
			hint->data.length.value, hint->data.length.unit); \
}									\
									\
css_error css__initial_ns_##A(css_select_state *state)	\
{									\
	return set_ns_##A(state->computed,			\
			CSS_NS_TRANSLATE_SET, INIT, CSS_UNIT_PX);		\
}									\
									\
css_error css__copy_ns_##A(					\
		const css_computed_style *from,				\
		css_computed_style *to)					\
{									\
	css_fixed length = 0;						\
	css_unit unit = CSS_UNIT_PX;					\
	uint8_t type = get_ns_##A(from, &length, &unit);	\
									\
	if (from == to)							\
		return CSS_OK;						\
									\
	return set_ns_##A(to, type, length, unit);		\
}									\
									\
css_error css__compose_ns_##A(				\
		const css_computed_style *parent,			\
		const css_computed_style *child,			\
		css_computed_style *result)				\
{									\
	css_fixed length = 0;						\
	css_unit unit = CSS_UNIT_PX;					\
	uint8_t type = get_ns_##A(child, &length, &unit);	\
									\
	return css__copy_ns_##A(				\
			type == CSS_NS_TRANSLATE_INHERIT ? parent : child, \
			result);					\
}

NS_LEN_FUNCS(radius_tl, 0)
NS_LEN_FUNCS(radius_tr, 0)
NS_LEN_FUNCS(radius_br, 0)
NS_LEN_FUNCS(radius_bl, 0)
NS_LEN_FUNCS(bg_size_w, INTTOFIX(-1))
NS_LEN_FUNCS(bg_size_h, INTTOFIX(-1))
