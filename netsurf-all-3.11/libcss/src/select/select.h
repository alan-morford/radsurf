/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#ifndef css_select_select_h_
#define css_select_select_h_

#include <stdbool.h>
#include <stdint.h>

#include <libcss/select.h>

#include "stylesheet.h"

/**
 * Item in the reject cache (only class and id types are valid)
 */
typedef struct reject_item {
	lwc_string *value;
	css_selector_type type;
} reject_item;

typedef struct prop_state {
	uint32_t specificity;                 /* Specificity of property in result */
	unsigned int    layer            : 12, /* Cascade layer key (see select.c) */
	                set              : 1, /* Whether property is set in result */
	                origin           : 2, /* Origin of property in result */
	                important        : 1; /* Importance of property in result */
	enum flag_value explicit_default : 3; /* Property is set to inherit */
} prop_state;


typedef enum css_node_flags {
	CSS_NODE_FLAGS_NONE                 = 0,
	CSS_NODE_FLAGS_HAS_HINTS            = (1 <<  0),
	CSS_NODE_FLAGS_HAS_INLINE_STYLE     = (1 <<  1),
	CSS_NODE_FLAGS_PSEUDO_CLASS_ACTIVE  = (1 <<  2),
	CSS_NODE_FLAGS_PSEUDO_CLASS_FOCUS   = (1 <<  3),
	CSS_NODE_FLAGS_PSEUDO_CLASS_HOVER   = (1 <<  4),
	CSS_NODE_FLAGS_PSEUDO_CLASS_LINK    = (1 <<  5),
	CSS_NODE_FLAGS_PSEUDO_CLASS_VISITED = (1 <<  6),
	CSS_NODE_FLAGS_TAINT_PSEUDO_CLASS   = (1 <<  7),
	CSS_NODE_FLAGS_TAINT_ATTRIBUTE      = (1 <<  8),
	CSS_NODE_FLAGS_TAINT_SIBLING        = (1 <<  9),
	CSS_NODE_FLAGS_TAINT_CONTAINER      = (1 << 10),
	CSS_NODE_FLAGS_ANIMATED             = (1 << 11),
	CSS_NODE_FLAGS__PSEUDO_CLASSES_MASK =
			(CSS_NODE_FLAGS_PSEUDO_CLASS_ACTIVE |
			 CSS_NODE_FLAGS_PSEUDO_CLASS_FOCUS  |
			 CSS_NODE_FLAGS_PSEUDO_CLASS_HOVER  |
			 CSS_NODE_FLAGS_PSEUDO_CLASS_LINK   |
			 CSS_NODE_FLAGS_PSEUDO_CLASS_VISITED),
} css_node_flags;

/* the selector chains whose matching for a node looked at its attributes,
 * pseudo classes or siblings, with their results: a sibling (same name,
 * classes and parent) for which they match the same way can share the
 * node's style, rather than any such rule preventing sharing */
#define CSS_NODE_REPLAY_MAX 256

/* such a list of chains and results, interned per selection context
 * (siblings mostly have the same one) */
struct css_replay_list {
	struct css_replay_list *next;	/* hash chain */
	uint32_t hash;
	uint8_t nattr;			/* attributes the node lacked, that */
	lwc_string *attr[8];		/* selectors were skipped for */
	uint16_t n;
	uint32_t bits[CSS_NODE_REPLAY_MAX / 32];
	const struct css_selector *sel[];
};

struct css_node_data {
	css_select_results partial;
	css_bloom *bloom;
	css_node_flags flags;
	struct css_var_map *vars_base;	/* the parent's, for partial */
	bool vars_any;			/* it doesn't depend on those */
	uint32_t asked[4];		/* names rules wanted around it */
	uint8_t client[2];		/* css_node_data_client() */
	bool asked_nested;		/* and in :is() or :not() */
	uint8_t sides;			/* start and end sides were used, in
					 * 1: ltr, 2: rtl text; 0: none */
	bool replay_overflow;
	uint32_t taint_count;		/* tainting tests seen so far */
	uint32_t replay_ctx;		/* serial of the context it is from */
	const struct css_replay_list *replay;
};

struct revert_data {
	prop_state props[CSS_N_PROPERTIES][CSS_PSEUDO_ELEMENT_COUNT];
	css_computed_style *style[CSS_PSEUDO_ELEMENT_COUNT];
};

