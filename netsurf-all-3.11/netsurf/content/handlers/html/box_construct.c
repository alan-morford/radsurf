/*
 * Copyright 2005 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2003 Phil Mellor <monkeyson@users.sourceforge.net>
 * Copyright 2005 John M Bell <jmb202@ecs.soton.ac.uk>
 * Copyright 2006 Richard Wilson <info@tinct.net>
 * Copyright 2008 Michael Drake <tlsa@netsurf-browser.org>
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
 * Implementation of conversion from DOM tree to box tree.
 */

#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include <dom/dom.h>
#ifdef __webos__
#include <nsutils/time.h>
#endif

#include "utils/errors.h"
#include "utils/nsoption.h"
#include "utils/corestrings.h"
#include "utils/talloc.h"
#include "utils/string.h"
#include "utils/ascii.h"
#include "utils/nsurl.h"
#include "netsurf/misc.h"
#include "css/select.h"
#include "desktop/gui_internal.h"

#include "html/private.h"
#include "html/object.h"
#include "html/box.h"
#include "html/box_manipulate.h"
#include "html/box_construct.h"
#include "html/html_cq.h"
#include "html/box_special.h"
#include "html/box_normalise.h"
#include "html/form_internal.h"

/**
 * Context for box tree construction
 */
struct box_construct_ctx {
	html_content *content;		/**< Content we're constructing for */

	dom_node *n;			/**< Current node to process */

	struct box *root_box;		/**< Root box in the tree */

	box_construct_complete_cb cb;	/**< Callback to invoke on completion */

	int *bctx;			/**< talloc context */
};

/**
 * Transient properties for construction of current node
 */
struct box_construct_props {
	/** Style from which to inherit, or NULL if none */
	const css_computed_style *parent_style;
	/** Current link target, or NULL if none */
	struct nsurl *href;
	/** Current frame target, or NULL if none */
	const char *target;
	/** Current title attribute, or NULL if none */
	const char *title;
	/** Identity of the current block-level container */
	struct box *containing_block;
	/** Current container for inlines, or NULL if none
	 * \note If non-NULL, will be the last child of containing_block */
	struct box *inline_container;
	/** Whether the current node is the root of the DOM tree */
	bool node_is_root;
};

static const content_type image_types = CONTENT_IMAGE;

/* mapping from CSS display to box type
 * this table must be in sync with libcss' css_display enum */
static const box_type box_map[] = {
	BOX_BLOCK,           /* CSS_DISPLAY_INHERIT */
	BOX_INLINE,          /* CSS_DISPLAY_INLINE */
	BOX_BLOCK,           /* CSS_DISPLAY_BLOCK */
	BOX_BLOCK,           /* CSS_DISPLAY_LIST_ITEM */
	BOX_INLINE,          /* CSS_DISPLAY_RUN_IN */
	BOX_INLINE_BLOCK,    /* CSS_DISPLAY_INLINE_BLOCK */
	BOX_TABLE,           /* CSS_DISPLAY_TABLE */
	BOX_TABLE,           /* CSS_DISPLAY_INLINE_TABLE */
	BOX_TABLE_ROW_GROUP, /* CSS_DISPLAY_TABLE_ROW_GROUP */
	BOX_TABLE_ROW_GROUP, /* CSS_DISPLAY_TABLE_HEADER_GROUP */
	BOX_TABLE_ROW_GROUP, /* CSS_DISPLAY_TABLE_FOOTER_GROUP */
	BOX_TABLE_ROW,       /* CSS_DISPLAY_TABLE_ROW */
	BOX_NONE,            /* CSS_DISPLAY_TABLE_COLUMN_GROUP */
	BOX_NONE,            /* CSS_DISPLAY_TABLE_COLUMN */
	BOX_TABLE_CELL,      /* CSS_DISPLAY_TABLE_CELL */
	BOX_INLINE,          /* CSS_DISPLAY_TABLE_CAPTION */
	BOX_NONE,            /* CSS_DISPLAY_NONE */
	BOX_FLEX,            /* CSS_DISPLAY_FLEX */
	BOX_INLINE_FLEX,     /* CSS_DISPLAY_INLINE_FLEX */
	BOX_BLOCK,           /* CSS_DISPLAY_GRID */
	BOX_INLINE_BLOCK,    /* CSS_DISPLAY_INLINE_GRID */
	BOX_INLINE,          /* CSS_DISPLAY_CONTENTS (never added) */
};


/**
 * determine if a box is the root node
 *
 * \param n node to check
 * \return true if node is root else false.
 */
static inline bool box_is_root(dom_node *n)
{
	dom_node *parent;
	dom_node_type type;
	dom_exception err;

	err = dom_node_get_parent_node(n, &parent);
	if (err != DOM_NO_ERR)
		return false;

	if (parent != NULL) {
		err = dom_node_get_node_type(parent, &type);

		dom_node_unref(parent);

		if (err != DOM_NO_ERR)
			return false;

		if (type != DOM_DOCUMENT_NODE)
			return false;
	}

	return true;
}

/*
 * Slot projection, for shadow roots kept as light DOM (see __nsshadow):
 * a host's children are both its shadow tree and its light content.  A
 * light child (marked when the shadow root was attached), or a child
 * naming a slot, is built inside the host's matching <slot> -- when that
 * slot precedes it in document order, so its box exists already.  When
 * the slot, or an element between it and the host, got no box
 * (display:none: a closed popup, an inactive tab page) the child gets
 * none either.  Otherwise it stays where the DOM has it.
 *
 * Results are cached per tree build (nodes referenced, released when the
 * next build starts).  Box pointers are only compared with NULL.
 */
#define SLOTC_SIZE 512
static struct {
	dom_node *n;
	dom_node *slot;	/* NULL: not projected */
	bool hidden;
} slotc[SLOTC_SIZE];
static unsigned slotc_used;

static void box_slot_cache_reset(void)
{
	unsigned i;
	if (slotc_used == 0)
		return;
	for (i = 0; i < SLOTC_SIZE; i++) {
		if (slotc[i].n != NULL)
			dom_node_unref(slotc[i].n);
		if (slotc[i].slot != NULL)
			dom_node_unref(slotc[i].slot);
		slotc[i].n = slotc[i].slot = NULL;
	}
	slotc_used = 0;
}

static bool box_node_flag(dom_node *n, dom_string *key)
{
	void *v = NULL;
	return dom_node_get_user_data(n, key, &v) == DOM_NO_ERR && v != NULL;
}

/* find host's slot for n: named (want != NULL) or default; NULL if none
 * precedes n.  Light content and nested hosts are not searched. */
static dom_node *box_slot_find(dom_node *host, dom_node *n, dom_string *want)
{
	dom_node *cur = NULL, *tmp, *found = NULL;
	int budget = 4000;

	if (dom_node_get_first_child(host, &cur) != DOM_NO_ERR)
		return NULL;
	while (cur != NULL && budget-- > 0) {
		dom_node_type t = DOM_TEXT_NODE;
		bool descend = false;

		if (cur == n)
			break;
		if (dom_node_get_node_type(cur, &t) == DOM_NO_ERR &&
				t == DOM_ELEMENT_NODE &&
				!box_node_flag(cur, corestring_dom___ns_key_light)) {
			dom_string *nm = NULL;
			bool is_slot = false;

			if (dom_node_get_node_name(cur, &nm) == DOM_NO_ERR &&
					nm != NULL) {
				is_slot = strcasecmp(dom_string_data(nm),
						"slot") == 0;
				dom_string_unref(nm);
			}
			if (is_slot) {
				dom_string *sn = NULL;
				bool match;
				if (dom_element_get_attribute(cur,
						corestring_dom_name, &sn) !=
						DOM_NO_ERR)
					sn = NULL;
				if (want != NULL)
					match = sn != NULL &&
						dom_string_isequal(sn, want);
				else
					match = sn == NULL ||
						dom_string_length(sn) == 0;
				if (sn != NULL)
					dom_string_unref(sn);
				if (match) {
					found = cur;
					cur = NULL;
					break;
				}
			}
			descend = !box_node_flag(cur,
					corestring_dom___ns_key_shost);
		}

		tmp = NULL;
		if (descend && dom_node_get_first_child(cur, &tmp) ==
				DOM_NO_ERR && tmp != NULL) {
			dom_node_unref(cur);
			cur = tmp;
			continue;
		}
		while (cur != NULL) {
			tmp = NULL;
			if (dom_node_get_next_sibling(cur, &tmp) == DOM_NO_ERR &&
					tmp != NULL) {
				dom_node_unref(cur);
				cur = tmp;
				break;
			}
			tmp = NULL;
			if (dom_node_get_parent_node(cur, &tmp) != DOM_NO_ERR)
				tmp = NULL;
			dom_node_unref(cur);
			cur = NULL;
			if (tmp == NULL)
				break;
			if (tmp == host) {
				dom_node_unref(tmp);
				break;
			}
			cur = tmp;
		}
	}
	if (cur != NULL)
		dom_node_unref(cur);
	return found;	/* referenced */
}

