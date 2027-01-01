/*
 * Copyright 2013 Vincent Sanders <vince@netsurf-browser.org>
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
 * Processing for html content css operations.
 */

#include <nsutils/time.h>
#include "utils/config.h"

#include <assert.h>
#include <ctype.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

#include "utils/nsoption.h"
#include "utils/corestrings.h"
#include "utils/log.h"
#include "utils/useragent.h"
#include "netsurf/inttypes.h"
#include "netsurf/misc.h"
#include "netsurf/content.h"
#include "content/hlcache.h"
#include "css/css.h"
#include "css/select.h"
#include "desktop/gui_internal.h"

#include "html/html.h"
#include "html/private.h"
#include "html/css.h"
#include "html/box_special.h"
#include "html/shadow.h"

static nsurl *html_default_stylesheet_url;
static nsurl *html_adblock_stylesheet_url;
static nsurl *html_quirks_stylesheet_url;
static nsurl *html_user_stylesheet_url;

/**
 * Convert css error to netsurf error.
 */
static nserror css_error_to_nserror(css_error error)
{
	switch (error) {
	case CSS_OK:
		return NSERROR_OK;

	case CSS_NOMEM:
		return NSERROR_NOMEM;

	case CSS_BADPARM:
		return NSERROR_BAD_PARAMETER;

	case CSS_INVALID:
		return NSERROR_INVALID;

	case CSS_FILENOTFOUND:
		return NSERROR_NOT_FOUND;

	case CSS_NEEDDATA:
		return NSERROR_NEED_DATA;

	case CSS_BADCHARSET:
		return NSERROR_BAD_ENCODING;

	case CSS_EOF:
	case CSS_IMPORTS_PENDING:
	case CSS_PROPERTY_NOT_SET:
	default:
		break;
	}
	return NSERROR_CSS;
}


/** a stylesheet is about to go: what was made from it, if anything, must be
 * made again.  (Most are none of the page's: scripts change a <style> before
 * they put it anywhere.) */
static void html_css_sheet_going(html_content *c, hlcache_handle *h)
{
	css_stylesheet *sheet = NULL;
	unsigned int i;

	if (hlcache_handle_get_content(h) != NULL)
		sheet = nscss_get_stylesheet(h);
	if (sheet == NULL)
		return;
	for (i = 0; i < c->webos_restyle_nsheets; i++)
		if (c->webos_restyle_sheets[i] == sheet)
			c->webos_restyle_all = true;
	if (html_shadow_uses(c, sheet))
		html_shadow_flush(c);
}

/**
 * Callback for fetchcache() for stylesheets.
 */
static nserror
html_convert_css_callback(hlcache_handle *css,
			  const hlcache_event *event,
			  void *pw)
{
	html_content *parent = pw;
	unsigned int i;
	struct html_stylesheet *s;

	/* Find sheet */
	for (i = 0, s = parent->stylesheets;
	     i != parent->stylesheet_count;
	     i++, s++) {
		if (s->sheet == css)
			break;
		if (s->old_sheet == css)
			return NSERROR_OK;	/* superseded, still in use */
	}

	assert(i != parent->stylesheet_count);

	switch (event->type) {

	case CONTENT_MSG_DONE:
		NSLOG(netsurf, INFO, "done stylesheet slot %d '%s'", i,
		      nsurl_access(hlcache_handle_get_url(css)));
		if (s->old_sheet != NULL) {
			html_css_sheet_going(parent, s->old_sheet);
			hlcache_handle_release(s->old_sheet);
			s->old_sheet = NULL;
		}
		parent->base.active--;
		NSLOG(netsurf, INFO, "%d fetches active", parent->base.active);
#ifdef __webos__
		/* a sheet that arrives after layout (added by a script) is
		 * applied by rebuilding the boxes */
		if (parent->had_initial_layout)
			html_webos_tree_changed(parent);
#endif
		/* <link onload> (pages wait for it to show their content) */
		html_node_evt_queue(parent, s->node, false);
		break;

	case CONTENT_MSG_ERROR:
		NSLOG(netsurf, INFO, "stylesheet %s failed: %s",
		      nsurl_access(hlcache_handle_get_url(css)),
		      event->data.errordata.errormsg);

		hlcache_handle_release(css);
		html_node_evt_queue(parent, s->node, true);
		s->sheet = s->old_sheet;
		s->old_sheet = NULL;
		parent->base.active--;
		NSLOG(netsurf, INFO, "%d fetches active", parent->base.active);
		break;

	case CONTENT_MSG_POINTER:
		/* Really don't want this to continue after the switch */
		return NSERROR_OK;

	default:
		break;
	}

	if (html_can_begin_conversion(parent)) {
		html_begin_conversion(parent);
	}
	html_check_done(parent);

	return NSERROR_OK;
}


static nserror
html_stylesheet_from_domnode(html_content *c,
			     dom_node *node,
			     hlcache_handle **sheet)
{
	hlcache_child_context child;
	dom_string *style;
	nsurl *url;
	dom_exception exc;
	nserror error;
	uint32_t key;
	char urlbuf[64];

	child.charset = c->encoding;
	child.quirks = c->base.quirks;

	exc = dom_node_get_text_content(node, &style);
	if ((exc != DOM_NO_ERR) || (style == NULL)) {
		NSLOG(netsurf, INFO, "No text content");
		return NSERROR_OK;
	}

	error = html_css_fetcher_add_item(style, c->base_url, &key);
	if (error != NSERROR_OK) {
		dom_string_unref(style);
		return error;
	}

	dom_string_unref(style);

	snprintf(urlbuf, sizeof(urlbuf), "x-ns-css:%"PRIu32"", key);

	error = nsurl_create(urlbuf, &url);
	if (error != NSERROR_OK) {
		return error;
	}

	error = hlcache_handle_retrieve(url, 0,
			content_get_url(&c->base), NULL,
			html_convert_css_callback, c, &child, CONTENT_CSS,
			sheet);
	if (error != NSERROR_OK) {
		nsurl_unref(url);
		return error;
	}

	nsurl_unref(url);

	c->base.active++;
	NSLOG(netsurf, INFO, "%d fetches active", c->base.active);

	return NSERROR_OK;
}


