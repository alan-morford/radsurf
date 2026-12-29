/*
 * Copyright 2009 John-Mark Bell <jmb@netsurf-browser.org>
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 *
 * NetSurf is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include <assert.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

#include "utils/nsoption.h"
#include "utils/corestrings.h"
#include "utils/utils.h"
#include "utils/log.h"
#include "utils/nsurl.h"
#include "netsurf/plot_style.h"
#include "netsurf/url_db.h"
#include "desktop/system_colour.h"

#include "css/internal.h"
#include "css/hints.h"
#include "css/css.h"
#include "css/css_flatten.h"
#include "css/select.h"
#include "html/private.h"
#include "html/shadow.h"
#include "html/html_cq.h"
#include "utils/webos_busy.h"

static css_error node_name(void *pw, void *node, css_qname *qname);
static css_error node_classes(void *pw, void *node,
		lwc_string ***classes, uint32_t *n_classes);
static css_error node_id(void *pw, void *node, lwc_string **id);
static css_error named_parent_node(void *pw, void *node,
		const css_qname *qname, void **parent);
static css_error named_sibling_node(void *pw, void *node,
		const css_qname *qname, void **sibling);
static css_error named_generic_sibling_node(void *pw, void *node,
		const css_qname *qname, void **sibling);
static css_error parent_node(void *pw, void *node, void **parent);
static css_error sibling_node(void *pw, void *node, void **sibling);
static css_error node_has_name(void *pw, void *node,
		const css_qname *qname, bool *match);
static css_error node_has_class(void *pw, void *node,
		lwc_string *name, bool *match);
static css_error node_has_id(void *pw, void *node,
		lwc_string *name, bool *match);
static css_error node_has_attribute(void *pw, void *node,
		const css_qname *qname, bool *match);
static css_error node_has_attribute_equal(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match);
static css_error node_has_attribute_dashmatch(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match);
static css_error node_has_attribute_includes(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match);
static css_error node_has_attribute_prefix(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match);
static css_error node_has_attribute_suffix(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match);
static css_error node_has_attribute_substring(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match);
static css_error node_is_root(void *pw, void *node, bool *match);
static css_error node_count_siblings(void *pw, void *node,
		bool same_name, bool after, int32_t *count);
static css_error node_is_empty(void *pw, void *node, bool *match);
static css_error node_is_link(void *pw, void *node, bool *match);
static css_error node_is_hover(void *pw, void *node, bool *match);
static css_error node_is_active(void *pw, void *node, bool *match);
static css_error node_is_focus(void *pw, void *node, bool *match);
static css_error node_is_enabled(void *pw, void *node, bool *match);
static css_error node_is_disabled(void *pw, void *node, bool *match);
static css_error node_is_checked(void *pw, void *node, bool *match);
static css_error node_is_target(void *pw, void *node, bool *match);
static css_error node_is_lang(void *pw, void *node,
		lwc_string *lang, bool *match);
static css_error ua_default_for_property(void *pw, uint32_t property,
		css_hint *hint);
static css_error set_libcss_node_data(void *pw, void *node,
		void *libcss_node_data);
static css_error get_libcss_node_data(void *pw, void *node,
		void **libcss_node_data);
static css_error parent_style(void *pw, void *node,
		const css_computed_style **parent);
static css_error first_child_node(void *pw, void *node, void **child);
static css_error next_sibling_node(void *pw, void *node, void **sibling);
static css_error node_scope(void *pw, void *node, uint32_t index,
		struct css_select_scope *scope);
static css_error node_has_state(void *pw, void *node, lwc_string *state,
		bool *match);

/**
 * Selection callback table for libcss
 */
static void nscss_dep(void *node, enum css_dep dep);

/** in the style bits of an element whose style alone was forgotten: known, and
 * the css_node_data_container() of that */
#define NSCSS_WAS_KNOWN (1u << DOM_STYLE_WAS_SHIFT)
#define NSCSS_WAS_SHIFT (DOM_STYLE_WAS_SHIFT + 1)

static struct dom_node *nscss_next_element(struct dom_node *n, bool child);
static void nscss_container_now(dom_node *n, void *nd);

/** the element a style is being selected for */
static dom_node *nscss_selecting;
/** the highest up of the other elements that this asked about: the larger the
 * higher, 0 if none; [1] about what comes after them, [0] anything else */
static uint8_t nscss_reach[2];
static void *nscss_asked[2];	/**< the last of them */

/** nscss_reach for an element that is inside depth nodes */
static inline uint8_t nscss_reach_of(unsigned int depth)
{
	return depth < 250 ? 255 - depth : 5;
}

/** the outcome of a selector depended on this about node */
static inline void nscss_dep_bits(void *pw, void *node, uint32_t dep)
{
	(void) pw;
	if (node == nscss_selecting) {
		*dom_node_style_bits(node) |= dep;
		return;
	}
	*dom_node_style_bits(node) |= dep | DOM_STYLE_DEP_BELOW;
	if (nscss_selecting != NULL) {
		int i = dep == DOM_STYLE_DEP_COUNT_END;
		if (node != nscss_asked[i]) {
			uint8_t r = nscss_reach_of(dom_node_depth(node));
			nscss_asked[i] = node;
			if (r > nscss_reach[i])
				nscss_reach[i] = r;
		}
	}
}

/** the node data of an element that a style was selected (or a sheet was
 * tried) for: note how far up that looked */
static void nscss_note_reach(void *nd)
{
	uint8_t *r = nd != NULL ? css_node_data_client(nd) : NULL;
	int i;

	for (i = 0; i < 2; i++) {
		if (r != NULL && nscss_reach[i] > r[i])
			r[i] = nscss_reach[i];
		nscss_reach[i] = 0;
		nscss_asked[i] = NULL;
	}
}

static struct css_names *nscss_take_names(dom_node *e);
static void nscss_has_note(void *node, const struct css_has *list, bool match);
static bool nscss_class_change(dom_node *e, lwc_string **old, uint32_t n_old,
		dom_string *value);

/** the document whose answers to :has() are being noted, or NULL */
static struct html_content *nscss_has_for;

static css_select_handler selection_handler = {
	CSS_SELECT_HANDLER_VERSION_1,

	node_name,
	node_classes,
	node_id,
	named_ancestor_node,
	named_parent_node,
	named_sibling_node,
	named_generic_sibling_node,
	parent_node,
	sibling_node,
	node_has_name,
	node_has_class,
	node_has_id,
	node_has_attribute,
	node_has_attribute_equal,
	node_has_attribute_dashmatch,
	node_has_attribute_includes,
	node_has_attribute_prefix,
	node_has_attribute_suffix,
	node_has_attribute_substring,
	node_is_root,
	node_count_siblings,
	node_is_empty,
	node_is_link,
	node_is_visited,
	node_is_hover,
	node_is_active,
	node_is_focus,
	node_is_enabled,
	node_is_disabled,
	node_is_checked,
	node_is_target,
	node_is_lang,
	node_presentational_hint,
	ua_default_for_property,
	set_libcss_node_data,
	get_libcss_node_data,
	parent_style,
	first_child_node,
	next_sibling_node,
	node_scope,
	node_has_state
};

