/*
 * Copyright 2005 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2003 Phil Mellor <monkeyson@users.sourceforge.net>
 * Copyright 2005 John M Bell <jmb202@ecs.soton.ac.uk>
 * Copyright 2006 Richard Wilson <info@tinct.net>
 * Copyright 2008 Michael Drake <tlsa@netsurf-browser.org>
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
 * Implementation of special element handling conversion.
 */

#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <stdbool.h>
#include <dom/dom.h>
#include <stdio.h>
#include <nsutils/base64.h>

#include "utils/nsoption.h"
#include "utils/corestrings.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "utils/talloc.h"
#include "utils/string.h"
#include "utils/ascii.h"
#include "utils/nsurl.h"
#include "netsurf/plot_style.h"
#include "css/hints.h"
#include "desktop/frame_types.h"
#include "content/content_factory.h"

#include "html/html.h"
#include "html/private.h"
#include "html/shadow.h"
#include "html/object.h"
#include "html/box.h"
#include "html/box_manipulate.h"
#include "html/box_construct.h"
#include "css/select.h"
#include "html/box_special.h"
#include "html/box_textarea.h"
#include "html/form_internal.h"


static const content_type image_types = CONTENT_IMAGE;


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


/**
 * Destructor for object_params, for &lt;object&gt; elements
 *
 * \param o  The object params being destroyed.
 * \return 0 to allow talloc to continue destroying the tree.
 */
static int box_object_talloc_destructor(struct object_params *o)
{
	if (o->codebase != NULL)
		nsurl_unref(o->codebase);
	if (o->classid != NULL)
		nsurl_unref(o->classid);
	if (o->data != NULL)
		nsurl_unref(o->data);

	return 0;
}


/**
 * Parse a multi-length-list, as defined by HTML 4.01.
 *
 * \param ds dom string to parse
 * \param count updated to number of entries
 * \return array of struct box_multi_length, or 0 on memory exhaustion
 */
static struct frame_dimension *
box_parse_multi_lengths(const dom_string *ds, unsigned int *count)
{
	char *end;
	unsigned int i, n;
	struct frame_dimension *length;
	const char *s;

	s = dom_string_data(ds);

	for (i = 0, n = 1; s[i]; i++)
		if (s[i] == ',')
			n++;

	length = calloc(n, sizeof(struct frame_dimension));
	if (!length)
		return NULL;

	for (i = 0; i != n; i++) {
		while (ascii_is_space(*s)) {
			s++;
		}
		length[i].value = strtof(s, &end);
		if (length[i].value <= 0) {
			length[i].value = 1;
		}
		s = end;
		switch (*s) {
			case '%':
				length[i].unit = FRAME_DIMENSION_PERCENT;
				break;
			case '*':
				length[i].unit = FRAME_DIMENSION_RELATIVE;
				break;
			default:
				length[i].unit = FRAME_DIMENSION_PIXELS;
				break;
		}
		while (*s && *s != ',') {
			s++;
		}
		if (*s == ',') {
			s++;
		}
	}

	*count = n;
	return length;
}


/**
 * Destructor for content_html_frames, for frame elements
 *
 * \param f  The frame params being destroyed.
 * \return 0 to allow talloc to continue destroying the tree.
 */
static int box_frames_talloc_destructor(struct content_html_frames *f)
{
	if (f->url != NULL) {
		nsurl_unref(f->url);
		f->url = NULL;
	}

	return 0;
}


/**
 * create a frameset box tree
 */
static bool
box_create_frameset(struct content_html_frames *f,
		    dom_node *n,
		    html_content *content)
{
	unsigned int row, col, index, i;
	unsigned int rows = 1, cols = 1;
	dom_string *s;
	dom_exception err;
	nsurl *url;
	struct frame_dimension *row_height = 0, *col_width = 0;
	dom_node *c, *next;
	struct content_html_frames *frame;
	bool default_border = true;
	colour default_border_colour = 0x000000;

	/* parse rows and columns */
	err = dom_element_get_attribute(n, corestring_dom_rows, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		row_height = box_parse_multi_lengths(s, &rows);
		dom_string_unref(s);
		if (row_height == NULL)
			return false;
	} else {
		row_height = calloc(1, sizeof(struct frame_dimension));
		if (row_height == NULL)
			return false;
		row_height->value = 100;
		row_height->unit = FRAME_DIMENSION_PERCENT;
	}

	err = dom_element_get_attribute(n, corestring_dom_cols, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		col_width = box_parse_multi_lengths(s, &cols);
		dom_string_unref(s);
		if (col_width == NULL) {
			free(row_height);
			return false;
		}
	} else {
		col_width = calloc(1, sizeof(struct frame_dimension));
		if (col_width == NULL) {
			free(row_height);
			return false;
		}
		col_width->value = 100;
		col_width->unit = FRAME_DIMENSION_PERCENT;
	}

	/* common extension: border="0|1" to control all children */
	err = dom_element_get_attribute(n, corestring_dom_border, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		if ((dom_string_data(s)[0] == '0') &&
				(dom_string_data(s)[1] == '\0'))
			default_border = false;
		dom_string_unref(s);
	}

	/* common extension: frameborder="yes|no" to control all children */
	err = dom_element_get_attribute(n, corestring_dom_frameborder, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		if (dom_string_caseless_lwc_isequal(s,
				corestring_lwc_no) == 0)
			default_border = false;
		dom_string_unref(s);
	}

	/* common extension: bordercolor="#RRGGBB|<named colour>" to control
	 *all children */
	err = dom_element_get_attribute(n, corestring_dom_bordercolor, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		css_color color;

		if (nscss_parse_colour(dom_string_data(s), &color))
			default_border_colour = nscss_color_to_ns(color);

		dom_string_unref(s);
	}

	/* update frameset and create default children */
	f->cols = cols;
	f->rows = rows;
	f->scrolling = BW_SCROLLING_NO;
	f->children = talloc_array(content->bctx, struct content_html_frames,
								(rows * cols));

	talloc_set_destructor(f->children, box_frames_talloc_destructor);

	for (row = 0; row < rows; row++) {
		for (col = 0; col < cols; col++) {
			index = (row * cols) + col;
			frame = &f->children[index];
			frame->cols = 0;
			frame->rows = 0;
			frame->width = col_width[col];
			frame->height = row_height[row];
			frame->margin_width = 0;
			frame->margin_height = 0;
			frame->name = NULL;
			frame->url = NULL;
			frame->no_resize = false;
			frame->scrolling = BW_SCROLLING_AUTO;
			frame->border = default_border;
			frame->border_colour = default_border_colour;
			frame->children = NULL;
		}
	}
	free(col_width);
	free(row_height);

	/* create the frameset windows */
	err = dom_node_get_first_child(n, &c);
	if (err != DOM_NO_ERR)
		return false;

	for (row = 0; c != NULL && row < rows; row++) {
		for (col = 0; c != NULL && col < cols; col++) {
			while (c != NULL) {
				dom_node_type type;
				dom_string *name;

				err = dom_node_get_node_type(c, &type);
				if (err != DOM_NO_ERR) {
					dom_node_unref(c);
					return false;
				}

				err = dom_node_get_node_name(c, &name);
				if (err != DOM_NO_ERR) {
					dom_node_unref(c);
					return false;
				}

				if (type != DOM_ELEMENT_NODE ||
					(!dom_string_caseless_lwc_isequal(
							name,
							corestring_lwc_frame) &&
					!dom_string_caseless_lwc_isequal(
							name,
							corestring_lwc_frameset
							))) {
					err = dom_node_get_next_sibling(c,
							&next);
					if (err != DOM_NO_ERR) {
						dom_string_unref(name);
						dom_node_unref(c);
						return false;
					}

					dom_string_unref(name);
					dom_node_unref(c);
					c = next;
				} else {
					/* Got a FRAME or FRAMESET element */
					dom_string_unref(name);
					break;
				}
			}

			if (c == NULL)
				break;

			/* get current frame */
			index = (row * cols) + col;
			frame = &f->children[index];

			/* nest framesets */
			err = dom_node_get_node_name(c, &s);
			if (err != DOM_NO_ERR) {
				dom_node_unref(c);
				return false;
			}

			if (dom_string_caseless_lwc_isequal(s,
					corestring_lwc_frameset)) {
				dom_string_unref(s);
				frame->border = 0;
				if (box_create_frameset(frame, c,
						content) == false) {
					dom_node_unref(c);
					return false;
				}

				err = dom_node_get_next_sibling(c, &next);
				if (err != DOM_NO_ERR) {
					dom_node_unref(c);
					return false;
				}

				dom_node_unref(c);
				c = next;
				continue;
			}

			dom_string_unref(s);

			/* get frame URL (not required) */
			url = NULL;
			err = dom_element_get_attribute(c, corestring_dom_src, &s);
			if (err == DOM_NO_ERR && s != NULL) {
				box_extract_link(content, s, content->base_url,
						 &url);
				dom_string_unref(s);
			}

			/* copy url */
			if (url != NULL) {
				/* no self-references */
				if (nsurl_compare(content->base_url, url,
						NSURL_COMPLETE) == false)
					frame->url = url;
				url = NULL;
			}

			/* fill in specified values */
			err = dom_element_get_attribute(c, corestring_dom_name, &s);
			if (err == DOM_NO_ERR && s != NULL) {
				frame->name = talloc_strdup(content->bctx,
						dom_string_data(s));
				dom_string_unref(s);
			}

			if (dom_element_has_attribute(c, corestring_dom_noresize,
						      &frame->no_resize) != DOM_NO_ERR) {
				/* If we can't read the attribute for some reason,
				 * assume we didn't have it.
				 */
				frame->no_resize = false;
			}

			err = dom_element_get_attribute(c, corestring_dom_frameborder,
					&s);
			if (err == DOM_NO_ERR && s != NULL) {
				i = atoi(dom_string_data(s));
				frame->border = (i != 0);
				dom_string_unref(s);
			}

			err = dom_element_get_attribute(c, corestring_dom_scrolling, &s);
			if (err == DOM_NO_ERR && s != NULL) {
				if (dom_string_caseless_lwc_isequal(s,
						corestring_lwc_yes))
					frame->scrolling = BW_SCROLLING_YES;
				else if (dom_string_caseless_lwc_isequal(s,
						corestring_lwc_no))
					frame->scrolling = BW_SCROLLING_NO;
				dom_string_unref(s);
			}

			err = dom_element_get_attribute(c, corestring_dom_marginwidth,
					&s);
			if (err == DOM_NO_ERR && s != NULL) {
				frame->margin_width = atoi(dom_string_data(s));
				dom_string_unref(s);
			}

			err = dom_element_get_attribute(c, corestring_dom_marginheight,
					&s);
			if (err == DOM_NO_ERR && s != NULL) {
				frame->margin_height = atoi(dom_string_data(s));
				dom_string_unref(s);
			}

			err = dom_element_get_attribute(c, corestring_dom_bordercolor,
					&s);
			if (err == DOM_NO_ERR && s != NULL) {
				css_color color;

				if (nscss_parse_colour(dom_string_data(s),
						&color))
					frame->border_colour =
						nscss_color_to_ns(color);

				dom_string_unref(s);
			}

			/* advance */
			err = dom_node_get_next_sibling(c, &next);
			if (err != DOM_NO_ERR) {
				dom_node_unref(c);
				return false;
			}

			dom_node_unref(c);
			c = next;
		}
	}

	/* If the last child wasn't a frame, we still need to unref it */
	if (c != NULL) {
		dom_node_unref(c);
	}

	return true;
}


