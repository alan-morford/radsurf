/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <libcss/hint.h>
#include <libcss/select.h>

#include "stylesheet.h"
#include "select/hash.h"
#include "select/mq.h"
#include "utils/utils.h"

#undef PRINT_CHAIN_BLOOM_DETAILS

typedef struct hash_entry {
	const css_selector *sel;
	css_bloom sel_chain_bloom[CSS_BLOOM_SIZE];
	struct hash_entry *next;
	lwc_string *need_attr;	/* rightmost compound needs this attribute */
	bool need_root;		/* ... or :root */
	bool nested;		/* what is around the node may matter to an
				 * :is() or :not() in it */
	struct hash_entry *skip;	/* universal chain: first later entry
					 * with other needs */
	struct hash_entry *tail;	/* chain heads: last entry */
	bool unsorted;			/* chain heads: sort before use */
} hash_entry;

/* what the selector's rightmost compound needs of any node it matches */
static void _entry_needs(hash_entry *e)
{
	const css_selector_detail *d = &e->sel->data;

	e->need_attr = NULL;
	e->need_root = false;
	for (;;) {
		if (d->negate == 0) {
			if (d->type == CSS_SELECTOR_PSEUDO_CLASS &&
			    d->qname.name != NULL &&
			    lwc_string_length(d->qname.name) == 4 &&
			    strncasecmp(lwc_string_data(d->qname.name),
					"root", 4) == 0)
				e->need_root = true;
			else if (d->type >= CSS_SELECTOR_ATTRIBUTE &&
					d->type <=
					CSS_SELECTOR_ATTRIBUTE_SUBSTRING &&
					e->need_attr == NULL &&
					d->qname.ns == NULL)
				e->need_attr = d->qname.name;
		}
		if (d->next == 0)
			break;
		d++;
	}
}

/* can the entry's selector match the node at all? */
static bool _entry_possible(const hash_entry *e,
		const struct css_hash_selection_requirments *req)
{
	struct css_hash_selection_requirments *r =
			(struct css_hash_selection_requirments *) req;
	css_qname q;
	bool has = true;
	uint8_t i;

	if (e->need_root && !req->is_root && req->handler != NULL)
		return false;
	if (e->need_attr == NULL || req->handler == NULL)
		return true;
	for (i = 0; i < req->nacache; i++)
		if (req->acache[i].name == e->need_attr)
			return req->acache[i].has;
	q.ns = NULL;
	q.name = e->need_attr;
	if (req->handler->node_has_attribute(req->pw, req->node, &q, &has) !=
			CSS_OK)
		has = true;
	if (r->nacache < 16) {
		r->acache[r->nacache].name = e->need_attr;
		r->acache[r->nacache].has = has;
		r->nacache++;
	} else if (!has) {
		/* can't remember the dependency: don't skip */
		return true;
	}
	return has;
}

uint32_t css__nested_names[16];

/* whether s looks around the node in ways its chain bloom doesn't tell;
 * notes the names it does that with */
static bool _nested_names(const css_selector *s, bool inside)
{
	bool first = true, found = false;

	for (; s != NULL; s = s->combinator, first = false) {
		const css_selector_detail *d = &s->data;
		for (;; d++) {
			const struct css_has *h;
			switch (d->type) {
			case CSS_SELECTOR_CLASS:
			case CSS_SELECTOR_ID:
			case CSS_SELECTOR_ELEMENT:
				if (inside || (!first && d->negate != 0)) {
					lwc_hash v = 0;
					lwc_string_caseless_hash_value(
							d->qname.name, &v);
					css__nested_names[(v >> 5) & 15] |=
							1u << (v & 31);
					found = true;
				}
				break;
			case CSS_SELECTOR_IS:
			case CSS_SELECTOR_HOST:
			case CSS_SELECTOR_SLOTTED:
				for (h = d->value.has; h != NULL; h = h->next)
					found |= _nested_names(h->sel, true);
				break;
			default:	/* (:has() answers are watched) */
				break;
			}
			if (d->next == 0)
				break;
		}
	}
	return found;
}

/* the node's style depends on the names this entry wants around it */
static inline void _note_asked(const hash_entry *e,
		const struct css_hash_selection_requirments *req)
{
	if (req->asked == NULL)
		return;
	css_bloom_merge(e->sel_chain_bloom, req->asked);
	if (e->nested)
		*req->asked_nested = true;
}

typedef struct hash_t {
#define DEFAULT_SLOTS (1<<2)	/* (_hash_grow makes them more) */
	size_t n_slots;
	size_t n_used;		/* selectors in the table: it grows */

	hash_entry *slots;
} hash_t;

struct css_selector_hash {
	/* (first, side by side: all that is read for most sheets) */
	struct css_hash_names names;	/* ever inserted in the tables */
	hash_entry universal;

	hash_t elements;

	hash_t classes;

	hash_t ids;

	bool universal_skips;	/* universal chain's skip pointers valid */

	size_t hash_size;
};