/** n (a reference) or the first element after it; none is kept */
static css_error nscss_element_from(dom_node *n, void **result)
{
	*result = NULL;
	while (n != NULL) {
		dom_node_type type;
		dom_node *next = NULL;

		if (dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE) {
			dom_node_unref(n);
			*result = n;
			break;
		}
		if (dom_node_get_next_sibling(n, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(n);
		n = next;
	}
	return CSS_OK;
}

/** Callback to find an element's first child element */
static css_error first_child_node(void *pw, void *node, void **child)
{
	dom_node *n = NULL;

	if (dom_node_get_first_child((dom_node *) node, &n) != DOM_NO_ERR)
		n = NULL;
	return nscss_element_from(n, child);
}

/** Callback to find the element after one */
static css_error next_sibling_node(void *pw, void *node, void **sibling)
{
	dom_node *n = NULL;

	if (dom_node_get_next_sibling((dom_node *) node, &n) != DOM_NO_ERR)
		n = NULL;
	return nscss_element_from(n, sibling);
}


/**
 * Create an inline style
 *
 * \param data          Source data
 * \param len           Length of data in bytes
 * \param charset       Charset of data, or NULL if unknown
 * \param url           Base URL of document containing data
 * \param allow_quirks  True to permit CSS parsing quirks
 * \return Pointer to stylesheet, or NULL on failure.
 */
static css_stylesheet *nscss_create_sheet(const uint8_t *data, size_t len,
		const char *charset, const char *url, bool allow_quirks,
		bool inline_style);

css_stylesheet *nscss_create_inline_style(const uint8_t *data, size_t len,
		const char *charset, const char *url, bool allow_quirks)
{
	return nscss_create_sheet(data, len, charset, url, allow_quirks, true);
}

/* exported interface documented in css/select.h */
css_stylesheet *nscss_create_sheet_now(const uint8_t *data, size_t len,
		const char *charset, const char *url, bool allow_quirks)
{
	return nscss_create_sheet(data, len, charset, url, allow_quirks, false);
}

static css_stylesheet *nscss_create_sheet(const uint8_t *data, size_t len,
		const char *charset, const char *url, bool allow_quirks,
		bool inline_style)
{
	css_stylesheet_params params;
	css_stylesheet *sheet;
	css_error error;

	params.params_version = CSS_STYLESHEET_PARAMS_VERSION_1;
	params.level = CSS_LEVEL_DEFAULT;
	params.charset = charset;
	params.url = url;
	params.title = NULL;
	params.allow_quirks = allow_quirks;
	params.inline_style = inline_style;
	params.resolve = nscss_resolve_url;
	params.resolve_pw = NULL;
	params.import = NULL;
	params.import_pw = NULL;
	params.color = ns_system_colour;
	params.color_pw = NULL;
	params.font = NULL;
	params.font_pw = NULL;

	error = css_stylesheet_create(&params, &sheet);
	if (error != CSS_OK) {
		NSLOG(netsurf, INFO, "Failed creating sheet: %d", error);
		return NULL;
	}

	if (inline_style) {
		error = css_stylesheet_append_data(sheet, data, len);
	} else {
		/* the same at-rule rewriting as a fetched sheet gets */
		struct css_flatten *fl =
			css_flatten_create(nscss_supports_declaration);
		const char *out;
		long n;

		error = CSS_NOMEM;
		if (fl != NULL) {
			/* (in parts, as nscss_process_css_data) */
			do {
				size_t part = min(len, 4096);
				n = css_flatten_chunk(fl, (const char *) data,
						part, &out);
				if (n < 0) {
					error = CSS_NOMEM;
					break;
				}
				error = n > 0 ? css_stylesheet_append_data(
					sheet, (const uint8_t *) out, n) :
					CSS_NEEDDATA;
				data += part;
				len -= part;
#ifdef __webos__
				if (len > 0 && webos_page_hook != NULL)
					webos_page_hook();
#endif
			} while (len > 0 && (error == CSS_OK ||
					error == CSS_NEEDDATA));
			if (error == CSS_OK || error == CSS_NEEDDATA) {
				n = css_flatten_end(fl, &out);
				if (n > 0)
					error = css_stylesheet_append_data(
						sheet, (const uint8_t *) out,
						n);
				else if (n < 0)
					error = CSS_NOMEM;
			}
			css_flatten_destroy(fl);
		}
	}
	if (error != CSS_OK && error != CSS_NEEDDATA) {
		NSLOG(netsurf, INFO, "failed appending data: %d", error);
		css_stylesheet_destroy(sheet);
		return NULL;
	}

	error = css_stylesheet_data_done(sheet);
	if (error != CSS_OK) {
		NSLOG(netsurf, INFO, "failed completing parse: %d", error);
		css_stylesheet_destroy(sheet);
		return NULL;
	}

	return sheet;
}

/* Handler for libcss_node_data, stored as libdom node user data */
static void nscss_dom_user_data_handler(dom_node_operation operation,
		dom_string *key, void *data, struct dom_node *src,
		struct dom_node *dst)
{
	css_error error;

	if (dom_string_isequal(corestring_dom___ns_key_libcss_node_data,
			key) == false || data == NULL) {
		return;
	}

	switch (operation) {
	case DOM_NODE_CLONED:
		error = css_libcss_node_data_handler(&selection_handler,
				CSS_NODE_CLONED,
				NULL, src, dst, data);
		if (error != CSS_OK)
			NSLOG(netsurf, INFO,
			      "Failed to clone libcss_node_data.");
		break;

	case DOM_NODE_RENAMED:
		error = css_libcss_node_data_handler(&selection_handler,
				CSS_NODE_MODIFIED,
				NULL, src, NULL, data);
		if (error != CSS_OK)
			NSLOG(netsurf, INFO,
			      "Failed to update libcss_node_data.");
		break;

	case DOM_NODE_IMPORTED:
	case DOM_NODE_ADOPTED:
	case DOM_NODE_DELETED:
		error = css_libcss_node_data_handler(&selection_handler,
				CSS_NODE_DELETED,
				NULL, src, NULL, data);
		if (error != CSS_OK)
			NSLOG(netsurf, INFO,
			      "Failed to delete libcss_node_data.");
		break;

	default:
		NSLOG(netsurf, INFO, "User data operation not handled.");
		assert(0);
	}
}

/** note where a node is: in which shadow tree, and slotted into which */
static void nscss_scope_begin(nscss_select_ctx *ctx, dom_node *n)
{
	dom_node *slot;

	ctx->node = n;
	ctx->host = ctx->slot = NULL;
	ctx->n_slots = 0;
	if (!dom_shadow_used())
		return;
	ctx->host = dom_node_shadow_host(dom_node_containing_shadow(n));
	if (ctx->html == NULL)
		return;
	if (ctx->host != NULL) {
		css_select_ctx *own = html_shadow_select_ctx(ctx->html,
				dom_node_containing_shadow(n));
		if (own != NULL)
			ctx->ctx = own;
	}
	for (slot = dom_node_assigned_slot(n);
	     slot != NULL && ctx->n_slots < NSCSS_SLOTS;
	     slot = dom_node_assigned_slot(slot))
		ctx->slots[ctx->n_slots++] = slot;
}

/** the slot a node is in, as seen from the scope being selected from */
static dom_node *nscss_slot_of(void *pw, void *node)
{
	const nscss_select_ctx *ctx = pw;

	if (!dom_shadow_used() || ctx == NULL || node != ctx->node)
		return NULL;
	return ctx->slot;
}

/** the scopes with rules for a node: see css_select_handler */
static css_error node_scope(void *pw, void *node, uint32_t index,
		struct css_select_scope *scope)
{
	nscss_select_ctx *ctx = pw;
	dom_document_fragment *root = NULL;

	scope->ctx = NULL;
	scope->slot = NULL;
	scope->part = false;
	if (dom_shadow_used() && ctx->html != NULL) {
		/* lowest first: its own shadow tree's :host rules, then
		 * the innermost slot's */
		root = dom_node_shadow_root(node);
		if (root != NULL && index-- == 0) {
			ctx->host = node;
			ctx->slot = NULL;
			scope->host = node;
			scope->ctx = html_shadow_select_ctx(ctx->html, root);
			if (scope->ctx != NULL)
				return CSS_OK;
			index = ctx->n_slots + 1;	/* no memory: go on */
		}
		if (index < ctx->n_slots) {
			ctx->slot = ctx->slots[ctx->n_slots - 1 - index];
			root = dom_node_containing_shadow(ctx->slot);
			ctx->host = dom_node_shadow_host(root);
			scope->host = ctx->host;
			scope->slot = ctx->slot;
			scope->ctx = html_shadow_select_ctx(ctx->html, root);
			if (scope->ctx != NULL)
				return CSS_OK;
		} else if (index == ctx->n_slots &&
			   (root = dom_node_containing_shadow(node)) != NULL) {
			/* a part of a shadow tree, from the scope outside */
			bool part = false;
			dom_element_has_attribute((dom_element *) node,
					corestring_dom_part, &part);
			if (part) {
				ctx->slot = dom_node_shadow_host(root);
				root = dom_node_containing_shadow(ctx->slot);
				ctx->host = dom_node_shadow_host(root);
				scope->host = ctx->host;
				scope->slot = ctx->slot;
				scope->part = true;
				scope->ctx = root == NULL ?
					ctx->html->select_ctx :
					html_shadow_select_ctx(ctx->html, root);
				if (scope->ctx != NULL)
					return CSS_OK;
			}
		}
	}
	/* its own scope */
	ctx->slot = NULL;
	ctx->host = dom_node_shadow_host(dom_node_containing_shadow(node));
	scope->slot = NULL;
	scope->host = ctx->host;
	return CSS_OK;
}

/**
 * Get style selection results for an element
 *
 * \param ctx             CSS selection context
 * \param n               Element to select for
 * \param media           Permitted media types
 * \param unit_unit_len_ctx    Unit length conversion context
 * \param inline_style    Inline style associated with element, or NULL
 * \return Pointer to selection results (containing computed styles),
 *         or NULL on failure
 */
#ifdef NS_STALL
unsigned int nscss_stat[12];
#endif
css_select_results *nscss_get_style(nscss_select_ctx *ctx, dom_node *n,
		const css_media *media,
		const css_unit_ctx *unit_len_ctx,
		const css_stylesheet *inline_style)
{
	css_computed_style *composed;
	css_select_results *styles;
	int pseudo_element;
	css_error error;

	void *nd = NULL;

	if (ctx->again)
		get_libcss_node_data(ctx, n, &nd);
	styles = nd != NULL ? css_select_results_again(nd,
			ctx->parent_style) : NULL;
#ifdef NS_STALL
	nscss_stat[styles != NULL ? 0 : nd != NULL ? 1 : 2]++;
#endif
	if (styles == NULL) {
		static bool told;
		if (!told) {
			told = true;
			css_set_dep_fn(nscss_dep);
			css_set_has_fn(nscss_has_note);
			dom_set_class_change_fn(nscss_class_change);
		}
		nscss_scope_begin(ctx, n);
		nscss_has_for = ctx->record ? ctx->html : NULL;
		nscss_selecting = n;

		css_select_parent_rtl(ctx->parent_style != NULL &&
			css_computed_direction(ctx->parent_style) ==
				CSS_DIRECTION_RTL);
		/* Select style for node */
		error = css_select_style(ctx->ctx, n, unit_len_ctx, media,
				inline_style, &selection_handler, ctx, &styles);
		nscss_has_for = NULL;
		nscss_selecting = NULL;
		if (error != CSS_OK || styles == NULL) {
			/* Failed selecting partial style -- bail out */
			return NULL;
		}
		nd = NULL;
		get_libcss_node_data(ctx, n, &nd);
		nscss_note_reach(nd);
		if (css_node_data_asked_container(nd))
			*dom_node_style_bits(n) |= DOM_STYLE_DEP_CQ;
		if (ctx->record)
			nscss_container_now(n, nd);
	}

	/* If there's a parent style, compose with partial to obtain
	 * complete computed style for element */
	if (ctx->parent_style != NULL) {
		/* Complete the computed style, by composing with the parent
		 * element's style */
		error = css_computed_style_compose(ctx->parent_style,
				styles->styles[CSS_PSEUDO_ELEMENT_NONE],
				unit_len_ctx, &composed);
		if (error != CSS_OK) {
			css_select_results_destroy(styles);
			return NULL;
		}

		/* Replace select_results style with composed style */
		css_computed_style_destroy(
				styles->styles[CSS_PSEUDO_ELEMENT_NONE]);
		styles->styles[CSS_PSEUDO_ELEMENT_NONE] = composed;
	}

	for (pseudo_element = CSS_PSEUDO_ELEMENT_NONE + 1;
			pseudo_element < CSS_PSEUDO_ELEMENT_COUNT;
			pseudo_element++) {

		if (pseudo_element == CSS_PSEUDO_ELEMENT_FIRST_LETTER ||
				pseudo_element == CSS_PSEUDO_ELEMENT_FIRST_LINE)
			/* TODO: Handle first-line and first-letter pseudo
			 *       element computed style completion */
			continue;

		if (styles->styles[pseudo_element] == NULL)
			/* There were no rules concerning this pseudo element */
			continue;

		/* Complete the pseudo element's computed style, by composing
		 * with the base element's style */
		error = css_computed_style_compose(
				styles->styles[CSS_PSEUDO_ELEMENT_NONE],
				styles->styles[pseudo_element],
				unit_len_ctx, &composed);
		if (error != CSS_OK) {
			/* TODO: perhaps this shouldn't be quite so
			 * catastrophic? */
			css_select_results_destroy(styles);
			return NULL;
		}

		/* Replace select_results style with composed style */
		css_computed_style_destroy(styles->styles[pseudo_element]);
		styles->styles[pseudo_element] = composed;
	}

	return styles;
}

/**
 * Get a blank style
 *
 * \param ctx           CSS selection context
 * \param unit_unit_len_ctx  Unit length conversion context
 * \param parent        Parent style to cascade inherited properties from
 * \return Pointer to blank style, or NULL on failure
 */
css_computed_style *nscss_get_blank_style(nscss_select_ctx *ctx,
		const css_unit_ctx *unit_len_ctx,
		const css_computed_style *parent)
{
	css_computed_style *partial, *composed;
	css_error error;

	error = css_select_default_style(ctx->ctx,
			&selection_handler, ctx, &partial);
	if (error != CSS_OK) {
		return NULL;
	}

	/* TODO: Do we really need to compose?  Initial style shouldn't
	 * have any inherited properties. */
	error = css_computed_style_compose(parent, partial,
			unit_len_ctx, &composed);
	css_computed_style_destroy(partial);
	if (error != CSS_OK) {
		css_computed_style_destroy(composed);
		return NULL;
	}

	return composed;
}

/******************************************************************************
 * Style selection callbacks                                                  *
 ******************************************************************************/

/** The answers to :has() that styles were made from.  Something in the
 * element changes all the time; what matters is whether an answer does. */
struct nscss_has {
#define NSCSS_HAS_SLOTS 2048		/* a power of two */
	unsigned int n;
	bool full;			/**< some are not here */
	struct {
		dom_node *node;		/**< a reference */
		const struct css_has *list;
		bool match;
	} a[NSCSS_HAS_SLOTS];
};

/** libcss tells the answer to a :has() */
static void nscss_has_note(void *node, const struct css_has *list, bool match)
{
	struct nscss_has *t;
	unsigned int i;

	if (nscss_has_for == NULL)
		return;
	nscss_dep_bits(NULL, node, 0);
	t = nscss_has_for->webos_has;
	if (t == NULL) {
		t = nscss_has_for->webos_has = calloc(1, sizeof(*t));
		if (t == NULL) {
			nscss_has_for->webos_restyle_all = true;
			return;
		}
	}
	i = ((uintptr_t) node >> 4) * 31 + ((uintptr_t) list >> 4) * 17;
	for (;; i++) {
		i &= NSCSS_HAS_SLOTS - 1;
		if (t->a[i].node == NULL)
			break;
		if (t->a[i].node == node && t->a[i].list == list) {
			t->a[i].match = match;
			return;
		}
	}
	if (t->n >= NSCSS_HAS_SLOTS * 3 / 4) {
		t->full = true;
		return;
	}
	t->n++;
	t->a[i].node = dom_node_ref((dom_node *) node);
	t->a[i].list = list;
	t->a[i].match = match;
}

/* exported function documented in css/select.h */
void nscss_webos_has_forget(struct html_content *html)
{
	struct nscss_has *t = html->webos_has;
	unsigned int i;

	if (t == NULL)
		return;
	html->webos_has = NULL;
	for (i = 0; i < NSCSS_HAS_SLOTS; i++)
		if (t->a[i].node != NULL)
			dom_node_unref(t->a[i].node);
	free(t);
}

/** some selector looks at class attributes as at any other */
static bool nscss_class_attr;

/** a selector asks for an attribute of the node */
static void nscss_dep_attr(void *pw, void *node, const css_qname *qname)
{
	nscss_dep_bits(pw, node, DOM_STYLE_DEP_ATTR);
	if (lwc_string_length(qname->name) == 5 &&
	    strncasecmp(lwc_string_data(qname->name), "style", 5) == 0)
		dom_style_attr_is_selected();
	if (lwc_string_length(qname->name) == 5 &&
	    strncasecmp(lwc_string_data(qname->name), "class", 5) == 0)
		nscss_class_attr = true;
}

/** libcss tells what else a style depended on */
static void nscss_dep(void *node, enum css_dep dep)
{
	/* (what is inside: see nscss_has_note()) */
	if (dep != CSS_DEP_HAS)
		nscss_dep_bits(NULL, node, dep == CSS_DEP_PREV ?
				DOM_STYLE_DEP_PREV : DOM_STYLE_DEP_HAS_NEXT);
}

/**
 * Callback to retrieve a node's name.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Pointer to location to receive node name
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 */
/* lazily made dom strings for the state pseudo-classes */
static dom_string *nscss_dstr(dom_string **cache, const char *s)
{
	if (*cache == NULL)
		dom_string_create_interned((const uint8_t *)s, strlen(s), cache);
	return *cache;
}
static dom_string *ds_disabled, *ds_lang;

/* the lower-case local name of an HTML element, or "" */
static void nscss_html_name(dom_node *n, char *out, size_t len)
{
	dom_string *name = NULL;
	size_t i, l;

	out[0] = 0;
	if (dom_node_get_node_name(n, &name) != DOM_NO_ERR || name == NULL)
		return;
	l = dom_string_byte_length(name);
	if (l >= len)
		l = len - 1;
	for (i = 0; i < l; i++)
		out[i] = tolower((unsigned char)dom_string_data(name)[i]);
	out[l] = 0;
	dom_string_unref(name);
}

static bool nscss_has_attr(dom_node *n, dom_string *a)
{
	bool has = false;
	if (a == NULL)
		return false;
	dom_element_has_attribute(n, a, &has);
	return has;
}

/* disabled form control (its own attribute, or a disabled fieldset or
 * optgroup above it) */
static bool nscss_is_disabled(dom_node *n, const char *tag)
{
	dom_node *p, *up;
	char ptag[16];

	if (nscss_has_attr(n, nscss_dstr(&ds_disabled, "disabled")))
		return true;
	if (strcmp(tag, "option") == 0) {
		if (dom_node_get_parent_node(n, &p) == DOM_NO_ERR && p != NULL) {
			bool d;
			nscss_html_name(p, ptag, sizeof ptag);
			d = strcmp(ptag, "optgroup") == 0 &&
				nscss_has_attr(p, ds_disabled);
			dom_node_unref(p);
			return d;
		}
		return false;
	}
	if (dom_node_get_parent_node(n, &p) != DOM_NO_ERR)
		return false;
	while (p != NULL) {
		dom_node_type t;
		if (dom_node_get_node_type(p, &t) == DOM_NO_ERR &&
		    t == DOM_ELEMENT_NODE) {
			nscss_html_name(p, ptag, sizeof ptag);
			if (strcmp(ptag, "fieldset") == 0 &&
			    nscss_has_attr(p, ds_disabled)) {
				dom_node_unref(p);
				return true;
			}
		}
		up = NULL;
		dom_node_get_parent_node(p, &up);
		dom_node_unref(p);
		p = up;
	}
	return false;
}

static bool nscss_is_form_control(const char *tag)
{
	return strcmp(tag, "input") == 0 || strcmp(tag, "button") == 0 ||
		strcmp(tag, "select") == 0 || strcmp(tag, "textarea") == 0 ||
		strcmp(tag, "optgroup") == 0 || strcmp(tag, "option") == 0 ||
		strcmp(tag, "fieldset") == 0;
}

/* HTML attributes whose values selectors match case-insensitively; all
 * others match case-sensitively */
static bool nscss_attr_caseless_slow(const css_qname *qname);

/* Attribute names used by selectors, as DOM strings, with whether their
 * values compare caselessly: selector matching asks for the same few names
 * many thousands of times.  Each entry holds a reference to its lwc_string
 * so the key cannot be freed and reused. */
#define NSCSS_ACACHE 256
static struct nscss_acache {
	lwc_string *l;
	dom_string *d;
	bool caseless;
} nscss_acache[NSCSS_ACACHE];

static struct nscss_acache *nscss_attr_entry(const css_qname *qname)
{
	struct nscss_acache *e = &nscss_acache[
			((uintptr_t) qname->name >> 4) % NSCSS_ACACHE];
	dom_string *d;

	if (e->l == qname->name)
		return e;
	if (dom_string_create_interned(
			(const uint8_t *) lwc_string_data(qname->name),
			lwc_string_length(qname->name), &d) != DOM_NO_ERR)
		return NULL;
	if (e->l != NULL) {
		lwc_string_unref(e->l);
		dom_string_unref(e->d);
	}
	e->l = lwc_string_ref(qname->name);
	e->d = d;
	e->caseless = nscss_attr_caseless_slow(qname);
	return e;
}

static dom_exception nscss_attr_name(const css_qname *qname, dom_string **name)
{
	struct nscss_acache *e = nscss_attr_entry(qname);

	if (e == NULL)
		return DOM_NO_MEM_ERR;
	*name = dom_string_ref(e->d);
	return DOM_NO_ERR;
}

static bool nscss_attr_caseless(const css_qname *qname)
{
	struct nscss_acache *e;

	/* [name=value i] (see libcss, parseAttrib()) */
	if (qname->ns != NULL && lwc_string_data(qname->ns)[0] == 1)
		return true;
	e = nscss_attr_entry(qname);

	return e != NULL ? e->caseless : nscss_attr_caseless_slow(qname);
}

static bool nscss_attr_caseless_slow(const css_qname *qname)
{
	static const char *const names[] = { "accept", "accept-charset",
		"align", "alink", "axis", "bgcolor", "charset", "checked",
		"clear", "codetype", "color", "compact", "declare", "defer",
		"dir", "direction", "disabled", "enctype", "face", "frame",
		"hreflang", "http-equiv", "lang", "language", "link", "media",
		"method", "multiple", "nohref", "noresize", "noshade",
		"nowrap", "readonly", "rel", "rev", "rules", "scope",
		"scrolling", "selected", "shape", "target", "text", "type",
		"valign", "valuetype", "vlink" };
	const char *n = lwc_string_data(qname->name);
	size_t len = lwc_string_length(qname->name), i;

	for (i = 0; i < sizeof names / sizeof names[0]; i++)
		if (strlen(names[i]) == len && strncasecmp(names[i], n, len) == 0)
			return true;
	return false;
}

static bool nscss_attr_isequal(const css_qname *qname, dom_string *v,
		lwc_string *value)
{
	if (nscss_attr_caseless(qname))
		return dom_string_caseless_lwc_isequal(v, value);
	return dom_string_byte_length(v) == lwc_string_length(value) &&
		memcmp(dom_string_data(v), lwc_string_data(value),
		       lwc_string_length(value)) == 0;
}

static int nscss_attr_ncmp(const css_qname *qname, const char *a,
		const char *b, size_t n)
{
	return nscss_attr_caseless(qname) ? strncasecmp(a, b, n) :
		strncmp(a, b, n);
}

css_error node_name(void *pw, void *node, css_qname *qname)
{
	dom_node *n = node;
	dom_string *name;
	dom_exception err;

	err = dom_node_get_node_name(n, &name);
	if (err != DOM_NO_ERR)
		return CSS_NOMEM;

	qname->ns = NULL;

	err = dom_string_intern(name, &qname->name);
	if (err != DOM_NO_ERR) {
		dom_string_unref(name);
		return CSS_NOMEM;
	}

	dom_string_unref(name);

	return CSS_OK;
}

/**
 * Callback to retrieve a node's classes.
 *
 * \param pw         HTML document
 * \param node       DOM node
 * \param classes    Pointer to location to receive class name array
 * \param n_classes  Pointer to location to receive length of class name array
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 *
 * \note The returned array will be destroyed by libcss. Therefore, it must
 *       be allocated using the same allocator as used by libcss during style
 *       selection.
 */
css_error node_classes(void *pw, void *node,
		lwc_string ***classes, uint32_t *n_classes)
{
	dom_node *n = node;
	dom_exception err;

	*classes = NULL;
	*n_classes = 0;

	err = dom_element_get_classes(n, classes, n_classes);
	if (err != DOM_NO_ERR)
		return CSS_NOMEM;

	return CSS_OK;
}

/**
 * Callback to retrieve a node's ID.
 *
 * \param pw    HTML document
 * \param node  DOM node
 * \param id    Pointer to location to receive id value
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 */
css_error node_id(void *pw, void *node, lwc_string **id)
{
	dom_node *n = node;
	dom_string *attr;
	dom_exception err;

	*id = NULL;

	/** \todo Assumes an HTML DOM */
	err = dom_html_element_get_id(n, &attr);
	if (err != DOM_NO_ERR)
		return CSS_NOMEM;

	if (attr != NULL) {
		err = dom_string_intern(attr, id);
		if (err != DOM_NO_ERR) {
			dom_string_unref(attr);
			return CSS_NOMEM;
		}
		dom_string_unref(attr);
	}

	return CSS_OK;
}

/**
 * Callback to find a named ancestor node.
 *
 * \param pw        HTML document
 * \param node      DOM node
 * \param qname     Node name to search for
 * \param ancestor  Pointer to location to receive ancestor
 * \return CSS_OK.
 *
 * \post \a ancestor will contain the result, or NULL if there is no match
 */
css_error named_ancestor_node(void *pw, void *node,
		const css_qname *qname, void **ancestor)
{
	dom_node *slot = nscss_slot_of(pw, node);

	if (slot != NULL) {
		bool match = false;
		*ancestor = slot;
		if (node_has_name(pw, slot, qname, &match) == CSS_OK && match)
			return CSS_OK;
		node = slot;
	}
	dom_element_named_ancestor_node(node, qname->name,
			(struct dom_element **)ancestor);
	dom_node_unref(*ancestor);
	/* (by its name, nothing selects the host from in its shadow tree) */

	return CSS_OK;
}

/**
 * Callback to find a named parent node
 *
 * \param pw      HTML document
 * \param node    DOM node
 * \param qname   Node name to search for
 * \param parent  Pointer to location to receive parent
 * \return CSS_OK.
 *
 * \post \a parent will contain the result, or NULL if there is no match
 */
css_error named_parent_node(void *pw, void *node,
		const css_qname *qname, void **parent)
{
	dom_node *slot = nscss_slot_of(pw, node);

	if (slot != NULL) {
		bool match = false;
		css_error error = node_has_name(pw, slot, qname, &match);
		*parent = match ? slot : NULL;
		return error;
	}
	dom_element_named_parent_node(node, qname->name,
			(struct dom_element **)parent);
	dom_node_unref(*parent);

	return CSS_OK;
}

/**
 * Callback to find a named sibling node.
 *
 * \param pw       HTML document
 * \param node     DOM node
 * \param qname    Node name to search for
 * \param sibling  Pointer to location to receive sibling
 * \return CSS_OK.
 *
 * \post \a sibling will contain the result, or NULL if there is no match
 */
css_error named_sibling_node(void *pw, void *node,
		const css_qname *qname, void **sibling)
{
	dom_node *n = node;
	dom_node *prev;
	dom_exception err;

	*sibling = NULL;

	/* Find sibling element */
	err = dom_node_get_previous_sibling(n, &n);
	if (err != DOM_NO_ERR)
		return CSS_OK;

	while (n != NULL) {
		dom_node_type type;

		err = dom_node_get_node_type(n, &type);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		if (type == DOM_ELEMENT_NODE)
			break;

		err = dom_node_get_previous_sibling(n, &prev);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		dom_node_unref(n);
		n = prev;
	}

	if (n != NULL) {
		dom_string *name;

		err = dom_node_get_node_name(n, &name);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		dom_node_unref(n);

		if (dom_string_caseless_lwc_isequal(name, qname->name)) {
			*sibling = n;
		}

		dom_string_unref(name);
	}

	return CSS_OK;
}

/**
 * Callback to find a named generic sibling node.
 *
 * \param pw       HTML document
 * \param node     DOM node
 * \param qname    Node name to search for
 * \param sibling  Pointer to location to receive ancestor
 * \return CSS_OK.
 *
 * \post \a sibling will contain the result, or NULL if there is no match
 */
css_error named_generic_sibling_node(void *pw, void *node,
		const css_qname *qname, void **sibling)
{
	dom_node *n = node;
	dom_node *prev;
	dom_exception err;

	*sibling = NULL;

	err = dom_node_get_previous_sibling(n, &n);
	if (err != DOM_NO_ERR)
		return CSS_OK;

	while (n != NULL) {
		dom_node_type type;
		dom_string *name;

		err = dom_node_get_node_type(n, &type);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		if (type == DOM_ELEMENT_NODE) {
			err = dom_node_get_node_name(n, &name);
			if (err != DOM_NO_ERR) {
				dom_node_unref(n);
				return CSS_OK;
			}

			if (dom_string_caseless_lwc_isequal(name,
					qname->name)) {
				dom_string_unref(name);
				dom_node_unref(n);
				*sibling = n;
				break;
			}
			dom_string_unref(name);
		}

		err = dom_node_get_previous_sibling(n, &prev);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		dom_node_unref(n);
		n = prev;
	}

	return CSS_OK;
}

/**
 * Callback to retrieve the parent of a node.
 *
 * \param pw      HTML document
 * \param node    DOM node
 * \param parent  Pointer to location to receive parent
 * \return CSS_OK.
 *
 * \post \a parent will contain the result, or NULL if there is no match
 */
css_error parent_node(void *pw, void *node, void **parent)
{
	const nscss_select_ctx *ctx = pw;

	if (dom_shadow_used() && ctx != NULL) {
		dom_node *slot = nscss_slot_of(pw, node);
		if (slot != NULL) {
			*parent = slot;
			return CSS_OK;
		}
		if (node == ctx->host) {
			*parent = NULL;
			return CSS_OK;
		}
	}
	dom_element_parent_node(node, (struct dom_element **)parent);
	if (*parent == NULL) {
		if (dom_shadow_used())	/* the top of a shadow tree */
			*parent = dom_node_shadow_host(
					dom_node_containing_shadow(node));
		return CSS_OK;
	}
	dom_node_unref(*parent);

	return CSS_OK;
}

/**
 * Callback to retrieve the preceding sibling of a node.
 *
 * \param pw       HTML document
 * \param node     DOM node
 * \param sibling  Pointer to location to receive sibling
 * \return CSS_OK.
 *
 * \post \a sibling will contain the result, or NULL if there is no match
 */
css_error sibling_node(void *pw, void *node, void **sibling)
{
	dom_node *n = node;
	dom_node *prev;
	dom_exception err;

	*sibling = NULL;

	/* Find sibling element */
	err = dom_node_get_previous_sibling(n, &n);
	if (err != DOM_NO_ERR)
		return CSS_OK;

	while (n != NULL) {
		dom_node_type type;

		err = dom_node_get_node_type(n, &type);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		if (type == DOM_ELEMENT_NODE)
			break;

		err = dom_node_get_previous_sibling(n, &prev);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_OK;
		}

		dom_node_unref(n);
		n = prev;
	}

	if (n != NULL) {
		/** \todo Sort out reference counting */
		dom_node_unref(n);

		*sibling = n;
	}

	return CSS_OK;
}

/**
 * Callback to determine if a node has the given name.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Name to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_name(void *pw, void *node,
		const css_qname *qname, bool *match)
{
	nscss_select_ctx *ctx = pw;
	dom_node *n = node;

	if (lwc_string_isequal(qname->name, ctx->universal, match) ==
			lwc_error_ok && *match == false) {
		dom_string *name;
		dom_exception err;

		err = dom_node_get_node_name(n, &name);
		if (err != DOM_NO_ERR)
			return CSS_OK;

		/* Element names are case insensitive in HTML */
		*match = dom_string_caseless_lwc_isequal(name, qname->name);

		dom_string_unref(name);
	}

	return CSS_OK;
}

