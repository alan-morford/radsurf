/*
 * This file is part of libdom.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 *
 * Shadow trees: a document fragment held by its host element, and the
 * flat tree, in which slots contain the host's children assigned to them.
 */

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <dom/core/node.h>
#include <dom/core/doc_fragment.h>

#include "core/doc_fragment.h"
#include "core/element.h"
#include "core/node.h"
#include "utils/utils.h"

/* has any shadow tree been made?  Until then everything here is cheap */
bool _dom_shadow_used;

#define N(x) ((dom_node_internal *) (x))

/* exported function documented in dom/core/doc_fragment.h */
dom_exception dom_element_attach_shadow(struct dom_element *host,
		dom_document_fragment *root)
{
	if (N(host)->type != DOM_ELEMENT_NODE || host->shadow != NULL ||
	    root->host != NULL || N(root)->type != DOM_DOCUMENT_FRAGMENT_NODE)
		return DOM_NOT_SUPPORTED_ERR;
	host->shadow = (dom_document_fragment *) dom_node_ref(root);
	root->host = host;
	_dom_shadow_used = true;
	_dom_tree_changed();
	return DOM_NO_ERR;
}

/* the host is going */
void _dom_element_drop_shadow(struct dom_element *host)
{
	dom_document_fragment *root = host->shadow;

	if (root == NULL)
		return;
	host->shadow = NULL;
	root->host = NULL;
	_dom_tree_changed();
	dom_node_unref(root);
}

/* exported function documented in dom/core/doc_fragment.h */
bool dom_shadow_used(void)
{
	return _dom_shadow_used;
}

/* exported function documented in dom/core/doc_fragment.h */
dom_document_fragment *dom_node_shadow_root(void *node)
{
	if (node == NULL || N(node)->type != DOM_ELEMENT_NODE)
		return NULL;
	return ((struct dom_element *) node)->shadow;
}

/* exported function documented in dom/core/doc_fragment.h */
struct dom_node *dom_node_shadow_host(void *node)
{
	if (node == NULL || N(node)->type != DOM_DOCUMENT_FRAGMENT_NODE)
		return NULL;
	return (struct dom_node *) ((dom_document_fragment *) node)->host;
}

/* exported function documented in dom/core/doc_fragment.h */
void **dom_shadow_root_data(dom_document_fragment *root,
		void (*handler)(void *))
{
	root->data_free = handler;
	return &root->data;
}

/* exported function documented in dom/core/doc_fragment.h */
dom_document_fragment *dom_node_containing_shadow(void *node)
{
	dom_node_internal *n = node;

	if (!_dom_shadow_used || n == NULL)
		return NULL;
	while (n->parent != NULL)
		n = n->parent;
	if (n->type != DOM_DOCUMENT_FRAGMENT_NODE ||
	    ((dom_document_fragment *) n)->host == NULL)
		return NULL;
	return (dom_document_fragment *) n;
}

static bool is_slot(const dom_node_internal *n)
{
	return n->type == DOM_ELEMENT_NODE && n->name != NULL &&
		dom_string_byte_length(n->name) == 4 &&
		strncasecmp(dom_string_data(n->name), "slot", 4) == 0;
}

/* value of the attribute, referenced; NULL if missing or empty */
static dom_string *slot_name(dom_node_internal *n, const char *attr)
{
	static dom_string *s_name, *s_slot;
	dom_string *a, *v = NULL;

	if (n->type != DOM_ELEMENT_NODE)
		return NULL;
	if (s_name == NULL && dom_string_create_interned(
			(const uint8_t *) "name", 4, &s_name) != DOM_NO_ERR)
		return NULL;
	if (s_slot == NULL && dom_string_create_interned(
			(const uint8_t *) "slot", 4, &s_slot) != DOM_NO_ERR)
		return NULL;
	a = attr[0] == 'n' ? s_name : s_slot;
	if (dom_element_get_attribute((dom_element *) n, a, &v) != DOM_NO_ERR)
		return NULL;
	if (v != NULL && dom_string_byte_length(v) == 0) {
		dom_string_unref(v);
		v = NULL;
	}
	return v;
}