/**
 * Process an inline stylesheet in the document.
 *
 * \param  c      content structure
 * \param  style  xml node of style element
 * \return  true on success, false if an error occurred
 */
static struct html_stylesheet *
html_create_style_element(html_content *c, dom_node *style)
{
	dom_string *val;
	dom_exception exc;
	struct html_stylesheet *stylesheets;

	/* type='text/css', or not present (invalid but common) */
	exc = dom_element_get_attribute(style, corestring_dom_type, &val);
	if (exc == DOM_NO_ERR && val != NULL) {
		if (!dom_string_caseless_lwc_isequal(val,
				corestring_lwc_text_css)) {
			dom_string_unref(val);
			return NULL;
		}
		dom_string_unref(val);
	}

	/* Extend array */
	stylesheets = realloc(c->stylesheets,
			      sizeof(struct html_stylesheet) *
			      (c->stylesheet_count + 1));
	if (stylesheets == NULL) {

		content_broadcast_error(&c->base, NSERROR_NOMEM, NULL);
		return false;

	}
	c->stylesheets = stylesheets;

	c->stylesheets[c->stylesheet_count].node = dom_node_ref(style);
	c->stylesheets[c->stylesheet_count].sheet = NULL;
	c->stylesheets[c->stylesheet_count].old_sheet = NULL;
	c->stylesheets[c->stylesheet_count].modified = false;
	c->stylesheets[c->stylesheet_count].unused = false;
	c->stylesheets[c->stylesheet_count].removed = false;
	c->stylesheets[c->stylesheet_count].url = NULL;
	c->stylesheet_count++;

	return c->stylesheets + (c->stylesheet_count - 1);
}


/** a new sheet for an element that may have one */
static void html_css_sheet_replace(html_content *c, struct html_stylesheet *s,
		hlcache_handle *sheet)
{
	if (s->sheet != NULL) {
		switch (content_get_status(s->sheet)) {
		case CONTENT_STATUS_DONE:
			/* keep styling with it until the new one is
			 * done: no unstyled flash while it converts */
			if (s->old_sheet != NULL) {
				html_css_sheet_going(c, s->old_sheet);
				hlcache_handle_release(s->old_sheet);
			}
			s->old_sheet = s->sheet;
			break;
		default:
			hlcache_handle_abort(s->sheet);
			c->base.active--;
			NSLOG(netsurf, INFO, "%d fetches active",
			      c->base.active);
			hlcache_handle_release(s->sheet);
		}
	}
	s->sheet = sheet;
}


static bool
html_css_process_modified_style(html_content *c, struct html_stylesheet *s)
{
	hlcache_handle *sheet = NULL;
	nserror error;

	error = html_stylesheet_from_domnode(c, s->node, &sheet);
	if (error != NSERROR_OK) {
		NSLOG(netsurf, INFO, "Failed to update sheet");
		content_broadcast_error(&c->base, error, NULL);
		return false;
	}

	if (sheet != NULL) {
		NSLOG(netsurf, INFO, "Updating sheet %p with %p", s->sheet,
		      sheet);

		html_css_sheet_replace(c, s, sheet);
	}

	s->modified = false;

	return true;
}


/**
 * process a stylesheet that has been modified.
 */
static void html_css_process_modified_styles(void *pw)
{
	html_content *c = pw;
	struct html_stylesheet *s;
	unsigned int i;
	bool all_done = true;

	for (i = 0, s = c->stylesheets; i != c->stylesheet_count; i++, s++) {
		/* (one that does not apply is parsed when it does) */
		if (c->stylesheets[i].modified && !c->stylesheets[i].unused) {
			all_done &= html_css_process_modified_style(c, s);
		}
	}

	/* If we failed to process any sheet, schedule a retry */
	if (all_done == false) {
		guit->misc->schedule(1000, html_css_process_modified_styles, c);
	}
}


/* exported function documented in html/css.h */
/* Is node inside a <template>?  Template content is inert, and a
 * declarative shadow root's styles belong to that component alone; shadow
 * trees are light DOM here, so such sheets must not style the document. */
static bool html_css_in_template(dom_node *node)
{
	dom_node *p = NULL, *n;
	dom_html_element_type t;
	bool in = false;

	if (dom_node_get_parent_node(node, &p) != DOM_NO_ERR)
		return false;
	while (p != NULL) {
		dom_node_type nt;
		if (dom_node_get_node_type(p, &nt) != DOM_NO_ERR ||
		    nt != DOM_ELEMENT_NODE) {
			dom_node_unref(p);
			break;
		}
		if (dom_html_element_get_tag_type(p, &t) == DOM_NO_ERR &&
		    t == DOM_HTML_ELEMENT_TYPE_TEMPLATE) {
			in = true;
			dom_node_unref(p);
			break;
		}
		if (dom_node_get_parent_node(p, &n) != DOM_NO_ERR)
			n = NULL;
		dom_node_unref(p);
		p = n;
	}
	return in;
}

/**
 * Does a <style> apply?  Its media attribute can change at any time: Next.js
 * puts a page's styles in with media="x" and takes that away to show them.
 */
static void html_css_style_applies(html_content *c, struct html_stylesheet *s)
{
	dom_string *val = NULL;
	bool unused = html_css_in_template(s->node);

	if (!unused &&
	    dom_element_get_attribute(s->node, corestring_dom_media, &val) ==
			DOM_NO_ERR && val != NULL) {
		unused = dom_string_byte_length(val) != 0 &&
			!html_media_matches(s->node, dom_string_data(val));
		dom_string_unref(val);
	}
	if (s->unused == unused)
		return;
	s->unused = unused;
	if (!unused && s->modified)
		guit->misc->schedule(0, html_css_process_modified_styles, c);
#ifdef __webos__
	if (c->had_initial_layout)
		html_webos_tree_changed(c);
#endif
}

