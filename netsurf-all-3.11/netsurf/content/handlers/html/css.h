/*
 * Copyright 2020 Vincent Sanders <vince@netsurf-browser.org>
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

/**
 * \file
 * HTML content handler CSS interface.
 */

#ifndef NETSURF_HTML_CSS_H
#define NETSURF_HTML_CSS_H

/**
 * Initialise html content css handling.
 *
 * \return NSERROR_OK on success else error code
 */
nserror html_css_init(void);

/**
 * Finalise html content css handling.
 */
void html_css_fini(void);

/**
 * create a new css selection context for an html content.
 *
 * \param c The html content to create css selction on.
 * \param select_ctx A pointer to receive the new context.
 * \return NSERROR_OK on success and \a select_ctx updated else error code
 */
nserror html_css_new_selection_context(struct html_content *c, css_select_ctx **select_ctx);

/**
 * Note the stylesheets and the screen that styles are about to be selected
 * for, and see what became of those of the last time.
 *
 * \param added    updated to the sheets that are new
 * \param n_added  room in added, updated to their number
 * \return false if styles selected before can't be of any use
 */
bool html_css_restyle_check(struct html_content *c, css_stylesheet **added,
		unsigned int *n_added);

/** For a shadow tree: the browser's and the user's stylesheets */
void html_css_base_sheets(struct html_content *c, css_stylesheet ***sheets,
		unsigned int *n);

/** Make a selection context of a list of stylesheets, of which the first
 * n_base are from html_css_base_sheets() and the others the page's */
nserror html_css_shadow_context(struct html_content *c, unsigned int n_base,
		css_stylesheet **sheets, unsigned int n, css_select_ctx **ctx);

/** The stylesheet of a <link> in a shadow tree; NULL if there is none (yet:
 * it is fetched, and the document changes when it is there) */
css_stylesheet *html_css_shadow_link(struct html_content *c, dom_node *link);

/**
 * Initialise core stylesheets for a content
 *
 * \param c content structure to update
 * \return NSERROR_OK on success or error code
 */
nserror html_css_new_stylesheets(struct html_content *c);

/**
 * Initialise quirk stylesheets for a content
 *
 * \param c content structure to update
 * \return NSERROR_OK on success or error code
 */
nserror html_css_quirks_stylesheets(struct html_content *c);

/**
 * Free all css stylesheets associated with an HTML content. 
 *
 * \param html The HTML content to free stylesheets from.
 * \return NSERROR_OK on success or error code.
 */
nserror html_css_free_stylesheets(struct html_content *html);

/**
 * determine if any of the stylesheets were loaded insecurely
 *
 * \param htmlc The HTML content to check.
 * \return true if there were insecurely loadd stylesheets else false.
 */
bool html_css_saw_insecure_stylesheets(struct html_content *htmlc);

/**
 * process a css stylesheet dom LINK node 
 *
 * \param htmlc The HTML content.
 * \param node the DOM link node to process. 
 * \param inserted it was put in the page now; else its attributes changed.
 * \return true on success else false.
 */
bool html_css_process_link(struct html_content *htmlc, dom_node *node,
		bool inserted);

/**
 * are the style sheets the document asked for so far all in?
 */
bool html_css_sheets_in(struct html_content *htmlc);

/**
 * how much text of <style> elements a selection context made now would have to
 * parse first (bytes)
 */
size_t html_css_style_to_parse(struct html_content *htmlc);

/**
 * the page's size changed: see again which <link media> sheets apply
 */
void html_css_links_media(struct html_content *htmlc);

/**
 * process a css style dom node 
 *
 * \param htmlc The HTML content.
 * \param node the DOM node to process. 
 * \return true on success else false.
 */
bool html_css_process_style(struct html_content *htmlc, dom_node *node);

/**
 * process a css style dom node update 
 *
 * \param htmlc The HTML content.
 * \param node the DOM node to process. 
 * \return true on success else false.
 */
bool html_css_update_style(struct html_content *htmlc, dom_node *node);

/**
 * A selection context reflecting the document's <style> elements as they
 * are now, for getComputedStyle: c->select_ctx unless a <style> changed and
 * is not reconverted yet, in which case a temporary context with such
 * sheets parsed synchronously.  Release with html_css_sync_select_ctx_done.
 */
css_select_ctx *html_css_sync_select_ctx(struct html_content *c,
		css_stylesheet ***temps, unsigned int *ntemps);
void html_css_sync_select_ctx_free(struct html_content *c);

/** Free the big sheet kept for that; not while its context is */
void html_css_sync_big_free(struct html_content *c);
void html_css_sync_select_ctx_done(struct html_content *c,
		css_select_ctx *ctx, css_stylesheet **temps,
		unsigned int ntemps);



#endif