static hash_entry empty_slot;

static inline lwc_string *_class_name(const css_selector *selector);
static inline lwc_string *_id_name(const css_selector *selector);
static css_error _insert_into_chain(css_selector_hash *ctx, hash_entry *head,
		const css_selector *selector);
static void _chain_sort(hash_entry *head);
static css_error _remove_from_chain(css_selector_hash *ctx, hash_entry *head,
		const css_selector *selector);

static css_error _iterate_elements(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next);
static css_error _iterate_classes(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next);
static css_error _iterate_ids(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next);
static css_error _iterate_universal(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next);




/* Get case insensitive hash value for a name.
 * All element/class/id names are known to have their insensitive ptr set. */
#define _hash_name(name) \
	lwc_string_hash_value(name->insensitive)


/* No bytecode if rule body is empty or wholly invalid --
 * Only interested in rules with bytecode */
#define RULE_HAS_BYTECODE(r) \
	(((css_rule_selector *)(r->sel->rule))->style != NULL)


/**
 * Test first selector on selector chain for having matching element name.
 *
 *   If source of rule is element or universal hash, we know the
 *   element name is a match.  If it comes from the class or id hash,
 *   we have to test for a match.
 *
 * \param selector	selector chain head to test
 * \param qname		element name to look for
 * \return true iff chain head doesn't fail to match element name
 */
static inline bool _chain_good_for_element_name(const css_selector *selector,
		const css_qname *qname, const lwc_string *uni)
{
	if (selector->data.qname.name != uni) {
		bool match;
		if (lwc_string_caseless_isequal(
				selector->data.qname.name, qname->name,
				&match) == lwc_error_ok && match == false) {
			return false;
		}
	}

	return true;
}


/**
 * Create a hash
 *
 * \param hash   Pointer to location to receive result
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__selector_hash_create(css_selector_hash **hash)
{
	css_selector_hash *h;

	if (hash == NULL)
		return CSS_BADPARM;

	h = calloc(1, sizeof(css_selector_hash));
	if (h == NULL)
		return CSS_NOMEM;

	/* Element hash */
	h->elements.slots = calloc(DEFAULT_SLOTS, sizeof(hash_entry));
	if (h->elements.slots == NULL) {
		free(h);
		return CSS_NOMEM;
	}
	h->elements.n_slots = DEFAULT_SLOTS;

	/* Class hash */
	h->classes.slots = calloc(DEFAULT_SLOTS, sizeof(hash_entry));
	if (h->classes.slots == NULL) {
		free(h->elements.slots);
		free(h);
		return CSS_NOMEM;
	}
	h->classes.n_slots = DEFAULT_SLOTS;

	/* ID hash */
	h->ids.slots = calloc(DEFAULT_SLOTS, sizeof(hash_entry));
	if (h->ids.slots == NULL) {
		free(h->classes.slots);
		free(h->elements.slots);
		free(h);
		return CSS_NOMEM;
	}
	h->ids.n_slots = DEFAULT_SLOTS;

	/* Universal chain head already initiliased by calloc of `h`. */

	h->hash_size = sizeof(css_selector_hash) +
			DEFAULT_SLOTS * sizeof(hash_entry) +
			DEFAULT_SLOTS * sizeof(hash_entry) +
			DEFAULT_SLOTS * sizeof(hash_entry);

	*hash = h;

	return CSS_OK;
}

/**
 * Destroy a hash
 *
 * \param hash  The hash to destroy
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__selector_hash_destroy(css_selector_hash *hash)
{
	hash_entry *d, *e;
	uint32_t i;

	if (hash == NULL)
		return CSS_BADPARM;

	/* Element hash */
	for (i = 0; i < hash->elements.n_slots; i++) {
		for (d = hash->elements.slots[i].next; d != NULL; d = e) {
			e = d->next;

			free(d);
		}
	}
	free(hash->elements.slots);

	/* Class hash */
	for (i = 0; i < hash->classes.n_slots; i++) {
		for (d = hash->classes.slots[i].next; d != NULL; d = e) {
			e = d->next;

			free(d);
		}
	}
	free(hash->classes.slots);

	/* ID hash */
	for (i = 0; i < hash->ids.n_slots; i++) {
		for (d = hash->ids.slots[i].next; d != NULL; d = e) {
			e = d->next;

			free(d);
		}
	}
	free(hash->ids.slots);

	/* Universal chain */
	for (d = hash->universal.next; d != NULL; d = e) {
		e = d->next;

		free(d);
	}

	free(hash);

	return CSS_OK;
}

/* the selector's key name in a table (0 elements, 1 classes, 2 ids) */
static lwc_string *_table_name(int kind, const css_selector *selector)
{
	if (kind == 2)
		return _id_name(selector);
	if (kind == 1)
		return _class_name(selector);
	return selector->data.qname.name;
}