/**
 * Destructor for content_html_iframe, for &lt;iframe&gt; elements
 *
 * \param f The iframe params being destroyed.
 * \return 0 to allow talloc to continue destroying the tree.
 */
static int box_iframes_talloc_destructor(struct content_html_iframe *f)
{
	if (f->url != NULL) {
		nsurl_unref(f->url);
		f->url = NULL;
	}

	return 0;
}


/**
 * Get the value of a dom node element's attribute.
 *
 * \param  n	      dom element node
 * \param  attribute  name of attribute
 * \param  context    talloc context for result buffer
 * \param  value      updated to value, if the attribute is present
 * \return  true on success, false if attribute present but memory exhausted
 *
 * \note returning true does not imply that the attribute was found. If the
 * attribute was not found, *value will be unchanged.
 */
static bool
box_get_attribute(dom_node *n,
		  const char *attribute,
		  void *context,
		  char **value)
{
	char *result;
	dom_string *attr, *attr_name;
	dom_exception err;

	err = dom_string_create_interned((const uint8_t *) attribute,
			strlen(attribute), &attr_name);
	if (err != DOM_NO_ERR)
		return false;

	err = dom_element_get_attribute(n, attr_name, &attr);
	if (err != DOM_NO_ERR) {
		dom_string_unref(attr_name);
		return false;
	}

	dom_string_unref(attr_name);

	if (attr != NULL) {
		result = talloc_strdup(context, dom_string_data(attr));

		dom_string_unref(attr);

		if (result == NULL)
			return false;

		*value = result;
	}

	return true;
}


/**
 * Helper function for adding textarea widget to box.
 *
 * This is a load of hacks to ensure boxes replaced with textareas
 * can be handled by the layout code.
 */
static bool
box_input_text(html_content *html, struct box *box, struct dom_node *node)
{
	struct box *inline_container, *inline_box;
	uint8_t display = css_computed_display_static(box->style);

	switch (display) {
	case CSS_DISPLAY_GRID:
	case CSS_DISPLAY_FLEX:
	case CSS_DISPLAY_BLOCK:
		box->type = BOX_BLOCK;
		break;
	default:
		box->type = BOX_INLINE_BLOCK;
		break;
	}

	inline_container = box_create(NULL, 0, false, 0, 0, 0, 0, html->bctx);
	if (!inline_container)
		return false;
	inline_container->type = BOX_INLINE_CONTAINER;
	inline_box = box_create(NULL, box->style, false, 0, 0, box->title, 0,
			html->bctx);
	if (!inline_box)
		return false;
	inline_box->type = BOX_TEXT;
	inline_box->text = talloc_strdup(html->bctx, "");

	box_add_child(inline_container, inline_box);
	box_add_child(box, inline_container);

	return box_textarea_create_textarea(html, box, node);
}


/**
 * Add an option to a form select control (helper function for box_select()).
 *
 * \param  control  select containing the &lt;option&gt;
 * \param  n	    xml element node for &lt;option&gt;
 * \return  true on success, false on memory exhaustion
 */
static bool box_select_add_option(struct form_control *control, dom_node *n)
{
	char *value = NULL;
	char *text = NULL;
	char *text_nowrap = NULL;
	bool selected;
	dom_string *content, *s;
	dom_exception err;

	err = dom_node_get_text_content(n, &content);
	if (err != DOM_NO_ERR)
		return false;

	if (content != NULL) {
		text = squash_whitespace(dom_string_data(content));
		dom_string_unref(content);
	} else {
		text = strdup("");
	}

	if (text == NULL)
		goto no_memory;

	err = dom_element_get_attribute(n, corestring_dom_value, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		value = strdup(dom_string_data(s));
		dom_string_unref(s);
	} else {
		value = strdup(text);
	}

	if (value == NULL)
		goto no_memory;

	if (dom_element_has_attribute(n, corestring_dom_selected, &selected) != DOM_NO_ERR) {
		/* Assume not selected if we can't read the attribute presence */
		selected = false;
	}

	/* replace spaces/TABs with hard spaces to prevent line wrapping */
	text_nowrap = cnv_space2nbsp(text);
	if (text_nowrap == NULL)
		goto no_memory;

	if (form_add_option(control, value, text_nowrap, selected, n) == false)
		goto no_memory;

	free(text);

	return true;

no_memory:
	free(value);
	free(text);
	free(text_nowrap);
	return false;
}


/**
 * \name  Special case element handlers
 *
 * These functions are called by box_construct_element() when an element is
 * being converted, according to the entries in element_table.
 *
 * The parameters are the xmlNode, the content for the document, and a partly
 * filled in box structure for the element.
 *
 * Return true on success, false on memory exhaustion. Set *convert_children
 * to false if children of this element in the XML tree should be skipped (for
 * example, if they have been processed in some special way already).
 *
 * Elements ordered as in the HTML 4.01 specification. Section numbers in
 * brackets [] refer to the spec.
 *
 * \{
 */

/**
 * special element handler for Anchor [12.2].
 */
static bool
box_a(dom_node *n,
      html_content *content,
      struct box *box,
      bool *convert_children)
{
	bool ok;
	nsurl *url;
	dom_string *s;
	dom_exception err;

	err = dom_element_get_attribute(n, corestring_dom_href, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		ok = box_extract_link(content, s, content->base_url, &url);
		dom_string_unref(s);
		if (!ok)
			return false;
		if (url) {
			if (box->href != NULL)
				nsurl_unref(box->href);
			box->href = url;
		}
	}

	/* name and id share the same namespace */
	err = dom_element_get_attribute(n, corestring_dom_name, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		lwc_string *lwc_name;

		err = dom_string_intern(s, &lwc_name);

		dom_string_unref(s);

		if (err == DOM_NO_ERR) {
			/* name replaces existing id
			 * TODO: really? */
			if (box->id != NULL)
				lwc_string_unref(box->id);

			box->id = lwc_name;
		}
	}

	/* target frame [16.3] */
	err = dom_element_get_attribute(n, corestring_dom_target, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		if (dom_string_caseless_lwc_isequal(s,
				corestring_lwc__blank))
			box->target = "_blank";
		else if (dom_string_caseless_lwc_isequal(s,
				corestring_lwc__top))
			box->target = "_top";
		else if (dom_string_caseless_lwc_isequal(s,
				corestring_lwc__parent))
			box->target = "_parent";
		else if (dom_string_caseless_lwc_isequal(s,
				corestring_lwc__self))
			/* the default may have been overridden by a
			 * <base target=...>, so this is different to 0 */
			box->target = "_self";
		else {
			/* 6.16 says that frame names must begin with [a-zA-Z]
			 * This doesn't match reality, so just take anything */
			box->target = talloc_strdup(content->bctx,
					dom_string_data(s));
			if (!box->target) {
				dom_string_unref(s);
				return false;
			}
		}
		dom_string_unref(s);
	}

	return true;
}


/**
 * Document body special element handler [7.5.1].
 */
static bool
box_body(dom_node *n,
	 html_content *content,
	 struct box *box,
	 bool *convert_children)
{
	css_color color;

	css_computed_background_color(box->style, &color);
	if (nscss_color_is_transparent(color)) {
		content->background_colour = NS_TRANSPARENT;
		/* (the canvas is dark when the root element asks for that) */
		if (content->page == NULL && content->dark_canvas)
			content->background_colour = 0x121212;
	} else {
		content->background_colour = nscss_color_to_ns(color);
	}

	return true;
}


/**
 * special element handler for forced line break [9.3.2].
 */
static bool
box_br(dom_node *n,
       html_content *content,
       struct box *box,
       bool *convert_children)
{
	box->type = BOX_BR;
	return true;
}


/**
 * special element handler for Push button [17.5].
 */
static bool
box_button(dom_node *n,
	   html_content *content,
	   struct box *box,
	   bool *convert_children)
{
	struct form_control *gadget;

	gadget = html_forms_get_control_for_node(content->forms, n);
	if (!gadget)
		return false;

	gadget->html = content;
	box->gadget = gadget;
	box->flags |= IS_REPLACED;
	gadget->box = box;

	box->type = BOX_INLINE_BLOCK;

	/* display: flex / inline-flex: the contents (icon, label...) are
	 * laid out as flex items, as browsers do.  A flex button with an
	 * auto width shrink-wraps like any button, so it stays an inline
	 * flex box unless the page gives it a width. */
	if (box->style != NULL) {
		enum css_display_e d = ns_computed_display(box->style, false);
		css_fixed w;
		css_unit wu;
		if (d == CSS_DISPLAY_INLINE_FLEX ||
		    (d == CSS_DISPLAY_FLEX && css_computed_width(box->style,
				&w, &wu) == CSS_WIDTH_AUTO))
			box->type = BOX_INLINE_FLEX;
		else if (d == CSS_DISPLAY_FLEX)
			box->type = BOX_FLEX;
	}

	/* Just render the contents */

	return true;
}


/**
 * Canvas element
 */
static bool
box_canvas(dom_node *n,
	     html_content *content,
	     struct box *box,
	     bool *convert_children)
{
	/* If scripting is not enabled display the contents of canvas */
	if (!content->enable_scripting) {
		return true;
	}
	*convert_children = false;

	if (box->style && ns_computed_display(box->style,
			box_is_root(n)) == CSS_DISPLAY_NONE)
		return true;

	/* This is replaced content */
	box->flags |= IS_REPLACED | REPLACE_DIM;

	return true;
}


static char *imgsrc_attr(dom_node *n, const char *name);
static bool imgsrc_is_tag(dom_node *n, const char *tag);

static bool box_node_has(dom_node *n, const char *name)
{
	dom_string *k = NULL;
	bool has = false;

	if (dom_string_create((const uint8_t *) name, strlen(name), &k) !=
			DOM_NO_ERR)
		return false;
	if (dom_element_has_attribute(n, k, &has) != DOM_NO_ERR)
		has = false;
	dom_string_unref(k);
	return has;
}

/**
 * <video>: its poster, and a play button if a tap can play it
 *
 * The button is not for what a page plays by itself as decoration
 * (autoplay without controls), nor where only a script has the video
 * (blob: addresses).
 */
