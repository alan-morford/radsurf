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

#ifndef NETSURF_CSS_SELECT_H_
#define NETSURF_CSS_SELECT_H_

#include <stdint.h>

#include <dom/dom.h>

#include <libcss/libcss.h>

struct content;
struct nsurl;

/**
 * Selection context
 */
typedef struct nscss_select_ctx
{
	css_select_ctx *ctx;
	bool quirks;
	struct nsurl *base_url;
	lwc_string *universal;
	const css_computed_style *root_style;
	const css_computed_style *parent_style;

	/** take the style selected before, if the node still has it: only
	 * for the same ctx, after nscss_webos_restyle_changed() */
	bool again;
	bool record;	/**< the document's own styles, not a script's */

	/* set by nscss_get_style, for shadow trees */
	struct html_content *html;	/**< set this first, or NULL */
	dom_node *node;		/**< being selected for */
	dom_node *host;		/**< of the scope, NULL: the document */
	dom_node *slot;		/**< node's slot in the scope, or NULL */
	unsigned int n_slots;	/**< slots it is in, one in the other */
#define NSCSS_SLOTS 8
	dom_node *slots[NSCSS_SLOTS];
} nscss_select_ctx;

/**
 * Set the element a document's :hover chain starts at (the last tapped
 * element); NULL clears it.  \a owner identifies the document.
 */
void nscss_hover_set(const void *owner, struct dom_node *node);

/**
 * Set the element that has the focus in a document, for :focus,
 * :focus-visible (if \a visible) and :focus-within; NULL: none.
 *
 * \return whether some style may be another one now
 */
bool nscss_focus_set(const void *owner, struct dom_node *node, bool visible);

/** Forget \a owner's focused element if it was taken out of the document. */
void nscss_focus_check(const void *owner);

/** Whether \a node is in \a owner's :hover chain. */
bool nscss_hover_contains(const void *owner, struct dom_node *node);

css_stylesheet *nscss_create_inline_style(const uint8_t *data, size_t len,
		const char *charset, const char *url, bool allow_quirks);

/** A <style> element's sheet, parsed synchronously (no @import). */
css_stylesheet *nscss_create_sheet_now(const uint8_t *data, size_t len,
		const char *charset, const char *url, bool allow_quirks);

css_select_results *nscss_get_style(nscss_select_ctx *ctx, dom_node *n,
		const css_media *media,
		const css_unit_ctx *unit_len_ctx,
		const css_stylesheet *inline_style);

/**
 * Take a node's libcss data off it, so it can be selected again outside
 * layout (getComputedStyle).  Put it back with nscss_node_data_restore(),
 * which also frees the data the extra selection left.
 */
void *nscss_node_data_detach(dom_node *n);
void nscss_node_data_restore(dom_node *n, void *saved);

css_computed_style *nscss_get_blank_style(nscss_select_ctx *ctx,
		const css_unit_ctx *unit_len_ctx,
		const css_computed_style *parent);


css_error named_ancestor_node(void *pw, void *node,
		const css_qname *qname, void **ancestor);

css_error node_is_visited(void *pw, void *node, bool *match);

/** States of a form control, for :placeholder-shown and so on. */
enum {
	NSCSS_STATE_PLACEHOLDER	= 1,
	NSCSS_STATE_REQUIRED	= 2,
	NSCSS_STATE_OPTIONAL	= 4,
	NSCSS_STATE_WRITABLE	= 8,
	NSCSS_STATE_VALID	= 16,
	NSCSS_STATE_INVALID	= 32,
	/* those that change by typing */
	NSCSS_STATE_TYPED	= 1 | 16 | 32
};

/** The states an element has. */
unsigned int nscss_form_state(struct dom_node *node);

/** Whether a style sheet has asked for a state that typing changes. */
bool nscss_form_state_used(void);

#ifdef __webos__
/** drop libcss's cached per-node selection data under root, so the
 * document can be restyled from scratch with a new selection context */
void nscss_webos_clear_node_data(struct dom_node *root);

/** drop it only where changes since the last time can have an effect (see
 * enum dom_style_bits); cq: a container has another size too; sheets were
 * added to those the styles are made from (and are in html->select_ctx) */
void nscss_webos_restyle_changed(struct html_content *html,
		struct dom_node *root, bool cq,
		css_stylesheet *const *sheets, unsigned int n_sheets);

/** the same for the shadow trees in root, after that (part), or after its
 * styles were all forgotten */
void nscss_webos_restyle_shadows(struct html_content *html,
		struct dom_node *root, bool cq, bool part);

/** forget what is known of :has() on the page: with its last styles */
void nscss_webos_has_forget(struct html_content *html);
#endif

#endif