/* A fixed 64 slots made big sheets (CNN: 7500 rules, tens of thousands of
 * class selectors) quadratic to build and slow to select with: chains of
 * hundreds of selectors walked per class lookup.  Grow the table 4x when
 * it averages more than two selectors a slot. */
static css_error _hash_grow(css_selector_hash *ctx, hash_t *t, int kind)
{
	size_t old_n = t->n_slots, new_n = old_n * 4, i;
	hash_entry *old = t->slots, *ns, *d, *e;
	css_error error = CSS_OK;

	if (new_n > (1 << 16))
		return CSS_OK;
	ns = calloc(new_n, sizeof(hash_entry));
	if (ns == NULL)
		return CSS_OK;	/* stay as we are */
	t->slots = ns;
	t->n_slots = new_n;
	ctx->hash_size += (new_n - old_n) * sizeof(hash_entry);
	for (i = 0; i < old_n; i++) {
		if (old[i].sel == NULL)
			continue;
		/* head then the rest, already in order: re-inserting keeps
		 * the specificity/rule order */
		for (d = &old[i]; d != NULL; d = d->next) {
			lwc_string *name = _table_name(kind, d->sel);
			uint32_t index = _hash_name(name) & (new_n - 1);
			if (error == CSS_OK)
				error = _insert_into_chain(ctx, &ns[index],
						d->sel);
		}
		for (d = old[i].next; d != NULL; d = e) {
			e = d->next;
			free(d);
			ctx->hash_size -= sizeof(hash_entry);
		}
	}
	free(old);
	return error;
}

static css_error _table_insert(css_selector_hash *ctx, hash_t *t, int kind,
		lwc_string *name, const css_selector *selector)
{
	css_error error;

	if (t->n_used >= t->n_slots * 2) {
		error = _hash_grow(ctx, t, kind);
		if (error != CSS_OK)
			return error;
	}
	error = _insert_into_chain(ctx,
			&t->slots[_hash_name(name) & (t->n_slots - 1)],
			selector);
	if (error == CSS_OK) {
		t->n_used++;
		css__hash_names_add(&ctx->names, kind, _hash_name(name));
	}
	return error;
}

/* exported function documented in hash.h */
void css__hash_names_add(struct css_hash_names *names, int kind,
		lwc_hash hash)
{
	uint32_t bit = 1u << (hash & 31);

	if (kind == 1)
		names->classes[(hash >> 5) & 3] |= bit;
	else if (kind == 2)
		names->id |= bit;
	else
		names->element |= bit;
}

/* exported function documented in hash.h */
bool css__selector_hash_possible(const css_selector_hash *hash,
		const struct css_hash_names *node)
{
	const struct css_hash_names *n = &hash->names;

	return hash->universal.sel != NULL ||
		((n->element & node->element) | (n->id & node->id) |
		 (n->classes[0] & node->classes[0]) |
		 (n->classes[1] & node->classes[1]) |
		 (n->classes[2] & node->classes[2]) |
		 (n->classes[3] & node->classes[3])) != 0;
}

/**
 * Insert an item into a hash
 *
 * \param hash      The hash to insert into
 * \param selector  Pointer to selector
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__selector_hash_insert(css_selector_hash *hash,
		const css_selector *selector)
{
	uint32_t index, mask;
	lwc_string *name;
	css_error error;

	if (hash == NULL || selector == NULL)
		return CSS_BADPARM;

	/* Work out which hash to insert into */
	if ((name = _id_name(selector)) != NULL) {
		/* Named ID */
		error = _table_insert(hash, &hash->ids, 2, name, selector);
	} else if ((name = _class_name(selector)) != NULL) {
		/* Named class */
		error = _table_insert(hash, &hash->classes, 1, name, selector);
	} else if (lwc_string_length(selector->data.qname.name) != 1 ||
			lwc_string_data(selector->data.qname.name)[0] != '*') {
		/* Named element */
		error = _table_insert(hash, &hash->elements, 0,
				selector->data.qname.name, selector);
	} else {
		/* Universal chain */
		error = _insert_into_chain(hash, &hash->universal, selector);
		hash->universal_skips = false;
	}

	(void) index;
	(void) mask;
	return error;
}

/**
 * Remove an item from a hash
 *
 * \param hash      The hash to remove from
 * \param selector  Pointer to selector
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__selector_hash_remove(css_selector_hash *hash,
		const css_selector *selector)
{
	uint32_t index, mask;
	lwc_string *name;
	css_error error;

	if (hash == NULL || selector == NULL)
		return CSS_BADPARM;

	/* Work out which hash to remove from */
	if ((name = _id_name(selector)) != NULL) {
		/* Named ID */
		mask = hash->ids.n_slots - 1;
		index = _hash_name(name) & mask;

		error = _remove_from_chain(hash, &hash->ids.slots[index],
				selector);
		if (error == CSS_OK && hash->ids.n_used > 0)
			hash->ids.n_used--;
	} else if ((name = _class_name(selector)) != NULL) {
		/* Named class */
		mask = hash->classes.n_slots - 1;
		index = _hash_name(name) & mask;

		error = _remove_from_chain(hash, &hash->classes.slots[index],
				selector);
		if (error == CSS_OK && hash->classes.n_used > 0)
			hash->classes.n_used--;
	} else if (lwc_string_length(selector->data.qname.name) != 1 ||
			lwc_string_data(selector->data.qname.name)[0] != '*') {
		/* Named element */
		mask = hash->elements.n_slots - 1;
		index = _hash_name(selector->data.qname.name) & mask;

		error = _remove_from_chain(hash, &hash->elements.slots[index],
				selector);
		if (error == CSS_OK && hash->elements.n_used > 0)
			hash->elements.n_used--;
	} else {
		/* Universal chain */
		error = _remove_from_chain(hash, &hash->universal, selector);
		hash->universal_skips = false;
	}

	return error;
}

