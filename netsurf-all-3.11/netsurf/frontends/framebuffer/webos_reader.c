/*
 * Copyright 2026 NetSurf webOS port
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 */

/**
 * \file
 * Reader view for the webOS frontend.
 *
 * Finds the main article in the current page (paragraph scoring in the
 * spirit of Arc90 Readability), copies its text, headings, lists, links
 * and images into a plain page with a comfortable reading style, and
 * opens that page.  Works on the parsed DOM, so it needs no JavaScript.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdbool.h>
#include <dom/dom.h>

#include "utils/log.h"
#include "utils/nsurl.h"
#include "netsurf/browser_window.h"
#include "netsurf/content.h"
#include "content/hlcache.h"
#include "desktop/browser_history.h"
#include "desktop/browser_private.h"
#include "html/html_save.h"
/* from html/box_special.h (that header needs html internals) */
char *html_image_source(dom_node *img);

#include "framebuffer/webos.h"

#define READER_MAX_OUT (2 * 1024 * 1024)
#define READER_MAX_CAND 2048

struct sbuf {
	char *d;
	size_t len, cap;
	bool full;
};

static void sb_add(struct sbuf *b, const char *s, size_t n)
{
	if (b->full)
		return;
	if (b->len + n + 1 > READER_MAX_OUT) {
		b->full = true;
		return;
	}
	if (b->len + n + 1 > b->cap) {
		size_t nc = b->cap ? b->cap * 2 : 16384;
		char *nd;
		while (nc < b->len + n + 1)
			nc *= 2;
		nd = realloc(b->d, nc);
		if (nd == NULL) {
			b->full = true;
			return;
		}
		b->d = nd;
		b->cap = nc;
	}
	memcpy(b->d + b->len, s, n);
	b->len += n;
	b->d[b->len] = 0;
}

static void sb_str(struct sbuf *b, const char *s)
{
	sb_add(b, s, strlen(s));
}

static void sb_esc(struct sbuf *b, const char *s, size_t n, bool attr)
{
	size_t i, st = 0;
	for (i = 0; i < n; i++) {
		const char *r = NULL;
		switch (s[i]) {
		case '&': r = "&amp;"; break;
		case '<': r = "&lt;"; break;
		case '>': r = "&gt;"; break;
		case '"': if (attr) r = "&quot;"; break;
		}
		if (r != NULL) {
			sb_add(b, s + st, i - st);
			sb_str(b, r);
			st = i + 1;
		}
	}
	sb_add(b, s + st, n - st);
}

/* --- small DOM helpers -------------------------------------------- */

static bool node_tag(dom_node *n, char *tag, size_t sz)
{
	dom_node_type t;
	dom_string *name = NULL;
	if (dom_node_get_node_type(n, &t) != DOM_NO_ERR ||
	    t != DOM_ELEMENT_NODE)
		return false;
	if (dom_node_get_node_name(n, &name) != DOM_NO_ERR || name == NULL)
		return false;
	snprintf(tag, sz, "%s", dom_string_data(name));
	dom_string_unref(name);
	return true;
}

static char *node_attr(dom_node *n, const char *a)
{
	dom_string *nm = NULL, *v = NULL;
	char *r = NULL;
	if (dom_string_create((const uint8_t *)a, strlen(a), &nm) != DOM_NO_ERR)
		return NULL;
	if (dom_element_get_attribute(n, nm, &v) == DOM_NO_ERR && v != NULL) {
		r = strndup(dom_string_data(v), dom_string_byte_length(v));
		dom_string_unref(v);
	}
	dom_string_unref(nm);
	return r;
}

static size_t node_text_len(dom_node *n, int *commas)
{
	dom_string *s = NULL;
	size_t l = 0, i;
	const char *d;
	if (dom_node_get_text_content(n, &s) != DOM_NO_ERR || s == NULL)
		return 0;
	d = dom_string_data(s);
	l = dom_string_byte_length(s);
	if (commas != NULL)
		for (i = 0; i < l; i++)
			if (d[i] == ',')
				(*commas)++;
	/* don't count runs of whitespace */
	{
		size_t real = 0;
		bool sp = true;
		for (i = 0; i < l; i++) {
			bool ws = (d[i] == ' ' || d[i] == '\n' ||
				   d[i] == '\t' || d[i] == '\r');
			if (!ws || !sp)
				real++;
			sp = ws;
		}
		l = real;
	}
	dom_string_unref(s);
	return l;
}