static bool
box_video(dom_node *n,
	  html_content *content,
	  struct box *box,
	  bool *convert_children)
{
	char *src, *poster;
	dom_string *s = NULL;
	nsurl *url = NULL;
	bool ok = true;

	/* what is inside is for browsers without <video> */
	*convert_children = false;

	if (box->style && ns_computed_display(box->style,
			box_is_root(n)) == CSS_DISPLAY_NONE)
		return true;

	box->flags |= IS_REPLACED | REPLACE_DIM;

	src = imgsrc_attr(n, "src");
	if (src == NULL) {
		dom_node *c = NULL, *next;
		dom_node_get_first_child(n, &c);
		while (c != NULL) {
			if (src == NULL && imgsrc_is_tag(c, "source"))
				src = imgsrc_attr(c, "src");
			next = NULL;
			dom_node_get_next_sibling(c, &next);
			dom_node_unref(c);
			c = next;
		}
	}
	if (src != NULL && content->enable_scripting &&
	    strncasecmp(src, "blob:", 5) != 0 &&
	    strncasecmp(src, "data:", 5) != 0) {
		if (box_node_has(n, "controls") || !box_node_has(n, "autoplay"))
			box->flags |= PLAY_BUTTON;
	}
	free(src);

	poster = imgsrc_attr(n, "poster");
	if (poster == NULL || nsoption_bool(foreground_images) == false) {
		free(poster);
		return true;
	}
	if (dom_string_create((const uint8_t *) poster, strlen(poster), &s) ==
			DOM_NO_ERR) {
		if (box_extract_link(content, s, content->base_url, &url) &&
		    url != NULL) {
			ok = html_fetch_object(content, url, box, image_types,
					false);
			nsurl_unref(url);
		}
		dom_string_unref(s);
	}
	free(poster);
	return ok;
}


/**
 * <audio controls>: a bar with a button, the time and how far it is
 */
static bool
box_audio(dom_node *n,
	  html_content *content,
	  struct box *box,
	  bool *convert_children)
{
	if (!content->enable_scripting)
		return true;	/* what is inside may have a link */
	*convert_children = false;
	if (box->style && ns_computed_display(box->style,
			box_is_root(n)) == CSS_DISPLAY_NONE)
		return true;
	box->flags |= IS_REPLACED | REPLACE_DIM;
	if (box_node_has(n, "controls"))
		box->flags |= PLAY_BUTTON;
	return true;
}


/**
 * Embedded object (not in any HTML specification:
 * see http://wp.netscape.com/assist/net_sites/new_html3_prop.html )
 */
static bool
box_embed(dom_node *n,
	  html_content *content,
	  struct box *box,
	  bool *convert_children)
{
	struct object_params *params;
	struct object_param *param;
	dom_namednodemap *attrs;
	unsigned long idx;
	uint32_t num_attrs;
	dom_string *src;
	dom_exception err;

	if (box->style && ns_computed_display(box->style,
			box_is_root(n)) == CSS_DISPLAY_NONE)
		return true;

	params = talloc(content->bctx, struct object_params);
	if (params == NULL)
		return false;

	talloc_set_destructor(params, box_object_talloc_destructor);

	params->data = NULL;
	params->type = NULL;
	params->codetype = NULL;
	params->codebase = NULL;
	params->classid = NULL;
	params->params = NULL;

	/* src is a URL */
	err = dom_element_get_attribute(n, corestring_dom_src, &src);
	if (err != DOM_NO_ERR || src == NULL)
		return true;
	if (box_extract_link(content, src, content->base_url,
			     &params->data) == false) {
		dom_string_unref(src);
		return false;
	}

	dom_string_unref(src);

	if (params->data == NULL)
		return true;

	/* Don't include ourself */
	if (nsurl_compare(content->base_url, params->data, NSURL_COMPLETE))
		return true;

	/* add attributes as parameters to linked list */
	err = dom_node_get_attributes(n, &attrs);
	if (err != DOM_NO_ERR)
		return false;

	err = dom_namednodemap_get_length(attrs, &num_attrs);
	if (err != DOM_NO_ERR) {
		dom_namednodemap_unref(attrs);
		return false;
	}

	for (idx = 0; idx < num_attrs; idx++) {
		dom_attr *attr;
		dom_string *name, *value;

		err = dom_namednodemap_item(attrs, idx, (void *) &attr);
		if (err != DOM_NO_ERR) {
			dom_namednodemap_unref(attrs);
			return false;
		}

		err = dom_attr_get_name(attr, &name);
		if (err != DOM_NO_ERR) {
			dom_node_unref(attr);
			dom_namednodemap_unref(attrs);
			return false;
		}

		if (dom_string_caseless_lwc_isequal(name, corestring_lwc_src)) {
			dom_node_unref(attr);
			dom_string_unref(name);
			continue;
		}

		err = dom_attr_get_value(attr, &value);
		if (err != DOM_NO_ERR) {
			dom_node_unref(attr);
			dom_string_unref(name);
			dom_namednodemap_unref(attrs);
			return false;
		}

		param = talloc(content->bctx, struct object_param);
		if (param == NULL) {
			dom_node_unref(attr);
			dom_string_unref(value);
			dom_string_unref(name);
			dom_namednodemap_unref(attrs);
			return false;
		}

		param->name = talloc_strdup(content->bctx, dom_string_data(name));
		param->value = talloc_strdup(content->bctx, dom_string_data(value));
		param->type = NULL;
		param->valuetype = talloc_strdup(content->bctx, "data");
		param->next = NULL;

		dom_string_unref(value);
		dom_string_unref(name);
		dom_node_unref(attr);

		if (param->name == NULL || param->value == NULL ||
				param->valuetype == NULL) {
			dom_namednodemap_unref(attrs);
			return false;
		}

		param->next = params->params;
		params->params = param;
	}

	dom_namednodemap_unref(attrs);

	box->object_params = params;

	/* start fetch */
	box->flags |= IS_REPLACED;
	return html_fetch_object(content, params->data, box, CONTENT_ANY, false);
}


/**
 * Window subdivision [16.2.1].
 */
static bool
box_frameset(dom_node *n,
	     html_content *content,
	     struct box *box,
	     bool *convert_children)
{
	bool ok;

	if (content->frameset) {
		NSLOG(netsurf, INFO, "Error: multiple framesets in document.");
		/* Don't convert children */
		if (convert_children)
			*convert_children = false;
		/* And ignore this spurious frameset */
		box->type = BOX_NONE;
		return true;
	}

	content->frameset = talloc_zero(content->bctx,
					struct content_html_frames);
	if (!content->frameset) {
		return false;
	}

	ok = box_create_frameset(content->frameset, n, content);
	if (ok) {
		box->type = BOX_NONE;
	}

	if (convert_children) {
		*convert_children = false;
	}
	return ok;
}


/**
 * Inline subwindow [16.5].
 */
static bool
box_iframe(dom_node *n,
	   html_content *content,
	   struct box *box,
	   bool *convert_children)
{
	nsurl *url;
	dom_string *s;
	dom_exception err;
	struct content_html_iframe *iframe;
	int i;

	if (box->style && ns_computed_display(box->style,
			box_is_root(n)) == CSS_DISPLAY_NONE)
		return true;

	/* visibility: hidden still loads the frame and runs its scripts (as
	 * every browser: widgets such as Cloudflare Turnstile start hidden
	 * and show the frame once it reports in); redraw skips drawing it */

	/* A frame has its place (300 by 150 unless the page says otherwise)
	 * also without an address, or with one that is not loaded: only the
	 * window in it is missing. */
	box->flags |= IFRAME | IS_REPLACED | REPLACE_DIM;
	if (convert_children)
		*convert_children = false;

	/* get frame URL */
	err = dom_element_get_attribute(n, corestring_dom_src, &s);
	if (err != DOM_NO_ERR || s == NULL)
		return true;
	if (dom_string_byte_length(s) == 0) {
		dom_string_unref(s);
		return true;
	}
	if (box_extract_link(content, s, content->base_url, &url) == false) {
		dom_string_unref(s);
		return false;
	}
	dom_string_unref(s);
	if (url == NULL)
		return true;

	/* src="javascript:..." (widget scripts write the frame's document
	 * themselves): the frame is about:blank, not a failed fetch */
	{
		lwc_string *scheme = nsurl_get_component(url, NSURL_SCHEME);
		bool is_js = false;
		if (scheme != NULL) {
			(void) lwc_string_caseless_isequal(scheme,
					corestring_lwc_javascript, &is_js);
			lwc_string_unref(scheme);
		}
		if (is_js) {
			nsurl *blank = NULL;
			nsurl_unref(url);
			if (nsurl_create("about:blank", &blank) != NSERROR_OK)
				return true;
			url = blank;
		}
	}

	/* don't include ourself */
	if (nsurl_compare(content->base_url, url, NSURL_COMPLETE)) {
		nsurl_unref(url);
		return true;
	}

	/* create a new iframe */
	iframe = talloc(content->bctx, struct content_html_iframe);
	if (iframe == NULL) {
		nsurl_unref(url);
		return false;
	}

	talloc_set_destructor(iframe, box_iframes_talloc_destructor);

	iframe->box = box;
	iframe->margin_width = 0;
	iframe->margin_height = 0;
	iframe->name = NULL;
	iframe->url = url;
	iframe->scrolling = BW_SCROLLING_AUTO;
	iframe->border = true;

	/* Add this iframe to the linked list of iframes */
	iframe->next = content->iframe;
	content->iframe = iframe;

	/* fill in specified values */
	err = dom_element_get_attribute(n, corestring_dom_name, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		iframe->name = talloc_strdup(content->bctx, dom_string_data(s));
		dom_string_unref(s);
	}

	err = dom_element_get_attribute(n, corestring_dom_frameborder, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		i = atoi(dom_string_data(s));
		iframe->border = (i != 0);
		dom_string_unref(s);
	}

	err = dom_element_get_attribute(n, corestring_dom_bordercolor, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		css_color color;

		if (nscss_parse_colour(dom_string_data(s), &color))
			iframe->border_colour = nscss_color_to_ns(color);

		dom_string_unref(s);
	}

	err = dom_element_get_attribute(n, corestring_dom_scrolling, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		if (dom_string_caseless_lwc_isequal(s,
				corestring_lwc_yes))
			iframe->scrolling = BW_SCROLLING_YES;
		else if (dom_string_caseless_lwc_isequal(s,
				corestring_lwc_no))
			iframe->scrolling = BW_SCROLLING_NO;
		dom_string_unref(s);
	}

	err = dom_element_get_attribute(n, corestring_dom_marginwidth, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		iframe->margin_width = atoi(dom_string_data(s));
		dom_string_unref(s);
	}

	err = dom_element_get_attribute(n, corestring_dom_marginheight, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		iframe->margin_height = atoi(dom_string_data(s));
		dom_string_unref(s);
	}

	return true;
}