/**
 * Find the first selector that matches name
 *
 * \param hash      Hash to search
 * \param qname     Qualified name to match
 * \param iterator  Pointer to location to receive iterator function
 * \param matched   Pointer to location to receive selector
 * \return CSS_OK on success, appropriate error otherwise
 *
 * If nothing matches, CSS_OK will be returned and **matched == NULL
 */
css_error css__selector_hash_find(css_selector_hash *hash,
		const struct css_hash_selection_requirments *req,
		css_selector_hash_iterator *iterator,
		const css_selector ***matched)
{
	uint32_t index, mask;
	lwc_hash name_hash;
	hash_entry *head;

	if (hash == NULL || req == NULL || iterator == NULL || matched == NULL)
		return CSS_BADPARM;

	/* Find index */
	mask = hash->elements.n_slots - 1;

	if (lwc_string_caseless_hash_value(req->qname.name,
			&name_hash) != lwc_error_ok) {
		return CSS_NOMEM;
	}
	index = name_hash & mask;

	head = &hash->elements.slots[index];
	_chain_sort(head);

	if (head->sel != NULL) {
		/* Search through chain for first match */
		while (head != NULL) {
			lwc_error lerror;
			bool match = false;

			lerror = lwc_string_isequal(
					req->qname.name->insensitive,
					head->sel->data.qname.name->insensitive,
					&match);
			if (lerror != lwc_error_ok)
				return css_error_from_lwc_error(lerror);

			if (match && RULE_HAS_BYTECODE(head)) {
				_note_asked(head, req);
				if (css_bloom_in_bloom(
						head->sel_chain_bloom,
						req->node_bloom) &&
				    mq_rule_good_for_media(head->sel->rule,
						req->unit_ctx, req->media,
						req->str)) {
					/* Found a match */
					break;
				}
			}

			head = head->next;
		}

		if (head == NULL)
			head = &empty_slot;
	}

	(*iterator) = _iterate_elements;
	(*matched) = (const css_selector **) head;

	return CSS_OK;
}

/**
 * Find the first selector that has a class that matches name
 *
 * \param hash      Hash to search
 * \param name      Name to match
 * \param iterator  Pointer to location to receive iterator function
 * \param matched   Pointer to location to receive selector
 * \return CSS_OK on success, appropriate error otherwise
 *
 * If nothing matches, CSS_OK will be returned and **matched == NULL
 */
css_error css__selector_hash_find_by_class(css_selector_hash *hash,
		const struct css_hash_selection_requirments *req,
		css_selector_hash_iterator *iterator,
		const css_selector ***matched)
{
	uint32_t index, mask;
	lwc_hash class_hash;
	hash_entry *head;

	if (hash == NULL || req == NULL || req->class == NULL ||
			iterator == NULL || matched == NULL)
		return CSS_BADPARM;

	/* Find index */
	mask = hash->classes.n_slots - 1;

	if (lwc_string_caseless_hash_value(req->class,
			&class_hash) != lwc_error_ok) {
		return CSS_NOMEM;
	}
	index = class_hash & mask;

	head = &hash->classes.slots[index];
	_chain_sort(head);

	if (head->sel != NULL) {
		/* Search through chain for first match */
		while (head != NULL) {
			lwc_error lerror;
			lwc_string *n;
			bool match = false;

			n = _class_name(head->sel);
			if (n != NULL) {
				lerror = lwc_string_isequal(
						req->class->insensitive,
						n->insensitive, &match);
				if (lerror != lwc_error_ok)
					return css_error_from_lwc_error(lerror);

				if (match && RULE_HAS_BYTECODE(head)) {
					_note_asked(head, req);
					if (css_bloom_in_bloom(
							head->sel_chain_bloom,
							req->node_bloom) &&
					    _chain_good_for_element_name(
							head->sel,
							&(req->qname),
							req->str->universal) &&
					    mq_rule_good_for_media(
							head->sel->rule,
							req->unit_ctx,
							req->media,
							req->str)) {
						/* Found a match */
						break;
					}
				}
			}

			head = head->next;
		}

		if (head == NULL)
			head = &empty_slot;
	}

	(*iterator) = _iterate_classes;
	(*matched) = (const css_selector **) head;

	return CSS_OK;
}