/**
 * Callback to determine if a node has the given class.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param name   Name to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_class(void *pw, void *node,
		lwc_string *name, bool *match)
{
	dom_node *n = node;
	dom_exception err;

	/** \todo: Ensure that libdom performs case-insensitive
	 * matching in quirks mode */
	err = dom_element_has_class(n, name, match);

	assert(err == DOM_NO_ERR);

	return CSS_OK;
}

/**
 * Callback to determine if a node has the given id.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param name   Name to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_id(void *pw, void *node,
		lwc_string *name, bool *match)
{
	dom_node *n = node;
	dom_string *attr;
	dom_exception err;

	*match = false;

	/** \todo Assumes an HTML DOM */
	err = dom_html_element_get_id(n, &attr);
	if (err != DOM_NO_ERR)
		return CSS_OK;

	if (attr != NULL) {
		*match = dom_string_lwc_isequal(attr, name);

		dom_string_unref(attr);
	}

	return CSS_OK;
}

/**
 * Callback to determine if a node has an attribute with the given name.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Name to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_attribute(void *pw, void *node,
		const css_qname *qname, bool *match)
{
	nscss_dep_attr(pw, node, qname);
	dom_node *n = node;
	dom_string *name;
	dom_exception err;

	err = nscss_attr_name(qname, &name);
	if (err != DOM_NO_ERR)
		return CSS_NOMEM;

	err = dom_element_has_attribute(n, name, match);
	if (err != DOM_NO_ERR) {
		dom_string_unref(name);
		return CSS_OK;
	}

	dom_string_unref(name);

	return CSS_OK;
}

/**
 * Callback to determine if a node has an attribute with given name and value.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Name to match
 * \param value  Value to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_attribute_equal(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match)
{
	nscss_dep_attr(pw, node, qname);
	dom_node *n = node;
	dom_string *name;
	dom_string *atr_val;
	dom_exception err;

	err = nscss_attr_name(qname, &name);
	if (err != DOM_NO_ERR)
		return CSS_NOMEM;

	err = dom_element_get_attribute(n, name, &atr_val);
	if ((err != DOM_NO_ERR) || (atr_val == NULL)) {
		dom_string_unref(name);
		*match = false;
		return CSS_OK;
	}

	dom_string_unref(name);

	*match = nscss_attr_isequal(qname, atr_val, value);

	dom_string_unref(atr_val);

	return CSS_OK;
}

/**
 * Callback to determine if a node has an attribute with the given name whose
 * value dashmatches that given.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Name to match
 * \param value  Value to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_attribute_dashmatch(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match)
{
	nscss_dep_attr(pw, node, qname);
	dom_node *n = node;
	dom_string *name;
	dom_string *atr_val;
	dom_exception err;

	size_t vlen = lwc_string_length(value);

	if (vlen == 0) {
		*match = false;
		return CSS_OK;
	}

	err = nscss_attr_name(qname, &name);
	if (err != DOM_NO_ERR)
		return CSS_NOMEM;

	err = dom_element_get_attribute(n, name, &atr_val);
	if ((err != DOM_NO_ERR) || (atr_val == NULL)) {
		dom_string_unref(name);
		*match = false;
		return CSS_OK;
	}

	dom_string_unref(name);

	/* check for exact match */
	*match = nscss_attr_isequal(qname, atr_val, value);

	/* check for dashmatch */
	if (*match == false) {
		const char *vdata = lwc_string_data(value);
		const char *data = (const char *) dom_string_data(atr_val);
		size_t len = dom_string_byte_length(atr_val);

		if (len > vlen && data[vlen] == '-' &&
		    nscss_attr_ncmp(qname, data, vdata, vlen) == 0) {
				*match = true;
		}
	}

	dom_string_unref(atr_val);

	return CSS_OK;
}

