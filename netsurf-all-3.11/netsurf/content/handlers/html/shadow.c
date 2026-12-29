/*
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 * Licensed under the GNU General Public License, http://www.opensource.org/licenses/gpl-license.php
 */

/**
 * \file
 * Shadow trees' stylesheets (see shadow.h)
 */

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "utils/errors.h"
#include "utils/nsurl.h"
#include "utils/corestrings.h"
#include "netsurf/content.h"
#include "content/hlcache.h"
#include "css/css.h"
#include "css/select.h"

#include "html/html.h"
#include "html/private.h"
#include "html/css.h"
#include "html/shadow.h"

/** a stylesheet from a script or a <style> */
struct shadow_sheet {
	uint64_t hash;		/**< of the text */
	size_t len;
	char *text;		/**< NULL once parsed */
	css_stylesheet *sheet;	/**< NULL until needed, or if that failed */
};

/** a selection context, and what it is of */
struct shadow_ctx {
	css_select_ctx *ctx;
	unsigned int n;
	css_stylesheet **sheets;	/**< not owned */
};

struct html_shadow {
	struct shadow_sheet *sheets;
	unsigned int n_sheets;
	struct shadow_ctx *ctxs;
	unsigned int n_ctxs;
	unsigned int epoch;	/**< changed when the contexts are dropped */
	dom_node **tpls;	/**< <template shadowrootmode>s to turn */
	unsigned int n_tpls;
};

/** what is kept on a shadow root */
struct shadow_root {
	css_select_ctx *ctx;	/**< valid while these are as they were: */
	unsigned int gen;
	unsigned int epoch;
	css_select_ctx *styled;	/**< what the styles in it were selected by */
	unsigned int styled_epoch;
	unsigned int n;
	unsigned int adopted[];
};

static struct html_shadow *shadow_of(html_content *c)
{
	if (c->shadow == NULL) {
		c->shadow = calloc(1, sizeof(*c->shadow));
		if (c->shadow != NULL)
			c->shadow->epoch = 1;
	}
	return c->shadow;
}

/* exported function documented in html/shadow.h */
unsigned int html_shadow_sheet(html_content *c, const char *text, size_t len)
{
	struct html_shadow *s = shadow_of(c);
	struct shadow_sheet *n;
	uint64_t h = 14695981039346656037ull;
	unsigned int i;

	if (s == NULL)
		return 0;
	for (i = 0; i < len; i++)
		h = (h ^ (uint8_t) text[i]) * 1099511628211ull;
	for (i = 0; i < s->n_sheets; i++)
		if (s->sheets[i].hash == h && s->sheets[i].len == len)
			return i + 1;
	if ((s->n_sheets & 15) == 0) {
		n = realloc(s->sheets, (s->n_sheets + 16) * sizeof(*n));
		if (n == NULL)
			return 0;
		s->sheets = n;
	}
	n = &s->sheets[s->n_sheets];
	n->hash = h;
	n->len = len;
	n->sheet = NULL;
	n->text = malloc(len + 1);
	if (n->text == NULL)
		return 0;
	memcpy(n->text, text, len);
	n->text[len] = 0;
	return ++s->n_sheets;
}

/** the parsed stylesheet, or NULL */
static css_stylesheet *sheet_get(html_content *c, unsigned int id)
{
	struct shadow_sheet *s;

	if (id == 0 || c->shadow == NULL || id > c->shadow->n_sheets)
		return NULL;
	s = &c->shadow->sheets[id - 1];
	if (s->text != NULL) {
		s->sheet = nscss_create_sheet_now((const uint8_t *) s->text,
				s->len, c->encoding, nsurl_access(c->base_url),
				c->base.quirks);
		free(s->text);
		s->text = NULL;
	}
	return s->sheet;
}

/* exported function documented in html/shadow.h */
bool html_shadow_adopt(html_content *c, dom_document_fragment *root,
		const unsigned int *sheets, unsigned int n)
{
	void **data = dom_shadow_root_data(root, free);
	struct shadow_root *r;

	(void) c;
	r = calloc(1, sizeof(*r) + n * sizeof(r->adopted[0]));
	if (r == NULL)
		return false;
	r->n = n;
	if (n > 0)
		memcpy(r->adopted, sheets, n * sizeof(r->adopted[0]));
	if (*data != NULL) {
		r->styled = ((struct shadow_root *) *data)->styled;
		r->styled_epoch = ((struct shadow_root *) *data)->styled_epoch;
	}
	free(*data);
	*data = r;
	return true;
}