/**
 * Find the first selector that has an ID that matches name
 *
 * \param hash      Hash to search
 * \param name      Name to match
 * \param iterator  Pointer to location to receive iterator function
 * \param matched   Pointer to location to receive selector
 * \return CSS_OK on success, appropriate error otherwise
 *
 * If nothing matches, CSS_OK will be returned and **matched == NULL
 */
css_error css__selector_hash_find_by_id(css_selector_hash *hash,
		const struct css_hash_selection_requirments *req,
		css_selector_hash_iterator *iterator,
		const css_selector ***matched)
{
	uint32_t index, mask;
	lwc_hash id_hash;
	hash_entry *head;

	if (hash == NULL || req == NULL || req->id == NULL ||
			iterator == NULL || matched == NULL)
		return CSS_BADPARM;

	/* Find index */
	mask = hash->ids.n_slots - 1;

	if (lwc_string_caseless_hash_value(req->id,
			&id_hash) != lwc_error_ok) {
		return CSS_NOMEM;
	}
	index = id_hash & mask;

	head = &hash->ids.slots[index];
	_chain_sort(head);

	if (head->sel != NULL) {
		/* Search through chain for first match */
		while (head != NULL) {
			lwc_error lerror;
			lwc_string *n;
			bool match = false;

			n = _id_name(head->sel);
			if (n != NULL) {
				lerror = lwc_string_isequal(
						req->id->insensitive,
						n->insensitive, &match);
				if (lerror != lwc_error_ok)
					return css_error_from_lwc_error(lerror);

				if (match && RULE_HAS_BYTECODE(head)) {
					_note_asked(head, req);
					if (css_bloom_in_bloom(
							head->sel_chain_bloom,
							req->node_bloom) &&
					    _chain_good_for_element_name(
							head->sel,
							&req->qname,
							req->str->universal) &&
					    mq_rule_good_for_media(
							head->sel->rule,
							req->unit_ctx,
							req->media,
							req->str)) {
						/* Found a match */
						break;
					}
				}
			}

			head = head->next;
		}

		if (head == NULL)
			head = &empty_slot;
	}

	(*iterator) = _iterate_ids;
	(*matched) = (const css_selector **) head;

	return CSS_OK;
}

/**
 * Find the first universal selector
 *
 * \param hash      Hash to search
 * \param iterator  Pointer to location to receive iterator function
 * \param matched   Pointer to location to receive selector
 * \return CSS_OK on success, appropriate error otherwise
 *
 * If nothing matches, CSS_OK will be returned and **matched == NULL
 */
/* Link each universal entry to the first later one whose needs differ: a
 * node that cannot meet an entry's needs cannot meet the rest of its run */
static void _universal_skips(css_selector_hash *hash)
{
	hash_entry *e, *run = NULL;

	if (hash->universal.sel == NULL)
		return;
	for (e = &hash->universal; e != NULL; e = e->next) {
		if (run != NULL && (e->need_attr != run->need_attr ||
				e->need_root != run->need_root)) {
			for (; run != e; run = run->next)
				run->skip = e;
		}
		if (run == NULL)
			run = e;
	}
	for (; run != NULL; run = run->next)
		run->skip = NULL;
	hash->universal_skips = true;
}

/* first entry from head on that may match the node, or NULL */
static const hash_entry *_universal_from(const hash_entry *head,
		const struct css_hash_selection_requirments *req)
{
	while (head != NULL) {
		if (!_entry_possible(head, req)) {
			head = head->skip;
			continue;
		}
		_note_asked(head, req);
		if (css_bloom_in_bloom(head->sel_chain_bloom,
				req->node_bloom) &&
		    RULE_HAS_BYTECODE(head) &&
		    mq_rule_good_for_media(head->sel->rule,
				req->unit_ctx, req->media, req->str))
			break;
		head = head->next;
	}
	return head;
}

css_error css__selector_hash_find_universal(css_selector_hash *hash,
		const struct css_hash_selection_requirments *req,
		css_selector_hash_iterator *iterator,
		const css_selector ***matched)
{
	hash_entry *head;

	if (hash == NULL || req == NULL || iterator == NULL || matched == NULL)
		return CSS_BADPARM;

	head = &hash->universal;
	if (head->unsorted) {
		_chain_sort(head);
		hash->universal_skips = false;
	}

	if (head->sel != NULL) {
		if (!hash->universal_skips)
			_universal_skips(hash);
		head = (hash_entry *) _universal_from(head, req);
		if (head == NULL)
			head = &empty_slot;
	}

	(*iterator) = _iterate_universal;
	(*matched) = (const css_selector **) head;

	return CSS_OK;
}

/**
 * Determine the memory-resident size of a hash
 *
 * \param hash  Hash to consider
 * \param size  Pointer to location to receive byte count
 * \return CSS_OK on success.
 *
 * \note The returned size will represent the size of the hash datastructures,
 *       and will not include the size of the data stored in the hash.
 */