/**
 * Callback to determine if a node has an attribute with the given name whose
 * value includes that given.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Name to match
 * \param value  Value to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_attribute_includes(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match)
{
	nscss_dep_attr(pw, node, qname);
	dom_node *n = node;
	dom_string *name;
	dom_string *atr_val;
	dom_exception err;
	size_t vlen = lwc_string_length(value);
	const char *p;
	const char *start;
	const char *end;

	*match = false;

	if (vlen == 0) {
		return CSS_OK;
	}

	err = nscss_attr_name(qname, &name);
	if (err != DOM_NO_ERR)
		return CSS_NOMEM;

	err = dom_element_get_attribute(n, name, &atr_val);
	if ((err != DOM_NO_ERR) || (atr_val == NULL)) {
		dom_string_unref(name);
		*match = false;
		return CSS_OK;
	}

	dom_string_unref(name);

	/* check for match */
	start = (const char *) dom_string_data(atr_val);
	end = start + dom_string_byte_length(atr_val);

	for (p = start; p <= end; p++) {
		if (*p == ' ' || *p == '\0') {
			if ((size_t) (p - start) == vlen &&
			    nscss_attr_ncmp(qname, start,
					lwc_string_data(value),
					vlen) == 0) {
				*match = true;
				break;
			}

			start = p + 1;
		}
	}

	dom_string_unref(atr_val);

	return CSS_OK;
}

/**
 * Callback to determine if a node has an attribute with the given name whose
 * value has the prefix given.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Name to match
 * \param value  Value to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_attribute_prefix(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match)
{
	nscss_dep_attr(pw, node, qname);
	dom_node *n = node;
	dom_string *name;
	dom_string *atr_val;
	dom_exception err;

	size_t vlen = lwc_string_length(value);

	if (vlen == 0) {
		*match = false;
		return CSS_OK;
	}

	err = nscss_attr_name(qname, &name);
	if (err != DOM_NO_ERR)
		return CSS_NOMEM;

	err = dom_element_get_attribute(n, name, &atr_val);
	if ((err != DOM_NO_ERR) || (atr_val == NULL)) {
		dom_string_unref(name);
		*match = false;
		return CSS_OK;
	}

	dom_string_unref(name);

	/* check for exact match */
	*match = nscss_attr_isequal(qname, atr_val, value);

	/* check for prefix match */
	if (*match == false) {
		const char *data = (const char *) dom_string_data(atr_val);
		size_t len = dom_string_byte_length(atr_val);

		if ((len >= vlen) &&
		    (nscss_attr_ncmp(qname, data, lwc_string_data(value), vlen) == 0)) {
			*match = true;
		}
	}

	dom_string_unref(atr_val);

	return CSS_OK;
}

/**
 * Callback to determine if a node has an attribute with the given name whose
 * value has the suffix given.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Name to match
 * \param value  Value to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_attribute_suffix(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match)
{
	nscss_dep_attr(pw, node, qname);
	dom_node *n = node;
	dom_string *name;
	dom_string *atr_val;
	dom_exception err;

	size_t vlen = lwc_string_length(value);

	if (vlen == 0) {
		*match = false;
		return CSS_OK;
	}

	err = nscss_attr_name(qname, &name);
	if (err != DOM_NO_ERR)
		return CSS_NOMEM;

	err = dom_element_get_attribute(n, name, &atr_val);
	if ((err != DOM_NO_ERR) || (atr_val == NULL)) {
		dom_string_unref(name);
		*match = false;
		return CSS_OK;
	}

	dom_string_unref(name);

	/* check for exact match */
	*match = nscss_attr_isequal(qname, atr_val, value);

	/* check for prefix match */
	if (*match == false) {
		const char *data = (const char *) dom_string_data(atr_val);
		size_t len = dom_string_byte_length(atr_val);

		const char *start = (char *) data + len - vlen;

		if ((len >= vlen) &&
		    (nscss_attr_ncmp(qname, start, lwc_string_data(value), vlen) == 0)) {
			*match = true;
		}


	}

	dom_string_unref(atr_val);

	return CSS_OK;
}

/**
 * Callback to determine if a node has an attribute with the given name whose
 * value contains the substring given.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param qname  Name to match
 * \param value  Value to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK on success,
 *         CSS_NOMEM on memory exhaustion.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_has_attribute_substring(void *pw, void *node,
		const css_qname *qname, lwc_string *value,
		bool *match)
{
	nscss_dep_attr(pw, node, qname);
	dom_node *n = node;
	dom_string *name;
	dom_string *atr_val;
	dom_exception err;

	size_t vlen = lwc_string_length(value);

	if (vlen == 0) {
		*match = false;
		return CSS_OK;
	}

	err = nscss_attr_name(qname, &name);
	if (err != DOM_NO_ERR)
		return CSS_NOMEM;

	err = dom_element_get_attribute(n, name, &atr_val);
	if ((err != DOM_NO_ERR) || (atr_val == NULL)) {
		dom_string_unref(name);
		*match = false;
		return CSS_OK;
	}

	dom_string_unref(name);

	/* check for a substring match */
	{
		const char *vdata = lwc_string_data(value);
		const char *start = (const char *) dom_string_data(atr_val);
		size_t len = dom_string_byte_length(atr_val);

		*match = false;
		if (len >= vlen) {
			const char *last_start = start + len - vlen;

			if (nscss_attr_caseless(qname)) {
				int c0 = tolower((unsigned char) vdata[0]);
				for (; start <= last_start; start++) {
					if (tolower((unsigned char) *start) ==
							c0 &&
					    strncasecmp(start, vdata,
							vlen) == 0) {
						*match = true;
						break;
					}
				}
			} else {
				*match = memmem(start, len, vdata, vlen) !=
						NULL;
			}
		}
	}

	dom_string_unref(atr_val);

	return CSS_OK;
}

/**
 * Callback to determine if a node is the root node of the document.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_is_root(void *pw, void *node, bool *match)
{
	dom_node *n = node;
	dom_node *parent;
	dom_node_type type;
	dom_exception err;

	err = dom_node_get_parent_node(n, &parent);
	if (err != DOM_NO_ERR) {
		return CSS_NOMEM;
	}

	if (parent != NULL) {
		err = dom_node_get_node_type(parent, &type);

		dom_node_unref(parent);

		if (err != DOM_NO_ERR)
			return CSS_NOMEM;

		if (type != DOM_DOCUMENT_NODE) {
			*match = false;
			return CSS_OK;
		}
	}

	*match = true;

	return CSS_OK;
}

static int
node_count_siblings_check(dom_node *node,
			  bool check_name,
			  dom_string *name)
{
	dom_node_type type;
	int ret = 0;
	dom_exception exc;

	if (node == NULL)
		return 0;

	exc = dom_node_get_node_type(node, &type);
	if ((exc != DOM_NO_ERR) || (type != DOM_ELEMENT_NODE)) {
		return 0;
	}

	if (check_name) {
		dom_string *node_name = NULL;
		exc = dom_node_get_node_name(node, &node_name);

		if ((exc == DOM_NO_ERR) && (node_name != NULL)) {

			if (dom_string_caseless_isequal(name,
							node_name)) {
				ret = 1;
			}
			dom_string_unref(node_name);
		}
	} else {
		ret = 1;
	}

	return ret;
}

/**
 * Callback to count a node's siblings.
 *
 * \param pw         HTML document
 * \param n          DOM node
 * \param same_name  Only count siblings with the same name, or all
 * \param after      Count anteceding instead of preceding siblings
 * \param count      Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a count will contain the number of siblings
 */