/**
 * The slot n is projected into (referenced, or NULL), and whether that
 * slot is not rendered.
 */
static dom_node *box_slot_resolve(dom_node *n, bool *hidden)
{
	dom_node *host = NULL, *slot = NULL;
	dom_string *want = NULL;
	dom_node_type t;
	bool light;
	unsigned h, i;

	*hidden = false;
	if (dom_node_get_parent_node(n, &host) != DOM_NO_ERR || host == NULL)
		return NULL;
	if (!box_node_flag(host, corestring_dom___ns_key_shost)) {
		dom_node_unref(host);
		return NULL;
	}

	h = (unsigned) (((uintptr_t) n >> 4) % SLOTC_SIZE);
	for (i = 0; i < 8; i++) {
		unsigned k = (h + i) % SLOTC_SIZE;
		if (slotc[k].n == n) {
			dom_node_unref(host);
			*hidden = slotc[k].hidden;
			return slotc[k].slot != NULL ?
				dom_node_ref(slotc[k].slot) : NULL;
		}
		if (slotc[k].n == NULL)
			break;
	}

	light = box_node_flag(n, corestring_dom___ns_key_light);
	if (dom_node_get_node_type(n, &t) == DOM_NO_ERR &&
			t == DOM_ELEMENT_NODE) {
		dom_string *s_slot = NULL;
		if (dom_string_create((const uint8_t *) "slot", 4, &s_slot) ==
				DOM_NO_ERR) {
			if (dom_element_get_attribute(n, s_slot, &want) !=
					DOM_NO_ERR)
				want = NULL;
			dom_string_unref(s_slot);
		}
		if (want != NULL && dom_string_length(want) == 0) {
			dom_string_unref(want);
			want = NULL;
		}
	}
	if (want != NULL || light)
		slot = box_slot_find(host, n, want);
	if (slot != NULL) {
		/* rendered only if the path host > ... > slot all is */
		dom_node *x = dom_node_ref(slot), *up;
		int guard = 0;
		while (x != NULL && x != host && guard++ < 256) {
			if (box_for_node(x) == NULL)
				*hidden = true;
			if (dom_node_get_parent_node(x, &up) != DOM_NO_ERR)
				up = NULL;
			dom_node_unref(x);
			x = up;
		}
		if (x != NULL)
			dom_node_unref(x);
	}
	if (want != NULL)
		dom_string_unref(want);
	dom_node_unref(host);

	for (i = 0; i < 8; i++) {
		unsigned k = (h + i) % SLOTC_SIZE;
		if (slotc[k].n == NULL) {
			slotc[k].n = dom_node_ref(n);
			slotc[k].slot = slot != NULL ? dom_node_ref(slot) : NULL;
			slotc[k].hidden = *hidden;
			slotc_used++;
			break;
		}
	}
	return slot;
}

/* n's parent for box construction: its slot when projected (referenced) */
static dom_exception box_eff_parent(dom_node *n, dom_node **parent)
{
	bool hidden;
	dom_node *slot = box_slot_resolve(n, &hidden);
	if (slot != NULL) {
		if (!hidden) {
			*parent = slot;
			return DOM_NO_ERR;
		}
		dom_node_unref(slot);
	}
	return dom_node_get_parent_node(n, parent);
}

/* whether n is projected into a slot that is not rendered */
static bool box_slot_projection_hidden(dom_node *n)
{
	bool hidden;
	dom_node *slot = box_slot_resolve(n, &hidden);
	if (slot != NULL)
		dom_node_unref(slot);
	return hidden;
}

/**
 * Extract transient construction properties
 *
 * \param n      Current DOM node to convert
 * \param props  Property object to populate
 */
static void
box_extract_properties(dom_node *n, struct box_construct_props *props)
{
	int guard = 0;
	memset(props, 0, sizeof(*props));

	props->node_is_root = box_is_root(n);

	/* Extract properties from containing DOM node */
	if (props->node_is_root == false) {
		dom_node *current_node = n;
		dom_node *parent_node = NULL;
		struct box *parent_box;
		dom_exception err;

		/* Find ancestor node containing parent box */
		while (guard++ < 512) {
			err = box_eff_parent(current_node, &parent_node);
			if (err != DOM_NO_ERR || parent_node == NULL)
				break;

			parent_box = box_for_node(parent_node);

			if (parent_box != NULL) {
				props->parent_style = parent_box->style;
				props->href = parent_box->href;
				props->target = parent_box->target;
				props->title = parent_box->title;

				dom_node_unref(parent_node);
				break;
			} else {
				if (current_node != n)
					dom_node_unref(current_node);
				current_node = parent_node;
				parent_node = NULL;
			}
		}

		/* Find containing block (may be parent) */
		while (guard++ < 1024) {
			struct box *b;

			err = box_eff_parent(current_node, &parent_node);
			if (err != DOM_NO_ERR || parent_node == NULL) {
				if (current_node != n)
					dom_node_unref(current_node);
				break;
			}

			if (current_node != n)
				dom_node_unref(current_node);

			b = box_for_node(parent_node);

			/* Children of nodes that created an inline box
			 * will generate boxes which are attached as
			 * _siblings_ of the box generated for their
			 * parent node. Note, however, that we'll still
			 * use the parent node's styling as the parent
			 * style, above. */
			if (b != NULL && b->type != BOX_INLINE &&
					b->type != BOX_BR) {
				props->containing_block = b;

				dom_node_unref(parent_node);
				break;
			} else {
				current_node = parent_node;
				parent_node = NULL;
			}
		}
	}

	/* Compute current inline container, if any */
	if (props->containing_block != NULL &&
			props->containing_block->last != NULL &&
			props->containing_block->last->type ==
				BOX_INLINE_CONTAINER)
		props->inline_container = props->containing_block->last;
}


/**
 * Get the style for an element.
 *
 * \param  c               content of type CONTENT_HTML that is being processed
 * \param  parent_style    style at this point in xml tree, or NULL for root
 * \param  root_style      root node's style, or NULL for root
 * \param  n               node in xml tree
 * \return  the new style, or NULL on memory exhaustion
 */
css_select_results *
box_get_style(html_content *c,
	      const css_computed_style *parent_style,
	      const css_computed_style *root_style,
	      dom_node *n)
{
	dom_string *s = NULL;
	css_stylesheet *inline_style = NULL;
	css_select_results *styles;
	nscss_select_ctx ctx;

	/* Firstly, construct inline stylesheet, if any */
	if (nsoption_bool(author_level_css)) {
		dom_exception err;
		err = dom_element_get_attribute(n, corestring_dom_style, &s);
		if (err != DOM_NO_ERR) {
			return NULL;
		}
	}

	if (s != NULL) {
		inline_style = nscss_create_inline_style(
				(const uint8_t *) dom_string_data(s),
				dom_string_byte_length(s),
				c->encoding,
				nsurl_access(c->base_url),
				c->quirks != DOM_DOCUMENT_QUIRKS_MODE_NONE);

		dom_string_unref(s);

		if (inline_style == NULL)
			return NULL;
	}

	/* Populate selection context */
	ctx.ctx = c->select_ctx;
	ctx.quirks = (c->quirks == DOM_DOCUMENT_QUIRKS_MODE_FULL);
	ctx.base_url = c->base_url;
	ctx.universal = c->universal;
	ctx.root_style = root_style;
	ctx.parent_style = parent_style;

	/* Select style for element */
	html_cq_begin(c, n);
	styles = nscss_get_style(&ctx, n, &c->media, &c->unit_len_ctx,
			inline_style);
	html_cq_end();

	/* No longer need inline style */
	if (inline_style != NULL)
		css_stylesheet_destroy(inline_style);

	return styles;
}