bool html_css_update_style(html_content *c, dom_node *style)
{
	unsigned int i;
	struct html_stylesheet *s;

	/* a shadow tree's: see html/shadow.c */
	if (dom_node_containing_shadow(style) != NULL) {
		html_webos_tree_changed(c);
		return true;
	}

	/* Find sheet */
	for (i = 0, s = c->stylesheets;	i != c->stylesheet_count; i++, s++) {
		if (s->node == style)
			break;
	}
	if (i == c->stylesheet_count) {
		if (html_css_in_template(style))
			return true;
		s = html_create_style_element(c, style);
	}
	if (s == NULL) {
		NSLOG(netsurf, INFO,
		      "Could not find or create inline stylesheet for %p",
		      style);
		return false;
	}

	s->modified = true;
	html_css_style_applies(c, s);

	guit->misc->schedule(0, html_css_process_modified_styles, c);

	return true;
}


/* exported function documented in html/css.h */
bool html_css_process_style(html_content *c, dom_node *node)
{
	unsigned int i;
	struct html_stylesheet *s;

	/* Find sheet */
	for (i = 0, s = c->stylesheets;	i != c->stylesheet_count; i++, s++) {
		if (s->node == node)
			break;
	}

		/* Should already exist */
	if (i == c->stylesheet_count) {
		return false;
	}

	html_css_style_applies(c, s);

	return true;
}


/** what a <link> asks for now */
enum link_kind {
	LINK_OTHER,	/**< no sheet */
	LINK_PRELOAD,	/**< a sheet, only to be fetched early */
	LINK_AWAY,	/**< a sheet for other media, e.g. print */
	LINK_SHEET	/**< a sheet that applies */
};

static enum link_kind
html_css_link_kind(html_content *htmlc, dom_node *node, nsurl **url)
{
	dom_string *s;
	enum link_kind kind = LINK_OTHER;

	*url = NULL;

	/* rel=<space separated list, including 'stylesheet'>; alternate
	 * stylesheets are ignored */
	if (dom_element_get_attribute(node, corestring_dom_rel, &s) !=
			DOM_NO_ERR || s == NULL)
		return LINK_OTHER;
	if (strcasestr(dom_string_data(s), "stylesheet") != NULL) {
		if (strcasestr(dom_string_data(s), "alternate") == NULL)
			kind = LINK_SHEET;
	} else if (strcasecmp(dom_string_data(s), "preload") == 0) {
		kind = LINK_PRELOAD;
	}
	dom_string_unref(s);
	if (kind == LINK_OTHER)
		return LINK_OTHER;

	if (kind == LINK_PRELOAD) {
		dom_string *as = NULL;
		bool style = false;

		if (dom_string_create_interned((const uint8_t *) "as", 2,
				&as) != DOM_NO_ERR)
			return LINK_OTHER;
		if (dom_element_get_attribute(node, as, &s) == DOM_NO_ERR &&
		    s != NULL) {
			style = strcasecmp(dom_string_data(s), "style") == 0;
			dom_string_unref(s);
		}
		dom_string_unref(as);
		if (!style)
			return LINK_OTHER;
	}

	/* type='text/css' or not present */
	if (dom_element_get_attribute(node, corestring_dom_type, &s) ==
			DOM_NO_ERR && s != NULL) {
		bool css = dom_string_byte_length(s) == 0 ||
			dom_string_caseless_lwc_isequal(s,
					corestring_lwc_text_css);
		dom_string_unref(s);
		if (!css)
			return LINK_OTHER;
	}

	if (kind == LINK_SHEET &&
	    dom_element_get_attribute(node, corestring_dom_media, &s) ==
			DOM_NO_ERR && s != NULL) {
		if (!html_media_matches(node, dom_string_data(s)))
			kind = LINK_AWAY;
		dom_string_unref(s);
	}

	/* href='...' */
	if (dom_element_get_attribute(node, corestring_dom_href, &s) !=
			DOM_NO_ERR || s == NULL)
		return LINK_OTHER;
	if (dom_string_byte_length(s) == 0 ||
	    nsurl_join(htmlc->base_url, dom_string_data(s), url) !=
			NSERROR_OK) {
		*url = NULL;
		kind = LINK_OTHER;
	}
	dom_string_unref(s);
	return kind;
}

/** the place in the list of a <link>'s sheet, or the count if none */
static unsigned int html_css_link_find(html_content *c, dom_node *link)
{
	unsigned int i;

	for (i = c->stylesheet_count; i > STYLESHEET_START; i--)
		if (c->stylesheets[i - 1].node == link)
			return i - 1;
	return c->stylesheet_count;
}