css_error node_count_siblings(void *pw, void *n, bool same_name,
		bool after, int32_t *count)
{
	nscss_dep_bits(pw, n, after ? DOM_STYLE_DEP_COUNT_END :
			DOM_STYLE_DEP_COUNT);
	int32_t cnt = 0;
	dom_exception exc;
	dom_string *node_name = NULL;

	if (same_name) {
		dom_node *node = n;
		exc = dom_node_get_node_name(node, &node_name);
		if ((exc != DOM_NO_ERR) || (node_name == NULL)) {
			return CSS_NOMEM;
		}
	}

	if (after) {
		dom_node *node = dom_node_ref(n);
		dom_node *next;

		do {
			exc = dom_node_get_next_sibling(node, &next);
			if ((exc != DOM_NO_ERR))
				break;

			dom_node_unref(node);
			node = next;

			cnt += node_count_siblings_check(node, same_name, node_name);
		} while (node != NULL);
	} else {
		dom_node *node = dom_node_ref(n);
		dom_node *next;

		do {
			exc = dom_node_get_previous_sibling(node, &next);
			if ((exc != DOM_NO_ERR))
				break;

			dom_node_unref(node);
			node = next;

			cnt += node_count_siblings_check(node, same_name, node_name);

		} while (node != NULL);
	}

	if (node_name != NULL) {
		dom_string_unref(node_name);
	}

	*count = cnt;
	return CSS_OK;
}

/**
 * Callback to determine if a node is empty.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node is empty and false otherwise.
 */
css_error node_is_empty(void *pw, void *node, bool *match)
{
	nscss_dep_bits(pw, node, DOM_STYLE_DEP_EMPTY);
	dom_node *n = node, *next;
	dom_exception err;

	*match = true;

	err = dom_node_get_first_child(n, &n);
	if (err != DOM_NO_ERR) {
		return CSS_BADPARM;
	}

	while (n != NULL) {
		dom_node_type ntype;
		err = dom_node_get_node_type(n, &ntype);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_BADPARM;
		}

		/* elements and non-empty text count; comments, processing
		 * instructions and empty text nodes do not */
		if (ntype == DOM_ELEMENT_NODE) {
			*match = false;
			dom_node_unref(n);
			break;
		}
		if (ntype == DOM_TEXT_NODE || ntype == DOM_CDATA_SECTION_NODE) {
			dom_string *v = NULL;
			bool nonempty;
			dom_node_get_node_value(n, &v);
			nonempty = v != NULL && dom_string_byte_length(v) > 0;
			if (v != NULL)
				dom_string_unref(v);
			if (nonempty) {
				*match = false;
				dom_node_unref(n);
				break;
			}
		}

		err = dom_node_get_next_sibling(n, &next);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return CSS_BADPARM;
		}
		dom_node_unref(n);
		n = next;
	}

	return CSS_OK;
}

/**
 * Callback to determine if a node is a linking element.
 *
 * \param pw     HTML document
 * \param n      DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_is_link(void *pw, void *n, bool *match)
{
	dom_node *node = n;
	dom_exception exc;
	dom_string *node_name = NULL;

	exc = dom_node_get_node_name(node, &node_name);
	if ((exc != DOM_NO_ERR) || (node_name == NULL)) {
		return CSS_NOMEM;
	}

	if (dom_string_caseless_lwc_isequal(node_name, corestring_lwc_a)) {
		bool has_href;
		exc = dom_element_has_attribute(node, corestring_dom_href,
				&has_href);
		if ((exc == DOM_NO_ERR) && (has_href)) {
			*match = true;
		} else {
			*match = false;
		}
	} else {
		*match = false;
	}
	dom_string_unref(node_name);

	return CSS_OK;
}

/**
 * Callback to determine if a node is a linking element whose target has been
 * visited.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_is_visited(void *pw, void *node, bool *match)
{
	nscss_select_ctx *ctx = pw;
	nsurl *url;
	nserror error;
	const struct url_data *data;

	dom_exception exc;
	dom_node *n = node;
	dom_string *s = NULL;

	*match = false;

	exc = dom_node_get_node_name(n, &s);
	if ((exc != DOM_NO_ERR) || (s == NULL)) {
		return CSS_NOMEM;
	}

	if (!dom_string_caseless_lwc_isequal(s, corestring_lwc_a)) {
		/* Can't be visited; not ancher element */
		dom_string_unref(s);
		return CSS_OK;
	}

	/* Finished with node name string */
	dom_string_unref(s);
	s = NULL;

	exc = dom_element_get_attribute(n, corestring_dom_href, &s);
	if ((exc != DOM_NO_ERR) || (s == NULL)) {
		/* Can't be visited; not got a URL */
		return CSS_OK;
	}

	/* Make href absolute */
	/* TODO: this duplicates what we do for box->href
	 *       should we put the absolute URL on the dom node? */
	error = nsurl_join(ctx->base_url, dom_string_data(s), &url);

	/* Finished with href string */
	dom_string_unref(s);

	if (error != NSERROR_OK) {
		/* Couldn't make nsurl object */
		return CSS_NOMEM;
	}

	data = urldb_get_url_data(url);

	/* Visited if in the db and has
	 * non-zero visit count */
	if (data != NULL && data->visits > 0)
		*match = true;

	nsurl_unref(url);

	return CSS_OK;
}

/**
 * Callback to determine if a node is currently being hovered over.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
/* touch hover: each document's hovered element and its ancestors */
#define NSCSS_HOVER_SLOTS 8
#define NSCSS_HOVER_DEPTH 48
static struct nscss_hover_slot {
	const void *owner;
	dom_node *chain[NSCSS_HOVER_DEPTH];
	unsigned int n;
} nscss_hover_slots[NSCSS_HOVER_SLOTS];
static unsigned int nscss_hover_used;

/** n starts or stops being hovered, unless other is inside it as well */
static void nscss_hover_mark(dom_node *n, dom_node *other)
{
	bool in = false;

	if ((*dom_node_style_bits(n) & DOM_STYLE_DEP_HOVER) == 0)
		return;
	if (other != NULL)
		dom_node_ref(other);
	while (other != NULL && !in) {
		dom_node *up = NULL;
		in = other == n;
		if (html_flat_parent(other, &up) != DOM_NO_ERR)
			up = NULL;
		dom_node_unref(other);
		other = up;
	}
	if (other != NULL)
		dom_node_unref(other);
	if (!in)
		dom_node_style_mark(n, DOM_STYLE_AGAIN);
}

/* exported interface documented in css/select.h */
void nscss_hover_set(const void *owner, dom_node *node)
{
	struct nscss_hover_slot *slot = NULL, *free_slot = NULL;
	unsigned int i;
	dom_node *was = NULL;	/* hovered before, innermost */

	css_has_cache_clear();

	for (i = 0; i < NSCSS_HOVER_SLOTS; i++) {
		if (nscss_hover_slots[i].owner == owner)
			slot = &nscss_hover_slots[i];
		else if (nscss_hover_slots[i].owner == NULL && free_slot == NULL)
			free_slot = &nscss_hover_slots[i];
	}
	if (slot != NULL) {
		if (slot->n > 0)
			was = dom_node_ref(slot->chain[0]);
		for (i = 0; i < slot->n; i++) {
			nscss_hover_mark(slot->chain[i], node);
			dom_node_unref(slot->chain[i]);
		}
		slot->n = 0;
		if (node == NULL) {
			if (was != NULL)
				dom_node_unref(was);
			slot->owner = NULL;
			nscss_hover_used--;
			return;
		}
	} else {
		if (node == NULL || free_slot == NULL)
			return;
		slot = free_slot;
		slot->owner = owner;
		slot->n = 0;
		nscss_hover_used++;
	}
	dom_node_ref(node);
	while (node != NULL && slot->n < NSCSS_HOVER_DEPTH) {
		dom_node *parent = NULL;
		dom_node_type type;
		if (dom_node_get_node_type(node, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE) {
			nscss_hover_mark(node, was);
			slot->chain[slot->n++] = node;	/* keeps the ref */
		} else {
			dom_node_unref(node);
		}
		if (html_flat_parent(node, &parent) != DOM_NO_ERR)
			parent = NULL;
		node = parent;
	}
	if (node != NULL)
		dom_node_unref(node);
	if (was != NULL)
		dom_node_unref(was);
}

/* what has the focus in each document, and what that is inside of (kept, as it
 * may be taken out of the document) */
static struct nscss_focus_slot {
	const void *owner;
	dom_node **chain;	/* innermost first, with references */
	unsigned int n;
	bool visible;		/* show it (:focus-visible) */
} nscss_focus_slots[NSCSS_HOVER_SLOTS];
/* has a selector asked for :focus or :focus-visible? */
static bool nscss_focus_asked;

static bool nscss_focus_in(dom_node *const *chain, unsigned int n,
		const dom_node *node)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		if (chain[i] == node)
			return true;
	return false;
}

/** is the focus on n (or, with within, inside it)? */
static bool nscss_focus_on(dom_node *n, bool within)
{
	unsigned int i;

	for (i = 0; i < NSCSS_HOVER_SLOTS; i++) {
		const struct nscss_focus_slot *s = &nscss_focus_slots[i];
		if (nscss_focus_in(s->chain, within ? s->n : s->n > 0, n))
			return true;
	}
	return false;
}

/** mark what asked about the focus in a, but not what is in b as well */
static bool nscss_focus_mark(dom_node **a, unsigned int na,
		dom_node **b, unsigned int nb)
{
	unsigned int i;
	bool marked = false;

	for (i = 0; i < na; i++) {
		if (!(i == 0 && nscss_focus_asked) &&
		    ((*dom_node_style_bits(a[i]) & DOM_STYLE_DEP_FOCUS) == 0 ||
		     nscss_focus_in(b, nb, a[i])))
			continue;
		dom_node_style_mark(a[i], DOM_STYLE_AGAIN);
		marked = true;
	}
	return marked;
}

/* exported interface documented in css/select.h */
bool nscss_focus_set(const void *owner, dom_node *node, bool visible)
{
	struct nscss_focus_slot *slot = NULL;
	dom_node **was, **now = NULL;
	unsigned int i, nwas, n = 0, cap = 0;
	bool marked;

	for (i = 0; i < NSCSS_HOVER_SLOTS; i++) {
		if (nscss_focus_slots[i].owner == owner) {
			slot = &nscss_focus_slots[i];
			break;
		}
		if (nscss_focus_slots[i].owner == NULL && slot == NULL)
			slot = &nscss_focus_slots[i];
	}
	if (slot == NULL || (slot->n > 0 ? slot->chain[0] : NULL) == node)
		return false;
	css_has_cache_clear();
	was = slot->chain;
	nwas = slot->n;

	if (node != NULL)
		dom_node_ref(node);
	while (node != NULL) {
		dom_node *up = NULL;
		dom_node_type t;

		if (html_flat_parent(node, &up) != DOM_NO_ERR)
			up = NULL;
		if (dom_node_get_node_type(node, &t) == DOM_NO_ERR &&
		    t == DOM_ELEMENT_NODE) {
			if (n == cap) {
				dom_node **more = realloc(now,
						(cap + 32) * sizeof(*now));
				if (more == NULL) {
					dom_node_unref(node);
					if (up != NULL)
						dom_node_unref(up);
					break;
				}
				now = more;
				cap += 32;
			}
			now[n++] = node;	/* keeps the reference */
		} else {
			dom_node_unref(node);
		}
		node = up;
	}
	slot->owner = n > 0 ? owner : NULL;
	slot->chain = now;
	slot->n = n;
	slot->visible = visible;
	marked = nscss_focus_mark(was, nwas, now, n);
	marked = nscss_focus_mark(now, n, was, nwas) || marked;
	for (i = 0; i < nwas; i++)
		dom_node_unref(was[i]);
	free(was);
	return marked;
}