/**
 * Construct the box required for a generated element.
 *
 * \param n        XML node of type XML_ELEMENT_NODE
 * \param content  Content of type CONTENT_HTML that is being processed
 * \param box      Box which may have generated content
 * \param style    Complete computed style for pseudo element, or NULL
 *
 * \todo This is currently incomplete. It just does enough to support
 * the clearfix hack. (http://www.positioniseverything.net/easyclearing.html )
 */
static void box_text_transform(char *s, unsigned int len,
		enum css_text_transform_e tt);

/* the text of a pseudo element's content: strings, attr() values and
 * quotes (counters and images are not supported); NULL if none */
static char *
box_generated_text(dom_node *n, html_content *content,
		   const css_computed_style *style,
		   const css_computed_content_item *it)
{
	char *t = talloc_strdup(content->bctx, "");
	enum css_white_space_e ws;

	if (t == NULL || it == NULL)
		return t;
	for (; it->type != CSS_COMPUTED_CONTENT_NONE; it++) {
		const char *add = NULL;
		size_t len = 0;
		dom_string *v = NULL;

		switch (it->type) {
		case CSS_COMPUTED_CONTENT_STRING:
			add = lwc_string_data(it->data.string);
			len = lwc_string_length(it->data.string);
			break;
		case CSS_COMPUTED_CONTENT_ATTR: {
			dom_string *name = NULL;
			if (dom_string_create_interned(
					(const uint8_t *) lwc_string_data(
						it->data.attr),
					lwc_string_length(it->data.attr),
					&name) == DOM_NO_ERR) {
				dom_element_get_attribute(n, name, &v);
				dom_string_unref(name);
			}
			if (v != NULL) {
				add = dom_string_data(v);
				len = dom_string_byte_length(v);
			}
			break;
		}
		case CSS_COMPUTED_CONTENT_OPEN_QUOTE:
			add = "\xe2\x80\x9c"; /* U+201C */
			len = 3;
			break;
		case CSS_COMPUTED_CONTENT_CLOSE_QUOTE:
			add = "\xe2\x80\x9d"; /* U+201D */
			len = 3;
			break;
		default:
			break;
		}
		if (add != NULL && len > 0)
			t = talloc_asprintf_append(t, "%.*s", (int) len, add);
		if (v != NULL)
			dom_string_unref(v);
		if (t == NULL)
			return NULL;
	}

	ws = css_computed_white_space(style);
	if (t[0] != '\0' && (ws == CSS_WHITE_SPACE_NORMAL ||
			ws == CSS_WHITE_SPACE_NOWRAP)) {
		char *sq = squash_whitespace(t);
		if (sq == NULL)
			return NULL;
		t = talloc_strdup(content->bctx, sq);
		free(sq);
	}
	return t;
}

/* a TEXT box for generated text, or NULL for empty text */
static struct box *
box_generated_text_box(html_content *content, struct box *parent,
		       const css_computed_style *style, char *text)
{
	struct box *txt;

	if (text == NULL || text[0] == '\0' ||
			(text[0] == ' ' && text[1] == '\0'))
		return NULL;
	txt = box_create(NULL, (css_computed_style *) style, false,
			parent->href, parent->target, parent->title, NULL,
			content->bctx);
	if (txt == NULL)
		return NULL;
	txt->type = BOX_TEXT;
	/* a leading space in content is meant: keep it */
	txt->text = text;
	txt->length = strlen(text);
	if (txt->length > 1 && text[txt->length - 1] == ' ') {
		txt->space = UNKNOWN_WIDTH;
		txt->length--;
	}
	if (css_computed_text_transform(style) != CSS_TEXT_TRANSFORM_NONE)
		box_text_transform(txt->text, txt->length,
				css_computed_text_transform(style));
	return txt;
}

/* a block-level box holding generated text in an inline container */
static void
box_generated_fill_block(html_content *content, struct box *gen,
			 const css_computed_style *style, char *text)
{
	struct box *txt = box_generated_text_box(content, gen, style, text);
	struct box *ic;

	if (txt == NULL)
		return;
	ic = box_create(NULL, NULL, false, NULL, NULL, NULL, NULL,
			content->bctx);
	if (ic == NULL)
		return;
	ic->type = BOX_INLINE_CONTAINER;
	box_add_child(gen, ic);
	box_add_child(ic, txt);
}

/* a generated box's background image (or CSS mask: see libcss) */
static void box_generated_bg(html_content *content, struct box *gen)
{
	lwc_string *uri = NULL;
	nsurl *url;

	if (gen == NULL || gen->style == NULL ||
	    nsoption_bool(background_images) == false ||
	    css_computed_background_image(gen->style, &uri) !=
			CSS_BACKGROUND_IMAGE_IMAGE || uri == NULL)
		return;
	if (nsurl_create(lwc_string_data(uri), &url) != NSERROR_OK)
		return;
	html_fetch_object(content, url, gen, image_types, true);
	nsurl_unref(url);
}

/* is n a <summary> element? */
static bool box_node_is_summary(dom_node *n)
{
	dom_string *nm = NULL;
	bool is = false;
	if (n != NULL && dom_node_get_node_name(n, &nm) == DOM_NO_ERR &&
			nm != NULL) {
		is = strcasecmp(dom_string_data(nm), "summary") == 0;
		dom_string_unref(nm);
	}
	return is;
}

/* The disclosure triangle default.css gives summary::before.  Browsers
 * show it only while the summary is display: list-item with a list
 * style other than none, so a page that makes its summary flex or
 * block, or sets list-style: none, gets no marker. */
#define SUMMARY_MARKER_CLOSED "\xe2\x96\xba\xc2\xa0"	/* U+25BA U+00A0 */
#define SUMMARY_MARKER_OPEN   "\xe2\x96\xbc\xc2\xa0"	/* U+25BC U+00A0 */

static bool box_summary_marker_hidden(dom_node *n, const struct box *box,
		const char *text)
{
	const css_computed_style *st;
	if (strcmp(text, SUMMARY_MARKER_CLOSED) != 0 &&
			strcmp(text, SUMMARY_MARKER_OPEN) != 0)
		return false;
	if (!box_node_is_summary(n))
		return false;
	st = box->style;
	if (st == NULL)
		return true;
	return ns_computed_display(st, false) != CSS_DISPLAY_LIST_ITEM ||
		css_computed_list_style_type(st) == CSS_LIST_STYLE_TYPE_NONE;
}

/**
 * Construct the box(es) for a ::before or ::after pseudo element.
 *
 * \param n        element the pseudo element belongs to
 * \param content  html content
 * \param box      the element's box: for ::before called before its
 *                 children are constructed (inline elements: after their
 *                 INLINE box is in its container), for ::after after
 *                 them (inline elements: before the INLINE_END)
 * \param style    the pseudo element's computed style
 */
