/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 *
 * transform's translation (-ns-translate-x/-y, set by `transform`).
 * Not inherited.
 */

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

#define NS_TRANSLATE_FUNCS(A)						\
css_error css__cascade_ns_translate_##A(uint32_t opv, css_style *style,	\
		css_select_state *state)				\
{									\
	return css__cascade_length(opv, style, state,			\
			set_ns_translate_##A);				\
}									\
									\
css_error css__set_ns_translate_##A##_from_hint(const css_hint *hint,	\
		css_computed_style *style)				\
{									\
	return set_ns_translate_##A(style, hint->status,		\
			hint->data.length.value, hint->data.length.unit); \
}									\
									\
css_error css__initial_ns_translate_##A(css_select_state *state)	\
{									\
	return set_ns_translate_##A(state->computed,			\
			CSS_NS_TRANSLATE_SET, 0, CSS_UNIT_PX);		\
}									\
									\
css_error css__copy_ns_translate_##A(					\
		const css_computed_style *from,				\
		css_computed_style *to)					\
{									\
	css_fixed length = 0;						\
	css_unit unit = CSS_UNIT_PX;					\
	uint8_t type = get_ns_translate_##A(from, &length, &unit);	\
									\
	if (from == to)							\
		return CSS_OK;						\
									\
	return set_ns_translate_##A(to, type, length, unit);		\
}									\
									\
css_error css__compose_ns_translate_##A(				\
		const css_computed_style *parent,			\
		const css_computed_style *child,			\
		css_computed_style *result)				\
{									\
	css_fixed length = 0;						\
	css_unit unit = CSS_UNIT_PX;					\
	uint8_t type = get_ns_translate_##A(child, &length, &unit);	\
									\
	return css__copy_ns_translate_##A(				\
			type == CSS_NS_TRANSLATE_INHERIT ? parent : child, \
			result);					\
}

NS_TRANSLATE_FUNCS(x)
NS_TRANSLATE_FUNCS(y)

#define NS_LEN_FUNCS(A, INIT, IUNIT)						\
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
			CSS_NS_TRANSLATE_SET, INIT, IUNIT);		\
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

NS_LEN_FUNCS(rotate, 0, CSS_UNIT_PX)
NS_LEN_FUNCS(torigin_x, INTTOFIX(50), CSS_UNIT_PCT)
NS_LEN_FUNCS(torigin_y, INTTOFIX(50), CSS_UNIT_PCT)
NS_LEN_FUNCS(tscale_x, INTTOFIX(1), CSS_UNIT_PX)
NS_LEN_FUNCS(tscale_y, INTTOFIX(1), CSS_UNIT_PX)
NS_LEN_FUNCS(tskew, 0, CSS_UNIT_PX)
/* the translate, rotate and scale properties */
NS_LEN_FUNCS(itrans_x, 0, CSS_UNIT_PX)
NS_LEN_FUNCS(itrans_y, 0, CSS_UNIT_PX)
NS_LEN_FUNCS(irotate, 0, CSS_UNIT_PX)
NS_LEN_FUNCS(iscale_x, INTTOFIX(1), CSS_UNIT_PX)
NS_LEN_FUNCS(iscale_y, INTTOFIX(1), CSS_UNIT_PX)
/* outline-offset */
NS_LEN_FUNCS(outline_offset, 0, CSS_UNIT_PX)
/* object-position */
NS_LEN_FUNCS(objpos_x, INTTOFIX(50), CSS_UNIT_PCT)
NS_LEN_FUNCS(objpos_y, INTTOFIX(50), CSS_UNIT_PCT)