/* exported interface documented in css/select.h */
void nscss_focus_check(const void *owner)
{
	unsigned int i;

	for (i = 0; i < NSCSS_HOVER_SLOTS; i++) {
		struct nscss_focus_slot *s = &nscss_focus_slots[i];
		dom_node *n, *up = NULL;
		dom_node_type t = DOM_ELEMENT_NODE;

		if (s->owner != owner || s->n == 0)
			continue;
		n = dom_node_ref(s->chain[0]);
		while (n != NULL) {
			up = NULL;
			if (html_composed_parent(n, &up) != DOM_NO_ERR)
				up = NULL;
			if (up == NULL)
				dom_node_get_node_type(n, &t);
			dom_node_unref(n);
			n = up;
		}
		if (t != DOM_DOCUMENT_NODE)
			nscss_focus_set(owner, NULL, false);
		return;
	}
}

/* exported interface documented in css/select.h */
bool nscss_hover_contains(const void *owner, dom_node *node)
{
	unsigned int i, j;
	for (i = 0; i < NSCSS_HOVER_SLOTS; i++) {
		if (nscss_hover_slots[i].owner != owner)
			continue;
		for (j = 0; j < nscss_hover_slots[i].n; j++)
			if (nscss_hover_slots[i].chain[j] == node)
				return true;
	}
	return false;
}

css_error node_is_hover(void *pw, void *node, bool *match)
{
	nscss_dep_bits(pw, node, DOM_STYLE_DEP_HOVER);
	unsigned int i, j;

	*match = false;
	if (nscss_hover_used == 0)
		return CSS_OK;
	/* a touch screen has no pointer: the element last tapped (and its
	 * ancestors) are hovered, as in mobile browsers */
	for (i = 0; i < NSCSS_HOVER_SLOTS; i++)
		for (j = 0; j < nscss_hover_slots[i].n; j++)
			if (nscss_hover_slots[i].chain[j] == node) {
				*match = true;
				return CSS_OK;
			}
	return CSS_OK;
}

/**
 * Callback to determine if a node is currently activated.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_is_active(void *pw, void *node, bool *match)
{
	/** \todo Support active nodes */

	*match = false;

	return CSS_OK;
}

/**
 * Callback to determine if a node has the input focus.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_is_focus(void *pw, void *node, bool *match)
{
	(void) pw;
	*match = nscss_focus_on(node, false);
	return CSS_OK;
}

/**
 * Callback to determine if a node is enabled.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match with contain true if the node is enabled and false otherwise.
 */
css_error node_is_enabled(void *pw, void *node, bool *match)
{
	char tag[16];

	nscss_html_name(node, tag, sizeof tag);
	*match = nscss_is_form_control(tag) && !nscss_is_disabled(node, tag);
	return CSS_OK;
}

/**
 * Callback to determine if a node is disabled.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match with contain true if the node is disabled and false otherwise.
 */
css_error node_is_disabled(void *pw, void *node, bool *match)
{
	char tag[16];

	nscss_html_name(node, tag, sizeof tag);
	*match = nscss_is_form_control(tag) && nscss_is_disabled(node, tag);
	return CSS_OK;
}

/**
 * Callback to determine if a node is checked.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match with contain true if the node is checked and false otherwise.
 */
css_error node_is_checked(void *pw, void *node, bool *match)
{
	nscss_dep_bits(pw, node, DOM_STYLE_DEP_STATE);
	char tag[16];

	*match = false;
	nscss_html_name(node, tag, sizeof tag);
	if (strcmp(tag, "input") == 0) {
		/* checkedness, which script and clicks change, not the
		 * checked attribute */
		bool c = false;
		dom_string *ty = NULL;
		bool box = false;
		if (dom_element_get_attribute(node, corestring_dom_type, &ty) ==
				DOM_NO_ERR && ty != NULL) {
			box = dom_string_caseless_lwc_isequal(ty,
					corestring_lwc_checkbox) ||
				dom_string_caseless_lwc_isequal(ty,
					corestring_lwc_radio);
			dom_string_unref(ty);
		}
		if (box && dom_html_input_element_get_checked(
				(dom_html_input_element *)node, &c) == DOM_NO_ERR)
			*match = c;
	} else if (strcmp(tag, "option") == 0) {
		bool sel = false;
		if (dom_html_option_element_get_selected(
				(dom_html_option_element *)node, &sel) == DOM_NO_ERR)
			*match = sel;
	}
	return CSS_OK;
}

/* have any of the states that typing changes been asked for? */
static bool nscss_state_asked;

/* exported function documented in content/handlers/css/select.h */
unsigned int nscss_form_state(struct dom_node *node)
{
	static const char *const nobox[] = { "checkbox", "radio", "button",
		"submit", "reset", "image", "hidden", "file", "range",
		"color", NULL };
	char tag[16], type[16] = "text";
	dom_string *s = NULL;
	unsigned int st = 0;
	bool input, empty = true, box = true, email = false, url = false;
	bool ro, required;
	int i;

	nscss_html_name(node, tag, sizeof tag);
	input = strcmp(tag, "input") == 0;
	if (!input && strcmp(tag, "textarea") != 0 &&
	    strcmp(tag, "select") != 0)
		return strcmp(tag, "button") == 0 ?
				NSCSS_STATE_VALID : 0;

	if (input && dom_element_get_attribute(node, corestring_dom_type,
			&s) == DOM_NO_ERR && s != NULL) {
		size_t l = dom_string_byte_length(s);
		if (l > 0 && l < sizeof type) {
			memcpy(type, dom_string_data(s), l);
			type[l] = 0;
		}
		dom_string_unref(s);
		s = NULL;
	}
	for (i = 0; input && nobox[i] != NULL; i++)
		if (strcasecmp(type, nobox[i]) == 0)
			box = false;
	email = input && strcasecmp(type, "email") == 0;
	url = input && strcasecmp(type, "url") == 0;
	ro = nscss_has_attr(node, corestring_dom_readonly);
	required = nscss_has_attr(node, corestring_dom_required) &&
			strcasecmp(type, "hidden") != 0;

	if (strcasecmp(type, "checkbox") == 0 ||
	    strcasecmp(type, "radio") == 0) {
		bool c = false;
		dom_html_input_element_get_checked(
				(dom_html_input_element *) node, &c);
		empty = !c;
	} else if (tag[0] == 's') {
		dom_html_select_element_get_value(
				(dom_html_select_element *) node, &s);
	} else if (tag[0] == 't') {
		dom_html_text_area_element_get_value(
				(dom_html_text_area_element *) node, &s);
	} else {
		dom_html_input_element_get_value(
				(dom_html_input_element *) node, &s);
	}
	if (s != NULL)
		empty = dom_string_byte_length(s) == 0;

	st |= required ? NSCSS_STATE_REQUIRED : NSCSS_STATE_OPTIONAL;
	if (tag[0] != 's' && box) {
		if (empty && nscss_has_attr(node, corestring_dom_placeholder))
			st |= NSCSS_STATE_PLACEHOLDER;
		if (!ro && !nscss_is_disabled(node, tag))
			st |= NSCSS_STATE_WRITABLE;
	}
	if (!ro && !nscss_is_disabled(node, tag) &&
	    strcasecmp(type, "hidden") != 0 &&
	    strcasecmp(type, "reset") != 0 &&
	    strcasecmp(type, "button") != 0) {
		bool bad = required && empty;
		if (!empty && email && s != NULL) {
			const char *v = dom_string_data(s);
			size_t l = dom_string_byte_length(s);
			const char *at = memchr(v, '@', l);
			bad = at == NULL || at == v || at + 1 == v + l ||
				memchr(v, ' ', l) != NULL ||
				memchr(at + 1, '@', v + l - at - 1) != NULL;
		} else if (!empty && url && s != NULL) {
			bad = memchr(dom_string_data(s), ':',
					dom_string_byte_length(s)) == NULL;
		}
		st |= bad ? NSCSS_STATE_INVALID : NSCSS_STATE_VALID;
	}
	if (s != NULL)
		dom_string_unref(s);
	return st;
}

/* exported function documented in content/handlers/css/select.h */
bool nscss_form_state_used(void)
{
	return nscss_state_asked;
}

/**
 * Callback for the state pseudo-classes libcss does not know itself.
 */
css_error node_has_state(void *pw, void *node, lwc_string *state, bool *match)
{
	static const struct { const char *name; unsigned int bit; } names[] = {
		{ "placeholder-shown", NSCSS_STATE_PLACEHOLDER },
		{ "required", NSCSS_STATE_REQUIRED },
		{ "optional", NSCSS_STATE_OPTIONAL },
		{ "read-write", NSCSS_STATE_WRITABLE },
		{ "valid", NSCSS_STATE_VALID },
		{ "invalid", NSCSS_STATE_INVALID },
	};
	const char *n = lwc_string_data(state);
	size_t l = lwc_string_length(state), i;

	*match = false;
	if (l >= 5 && strncasecmp(n, "focus", 5) == 0) {
		if (l == 12) {		/* -within */
			nscss_dep_bits(pw, node, DOM_STYLE_DEP_FOCUS);
			*match = nscss_focus_on(node, true);
			return CSS_OK;
		}
		nscss_dep_bits(pw, node, 0);
		nscss_focus_asked = true;
		*match = nscss_focus_on(node, false);
		if (l == 13 && *match)	/* -visible */
			for (i = 0; i < NSCSS_HOVER_SLOTS; i++)
				if (nscss_focus_slots[i].n > 0 &&
				    nscss_focus_slots[i].chain[0] == node)
					*match = nscss_focus_slots[i].visible;
		return CSS_OK;
	}
	nscss_dep_bits(pw, node, DOM_STYLE_DEP_STATE);
	/* (default.css: what is on a page that asked for a dark canvas) */
	if (l == 7 && memcmp(n, "ns-dark", 7) == 0) {
		const nscss_select_ctx *sc = pw;
		*match = sc->parent_style != NULL &&
				css_computed_color_scheme(sc->parent_style) ==
				CSS_COLOR_SCHEME_DARK;
		return CSS_OK;
	}
	if (l == 8 && strncasecmp(n, "any-link", 8) == 0)
		return node_is_link(pw, node, match);
	if (l == 9 && strncasecmp(n, "read-only", 9) == 0) {
		*match = (nscss_form_state(node) & NSCSS_STATE_WRITABLE) == 0;
		return CSS_OK;
	}
	for (i = 0; i < NOF_ELEMENTS(names); i++) {
		if (strlen(names[i].name) != l ||
		    strncasecmp(names[i].name, n, l) != 0)
			continue;
		if (names[i].bit & NSCSS_STATE_TYPED)
			nscss_state_asked = true;
		*match = (nscss_form_state(node) & names[i].bit) != 0;
		break;
	}
	/* the others never match: nothing is filled in by itself, shown
	 * full screen, or marked as wrong before it was sent */
	return CSS_OK;
}

/**
 * Callback to determine if a node is the target of the document URL.
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match with contain true if the node matches and false otherwise.
 */
css_error node_is_target(void *pw, void *node, bool *match)
{
	/** \todo Support target */

	*match = false;

	return CSS_OK;
}

/**
 * Callback to determine if a node has the given language
 *
 * \param pw     HTML document
 * \param node   DOM node
 * \param lang   Language specifier to match
 * \param match  Pointer to location to receive result
 * \return CSS_OK.
 *
 * \post \a match will contain true if the node matches and false otherwise.
 */
css_error node_is_lang(void *pw, void *node,
		lwc_string *lang, bool *match)
{
	dom_node *n = dom_node_ref(node), *up;
	dom_string *a = nscss_dstr(&ds_lang, "lang");

	*match = false;
	/* the nearest lang attribute decides: equal to lang, or lang
	 * followed by '-', case-insensitively */
	while (n != NULL) {
		dom_node_type t;
		dom_string *v = NULL;
		if (dom_node_get_node_type(n, &t) == DOM_NO_ERR &&
		    t == DOM_ELEMENT_NODE && a != NULL &&
		    dom_element_get_attribute(n, a, &v) == DOM_NO_ERR &&
		    v != NULL) {
			size_t vl = dom_string_byte_length(v);
			size_t ll = lwc_string_length(lang);
			const char *vd = dom_string_data(v);
			if (vl >= ll && strncasecmp(vd, lwc_string_data(lang), ll) == 0 &&
			    (vl == ll || vd[ll] == '-'))
				*match = true;
			dom_string_unref(v);
			dom_node_unref(n);
			return CSS_OK;
		}
		up = NULL;
		dom_node_get_parent_node(n, &up);
		dom_node_unref(n);
		n = up;
	}
	return CSS_OK;
}