/* exported function documented in html/css.h */
bool html_css_process_link(html_content *htmlc, dom_node *node, bool inserted)
{
	struct html_stylesheet *s;
	hlcache_handle *sheet = NULL;
	enum link_kind kind;
	nsurl *url;
	nserror ns_error;
	hlcache_child_context child;
	unsigned int i;
	bool same;

	if (nsoption_bool(author_level_css) == false)
		return true;

	i = html_css_link_find(htmlc, node);

	if (!inserted && i == htmlc->stylesheet_count) {
		/* nothing is loaded for one that is not in a tree yet */
		dom_node *up = NULL;
		if (dom_node_get_parent_node(node, &up) != DOM_NO_ERR ||
		    up == NULL)
			return true;
		dom_node_unref(up);
	}
	if (html_css_in_template(node))
		return true;

	kind = html_css_link_kind(htmlc, node, &url);

	if (inserted && i != htmlc->stylesheet_count) {
		/* put in again: it loads again, in its new place */
		htmlc->stylesheets[i].unused = true;
		i = htmlc->stylesheet_count;
	}

	if (kind == LINK_OTHER) {
		if (i != htmlc->stylesheet_count &&
		    !htmlc->stylesheets[i].unused) {
			htmlc->stylesheets[i].unused = true;
#ifdef __webos__
			html_webos_tree_changed(htmlc);
#endif
		}
		if (url != NULL)
			nsurl_unref(url);
		return true;
	}

	if (i == htmlc->stylesheet_count) {
		/* extend stylesheets array to allow for new sheet */
		s = realloc(htmlc->stylesheets,
				sizeof(struct html_stylesheet) *
				(htmlc->stylesheet_count + 1));
		if (s == NULL) {
			nsurl_unref(url);
			content_broadcast_error(&htmlc->base, NSERROR_NOMEM,
					NULL);
			return false;
		}
		htmlc->stylesheets = s;
		s += i;
		memset(s, 0, sizeof(*s));
		/* the element: its load/error events, and removing it from
		 * the document stops its rules applying */
		s->node = dom_node_ref(node);
		s->unused = true;
		htmlc->stylesheet_count++;
	}
	s = &htmlc->stylesheets[i];
	same = s->url != NULL && nsurl_compare(s->url, url, NSURL_COMPLETE);

	if (kind != LINK_SHEET || (same && (s->sheet != NULL || !s->unused))) {
		/* does not apply, or is here (or on its way, or failed) */
		bool unused = kind != LINK_SHEET;

		if (s->unused != unused) {
			s->unused = unused;
#ifdef __webos__
			html_webos_tree_changed(htmlc);
#endif
		}
		if (same) {
			nsurl_unref(url);
			return true;
		}
		/* One that does not apply is not fetched, but pages wait for
		 * its load event to make it apply: onload="media='all'" */
		if (s->url != NULL)
			nsurl_unref(s->url);
		s->url = url;
		html_css_sheet_replace(htmlc, s, NULL);
		if (s->old_sheet != NULL) {
			html_css_sheet_going(htmlc, s->old_sheet);
			hlcache_handle_release(s->old_sheet);
			s->old_sheet = NULL;
		}
		html_node_evt_queue(htmlc, node, false);
		return true;
	}

	NSLOG(netsurf, INFO, "linked stylesheet %i '%s'",
	      i, nsurl_access(url));

	/* start fetch */
	child.charset = htmlc->encoding;
	child.quirks = htmlc->base.quirks;

	ns_error = hlcache_handle_retrieve(url, 0,
			content_get_url(&htmlc->base),
			NULL, html_convert_css_callback,
			htmlc, &child, CONTENT_CSS, &sheet);

	if (s->url != NULL)
		nsurl_unref(s->url);
	s->url = url;

	if (ns_error != NSERROR_OK) {
		if (ns_error == NSERROR_NOMEM) {
			content_broadcast_error(&htmlc->base, ns_error, NULL);
			return false;
		}
		/* not fetchable (e.g. a blocked host): no sheet */
		s->unused = false;
		html_node_evt_queue(htmlc, node, true);
		return true;
	}

	html_css_sheet_replace(htmlc, s, sheet);
	s->unused = false;

	htmlc->base.active++;
	NSLOG(netsurf, INFO, "%d fetches active", htmlc->base.active);

	return true;
}


static bool html_css_has_media(dom_node *node)
{
	bool has = false;

	return dom_element_has_attribute(node, corestring_dom_media, &has) ==
			DOM_NO_ERR && has;
}

/* exported function documented in html/css.h */
void html_css_links_media(html_content *htmlc)
{
	dom_html_element_type tag;
	unsigned int i;

	for (i = STYLESHEET_START; i < htmlc->stylesheet_count; i++) {
		dom_node *node = htmlc->stylesheets[i].node;

		if (node == NULL ||
		    dom_html_element_get_tag_type(node, &tag) != DOM_NO_ERR ||
		    !html_css_has_media(node))
			continue;
		if (tag == DOM_HTML_ELEMENT_TYPE_STYLE) {
			html_css_style_applies(htmlc, &htmlc->stylesheets[i]);
			continue;
		}
		if (tag != DOM_HTML_ELEMENT_TYPE_LINK ||
		    htmlc->stylesheets[i].url == NULL ||
		    html_css_link_find(htmlc, node) != i)
			continue;
		html_css_process_link(htmlc, node, false);
	}
}


/* exported interface documented in html/html.h */
struct html_stylesheet *html_get_stylesheets(hlcache_handle *h, unsigned int *n)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	assert(c != NULL);
	assert(n != NULL);

	*n = c->stylesheet_count;

	return c->stylesheets;
}


/* exported function documented in html/css.h */
bool html_css_saw_insecure_stylesheets(html_content *html)
{
	struct html_stylesheet *s;
	unsigned int i;

	for (i = 0, s = html->stylesheets; i < html->stylesheet_count;
	     i++, s++) {
		if (s->sheet != NULL) {
			if (content_saw_insecure_objects(s->sheet)) {
				return true;
			}
		}
	}

	return false;
}


/* exported function documented in html/css.h */
nserror html_css_free_stylesheets(html_content *html)
{
	unsigned int i;

	guit->misc->schedule(-1, html_css_process_modified_styles, html);
	html_shadow_fini(html);

	for (i = 0; i != html->stylesheet_count; i++) {
		if (html->stylesheets[i].sheet != NULL) {
			hlcache_handle_release(html->stylesheets[i].sheet);
		}
		if (html->stylesheets[i].old_sheet != NULL) {
			hlcache_handle_release(html->stylesheets[i].old_sheet);
		}
		if (html->stylesheets[i].node != NULL) {
			dom_node_unref(html->stylesheets[i].node);
		}
		if (html->stylesheets[i].url != NULL) {
			nsurl_unref(html->stylesheets[i].url);
		}
	}
	free(html->stylesheets);

	return NSERROR_OK;
}


/* exported function documented in html/css.h */
nserror html_css_quirks_stylesheets(html_content *c)
{
	nserror ns_error = NSERROR_OK;
	hlcache_child_context child;

	assert(c->stylesheets != NULL);

	if (c->quirks == DOM_DOCUMENT_QUIRKS_MODE_FULL) {
		child.charset = c->encoding;
		child.quirks = c->base.quirks;

		ns_error = hlcache_handle_retrieve(html_quirks_stylesheet_url,
				0, content_get_url(&c->base), NULL,
				html_convert_css_callback, c, &child,
				CONTENT_CSS,
				&c->stylesheets[STYLESHEET_QUIRKS].sheet);
		if (ns_error != NSERROR_OK) {
			return ns_error;
		}

		c->base.active++;
		NSLOG(netsurf, INFO, "%d fetches active", c->base.active);
	}

	return ns_error;
}


/** the base style sheet, kept: a page's own handle on it is only ready some
 * time after the page's first scripts run */
static hlcache_handle *html_css_kept_base;

