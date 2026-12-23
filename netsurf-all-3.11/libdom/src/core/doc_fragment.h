/*
 * This file is part of libdom.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2007 John-Mark Bell <jmb@netsurf-browser.org>
 */

#ifndef dom_internal_core_documentfragment_h_
#define dom_internal_core_documentfragment_h_

#include <dom/core/exceptions.h>
#include <dom/core/doc_fragment.h>

#include "core/node.h"

/**
 * A DOM document fragment, or shadow root (then host is set)
 */
struct dom_document_fragment {
	dom_node_internal base;		/**< Base node */

	struct dom_element *host;	/**< it holds a reference to this */
	dom_node_internal **slots;	/**< the slots inside, as of... */
	uint32_t n_slots, a_slots;
	uint32_t slots_gen;		/**< ... this _dom_tree_gen */
	void *data;			/**< the client's */
	void (*data_free)(void *);
};

extern bool _dom_shadow_used;
void _dom_element_drop_shadow(struct dom_element *host);

dom_exception _dom_document_fragment_create(dom_document *doc,
		dom_string *name, dom_string *value,
		dom_document_fragment **result);

void _dom_document_fragment_destroy(dom_document_fragment *frag);

#define _dom_document_fragment_initialise	_dom_node_initialise
#define _dom_document_fragment_finalise		_dom_node_finalise


/* Following comes the protected vtable */
void _dom_df_destroy(dom_node_internal *node);
dom_exception _dom_df_copy(dom_node_internal *old, dom_node_internal **copy);

#define DOM_DF_PROTECT_VTABLE \
	_dom_df_destroy, \
	_dom_df_copy

#endif