static bool tag_in(const char *tag, const char *const *list)
{
	int i;
	for (i = 0; list[i] != NULL; i++)
		if (strcasecmp(tag, list[i]) == 0)
			return true;
	return false;
}

/* elements never worth reading */
static const char *const skip_tags[] = {
	"SCRIPT", "STYLE", "NOSCRIPT", "TEMPLATE", "IFRAME", "FRAME",
	"OBJECT", "EMBED", "SVG", "CANVAS", "FORM", "BUTTON", "INPUT",
	"SELECT", "TEXTAREA", "NAV", "ASIDE", "FOOTER", "DIALOG", "MENU",
	"LINK", "META", "HEAD", "LABEL", NULL };

static const char *const neg_words[] = {
	"comment", "footer", "footnote-ref", "masthead", "sidebar", "sponsor",
	"share", "social", "related", "promo", "advert", "ad-", "ads",
	"banner", "cookie", "consent", "newsletter", "subscribe", "popup",
	"modal", "breadcrumb", "pagination", "nav", "menu", "widget",
	"outbrain", "taboola", "hidden", "skip", "toolbar", NULL };

static const char *const pos_words[] = {
	"article", "body", "content", "entry", "main", "page", "post",
	"text", "story", "blog", "prose", NULL };

static int word_hits(const char *s, const char *const *words)
{
	int i, n = 0;
	char low[256];
	size_t j;
	if (s == NULL)
		return 0;
	for (j = 0; j < sizeof(low) - 1 && s[j]; j++)
		low[j] = (s[j] >= 'A' && s[j] <= 'Z') ? s[j] + 32 : s[j];
	low[j] = 0;
	for (i = 0; words[i] != NULL; i++)
		if (strstr(low, words[i]) != NULL)
			n++;
	return n;
}

/* class/id weight: >0 promising, <0 boilerplate */
static int class_weight(dom_node *n)
{
	int w = 0;
	char *c = node_attr(n, "class");
	char *i = node_attr(n, "id");
	char *r = node_attr(n, "role");
	char *h = node_attr(n, "aria-hidden");
	if (word_hits(c, neg_words)) w -= 25;
	if (word_hits(i, neg_words)) w -= 25;
	if (word_hits(c, pos_words)) w += 25;
	if (word_hits(i, pos_words)) w += 25;
	if (r != NULL && (strcmp(r, "navigation") == 0 ||
			  strcmp(r, "banner") == 0 ||
			  strcmp(r, "complementary") == 0 ||
			  strcmp(r, "contentinfo") == 0 ||
			  strcmp(r, "dialog") == 0))
		w -= 50;
	if (r != NULL && strcmp(r, "main") == 0)
		w += 25;
	if (h != NULL && strcmp(h, "true") == 0)
		w -= 50;
	free(c); free(i); free(r); free(h);
	return w;
}

/* --- scoring -------------------------------------------------------- */

struct cand {
	dom_node *node;
	double score;
};

struct scorer {
	struct cand c[READER_MAX_CAND];
	int n;
};

static struct cand *cand_get(struct scorer *s, dom_node *node)
{
	int i;
	char tag[32];
	for (i = 0; i < s->n; i++)
		if (s->c[i].node == node)
			return &s->c[i];
	if (s->n >= READER_MAX_CAND)
		return NULL;
	s->c[s->n].node = node;
	dom_node_ref(node);
	s->c[s->n].score = class_weight(node);
	if (node_tag(node, tag, sizeof(tag))) {
		if (strcasecmp(tag, "ARTICLE") == 0 ||
		    strcasecmp(tag, "MAIN") == 0)
			s->c[s->n].score += 20;
		else if (strcasecmp(tag, "DIV") == 0 ||
			 strcasecmp(tag, "SECTION") == 0)
			s->c[s->n].score += 5;
		else if (strcasecmp(tag, "BLOCKQUOTE") == 0 ||
			 strcasecmp(tag, "PRE") == 0 ||
			 strcasecmp(tag, "TD") == 0)
			s->c[s->n].score += 3;
		else if (strcasecmp(tag, "BODY") == 0)
			s->c[s->n].score -= 5;
	}
	return &s->c[s->n++];
}