static void
box_construct_generate(dom_node *n,
		       html_content *content,
		       struct box *box,
		       const css_computed_style *style)
{
	struct box *gen = NULL, *cb, *ic;
	enum css_display_e display;
	const css_computed_content_item *c_item = NULL;
	char *text;
	bool inline_parent, positioned, floated;

	if (style == NULL ||
			css_computed_content(style, &c_item) != CSS_CONTENT_SET)
		return;	/* normal, none: no pseudo element */

	display = ns_computed_display(style, false);
	if (display == CSS_DISPLAY_NONE)
		return;

	inline_parent = (box->type == BOX_INLINE);
	if (!inline_parent && box->type != BOX_BLOCK &&
			box->type != BOX_INLINE_BLOCK &&
			box->type != BOX_TABLE_CELL &&
			box->type != BOX_FLEX && box->type != BOX_INLINE_FLEX)
		return;

	text = box_generated_text(n, content, style, c_item);
	if (text == NULL)
		return;

	if (box_summary_marker_hidden(n, box, text))
		return;

	/* flex containers: the pseudo element is a flex item, so it is
	 * blockified (inline, inline-block -> block) */
	if (box->type == BOX_FLEX || box->type == BOX_INLINE_FLEX) {
		if (display == CSS_DISPLAY_INLINE ||
		    display == CSS_DISPLAY_INLINE_BLOCK ||
		    display == CSS_DISPLAY_LIST_ITEM)
			display = CSS_DISPLAY_BLOCK;
		if (display != CSS_DISPLAY_BLOCK && display != CSS_DISPLAY_TABLE)
			return;
		gen = box_create(NULL, (css_computed_style *) style, false,
				box->href, box->target, box->title, NULL,
				content->bctx);
		if (gen == NULL)
			return;
		gen->type = box_map[display];
		if (gen->type == BOX_BLOCK)
			box_generated_fill_block(content, gen, style, text);
		box_generated_bg(content, gen);
		box_add_child(box, gen);
		return;
	}

	/* where the boxes go: an inline element's are its siblings in the
	 * inline container; a block's are its children */
	if (inline_parent) {
		ic = box->parent;
		cb = ic != NULL ? ic->parent : NULL;
		if (ic == NULL || cb == NULL)
			return;
	} else {
		cb = box;
		ic = (cb->last != NULL && cb->last->type ==
				BOX_INLINE_CONTAINER) ? cb->last : NULL;
	}

	positioned = css_computed_position(style) == CSS_POSITION_ABSOLUTE ||
			css_computed_position(style) == CSS_POSITION_FIXED;
	floated = !positioned &&
			(css_computed_float(style) == CSS_FLOAT_LEFT ||
			 css_computed_float(style) == CSS_FLOAT_RIGHT);

	/* an absolutely positioned inline (an icon after a link, say) stays
	 * in the inline flow as an inline block, as for elements: layout
	 * takes its static position from there, and it breaks no line */
	if (positioned) {
		enum css_display_e sd = ns_computed_display_static(style);
		if (sd == CSS_DISPLAY_INLINE ||
		    sd == CSS_DISPLAY_INLINE_BLOCK) {
			positioned = false;
			display = CSS_DISPLAY_INLINE_BLOCK;
		}
	}

	if (positioned || (!floated && display != CSS_DISPLAY_INLINE &&
			display != CSS_DISPLAY_INLINE_BLOCK)) {
		/* block-level: a child of the containing block */
		gen = box_create(NULL, (css_computed_style *) style, false,
				box->href, box->target, box->title, NULL,
				content->bctx);
		if (gen == NULL)
			return;
		gen->type = (positioned || display == CSS_DISPLAY_INLINE ||
				display == CSS_DISPLAY_INLINE_BLOCK) ?
				BOX_BLOCK : box_map[display];
		if (gen->type == BOX_BLOCK)
			box_generated_fill_block(content, gen, style, text);
		box_generated_bg(content, gen);
		box_add_child(cb, gen);
		return;
	}

	/* the rest is in the inline flow */
	if (ic == NULL) {
		ic = box_create(NULL, NULL, false, NULL, NULL, NULL, NULL,
				content->bctx);
		if (ic == NULL)
			return;
		ic->type = BOX_INLINE_CONTAINER;
		box_add_child(cb, ic);
	}

	if (floated || display == CSS_DISPLAY_INLINE_BLOCK) {
		gen = box_create(NULL, (css_computed_style *) style, false,
				box->href, box->target, box->title, NULL,
				content->bctx);
		if (gen == NULL)
			return;
		gen->type = floated ? BOX_BLOCK : BOX_INLINE_BLOCK;
		box_generated_fill_block(content, gen, style, text);
		box_generated_bg(content, gen);
		if (floated) {
			struct box *flt = box_create(NULL, NULL, false,
					box->href, box->target, box->title,
					NULL, content->bctx);
			if (flt == NULL)
				return;
			flt->type = css_computed_float(style) ==
					CSS_FLOAT_LEFT ? BOX_FLOAT_LEFT :
					BOX_FLOAT_RIGHT;
			box_add_child(ic, flt);
			box_add_child(flt, gen);
		} else {
			box_add_child(ic, gen);
		}
		return;
	}

	/* display: inline: INLINE, TEXT, INLINE_END */
	{
		struct box *inl, *txt, *end;
		inl = box_create(NULL, (css_computed_style *) style, false,
				box->href, box->target, box->title, NULL,
				content->bctx);
		end = box_create(NULL, (css_computed_style *) style, false,
				box->href, box->target, box->title, NULL,
				content->bctx);
		if (inl == NULL || end == NULL)
			return;
		inl->type = BOX_INLINE;
		end->type = BOX_INLINE_END;
		box_generated_bg(content, inl);
		inl->inline_end = end;
		end->inline_end = inl;
		txt = box_generated_text_box(content, inl, style, text);
		box_add_child(ic, inl);
		if (txt != NULL)
			box_add_child(ic, txt);
		box_add_child(ic, end);
		if (text[0] != '\0' && text[strlen(text) - 1] == ' ' &&
				txt == NULL)
			end->space = UNKNOWN_WIDTH;
	}
}


/**
 * Construct a list marker box
 *
 * \param box      Box to attach marker to
 * \param title    Current title attribute
 * \param ctx      Box construction context
 * \param parent   Current block-level container
 * \return true on success, false on memory exhaustion
 */
static bool
box_construct_marker(struct box *box,
		     const char *title,
		     struct box_construct_ctx *ctx,
		     struct box *parent)
{
	lwc_string *image_uri;
	struct box *marker;
	enum css_list_style_type_e list_style_type;

	marker = box_create(NULL, box->style, false, NULL, NULL, title,
			NULL, ctx->bctx);
	if (marker == false)
		return false;

	marker->type = BOX_BLOCK;

	list_style_type = css_computed_list_style_type(box->style);

	/** \todo marker content (list-style-type) */
	switch (list_style_type) {
	case CSS_LIST_STYLE_TYPE_DISC:
		/* 2022 BULLET */
		marker->text = (char *) "\342\200\242";
		marker->length = 3;
		break;

	case CSS_LIST_STYLE_TYPE_CIRCLE:
		/* 25CB WHITE CIRCLE */
		marker->text = (char *) "\342\227\213";
		marker->length = 3;
		break;

	case CSS_LIST_STYLE_TYPE_SQUARE:
		/* 25AA BLACK SMALL SQUARE */
		marker->text = (char *) "\342\226\252";
		marker->length = 3;
		break;

	default:
		/* Numerical list counters get handled in layout. */
		/* Fall through. */
	case CSS_LIST_STYLE_TYPE_NONE:
		marker->text = NULL;
		marker->length = 0;
		break;
	}

	if (css_computed_list_style_image(box->style, &image_uri) == CSS_LIST_STYLE_IMAGE_URI &&
	    (image_uri != NULL) &&
	    (nsoption_bool(foreground_images) == true)) {
		nsurl *url;
		nserror error;

		/* TODO: we get a url out of libcss as a lwc string, but
		 *       earlier we already had it as a nsurl after we
		 *       nsurl_joined it.  Can this be improved?
		 *       For now, just making another nsurl. */
		error = nsurl_create(lwc_string_data(image_uri), &url);
		if (error != NSERROR_OK)
			return false;

		if (html_fetch_object(ctx->content,
				      url,
				      marker,
				      image_types,
				      false) ==	false) {
			nsurl_unref(url);
			return false;
		}
		nsurl_unref(url);
	}

	box->list_marker = marker;
	marker->parent = box;

	return true;
}

static inline bool box__style_is_float(const struct box *box)
{
	return css_computed_float(box->style) == CSS_FLOAT_LEFT ||
	       css_computed_float(box->style) == CSS_FLOAT_RIGHT;
}

/* is n's parent element p (looking through display: contents ones)? */
static bool box_construct_is_child_of(dom_node *n, dom_node *p)
{
	dom_node *parent = NULL, *cur = n;
	bool r = false;
	int guard = 0;

	if (p == NULL)
		return true;
	dom_node_ref(cur);
	while (guard++ < 64) {
		struct box *pb;
		if (box_eff_parent(cur, &parent) != DOM_NO_ERR ||
				parent == NULL)
			break;
		dom_node_unref(cur);
		cur = parent;
		if (parent == p) {
			r = true;
			break;
		}
		pb = box_for_node(parent);
		if (pb == NULL || !(pb->flags & IS_CONTENTS))
			break;
	}
	dom_node_unref(cur);
	return r;
}

static inline bool box__is_flex(const struct box *box)
{
	return box->type == BOX_FLEX || box->type == BOX_INLINE_FLEX;
}

