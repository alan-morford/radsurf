/*
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 * Licensed under the GNU General Public License,
 *                http://www.opensource.org/licenses/gpl-2.0.php
 */

/**
 * \file
 * Container queries.
 *
 * The stylesheet flattener turns "@container C" into "@media (-ns-cq: N)";
 * libcss asks html_cq_match() for the answer for the element it is selecting
 * for.  A container's size is known only after layout, so sizes come from the
 * last one (at first the size of the container around it, or the viewport).
 * After each layout the answers given are checked against the new sizes, and
 * only if one changed is the box tree rebuilt.
 */

#include <stdlib.h>
#include <string.h>
#include <dom/dom.h>
#include <libcss/libcss.h>

#include "utils/errors.h"
#include "utils/utils.h"
#include "css/css_flatten.h"
#include "html/private.h"
#include "html/shadow.h"
#include "html/box.h"
#include "html/box_construct.h"
#include "html/html_cq.h"

#define CQ_MAX CSS_FLATTEN_CQ_MAX
#define CQ_WORDS (CQ_MAX / 32)
#define CQ_MAX_CONTAINERS 512
#define CQ_MAX_ROUNDS 3		/* rebuilds in a row before giving up */
#define CQ_DEPTH 8		/* containers around an element */

/** An element that a query was answered from */
struct cq_container {
	dom_node *node;
	int w, h;		/**< content size the answers are for, px */
	bool known;		/**< from a layout, not a guess */
	unsigned int words;	/**< length of the two bit sets below */
	uint32_t *asked;	/**< queries answered; owned */
	uint32_t *yes;		/**< the answers; the same block */
};

struct html_cq {
	struct cq_container *c;
	unsigned int n, cap;
	unsigned int rounds;
};

/** The element being selected for */
static html_content *cur_html;
static dom_node *cur_node;

/** The page and state of it that libcss remembers :has() answers for */
static html_content *has_html;
static unsigned int has_gen;

/** The containers around cur_node, nearest first; kept while elements with
 * the same parent follow */
static struct {
	html_content *html;
	dom_node *parent;	/**< owned */
	unsigned int n;
	struct {
		unsigned int idx;	/**< in html->cq->c */
		bool size;		/**< height can be queried too */
		lwc_string *name;	/**< owned */
	} c[CQ_DEPTH];
} chain;

static struct css_mq_query *parsed[CQ_MAX];
static bool bad[CQ_MAX];

/* exported function documented in html/html_cq.h */
void html_cq_invalidate(void)
{
	unsigned int i;

	has_html = NULL;
	for (i = 0; i < chain.n; i++)
		if (chain.c[i].name != NULL)
			lwc_string_unref(chain.c[i].name);
	chain.n = 0;
	chain.html = NULL;
	if (chain.parent != NULL)
		dom_node_unref(chain.parent);
	chain.parent = NULL;
}

/** the box if it can be a container */
static struct box *cq_box(dom_node *node)
{
	struct box *b = box_for_node(node);

	if (b == NULL || b->style == NULL ||
	    (b->type != BOX_BLOCK && b->type != BOX_INLINE_BLOCK &&
	     b->type != BOX_FLEX && b->type != BOX_INLINE_FLEX))
		return NULL;
	return b;
}

/** index of the container's record, made if need be; -1 if there is none */
static int cq_record(html_content *html, dom_node *node)
{
	struct html_cq *cq = html->cq;
	unsigned int i;

	if (cq == NULL) {
		cq = html->cq = calloc(1, sizeof(*cq));
		if (cq == NULL)
			return -1;
	}
	for (i = 0; i < cq->n; i++)
		if (cq->c[i].node == node)
			return i;
	if (cq->n == cq->cap) {
		unsigned int cap = cq->cap ? cq->cap * 2 : 8;
		struct cq_container *c;
		if (cq->n >= CQ_MAX_CONTAINERS)
			return -1;
		c = realloc(cq->c, cap * sizeof(*c));
		if (c == NULL)
			return -1;
		cq->c = c;
		cq->cap = cap;
	}
	memset(&cq->c[cq->n], 0, sizeof(cq->c[0]));
	cq->c[cq->n].node = (dom_node *) dom_node_ref(node);
	return cq->n++;
}