static void score_walk(struct scorer *s, dom_node *n, int depth)
{
	dom_node *c = NULL, *next;
	char tag[32];

	if (depth > 60)
		return;
	dom_node_get_first_child(n, &c);
	while (c != NULL) {
		if (node_tag(c, tag, sizeof(tag))) {
			if (tag_in(tag, skip_tags) || class_weight(c) <= -50) {
				/* boilerplate subtree */
			} else if (strcasecmp(tag, "P") == 0 ||
				   strcasecmp(tag, "PRE") == 0 ||
				   strcasecmp(tag, "TD") == 0) {
				int commas = 0;
				size_t len = node_text_len(c, &commas);
				if (len >= 25) {
					double sc = 1 + commas +
						(len / 100 > 3 ? 3 : len / 100);
					dom_node *p = NULL, *gp = NULL;
					struct cand *k;
					dom_node_get_parent_node(c, &p);
					if (p != NULL) {
						if ((k = cand_get(s, p)) != NULL)
							k->score += sc;
						dom_node_get_parent_node(p, &gp);
						if (gp != NULL) {
							if ((k = cand_get(s, gp)) != NULL)
								k->score += sc / 2;
							dom_node_unref(gp);
						}
						dom_node_unref(p);
					}
				}
			} else {
				score_walk(s, c, depth + 1);
			}
		}
		next = NULL;
		dom_node_get_next_sibling(c, &next);
		dom_node_unref(c);
		c = next;
	}
}

/* fraction of a node's text that is inside links */
static size_t link_text(dom_node *n, int depth)
{
	dom_node *c = NULL, *next;
	char tag[32];
	size_t l = 0;
	if (depth > 60)
		return 0;
	dom_node_get_first_child(n, &c);
	while (c != NULL) {
		if (node_tag(c, tag, sizeof(tag))) {
			if (strcasecmp(tag, "A") == 0)
				l += node_text_len(c, NULL);
			else
				l += link_text(c, depth + 1);
		}
		next = NULL;
		dom_node_get_next_sibling(c, &next);
		dom_node_unref(c);
		c = next;
	}
	return l;
}

/* --- output --------------------------------------------------------- */

static const char *const keep_tags[] = {
	"P", "H1", "H2", "H3", "H4", "H5", "H6", "UL", "OL", "LI", "DL", "DT",
	"DD", "BLOCKQUOTE", "PRE", "CODE", "EM", "STRONG", "B", "I", "U",
	"SUB", "SUP", "BR", "HR", "FIGURE", "FIGCAPTION", "TABLE", "THEAD",
	"TBODY", "TR", "TD", "TH", "CAPTION", "DIV", "SECTION", "ARTICLE",
	"MAIN", "HEADER", "SMALL", "MARK", "Q", "CITE", "ABBR", "TIME",
	"KBD", "SAMP", "VAR", "DEL", "INS", "S", NULL };

static const char *const void_tags[] = { "BR", "HR", NULL };

