/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#ifndef css_select_hash_h_
#define css_select_hash_h_

#include <libwapcaplet/libwapcaplet.h>

#include <libcss/unit.h>
#include <libcss/errors.h>
#include <libcss/functypes.h>

#include "select/bloom.h"
#include "select/strings.h"

/* Ugh. We need this to avoid circular includes. Happy! */
struct css_selector;

typedef struct css_selector_hash css_selector_hash;

struct css_hash_selection_requirments {
	css_qname qname;		/* Element name, or universal "*" */
	lwc_string *class;		/* Name of class, or NULL */
	lwc_string *id;			/* Name of id, or NULL */
	const css_select_strings *str;  /* Selection strings */
	const css_media *media;		/* Media spec we're selecting for */
	const css_unit_ctx *unit_ctx;	/* Document unit conversion context. */
	const css_bloom *node_bloom;	/* Node's bloom filter */

	/* for skipping universal selectors that need the root element or
	 * an attribute the node lacks (see hash.c _entry_possible) */
	void *node;
	const struct css_select_handler *handler;
	void *pw;
	uint32_t *asked;		/* collects the names that rules for
					 * the node want around it */
	bool *asked_nested;		/* some are in :is() or :not() */
	bool is_root;
	uint8_t nacache;
	struct {
		lwc_string *name;
		bool has;
	} acache[16];
};

/* the names in :is() and :not(), of all sheets (hashes, blurred) */
extern uint32_t css__nested_names[16];

typedef css_error (*css_selector_hash_iterator)(
		const struct css_hash_selection_requirments *req,
		const struct css_selector **current,
		const struct css_selector ***next);

css_error css__selector_hash_create(css_selector_hash **hash);
css_error css__selector_hash_destroy(css_selector_hash *hash);

css_error css__selector_hash_insert(css_selector_hash *hash,
		const struct css_selector *selector);
css_error css__selector_hash_remove(css_selector_hash *hash,
		const struct css_selector *selector);

/* The names of a node, as bits.  Pages made of components have hundreds of
 * sheets of a rule or two (lg.com: 1200): one look at the names its rules
 * end in tells that a sheet has nothing for the node. */
struct css_hash_names {
	uint32_t element;
	uint32_t id;
	uint32_t classes[4];
};
/** add a name to such a set (kind: 0 element, 1 class, 2 id) */
void css__hash_names_add(struct css_hash_names *names, int kind,
		lwc_hash hash);
/** may a rule of the sheet match a node with these names? */
bool css__selector_hash_possible(const css_selector_hash *hash,
		const struct css_hash_names *node);

css_error css__selector_hash_find(css_selector_hash *hash,
		const struct css_hash_selection_requirments *req,
		css_selector_hash_iterator *iterator,
		const struct css_selector ***matched);
css_error css__selector_hash_find_by_class(css_selector_hash *hash,
		const struct css_hash_selection_requirments *req,
		css_selector_hash_iterator *iterator,
		const struct css_selector ***matched);
css_error css__selector_hash_find_by_id(css_selector_hash *hash,
		const struct css_hash_selection_requirments *req,
		css_selector_hash_iterator *iterator,
		const struct css_selector ***matched);
css_error css__selector_hash_find_universal(css_selector_hash *hash,
		const struct css_hash_selection_requirments *req,
		css_selector_hash_iterator *iterator,
		const struct css_selector ***matched);

css_error css__selector_hash_size(css_selector_hash *hash, size_t *size);

#endif