/** make room to note query q */
static bool cq_reserve(struct cq_container *c, int q)
{
	unsigned int words = (q >> 5) + 1;
	uint32_t *a;

	if (words <= c->words)
		return true;
	words = min(words + 1, CQ_WORDS);
	a = calloc(2 * words, sizeof(*a));
	if (a == NULL)
		return false;
	if (c->words > 0) {
		memcpy(a, c->asked, c->words * sizeof(*a));
		memcpy(a + words, c->yes, c->words * sizeof(*a));
	}
	free(c->asked);
	c->asked = a;
	c->yes = a + words;
	c->words = words;
	return true;
}

/** find the containers around an element */
static void cq_find_chain(html_content *html, dom_node *node)
{
	dom_node *p = NULL, *up;
	int w, h, i;

	if (html_flat_parent(node, &p) != DOM_NO_ERR || p == NULL) {
		html_cq_invalidate();
		return;
	}
	if (chain.html == html && chain.parent == p) {
		dom_node_unref(p);
		return;
	}
	html_cq_invalidate();
	chain.html = html;
	chain.parent = (dom_node *) dom_node_ref(p);

	while (p != NULL && chain.n < CQ_DEPTH) {
		struct box *b = cq_box(p);
		uint8_t type = b == NULL ? CSS_CONTAINER_TYPE_NORMAL :
				css_computed_container_type(b->style);

		if (type == CSS_CONTAINER_TYPE_INLINE_SIZE ||
		    type == CSS_CONTAINER_TYPE_SIZE) {
			int idx = cq_record(html, p);
			if (idx >= 0) {
				lwc_string *name = NULL;
				css_computed_container_name(b->style, &name);
				chain.c[chain.n].idx = idx;
				chain.c[chain.n].size =
						type == CSS_CONTAINER_TYPE_SIZE;
				chain.c[chain.n].name = name != NULL ?
						lwc_string_ref(name) : NULL;
				chain.n++;
			}
		}
		up = NULL;
		if (html_flat_parent(p, &up) != DOM_NO_ERR)
			up = NULL;
		dom_node_unref(p);
		p = up;
	}
	if (p != NULL)
		dom_node_unref(p);

	/* not laid out yet: guess the size of what is around it */
	w = FIXTOINT(html->media.width);
	h = FIXTOINT(html->media.height);
	for (i = (int) chain.n - 1; i >= 0; i--) {
		struct cq_container *c = &html->cq->c[chain.c[i].idx];
		if (!c->known && (c->w != w || c->h != h)) {
			c->w = w;
			c->h = h;
			if (c->words > 0)
				memset(c->asked, 0, c->words *
						sizeof(*c->asked));
		}
		w = c->w;
	}
}

/** is name one of the space separated names? */
static bool cq_has_name(lwc_string *names, const char *name)
{
	const char *s, *e;
	size_t l = strlen(name);

	if (names == NULL)
		return false;
	s = lwc_string_data(names);
	e = s + lwc_string_length(names);
	while (s < e) {
		const char *w = s;
		while (s < e && *s != ' ')
			s++;
		if ((size_t)(s - w) == l && memcmp(w, name, l) == 0)
			return true;
		while (s < e && *s == ' ')
			s++;
	}
	return false;
}

static bool cq_test(html_content *html, int q, int w, int h)
{
	css_media media = html->media;

	media.width = INTTOFIX(w);
	media.height = INTTOFIX(h);
	return css_media_query_test(parsed[q], &html->unit_len_ctx, &media);
}

