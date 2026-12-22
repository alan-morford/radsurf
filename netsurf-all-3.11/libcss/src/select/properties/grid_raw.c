/* Grid properties: the computed value is the declaration text. */
#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "select/propset.h"
#include "select/propget.h"
#include "utils/utils.h"

#include "select/properties/properties.h"
#include "select/properties/helpers.h"

css_error css__cascade_grid_template_columns(uint32_t opv, css_style *style,
		css_select_state *state)
{
	return css__cascade_uri_none(opv, style, state, set_grid_template_columns);
}

css_error css__set_grid_template_columns_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	css_error error = set_grid_template_columns(style, hint->status, hint->data.string);
	if (hint->data.string != NULL)
		lwc_string_unref(hint->data.string);
	return error;
}

css_error css__initial_grid_template_columns(css_select_state *state)
{
	return set_grid_template_columns(state->computed, CSS_GRID_RAW_SET, NULL);
}

css_error css__copy_grid_template_columns(const css_computed_style *from,
		css_computed_style *to)
{
	lwc_string *t;
	uint8_t type = get_grid_template_columns(from, &t);
	if (from == to)
		return CSS_OK;
	return set_grid_template_columns(to, type, t);
}

css_error css__compose_grid_template_columns(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	lwc_string *t;
	uint8_t type = get_grid_template_columns(child, &t);
	return css__copy_grid_template_columns(
			type == CSS_GRID_RAW_INHERIT ? parent : child,
			result);
}

css_error css__cascade_grid_template_rows(uint32_t opv, css_style *style,
		css_select_state *state)
{
	return css__cascade_uri_none(opv, style, state, set_grid_template_rows);
}

css_error css__set_grid_template_rows_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	css_error error = set_grid_template_rows(style, hint->status, hint->data.string);
	if (hint->data.string != NULL)
		lwc_string_unref(hint->data.string);
	return error;
}

css_error css__initial_grid_template_rows(css_select_state *state)
{
	return set_grid_template_rows(state->computed, CSS_GRID_RAW_SET, NULL);
}

css_error css__copy_grid_template_rows(const css_computed_style *from,
		css_computed_style *to)
{
	lwc_string *t;
	uint8_t type = get_grid_template_rows(from, &t);
	if (from == to)
		return CSS_OK;
	return set_grid_template_rows(to, type, t);
}

css_error css__compose_grid_template_rows(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	lwc_string *t;
	uint8_t type = get_grid_template_rows(child, &t);
	return css__copy_grid_template_rows(
			type == CSS_GRID_RAW_INHERIT ? parent : child,
			result);
}

css_error css__cascade_grid_template_areas(uint32_t opv, css_style *style,
		css_select_state *state)
{
	return css__cascade_uri_none(opv, style, state, set_grid_template_areas);
}

css_error css__set_grid_template_areas_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	css_error error = set_grid_template_areas(style, hint->status, hint->data.string);
	if (hint->data.string != NULL)
		lwc_string_unref(hint->data.string);
	return error;
}

css_error css__initial_grid_template_areas(css_select_state *state)
{
	return set_grid_template_areas(state->computed, CSS_GRID_RAW_SET, NULL);
}

css_error css__copy_grid_template_areas(const css_computed_style *from,
		css_computed_style *to)
{
	lwc_string *t;
	uint8_t type = get_grid_template_areas(from, &t);
	if (from == to)
		return CSS_OK;
	return set_grid_template_areas(to, type, t);
}

css_error css__compose_grid_template_areas(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	lwc_string *t;
	uint8_t type = get_grid_template_areas(child, &t);
	return css__copy_grid_template_areas(
			type == CSS_GRID_RAW_INHERIT ? parent : child,
			result);
}

css_error css__cascade_grid_auto_columns(uint32_t opv, css_style *style,
		css_select_state *state)
{
	return css__cascade_uri_none(opv, style, state, set_grid_auto_columns);
}

css_error css__set_grid_auto_columns_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	css_error error = set_grid_auto_columns(style, hint->status, hint->data.string);
	if (hint->data.string != NULL)
		lwc_string_unref(hint->data.string);
	return error;
}

css_error css__initial_grid_auto_columns(css_select_state *state)
{
	return set_grid_auto_columns(state->computed, CSS_GRID_RAW_SET, NULL);
}

css_error css__copy_grid_auto_columns(const css_computed_style *from,
		css_computed_style *to)
{
	lwc_string *t;
	uint8_t type = get_grid_auto_columns(from, &t);
	if (from == to)
		return CSS_OK;
	return set_grid_auto_columns(to, type, t);
}

css_error css__compose_grid_auto_columns(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	lwc_string *t;
	uint8_t type = get_grid_auto_columns(child, &t);
	return css__copy_grid_auto_columns(
			type == CSS_GRID_RAW_INHERIT ? parent : child,
			result);
}