css_error css__selector_hash_size(css_selector_hash *hash, size_t *size)
{
	if (hash == NULL || size == NULL)
		return CSS_BADPARM;

	*size = hash->hash_size;

	return CSS_OK;
}

/******************************************************************************
 * Private functions                                                          *
 ******************************************************************************/

/**
 * Retrieve the first class name in a selector, or NULL if none
 *
 * \param selector  Selector to consider
 * \return Pointer to class name, or NULL if none
 */
lwc_string *_class_name(const css_selector *selector)
{
	const css_selector_detail *detail = &selector->data;
	lwc_string *name = NULL;

	do {
		/* Ignore :not(.class) */
		if (detail->type == CSS_SELECTOR_CLASS && detail->negate == 0) {
			name = detail->qname.name;
			break;
		}

		if (detail->next)
			detail++;
		else
			detail = NULL;
	} while (detail != NULL);

	return name;
}

/**
 * Retrieve the first ID name in a selector, or NULL if none
 *
 * \param selector  Selector to consider
 * \return Pointer to ID name, or NULL if none
 */
lwc_string *_id_name(const css_selector *selector)
{
	const css_selector_detail *detail = &selector->data;
	lwc_string *name = NULL;

	do {
		/* Ignore :not(#id) */
		if (detail->type == CSS_SELECTOR_ID && detail->negate == 0) {
			name = detail->qname.name;
			break;
		}

		if (detail->next)
			detail++;
		else
			detail = NULL;
	} while (detail != NULL);

	return name;
}


/**
 * Add a selector detail to the bloom filter, if the detail is relevant.
 *
 * \param d		Selector detail to consider and add if relevant
 * \param bloom		Bloom filter to add to.
 */
static inline void _chain_bloom_add_detail(
		const css_selector_detail *d,
		css_bloom bloom[CSS_BLOOM_SIZE])
{
	lwc_string *add; /* String to add to bloom */

	switch (d->type) {
	case CSS_SELECTOR_ELEMENT:
		/* Don't add universal element selector to bloom */
		if (lwc_string_length(d->qname.name) == 1 &&
				lwc_string_data(d->qname.name)[0] == '*') {
			return;
		}
		/* Fall through */
	case CSS_SELECTOR_CLASS:
	case CSS_SELECTOR_ID:
		/* Element, Id and Class names always have the insensitive
		 * string set at css_selector_detail creation time. */
		add = d->qname.name->insensitive;

		if (add != NULL) {
			css_bloom_add_hash(bloom, lwc_string_hash_value(add));
		}
		break;

	default:
		break;
	}

	return;
}


/**
 * Generate a selector chain's bloom filter
 *
 * \param s		Selector at head of selector chain
 * \param bloom		Bloom filter to generate.
 */
static void _chain_bloom_generate(const css_selector *s,
		css_bloom bloom[CSS_BLOOM_SIZE])
{
	css_bloom_init(bloom);

	/* Work back through selector chain... */
	do {
		/* ...looking for Ancestor/Parent combinators */
		if (s->data.comb == CSS_COMBINATOR_ANCESTOR ||
				 s->data.comb == CSS_COMBINATOR_PARENT) {
			const css_selector_detail *d = &s->combinator->data;
			do {
				if (d->negate == 0) {
					_chain_bloom_add_detail(d, bloom);
				}
			} while ((d++)->next != 0);
		}

		s = s->combinator;
	} while (s != NULL);
}

#ifdef PRINT_CHAIN_BLOOM_DETAILS
/* Count bits set in uint32_t */
static int bits_set(uint32_t n) {
	n = n - ((n >> 1) & 0x55555555);
	n = (n & 0x33333333) + ((n >> 2) & 0x33333333);
	n = (n + (n >> 4)) & 0x0f0f0f0f;
	n = n + (n >> 8);
	n = n + (n >> 16);
	return n & 0x0000003f;
}

/* Selector chain bloom instrumentation ouput display. */
static void print_chain_bloom_details(css_bloom bloom[CSS_BLOOM_SIZE])
{
	printf("Chain bloom:\t");
	int total = 0, i;
	int set[CSS_BLOOM_SIZE];
	for (i = 0; i < CSS_BLOOM_SIZE; i++) {
		set[i] = bits_set(bloom[i]);
		total += set[i];
	}
	printf("bits set:");
	for (i = 0; i < CSS_BLOOM_SIZE; i++) {
		printf(" %2i", set[i]);
	}
	printf(" (total:%4i of %i)   saturation: %3i%%\n", total,
			(32 * CSS_BLOOM_SIZE),
			(100 * total) / (32 * CSS_BLOOM_SIZE));
}
#endif

/**
 * Insert a selector into a hash chain
 *
 * \param ctx       Selector hash
 * \param head      Head of chain to insert into
 * \param selector  Selector to insert
 * \return CSS_OK    on success,
 *         CSS_NOMEM on memory exhaustion.
 */