static inline bool box__containing_block_is_flex(
		const struct box_construct_props *props)
{
	return props->containing_block != NULL &&
	       box__is_flex(props->containing_block);
}

/**
 * Construct the box tree for an XML element.
 *
 * \param ctx               Tree construction context
 * \param convert_children  Whether to convert children
 * \return  true on success, false on memory exhaustion
 */
static bool
box_construct_element(struct box_construct_ctx *ctx, bool *convert_children)
{
	dom_string *title0, *s;
	lwc_string *id = NULL;
	enum css_display_e css_display;
	struct box *box = NULL, *old_box;
	css_select_results *styles = NULL;
	lwc_string *bgimage_uri;
	dom_exception err;
	struct box_construct_props props;
	const css_computed_style *root_style = NULL;

	assert(ctx->n != NULL);

	/* Forget any box from an earlier tree (a rebuild after a DOM or
	 * stylesheet change): if this element gets no box now (display:none
	 * and the like), a stale pointer would outlive the tree it was in
	 * and be used when the element's construction completes. */
	{
		void *stale = NULL;
		err = dom_node_set_user_data(ctx->n,
				corestring_dom___ns_key_box_node_data, NULL,
				NULL, &stale);
		if (err != DOM_NO_ERR)
			return false;
	}

	box_extract_properties(ctx->n, &props);

	if (props.containing_block != NULL) {
		/* In case the containing block is a pre block, we clear
		 * the PRE_STRIP flag since it is not used if we follow
		 * the pre with a tag */
		props.containing_block->flags &= ~PRE_STRIP;
	}

	if (props.node_is_root == false) {
		root_style = ctx->root_box->style;
	}

	styles = box_get_style(ctx->content, props.parent_style, root_style,
			ctx->n);
	if (styles == NULL)
		return false;

	/* Extract title attribute, if present */
	err = dom_element_get_attribute(ctx->n, corestring_dom_title, &title0);
	if (err != DOM_NO_ERR)
		return false;

	if (title0 != NULL) {
		char *t = squash_whitespace(dom_string_data(title0));

		dom_string_unref(title0);

		if (t == NULL)
			return false;

		props.title = talloc_strdup(ctx->bctx, t);

		free(t);

		if (props.title == NULL)
			return false;
	}

	/* Extract id attribute, if present */
	err = dom_element_get_attribute(ctx->n, corestring_dom_id, &s);
	if (err != DOM_NO_ERR)
		return false;

	if (s != NULL) {
		err = dom_string_intern(s, &id);
		if (err != DOM_NO_ERR)
			id = NULL;

		dom_string_unref(s);
	}

	box = box_create(styles, styles->styles[CSS_PSEUDO_ELEMENT_NONE], false,
			props.href, props.target, props.title, id,
			ctx->bctx);
	if (box == NULL)
		return false;

	/* If this is the root box, add it to the context */
	if (props.node_is_root)
		ctx->root_box = box;

	/* Deal with colspan/rowspan */
	err = dom_element_get_attribute(ctx->n, corestring_dom_colspan, &s);
	if (err != DOM_NO_ERR)
		return false;

	if (s != NULL) {
		const char *val = dom_string_data(s);

		if ('0' <= val[0] && val[0] <= '9')
			box->columns = strtol(val, NULL, 10);

		dom_string_unref(s);
	}

	err = dom_element_get_attribute(ctx->n, corestring_dom_rowspan, &s);
	if (err != DOM_NO_ERR)
		return false;

	if (s != NULL) {
		const char *val = dom_string_data(s);

		if ('0' <= val[0] && val[0] <= '9')
			box->rows = strtol(val, NULL, 10);

		dom_string_unref(s);
	}

	css_display = ns_computed_display_static(box->style);

	/* Set box type from computed display */
	if ((css_computed_position(box->style) == CSS_POSITION_ABSOLUTE ||
	     css_computed_position(box->style) == CSS_POSITION_FIXED) &&
			(css_display == CSS_DISPLAY_INLINE ||
			 css_display == CSS_DISPLAY_INLINE_BLOCK ||
			 css_display == CSS_DISPLAY_INLINE_TABLE ||
			 css_display == CSS_DISPLAY_INLINE_FLEX)) {
		/* Special case for absolute positioning: make absolute inlines
		 * into inline block so that the boxes are constructed in an
		 * inline container as if they were not absolutely positioned.
		 * Layout expects and handles this. */
		box->type = box_map[CSS_DISPLAY_INLINE_BLOCK];
		/* ...but a flex container's child is blockified: out of flow,
		 * it is no item (in an inline container it took space) */
		if ((props.containing_block->type == BOX_FLEX ||
		     props.containing_block->type == BOX_INLINE_FLEX) &&
		    box_construct_is_child_of(ctx->n,
				props.containing_block->node))
			box->type = BOX_BLOCK;
	} else if (props.node_is_root) {
		/* Special case for root element: force it to BLOCK, or the
		 * rest of the layout will break. */
		box->type = BOX_BLOCK;
	} else {
		/* Normal mapping */
		box->type = box_map[ns_computed_display(box->style,
				props.node_is_root)];

		if ((props.containing_block->type == BOX_FLEX ||
		     props.containing_block->type == BOX_INLINE_FLEX) &&
		    box_construct_is_child_of(ctx->n,
				props.containing_block->node)) {
			/* Blockification (flex items only: not elements
			 * inside an inline child of the flex container) */
			switch (box->type) {
			case BOX_INLINE_FLEX:
				box->type = BOX_FLEX;
				break;
			case BOX_INLINE_BLOCK:
			case BOX_INLINE:
				/* every child element is an item */
				box->type = BOX_BLOCK;
				break;
			default:
				break;
			}
		}
	}

	if (convert_special_elements(ctx->n,
				     ctx->content,
				     box,
				     convert_children) == false) {
		return false;
	}

	/* form controls come back inline-block; as flex items they are
	 * blockified too, so each is its own item (with its own order,
	 * z-index and flex sizing) rather than sharing an anonymous one */
	if ((box->type == BOX_INLINE_BLOCK || box->type == BOX_INLINE_FLEX) &&
	    props.containing_block != NULL &&
	    (props.containing_block->type == BOX_FLEX ||
	     props.containing_block->type == BOX_INLINE_FLEX) &&
	    css_computed_position(box->style) != CSS_POSITION_ABSOLUTE &&
	    css_computed_position(box->style) != CSS_POSITION_FIXED &&
	    box_construct_is_child_of(ctx->n, props.containing_block->node))
		box->type = box->type == BOX_INLINE_FLEX ? BOX_FLEX : BOX_BLOCK;

	if (props.node_is_root == false && box->type != BOX_NONE &&
			box_slot_projection_hidden(ctx->n))
		box->type = BOX_NONE;

	/* display: contents: no box of its own; its children are built as
	 * if they were its parent's.  A detached box keeps the style (and
	 * link) for them.  Replaced elements and controls: as none. */
	if (props.node_is_root == false && box->type != BOX_NONE &&
			css_computed_display_static(box->style) ==
				CSS_DISPLAY_CONTENTS) {
		if ((box->flags & (IS_REPLACED | IFRAME)) ||
				box->gadget != NULL || box->object != NULL) {
			box->type = BOX_NONE;
		} else {
			box->type = BOX_INLINE;
			box->flags |= IS_CONTENTS;
			if (*convert_children)
				box->flags |= CONVERT_CHILDREN;
			err = dom_node_set_user_data(ctx->n,
					corestring_dom___ns_key_box_node_data,
					box, NULL, (void *) &old_box);
			if (err != DOM_NO_ERR)
				return false;
			box->node = dom_node_ref(ctx->n);
			return true;
		}
	}

	/* Handle the :before pseudo element (inline elements: once the
	 * box is in its inline container, below) */
	if (!(box->flags & IS_REPLACED) && box->type != BOX_INLINE) {
		box_construct_generate(ctx->n, ctx->content, box,
				box->styles->styles[CSS_PSEUDO_ELEMENT_BEFORE]);
	}

	if (box->type == BOX_NONE || (ns_computed_display(box->style,
			props.node_is_root) == CSS_DISPLAY_NONE &&
			props.node_is_root == false)) {
		css_select_results_destroy(styles);
		box->styles = NULL;
		box->style = NULL;

		/* Invalidate associated gadget, if any */
		if (box->gadget != NULL) {
			box->gadget->box = NULL;
			box->gadget = NULL;
		}

		/* Can't do this, because the lifetimes of boxes and gadgets
		 * are inextricably linked. Fortunately, talloc will save us
		 * (for now) */
		/* box_free_box(box); */

		*convert_children = false;

		return true;
	}

	/* Attach DOM node to box */
	err = dom_node_set_user_data(ctx->n,
			corestring_dom___ns_key_box_node_data, box, NULL,
			(void *) &old_box);
	if (err != DOM_NO_ERR)
		return false;

	/* Attach box to DOM node */
	box->node = dom_node_ref(ctx->n);

	if (props.inline_container == NULL &&
			(box->type == BOX_INLINE ||
			 box->type == BOX_BR ||
			 box->type == BOX_INLINE_BLOCK ||
			 box->type == BOX_INLINE_FLEX ||
			 (box__style_is_float(box) &&
			  !box__containing_block_is_flex(&props))) &&
			props.node_is_root == false) {
		/* Found an inline child of a block without a current container
		 * (i.e. this box is the first child of its parent, or was
		 * preceded by block-level siblings) */
		assert(props.containing_block != NULL &&
				"Box must have containing block.");

		props.inline_container = box_create(NULL, NULL, false, NULL,
				NULL, NULL, NULL, ctx->bctx);
		if (props.inline_container == NULL)
			return false;

		props.inline_container->type = BOX_INLINE_CONTAINER;

		box_add_child(props.containing_block, props.inline_container);
	}

	/* Kick off fetch for any background image */
	if (css_computed_background_image(box->style, &bgimage_uri) ==
			CSS_BACKGROUND_IMAGE_IMAGE && bgimage_uri != NULL &&
			nsoption_bool(background_images) == true) {
		nsurl *url;
		nserror error;

		/* TODO: we get a url out of libcss as a lwc string, but
		 *       earlier we already had it as a nsurl after we
		 *       nsurl_joined it.  Can this be improved?
		 *       For now, just making another nsurl. */
		error = nsurl_create(lwc_string_data(bgimage_uri), &url);
		if (error == NSERROR_OK) {
			/* Fetch image if we got a valid URL */
			if (html_fetch_object(ctx->content,
					      url,
					      box,
					      image_types,
					      true) == false) {
				nsurl_unref(url);
				return false;
			}
			nsurl_unref(url);
		}
	}

	if (*convert_children)
		box->flags |= CONVERT_CHILDREN;

	if (box->type == BOX_INLINE || box->type == BOX_BR ||
			box->type == BOX_INLINE_FLEX ||
			box->type == BOX_INLINE_BLOCK) {
		/* Inline container must exist, as we'll have
		 * created it above if it didn't */
		assert(props.inline_container != NULL);

		box_add_child(props.inline_container, box);

		if (box->type == BOX_INLINE && !(box->flags & IS_REPLACED) &&
				box->styles != NULL)
			box_construct_generate(ctx->n, ctx->content, box,
				box->styles->styles[CSS_PSEUDO_ELEMENT_BEFORE]);
	} else {
		if (ns_computed_display(box->style, props.node_is_root) ==
				CSS_DISPLAY_LIST_ITEM &&
				!box_node_is_summary(ctx->n)) {
			/* List item: compute marker (a summary's is its
			 * ::before, see box_summary_marker_hidden) */
			if (box_construct_marker(box, props.title, ctx,
					props.containing_block) == false)
				return false;
		}

		if (props.node_is_root == false &&
				box__containing_block_is_flex(&props) == false &&
				(css_computed_float(box->style) ==
				CSS_FLOAT_LEFT ||
				css_computed_float(box->style) ==
				CSS_FLOAT_RIGHT)) {
			/* Float: insert a float between the parent and box. */
			struct box *flt = box_create(NULL, NULL, false,
					props.href, props.target, props.title,
					NULL, ctx->bctx);
			if (flt == NULL)
				return false;

			if (css_computed_float(box->style) == CSS_FLOAT_LEFT)
				flt->type = BOX_FLOAT_LEFT;
			else
				flt->type = BOX_FLOAT_RIGHT;

			box_add_child(props.inline_container, flt);
			box_add_child(flt, box);
		} else {
			/* Non-floated block-level box: add to containing block
			 * if there is one. If we're the root box, then there
			 * won't be. */
			if (props.containing_block != NULL)
				box_add_child(props.containing_block, box);
		}
	}

	return true;
}