css_error css__cascade_grid_auto_rows(uint32_t opv, css_style *style,
		css_select_state *state)
{
	return css__cascade_uri_none(opv, style, state, set_grid_auto_rows);
}

css_error css__set_grid_auto_rows_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	css_error error = set_grid_auto_rows(style, hint->status, hint->data.string);
	if (hint->data.string != NULL)
		lwc_string_unref(hint->data.string);
	return error;
}

css_error css__initial_grid_auto_rows(css_select_state *state)
{
	return set_grid_auto_rows(state->computed, CSS_GRID_RAW_SET, NULL);
}

css_error css__copy_grid_auto_rows(const css_computed_style *from,
		css_computed_style *to)
{
	lwc_string *t;
	uint8_t type = get_grid_auto_rows(from, &t);
	if (from == to)
		return CSS_OK;
	return set_grid_auto_rows(to, type, t);
}

css_error css__compose_grid_auto_rows(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	lwc_string *t;
	uint8_t type = get_grid_auto_rows(child, &t);
	return css__copy_grid_auto_rows(
			type == CSS_GRID_RAW_INHERIT ? parent : child,
			result);
}

css_error css__cascade_grid_auto_flow(uint32_t opv, css_style *style,
		css_select_state *state)
{
	return css__cascade_uri_none(opv, style, state, set_grid_auto_flow);
}

css_error css__set_grid_auto_flow_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	css_error error = set_grid_auto_flow(style, hint->status, hint->data.string);
	if (hint->data.string != NULL)
		lwc_string_unref(hint->data.string);
	return error;
}

css_error css__initial_grid_auto_flow(css_select_state *state)
{
	return set_grid_auto_flow(state->computed, CSS_GRID_RAW_SET, NULL);
}

css_error css__copy_grid_auto_flow(const css_computed_style *from,
		css_computed_style *to)
{
	lwc_string *t;
	uint8_t type = get_grid_auto_flow(from, &t);
	if (from == to)
		return CSS_OK;
	return set_grid_auto_flow(to, type, t);
}

css_error css__compose_grid_auto_flow(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	lwc_string *t;
	uint8_t type = get_grid_auto_flow(child, &t);
	return css__copy_grid_auto_flow(
			type == CSS_GRID_RAW_INHERIT ? parent : child,
			result);
}

css_error css__cascade_grid_column_start(uint32_t opv, css_style *style,
		css_select_state *state)
{
	return css__cascade_uri_none(opv, style, state, set_grid_column_start);
}

css_error css__set_grid_column_start_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	css_error error = set_grid_column_start(style, hint->status, hint->data.string);
	if (hint->data.string != NULL)
		lwc_string_unref(hint->data.string);
	return error;
}

css_error css__initial_grid_column_start(css_select_state *state)
{
	return set_grid_column_start(state->computed, CSS_GRID_RAW_SET, NULL);
}

css_error css__copy_grid_column_start(const css_computed_style *from,
		css_computed_style *to)
{
	lwc_string *t;
	uint8_t type = get_grid_column_start(from, &t);
	if (from == to)
		return CSS_OK;
	return set_grid_column_start(to, type, t);
}

css_error css__compose_grid_column_start(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	lwc_string *t;
	uint8_t type = get_grid_column_start(child, &t);
	return css__copy_grid_column_start(
			type == CSS_GRID_RAW_INHERIT ? parent : child,
			result);
}

css_error css__cascade_grid_column_end(uint32_t opv, css_style *style,
		css_select_state *state)
{
	return css__cascade_uri_none(opv, style, state, set_grid_column_end);
}

css_error css__set_grid_column_end_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	css_error error = set_grid_column_end(style, hint->status, hint->data.string);
	if (hint->data.string != NULL)
		lwc_string_unref(hint->data.string);
	return error;
}

css_error css__initial_grid_column_end(css_select_state *state)
{
	return set_grid_column_end(state->computed, CSS_GRID_RAW_SET, NULL);
}

css_error css__copy_grid_column_end(const css_computed_style *from,
		css_computed_style *to)
{
	lwc_string *t;
	uint8_t type = get_grid_column_end(from, &t);
	if (from == to)
		return CSS_OK;
	return set_grid_column_end(to, type, t);
}

css_error css__compose_grid_column_end(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	lwc_string *t;
	uint8_t type = get_grid_column_end(child, &t);
	return css__copy_grid_column_end(
			type == CSS_GRID_RAW_INHERIT ? parent : child,
			result);
}

css_error css__cascade_grid_row_start(uint32_t opv, css_style *style,
		css_select_state *state)
{
	return css__cascade_uri_none(opv, style, state, set_grid_row_start);
}

css_error css__set_grid_row_start_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	css_error error = set_grid_row_start(style, hint->status, hint->data.string);
	if (hint->data.string != NULL)
		lwc_string_unref(hint->data.string);
	return error;
}