static nserror html_css_kept_callback(hlcache_handle *css,
		const hlcache_event *event, void *pw)
{
	if (event->type == CONTENT_MSG_ERROR) {
		hlcache_handle_release(css);
		html_css_kept_base = NULL;
	}
	return NSERROR_OK;
}

static bool html_css_handle_done(hlcache_handle *h)
{
	return h != NULL && hlcache_handle_get_content(h) != NULL &&
		content_get_status(h) == CONTENT_STATUS_DONE;
}

/** the base style sheet, if there is one to use yet */
static hlcache_handle *html_css_base(html_content *c)
{
	hlcache_handle *own = c->stylesheets != NULL ?
			c->stylesheets[STYLESHEET_BASE].sheet : NULL;

	if (!html_css_handle_done(own) &&
	    html_css_handle_done(html_css_kept_base))
		return html_css_kept_base;
	return own;
}

/* exported function documented in html/css.h */
nserror html_css_new_stylesheets(html_content *c)
{
	nserror ns_error;
	hlcache_child_context child;

	if (c->stylesheets != NULL) {
		return NSERROR_OK; /* already initialised */
	}

	/* stylesheet 0 is the base style sheet,
	 * stylesheet 1 is the quirks mode style sheet,
	 * stylesheet 2 is the adblocking stylesheet,
	 * stylesheet 3 is the user stylesheet */
	c->stylesheets = calloc(STYLESHEET_START,
			sizeof(struct html_stylesheet));
	if (c->stylesheets == NULL) {
		return NSERROR_NOMEM;
	}

	c->stylesheets[STYLESHEET_BASE].sheet = NULL;
	c->stylesheets[STYLESHEET_QUIRKS].sheet = NULL;
	c->stylesheets[STYLESHEET_ADBLOCK].sheet = NULL;
	c->stylesheets[STYLESHEET_USER].sheet = NULL;
	c->stylesheet_count = STYLESHEET_START;

	child.charset = c->encoding;
	child.quirks = c->base.quirks;

	ns_error = hlcache_handle_retrieve(html_default_stylesheet_url, 0,
			content_get_url(&c->base), NULL,
			html_convert_css_callback, c, &child, CONTENT_CSS,
			&c->stylesheets[STYLESHEET_BASE].sheet);
	if (ns_error != NSERROR_OK) {
		return ns_error;
	}

	c->base.active++;
	NSLOG(netsurf, INFO, "%d fetches active", c->base.active);

	if (html_css_kept_base == NULL && !child.quirks &&
	    hlcache_handle_retrieve(html_default_stylesheet_url, 0,
			content_get_url(&c->base), NULL,
			html_css_kept_callback, NULL, &child, CONTENT_CSS,
			&html_css_kept_base) != NSERROR_OK)
		html_css_kept_base = NULL;

	/* the ad slot sheet goes with ad server blocking: it closes the
	 * space left by the adverts that are no longer fetched */
	if ((nsoption_bool(block_advertisements) ||
	     nsoption_bool(block_ad_hosts))
#ifdef __webos__
	    && !site_ads_page_allowed()
#endif
	    ) {
		ns_error = hlcache_handle_retrieve(html_adblock_stylesheet_url,
				0, content_get_url(&c->base), NULL,
				html_convert_css_callback,
				c, &child, CONTENT_CSS,
				&c->stylesheets[STYLESHEET_ADBLOCK].sheet);
		if (ns_error != NSERROR_OK) {
			return ns_error;
		}

		c->base.active++;
		NSLOG(netsurf, INFO, "%d fetches active", c->base.active);

	}

	ns_error = hlcache_handle_retrieve(html_user_stylesheet_url, 0,
			content_get_url(&c->base), NULL,
			html_convert_css_callback, c, &child, CONTENT_CSS,
			&c->stylesheets[STYLESHEET_USER].sheet);
	if (ns_error != NSERROR_OK) {
		return ns_error;
	}

	c->base.active++;
	NSLOG(netsurf, INFO, "%d fetches active", c->base.active);

	return ns_error;
}



/* is a <style>/<link> element still in the document? (removed ones keep
 * their slot in c->stylesheets, but their rules must stop applying) */
static bool html_css_node_in_document(html_content *c, dom_node *node)
{
	dom_node *n, *up;

	if (node == NULL)
		return true;	/* UA and user sheets */
	n = dom_node_ref(node);
	while (n != NULL) {
		if (n == (dom_node *) c->document) {
			dom_node_unref(n);
			return true;
		}
		up = NULL;
		dom_node_get_parent_node(n, &up);
		dom_node_unref(n);
		n = up;
	}
	return false;
}

/** the i-th stylesheet, if it applies to the document as it is now */
static css_stylesheet *html_css_sheet_in_use(html_content *c, uint32_t i,
		css_origin *origin)
{
	const struct html_stylesheet *hsheet = &c->stylesheets[i];

	*origin = CSS_ORIGIN_AUTHOR;

	/* Filter out stylesheets for non-screen media. */
	/* TODO: We should probably pass the sheet in anyway, and let
	 *       libcss handle the filtering.
	 */
	if (hsheet->unused || !html_css_node_in_document(c, hsheet->node))
		return NULL;

	if (i < STYLESHEET_USER && i != STYLESHEET_ADBLOCK)
		*origin = CSS_ORIGIN_UA;
	else if (i < STYLESHEET_START)
		*origin = CSS_ORIGIN_USER;

	/* a sheet still loading (added by a script) has no content
	 * yet: it is used when it arrives */
	if (hsheet->old_sheet != NULL && (hsheet->sheet == NULL ||
	    content_get_status(hsheet->sheet) != CONTENT_STATUS_DONE))
		return nscss_get_stylesheet(hsheet->old_sheet);
	if (hsheet->sheet != NULL &&
	    hlcache_handle_get_content(hsheet->sheet) != NULL)
		return nscss_get_stylesheet(hsheet->sheet);
	return NULL;
}

