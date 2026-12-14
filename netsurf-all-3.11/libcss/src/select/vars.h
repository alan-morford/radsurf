/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 *
 * Custom properties and var(), resolved at cascade time.
 */

#ifndef css_select_vars_h_
#define css_select_vars_h_

#include <libcss/errors.h>
#include <libcss/computed.h>

struct css_select_state;
struct css_var_map;

/* resolve the node's custom properties and the var() declarations that
 * won; parent is the parent element's composed style, or NULL */
css_error css__vars_apply(struct css_select_state *state,
		const css_computed_style *parent);

struct css_var_map *css__var_map_ref(struct css_var_map *m);
void css__var_map_unref(struct css_var_map *m);

#endif