static void emit(struct sbuf *b, dom_node *n, int depth, bool *have_h1)
{
	dom_node *c = NULL, *next;
	dom_node_type t;
	char tag[32];

	if (depth > 80 || b->full)
		return;
	dom_node_get_first_child(n, &c);
	while (c != NULL && !b->full) {
		if (dom_node_get_node_type(c, &t) == DOM_NO_ERR &&
		    t == DOM_TEXT_NODE) {
			dom_string *s = NULL;
			if (dom_node_get_text_content(c, &s) == DOM_NO_ERR &&
			    s != NULL) {
				sb_esc(b, dom_string_data(s),
				       dom_string_byte_length(s), false);
				dom_string_unref(s);
			}
		} else if (node_tag(c, tag, sizeof(tag)) &&
			   !tag_in(tag, skip_tags) &&
			   class_weight(c) > -25) {
			if (strcasecmp(tag, "IMG") == 0) {
				char *src = html_image_source(c);
				char *alt = node_attr(c, "alt");
				if (src != NULL &&
				    strncasecmp(src, "data:", 5) != 0) {
					sb_str(b, "<img src=\"");
					sb_esc(b, src, strlen(src), true);
					sb_str(b, "\"");
					if (alt != NULL) {
						sb_str(b, " alt=\"");
						sb_esc(b, alt, strlen(alt), true);
						sb_str(b, "\"");
					}
					sb_str(b, ">");
				}
				free(src);
				free(alt);
			} else if (strcasecmp(tag, "A") == 0) {
				char *href = node_attr(c, "href");
				if (href != NULL &&
				    strncasecmp(href, "javascript:", 11) != 0) {
					sb_str(b, "<a href=\"");
					sb_esc(b, href, strlen(href), true);
					sb_str(b, "\">");
					emit(b, c, depth + 1, have_h1);
					sb_str(b, "</a>");
				} else {
					emit(b, c, depth + 1, have_h1);
				}
				free(href);
			} else if (strcasecmp(tag, "PICTURE") == 0) {
				/* the img inside carries the chosen source */
				emit(b, c, depth + 1, have_h1);
			} else if (tag_in(tag, keep_tags)) {
				const char *ot = tag;
				char low[32];
				size_t i;
				if (strcasecmp(tag, "SECTION") == 0 ||
				    strcasecmp(tag, "ARTICLE") == 0 ||
				    strcasecmp(tag, "MAIN") == 0 ||
				    strcasecmp(tag, "HEADER") == 0)
					ot = "DIV";
				for (i = 0; ot[i] && i < sizeof(low) - 1; i++)
					low[i] = (ot[i] >= 'A' && ot[i] <= 'Z') ?
						ot[i] + 32 : ot[i];
				low[i] = 0;
				if (strcmp(low, "h1") == 0)
					*have_h1 = true;
				sb_str(b, "<");
				sb_str(b, low);
				sb_str(b, ">");
				if (!tag_in(tag, void_tags)) {
					emit(b, c, depth + 1, have_h1);
					sb_str(b, "</");
					sb_str(b, low);
					sb_str(b, ">");
				}
			} else {
				/* unknown/inline wrapper (span, font, ...) */
				emit(b, c, depth + 1, have_h1);
			}
		}
		next = NULL;
		dom_node_get_next_sibling(c, &next);
		dom_node_unref(c);
		c = next;
	}
	if (c != NULL)
		dom_node_unref(c);
}

static char *doc_title(dom_document *doc)
{
	dom_html_document *hd = (dom_html_document *)doc;
	dom_string *t = NULL;
	char *r = NULL;
	if (dom_html_document_get_title(hd, &t) == DOM_NO_ERR && t != NULL) {
		r = strndup(dom_string_data(t), dom_string_byte_length(t));
		dom_string_unref(t);
	}
	return r;
}

static const char reader_css[] =
	"body{background:#f7f3ea;color:#222;margin:0;padding:0}"
	"#r{max-width:44em;margin:0 auto;padding:1.2em 2em 4em;"
	"font-family:serif;font-size:125%;line-height:1.55}"
	"#r h1{font-family:sans-serif;font-size:1.6em;line-height:1.2;"
	"margin:.3em 0 .2em}"
	"#r h2,#r h3,#r h4{font-family:sans-serif;line-height:1.25}"
	"#src{font-family:sans-serif;font-size:.75em;color:#777;"
	"margin-bottom:1.5em;border-bottom:1px solid #ddd;padding-bottom:.6em}"
	"#r img{max-width:100%;height:auto;display:block;margin:.6em auto}"
	"#r a{color:#1a5ea8}"
	"#r pre{font-size:.8em;background:#eee8dc;padding:.6em;"
	"white-space:pre-wrap}"
	"#r blockquote{margin:1em 0;padding-left:1em;border-left:3px solid #ccc;"
	"color:#555}"
	"#r figcaption{font-size:.8em;color:#666;text-align:center}"
	"#r table{border-collapse:collapse}"
	"#r td,#r th{border:1px solid #ddd;padding:.2em .4em}";

/* exported interface documented in webos.h */
/* is this address one of the pages made here */
bool webos_reader_is_page(nsurl *url)
{
	static const char pre[] = "file://" WEBOS_USER_DIR "/reader-";

	return url != NULL &&
		strncmp(nsurl_access(url), pre, sizeof(pre) - 1) == 0;
}