/**
 * Callback to retrieve the User-Agent defaults for a CSS property.
 *
 * \param pw        HTML document
 * \param property  Property to retrieve defaults for
 * \param hint      Pointer to hint object to populate
 * \return CSS_OK       on success,
 *         CSS_INVALID  if the property should not have a user-agent default.
 */
css_error ua_default_for_property(void *pw, uint32_t property, css_hint *hint)
{
	if (property == CSS_PROP_COLOR) {
		hint->data.color = 0xff000000;
		hint->status = CSS_COLOR_COLOR;
	} else if (property == CSS_PROP_FONT_FAMILY) {
		hint->data.strings = NULL;
		switch (nsoption_int(font_default)) {
		case PLOT_FONT_FAMILY_SANS_SERIF:
			hint->status = CSS_FONT_FAMILY_SANS_SERIF;
			break;
		case PLOT_FONT_FAMILY_SERIF:
			hint->status = CSS_FONT_FAMILY_SERIF;
			break;
		case PLOT_FONT_FAMILY_MONOSPACE:
			hint->status = CSS_FONT_FAMILY_MONOSPACE;
			break;
		case PLOT_FONT_FAMILY_CURSIVE:
			hint->status = CSS_FONT_FAMILY_CURSIVE;
			break;
		case PLOT_FONT_FAMILY_FANTASY:
			hint->status = CSS_FONT_FAMILY_FANTASY;
			break;
		}
	} else if (property == CSS_PROP_QUOTES) {
		/** \todo Not exactly useful :) */
		hint->data.strings = NULL;
		hint->status = CSS_QUOTES_NONE;
	} else if (property == CSS_PROP_VOICE_FAMILY) {
		/** \todo Fix this when we have voice-family done */
		hint->data.strings = NULL;
		hint->status = 0;
	} else {
		return CSS_INVALID;
	}

	return CSS_OK;
}

#ifdef __webos__
#ifdef NS_STALL
unsigned int nscss_cleared;
#endif
/** forget the style selected for one element */
static void nscss_clear_node(dom_node *n)
{
	void *old = NULL;

#ifdef NS_STALL
	nscss_cleared++;
#endif
	if (dom_node_set_user_data(n,
			corestring_dom___ns_key_libcss_node_data,
			NULL, NULL, &old) == DOM_NO_ERR && old != NULL) {
		/* remember what container it was: see nscss_container_now */
		uint32_t *b = dom_node_style_bits(n);
		*b = (*b & (NSCSS_WAS_KNOWN - 1)) | NSCSS_WAS_KNOWN |
			(css_node_data_container(old) << NSCSS_WAS_SHIFT);
		css_libcss_node_data_handler(&selection_handler,
				CSS_NODE_DELETED, NULL, n, NULL, old);
	}
}

/** forget the styles of the elements in n that asked about a container,
 * except of itself */
static void nscss_container_outdated(dom_node *n, const dom_node *itself)
{
	dom_node *e = dom_node_ref(n), *x;

	while (e != NULL) {
		dom_node *s = (dom_node *) dom_node_shadow_root(e);

		if (e != itself && (*dom_node_style_bits(e) & DOM_STYLE_DEP_CQ))
			nscss_clear_node(e);
		for (s = s != NULL ? nscss_next_element(s, true) : NULL;
		     s != NULL; s = x) {
			nscss_container_outdated(s, itself);
			x = nscss_next_element(s, false);
			dom_node_unref(s);
		}
		x = nscss_next_element(e, true);
		while (x == NULL && e != n) {
			dom_node *up = NULL;
			x = nscss_next_element(e, false);
			if (x != NULL)
				break;
			dom_node_get_parent_node(e, &up);
			dom_node_unref(e);
			e = up;
			if (e == NULL)
				return;
		}
		dom_node_unref(e);
		e = x;
	}
}

/** n, whose style alone was forgotten, has one again: if it makes another
 * container of it, the styles inside that asked for one are outdated */
static void nscss_container_now(dom_node *n, void *nd)
{
	uint32_t *b = dom_node_style_bits(n), was = *b;
	dom_node *top = n;

	*b &= NSCSS_WAS_KNOWN - 1;
	if ((was & NSCSS_WAS_KNOWN) == 0 ||
	    (was >> NSCSS_WAS_SHIFT) == css_node_data_container(nd))
		return;
	/* (what is slotted into its shadow tree is inside it as well) */
	while (dom_node_containing_shadow(top) != NULL)
		top = dom_node_shadow_host(dom_node_containing_shadow(top));
	nscss_container_outdated(top, n);
}

/* exported function documented in css/select.h */
void nscss_webos_clear_node_data(struct dom_node *root)
{
	dom_node *n, *x;

	if (root == NULL)
		return;
	n = dom_node_ref(root);
	while (n != NULL) {
		dom_node_type type;
		if (dom_node_shadow_root(n) != NULL)
			nscss_webos_clear_node_data((struct dom_node *)
					dom_node_shadow_root(n));
		if (*dom_node_style_bits(n) & DOM_STYLE_CLASS)
			free(nscss_take_names(n));
		*dom_node_style_bits(n) &= ~DOM_STYLE_DIRTY;
		if (dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE) {
			nscss_clear_node(n);
		}
		/* next in document order below root */
		x = NULL;
		dom_node_get_first_child(n, &x);
		if (x != NULL) {
			dom_node_unref(n);
			n = x;
			continue;
		}
		while (n != NULL && n != root) {
			x = NULL;
			dom_node_get_next_sibling(n, &x);
			if (x != NULL) {
				dom_node_unref(n);
				n = x;
				break;
			}
			dom_node_get_parent_node(n, &x);
			dom_node_unref(n);
			n = x;
		}
		if (n == root) {
			dom_node_unref(n);
			n = NULL;
		}
	}
}

/** frees the names of classes noted for an element */
static void nscss_names_handler(dom_node_operation operation,
		dom_string *key, void *data, struct dom_node *src,
		struct dom_node *dst)
{
	(void) key;
	(void) src;
	(void) dst;
	if (operation == DOM_NODE_DELETED)
		free(data);
}

/** is one of the classes among the space separated? */
static bool nscss_class_in(lwc_string *c, const char *v, const char *end)
{
	size_t l = lwc_string_length(c);

	while (v < end) {
		const char *w = v;
		while (v < end && !isspace((unsigned char) *v))
			v++;
		if ((size_t) (v - w) == l &&
		    strncmp(w, lwc_string_data(c), l) == 0)
			return true;
		v++;
	}
	return false;
}

/** an element is about to have other classes: note which came and went */
static bool nscss_class_change(dom_node *e, lwc_string **old, uint32_t n_old,
		dom_string *value)
{
	struct css_names *names = NULL;
	const char *v = "", *end, *w;
	void *was = NULL;
	uint32_t i;

	if (dom_node_get_user_data(e, corestring_dom___ns_key_changed_names,
			(void *) &names) != DOM_NO_ERR)
		return false;
	if (names == NULL) {
		names = calloc(1, sizeof(*names));
		if (names == NULL)
			return false;
		if (dom_node_set_user_data(e,
				corestring_dom___ns_key_changed_names, names,
				nscss_names_handler, &was) != DOM_NO_ERR) {
			free(names);
			return false;
		}
	}
	if (value != NULL)
		v = dom_string_data(value);
	end = value != NULL ? v + dom_string_byte_length(value) : v;
	for (i = 0; i < n_old; i++)
		if (!nscss_class_in(old[i], v, end) &&
		    css_names_add(names, old[i]) != CSS_OK)
			return false;
	while (v < end) {
		lwc_string *c;
		css_error error = CSS_OK;
		w = v;
		while (v < end && !isspace((unsigned char) *v))
			v++;
		if (v > w) {
			if (lwc_intern_string(w, v - w, &c) != lwc_error_ok)
				return false;
			for (i = 0; i < n_old; i++)
				if (old[i] == c)
					break;
			if (i == n_old)
				error = css_names_add(names, c);
			lwc_string_unref(c);
			if (error != CSS_OK)
				return false;
		}
		v++;
	}
	return true;
}

/** the names noted for an element, to be freed */
static struct css_names *nscss_take_names(dom_node *e)
{
	void *names = NULL;

	dom_node_set_user_data(e, corestring_dom___ns_key_changed_names,
			NULL, NULL, &names);
	return names;
}

/** did selecting n's style look as far up as this? */
static bool nscss_reached(dom_node *n, uint8_t up, uint8_t up_end)
{
	void *nd = NULL;
	const uint8_t *r;

	if (up == 0 && up_end == 0)
		return false;
	get_libcss_node_data(NULL, n, &nd);
	if (nd == NULL)
		return false;
	r = css_node_data_client(nd);
	return (up != 0 && r[0] >= up) || (up_end != 0 && r[1] >= up_end);
}

/** elements around those looked at whose classes changed */
struct nscss_names_list {
	const struct css_names *names;
	const struct nscss_names_list *next;
};

/** did n's style depend on any of these? */
static bool nscss_asked_names(dom_node *n, const struct nscss_names_list *l)
{
	void *nd = NULL;

	if (l == NULL)
		return false;
	get_libcss_node_data(NULL, n, &nd);
	for (; nd != NULL && l != NULL; l = l->next)
		if (css_node_data_asked_names(nd, l->names))
			return true;
	return false;
}

#ifdef NS_STALL
/** Diagnostic: what made elements be styled again, if they are many */
static void nscss_why(dom_node *n, const char *why, unsigned int b)
{
	dom_nodelist *l = NULL;
	dom_string *nm = NULL, *cl = NULL;
	uint32_t len = 0;

	dom_string_create((const uint8_t *) "*", 1, &nm);
	dom_element_get_elements_by_tag_name((dom_element *) n, nm, &l);
	dom_string_unref(nm);
	nm = NULL;
	if (l != NULL) {
		dom_nodelist_get_length(l, &len);
		dom_nodelist_unref(l);
	}
	if (len < 30)
		return;
	dom_node_get_node_name(n, &nm);
	dom_element_get_attribute(n, corestring_dom_class, &cl);
	fprintf(stderr, "RESTYLE %s %u in %s .%.60s bits %x\n", why, len,
			dom_string_data(nm), cl ? dom_string_data(cl) : "", b);
}
#else
#define nscss_why(n, why, b) do { } while (0)
#endif

/** the next element sibling of n, or its first element child; a reference */
static dom_node *nscss_next_element(dom_node *n, bool child)
{
	dom_node *x = NULL, *next;
	dom_node_type type;

	if (child)
		dom_node_get_first_child(n, &x);
	else
		dom_node_get_next_sibling(n, &x);
	while (x != NULL && (dom_node_get_node_type(x, &type) != DOM_NO_ERR ||
			     type != DOM_ELEMENT_NODE)) {
		next = NULL;
		dom_node_get_next_sibling(x, &next);
		dom_node_unref(x);
		x = next;
	}
	return x;
}

/**
 * Forget the styles that changes inside parent can have affected.
 *
 * \param parent  has the bits CHILDREN, SUB and SUB_INLINE to go by
 * \param cq      the size of some container changed
 * \param names   classes that elements around it gained or lost
 * \param up      nscss_reach_of() the innermost element around it that there
 *                is another answer about, or 0
 * \param up_end  the same for answers about what comes after it
 * \param depth   how many nodes parent is inside of, less one
 */
