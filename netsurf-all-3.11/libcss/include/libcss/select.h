/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 */

#ifndef libcss_select_h_
#define libcss_select_h_

#ifdef __cplusplus
extern "C"
{
#endif

#include <libcss/errors.h>
#include <libcss/functypes.h>
#include <libcss/hint.h>
#include <libcss/types.h>
#include <libcss/computed.h>
#include <libcss/unit.h>

typedef enum css_pseudo_element {
	CSS_PSEUDO_ELEMENT_NONE         = 0,
	CSS_PSEUDO_ELEMENT_FIRST_LINE   = 1,
	CSS_PSEUDO_ELEMENT_FIRST_LETTER = 2,
	CSS_PSEUDO_ELEMENT_BEFORE       = 3,
	CSS_PSEUDO_ELEMENT_AFTER        = 4,
	CSS_PSEUDO_ELEMENT_PLACEHOLDER  = 5,	/**< input and textarea only */

	CSS_PSEUDO_ELEMENT_COUNT	= 6	/**< Number of pseudo elements */
} css_pseudo_element;

/**
 * Style selection result set
 */
typedef struct css_select_results {
	/**
	 * Array of pointers to computed styles,
	 * indexed by css_pseudo_element. If there
	 * was no styling for a given pseudo element,
	 * then no computed style will be created and
	 * the corresponding pointer will be set to NULL
	 */
	css_computed_style *styles[CSS_PSEUDO_ELEMENT_COUNT];
} css_select_results;

typedef enum css_select_handler_version {
	CSS_SELECT_HANDLER_VERSION_1 = 1
} css_select_handler_version;

/** a tree scope whose rules may apply to a node */
struct css_select_scope {
	css_select_ctx *ctx;	/**< its rules, or NULL: the main scope */
	void *host;		/**< host of the shadow tree, NULL: document */
	void *slot;		/**< the node's slot in it, for ::slotted();
				 * else the node is the host */
	bool part;		/**< for ::part(): this is the scope outside,
				 * and slot the node's host in it */
};

typedef struct css_select_handler {
	/** ABI version of this structure */
	uint32_t handler_version;

	css_error (*node_name)(void *pw, void *node,
			css_qname *qname);
	css_error (*node_classes)(void *pw, void *node,
			lwc_string ***classes,
			uint32_t *n_classes);
	css_error (*node_id)(void *pw, void *node,
			lwc_string **id);

	css_error (*named_ancestor_node)(void *pw, void *node,
			const css_qname *qname, void **ancestor);
	css_error (*named_parent_node)(void *pw, void *node,
			const css_qname *qname, void **parent);
	css_error (*named_sibling_node)(void *pw, void *node,
			const css_qname *qname, void **sibling);
	css_error (*named_generic_sibling_node)(void *pw, void *node,
			const css_qname *qname, void **sibling);

	css_error (*parent_node)(void *pw, void *node, void **parent);
	css_error (*sibling_node)(void *pw, void *node, void **sibling);

	css_error (*node_has_name)(void *pw, void *node,
			const css_qname *qname, bool *match);
	css_error (*node_has_class)(void *pw, void *node,
			lwc_string *name, bool *match);
	css_error (*node_has_id)(void *pw, void *node,
			lwc_string *name, bool *match);
	css_error (*node_has_attribute)(void *pw, void *node,
			const css_qname *qname, bool *match);
	css_error (*node_has_attribute_equal)(void *pw, void *node,
			const css_qname *qname, lwc_string *value,
			bool *match);
	css_error (*node_has_attribute_dashmatch)(void *pw, void *node,
			const css_qname *qname, lwc_string *value,
			bool *match);
	css_error (*node_has_attribute_includes)(void *pw, void *node,
			const css_qname *qname, lwc_string *value,
			bool *match);
	css_error (*node_has_attribute_prefix)(void *pw, void *node,
			const css_qname *qname, lwc_string *value,
			bool *match);
	css_error (*node_has_attribute_suffix)(void *pw, void *node,
			const css_qname *qname, lwc_string *value,
			bool *match);
	css_error (*node_has_attribute_substring)(void *pw, void *node,
			const css_qname *qname, lwc_string *value,
			bool *match);

	css_error (*node_is_root)(void *pw, void *node, bool *match);
	css_error (*node_count_siblings)(void *pw, void *node,
			bool same_name, bool after, int32_t *count);
	css_error (*node_is_empty)(void *pw, void *node, bool *match);

	css_error (*node_is_link)(void *pw, void *node, bool *match);
	css_error (*node_is_visited)(void *pw, void *node, bool *match);
	css_error (*node_is_hover)(void *pw, void *node, bool *match);
	css_error (*node_is_active)(void *pw, void *node, bool *match);
	css_error (*node_is_focus)(void *pw, void *node, bool *match);

	css_error (*node_is_enabled)(void *pw, void *node, bool *match);
	css_error (*node_is_disabled)(void *pw, void *node, bool *match);
	css_error (*node_is_checked)(void *pw, void *node, bool *match);

	css_error (*node_is_target)(void *pw, void *node, bool *match);
	css_error (*node_is_lang)(void *pw, void *node,
			lwc_string *lang, bool *match);

	css_error (*node_presentational_hint)(void *pw, void *node,
			uint32_t *nhints, css_hint **hints);

	css_error (*ua_default_for_property)(void *pw, uint32_t property,
			css_hint *hint);

	/**
	 * Set libcss_node_data on a DOM node.
	 *
	 * Replaces any existing libcss_node_data.  If node is deleted, cloned,
	 * or its ancestors are modified, call css_libcss_node_data_handler for
	 * any non-NULL libcss_node_data.
	 *
	 * \param pw			Client data
	 * \param node			DOM node to set data for
	 * \param libcss_node_data	Data to set on node, or NULL
	 * \return CSS_OK on success, or appropriate error otherwise
	 */
	css_error (*set_libcss_node_data)(void *pw, void *node,
			void *libcss_node_data);
	/**
	 * Get libcss_node_data from a DOM node.
	 *
	 * \param pw			Client data
	 * \param node			DOM node to get data from
	 * \param libcss_node_data	Updated to node data, else set to NULL.
	 * \return CSS_OK on success, or appropriate error otherwise
	 */
	css_error (*get_libcss_node_data)(void *pw, void *node,
			void **libcss_node_data);

	/**
	 * Get the composed computed style of the node's parent, for the
	 * custom properties (var()) it passes on.  May be NULL.
	 *
	 * \param pw      HTML document
	 * \param node    DOM node
	 * \param parent  Updated to the parent's style, or NULL
	 * \return CSS_OK on success, or appropriate error otherwise
	 */
	css_error (*parent_style)(void *pw, void *node,
			const struct css_computed_style **parent);

	/* for :has(); it never matches if these are NULL */
	css_error (*first_child_node)(void *pw, void *node, void **child);
	css_error (*next_sibling_node)(void *pw, void *node, void **sibling);

	/**
	 * Shadow trees; may be NULL.  The scopes, besides the one ctx is for,
	 * whose rules apply to node: with index 0, 1... the inner ones, the
	 * lowest in the cascade first, then (scope->ctx NULL) the main one.
	 * The other handlers are then called for that scope: in it,
	 * parent_node of a slotted node is its slot, that of a part is the
	 * host, parent_node of the top
	 * nodes of a shadow tree is the host, and the host has no parent.
	 *
	 * \param pw     Client data
	 * \param node   DOM node being selected for
	 * \param index  Which one
	 * \param scope  Updated to the scope
	 * \return CSS_OK on success, or appropriate error otherwise
	 */
	css_error (*node_scope)(void *pw, void *node, uint32_t index,
			struct css_select_scope *scope);

	/**
	 * Is an element in a state: "placeholder-shown", "required",
	 * "invalid" and so on, a pseudo-class libcss has no meaning for.
	 * May be NULL: they never match.
	 *
	 * \param pw     Client data
	 * \param node   DOM node
	 * \param state  The pseudo-class's name, in any case
	 * \param match  Updated to whether it is
	 * \return CSS_OK on success, or appropriate error otherwise
	 */
	css_error (*node_has_state)(void *pw, void *node, lwc_string *state,
			bool *match);
} css_select_handler;

/**
 * Font face selection result set
 */
typedef struct css_select_font_faces_results {
	/**
	 * Array of pointers to computed font faces.
	 */
	css_font_face **font_faces;
	uint32_t n_font_faces;
} css_select_font_faces_results;

typedef enum {
	CSS_NODE_DELETED,
	CSS_NODE_MODIFIED,
	CSS_NODE_ANCESTORS_MODIFIED,
	CSS_NODE_CLONED
} css_node_data_action;

/**
 * Handle libcss_node_data on DOM changes/deletion.
 *
 * When a DOM node is deleted, if it has libcss_node_data, call with
 * action CSS_NODE_DELETED, to ensure the libcss_node_data is not leaked.
 * Does not call handler->set_libcss_node_data.
 *
 * When a DOM node is modified, if the node has libcss_node_data,
 * call with CSS_NODE_MODIFIED.  This will result in a call to
 * handler->set_libcss_node_data for the node.
 *
 * When a DOM node's ancestors are modified, if the node has libcss_node_data,
 * call with CSS_NODE_ANCESTORS_MODIFIED.  This will result in a call to
 * handler->set_libcss_node_data for the node.
 *
 * When a DOM node with libcss_node_data is cloned, and its ancestors are
 * also clones, call with CSS_NODE_CLONED.  This will result in a call to
 * handler->set_libcss_node_data for the clone node.
 *
 * \param handler		Selection handler vtable
 * \param action		Type of node action.
 * \param pw			Client data
 * \param node			DOM node to get data from
 * \param clone_node		Clone node, or NULL
 * \param libcss_node_data	Node data (non-NULL)
 * \return CSS_OK on success, or appropriate error otherwise
 */
css_error css_libcss_node_data_handler(css_select_handler *handler,
		css_node_data_action action, void *pw, void *node,
		void *clone_node, void *libcss_node_data);

css_error css_select_ctx_create(css_select_ctx **result);
css_error css_select_ctx_destroy(css_select_ctx *ctx);

css_error css_select_ctx_append_sheet(css_select_ctx *ctx,
		const css_stylesheet *sheet,
		css_origin origin, const char *media);
css_error css_select_ctx_insert_sheet(css_select_ctx *ctx,
		const css_stylesheet *sheet, uint32_t index,
		css_origin origin, const char *media);
css_error css_select_ctx_remove_sheet(css_select_ctx *ctx,
		const css_stylesheet *sheet);

css_error css_select_ctx_count_sheets(css_select_ctx *ctx, uint32_t *count);
css_error css_select_ctx_get_sheet(css_select_ctx *ctx, uint32_t index,
		const css_stylesheet **sheet);

css_error css_select_default_style(css_select_ctx *ctx,
		css_select_handler *handler, void *pw,
		css_computed_style **style);
css_error css_select_style(css_select_ctx *ctx, void *node,
		const css_unit_ctx *unit_ctx,
		const css_media *media, const css_stylesheet *inline_style,
		css_select_handler *handler, void *pw,
		css_select_results **result);
css_error css_select_results_destroy(css_select_results *results);

css_error css_select_font_faces(css_select_ctx *ctx,
		const css_media *media,
		const css_unit_ctx *unit_ctx,
		lwc_string *font_family,
		css_select_font_faces_results **result);
css_error css_select_font_faces_results_destroy(
		css_select_font_faces_results *results);

/* Whether a media query list ("(min-width: 40em), print") matches: the
 * same evaluation as for @media rules. False if it cannot be parsed. */
css_error css_media_query_matches(const char *query, size_t len,
		const css_unit_ctx *unit_ctx, const css_media *media,
		bool *match);

/* Container queries.  The media feature (-ns-cq: N) is true if the client's
 * evaluator says so for query N and the element being selected for. */
typedef bool (*css_container_query_fn)(int query);
void css_set_container_query_fn(css_container_query_fn fn);

/* A parsed media query list, kept for repeated tests. NULL if invalid */
struct css_mq_query *css_media_query_create(const char *query, size_t len);
bool css_media_query_test(const struct css_mq_query *mq,
		const css_unit_ctx *unit_ctx, const css_media *media);

/** Forget the answers to :has(): the document, or the state of an element in
 * it, has changed */
void css_has_cache_clear(void);

/** What the outcome of a selector depended on besides the node asked about */
enum css_dep {
	CSS_DEP_PREV,		/**< the siblings before node */
	CSS_DEP_HAS,		/**< what is inside node */
	CSS_DEP_HAS_NEXT	/**< the siblings after node, and inside them */
};
typedef void (*css_dep_fn)(void *node, enum css_dep dep);
/** The client is told of these, so that it knows what a change can affect */
void css_set_dep_fn(css_dep_fn fn);
/** Two numbers of the client's in node data, at first 0; a node that is given the
 * style of a sibling has the sibling's */
uint8_t *css_node_data_client(void *libcss_node_data);

/** Told of every answer to a :has(): the selector list is only valid as long
 * as its sheet */
struct css_has;
typedef void (*css_has_fn)(void *node, const struct css_has *list, bool match);
void css_set_has_fn(css_has_fn fn);
/** Ask one of these again */
css_error css_select_has_again(css_select_ctx *ctx, void *node,
		const struct css_has *list,
		const css_unit_ctx *unit_ctx, const css_media *media,
		css_select_handler *handler, void *pw, bool *match);

/** Can a sheet be added to those of a context without any effect on elements
 * its rules do not match?  If it has layers, only as long as no sheet after it
 * has any: that would change their order. */
bool css_stylesheet_adds_only(const css_stylesheet *sheet);
bool css_stylesheet_has_layers(const css_stylesheet *sheet);
/** Does any rule of such a sheet match the node?  asked_cq: a container
 * query was asked for that. */
css_error css_select_sheet_matches(css_select_ctx *ctx,
		const css_stylesheet *sheet, void *node,
		const css_unit_ctx *unit_ctx, const css_media *media,
		css_select_handler *handler, void *pw,
		bool *match, bool *asked_cq);

/** Which way the text of the parent of the node styled next goes: it decides
 * what the start and end sides are, where the node itself does not say */
void css_select_parent_rtl(bool rtl);

/** The results that css_select_style() gave for a node, from the data it
 * left there; NULL if there are none, or if parent (the parent's style) has
 * other custom properties now.  To be used only if nothing else that they
 * depend on has changed. */
css_select_results *css_select_results_again(const void *libcss_node_data,
		const css_computed_style *parent);
/** Names of classes, somewhat blurred: more may seem to be among them */
struct css_names {
	uint32_t a[4];
	uint32_t b[16];
};
css_error css_names_add(struct css_names *names, lwc_string *name);
/** Would the style in this node data perhaps be another if an element around
 * the node gained or lost one of these classes?  If not, the data is made to
 * know that they may be there, for selecting styles inside the node. */
bool css_node_data_asked_names(void *libcss_node_data,
		const struct css_names *names);
/** What container the style in this node data makes of the node: 11 bits, 0
 * for none, that differ (most likely) if the type or the name does */
uint32_t css_node_data_container(const void *libcss_node_data);
/** Did the style in this node data depend on a container query? */
bool css_node_data_asked_container(const void *libcss_node_data);
/** Do two nodes' data hold the same styles? */
bool css_node_data_same_styles(const void *a, const void *b);

#ifdef __cplusplus
}
#endif

#endif