css_error css__initial_grid_row_start(css_select_state *state)
{
	return set_grid_row_start(state->computed, CSS_GRID_RAW_SET, NULL);
}

css_error css__copy_grid_row_start(const css_computed_style *from,
		css_computed_style *to)
{
	lwc_string *t;
	uint8_t type = get_grid_row_start(from, &t);
	if (from == to)
		return CSS_OK;
	return set_grid_row_start(to, type, t);
}

css_error css__compose_grid_row_start(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	lwc_string *t;
	uint8_t type = get_grid_row_start(child, &t);
	return css__copy_grid_row_start(
			type == CSS_GRID_RAW_INHERIT ? parent : child,
			result);
}

css_error css__cascade_grid_row_end(uint32_t opv, css_style *style,
		css_select_state *state)
{
	return css__cascade_uri_none(opv, style, state, set_grid_row_end);
}

css_error css__set_grid_row_end_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	css_error error = set_grid_row_end(style, hint->status, hint->data.string);
	if (hint->data.string != NULL)
		lwc_string_unref(hint->data.string);
	return error;
}

css_error css__initial_grid_row_end(css_select_state *state)
{
	return set_grid_row_end(state->computed, CSS_GRID_RAW_SET, NULL);
}

css_error css__copy_grid_row_end(const css_computed_style *from,
		css_computed_style *to)
{
	lwc_string *t;
	uint8_t type = get_grid_row_end(from, &t);
	if (from == to)
		return CSS_OK;
	return set_grid_row_end(to, type, t);
}

css_error css__compose_grid_row_end(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	lwc_string *t;
	uint8_t type = get_grid_row_end(child, &t);
	return css__copy_grid_row_end(
			type == CSS_GRID_RAW_INHERIT ? parent : child,
			result);
}

css_error css__cascade_justify_items(uint32_t opv, css_style *style,
		css_select_state *state)
{
	return css__cascade_uri_none(opv, style, state, set_justify_items);
}

css_error css__set_justify_items_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	css_error error = set_justify_items(style, hint->status, hint->data.string);
	if (hint->data.string != NULL)
		lwc_string_unref(hint->data.string);
	return error;
}

css_error css__initial_justify_items(css_select_state *state)
{
	return set_justify_items(state->computed, CSS_GRID_RAW_SET, NULL);
}

css_error css__copy_justify_items(const css_computed_style *from,
		css_computed_style *to)
{
	lwc_string *t;
	uint8_t type = get_justify_items(from, &t);
	if (from == to)
		return CSS_OK;
	return set_justify_items(to, type, t);
}

css_error css__compose_justify_items(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	lwc_string *t;
	uint8_t type = get_justify_items(child, &t);
	return css__copy_justify_items(
			type == CSS_GRID_RAW_INHERIT ? parent : child,
			result);
}

css_error css__cascade_justify_self(uint32_t opv, css_style *style,
		css_select_state *state)
{
	return css__cascade_uri_none(opv, style, state, set_justify_self);
}

css_error css__set_justify_self_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	css_error error = set_justify_self(style, hint->status, hint->data.string);
	if (hint->data.string != NULL)
		lwc_string_unref(hint->data.string);
	return error;
}

css_error css__initial_justify_self(css_select_state *state)
{
	return set_justify_self(state->computed, CSS_GRID_RAW_SET, NULL);
}

css_error css__copy_justify_self(const css_computed_style *from,
		css_computed_style *to)
{
	lwc_string *t;
	uint8_t type = get_justify_self(from, &t);
	if (from == to)
		return CSS_OK;
	return set_justify_self(to, type, t);
}

css_error css__compose_justify_self(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	lwc_string *t;
	uint8_t type = get_justify_self(child, &t);
	return css__copy_justify_self(
			type == CSS_GRID_RAW_INHERIT ? parent : child,
			result);
}

/* container-name is kept the same way */
css_error css__cascade_container_name(uint32_t opv, css_style *style,
		css_select_state *state)
{
	return css__cascade_uri_none(opv, style, state, set_container_name);
}

css_error css__set_container_name_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	css_error error = set_container_name(style, hint->status, hint->data.string);
	if (hint->data.string != NULL)
		lwc_string_unref(hint->data.string);
	return error;
}

css_error css__initial_container_name(css_select_state *state)
{
	return set_container_name(state->computed, CSS_GRID_RAW_SET, NULL);
}

css_error css__copy_container_name(const css_computed_style *from,
		css_computed_style *to)
{
	lwc_string *t;
	uint8_t type = get_container_name(from, &t);
	if (from == to)
		return CSS_OK;
	return set_container_name(to, type, t);
}

css_error css__compose_container_name(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	lwc_string *t;
	uint8_t type = get_container_name(child, &t);
	return css__copy_container_name(
			type == CSS_GRID_RAW_INHERIT ? parent : child,
			result);
}