/** list of the stylesheets a shadow tree has */
struct sheet_list {
	css_stylesheet **s;
	unsigned int n, a;
};

static void list_add(struct sheet_list *l, css_stylesheet *sheet)
{
	if (sheet == NULL)
		return;
	if (l->n == l->a) {
		unsigned int a = l->a * 2 + 8;
		css_stylesheet **s = realloc(l->s, a * sizeof(*s));
		if (s == NULL)
			return;
		l->s = s;
		l->a = a;
	}
	l->s[l->n++] = sheet;
}

/** media="" allows screens, or is not there (as html_css_process_style) */
static bool screen_media(dom_node *n)
{
	dom_string *v = NULL;
	bool ok = true;

	if (dom_element_get_attribute(n, corestring_dom_media, &v) ==
			DOM_NO_ERR && v != NULL) {
		const char *s = dom_string_data(v);
		ok = dom_string_byte_length(v) == 0 ||
				strstr(s, "print") == NULL ||
				strstr(s, "screen") != NULL ||
				strstr(s, "all") != NULL;
		dom_string_unref(v);
	}
	return ok;
}

/** add the <style> and <link> sheets among the nodes of a shadow tree */
static void list_elements(html_content *c, dom_document_fragment *root,
		struct sheet_list *l)
{
	dom_node *n = dom_node_ref(root), *x;

	while (n != NULL) {
		dom_node_type t = DOM_TEXT_NODE;
		dom_html_element_type tag = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
		bool descend = true;

		dom_node_get_node_type(n, &t);
		if (t == DOM_ELEMENT_NODE)
			dom_html_element_get_tag_type(n, &tag);
		if (tag == DOM_HTML_ELEMENT_TYPE_TEMPLATE) {
			descend = false;
		} else if (tag == DOM_HTML_ELEMENT_TYPE_STYLE) {
			dom_string *text = NULL;
			descend = false;
			if (screen_media(n) &&
			    dom_node_get_text_content(n, &text) == DOM_NO_ERR &&
			    text != NULL) {
				list_add(l, sheet_get(c, html_shadow_sheet(c,
						dom_string_data(text),
						dom_string_byte_length(text))));
				dom_string_unref(text);
			}
		} else if (tag == DOM_HTML_ELEMENT_TYPE_LINK) {
			list_add(l, html_css_shadow_link(c, n));
		}

		x = NULL;
		if (descend)
			dom_node_get_first_child(n, &x);
		while (x == NULL && n != (dom_node *) root) {
			dom_node_get_next_sibling(n, &x);
			if (x == NULL) {
				dom_node *up = NULL;
				dom_node_get_parent_node(n, &up);
				dom_node_unref(n);
				n = up;
				if (n == NULL)
					return;
			}
		}
		dom_node_unref(n);
		n = x;
	}
}