/* exported function documented in html/css.h */
bool html_css_restyle_check(html_content *c, css_stylesheet **added,
		unsigned int *n_added)
{
	uint32_t h = 2166136261u, i;
	unsigned int max = *n_added, n = 0, was = 0;
	css_stylesheet **sheets;
	css_origin origin;
	bool part = true, new_layers = false;

	*n_added = 0;
	sheets = malloc((c->stylesheet_count + 1) * sizeof(*sheets));
	for (i = STYLESHEET_BASE; i < c->stylesheet_count && sheets != NULL;
	     i++) {
		css_stylesheet *sheet = html_css_sheet_in_use(c, i, &origin);
		if (sheet == NULL)
			continue;
		sheets[n++] = sheet;
		/* those from before, in their order, with some in between */
		if (was < c->webos_restyle_nsheets &&
		    c->webos_restyle_sheets[was] == sheet) {
			was++;
			if (new_layers && css_stylesheet_has_layers(sheet))
				part = false;
		} else if (*n_added < max && origin == CSS_ORIGIN_AUTHOR &&
			   css_stylesheet_adds_only(sheet)) {
			added[(*n_added)++] = sheet;
			new_layers |= css_stylesheet_has_layers(sheet);
		} else {
			part = false;
#ifdef NS_STALL
			if (c->webos_rebox_count) fprintf(stderr, "RESTYLE sheet %u only-adds %d same %d origin %d %s\n", i,
					css_stylesheet_adds_only(sheet), was, origin, c->stylesheets[i].sheet ? nsurl_access(hlcache_handle_get_url(c->stylesheets[i].sheet)) : "");
#endif
		}
	}
	if (sheets == NULL || was != c->webos_restyle_nsheets)
		part = false;
	free(c->webos_restyle_sheets);
	c->webos_restyle_sheets = sheets;
	c->webos_restyle_nsheets = n;

#define MIX(v) (h = (h ^ (uint32_t) (v)) * 16777619u)
	MIX(c->media.width);
	MIX(c->media.height);
	MIX(c->media.prefers_color_scheme);
	MIX(c->unit_len_ctx.viewport_width);
	MIX(c->unit_len_ctx.viewport_height);
	MIX(c->unit_len_ctx.font_size_default);
	MIX(c->unit_len_ctx.font_size_minimum);
	MIX(c->unit_len_ctx.device_dpi);
	MIX(c->quirks);
#undef MIX
	if (h != c->webos_restyle_key)
		part = false;
	c->webos_restyle_key = h;
	return part;
}

/* exported function documented in html/css.h */
nserror
html_css_new_selection_context(html_content *c, css_select_ctx **ret_select_ctx)
{
	uint32_t i;
	css_error css_ret;
	css_select_ctx *select_ctx;

	/* check that the base stylesheet loaded; layout fails without it */
	if (c->stylesheets[STYLESHEET_BASE].sheet == NULL) {
		return NSERROR_CSS_BASE;
	}

	/* Create selection context */
	css_ret = css_select_ctx_create(&select_ctx);
	if (css_ret != CSS_OK) {
		return css_error_to_nserror(css_ret);
	}

	/* Add sheets to it */
	for (i = STYLESHEET_BASE; i != c->stylesheet_count; i++) {
		css_origin origin;
		css_stylesheet *sheet = html_css_sheet_in_use(c, i, &origin);

		if (sheet != NULL) {
			/* TODO: Pass the sheet's full media query, instead of
			 *       "screen".
			 */
			css_ret = css_select_ctx_append_sheet(select_ctx,
							      sheet,
							      origin,
							      "screen");
			if (css_ret != CSS_OK) {
				css_select_ctx_destroy(select_ctx);
				return css_error_to_nserror(css_ret);
			}
		}
	}

	/* return new selection context to caller */
	*ret_select_ctx = select_ctx;
	return NSERROR_OK;
}


/** the origin of one of the first STYLESHEET_START stylesheets */
static css_origin html_css_base_origin(unsigned int i)
{
	return i < STYLESHEET_USER && i != STYLESHEET_ADBLOCK ?
			CSS_ORIGIN_UA : CSS_ORIGIN_USER;
}

/* exported function documented in html/css.h */
void html_css_base_sheets(html_content *c, css_stylesheet ***sheets,
		unsigned int *n)
{
	unsigned int i;

	*n = 0;
	*sheets = calloc(STYLESHEET_START, sizeof(css_stylesheet *));
	if (*sheets == NULL)
		return;
	for (i = STYLESHEET_BASE; i < STYLESHEET_START; i++) {
		struct html_stylesheet *h = &c->stylesheets[i];
		if (!h->unused && h->sheet != NULL &&
		    hlcache_handle_get_content(h->sheet) != NULL &&
		    nscss_get_stylesheet(h->sheet) != NULL)
			(*sheets)[(*n)++] = nscss_get_stylesheet(h->sheet);
	}
}

/* exported function documented in html/css.h */
nserror html_css_shadow_context(html_content *c, unsigned int n_base,
		css_stylesheet **sheets, unsigned int n, css_select_ctx **ctx)
{
	unsigned int i, b = STYLESHEET_BASE;
	css_error error = css_select_ctx_create(ctx);

	for (i = 0; error == CSS_OK && i < n; i++) {
		css_origin origin = CSS_ORIGIN_AUTHOR;
		if (i < n_base) {
			while (c->stylesheets[b].sheet == NULL ||
			       hlcache_handle_get_content(
					c->stylesheets[b].sheet) == NULL ||
			       nscss_get_stylesheet(c->stylesheets[b].sheet) !=
					sheets[i])
				b++;
			origin = html_css_base_origin(b);
		}
		error = css_select_ctx_append_sheet(*ctx, sheets[i], origin,
				"screen");
		if (error != CSS_OK)
			css_select_ctx_destroy(*ctx);
	}
	return css_error_to_nserror(error);
}

/* exported function documented in html/css.h */
css_stylesheet *html_css_shadow_link(html_content *c, dom_node *link)
{
	unsigned int i;

	i = html_css_link_find(c, link);
	if (i == c->stylesheet_count) {
		/* (not inserted by itself: with what it is in) */
		html_css_process_link(c, link, true);
		if (i >= c->stylesheet_count)
			return NULL;
	}
	if (c->stylesheets[i].unused || c->stylesheets[i].sheet == NULL ||
	    content_get_status(c->stylesheets[i].sheet) != CONTENT_STATUS_DONE)
		return NULL;
	return nscss_get_stylesheet(c->stylesheets[i].sheet);
}