css_error _insert_into_chain(css_selector_hash *ctx, hash_entry *head,
		const css_selector *selector)
{
	if (head->sel == NULL) {
		head->sel = selector;
		head->next = NULL;
		head->tail = head;
		head->unsorted = false;
		_chain_bloom_generate(selector, head->sel_chain_bloom);
		_entry_needs(head);
		head->nested = _nested_names(selector, false);
	} else {
		/* append; the chain is sorted (ascending specificity, then
		 * rule index) when it is first searched.  Sorted insertion
		 * walked the chain: quadratic for big sheets */
		hash_entry *t = head->tail;
		hash_entry *entry = malloc(sizeof(hash_entry));
		if (entry == NULL)
			return CSS_NOMEM;

		if (t == NULL)
			for (t = head; t->next != NULL; t = t->next)
				;
		if (t->sel->specificity > selector->specificity ||
				(t->sel->specificity == selector->specificity &&
				 t->sel->rule->index > selector->rule->index))
			head->unsorted = true;
		entry->next = NULL;
		entry->skip = NULL;
		entry->tail = NULL;
		entry->unsorted = false;
		t->next = entry;
		head->tail = entry;
		entry->sel = selector;
		_chain_bloom_generate(selector, entry->sel_chain_bloom);
		_entry_needs(entry);
		entry->nested = _nested_names(selector, false);

		ctx->hash_size += sizeof(hash_entry);
	}

	return CSS_OK;
}

struct chain_item {
	const css_selector *sel;
	css_bloom bloom[CSS_BLOOM_SIZE];
	lwc_string *need_attr;
	bool need_root;
	bool nested;
	uint32_t pos;
};

static int _chain_item_cmp(const void *a, const void *b)
{
	const struct chain_item *x = a, *y = b;
	if (x->sel->specificity != y->sel->specificity)
		return x->sel->specificity < y->sel->specificity ? -1 : 1;
	if (x->sel->rule->index != y->sel->rule->index)
		return x->sel->rule->index < y->sel->rule->index ? -1 : 1;
	return x->pos < y->pos ? -1 : (x->pos > y->pos);
}

/* sort a chain appended to out of order (stable, by moving the payloads:
 * the head entry lives in the slot array) */
static void _chain_sort(hash_entry *head)
{
	struct chain_item *v;
	hash_entry *e;
	uint32_t n = 0, i;

	if (!head->unsorted || head->sel == NULL)
		return;
	for (e = head; e != NULL; e = e->next)
		n++;
	v = malloc(n * sizeof(*v));
	if (v == NULL)
		return;	/* unsorted: a cascade order glitch at worst */
	for (e = head, i = 0; e != NULL; e = e->next, i++) {
		v[i].sel = e->sel;
		memcpy(v[i].bloom, e->sel_chain_bloom, sizeof(v[i].bloom));
		v[i].need_attr = e->need_attr;
		v[i].need_root = e->need_root;
		v[i].nested = e->nested;
		v[i].pos = i;
	}
	qsort(v, n, sizeof(*v), _chain_item_cmp);
	for (e = head, i = 0; e != NULL; e = e->next, i++) {
		e->sel = v[i].sel;
		memcpy(e->sel_chain_bloom, v[i].bloom, sizeof(v[i].bloom));
		e->need_attr = v[i].need_attr;
		e->need_root = v[i].need_root;
		e->nested = v[i].nested;
	}
	free(v);
	head->unsorted = false;
}

/**
 * Remove a selector from a hash chain
 *
 * \param ctx       Selector hash
 * \param head      Head of chain to remove from
 * \param selector  Selector to remove
 * \return CSS_OK       on success,
 *         CSS_INVALID  if selector not found in chain.
 */
css_error _remove_from_chain(css_selector_hash *ctx, hash_entry *head,
		const css_selector *selector)
{
	hash_entry *search = head, *prev = NULL;

	if (head->sel == NULL)
		return CSS_INVALID;

	do {
		if (search->sel == selector)
			break;

		prev = search;
		search = search->next;
	} while (search != NULL);

	if (search == NULL)
		return CSS_INVALID;

	if (prev == NULL) {
		if (search->next != NULL) {
			/* all of it: its bloom and needs, too (upstream
			 * kept those of the removed selector) */
			hash_entry *second = head->next;
			bool unsorted = head->unsorted;

			*head = *second;
			head->unsorted = unsorted;
			free(second);
			ctx->hash_size -= sizeof(hash_entry);
		} else {
			head->sel = NULL;
			head->next = NULL;
		}
	} else {
		prev->next = search->next;

		free(search);

		ctx->hash_size -= sizeof(hash_entry);
	}

	/* the tail may have gone */
	if (head->sel != NULL) {
		hash_entry *t = head;
		while (t->next != NULL)
			t = t->next;
		head->tail = t;
	} else {
		head->tail = NULL;
	}

	return CSS_OK;
}