/* exported function documented in html/shadow.h */
css_select_ctx *html_shadow_select_ctx(html_content *c,
		dom_document_fragment *root)
{
	struct html_shadow *s = shadow_of(c);
	void **data = dom_shadow_root_data(root, free);
	struct shadow_root *r = *data;
	struct sheet_list l = { NULL, 0, 0 };
	struct shadow_ctx *x;
	unsigned int i, ua;

	if (s == NULL || c->stylesheets == NULL)
		return NULL;
	if (r != NULL && r->ctx != NULL && r->epoch == s->epoch &&
	    r->gen == c->dom_generation)
		return r->ctx;
	if (r == NULL) {
		if (!html_shadow_adopt(c, root, NULL, 0))
			return NULL;
		r = *data;
	}

	/* the browser's and the user's own come first, by origin */
	html_css_base_sheets(c, &l.s, &l.n);
	l.a = ua = l.n;
	list_elements(c, root, &l);
	for (i = 0; i < r->n; i++)
		list_add(&l, sheet_get(c, r->adopted[i]));

	for (i = 0; i < s->n_ctxs; i++)
		if (s->ctxs[i].n == l.n && (l.n == 0 || memcmp(s->ctxs[i].sheets,
				l.s, l.n * sizeof(*l.s)) == 0))
			break;
	if (i == s->n_ctxs) {
		if ((s->n_ctxs & 15) == 0) {
			x = realloc(s->ctxs, (s->n_ctxs + 16) * sizeof(*x));
			if (x == NULL) {
				free(l.s);
				return NULL;
			}
			s->ctxs = x;
		}
		x = &s->ctxs[i];
		x->n = l.n;
		x->sheets = l.s;
		if (html_css_shadow_context(c, ua, l.s, l.n, &x->ctx) !=
				NSERROR_OK) {
			free(l.s);
			return NULL;
		}
		s->n_ctxs++;
	} else {
		free(l.s);
	}
	r->ctx = s->ctxs[i].ctx;
	r->gen = c->dom_generation;
	r->epoch = s->epoch;
	return r->ctx;
}

/* exported function documented in html/shadow.h */
bool html_shadow_styled(html_content *c, dom_document_fragment *root)
{
	css_select_ctx *now = html_shadow_select_ctx(c, root);
	struct shadow_root *r = *dom_shadow_root_data(root, free);
	bool same;

	if (now == NULL || r == NULL)
		return false;
	same = r->styled == now && r->styled_epoch == r->epoch;
	r->styled = now;
	r->styled_epoch = r->epoch;
	return same;
}

/* exported function documented in html/shadow.h */
bool html_shadow_uses(html_content *c, const css_stylesheet *sheet)
{
	struct html_shadow *s = c->shadow;
	unsigned int i, j;

	for (i = 0; s != NULL && i < s->n_ctxs; i++)
		for (j = 0; j < s->ctxs[i].n; j++)
			if (s->ctxs[i].sheets[j] == sheet)
				return true;
	return false;
}

/* exported function documented in html/shadow.h */
void html_shadow_flush(html_content *c)
{
	struct html_shadow *s = c->shadow;
	unsigned int i;

	if (s == NULL)
		return;
	s->epoch++;
	for (i = 0; i < s->n_ctxs; i++) {
		css_select_ctx_destroy(s->ctxs[i].ctx);
		free(s->ctxs[i].sheets);
	}
	free(s->ctxs);
	s->ctxs = NULL;
	s->n_ctxs = 0;
}

/* exported function documented in html/shadow.h */
void html_shadow_fini(html_content *c)
{
	struct html_shadow *s = c->shadow;
	unsigned int i;

	if (s == NULL)
		return;
	html_shadow_flush(c);
	for (i = 0; i < s->n_tpls; i++)
		dom_node_unref(s->tpls[i]);
	free(s->tpls);
	for (i = 0; i < s->n_sheets; i++) {
		free(s->sheets[i].text);
		if (s->sheets[i].sheet != NULL)
			css_stylesheet_destroy(s->sheets[i].sheet);
	}
	free(s->sheets);
	free(s);
	c->shadow = NULL;
}

/* exported function documented in html/shadow.h */
void html_shadow_stats(html_content *c, unsigned int *ctxs,
		unsigned int *sheets, size_t *bytes)
{
	struct html_shadow *s = c->shadow;
	unsigned int i;

	*ctxs = *sheets = 0;
	*bytes = 0;
	if (s == NULL)
		return;
	*ctxs = s->n_ctxs;
	*sheets = s->n_sheets;
	for (i = 0; i < s->n_sheets; i++) {
		size_t sz = 0;
		if (s->sheets[i].sheet != NULL &&
		    css_stylesheet_size(s->sheets[i].sheet, &sz) == CSS_OK)
			*bytes += sz;
	}
}

/* exported function documented in html/shadow.h */
dom_exception html_shadow_in_document(html_content *c, dom_node *node,
		bool *in)
{
	dom_node *p;

	if (!dom_shadow_used())
		return dom_node_contains(c->document, node, in);
	while ((p = dom_node_composed_parent(node)) != NULL)
		node = p;
	*in = node == (dom_node *) c->document;
	return DOM_NO_ERR;
}