/** libcss asks: does query q hold for the current element? */
static bool html_cq_match(int q)
{
	const struct css_flatten_cq *def = css_flatten_container_query(q);
	unsigned int i;

	if (def == NULL || q >= CQ_MAX || cur_html == NULL || bad[q])
		return false;
	if (parsed[q] == NULL) {
		parsed[q] = css_media_query_create(def->cond,
				strlen(def->cond));
		if (parsed[q] == NULL) {
			bad[q] = true;
			return false;
		}
	}
	cq_find_chain(cur_html, cur_node);

	for (i = 0; i < chain.n; i++) {
		struct cq_container *c;
		uint32_t bit = 1u << (q & 31);

		if ((def->name != NULL &&
		     !cq_has_name(chain.c[i].name, def->name)) ||
		    (def->needs_height && !chain.c[i].size))
			continue;
		c = &cur_html->cq->c[chain.c[i].idx];
		if (!cq_reserve(c, q))
			return false;
		if ((c->asked[q >> 5] & bit) == 0) {
			c->asked[q >> 5] |= bit;
			if (cq_test(cur_html, q, c->w, c->h))
				c->yes[q >> 5] |= bit;
			else
				c->yes[q >> 5] &= ~bit;
		}
		return (c->yes[q >> 5] & bit) != 0;
	}
	return false;	/* no container: neither the query nor its "not" */
}

/* exported function documented in html/html_cq.h */
void html_cq_begin(html_content *html, dom_node *node)
{
	static bool set;

	if (!set) {
		set = true;
		css_set_container_query_fn(html_cq_match);
	}
	if (html != has_html || html->mut_generation != has_gen) {
		has_html = html;
		has_gen = html->mut_generation;
		css_has_cache_clear();
	}
	cur_html = html;
	cur_node = node;
}

/* exported function documented in html/html_cq.h */
void html_cq_end(void)
{
	cur_html = NULL;
	cur_node = NULL;
}

/* exported function documented in html/html_cq.h */
bool html_cq_after_layout(html_content *html)
{
	struct html_cq *cq = html->cq;
	bool changed = false;
	unsigned int i;
	int q;

	if (cq == NULL)
		return false;
	html_cq_invalidate();

	for (i = 0; i < cq->n; ) {
		struct cq_container *c = &cq->c[i];
		struct box *b = cq_box(c->node);

		if (b == NULL) {
			/* gone or hidden */
			dom_node_unref(c->node);
			free(c->asked);
			*c = cq->c[--cq->n];
			continue;
		}
		i++;
		c->known = true;
		if (c->w == b->width && c->h == b->height)
			continue;
		c->w = b->width;
		c->h = b->height;
		for (q = 0; q < (int) c->words * 32; q++) {
			uint32_t bit = 1u << (q & 31);
			bool yes;
			if (c->asked[q >> 5] == 0) {
				q |= 31;
				continue;
			}
			if ((c->asked[q >> 5] & bit) == 0)
				continue;
			yes = cq_test(html, q, c->w, c->h);
			if (yes != ((c->yes[q >> 5] & bit) != 0)) {
				c->yes[q >> 5] ^= bit;
				changed = true;
			}
		}
	}

	if (!changed) {
		cq->rounds = 0;
		return false;
	}
	/* sizes that depend on their own answers would go on for ever */
	return cq->rounds++ < CQ_MAX_ROUNDS;
}

/* exported function documented in html/html_cq.h */
void html_cq_destroy(html_content *html)
{
	unsigned int i;

	if (chain.html == html)
		html_cq_invalidate();
	if (cur_html == html)
		html_cq_end();
	if (html->cq == NULL)
		return;
	for (i = 0; i < html->cq->n; i++) {
		dom_node_unref(html->cq->c[i].node);
		free(html->cq->c[i].asked);
	}
	free(html->cq->c);
	free(html->cq);
	html->cq = NULL;
}