/**
 * Find the next selector that matches
 *
 * \param current  Current item
 * \param next     Pointer to location to receive next item
 * \return CSS_OK on success, appropriate error otherwise
 *
 * If nothing further matches, CSS_OK will be returned and **next == NULL
 */
css_error _iterate_elements(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next)
{
	const hash_entry *head = (const hash_entry *) current;
	bool match = false;
	lwc_error lerror = lwc_error_ok;
	lwc_string *name;

	name = req->qname.name;
	head = head->next;

	if (head != NULL && head->sel != NULL) {
		/* Search through chain for first match */
		while (head != NULL) {
			lerror = lwc_string_caseless_isequal(name,
					head->sel->data.qname.name, &match);
			if (lerror != lwc_error_ok)
				return css_error_from_lwc_error(lerror);

			if (match && RULE_HAS_BYTECODE(head)) {
				_note_asked(head, req);
				if (css_bloom_in_bloom(
						head->sel_chain_bloom,
						req->node_bloom) &&
				    mq_rule_good_for_media(head->sel->rule,
						req->unit_ctx, req->media,
						req->str)) {
					/* Found a match */
					break;
				}
			}
			head = head->next;
		}
	}

	if (head == NULL)
		head = &empty_slot;

	(*next) = (const css_selector **) head;

	return CSS_OK;
}

/**
 * Find the next selector that matches
 *
 * \param current  Current item
 * \param next     Pointer to location to receive next item
 * \return CSS_OK on success, appropriate error otherwise
 *
 * If nothing further matches, CSS_OK will be returned and **next == NULL
 */
css_error _iterate_classes(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next)
{
	const hash_entry *head = (const hash_entry *) current;
	bool match = false;
	lwc_error lerror = lwc_error_ok;
	lwc_string *name, *ref;

	ref = req->class;
	head = head->next;

	if (head != NULL && head->sel != NULL) {
		/* Search through chain for first match */
		while (head != NULL) {
			name = _class_name(head->sel);

			if (name != NULL) {
				lerror = lwc_string_caseless_isequal(
						ref, name, &match);
				if (lerror != lwc_error_ok)
					return css_error_from_lwc_error(lerror);

				if (match && RULE_HAS_BYTECODE(head)) {
					_note_asked(head, req);
					if (css_bloom_in_bloom(
							head->sel_chain_bloom,
							req->node_bloom) &&
					    _chain_good_for_element_name(
							head->sel,
							&(req->qname),
							req->str->universal) &&
					    mq_rule_good_for_media(
							head->sel->rule,
							req->unit_ctx,
							req->media,
							req->str)) {
						/* Found a match */
						break;
					}
				}
			}
			head = head->next;
		}
	}

	if (head == NULL)
		head = &empty_slot;

	(*next) = (const css_selector **) head;

	return CSS_OK;
}

/**
 * Find the next selector that matches
 *
 * \param current  Current item
 * \param next     Pointer to location to receive next item
 * \return CSS_OK on success, appropriate error otherwise
 *
 * If nothing further matches, CSS_OK will be returned and **next == NULL
 */
css_error _iterate_ids(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next)
{
	const hash_entry *head = (const hash_entry *) current;
	bool match = false;
	lwc_error lerror = lwc_error_ok;
	lwc_string *name, *ref;

	ref = req->id;
	head = head->next;

	if (head != NULL && head->sel != NULL) {
		/* Search through chain for first match */
		while (head != NULL) {
			name = _id_name(head->sel);

			if (name != NULL) {
				lerror = lwc_string_caseless_isequal(
						ref, name, &match);
				if (lerror != lwc_error_ok)
					return css_error_from_lwc_error(lerror);

				if (match && RULE_HAS_BYTECODE(head)) {
					_note_asked(head, req);
					if (css_bloom_in_bloom(
							head->sel_chain_bloom,
							req->node_bloom) &&
					    _chain_good_for_element_name(
							head->sel,
							&req->qname,
							req->str->universal) &&
					    mq_rule_good_for_media(
							head->sel->rule,
							req->unit_ctx,
							req->media,
							req->str)) {
						/* Found a match */
						break;
					}
				}
			}
			head = head->next;
		}
	}

	if (head == NULL)
		head = &empty_slot;

	(*next) = (const css_selector **) head;

	return CSS_OK;
}

/**
 * Find the next selector that matches
 *
 * \param current  Current item
 * \param next     Pointer to location to receive next item
 * \return CSS_OK on success, appropriate error otherwise
 *
 * If nothing further matches, CSS_OK will be returned and **next == NULL
 */
css_error _iterate_universal(
		const struct css_hash_selection_requirments *req,
		const css_selector **current,
		const css_selector ***next)
{
	const hash_entry *head = (const hash_entry *) current;
	head = head->next;

	if (head != NULL && head->sel != NULL)
		head = _universal_from(head, req);

	if (head == NULL)
		head = &empty_slot;

	(*next) = (const css_selector **) head;

	return CSS_OK;
}