#ifdef __webos__
/*
 * Responsive and lazy-loaded image source selection.
 *
 * Without JavaScript many sites never fill in src: the real image is in
 * srcset, a <picture> <source>, or a lazy-load data-* attribute.  Pick
 * the candidate best suited to the TouchPad's 1024px screen.
 */
#define IMGSRC_TARGET_W 800

static char *imgsrc_attr(dom_node *n, const char *name)
{
	dom_string *nm = NULL, *v = NULL;
	char *r = NULL;

	if (dom_string_create((const uint8_t *)name, strlen(name), &nm) !=
	    DOM_NO_ERR)
		return NULL;
	if (dom_element_get_attribute(n, nm, &v) == DOM_NO_ERR && v != NULL) {
		size_t l = dom_string_byte_length(v);
		const char *d = dom_string_data(v);
		while (l > 0 && ascii_is_space(*d)) { d++; l--; }
		while (l > 0 && ascii_is_space(d[l - 1])) l--;
		if (l > 0)
			r = strndup(d, l);
		dom_string_unref(v);
	}
	dom_string_unref(nm);
	return r;
}

static bool imgsrc_is_tag(dom_node *n, const char *tag)
{
	dom_string *name = NULL;
	bool r = false;
	dom_node_type t;

	if (dom_node_get_node_type(n, &t) != DOM_NO_ERR ||
	    t != DOM_ELEMENT_NODE)
		return false;
	if (dom_node_get_node_name(n, &name) == DOM_NO_ERR && name != NULL) {
		r = strcasecmp(dom_string_data(name), tag) == 0;
		dom_string_unref(name);
	}
	return r;
}

/* placeholder src values that lazy loaders swap out */
static bool imgsrc_placeholder(const char *src)
{
	if (src == NULL)
		return true;
	if (strncasecmp(src, "data:", 5) == 0)
		return true;
	if (strstr(src, "placeholder") || strstr(src, "blank.gif") ||
	    strstr(src, "spacer.gif") || strstr(src, "transparent.gif") ||
	    strstr(src, "lazy"))
		return true;
	return false;
}

/* choose one URL from a srcset; returns malloced string */
static char *imgsrc_pick(const char *srcset, int target_w)
{
	const char *p = srcset;
	char *best = NULL;
	double best_v = 0;
	bool best_w = false, best_ok = false;

	while (*p) {
		const char *us, *ue, *ds, *de;
		double v = 0;
		bool is_w = false, ok;

		while (*p && (ascii_is_space(*p) || *p == ',')) p++;
		if (!*p) break;
		us = p;
		while (*p && !ascii_is_space(*p)) p++;
		ue = p;
		/* a URL may itself end with a comma if no descriptor */
		if (ue > us && ue[-1] == ',') ue--;
		while (*p && ascii_is_space(*p)) p++;
		ds = p;
		while (*p && *p != ',') p++;
		de = p;
		if (de > ds) {
			char d[32];
			size_t l = de - ds;
			if (l >= sizeof(d)) l = sizeof(d) - 1;
			memcpy(d, ds, l); d[l] = 0;
			v = strtod(d, NULL);
			is_w = strchr(d, 'w') != NULL;
		}
		if (v <= 0) v = 1;   /* no descriptor = 1x */

		/* prefer: smallest candidate >= target; else the largest */
		if (is_w)
			ok = v >= target_w;
		else
			ok = v >= 1;
		if (best == NULL ||
		    (ok && (!best_ok || v < best_v)) ||
		    (!ok && !best_ok && v > best_v)) {
			free(best);
			best = strndup(us, ue - us);
			best_v = v; best_w = is_w; best_ok = ok;
		}
	}
	(void)best_w;
	return best;
}

static bool imgsrc_type_ok(const char *type)
{
	static const char *ok[] = { "image/webp", "image/jpeg", "image/jpg",
		"image/png", "image/gif", "image/svg+xml", "image/bmp",
		"image/x-icon", NULL };
	int i;
	if (type == NULL)
		return true;
	for (i = 0; ok[i]; i++)
		if (strcasecmp(type, ok[i]) == 0)
			return true;
	return false;
}

/**
 * Work out the URL to fetch for an img element.
 * \return malloced URL string or NULL
 */
char *html_image_source(dom_node *img)
{
	char *src = imgsrc_attr(img, "src");
	char *set, *r = NULL, *w;
	int target = IMGSRC_TARGET_W;
	dom_node *parent = NULL;

	w = imgsrc_attr(img, "width");
	if (w != NULL) {
		int iw = atoi(w);
		if (iw > 0 && strchr(w, '%') == NULL)
			target = iw > 1024 ? 1024 : iw;
		free(w);
	}

	/* <picture><source srcset media type> ... <img></picture> */
	if (dom_node_get_parent_node(img, &parent) == DOM_NO_ERR &&
	    parent != NULL) {
		if (imgsrc_is_tag(parent, "picture")) {
			dom_node *c = NULL, *next;
			dom_node_get_first_child(parent, &c);
			while (c != NULL && r == NULL) {
				if (c == img) {
					dom_node_unref(c);
					c = NULL;
					break;
				}
				if (imgsrc_is_tag(c, "source")) {
					char *t = imgsrc_attr(c, "type");
					char *m = imgsrc_attr(c, "media");
					if (imgsrc_type_ok(t) &&
					    (m == NULL || html_media_matches(img, m))) {
						set = imgsrc_attr(c, "data-srcset");
						if (set == NULL)
							set = imgsrc_attr(c, "srcset");
						if (set != NULL)
							r = imgsrc_pick(set, target);
						free(set);
					}
					free(t); free(m);
				}
				next = NULL;
				dom_node_get_next_sibling(c, &next);
				dom_node_unref(c);
				c = next;
			}
			if (c != NULL)
				dom_node_unref(c);
		}
		dom_node_unref(parent);
	}

	if (r == NULL) {
		set = imgsrc_attr(img, "data-srcset");
		if (set == NULL)
			set = imgsrc_attr(img, "data-lazy-srcset");
		if (set == NULL)
			set = imgsrc_attr(img, "srcset");
		if (set != NULL)
			r = imgsrc_pick(set, target);
		free(set);
		if (r != NULL && strncasecmp(r, "data:", 5) == 0) {
			free(r);
			r = NULL;
		}
	}

	if (r == NULL && imgsrc_placeholder(src)) {
		static const char *lazy[] = { "data-src", "data-lazy-src",
			"data-original", "data-lazy", "data-url",
			"data-hi-res-src", "data-default-src", NULL };
		int i;
		for (i = 0; lazy[i] && r == NULL; i++)
			r = imgsrc_attr(img, lazy[i]);
	}

	if (r == NULL)
		r = src;
	else
		free(src);
	return r;
}
#endif


/**
 * Embedded image [13.2].
 */
static bool
box_image(dom_node *n,
	  html_content *content,
	  struct box *box,
	  bool *convert_children)
{
	bool ok;
	dom_string *s;
	dom_exception err;
	nsurl *url;
	enum css_width_e wtype;
	enum css_height_e htype;
	css_fixed value = 0;
	css_unit wunit = CSS_UNIT_PX;
	css_unit hunit = CSS_UNIT_PX;

	if (box->style && ns_computed_display(box->style,
			box_is_root(n)) == CSS_DISPLAY_NONE)
		return true;

	/* handle alt text */
	err = dom_element_get_attribute(n, corestring_dom_alt, &s);
	if (err == DOM_NO_ERR && s != NULL) {
		char *alt = squash_whitespace(dom_string_data(s));
		dom_string_unref(s);
		if (alt == NULL)
			return false;
		box->text = talloc_strdup(content->bctx, alt);
		free(alt);
		if (box->text == NULL)
			return false;
		box->length = strlen(box->text);
	}

	if (nsoption_bool(foreground_images) == false) {
		return true;
	}

	/* imagemap associated with this image */
	if (!box_get_attribute(n, "usemap", content->bctx, &box->usemap))
		return false;
	if (box->usemap && box->usemap[0] == '#')
		box->usemap++;

	/* get image URL */
#ifdef __webos__
	{
		char *isrc = html_image_source(n);
		if (isrc == NULL)
			return true;
		err = dom_string_create((const uint8_t *)isrc, strlen(isrc), &s);
		free(isrc);
		if (err != DOM_NO_ERR)
			return false;
	}
#else
	err = dom_element_get_attribute(n, corestring_dom_src, &s);
	if (err != DOM_NO_ERR || s == NULL)
		return true;
#endif

	if (box_extract_link(content, s, content->base_url, &url) == false) {
		dom_string_unref(s);
		return false;
	}

	dom_string_unref(s);

	if (url == NULL)
		return true;

	/* start fetch */
	box->flags |= IS_REPLACED;
	ok = html_fetch_object(content, url, box, image_types, false);
	nsurl_unref(url);

	wtype = css_computed_width(box->style, &value, &wunit);
	htype = css_computed_height(box->style, &value, &hunit);

	if (wtype == CSS_WIDTH_SET &&
	    wunit != CSS_UNIT_PCT &&
	    htype == CSS_HEIGHT_SET &&
	    hunit != CSS_UNIT_PCT) {
		/* We know the dimensions the image will be shown at
		 * before it's fetched. */
		box->flags |= REPLACE_DIM;
	}

	return ok;
}



/**
 * Inline <svg> [SVG in HTML].
 *
 * The subtree is serialised to an SVG document and shown as an image
 * (libsvgtiny), the same as <img src="data:image/svg+xml,...">.  Equal
 * icons give equal URLs, so the image cache shares them.  libsvgtiny has
 * no currentColor or <use>: currentColor becomes the element's colour and
 * <use href="#id"> is replaced by a copy of what it points at.
 */
#define SVG_MAX_SOURCE (192 * 1024)
#define SVG_MAX_DEPTH 64
#define SVG_MAX_USE 6

struct svgbuf {
	char *d;
	size_t len, cap;
	bool fail;
	char colour[10];
	int uses;
	html_content *c;
	const css_computed_style *root_style;
	const css_computed_style *cur;	/* style of the element written */
	float vw, vh;			/* the outer <svg>'s viewport */
};

static void svgbuf_add(struct svgbuf *b, const char *s, size_t n)
{
	if (b->fail)
		return;
	if (b->len + n + 1 > b->cap) {
		size_t cap = b->cap ? b->cap * 2 : 1024;
		char *d;
		while (cap < b->len + n + 1)
			cap *= 2;
		if (cap > SVG_MAX_SOURCE) {
			b->fail = true;
			return;
		}
		d = realloc(b->d, cap);
		if (d == NULL) {
			b->fail = true;
			return;
		}
		b->d = d;
		b->cap = cap;
	}
	memcpy(b->d + b->len, s, n);
	b->len += n;
	b->d[b->len] = '\0';
}