/* exported function documented in html/css.h */
nserror html_css_init(void)
{
	nserror error;

	error = html_css_fetcher_register();
	if (error != NSERROR_OK)
		return error;

	error = nsurl_create("resource:default.css",
			&html_default_stylesheet_url);
	if (error != NSERROR_OK)
		return error;

	error = nsurl_create("resource:adblock.css",
			&html_adblock_stylesheet_url);
	if (error != NSERROR_OK)
		return error;

	error = nsurl_create("resource:quirks.css",
			&html_quirks_stylesheet_url);
	if (error != NSERROR_OK)
		return error;

	error = nsurl_create("resource:user.css",
			&html_user_stylesheet_url);

	return error;
}


/* exported function documented in html/css.h */
void html_css_fini(void)
{
	if (html_user_stylesheet_url != NULL) {
		nsurl_unref(html_user_stylesheet_url);
		html_user_stylesheet_url = NULL;
	}

	if (html_quirks_stylesheet_url != NULL) {
		nsurl_unref(html_quirks_stylesheet_url);
		html_quirks_stylesheet_url = NULL;
	}

	if (html_adblock_stylesheet_url != NULL) {
		nsurl_unref(html_adblock_stylesheet_url);
		html_adblock_stylesheet_url = NULL;
	}

	if (html_default_stylesheet_url != NULL) {
		nsurl_unref(html_default_stylesheet_url);
		html_default_stylesheet_url = NULL;
	}
}


/* is this <style> sheet changed and not yet (re)converted? */
static bool html_css_style_pending(const struct html_stylesheet *h)
{
	dom_html_element_type tag = DOM_HTML_ELEMENT_TYPE__UNKNOWN;

	if (h->node == NULL || h->unused)
		return false;
	if (dom_html_element_get_tag_type(h->node, &tag) != DOM_NO_ERR ||
	    tag != DOM_HTML_ELEMENT_TYPE_STYLE)
		return false;
	return h->modified || h->sheet == NULL ||
		content_get_status(h->sheet) != CONTENT_STATUS_DONE;
}

/* is a stylesheet of the document still being (re)converted?  A rebox
 * then would drop its rules, e.g. styled-components moving the server's
 * <style> into a new one */
bool html_css_sheets_settling(html_content *c)
{
	unsigned int i;

	for (i = STYLESHEET_START; i < c->stylesheet_count; i++) {
		struct html_stylesheet *h = &c->stylesheets[i];
		content_status st;

		if (h->unused || h->node == NULL ||
		    !html_css_node_in_document(c, h->node))
			continue;
		if (h->modified)
			return true;
		if (h->sheet == NULL)
			continue;
		st = content_get_status(h->sheet);
		if (st != CONTENT_STATUS_DONE && st != CONTENT_STATUS_ERROR)
			return true;
	}
	return false;
}

/* exported function documented in html/private.h */
bool html_css_big_style_settling(html_content *c)
{
	unsigned int i;

	for (i = STYLESHEET_START; i < c->stylesheet_count; i++) {
		struct html_stylesheet *h = &c->stylesheets[i];
		dom_html_element_type tag = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
		content_status st;
		size_t size = 0, had = 0;

		if (h->unused || h->node == NULL)
			continue;
		if (h->old_sheet != NULL &&
		    hlcache_handle_get_content(h->old_sheet) != NULL)
			content_get_source_data(h->old_sheet, &had);
		/* (one that is not begun yet has no content, and would say
		 * it failed) */
		if (h->sheet != NULL && !h->modified &&
		    hlcache_handle_get_content(h->sheet) != NULL) {
			st = content_get_status(h->sheet);
			if (st == CONTENT_STATUS_DONE ||
			    st == CONTENT_STATUS_ERROR)
				continue;
		} else if (h->sheet == NULL && !h->modified) {
			continue;
		}
		if (dom_html_element_get_tag_type(h->node, &tag) !=
				DOM_NO_ERR ||
		    tag != DOM_HTML_ELEMENT_TYPE_STYLE ||
		    !html_css_node_in_document(c, h->node))
			continue;
		if (h->modified && h->sheet != NULL &&
		    hlcache_handle_get_content(h->sheet) != NULL)
			content_get_source_data(h->sheet, &had);
		if (h->sheet != NULL && !h->modified &&
		    hlcache_handle_get_content(h->sheet) != NULL) {
			content_get_source_data(h->sheet, &size);
		} else {
			/* not begun: the size of its text */
			dom_node *text = NULL, *next;
			dom_string *data = NULL;
			if (dom_node_get_first_child(h->node, &text) !=
					DOM_NO_ERR)
				text = NULL;
			while (text != NULL) {
				if (dom_node_get_node_value(text, &data) ==
						DOM_NO_ERR && data != NULL) {
					size += dom_string_byte_length(data);
					dom_string_unref(data);
				}
				if (dom_node_get_next_sibling(text, &next) !=
						DOM_NO_ERR)
					next = NULL;
				dom_node_unref(text);
				text = next;
			}
		}
		/* its earlier text goes on styling the page until this is
		 * ready: that will do if it is most of it.  (Smaller ones
		 * are ready within html_webos_rebox()'s shorter wait;
		 * IMDb's 228 kB was not, and its menu lay open meanwhile) */
		if (size > 32 * 1024 && had < size / 2)
			return true;
	}
	return false;
}

/** the sheet with this text, without waiting for its content.  That can take
 * seconds, and scripts may well ask for it again after each change */
static css_stylesheet *html_css_sheet_now(html_content *c, dom_string *text)
{
	const uint8_t *d = (const uint8_t *) dom_string_data(text);
	uint32_t len = dom_string_byte_length(text), h = 2166136261u, i;
	css_stylesheet *sheet;

	if (len < 32 * 1024)
		return nscss_create_sheet_now(d, len, c->encoding,
				nsurl_access(c->base_url), c->base.quirks);
	for (i = 0; i < len; i++)
		h = (h ^ d[i]) * 16777619u;
	if (c->sync_big != NULL && c->sync_big_len == len &&
	    c->sync_big_hash == h)
		return c->sync_big;
	sheet = nscss_create_sheet_now(d, len, c->encoding,
			nsurl_access(c->base_url), c->base.quirks);
	/* (one at a time: another may be in use in the context being made) */
	if (sheet != NULL && c->sync_big == NULL) {
		c->sync_big = sheet;
		c->sync_big_len = len;
		c->sync_big_hash = h;
	}
	return sheet;
}

