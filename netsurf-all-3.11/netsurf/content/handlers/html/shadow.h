/*
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 * Licensed under the GNU General Public License, http://www.opensource.org/licenses/gpl-license.php
 */

/**
 * \file
 * Shadow trees: their stylesheets, and walking the flat tree.
 *
 * A shadow root is a libdom document fragment attached to its host.  Its
 * styles are its own: all shadow trees with the same list of stylesheets
 * share one selection context, and equal stylesheets are parsed once.
 */

#ifndef NETSURF_HTML_SHADOW_H
#define NETSURF_HTML_SHADOW_H

#include <dom/dom.h>
#include <libcss/libcss.h>

struct html_content;

/** as dom_node_get_parent_node, in the flat tree (what layout and style
 * inheritance follow): NULL for a node that is not in it */
static inline dom_exception html_flat_parent(dom_node *n, dom_node **parent)
{
	if (!dom_shadow_used())
		return dom_node_get_parent_node(n, parent);
	*parent = dom_node_flat_parent(n);
	if (*parent != NULL)
		dom_node_ref(*parent);
	return DOM_NO_ERR;
}

/** as dom_node_get_parent_node, but from a shadow root on to the host */
static inline dom_exception html_composed_parent(dom_node *n,
		dom_node **parent)
{
	if (!dom_shadow_used())
		return dom_node_get_parent_node(n, parent);
	*parent = dom_node_composed_parent(n);
	if (*parent != NULL)
		dom_node_ref(*parent);
	return DOM_NO_ERR;
}

/** Selection context for the nodes of a shadow tree */
css_select_ctx *html_shadow_select_ctx(struct html_content *c,
		dom_document_fragment *root);

/**
 * A rebuild of the boxes is about to select the styles in a shadow tree, or
 * to keep them.
 *
 * \return whether its stylesheets are those of the last time
 */
bool html_shadow_styled(struct html_content *c,
		struct dom_document_fragment *root);

/**
 * A stylesheet made by a script, for html_shadow_adopt().
 *
 * It is parsed when first needed, and once for equal texts.
 *
 * \return its number, 0 on failure
 */
unsigned int html_shadow_sheet(struct html_content *c, const char *text,
		size_t len);

/** Set a shadow root's adoptedStyleSheets */
bool html_shadow_adopt(struct html_content *c, dom_document_fragment *root,
		const unsigned int *sheets, unsigned int n);

/** Is node in the document, also through shadow hosts? */
dom_exception html_shadow_in_document(struct html_content *c, dom_node *node,
		bool *in);

/** An element was inserted: note it if it is a <template shadowrootmode>
 * the parser made */
void html_shadow_template_seen(struct html_content *c, dom_node *node);

/** Turn those that are complete into shadow roots; before scripts run and
 * before layout */
void html_shadow_templates(struct html_content *c);

/** Turn one <template shadowrootmode> into its parent's shadow root */
bool html_shadow_from_template(struct html_content *c, dom_node *tpl);

/** is a stylesheet in one of the shadow trees' selection contexts? */
bool html_shadow_uses(struct html_content *c,
		const struct css_stylesheet *sheet);

/** Selection contexts may hold stylesheets that are to go: drop them */
void html_shadow_flush(struct html_content *c);

/** Free everything, with the content */
void html_shadow_fini(struct html_content *c);

/** Selection contexts and stylesheets there are, for the debug log */
void html_shadow_stats(struct html_content *c, unsigned int *ctxs,
		unsigned int *sheets, size_t *bytes);

#endif