/** is n a <template shadowrootmode="open|closed">? */
static bool is_shadow_template(dom_node *n)
{
	dom_string *name = NULL, *attr = NULL, *mode = NULL;
	bool r = false;

	if (dom_node_get_node_name(n, &name) != DOM_NO_ERR || name == NULL)
		return false;
	if (dom_string_byte_length(name) == 8 &&
	    strncasecmp(dom_string_data(name), "template", 8) == 0 &&
	    dom_string_create((const uint8_t *) "shadowrootmode", 14,
			&attr) == DOM_NO_ERR) {
		if (dom_element_get_attribute(n, attr, &mode) == DOM_NO_ERR &&
		    mode != NULL) {
			size_t l = dom_string_byte_length(mode);
			const char *m = dom_string_data(mode);
			r = (l == 4 && strncasecmp(m, "open", 4) == 0) ||
				(l == 6 && strncasecmp(m, "closed", 6) == 0);
			dom_string_unref(mode);
		}
		dom_string_unref(attr);
	}
	dom_string_unref(name);
	return r;
}

/* exported function documented in html/shadow.h */
void html_shadow_template_seen(html_content *c, dom_node *node)
{
	struct html_shadow *s;
	dom_node **t;

	if (c->parse_completed || !is_shadow_template(node) ||
	    (s = shadow_of(c)) == NULL)
		return;
	t = realloc(s->tpls, (s->n_tpls + 1) * sizeof(*t));
	if (t == NULL)
		return;
	s->tpls = t;
	t[s->n_tpls++] = dom_node_ref(node);
}

/* exported function documented in html/shadow.h */
bool html_shadow_from_template(html_content *c, dom_node *tpl)
{
	dom_document_fragment *f = NULL;
	dom_node *host = NULL, *kid = NULL, *r = NULL;
	bool ok = false;

	if (!is_shadow_template(tpl) ||
	    dom_node_get_parent_node(tpl, &host) != DOM_NO_ERR || host == NULL)
		return false;
	if (dom_document_create_document_fragment(c->document, &f) ==
			DOM_NO_ERR && f != NULL &&
	    dom_element_attach_shadow((dom_element *) host, f) == DOM_NO_ERR) {
		ok = true;
		c->webos_shadow = true;
		/* out of the document first: one change, not one a child */
		if (dom_node_remove_child(host, tpl, &r) == DOM_NO_ERR &&
		    r != NULL)
			dom_node_unref(r);
		while (dom_node_get_first_child(tpl, &kid) == DOM_NO_ERR &&
		       kid != NULL) {
			r = NULL;
			ok = dom_node_append_child(f, kid, &r) == DOM_NO_ERR;
			if (r != NULL)
				dom_node_unref(r);
			dom_node_unref(kid);
			kid = NULL;
			if (!ok)
				break;
		}
	}
	if (f != NULL)
		dom_node_unref((dom_node *) f);
	dom_node_unref(host);
	return ok;
}

/** has the parser left node n? */
static bool parser_left(html_content *c, dom_node *n)
{
	while (n != NULL && n != (dom_node *) c->document) {
		dom_node *next = NULL;
		if (dom_node_get_next_sibling(n, &next) == DOM_NO_ERR &&
		    next != NULL) {
			dom_node_unref(next);
			return true;
		}
		n = dom_node_composed_parent(n);
	}
	return false;
}

/* exported function documented in html/shadow.h */
void html_shadow_templates(html_content *c)
{
	struct html_shadow *s = c->shadow;
	unsigned int i, n = 0;
	dom_node **t;

	if (s == NULL || s->n_tpls == 0)
		return;
	/* (moving nodes about may find more) */
	t = s->tpls;
	i = s->n_tpls;
	s->tpls = NULL;
	s->n_tpls = 0;
	for (n = 0; n < i; n++) {
		if (c->parse_completed || parser_left(c, t[n]))
			html_shadow_from_template(c, t[n]);
		else
			html_shadow_template_seen(c, t[n]);
		dom_node_unref(t[n]);
	}
	free(t);
}