/**
 * Complete construction of the box tree for an element.
 *
 * \param n        DOM node to construct for
 * \param content  Containing document
 *
 * This will be called after all children of an element have been processed
 */
static void box_construct_element_after(dom_node *n, html_content *content)
{
	struct box_construct_props props;
	struct box *box = box_for_node(n);

	assert(box != NULL);

	if (box->flags & IS_CONTENTS)
		return;

	box_extract_properties(n, &props);

	if (box->type == BOX_INLINE || box->type == BOX_BR) {
		/* Insert INLINE_END into containing block */
		struct box *inline_end;
		bool has_children;
		dom_exception err;

		/* the :after pseudo element goes before the INLINE_END */
		if (box->type == BOX_INLINE && box->styles != NULL &&
				!(box->flags & IS_REPLACED))
			box_construct_generate(n, content, box,
				box->styles->styles[CSS_PSEUDO_ELEMENT_AFTER]);

		err = dom_node_has_child_nodes(n, &has_children);
		if (err != DOM_NO_ERR)
			return;

		if (has_children == false ||
				(box->flags & CONVERT_CHILDREN) == 0) {
			/* No children, or didn't want children converted */
			return;
		}

		if (props.inline_container == NULL) {
			/* Create inline container if we don't have one */
			props.inline_container = box_create(NULL, NULL, false,
					NULL, NULL, NULL, NULL, content->bctx);
			if (props.inline_container == NULL)
				return;

			props.inline_container->type = BOX_INLINE_CONTAINER;

			box_add_child(props.containing_block,
					props.inline_container);
		}

		inline_end = box_create(NULL, box->style, false,
				box->href, box->target, box->title,
				box->id == NULL ? NULL :
				lwc_string_ref(box->id), content->bctx);
		if (inline_end != NULL) {
			inline_end->type = BOX_INLINE_END;

			assert(props.inline_container != NULL);

			box_add_child(props.inline_container, inline_end);

			box->inline_end = inline_end;
			inline_end->inline_end = box;
		}
	} else if (!(box->flags & IS_REPLACED)) {
		/* Handle the :after pseudo element */
		box_construct_generate(n, content, box,
				box->styles->styles[CSS_PSEUDO_ELEMENT_AFTER]);
	}
}


/**
 * Find the next node in the DOM tree, completing element construction
 * where appropriate.
 *
 * \param n                 Current node
 * \param content           Containing content
 * \param convert_children  Whether to consider children of \a n
 * \return Next node to process, or NULL if complete
 *
 * \note \a n will be unreferenced
 */
static dom_node *
next_node(dom_node *n, html_content *content, bool convert_children)
{
	dom_node *next = NULL;
	bool has_children;
	dom_exception err;

	err = dom_node_has_child_nodes(n, &has_children);
	if (err != DOM_NO_ERR) {
		dom_node_unref(n);
		return NULL;
	}

	if (convert_children && has_children) {
		err = dom_node_get_first_child(n, &next);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return NULL;
		}
		dom_node_unref(n);
	} else {
		err = dom_node_get_next_sibling(n, &next);
		if (err != DOM_NO_ERR) {
			dom_node_unref(n);
			return NULL;
		}

		if (next != NULL) {
			if (box_for_node(n) != NULL)
				box_construct_element_after(n, content);
			dom_node_unref(n);
		} else {
			if (box_for_node(n) != NULL)
				box_construct_element_after(n, content);

			while (box_is_root(n) == false) {
				dom_node *parent = NULL;
				dom_node *parent_next = NULL;

				err = dom_node_get_parent_node(n, &parent);
				if (err != DOM_NO_ERR) {
					dom_node_unref(n);
					return NULL;
				}

				assert(parent != NULL);

				err = dom_node_get_next_sibling(parent,
						&parent_next);
				if (err != DOM_NO_ERR) {
					dom_node_unref(parent);
					dom_node_unref(n);
					return NULL;
				}

				if (parent_next != NULL) {
					dom_node_unref(parent_next);
					dom_node_unref(parent);
					break;
				}

				dom_node_unref(n);
				n = parent;
				parent = NULL;

				if (box_for_node(n) != NULL) {
					box_construct_element_after(
							n, content);
				}
			}

			if (box_is_root(n) == false) {
				dom_node *parent = NULL;

				err = dom_node_get_parent_node(n, &parent);
				if (err != DOM_NO_ERR) {
					dom_node_unref(n);
					return NULL;
				}

				assert(parent != NULL);

				err = dom_node_get_next_sibling(parent, &next);
				if (err != DOM_NO_ERR) {
					dom_node_unref(parent);
					dom_node_unref(n);
					return NULL;
				}

				if (box_for_node(parent) != NULL) {
					box_construct_element_after(parent,
							content);
				}

				dom_node_unref(parent);
			}

			dom_node_unref(n);
		}
	}

	return next;
}