static void svgbuf_str(struct svgbuf *b, const char *s)
{
	svgbuf_add(b, s, strlen(s));
}

struct svg_var_find {
	const char *name;
	size_t nlen;
	char val[64];
	bool found;
};

static void svg_var_cb(void *pw, const char *name, size_t nlen,
		const char *value, size_t vlen)
{
	struct svg_var_find *f = pw;
	if (f->found || nlen != f->nlen || memcmp(name, f->name, nlen) != 0)
		return;
	while (vlen > 0 && (*value == ' ' || *value == '\t')) {
		value++;
		vlen--;
	}
	while (vlen > 0 && (value[vlen - 1] == ' ' || value[vlen - 1] == '\t'))
		vlen--;
	if (vlen >= sizeof f->val)
		return;
	memcpy(f->val, value, vlen);
	f->val[vlen] = '\0';
	f->found = true;
}

/**
 * var(--name[, fallback]) in an attribute (fill="var(--x)", which
 * browsers resolve): its value from the element's custom properties.
 * Returns the length of the var() text at s, 0 if s is none.
 */
static size_t svg_var(struct svgbuf *b, const char *s, size_t n,
		char *out, size_t outlen, int depth)
{
	struct svg_var_find f;
	size_t i, open = 1, nend, fb = 0;

	if (n < 6 || strncmp(s, "var(", 4) != 0)
		return 0;
	for (i = 4; i < n && open > 0; i++) {
		if (s[i] == '(')
			open++;
		else if (s[i] == ')')
			open--;
		else if (s[i] == ',' && open == 1 && fb == 0)
			fb = i;
	}
	if (open != 0)
		return 0;
	/* i: just past the closing bracket */
	f.name = s + 4;
	while (f.name < s + i && *f.name == ' ')
		f.name++;
	nend = (fb != 0 ? fb : i - 1);
	while (nend > (size_t) (f.name - s) && s[nend - 1] == ' ')
		nend--;
	f.nlen = nend - (f.name - s);
	f.found = false;
	out[0] = '\0';
	if (b->cur != NULL && f.nlen > 2)
		css_computed_custom_properties(b->cur, svg_var_cb, &f);
	if (f.found) {
		if (depth < 4 && svg_var(b, f.val, strlen(f.val), out, outlen,
				depth + 1) == strlen(f.val))
			return i;
		snprintf(out, outlen, "%s", f.val);
	} else if (fb != 0) {
		const char *v = s + fb + 1;
		size_t vl = i - 1 - (fb + 1);
		while (vl > 0 && *v == ' ') {
			v++;
			vl--;
		}
		if (depth < 4 && svg_var(b, v, vl, out, outlen, depth + 1) == vl)
			return i;
		snprintf(out, outlen, "%.*s", (int) vl, v);
	}
	/* unresolved: an empty value, as a browser would make it invalid */
	return i;
}

/* XML-escape s; in attribute values, currentColor becomes the colour */
static void svgbuf_esc(struct svgbuf *b, const char *s, size_t n, bool attr)
{
	size_t i, st = 0;
	char vbuf[64];

	for (i = 0; i < n; i++) {
		const char *r = NULL;
		size_t skip = 1;
		switch (s[i]) {
		case '&': r = "&amp;"; break;
		case '<': r = "&lt;"; break;
		case '>': r = "&gt;"; break;
		case '"': r = attr ? "&quot;" : NULL; break;
		case 'v':
			if (attr && (skip = svg_var(b, s + i, n - i, vbuf,
					sizeof vbuf, 0)) > 0) {
				if (strncasecmp(vbuf, "currentcolor", 12) == 0)
					r = b->colour;
				else if (strpbrk(vbuf, "\"<>&") != NULL)
					r = "";
				else
					r = vbuf;
			} else {
				skip = 1;
			}
			break;
		case 'c': case 'C':
			if (attr && n - i >= 12 &&
			    strncasecmp(s + i, "currentcolor", 12) == 0) {
				r = b->colour;
				skip = 12;
			}
			break;
		default: break;
		}
		if (r != NULL) {
			svgbuf_add(b, s + st, i - st);
			svgbuf_str(b, r);
			st = i + skip;
			i += skip - 1;
		}
	}
	svgbuf_add(b, s + st, n - st);
}

static bool svg_name_is(dom_string *n, const char *want)
{
	return n != NULL && strcmp(dom_string_data(n), want) == 0;
}

static dom_string *svg_attr(dom_node *n, const char *name)
{
	dom_string *k, *v = NULL;
	if (dom_string_create((const uint8_t *) name, strlen(name), &k) !=
			DOM_NO_ERR)
		return NULL;
	if (dom_element_get_attribute(n, k, &v) != DOM_NO_ERR)
		v = NULL;
	dom_string_unref(k);
	return v;
}

/* a length attribute in user units (a plain number or px), else 0 */
static float svg_len(dom_string *v)
{
	char *end;
	float f;
	if (v == NULL)
		return 0;
	f = strtof(dom_string_data(v), &end);
	while (*end == ' ')
		end++;
	if (f <= 0 || !(*end == '\0' || strcmp(end, "px") == 0))
		return 0;
	return f;
}

/* a length attribute that may be a percentage of ref, else 0 */
static float svg_pct_len(dom_string *v, float ref)
{
	char *end;
	float f;
	if (v == NULL)
		return 0;
	f = strtof(dom_string_data(v), &end);
	if (f > 0 && *end == '%')
		return ref > 0 ? f * ref / 100 : 0;
	return svg_len(v);
}

static bool svg_viewbox(dom_node *n, float vb[4])
{
	dom_string *v = svg_attr(n, "viewBox");
	const char *p;
	char *end;
	int i;
	if (v == NULL)
		return false;
	p = dom_string_data(v);
	for (i = 0; i < 4; i++) {
		while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\n')
			p++;
		vb[i] = strtof(p, &end);
		if (end == p)
			break;
		p = end;
	}
	dom_string_unref(v);
	return i == 4 && vb[2] > 0 && vb[3] > 0;
}

static void svg_serialise(struct svgbuf *b, dom_node *n, int depth,
		bool root, float rw, float rh, const css_computed_style *pst,
		const css_computed_style *own);