/* back from reader view to the page it was made from */
static bool reader_close(struct browser_window *bw, struct hlcache_handle *h)
{
	/* the page's <base> is the address of the original */
	nsurl *page = html_get_base_url(h);
	struct history_entry *back = NULL;

	if (page == NULL || webos_reader_is_page(page))
		return false;
	if (browser_window_history_back_available(bw))
		back = bw->history->current->back;
	/* Back keeps the place in the page */
	if (back != NULL && nsurl_compare(back->page.url, page,
			NSURL_COMPLETE))
		return browser_window_history_back(bw, false) == NSERROR_OK;
	webos_gui_navigate(nsurl_access(page));
	return true;
}

bool webos_reader_open(struct browser_window *bw)
{
	struct hlcache_handle *h;
	dom_document *doc;
	dom_element *body = NULL;
	struct scorer *s;
	struct sbuf b = { NULL, 0, 0, false };
	dom_node *best = NULL;
	double best_score = -1e9;
	char *title, path[128], url[160];
	static int seq;
	bool have_h1 = false;
	int i;
	FILE *f;
	nsurl *page;

	if (bw == NULL || !browser_window_has_content(bw))
		return false;
	h = browser_window_get_content(bw);
	if (h == NULL || content_get_type(h) != CONTENT_HTML)
		return false;
	doc = html_get_document(h);
	if (doc == NULL)
		return false;
	page = hlcache_handle_get_url(h);
	if (webos_reader_is_page(page))
		return reader_close(bw, h);

	if (dom_html_document_get_body((dom_html_document *)doc,
				       (dom_html_element **)&body) !=
	    DOM_NO_ERR || body == NULL)
		return false;

	s = calloc(1, sizeof(*s));
	if (s == NULL) {
		dom_node_unref(body);
		return false;
	}
	score_walk(s, (dom_node *)body, 0);

	for (i = 0; i < s->n; i++) {
		size_t tl = node_text_len(s->c[i].node, NULL);
		double ld = tl ? (double)link_text(s->c[i].node, 0) / tl : 1;
		double sc = s->c[i].score * (1 - ld);
		if (sc > best_score) {
			best_score = sc;
			best = s->c[i].node;
		}
	}
	if (best == NULL)
		best = (dom_node *)body;
	NSLOG(netsurf, INFO, "reader: %d candidates, best score %.1f",
	      s->n, best_score);

	title = doc_title(doc);
	sb_str(&b, "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
	       "<base href=\"");
	sb_esc(&b, nsurl_access(page), strlen(nsurl_access(page)), true);
	sb_str(&b, "\"><title>");
	if (title != NULL)
		sb_esc(&b, title, strlen(title), false);
	sb_str(&b, "</title><style>");
	sb_str(&b, reader_css);
	sb_str(&b, "</style></head><body><div id=\"r\">");
	{
		/* write the article first so we know whether it has an h1 */
		struct sbuf art = { NULL, 0, 0, false };
		emit(&art, best, 0, &have_h1);
		if (!have_h1 && title != NULL) {
			sb_str(&b, "<h1>");
			sb_esc(&b, title, strlen(title), false);
			sb_str(&b, "</h1>");
		}
		sb_str(&b, "<div id=\"src\">");
		sb_esc(&b, nsurl_access(page), strlen(nsurl_access(page)),
		       false);
		sb_str(&b, "</div>");
		if (art.d != NULL)
			sb_add(&b, art.d, art.len);
		free(art.d);
	}
	sb_str(&b, "</div></body></html>\n");

	for (i = 0; i < s->n; i++)
		dom_node_unref(s->c[i].node);
	free(s);
	free(title);
	dom_node_unref(body);

	/* a few rotating files so Back/Forward between reader pages works */
	if (webos_private)	/* (removed when the card closes) */
		snprintf(path, sizeof(path),
			 WEBOS_USER_DIR "/reader-p%d-%d.html",
			 webos_instance, seq++ % 8);
	else
		snprintf(path, sizeof(path), WEBOS_USER_DIR "/reader-%d.html",
			 seq++ % 8);
	f = fopen(path, "w");
	if (f == NULL || b.d == NULL) {
		if (f != NULL)
			fclose(f);
		free(b.d);
		return false;
	}
	fwrite(b.d, 1, b.len, f);
	fclose(f);
	free(b.d);

	snprintf(url, sizeof(url), "file://%s", path);
	webos_gui_navigate(url);
	return true;
}