/**
 * Apply the CSS text-transform property to given text for its ASCII chars.
 *
 * \param  s	string to transform
 * \param  len  length of s
 * \param  tt	transform type
 */
static void
box_text_transform(char *s, unsigned int len, enum css_text_transform_e tt)
{
	unsigned int i;
	if (len == 0)
		return;
	switch (tt) {
		case CSS_TEXT_TRANSFORM_UPPERCASE:
			for (i = 0; i < len; ++i)
				if ((unsigned char) s[i] < 0x80)
					s[i] = ascii_to_upper(s[i]);
			break;
		case CSS_TEXT_TRANSFORM_LOWERCASE:
			for (i = 0; i < len; ++i)
				if ((unsigned char) s[i] < 0x80)
					s[i] = ascii_to_lower(s[i]);
			break;
		case CSS_TEXT_TRANSFORM_CAPITALIZE:
			if ((unsigned char) s[0] < 0x80)
				s[0] = ascii_to_upper(s[0]);
			for (i = 1; i < len; ++i)
				if ((unsigned char) s[i] < 0x80 &&
						ascii_is_space(s[i - 1]))
					s[i] = ascii_to_upper(s[i]);
			break;
		default:
			break;
	}
}


/**
 * Construct the box tree for an XML text node.
 *
 * \param  ctx  Tree construction context
 * \return  true on success, false on memory exhaustion
 */
static bool box_construct_text(struct box_construct_ctx *ctx)
{
	struct box_construct_props props;
	struct box *box = NULL;
	dom_string *content;
	dom_exception err;

	/* hidden by script (content of a hidden <slot>: shadow trees are
	 * light DOM here, see __nshide) */
	{
		void *hid = NULL;
		if (dom_node_get_user_data(ctx->n, corestring_dom___ns_key_hidden,
				&hid) == DOM_NO_ERR && hid != NULL)
			return true;
	}

	assert(ctx->n != NULL);

	if (box_slot_projection_hidden(ctx->n))
		return true;

	box_extract_properties(ctx->n, &props);

	assert(props.containing_block != NULL);

	err = dom_characterdata_get_data(ctx->n, &content);
	if (err != DOM_NO_ERR || content == NULL)
		return false;

	/* an empty text node (scripts make them) generates no box */
	if (dom_string_byte_length(content) == 0) {
		dom_string_unref(content);
		return true;
	}

	if (css_computed_white_space(props.parent_style) ==
			CSS_WHITE_SPACE_NORMAL ||
			css_computed_white_space(props.parent_style) ==
			CSS_WHITE_SPACE_NOWRAP) {
		char *text;

		text = squash_whitespace(dom_string_data(content));

		dom_string_unref(content);

		if (text == NULL)
			return false;

		/* if the text is just a space, combine it with the preceding
		 * text node, if any */
		if (text[0] == ' ' && text[1] == 0) {
			if (props.inline_container != NULL) {
				assert(props.inline_container->last != NULL);

				props.inline_container->last->space =
						UNKNOWN_WIDTH;
			}

			free(text);

			return true;
		}

		if (props.inline_container == NULL) {
			/* Child of a block without a current container
			 * (i.e. this box is the first child of its parent, or
			 * was preceded by block-level siblings) */
			props.inline_container = box_create(NULL, NULL, false,
					NULL, NULL, NULL, NULL, ctx->bctx);
			if (props.inline_container == NULL) {
				free(text);
				return false;
			}

			props.inline_container->type = BOX_INLINE_CONTAINER;

			box_add_child(props.containing_block,
					props.inline_container);
		}

		/** \todo Dropping const here is not clever */
		box = box_create(NULL,
				(css_computed_style *) props.parent_style,
				false, props.href, props.target, props.title,
				NULL, ctx->bctx);
		if (box == NULL) {
			free(text);
			return false;
		}

		box->type = BOX_TEXT;

		box->text = talloc_strdup(ctx->bctx, text);
		free(text);
		if (box->text == NULL)
			return false;

		box->length = strlen(box->text);

		/* strip ending space char off */
		if (box->length > 1 && box->text[box->length - 1] == ' ') {
			box->space = UNKNOWN_WIDTH;
			box->length--;
		}

		if (css_computed_text_transform(props.parent_style) !=
				CSS_TEXT_TRANSFORM_NONE)
			box_text_transform(box->text, box->length,
				css_computed_text_transform(
					props.parent_style));

		box_add_child(props.inline_container, box);

		if (box->text[0] == ' ') {
			box->length--;

			memmove(box->text, &box->text[1], box->length);

			if (box->prev != NULL)
				box->prev->space = UNKNOWN_WIDTH;
		}
	} else {
		/* white-space: pre */
		char *text;
		size_t text_len = dom_string_byte_length(content);
		size_t i;
		char *current;
		enum css_white_space_e white_space =
				css_computed_white_space(props.parent_style);

		/* note: pre-wrap/pre-line are unimplemented */
		assert(white_space == CSS_WHITE_SPACE_PRE ||
				white_space == CSS_WHITE_SPACE_PRE_LINE ||
				white_space == CSS_WHITE_SPACE_PRE_WRAP);

		/* a tab goes to the next multiple of eight columns */
		{
			const char *src = dom_string_data(content);
			size_t tabs = 0, col = 0, n = 0;

			for (i = 0; i < text_len; i++)
				if (src[i] == '\t')
					tabs++;
			text = malloc(text_len + tabs * 7 + 1);
			if (text == NULL) {
				dom_string_unref(content);
				return false;
			}
			for (i = 0; i < text_len; i++) {
				if (src[i] == '\t') {
					do {
						text[n++] = ' ';
					} while (++col % 8 != 0);
				} else {
					text[n++] = src[i];
					if (src[i] == '\n' || src[i] == '\r')
						col = 0;
					else if ((src[i] & 0xc0) != 0x80)
						col++;
				}
			}
			text[n] = '\0';
			dom_string_unref(content);
		}

		if (css_computed_text_transform(props.parent_style) !=
				CSS_TEXT_TRANSFORM_NONE)
			box_text_transform(text, strlen(text),
				css_computed_text_transform(
						props.parent_style));

		current = text;

		/* swallow a single leading new line */
		if (props.containing_block->flags & PRE_STRIP) {
			switch (*current) {
			case '\n':
				current++;
				break;
			case '\r':
				current++;
				if (*current == '\n')
					current++;
				break;
			}
			props.containing_block->flags &= ~PRE_STRIP;
		}

		do {
			size_t len = strcspn(current, "\r\n");

			char old = current[len];

			current[len] = 0;

			if (props.inline_container == NULL) {
				/* Child of a block without a current container
				 * (i.e. this box is the first child of its
				 * parent, or was preceded by block-level
				 * siblings) */
				props.inline_container = box_create(NULL, NULL,
						false, NULL, NULL, NULL, NULL,
						ctx->bctx);
				if (props.inline_container == NULL) {
					free(text);
					return false;
				}

				props.inline_container->type =
						BOX_INLINE_CONTAINER;

				box_add_child(props.containing_block,
						props.inline_container);
			}

			/** \todo Dropping const isn't clever */
			box = box_create(NULL,
				(css_computed_style *) props.parent_style,
				false, props.href, props.target, props.title,
				NULL, ctx->bctx);
			if (box == NULL) {
				free(text);
				return false;
			}

			box->type = BOX_TEXT;

			box->text = talloc_strdup(ctx->bctx, current);
			if (box->text == NULL) {
				free(text);
				return false;
			}

			box->length = strlen(box->text);

			box_add_child(props.inline_container, box);

			current[len] = old;

			current += len;

			if (current[0] != '\0') {
				/* Linebreak: create new inline container */
				props.inline_container = box_create(NULL, NULL,
						false, NULL, NULL, NULL, NULL,
						ctx->bctx);
				if (props.inline_container == NULL) {
					free(text);
					return false;
				}

				props.inline_container->type =
						BOX_INLINE_CONTAINER;

				box_add_child(props.containing_block,
						props.inline_container);

				if (current[0] == '\r' && current[1] == '\n')
					current += 2;
				else
					current++;
			}
		} while (*current);

		free(text);
	}

	return true;
}