static void svg_children(struct svgbuf *b, dom_node *n, int depth,
		const css_computed_style *pst)
{
	dom_node *c = NULL, *next;
	if (dom_node_get_first_child(n, &c) != DOM_NO_ERR)
		return;
	while (c != NULL && !b->fail) {
		svg_serialise(b, c, depth + 1, false, 0, 0, pst, NULL);
		if (dom_node_get_next_sibling(c, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(c);
		c = next;
	}
	if (c != NULL)
		dom_node_unref(c);
}

/* the attributes of n, except those in skip (NULL-terminated) */
static void svg_attrs(struct svgbuf *b, dom_node *n, const char **skip)
{
	dom_namednodemap *m = NULL;
	dom_ulong len = 0, i;

	if (dom_node_get_attributes(n, &m) != DOM_NO_ERR || m == NULL)
		return;
	dom_namednodemap_get_length(m, &len);
	for (i = 0; i < len && !b->fail; i++) {
		dom_node *a = NULL;
		dom_string *k = NULL, *v = NULL;
		const char **sk;
		bool drop = false;

		if (dom_namednodemap_item(m, i, &a) != DOM_NO_ERR || a == NULL)
			continue;
		dom_attr_get_name((dom_attr *) a, &k);
		dom_attr_get_value((dom_attr *) a, &v);
		if (k == NULL || v == NULL ||
		    strncmp(dom_string_data(k), "xmlns", 5) == 0 ||
		    strncasecmp(dom_string_data(k), "on", 2) == 0)
			drop = true;
		for (sk = skip; !drop && sk && *sk; sk++)
			if (strcmp(dom_string_data(k), *sk) == 0)
				drop = true;
		if (!drop) {
			svgbuf_str(b, " ");
			svgbuf_add(b, dom_string_data(k), dom_string_length(k));
			svgbuf_str(b, "=\"");
			svgbuf_esc(b, dom_string_data(v), dom_string_length(v),
					true);
			svgbuf_str(b, "\"");
		}
		if (k) dom_string_unref(k);
		if (v) dom_string_unref(v);
		dom_node_unref(a);
	}
	dom_namednodemap_unref(m);
}

static void svg_hex(char out[10], css_color col)
{
	/* (with its alpha when it has one) */
	if ((col >> 24) == 0xff)
		snprintf(out, 10, "#%06x", (unsigned) (col & 0xffffff));
	else
		snprintf(out, 10, "#%06x%02x", (unsigned) (col & 0xffffff),
				(unsigned) (col >> 24));
}

static bool svg_has_attr(dom_node *n, const char *name)
{
	dom_string *v = svg_attr(n, name);
	if (v == NULL)
		return false;
	dom_string_unref(v);
	return true;
}

/* CSS fill / stroke for an element of the <svg>: written as attributes
 * where a rule sets them (CSS beats presentation attributes), or on the
 * root where it inherits a value from the page and has no attribute */
static int svg_paint(struct svgbuf *b, dom_node *n,
		const css_computed_style *st, const css_computed_style *pst,
		bool root, const char **skip, int nskip)
{
	static const char *names[2] = { "fill", "stroke" };
	int k;

	for (k = 0; k < 2; k++) {
		css_color col = 0, pcol = 0;
		uint8_t t, pt = 0;
		bool differs;
		char v[10];
		const char *val;

		t = k == 0 ? css_computed_fill(st, &col) :
				css_computed_stroke(st, &col);
		if (t == CSS_FILL_INHERIT || (t == CSS_FILL_COLOR && col == 0))
			continue;	/* never set */
		if (pst != NULL)
			pt = k == 0 ? css_computed_fill(pst, &pcol) :
					css_computed_stroke(pst, &pcol);
		differs = pst == NULL || t != pt ||
				(t == CSS_FILL_COLOR && col != pcol);
		if (!differs && !(root && !svg_has_attr(n, names[k])))
			continue;
		if (t == CSS_FILL_NONE) {
			val = "none";
		} else if (t == CSS_FILL_CURRENT_COLOR) {
			css_color cc = 0;
			css_computed_color(st, &cc);
			svg_hex(v, cc);
			val = v;
		} else {
			svg_hex(v, col);
			val = v;
		}
		svgbuf_str(b, " ");
		svgbuf_str(b, names[k]);
		svgbuf_str(b, "=\"");
		svgbuf_str(b, val);
		svgbuf_str(b, "\"");
		skip[nskip++] = names[k];
	}
	skip[nskip] = NULL;
	return nskip;
}

/* <use href="#id" x y width height> -> <g transform> + a copy */
static void svg_use(struct svgbuf *b, dom_node *n, int depth,
		const css_computed_style *pst)
{
	static const char *skip[] = { "href", "xlink:href", "x", "y",
		"width", "height", "transform", NULL };
	dom_string *href = svg_attr(n, "href"), *id = NULL, *t;
	dom_document *doc = NULL;
	dom_element *ref = NULL;
	dom_string *rname = NULL;
	char tr[128];
	float x = 0, y = 0;

	if (href == NULL)
		href = svg_attr(n, "xlink:href");
	if (href == NULL) {
		dom_string *k;
		if (dom_string_create((const uint8_t *) "href", 4, &k) ==
				DOM_NO_ERR) {
			if (dom_element_get_attribute_ns(n,
					dom_namespaces[DOM_NAMESPACE_XLINK],
					k, &href) != DOM_NO_ERR)
				href = NULL;
			dom_string_unref(k);
		}
	}
	if (href == NULL || dom_string_data(href)[0] != '#' ||
	    b->uses >= SVG_MAX_USE * 64) {
		if (href) dom_string_unref(href);
		return;
	}
	b->uses++;
	if (dom_string_create((const uint8_t *) dom_string_data(href) + 1,
			dom_string_length(href) - 1, &id) == DOM_NO_ERR &&
	    dom_node_get_owner_document(n, &doc) == DOM_NO_ERR && doc) {
		dom_document_get_element_by_id(doc, id, &ref);
	}
	dom_string_unref(href);
	if (id) dom_string_unref(id);
	if (doc) dom_node_unref(doc);
	if (ref == NULL)
		return;

	if ((t = svg_attr(n, "x")) != NULL) {
		x = strtof(dom_string_data(t), NULL); dom_string_unref(t);
	}
	if ((t = svg_attr(n, "y")) != NULL) {
		y = strtof(dom_string_data(t), NULL); dom_string_unref(t);
	}
	svgbuf_str(b, "<g");
	svg_attrs(b, n, skip);
	snprintf(tr, sizeof tr, " transform=\"translate(%g %g)", x, y);
	svgbuf_str(b, tr);
	if ((t = svg_attr(n, "transform")) != NULL) {
		svgbuf_str(b, " ");
		svgbuf_esc(b, dom_string_data(t), dom_string_length(t), true);
		dom_string_unref(t);
	}
	dom_node_get_local_name(ref, &rname);
	if (svg_name_is(rname, "symbol") || svg_name_is(rname, "svg")) {
		/* a symbol's viewBox is mapped onto the use's size */
		float vb[4], w = 0, h = 0;
		if (svg_viewbox((dom_node *) ref, vb)) {
			/* the use's size defaults to 100%: the viewport
			 * (SVG 2, 5.6.2); the viewBox is fitted into it
			 * keeping its aspect, centred (preserveAspectRatio
			 * xMidYMid meet) unless the symbol says "none" */
			float sx, sy;
			bool none = false;
			if ((t = svg_attr(n, "width")) != NULL) {
				w = svg_pct_len(t, b->vw); dom_string_unref(t);
			}
			if ((t = svg_attr(n, "height")) != NULL) {
				h = svg_pct_len(t, b->vh); dom_string_unref(t);
			}
			if (w <= 0) w = b->vw > 0 ? b->vw : vb[2];
			if (h <= 0) h = b->vh > 0 ? b->vh : vb[3];
			if ((t = svg_attr((dom_node *) ref,
					"preserveAspectRatio")) != NULL) {
				none = strncmp(dom_string_data(t), "none",
						4) == 0;
				dom_string_unref(t);
			}
			sx = w / vb[2];
			sy = h / vb[3];
			if (!none) {
				float sc = sx < sy ? sx : sy;
				snprintf(tr, sizeof tr,
					" translate(%g %g)",
					(w - vb[2] * sc) / 2,
					(h - vb[3] * sc) / 2);
				svgbuf_str(b, tr);
				sx = sy = sc;
			}
			snprintf(tr, sizeof tr,
				" scale(%g %g) translate(%g %g)",
				sx, sy, -vb[0], -vb[1]);
			svgbuf_str(b, tr);
		}
		svgbuf_str(b, "\">");
		svg_children(b, (dom_node *) ref, depth + SVG_MAX_DEPTH / 8, pst);
	} else {
		svgbuf_str(b, "\">");
		svg_serialise(b, (dom_node *) ref, depth + SVG_MAX_DEPTH / 8,
				false, 0, 0, pst, NULL);
	}
	svgbuf_str(b, "</g>");
	if (rname) dom_string_unref(rname);
	dom_node_unref(ref);
}

static void svg_serialise(struct svgbuf *b, dom_node *n, int depth,
		bool root, float rw, float rh, const css_computed_style *pst,
		const css_computed_style *own)
{
	dom_node_type type;
	dom_string *name = NULL;

	if (b->fail || depth > SVG_MAX_DEPTH)
		return;
	if (dom_node_get_node_type(n, &type) != DOM_NO_ERR)
		return;
	if (type == DOM_TEXT_NODE || type == DOM_CDATA_SECTION_NODE) {
		dom_string *t = NULL;
		if (dom_characterdata_get_data(n, &t) == DOM_NO_ERR && t) {
			svgbuf_esc(b, dom_string_data(t), dom_string_length(t),
					false);
			dom_string_unref(t);
		}
		return;
	}
	if (type != DOM_ELEMENT_NODE)
		return;
	if (dom_node_get_local_name(n, &name) != DOM_NO_ERR || name == NULL)
		return;
	if (svg_name_is(name, "use")) {
		svg_use(b, n, depth, pst);
	} else if (!svg_name_is(name, "script") &&
		   !svg_name_is(name, "foreignObject") &&
		   !svg_name_is(name, "title") &&
		   !svg_name_is(name, "desc")) {
		const char *skip[8];
		int nskip = 0;
		css_select_results *res = NULL;
		const css_computed_style *st = own;
		char saved[10];

		if (st == NULL && b->c != NULL && pst != NULL) {
			/* <use> copies select a node again: drop its old
			 * selection data first (libcss sets it once) */
			nscss_node_data_restore(n, NULL);
			res = box_get_style(b->c, pst, b->root_style, n);
			if (res != NULL)
				st = res->styles[CSS_PSEUDO_ELEMENT_NONE];
		}
		memcpy(saved, b->colour, sizeof saved);
		if (st != NULL) {
			css_color cc = 0;
			css_computed_color(st, &cc);
			svg_hex(b->colour, cc);
		}
		if (root) {
			skip[nskip++] = "width";
			skip[nskip++] = "height";
		}
		skip[nskip] = NULL;
		svgbuf_str(b, "<");
		svgbuf_add(b, dom_string_data(name), dom_string_length(name));
		if (root) {
			char wh[160];
			svgbuf_str(b, " xmlns=\"http://www.w3.org/2000/svg\""
				" xmlns:xlink=\"http://www.w3.org/1999/xlink\"");
			if (rw > 0) {
				snprintf(wh, sizeof wh,
					" width=\"%g\" height=\"%g\"",
					rw, rh);
				svgbuf_str(b, wh);
			}
		}
		if (st != NULL)
			nskip = svg_paint(b, n, st, pst, root, skip, nskip);
		{
			const css_computed_style *oc = b->cur;
			b->cur = st != NULL ? st : pst;
			svg_attrs(b, n, skip);
			b->cur = oc;
		}
		svgbuf_str(b, ">");
		svg_children(b, n, depth, st != NULL ? st : pst);
		svgbuf_str(b, "</");
		svgbuf_add(b, dom_string_data(name), dom_string_length(name));
		svgbuf_str(b, ">");
		memcpy(b->colour, saved, sizeof saved);
		if (res != NULL)
			css_select_results_destroy(res);
	}
	dom_string_unref(name);
}

/* the computed style of an element's parent, if it has a box yet */
static const css_computed_style *svg_parent_style(dom_node *n)
{
	const css_computed_style *pst = NULL;
	dom_node *par = NULL;
	struct box *pb = NULL;
	if (html_flat_parent(n, &par) == DOM_NO_ERR && par != NULL) {
		if (dom_node_get_user_data(par,
				corestring_dom___ns_key_box_node_data,
				(void *) &pb) == DOM_NO_ERR && pb != NULL &&
		    pb->node == par)
			pst = pb->style;
		dom_node_unref(par);
	}
	return pst;
}

static bool
box_svg(dom_node *n,
	html_content *content,
	struct box *box,
	bool *convert_children)
{
	struct svgbuf b;
	css_color col = 0xff000000;
	float vb[4], w, h;
	bool hasvb, ratio_only = false;
	dom_string *t;
	uint8_t *enc = NULL;
	size_t enclen = 0;
	char *src;
	nsurl *url = NULL;
	bool ok = true;
	enum css_width_e wtype;
	enum css_height_e htype;
	css_fixed value = 0;
	css_unit wunit = CSS_UNIT_PX, hunit = CSS_UNIT_PX;

	/* the subtree is the image: never boxes for <path> and the like */
	*convert_children = false;

	if (box->style == NULL || ns_computed_display(box->style,
			box_is_root(n)) == CSS_DISPLAY_NONE)
		return true;
	if (nsoption_bool(foreground_images) == false)
		return true;

	memset(&b, 0, sizeof b);
	css_computed_color(box->style, &col);
	svg_hex(b.colour, col);

	/* intrinsic size: the CSS size in px (CSS beats the presentation
	 * attributes), then the width/height attributes, then the viewBox,
	 * then 300x150 */
	w = h = 0;
	wtype = css_computed_width(box->style, &value, &wunit);
	if (wtype == CSS_WIDTH_SET && wunit != CSS_UNIT_PCT)
		w = FIXTOFLT(css_unit_len2css_px(box->style,
				&content->unit_len_ctx, value, wunit));
	htype = css_computed_height(box->style, &value, &hunit);
	if (htype == CSS_HEIGHT_SET && hunit != CSS_UNIT_PCT)
		h = FIXTOFLT(css_unit_len2css_px(box->style,
				&content->unit_len_ctx, value, hunit));
	{
		/* a percentage of a parent with a fixed size in px: an
		 * icon box with an <svg width="100%" height="100%"> */
		float pw = 0, ph = 0;
		const css_computed_style *ps = svg_parent_style(n);
		if (ps != NULL) {
			css_fixed pv = 0;
			css_unit pu = CSS_UNIT_PX;
			if (css_computed_width(ps, &pv, &pu) ==
					CSS_WIDTH_SET && pu != CSS_UNIT_PCT)
				pw = FIXTOFLT(css_unit_len2css_px(ps,
						&content->unit_len_ctx, pv, pu));
			if (css_computed_height(ps, &pv, &pu) ==
					CSS_HEIGHT_SET && pu != CSS_UNIT_PCT)
				ph = FIXTOFLT(css_unit_len2css_px(ps,
						&content->unit_len_ctx, pv, pu));
		}
		if (w <= 0 && wtype == CSS_WIDTH_SET &&
		    wunit == CSS_UNIT_PCT)
			w = 0;
		if (w <= 0) {
			t = svg_attr(n, "width");
			w = svg_pct_len(t, pw);
			if (t) dom_string_unref(t);
		}
		if (h <= 0) {
			t = svg_attr(n, "height");
			h = svg_pct_len(t, ph);
			if (t) dom_string_unref(t);
		}
	}
	hasvb = svg_viewbox(n, vb);
	if (w <= 0 && h <= 0 && hasvb) {
		/* only a ratio: as wide as there is room */
		ratio_only = true;
		w = vb[2];
		h = vb[3];
	}
	if (w > 0 && h <= 0)
		h = hasvb ? w * vb[3] / vb[2] : 150;
	if (h > 0 && w <= 0)
		w = hasvb ? h * vb[2] / vb[3] : 300;
	if (w <= 0) w = 300;
	if (h <= 0) h = 150;

	b.c = content;
	b.root_style = box->style;
	/* what percentages and a <use> without a size refer to: in the units
	 * of the viewBox, if there is one */
	b.vw = hasvb ? vb[2] : w;
	b.vh = hasvb ? vb[3] : h;
	{
		/* the page's style around the <svg>: its parent's box */
		const css_computed_style *pst = NULL;
		dom_node *par = NULL;
		struct box *pb = NULL;
		if (html_flat_parent(n, &par) == DOM_NO_ERR &&
		    par != NULL) {
			if (dom_node_get_user_data(par,
				corestring_dom___ns_key_box_node_data,
				(void *) &pb) == DOM_NO_ERR && pb != NULL &&
			    pb->node == par)
				pst = pb->style;
			dom_node_unref(par);
		}
		svg_serialise(&b, n, 0, true, ratio_only ? 0 : w, h, pst,
				box->style);
	}
	if (b.fail || b.d == NULL) {
		free(b.d);
		return true;
	}

	if (nsu_base64_encode_alloc((const uint8_t *) b.d, b.len,
			&enc, &enclen) != NSUERROR_OK) {
		free(b.d);
		return true;
	}
	free(b.d);
	src = malloc(enclen + 32);
	if (src == NULL) {
		free(enc);
		return false;
	}
	memcpy(src, "data:image/svg+xml;base64,", 26);
	memcpy(src + 26, enc, enclen);
	src[26 + enclen] = '\0';
	free(enc);

	if (nsurl_create(src, &url) != NSERROR_OK)
		url = NULL;
	free(src);
	if (url == NULL)
		return true;

	box->flags |= IS_REPLACED;
	ok = html_fetch_object(content, url, box, image_types, false);
	nsurl_unref(url);

	wtype = css_computed_width(box->style, &value, &wunit);
	htype = css_computed_height(box->style, &value, &hunit);
	if (wtype == CSS_WIDTH_SET && wunit != CSS_UNIT_PCT &&
	    htype == CSS_HEIGHT_SET && hunit != CSS_UNIT_PCT)
		box->flags |= REPLACE_DIM;

	return ok;
}

/**
 * Form control [17.4].
 */
static bool
box_input(dom_node *n,
	  html_content *content,
	  struct box *box,
	  bool *convert_children)
{
	struct form_control *gadget;
	dom_string *type = NULL;
	dom_exception err;
	nsurl *url;
	nserror error;

	gadget = html_forms_get_control_for_node(content->forms, n);
	if (gadget == NULL) {
		return false;
	}

	box->gadget = gadget;
	box->flags |= IS_REPLACED;
	gadget->box = box;
	gadget->html = content;

	/* get entry type */
	err = dom_element_get_attribute(n, corestring_dom_type, &type);
	if ((err != DOM_NO_ERR) || (type == NULL)) {
		/* no type so "text" is assumed */
		if (box_input_text(content, box, n) == false) {
			return false;
		}
		*convert_children = false;
		return true;
	}

	if (dom_string_caseless_lwc_isequal(type, corestring_lwc_password)) {
		if (box_input_text(content, box, n) == false)
			goto no_memory;

	} else if (dom_string_caseless_lwc_isequal(type, corestring_lwc_file)) {
		box->type = BOX_INLINE_BLOCK;

	} else if (dom_string_caseless_lwc_isequal(type,
			corestring_lwc_hidden)) {
		/* no box for hidden inputs */
		box->type = BOX_NONE;

	} else if ((dom_string_caseless_lwc_isequal(type,
				corestring_lwc_checkbox) ||
			dom_string_caseless_lwc_isequal(type,
				corestring_lwc_radio))) {

	} else if (dom_string_caseless_lwc_isequal(type,
				corestring_lwc_submit) ||
			dom_string_caseless_lwc_isequal(type,
				corestring_lwc_reset) ||
			dom_string_caseless_lwc_isequal(type,
				corestring_lwc_button)) {
		struct box *inline_container, *inline_box;

		if (box_button(n, content, box, 0) == false)
			goto no_memory;

		inline_container = box_create(NULL, 0, false, 0, 0, 0, 0,
				content->bctx);
		if (inline_container == NULL)
			goto no_memory;

		inline_container->type = BOX_INLINE_CONTAINER;

		inline_box = box_create(NULL, box->style, false, 0, 0,
				box->title, 0, content->bctx);
		if (inline_box == NULL)
			goto no_memory;

		inline_box->type = BOX_TEXT;

		if (box->gadget->value != NULL)
			inline_box->text = talloc_strdup(content->bctx,
					box->gadget->value);
		else if (box->gadget->type == GADGET_SUBMIT)
			inline_box->text = talloc_strdup(content->bctx,
					messages_get("Form_Submit"));
		else if (box->gadget->type == GADGET_RESET)
			inline_box->text = talloc_strdup(content->bctx,
					messages_get("Form_Reset"));
		else
			inline_box->text = talloc_strdup(content->bctx,
							 "Button");

		if (inline_box->text == NULL)
			goto no_memory;

		inline_box->length = strlen(inline_box->text);

		box_add_child(inline_container, inline_box);

		box_add_child(box, inline_container);

	} else if (dom_string_caseless_lwc_isequal(type,
						   corestring_lwc_image)) {
		gadget->type = GADGET_IMAGE;

		if (box->style && ns_computed_display(box->style,
				box_is_root(n)) != CSS_DISPLAY_NONE &&
				nsoption_bool(foreground_images) == true) {
			dom_string *s;

			err = dom_element_get_attribute(n, corestring_dom_src, &s);
			if (err == DOM_NO_ERR && s != NULL) {
				error = nsurl_join(content->base_url,
						dom_string_data(s), &url);
				dom_string_unref(s);
				if (error != NSERROR_OK)
					goto no_memory;

				/* if url is equivalent to the parent's url,
				 * we've got infinite inclusion. stop it here
				 */
				if (nsurl_compare(url, content->base_url,
						NSURL_COMPLETE) == false) {
					if (!html_fetch_object(content,
							       url,
							       box,
							       image_types,
							       false)) {
						nsurl_unref(url);
						goto no_memory;
					}
				}
				nsurl_unref(url);
			}
		}
	} else {
		/* unhandled type the default is "text" */
		if (box_input_text(content, box, n) == false)
			goto no_memory;
	}

	dom_string_unref(type);

	*convert_children = false;

	return true;

no_memory:
	dom_string_unref(type);

	return false;
}


/**
 * Noscript element
 */
static bool
box_noscript(dom_node *n,
	     html_content *content,
	     struct box *box,
	     bool *convert_children)
{
	/* If scripting is enabled, do not display the contents of noscript */
	if (content->enable_scripting) {
		*convert_children = false;
		/* display: none, as in browsers (an empty box still took a
		 * place, e.g. as a flex item) */
		box->type = BOX_NONE;
	}

	return true;
}


/**
 * Generic embedded object [13.3].
 */
static bool
box_object(dom_node *n,
	   html_content *content,
	   struct box *box,
	   bool *convert_children)
{
	struct object_params *params;
	struct object_param *param;
	dom_string *codebase, *classid, *data;
	dom_node *c;
	dom_exception err;

	if (box->style && ns_computed_display(box->style,
			box_is_root(n)) == CSS_DISPLAY_NONE)
		return true;

	/* its resource failed (network error, HTTP error status, unusable
	 * type): render the fallback content (the children) instead */
	{
		void *failed = NULL;
		if (dom_node_get_user_data(n,
				corestring_dom___ns_key_object_fallback,
				&failed) == DOM_NO_ERR && failed != NULL)
			return true;
	}

	if (box_get_attribute(n, "usemap", content->bctx, &box->usemap) ==
			false)
		return false;
	if (box->usemap && box->usemap[0] == '#')
		box->usemap++;

	params = talloc(content->bctx, struct object_params);
	if (params == NULL)
		return false;

	talloc_set_destructor(params, box_object_talloc_destructor);

	params->data = NULL;
	params->type = NULL;
	params->codetype = NULL;
	params->codebase = NULL;
	params->classid = NULL;
	params->params = NULL;

	/* codebase, classid, and data are URLs
	 * (codebase is the base for the other two) */
	err = dom_element_get_attribute(n, corestring_dom_codebase, &codebase);
	if (err == DOM_NO_ERR && codebase != NULL) {
		if (box_extract_link(content, codebase,	content->base_url,
				&params->codebase) == false) {
			dom_string_unref(codebase);
			return false;
		}
		dom_string_unref(codebase);
	}
	if (params->codebase == NULL)
		params->codebase = nsurl_ref(content->base_url);

	err = dom_element_get_attribute(n, corestring_dom_classid, &classid);
	if (err == DOM_NO_ERR && classid != NULL) {
		if (box_extract_link(content, classid,
				params->codebase, &params->classid) == false) {
			dom_string_unref(classid);
			return false;
		}
		dom_string_unref(classid);
	}

	err = dom_element_get_attribute(n, corestring_dom_data, &data);
	if (err == DOM_NO_ERR && data != NULL) {
		if (box_extract_link(content, data,
				params->codebase, &params->data) == false) {
			dom_string_unref(data);
			return false;
		}
		dom_string_unref(data);
	}

	if (params->classid == NULL && params->data == NULL)
		/* nothing to embed; ignore */
		return true;

	/* Don't include ourself */
	if (params->classid != NULL && nsurl_compare(content->base_url,
			params->classid, NSURL_COMPLETE))
		return true;

	if (params->data != NULL && nsurl_compare(content->base_url,
			params->data, NSURL_COMPLETE))
		return true;

	/* codetype and type are MIME types */
	if (box_get_attribute(n, "codetype", params,
			&params->codetype) == false)
		return false;
	if (box_get_attribute(n, "type", params, &params->type) == false)
		return false;

	/* classid && !data => classid is used (consult codetype)
	 * (classid || !classid) && data => data is used (consult type)
	 * !classid && !data => invalid; ignored */

	if (params->classid != NULL && params->data == NULL &&
			params->codetype != NULL) {
		lwc_string *icodetype;
		lwc_error lerror;

		lerror = lwc_intern_string(params->codetype,
				strlen(params->codetype), &icodetype);
		if (lerror != lwc_error_ok)
			return false;

		if (content_factory_type_from_mime_type(icodetype) ==
				CONTENT_NONE) {
			/* can't handle this MIME type */
			lwc_string_unref(icodetype);
			return true;
		}

		lwc_string_unref(icodetype);
	}

	if (params->data != NULL && params->type != NULL) {
		lwc_string *itype;
		lwc_error lerror;

		lerror = lwc_intern_string(params->type, strlen(params->type),
				&itype);
		if (lerror != lwc_error_ok)
			return false;

		if (content_factory_type_from_mime_type(itype) ==
				CONTENT_NONE) {
			/* can't handle this MIME type */
			lwc_string_unref(itype);
			return true;
		}

		lwc_string_unref(itype);
	}

	/* add parameters to linked list */
	err = dom_node_get_first_child(n, &c);
	if (err != DOM_NO_ERR)
		return false;

	while (c != NULL) {
		dom_node *next;
		dom_node_type type;

		err = dom_node_get_node_type(c, &type);
		if (err != DOM_NO_ERR) {
			dom_node_unref(c);
			return false;
		}

		if (type == DOM_ELEMENT_NODE) {
			dom_string *name;

			err = dom_node_get_node_name(c, &name);
			if (err != DOM_NO_ERR) {
				dom_node_unref(c);
				return false;
			}

			if (!dom_string_caseless_lwc_isequal(name,
					corestring_lwc_param)) {
				/* The first non-param child is the start of
				 * the alt html. Therefore, we should break
				 * out of this loop. */
				dom_string_unref(name);
				dom_node_unref(c);
				break;
			}
			dom_string_unref(name);

			param = talloc(params, struct object_param);
			if (param == NULL) {
				dom_node_unref(c);
				return false;
			}
			param->name = NULL;
			param->value = NULL;
			param->type = NULL;
			param->valuetype = NULL;
			param->next = NULL;

			if (box_get_attribute(c, "name", param,
					&param->name) == false) {
				dom_node_unref(c);
				return false;
			}

			if (box_get_attribute(c, "value", param,
					&param->value) == false) {
				dom_node_unref(c);
				return false;
			}

			if (box_get_attribute(c, "type", param,
					&param->type) == false) {
				dom_node_unref(c);
				return false;
			}

			if (box_get_attribute(c, "valuetype", param,
					&param->valuetype) == false) {
				dom_node_unref(c);
				return false;
			}

			if (param->valuetype == NULL) {
				param->valuetype = talloc_strdup(param, "data");
				if (param->valuetype == NULL) {
					dom_node_unref(c);
					return false;
				}
			}

			param->next = params->params;
			params->params = param;
		}

		err = dom_node_get_next_sibling(c, &next);
		if (err != DOM_NO_ERR) {
			dom_node_unref(c);
			return false;
		}

		dom_node_unref(c);
		c = next;
	}

	box->object_params = params;

	/* start fetch (MIME type is ok or not specified) */
	box->flags |= IS_REPLACED;
	if (!html_fetch_object(content,
			       params->data ? params->data : params->classid,
			       box,
			       CONTENT_ANY,
			       false))
		return false;

	*convert_children = false;
	return true;
}


/**
 * Preformatted text [9.3.4].
 */
static bool
box_pre(dom_node *n,
	html_content *content,
	struct box *box,
	bool *convert_children)
{
	box->flags |= PRE_STRIP;
	return true;
}


/**
 * Option selector [17.6].
 */
static bool
box_select(dom_node *n,
	   html_content *content,
	   struct box *box,
	   bool *convert_children)
{
	struct box *inline_container;
	struct box *inline_box;
	struct form_control *gadget;
	dom_node *c, *c2;
	dom_node *next, *next2;
	dom_exception err;

	gadget = html_forms_get_control_for_node(content->forms, n);
	if (gadget == NULL)
		return false;

	gadget->html = content;
	err = dom_node_get_first_child(n, &c);
	if (err != DOM_NO_ERR) {
		form_free_control(gadget);
		return false;
	}

	while (c != NULL) {
		dom_string *name;

		err = dom_node_get_node_name(c, &name);
		if (err != DOM_NO_ERR) {
			dom_node_unref(c);
			form_free_control(gadget);
			return false;
		}

		if (dom_string_caseless_lwc_isequal(name,
				corestring_lwc_option)) {
			dom_string_unref(name);

			if (box_select_add_option(gadget, c) == false) {
				dom_node_unref(c);
				form_free_control(gadget);
				return false;
			}
		} else if (dom_string_caseless_lwc_isequal(name,
				corestring_lwc_optgroup)) {
			dom_string_unref(name);

			err = dom_node_get_first_child(c, &c2);
			if (err != DOM_NO_ERR) {
				dom_node_unref(c);
				form_free_control(gadget);
				return false;
			}

			while (c2 != NULL) {
				dom_string *c2_name;

				err = dom_node_get_node_name(c2, &c2_name);
				if (err != DOM_NO_ERR) {
					dom_node_unref(c2);
					dom_node_unref(c);
					form_free_control(gadget);
					return false;
				}

				if (dom_string_caseless_lwc_isequal(c2_name,
						corestring_lwc_option)) {
					dom_string_unref(c2_name);

					if (box_select_add_option(gadget,
							c2) == false) {
						dom_node_unref(c2);
						dom_node_unref(c);
						form_free_control(gadget);
						return false;
					}
				} else {
					dom_string_unref(c2_name);
				}

				err = dom_node_get_next_sibling(c2, &next2);
				if (err != DOM_NO_ERR) {
					dom_node_unref(c2);
					dom_node_unref(c);
					form_free_control(gadget);
					return false;
				}

				dom_node_unref(c2);
				c2 = next2;
			}
		} else {
			dom_string_unref(name);
		}

		err = dom_node_get_next_sibling(c, &next);
		if (err != DOM_NO_ERR) {
			dom_node_unref(c);
			form_free_control(gadget);
			return false;
		}

		dom_node_unref(c);
		c = next;
	}

	if (gadget->data.select.num_items == 0) {
		/* no options: ignore entire select */
		form_free_control(gadget);
		return true;
	}

	box->type = BOX_INLINE_BLOCK;
	box->gadget = gadget;
	box->flags |= IS_REPLACED;
	gadget->box = box;

	inline_container = box_create(NULL, 0, false, 0, 0, 0, 0, content->bctx);
	if (inline_container == NULL)
		goto no_memory;
	inline_container->type = BOX_INLINE_CONTAINER;
	inline_box = box_create(NULL, box->style, false, 0, 0, box->title, 0,
			content->bctx);
	if (inline_box == NULL)
		goto no_memory;
	inline_box->type = BOX_TEXT;
	box_add_child(inline_container, inline_box);
	box_add_child(box, inline_container);

	if (gadget->data.select.multiple == false &&
			gadget->data.select.num_selected == 0) {
		gadget->data.select.current = gadget->data.select.items;
		gadget->data.select.current->initial_selected =
			gadget->data.select.current->selected = true;
		gadget->data.select.num_selected = 1;
		dom_html_option_element_set_selected(
				gadget->data.select.current->node, true);
	}

	if (gadget->data.select.num_selected == 0)
		inline_box->text = talloc_strdup(content->bctx,
				messages_get("Form_None"));
	else if (gadget->data.select.num_selected == 1)
		inline_box->text = talloc_strdup(content->bctx,
				gadget->data.select.current->text);
	else
		inline_box->text = talloc_strdup(content->bctx,
				messages_get("Form_Many"));
	if (inline_box->text == NULL)
		goto no_memory;

	inline_box->length = strlen(inline_box->text);

	*convert_children = false;
	return true;

no_memory:
	return false;
}


/**
 * Multi-line text field [17.7].
 */
static bool box_textarea(dom_node *n,
			html_content *content,
			struct box *box,
			bool *convert_children)
{
	/* Get the form_control for the DOM node */
	box->gadget = html_forms_get_control_for_node(content->forms, n);
	if (box->gadget == NULL)
		return false;

	box->flags |= IS_REPLACED;
	box->gadget->html = content;
	box->gadget->box = box;

	if (!box_input_text(content, box, n))
		return false;

	*convert_children = false;
	return true;
}


/**
 * \}
 */


/* exported interface documented in html/box_special.h */
bool
convert_special_elements(dom_node *node,
			 html_content *content,
			 struct box *box,
			 bool *convert_children)
{
	dom_exception exc;
	dom_html_element_type tag_type;
	bool res;

	{
		/* <svg> in the SVG namespace (other elements of it only get
		 * here inside an <svg> whose children are not converted) */
		dom_string *ns = NULL, *ln = NULL;
		bool is_svg = false;
		if (dom_node_get_namespace(node, &ns) == DOM_NO_ERR &&
		    ns != NULL) {
			if (dom_string_isequal(ns,
				dom_namespaces[DOM_NAMESPACE_SVG]) &&
			    dom_node_get_local_name(node, &ln) ==
				DOM_NO_ERR && ln != NULL) {
				is_svg = strcmp(dom_string_data(ln),
						"svg") == 0;
				dom_string_unref(ln);
			}
			dom_string_unref(ns);
		}
		if (is_svg)
			return box_svg(node, content, box, convert_children);
	}

	exc = dom_html_element_get_tag_type(node, &tag_type);
	if (exc != DOM_NO_ERR) {
		tag_type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
	}

	switch (tag_type) {
	case DOM_HTML_ELEMENT_TYPE_A:
		res =  box_a(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_BODY:
		res = box_body(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_BR:
		res = box_br(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_BUTTON:
		res = box_button(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_CANVAS:
		res = box_canvas(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_EMBED:
		res = box_embed(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_FRAMESET:
		res = box_frameset(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_IFRAME:
		res = box_iframe(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_IMG:
		res = box_image(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_AUDIO:
		res = box_audio(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_PROGRESS:
	case DOM_HTML_ELEMENT_TYPE_METER:
		/* a bar (html_redraw_bar): what is inside is for browsers
		 * that do not know them */
		*convert_children = false;
		res = true;
		break;

	case DOM_HTML_ELEMENT_TYPE_VIDEO:
		res = box_video(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_INPUT:
		res = box_input(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_NOSCRIPT:
		res = box_noscript(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_OBJECT:
		res = box_object(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_PRE:
		res = box_pre(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_SELECT:
		res = box_select(node, content, box, convert_children);
		break;

	case DOM_HTML_ELEMENT_TYPE_TEXTAREA:
		res = box_textarea(node, content, box, convert_children);
		break;

	default:
		res = true;
	}

	return res;
}
