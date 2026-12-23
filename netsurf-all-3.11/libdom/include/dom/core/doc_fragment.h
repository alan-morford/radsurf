/*
 * This file is part of libdom.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 */

#ifndef dom_core_documentfragment_h_
#define dom_core_documentfragment_h_

#include <stdbool.h>

#include <dom/core/exceptions.h>

struct dom_node;
struct dom_element;

typedef struct dom_document_fragment dom_document_fragment;

/* Shadow trees.  The nodes returned here are NOT referenced. */

/** Make root the shadow root of host, which will hold a reference to it */
dom_exception dom_element_attach_shadow(struct dom_element *host,
		dom_document_fragment *root);

/** Has there been any shadow tree yet, in any document? */
bool dom_shadow_used(void);

/** The shadow root of an element, or NULL */
dom_document_fragment *dom_node_shadow_root(void *node);

/** The host, if node is a shadow root, or NULL */
struct dom_node *dom_node_shadow_host(void *node);

/** The shadow root of the tree node is in, or NULL */
dom_document_fragment *dom_node_containing_shadow(void *node);

/** Where the client can keep its data about a shadow root; handler is given
 * what is there (unless NULL) when the root is destroyed */
void **dom_shadow_root_data(dom_document_fragment *root,
		void (*handler)(void *));

/** The slot a host's child is assigned to, or NULL */
struct dom_node *dom_node_assigned_slot(void *node);

/** The next node assigned to slot after one of them, or the first (NULL) */
struct dom_node *dom_slot_next_assigned(void *slot, void *after);

/** Around the flat tree: with shadow trees in their hosts, and assigned
 * nodes in their slots.  The parent of a node that is not in it is NULL. */
struct dom_node *dom_node_flat_first_child(void *node);
struct dom_node *dom_node_flat_next_sibling(void *node);
struct dom_node *dom_node_flat_parent(void *node);

/** The parent, or the host for a shadow root */
struct dom_node *dom_node_composed_parent(void *node);

#endif