/* exported function documented in html/css.h */
void html_css_sync_big_free(html_content *c)
{
	if (c->sync_ctx != NULL || c->sync_big == NULL)
		return;
	css_stylesheet_destroy(c->sync_big);
	c->sync_big = NULL;
}

/* exported function documented in html/css.h */
css_select_ctx *html_css_sync_select_ctx(html_content *c,
		css_stylesheet ***temps, unsigned int *ntemps)
{
	css_select_ctx *ctx;
	unsigned int i, n = 0;
	bool pending = false;

	*temps = NULL;
	*ntemps = 0;
	/* nothing changed since the last one was made */
	if (c->sync_ctx != NULL && c->sync_gen == c->dom_generation &&
	    c->sync_nsheets == c->stylesheet_count)
		return c->sync_ctx;
	html_css_sync_select_ctx_free(c);
	for (i = STYLESHEET_START; i < c->stylesheet_count; i++) {
		struct html_stylesheet *h = &c->stylesheets[i];
		bool in_doc;

		pending |= html_css_style_pending(h);
		/* elements removed or put back since the context was made */
		if (h->node != NULL) {
			in_doc = html_css_node_in_document(c, h->node);
			if (in_doc == h->removed) {
				h->removed = !in_doc;
				pending = true;
			}
		}
	}
	if (!pending)
		html_css_sync_big_free(c);
	/* during the parse there is no selection context yet: make one
	 * from the sheets so far */
	if ((!pending && !c->webos_rebox_pending && c->select_ctx != NULL) ||
	    c->stylesheets == NULL || html_css_base(c) == NULL)
		return c->select_ctx;

	if (css_select_ctx_create(&ctx) != CSS_OK)
		return c->select_ctx;
	*temps = calloc(c->stylesheet_count, sizeof(css_stylesheet *));
	if (*temps == NULL) {
		css_select_ctx_destroy(ctx);
		return c->select_ctx;
	}
	for (i = STYLESHEET_BASE; i != c->stylesheet_count; i++) {
		struct html_stylesheet *h = &c->stylesheets[i];
		css_stylesheet *sheet = NULL;
		css_origin origin = CSS_ORIGIN_AUTHOR;

		if (h->unused || !html_css_node_in_document(c, h->node))
			continue;
		if (i < STYLESHEET_USER && i != STYLESHEET_ADBLOCK)
			origin = CSS_ORIGIN_UA;
		else if (i < STYLESHEET_START)
			origin = CSS_ORIGIN_USER;

		if (i >= STYLESHEET_START && html_css_style_pending(h)) {
			dom_string *text = NULL;
			if (dom_node_get_text_content(h->node, &text) ==
					DOM_NO_ERR && text != NULL) {
				sheet = html_css_sheet_now(c, text);
				dom_string_unref(text);
				if (sheet != NULL && sheet != c->sync_big)
					(*temps)[n++] = sheet;
			}
		} else {
			hlcache_handle *from = i == STYLESHEET_BASE ?
					html_css_base(c) : h->sheet;
			if (from != NULL &&
			    hlcache_handle_get_content(from) != NULL)
				sheet = nscss_get_stylesheet(from);
		}
		if (sheet != NULL)
			css_select_ctx_append_sheet(ctx, sheet, origin,
					"screen");
	}
	/* kept until the document changes */
	c->sync_ctx = ctx;
	c->sync_temps = *temps;
	c->sync_ntemps = n;
	c->sync_gen = c->dom_generation;
	c->sync_nsheets = c->stylesheet_count;
	*temps = NULL;
	*ntemps = 0;
	return ctx;
}

/* exported function documented in html/css.h */
bool html_css_sheets_in(html_content *c)
{
	unsigned int i;

	if (!html_css_handle_done(html_css_base(c)))
		return false;
	for (i = STYLESHEET_START; i < c->stylesheet_count; i++) {
		const struct html_stylesheet *h = &c->stylesheets[i];
		if (h->sheet != NULL && !h->unused &&
		    !html_css_style_pending(h) &&
		    !html_css_handle_done(h->sheet) &&
		    html_css_node_in_document(c, h->node))
			return false;
	}
	return true;
}

/* exported function documented in html/css.h */
size_t html_css_style_to_parse(html_content *c)
{
	unsigned int i;
	size_t all = 0;

	for (i = STYLESHEET_START; i < c->stylesheet_count; i++) {
		struct html_stylesheet *h = &c->stylesheets[i];
		dom_string *text = NULL;

		if (!html_css_style_pending(h) ||
		    !html_css_node_in_document(c, h->node) ||
		    dom_node_get_text_content(h->node, &text) != DOM_NO_ERR ||
		    text == NULL)
			continue;
		if (c->sync_big == NULL ||
		    c->sync_big_len != dom_string_byte_length(text))
			all += dom_string_byte_length(text);
		dom_string_unref(text);
	}
	return all;
}

/* exported function documented in html/css.h */
void html_css_sync_select_ctx_free(html_content *c)
{
	unsigned int i;

	if (c->sync_ctx == NULL)
		return;
	css_select_ctx_destroy(c->sync_ctx);
	for (i = 0; i < c->sync_ntemps; i++)
		css_stylesheet_destroy(c->sync_temps[i]);
	free(c->sync_temps);
	c->sync_ctx = NULL;
	c->sync_temps = NULL;
	c->sync_ntemps = 0;
}

/* exported function documented in html/css.h */
void html_css_sync_select_ctx_done(html_content *c, css_select_ctx *ctx,
		css_stylesheet **temps, unsigned int ntemps)
{
	unsigned int i;

	if (ctx == c->select_ctx || ctx == c->sync_ctx)
		return;
	css_select_ctx_destroy(ctx);
	for (i = 0; i < ntemps; i++)
		css_stylesheet_destroy(temps[i]);
	free(temps);
}