/**
 * Selection state
 */
typedef struct css_select_state {
	void *node;			/* Node we're selecting for */
	bool rtl;			/* which way its text goes, so far */
	const css_media *media;		/* Currently active media spec */
	const css_unit_ctx *unit_ctx;	/* Unit conversion context. */
	css_select_results *results;	/* Result set to populate */

	/** UA and user styles for handling revert property value. */
	struct revert_data *revert; /* Length: CSS_ORIGIN_AUTHOR */

	css_pseudo_element current_pseudo;	/* Current pseudo element */
	css_computed_style *computed;	/* Computed style to populate */

	css_select_handler *handler;	/* Handler functions */
	void *pw;			/* Client data for handlers */

	const css_stylesheet *sheet;	/* Current sheet being processed */

	css_origin current_origin;	/* Origin of current sheet */
	uint32_t current_specificity;	/* Specificity of current rule */
	uint16_t current_layer;		/* Its layer's rank, or LAYER_* */

	css_qname element;		/* Element we're selecting for */
	lwc_string *id;			/* Node id, if any */
	lwc_string **classes;		/* Node classes, if any */
	uint32_t n_classes;		/* Number of classes */
	struct css_hash_names names;	/* The name, id and classes as bits */

	reject_item reject_cache[128];	/* Reject cache (filled from end) */
	reject_item *next_reject;	/* Next free slot in reject cache */

	struct css_node_data *node_data;	/* Data we'll store on node */
	css_bloom *bloom;		/* Bloom filter of the ancestors, in
					 * the scope being selected from */

	/* shadow trees */
	void *scope_host;		/* host of the scope, NULL: document */
	enum { CSS_SCOPE_OWN, CSS_SCOPE_HOST, CSS_SCOPE_SLOTTED,
		CSS_SCOPE_PART } scope_kind;
	uint16_t scope_layer;		/* rank of an inner scope, else 0 */
	bool in_host;			/* matching what is in :host() */
	bool no_share;			/* siblings can't have its style */
	bool probe;			/* only find out if a rule matches */
	bool probe_hit;

	/* chains whose result depended on the node's attributes, pseudo
	 * classes or siblings (interned into node_data->replay) */
	uint16_t rp_n;
	bool rp_overflow;
	bool is_root;			/* node is the root element */

	/* its animations (names borrowed from the sheets), see ns_anim.c */
	lwc_string *anim_name[CSS_PSEUDO_ELEMENT_COUNT];
	uint16_t anim_fill[CSS_PSEUDO_ELEMENT_COUNT];
	uint8_t rp_nattr;
	lwc_string *rp_attr[8];
	uint32_t rp_bits[CSS_NODE_REPLAY_MAX / 32];
	const struct css_selector *rp[CSS_NODE_REPLAY_MAX];

	/* var(): declarations that won a property but still need their
	 * var()s substituted, and custom property definitions, in cascade
	 * order; resolved by css__vars_apply() */
#define CSS_VAR_PENDING_MAX 96
#define CSS_VAR_CUSTOM_MAX 192
	uint16_t n_pend;
	uint32_t n_cust;
	uint32_t cust_alloc;	/* > CSS_VAR_CUSTOM_MAX: cust is malloced */
	bool var_overflow;
	struct css_var_pending {
		const struct css_varblob *blob;
		uint16_t op;
		uint8_t pseudo;
	} pend[CSS_VAR_PENDING_MAX];
	struct css_var_custom {
		const struct css_varblob *blob;
		uint8_t pseudo;
		uint8_t rank;		/* origin + importance */
	} cust_inline[CSS_VAR_CUSTOM_MAX], *cust;
	const struct css_varblob *applying;	/* being applied */

	prop_state props[CSS_N_PROPERTIES][CSS_PSEUDO_ELEMENT_COUNT];
} css_select_state;

static inline void advance_bytecode(css_style *style, uint32_t n_bytes)
{
	style->used -= (n_bytes / sizeof(css_code_t));
	style->bytecode = style->bytecode + (n_bytes / sizeof(css_code_t));
}

bool css__outranks_existing(uint16_t op, bool important,
		css_select_state *state, enum flag_value explicit_default);

#endif