/* list the slots of a shadow tree, in tree order */
static void find_slots(dom_document_fragment *root)
{
	dom_node_internal *top = N(root), *n = top->first_child;

	if (root->slots_gen == _dom_tree_gen)
		return;
	root->n_slots = 0;
	while (n != NULL) {
		if (is_slot(n)) {
			if (root->n_slots == root->a_slots) {
				uint32_t a = root->a_slots * 2 + 4;
				dom_node_internal **s = realloc(root->slots,
						a * sizeof(*s));
				if (s == NULL)
					return;
				root->slots = s;
				root->a_slots = a;
			}
			root->slots[root->n_slots++] = n;
		}
		if (n->first_child != NULL) {
			n = n->first_child;
			continue;
		}
		while (n != top && n->next == NULL) {
			if (n->parent == NULL)
				return;	/* not a whole tree */
			n = n->parent;
		}
		n = n == top ? NULL : n->next;
	}
	root->slots_gen = _dom_tree_gen;
}

/* exported function documented in dom/core/doc_fragment.h */
struct dom_node *dom_node_assigned_slot(void *node)
{
	dom_node_internal *n = node, *found = NULL;
	dom_document_fragment *root;
	dom_string *want;
	uint32_t i;

	if (!_dom_shadow_used || n == NULL || n->parent == NULL ||
	    (n->type != DOM_ELEMENT_NODE && n->type != DOM_TEXT_NODE &&
	     n->type != DOM_CDATA_SECTION_NODE))
		return NULL;
	root = dom_node_shadow_root(n->parent);
	if (root == NULL)
		return NULL;
	find_slots(root);
	if (root->n_slots == 0)
		return NULL;
	want = slot_name(n, "slot");
	for (i = 0; i < root->n_slots && found == NULL; i++) {
		dom_string *name = slot_name(root->slots[i], "name");
		if (want == NULL ? name == NULL :
		    name != NULL && dom_string_isequal(name, want))
			found = root->slots[i];
		if (name != NULL)
			dom_string_unref(name);
	}
	if (want != NULL)
		dom_string_unref(want);
	return (struct dom_node *) found;
}

/* exported function documented in dom/core/doc_fragment.h */
struct dom_node *dom_slot_next_assigned(void *slot, void *after)
{
	dom_document_fragment *root;
	dom_node_internal *n;

	if (after != NULL) {
		n = N(after)->next;
	} else {
		if (!_dom_shadow_used || slot == NULL || !is_slot(slot))
			return NULL;
		root = dom_node_containing_shadow(slot);
		if (root == NULL)
			return NULL;
		n = N(root->host)->first_child;
	}
	for (; n != NULL; n = n->next)
		if (dom_node_assigned_slot(n) == slot)
			return (struct dom_node *) n;
	return NULL;
}

/* exported function documented in dom/core/doc_fragment.h */
struct dom_node *dom_node_flat_first_child(void *node)
{
	dom_node_internal *n = node;

	if (_dom_shadow_used) {
		dom_document_fragment *root = dom_node_shadow_root(n);
		if (root != NULL)
			return (struct dom_node *) N(root)->first_child;
		if (is_slot(n)) {
			struct dom_node *a = dom_slot_next_assigned(n, NULL);
			if (a != NULL)
				return a;
		}
	}
	return (struct dom_node *) n->first_child;
}

/* exported function documented in dom/core/doc_fragment.h */
struct dom_node *dom_node_flat_next_sibling(void *node)
{
	dom_node_internal *n = node;

	if (_dom_shadow_used && n->parent != NULL &&
	    dom_node_shadow_root(n->parent) != NULL) {
		struct dom_node *slot = dom_node_assigned_slot(n);
		return slot == NULL ? NULL : dom_slot_next_assigned(slot, n);
	}
	return (struct dom_node *) n->next;
}

/* exported function documented in dom/core/doc_fragment.h */
struct dom_node *dom_node_flat_parent(void *node)
{
	dom_node_internal *p = N(node)->parent;

	if (_dom_shadow_used && p != NULL) {
		if (p->type == DOM_DOCUMENT_FRAGMENT_NODE)
			return dom_node_shadow_host(p);
		if (dom_node_shadow_root(p) != NULL)
			return dom_node_assigned_slot(node);
	}
	return (struct dom_node *) p;
}

/* exported function documented in dom/core/doc_fragment.h */
struct dom_node *dom_node_composed_parent(void *node)
{
	dom_node_internal *n = node;

	if (n->parent == NULL)
		return dom_node_shadow_host(n);
	return (struct dom_node *) n->parent;
}