/**
 * Convert an ELEMENT node to a box tree fragment,
 * then schedule conversion of the next ELEMENT node
 */
#ifdef __webos__
/** when set, convert_xml_to_box runs to completion without yielding */
static bool box_construct_sync = false;
#endif

static void convert_xml_to_box(struct box_construct_ctx *ctx)
{
	dom_node *next;
	bool convert_children;
	uint32_t num_processed = 0;
	const uint32_t max_processed_before_yield = 10;
#ifdef __webos__
	/* yield on a time budget rather than every 10 elements: page
	 * scripts (timers, fetch callbacks) run between slices, and on
	 * script-heavy pages the per-slice round-trip starved the
	 * conversion so that the first layout never came */
	uint64_t t0 = 0, tn = 0;
	nsu_getmonotonic_ms(&t0);
#endif

	do {
		convert_children = true;

		assert(ctx->n != NULL);

		if (box_construct_element(ctx, &convert_children) == false) {
			ctx->cb(ctx->content, false);
			dom_node_unref(ctx->n);
			free(ctx);
			return;
		}

		/* Find next element to process, converting text nodes as we go */
		next = next_node(ctx->n, ctx->content, convert_children);
		while (next != NULL) {
			dom_node_type type;
			dom_exception err;

			err = dom_node_get_node_type(next, &type);
			if (err != DOM_NO_ERR) {
				ctx->cb(ctx->content, false);
				dom_node_unref(next);
				free(ctx);
				return;
			}

			if (type == DOM_ELEMENT_NODE)
				break;

			if (type == DOM_TEXT_NODE) {
				ctx->n = next;
				if (box_construct_text(ctx) == false) {
					ctx->cb(ctx->content, false);
					dom_node_unref(ctx->n);
					free(ctx);
					return;
				}
			}

			next = next_node(next, ctx->content, true);
		}

		ctx->n = next;

		if (next == NULL) {
			/* Conversion complete */
			struct box root;

			memset(&root, 0, sizeof(root));

			root.type = BOX_BLOCK;
			root.children = root.last = ctx->root_box;
			root.children->parent = &root;

			/** \todo Remove box_normalise_block */
			if (box_normalise_block(&root, ctx->root_box,
					ctx->content) == false) {
				ctx->cb(ctx->content, false);
			} else {
				ctx->content->layout = root.children;
				ctx->content->layout->parent = NULL;

				ctx->cb(ctx->content, true);
			}

			assert(ctx->n == NULL);

			free(ctx);
			return;
		}
#ifdef __webos__
	} while (box_construct_sync ||
		 ++num_processed < max_processed_before_yield ||
		 (num_processed % max_processed_before_yield != 0) ||
		 (nsu_getmonotonic_ms(&tn) == NSUERROR_OK && tn - t0 < 30));
#else
	} while (++num_processed < max_processed_before_yield);
#endif

	/* More work to do: schedule a continuation */
	guit->misc->schedule(0, (void *)convert_xml_to_box, ctx);
}


/* exported function documented in html/box_construct.h */
nserror
dom_to_box(dom_node *n,
	   html_content *c,
	   box_construct_complete_cb cb,
	   void **box_conversion_context)
{
	struct box_construct_ctx *ctx;

	assert(box_conversion_context != NULL);

	if (c->bctx == NULL) {
		/* create a context allocation for this box tree */
		c->bctx = talloc_zero(0, int);
		if (c->bctx == NULL) {
			return NSERROR_NOMEM;
		}
	}

	ctx = malloc(sizeof(*ctx));
	if (ctx == NULL) {
		return NSERROR_NOMEM;
	}

	box_slot_cache_reset();
	html_cq_invalidate();

	ctx->content = c;
	ctx->n = dom_node_ref(n);
	ctx->root_box = NULL;
	ctx->cb = cb;
	ctx->bctx = c->bctx;

	*box_conversion_context = ctx;

	return guit->misc->schedule(0, (void *)convert_xml_to_box, ctx);
}


#ifdef __webos__
/* exported function documented in html/box_construct.h */
nserror dom_to_box_sync(dom_node *n, html_content *c,
		box_construct_complete_cb cb)
{
	struct box_construct_ctx *ctx;

	if (c->bctx == NULL) {
		c->bctx = talloc_zero(0, int);
		if (c->bctx == NULL)
			return NSERROR_NOMEM;
	}
	ctx = malloc(sizeof(*ctx));
	if (ctx == NULL)
		return NSERROR_NOMEM;
	box_slot_cache_reset();
	html_cq_invalidate();
	ctx->content = c;
	ctx->n = dom_node_ref(n);
	ctx->root_box = NULL;
	ctx->cb = cb;
	ctx->bctx = c->bctx;

	box_construct_sync = true;
	convert_xml_to_box(ctx);	/* frees ctx and calls cb */
	box_construct_sync = false;
	return NSERROR_OK;
}
#endif

/* exported function documented in html/box_construct.h */
nserror cancel_dom_to_box(void *box_conversion_context)
{
	struct box_construct_ctx *ctx = box_conversion_context;
	nserror err;

	err = guit->misc->schedule(-1, (void *)convert_xml_to_box, ctx);
	if (err != NSERROR_OK) {
		return err;
	}

	dom_node_unref(ctx->n);
	free(ctx);

	return NSERROR_OK;
}


/* exported function documented in html/box_construct.h */
struct box *box_for_node(dom_node *n)
{
	struct box *box = NULL;
	dom_exception err;

	err = dom_node_get_user_data(n, corestring_dom___ns_key_box_node_data,
			(void *) &box);
	if (err != DOM_NO_ERR)
		return NULL;

	return box;
}

/* exported function documented in html/box_construct.h */
bool
box_extract_link(const html_content *content,
		 const dom_string *dsrel,
		 nsurl *base,
		 nsurl **result)
{
	char *s, *s1, *apos0 = 0, *apos1 = 0, *quot0 = 0, *quot1 = 0;
	unsigned int i, j, end;
	nserror error;
	const char *rel;

	rel = dom_string_data(dsrel);

	s1 = s = malloc(3 * strlen(rel) + 1);
	if (!s)
		return false;

	/* copy to s, removing white space and control characters */
	for (i = 0; rel[i] && ascii_is_space(rel[i]); i++)
		;
	for (end = strlen(rel);
	     (end != i) && ascii_is_space(rel[end - 1]);
	     end--)
		;
	for (j = 0; i != end; i++) {
		if ((unsigned char) rel[i] < 0x20) {
			; /* skip control characters */
		} else if (rel[i] == ' ') {
			s[j++] = '%';
			s[j++] = '2';
			s[j++] = '0';
		} else {
			s[j++] = rel[i];
		}
	}
	s[j] = 0;

	if (content->enable_scripting == false) {
		/* extract first quoted string out of "javascript:" link */
		if (strncmp(s, "javascript:", 11) == 0) {
			apos0 = strchr(s, '\'');
			if (apos0)
				apos1 = strchr(apos0 + 1, '\'');
			quot0 = strchr(s, '"');
			if (quot0)
				quot1 = strchr(quot0 + 1, '"');
			if (apos0 && apos1 &&
					(!quot0 || !quot1 || apos0 < quot0)) {
				*apos1 = 0;
				s1 = apos0 + 1;
			} else if (quot0 && quot1) {
				*quot1 = 0;
				s1 = quot0 + 1;
			}
		}
	}

	/* construct absolute URL */
	error = nsurl_join(base, s1, result);
	free(s);
	if (error != NSERROR_OK) {
		*result = NULL;
		return false;
	}

	return true;
}