static void nscss_restyle_children(dom_node *parent, bool cq, uint8_t up,
		uint8_t up_end,
		const struct nscss_names_list *names,
		int depth)
{
	bool prior = false;	/* a sibling so far differs, or went */
	bool before = false;	/* ... or came: other counts from here on */
	unsigned int after = 0;	/* places where nodes after them came, went */
	dom_node *n = NULL, *next;

	*dom_node_style_bits(parent) &= ~DOM_STYLE_DIRTY;
	dom_node_get_first_child(parent, &n);
	while (n != NULL) {
		if (*dom_node_style_bits(n) & DOM_STYLE_NEW_NEXT)
			after++;
		next = NULL;
		dom_node_get_next_sibling(n, &next);
		dom_node_unref(n);
		n = next;
	}

	dom_node_get_first_child(parent, &n);
	while (n != NULL) {
		uint32_t b = *dom_node_style_bits(n);
		dom_node_type type = DOM_NODE_TYPE_COUNT;
		/* another answer about it, for selectors asking that */
		bool again = (b & DOM_STYLE_AGAIN) ||
				((b & DOM_STYLE_CLASS) && nscss_class_attr) ||
				((b & DOM_STYLE_DEP_EMPTY) &&
				 (b & DOM_STYLE_CHILDREN));

		if (b & DOM_STYLE_NEW_PREV)
			prior = before = true;
		dom_node_get_node_type(n, &type);
		if (type != DOM_ELEMENT_NODE) {
			*dom_node_style_bits(n) &= ~DOM_STYLE_DIRTY;
		} else {
			bool end = (b & DOM_STYLE_DEP_COUNT_END) && after > 0;
			bool self = again ||
				((b & DOM_STYLE_DEP_PREV) && prior) ||
				((b & DOM_STYLE_DEP_COUNT) && before);

			uint8_t below = self && (b & DOM_STYLE_DEP_BELOW) ?
					nscss_reach_of(depth + 2) : up;
			uint8_t below_end = end && (b & DOM_STYLE_DEP_BELOW) ?
					nscss_reach_of(depth + 2) : up_end;
			struct nscss_names_list own = { NULL, names };
			const struct nscss_names_list *in = names;
			struct css_names *mine = (b & DOM_STYLE_CLASS) ?
					nscss_take_names(n) : NULL;

			if (mine != NULL) {
				own.names = mine;
				in = &own;
			}

			if ((b & DOM_STYLE_CHANGED) || depth > 1000) {
#ifdef NS_STALL
				nscss_stat[8]++;
#endif
				/* the styles inside may depend on it */
				nscss_why(n, "changed", b);
				nscss_webos_clear_node_data(n);
			} else {
				if (self || end || (b & (DOM_STYLE_INLINE |
						  DOM_STYLE_CLASS)) ||
				    nscss_asked_names(n, names) ||
				    (cq && (b & DOM_STYLE_DEP_CQ)) ||
				    nscss_reached(n, up, up_end)) {
#ifdef NS_STALL
					nscss_stat[again ? 3 : self ? 4 :
						(b & DOM_STYLE_INLINE) ? 5 :
						(cq && (b & DOM_STYLE_DEP_CQ)) ?
						6 : 7]++;
#endif
					nscss_clear_node(n);
				}
				if (cq || below != 0 || below_end != 0 || in != NULL ||
				    (b & DOM_STYLE_DIRTY))
					nscss_restyle_children(n, cq, below,
							below_end, in,
							depth + 1);
			}
			free(mine);
		}
		if (again || (b & (DOM_STYLE_CHANGED | DOM_STYLE_CLASS)))
			prior = true;
		if (b & DOM_STYLE_NEW_NEXT)
			after--;
		next = NULL;
		dom_node_get_next_sibling(n, &next);
		dom_node_unref(n);
		n = next;
	}
}

/** ask the :has() again that something changed inside of (or after), and
 * mark the elements that have another answer; false if not all are known */
static bool nscss_has_recheck(nscss_select_ctx *ctx)
{
	html_content *html = ctx->html;
	css_select_ctx *own = ctx->ctx;
	struct nscss_has *t = html->webos_has;
	unsigned int i;

	if (t == NULL)
		return true;
	if (t->full)
		return false;
	css_has_cache_clear();
	for (i = 0; i < NSCSS_HAS_SLOTS; i++) {
		dom_node *n = t->a[i].node;
		uint32_t b;
		bool match = false;

		if (n == NULL)
			continue;
		b = *dom_node_style_bits(n);
		if ((b & (DOM_STYLE_SUB | DOM_STYLE_CHILDREN |
			  DOM_STYLE_DEP_HAS_NEXT)) == 0)
			continue;
		ctx->ctx = own;
		nscss_scope_begin(ctx, n);
		if (css_select_has_again(ctx->ctx, n, t->a[i].list,
				&html->unit_len_ctx, &html->media,
				&selection_handler, ctx, &match) != CSS_OK)
			return false;
		if (match != t->a[i].match) {
			t->a[i].match = match;
			dom_node_style_mark(n, DOM_STYLE_AGAIN);
			nscss_why(n, "has", match);
		}
	}
	ctx->ctx = own;
	return true;
}

/** forget the styles of what the rules of new sheets match */
static void nscss_restyle_sheets(nscss_select_ctx *ctx, dom_node *root,
		css_stylesheet *const *sheets, unsigned int n_sheets)
{
	html_content *html = ctx->html;
	dom_node *n = dom_node_ref(root), *x;

	while (n != NULL) {
		void *nd = NULL;
		bool match = false;
		unsigned int i;

		get_libcss_node_data(ctx, n, &nd);
		if (nd != NULL) {
			WEBOS_BUSY();
			html_cq_begin(html, n);
			nscss_scope_begin(ctx, n);
			nscss_selecting = n;
			for (i = 0; i < n_sheets && !match; i++) {
				bool cq = false;
				if (css_select_sheet_matches(ctx->ctx,
						sheets[i], n,
						&html->unit_len_ctx,
						&html->media,
						&selection_handler, ctx,
						&match, &cq) != CSS_OK)
					match = true;
				if (cq)
					*dom_node_style_bits(n) |=
							DOM_STYLE_DEP_CQ;
			}
			html_cq_end();
			nscss_note_reach(nd);
			if (match)
				nscss_clear_node(n);
#ifdef NS_STALL
			nscss_stat[9] += match;
#endif
		}
		x = nscss_next_element(n, true);
		while (x == NULL && n != root) {
			dom_node *up = NULL;
			x = nscss_next_element(n, false);
			if (x != NULL)
				break;
			dom_node_get_parent_node(n, &up);
			dom_node_unref(n);
			n = up;
			if (n == NULL)
				return;
		}
		dom_node_unref(n);
		n = x;
	}
}

/** forget the styles of what is in the slots of host's shadow tree */
static void nscss_clear_slotted(dom_node *host)
{
	dom_node *n = nscss_next_element(host, true), *x;

	while (n != NULL) {
		dom_node *outer = dom_node_shadow_host(
				dom_node_containing_shadow(n));

		nscss_clear_node(n);
		/* (in another slot it can be inside other containers) */
		nscss_container_outdated(n, NULL);
		/* a slot passes on what is in it */
		if (outer != NULL && dom_slot_next_assigned(n, NULL) != NULL)
			nscss_clear_slotted(outer);
		x = nscss_next_element(n, false);
		dom_node_unref(n);
		n = x;
	}
}

/** a shadow tree, after the tree its host is in */
static void nscss_restyle_shadow(struct html_content *html, dom_node *host,
		dom_document_fragment *root, bool cq, bool part)
{
	bool same = html_shadow_styled(html, root);
	uint32_t b = *dom_node_style_bits(root);
	dom_node *n, *x;
	void *nd = NULL;

	if (part) {
		/* its rules can ask anything of the host, which has lost its
		 * style if any of that changed */
		get_libcss_node_data(NULL, host, &nd);
		if (nd == NULL || !same) {
			nscss_webos_clear_node_data((dom_node *) root);
			nscss_clear_node(host);
			nscss_clear_slotted(host);
		} else if (cq || (b & DOM_STYLE_DIRTY)) {
			nscss_restyle_children((dom_node *) root, cq, 0, 0,
					NULL, -1);
			if (b & DOM_STYLE_DIRTY & ~DOM_STYLE_SUB_INLINE)
				nscss_clear_slotted(host);
		}
	}
	for (n = nscss_next_element((dom_node *) root, true); n != NULL;
	     n = x) {
		nscss_webos_restyle_shadows(html, n, cq, part);
		x = nscss_next_element(n, false);
		dom_node_unref(n);
	}
}

/* exported function documented in css/select.h */
void nscss_webos_restyle_shadows(struct html_content *html,
		struct dom_node *root, bool cq, bool part)
{
	bool in_shadow;
	dom_node *n, *x;

	if (!dom_shadow_used())
		return;
	in_shadow = dom_node_containing_shadow(root) != NULL;
	n = dom_node_ref(root);
	while (n != NULL) {
		dom_document_fragment *s = dom_node_shadow_root(n);
		bool is_part = false;

		/* parts have rules in the tree around theirs, which can ask
		 * about anything there */
		if (part && in_shadow && dom_element_has_attribute(n,
				corestring_dom_part, &is_part) == DOM_NO_ERR &&
		    is_part)
			nscss_clear_node(n);
		if (s != NULL)
			nscss_restyle_shadow(html, n, s, cq, part);
		x = nscss_next_element(n, true);
		while (x == NULL && n != root) {
			dom_node *up = NULL;
			x = nscss_next_element(n, false);
			if (x != NULL)
				break;
			dom_node_get_parent_node(n, &up);
			dom_node_unref(n);
			n = up;
			if (n == NULL)
				return;
		}
		dom_node_unref(n);
		n = x;
	}
}

/* exported function documented in css/select.h */
void nscss_webos_restyle_changed(struct html_content *html,
		struct dom_node *root, bool cq,
		css_stylesheet *const *sheets, unsigned int n_sheets)
{
	nscss_select_ctx ctx;
	uint32_t b;

	memset(&ctx, 0, sizeof(ctx));
	ctx.ctx = html->select_ctx;
	ctx.quirks = (html->quirks == DOM_DOCUMENT_QUIRKS_MODE_FULL);
	ctx.base_url = html->base_url;
	ctx.universal = html->universal;
	ctx.html = html;

	if (!nscss_has_recheck(&ctx)) {
		nscss_why(root, "too many :has", 0);
		nscss_webos_has_forget(html);
		nscss_webos_clear_node_data(root);
		nscss_webos_restyle_shadows(html, root, cq, false);
		return;
	}
	b = *dom_node_style_bits(root);
	if ((b & (DOM_STYLE_CHANGED | DOM_STYLE_INLINE | DOM_STYLE_AGAIN)) ||
	    ((b & DOM_STYLE_DEP_EMPTY) && (b & DOM_STYLE_CHILDREN))) {
		nscss_why(root, "root", b);
		nscss_webos_clear_node_data(root);
	} else if (cq || (b & DOM_STYLE_DIRTY)) {
		struct css_names *mine = (b & DOM_STYLE_CLASS) ?
				nscss_take_names(root) : NULL;
		struct nscss_names_list own = { mine, NULL };

		if (b & DOM_STYLE_CLASS)
			nscss_clear_node(root);
		nscss_restyle_children(root, cq, (b & DOM_STYLE_CLASS) &&
				nscss_class_attr ? nscss_reach_of(1) : 0, 0, mine != NULL ? &own : NULL,
				0);
		free(mine);
	}
	if (n_sheets > 0) {
		nscss_has_for = html;
		nscss_restyle_sheets(&ctx, root, sheets, n_sheets);
		nscss_selecting = NULL;
		nscss_has_for = NULL;
	}
	nscss_webos_restyle_shadows(html, root, cq, true);
}
#endif

css_error set_libcss_node_data(void *pw, void *node, void *libcss_node_data)
{
	dom_node *n = node;
	dom_exception err;
	void *old_node_data = NULL;

	/* Set this node's node data */
	err = dom_node_set_user_data(n,
			corestring_dom___ns_key_libcss_node_data,
			libcss_node_data, nscss_dom_user_data_handler,
			(void *) &old_node_data);
	if (err != DOM_NO_ERR) {
		return CSS_NOMEM;
	}

	/* Left from when the node was not in the document: the parent of a
	 * node a script asks the style of gets data (its bloom filter). */
	if (old_node_data != NULL && old_node_data != libcss_node_data)
		css_libcss_node_data_handler(&selection_handler,
				CSS_NODE_DELETED, NULL, n, NULL, old_node_data);

	return CSS_OK;
}

css_error get_libcss_node_data(void *pw, void *node, void **libcss_node_data)
{
	dom_node *n = node;
	dom_exception err;

	/* Get this node's node data */
	err = dom_node_get_user_data(n,
			corestring_dom___ns_key_libcss_node_data,
			libcss_node_data);
	if (err != DOM_NO_ERR) {
		return CSS_NOMEM;
	}

	return CSS_OK;
}


/* exported interface documented in css/select.h */
void *nscss_node_data_detach(dom_node *n)
{
	void *old = NULL;

	if (dom_node_set_user_data(n, corestring_dom___ns_key_libcss_node_data,
			NULL, NULL, &old) != DOM_NO_ERR)
		return NULL;
	return old;
}

/* exported interface documented in css/select.h */
void nscss_node_data_restore(dom_node *n, void *saved)
{
	void *cur = NULL;

	if (dom_node_set_user_data(n, corestring_dom___ns_key_libcss_node_data,
			saved, saved != NULL ? nscss_dom_user_data_handler : NULL,
			&cur) != DOM_NO_ERR)
		return;
	if (cur != NULL)
		css_libcss_node_data_handler(&selection_handler,
				CSS_NODE_DELETED, NULL, n, NULL, cur);
}

/**
 * The parent element's composed style, whose custom properties (var())
 * the node inherits.
 */
static css_error parent_style(void *pw, void *node,
		const css_computed_style **parent)
{
	nscss_select_ctx *ctx = pw;
	(void) node;
	*parent = ctx->parent_style;
	return CSS_OK;
}
