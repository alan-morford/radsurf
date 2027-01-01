/*
 * Copyright 2006 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2006 Richard Wilson <info@tinct.net>
 * Copyright 2008 Michael Drake <tlsa@netsurf-browser.org>
 * Copyright 2009 Paul Blokus <paul_pl@users.sourceforge.net>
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
 * implementation of user interaction with a CONTENT_HTML.
 */

#include <assert.h>
#include <stdbool.h>
#include <string.h>
#include <ctype.h>
#include <stdlib.h>

#include <dom/dom.h>

#include "utils/corestrings.h"
#include "utils/messages.h"
#include "utils/utils.h"
#include "utils/log.h"
#include "utils/nsoption.h"
#include "netsurf/content.h"
#include "netsurf/browser_window.h"
#include "netsurf/mouse.h"
#include "netsurf/misc.h"
#include "netsurf/layout.h"
#include "netsurf/keypress.h"
#include "content/hlcache.h"
#include "content/textsearch.h"
#include "desktop/frames.h"
#include "desktop/scrollbar.h"
#include "desktop/selection.h"
#include "desktop/textarea.h"
#include "javascript/js.h"
#include "desktop/gui_internal.h"

#include "html/box.h"
#include "html/box_textarea.h"
#include "html/box_inspect.h"
#include "html/font.h"
#include "html/form_internal.h"
#include "html/login.h"
#include <nsutils/time.h>
#include "html/private.h"
#include "html/shadow.h"
#include "html/webos_sel.h"
#include "html/imagemap.h"
#include "html/interaction.h"
#include "html/box_construct.h"
#include "css/select.h"

/**
 * Get pointer shape for given box
 *
 * \param box       box in question
 * \param imagemap  whether an imagemap applies to the box
 */

static browser_pointer_shape get_pointer_shape(struct box *box, bool imagemap)
{
	browser_pointer_shape pointer;
	css_computed_style *style;
	enum css_cursor_e cursor;
	lwc_string **cursor_uris;

	if (box->type == BOX_FLOAT_LEFT || box->type == BOX_FLOAT_RIGHT)
		style = box->children->style;
	else
		style = box->style;

	if (style == NULL)
		return BROWSER_POINTER_DEFAULT;

	cursor = css_computed_cursor(style, &cursor_uris);

	switch (cursor) {
	case CSS_CURSOR_AUTO:
		if (box->href || (box->gadget &&
				(box->gadget->type == GADGET_IMAGE ||
				box->gadget->type == GADGET_SUBMIT)) ||
				imagemap) {
			/* link */
			pointer = BROWSER_POINTER_POINT;
		} else if (box->gadget &&
				(box->gadget->type == GADGET_TEXTBOX ||
				box->gadget->type == GADGET_PASSWORD ||
				box->gadget->type == GADGET_TEXTAREA)) {
			/* text input */
			pointer = BROWSER_POINTER_CARET;
		} else {
			/* html content doesn't mind */
			pointer = BROWSER_POINTER_AUTO;
		}
		break;
	case CSS_CURSOR_CROSSHAIR:
		pointer = BROWSER_POINTER_CROSS;
		break;
	case CSS_CURSOR_POINTER:
		pointer = BROWSER_POINTER_POINT;
		break;
	case CSS_CURSOR_MOVE:
		pointer = BROWSER_POINTER_MOVE;
		break;
	case CSS_CURSOR_E_RESIZE:
		pointer = BROWSER_POINTER_RIGHT;
		break;
	case CSS_CURSOR_W_RESIZE:
		pointer = BROWSER_POINTER_LEFT;
		break;
	case CSS_CURSOR_N_RESIZE:
		pointer = BROWSER_POINTER_UP;
		break;
	case CSS_CURSOR_S_RESIZE:
		pointer = BROWSER_POINTER_DOWN;
		break;
	case CSS_CURSOR_NE_RESIZE:
		pointer = BROWSER_POINTER_RU;
		break;
	case CSS_CURSOR_SW_RESIZE:
		pointer = BROWSER_POINTER_LD;
		break;
	case CSS_CURSOR_SE_RESIZE:
		pointer = BROWSER_POINTER_RD;
		break;
	case CSS_CURSOR_NW_RESIZE:
		pointer = BROWSER_POINTER_LU;
		break;
	case CSS_CURSOR_TEXT:
		pointer = BROWSER_POINTER_CARET;
		break;
	case CSS_CURSOR_WAIT:
		pointer = BROWSER_POINTER_WAIT;
		break;
	case CSS_CURSOR_PROGRESS:
		pointer = BROWSER_POINTER_PROGRESS;
		break;
	case CSS_CURSOR_HELP:
		pointer = BROWSER_POINTER_HELP;
		break;
	default:
		pointer = BROWSER_POINTER_DEFAULT;
		break;
	}

	return pointer;
}


/**
 * Start drag scrolling the contents of a box
 *
 * \param box	the box to be scrolled
 * \param x	x ordinate of initial mouse position
 * \param y	y ordinate
 */

static void html_box_drag_start(struct box *box, int x, int y)
{
	int box_x, box_y;
	int scroll_mouse_x, scroll_mouse_y;

	box_coords(box, &box_x, &box_y);

	if (box->scroll_x != NULL) {
		scroll_mouse_x = x - box_x ;
		scroll_mouse_y = y - (box_y + box->padding[TOP] +
				box->height + box->padding[BOTTOM] -
				SCROLLBAR_WIDTH);
		scrollbar_start_content_drag(box->scroll_x,
				scroll_mouse_x, scroll_mouse_y);
	} else if (box->scroll_y != NULL) {
		scroll_mouse_x = x - (box_x + box->padding[LEFT] +
				box->width + box->padding[RIGHT] -
				SCROLLBAR_WIDTH);
		scroll_mouse_y = y - box_y;

		scrollbar_start_content_drag(box->scroll_y,
				scroll_mouse_x, scroll_mouse_y);
	}
}


/**
 * End overflow scroll scrollbar drags
 *
 * \param html   html content
 * \param mouse  state of mouse buttons and modifier keys
 * \param x	 coordinate of mouse
 * \param y	 coordinate of mouse
 * \param dir    Direction of drag
 */
static size_t html_selection_drag_end(struct html_content *html,
		browser_mouse_state mouse, int x, int y, int dir)
{
	int pixel_offset;
	struct box *box;
	int dx, dy;
	size_t idx = 0;

	box = box_pick_text_box(html, x, y, dir, &dx, &dy);
	if (box) {
		plot_font_style_t fstyle;

		font_plot_style_from_css(&html->unit_len_ctx, box->style, &fstyle);

		guit->layout->position(&fstyle, box->text, box->length,
				       dx, &idx, &pixel_offset);

		idx += box->byte_offset;
	}

	return idx;
}


/**
 * Helper for file gadgets to store their filename.
 *
 * Stores the filename unencoded on the dom node associated with the
 * gadget.
 *
 * \todo Get rid of this crap eventually
 *
 * \param operation DOM operation
 * \param key DOM node key being considerd
 * \param _data The data assocated with the key
 * \param src The source DOM node.
 * \param dst The destination DOM node.
 */
static void
html__image_coords_dom_user_data_handler(dom_node_operation operation,
					 dom_string *key,
					 void *_data,
					 struct dom_node *src,
					 struct dom_node *dst)
{
	struct image_input_coords *oldcoords, *coords = _data, *newcoords;

	if (!dom_string_isequal(corestring_dom___ns_key_image_coords_node_data,
				key) || coords == NULL) {
		return;
	}

	switch (operation) {
	case DOM_NODE_CLONED:
		newcoords = calloc(1, sizeof(*newcoords));
		if (newcoords != NULL) {
			*newcoords = *coords;
			if (dom_node_set_user_data(dst,
				 corestring_dom___ns_key_image_coords_node_data,
				 newcoords,
				 html__image_coords_dom_user_data_handler,
				 &oldcoords) == DOM_NO_ERR) {
				free(oldcoords);
			}
		}
		break;

	case DOM_NODE_DELETED:
		free(coords);
		break;

	case DOM_NODE_RENAMED:
	case DOM_NODE_IMPORTED:
	case DOM_NODE_ADOPTED:
		break;

	default:
		NSLOG(netsurf, INFO, "User data operation not handled.");
		assert(0);
	}
}


/**
 * End overflow scroll scrollbar drags
 *
 * \param  scrollbar  scrollbar widget
 * \param  mouse   state of mouse buttons and modifier keys
 * \param  x	   coordinate of mouse
 * \param  y	   coordinate of mouse
 */
static void
html_overflow_scroll_drag_end(struct scrollbar *scrollbar,
			      browser_mouse_state mouse,
			      int x, int y)
{
	int scroll_mouse_x, scroll_mouse_y, box_x, box_y;
	struct html_scrollbar_data *data = scrollbar_get_data(scrollbar);
	struct box *box;

	box = data->box;
	box_coords(box, &box_x, &box_y);

	if (scrollbar_is_horizontal(scrollbar)) {
		scroll_mouse_x = x - box_x;
		scroll_mouse_y = y - (box_y + box->padding[TOP] +
				box->height + box->padding[BOTTOM] -
				SCROLLBAR_WIDTH);
		scrollbar_mouse_drag_end(scrollbar, mouse,
				scroll_mouse_x, scroll_mouse_y);
	} else {
		scroll_mouse_x = x - (box_x + box->padding[LEFT] +
				box->width + box->padding[RIGHT] -
				SCROLLBAR_WIDTH);
		scroll_mouse_y = y - box_y;
		scrollbar_mouse_drag_end(scrollbar, mouse,
				scroll_mouse_x, scroll_mouse_y);
	}
}


/**
 * handle html mouse action when select menu is open
 *
 */
static nserror
mouse_action_select_menu(html_content *html,
			 struct browser_window *bw,
			 browser_mouse_state mouse,
			 int x, int y)
{
	struct box *box;
	int box_x = 0;
	int box_y = 0;
	const char *status;
	int width, height;
	struct hlcache_handle *bw_content;
	browser_drag_type bw_drag_type;

	assert(html->visible_select_menu != NULL);

	bw_drag_type = browser_window_get_drag_type(bw);
	if (bw_drag_type != DRAGGING_NONE && !mouse) {
		/* drag end: select menu */
		form_select_mouse_drag_end(html->visible_select_menu, mouse, x, y);
	}

	box = html->visible_select_menu->box;
	box_coords(box, &box_x, &box_y);

	box_x -= box->border[LEFT].width;
	box_y += box->height + box->border[BOTTOM].width +
		box->padding[BOTTOM] + box->padding[TOP];

	status = form_select_mouse_action(html->visible_select_menu,
					  mouse,
					  x - box_x,
					  y - box_y);
	if (status != NULL) {
		/* set status if menu still open */
		union content_msg_data msg_data;
		msg_data.explicit_status_text = status;
		content_broadcast((struct content *)html,
				  CONTENT_MSG_STATUS,
				  &msg_data);
		return NSERROR_OK;
	}

	/* close menu and redraw where it was */
	form_select_get_dimensions(html->visible_select_menu, &width, &height);

	html->visible_select_menu = NULL;

	bw_content = browser_window_get_content(bw);
	content_request_redraw(bw_content,
			       box_x,
			       box_y,
			       width,
			       height);
	return NSERROR_OK;
}


/**
 * handle html mouse action when a selection drag is being performed
 *
 */
static nserror
mouse_action_drag_selection(html_content *html,
			    struct browser_window *bw,
			    browser_mouse_state mouse,
			    int x, int y)
{
	struct box *box;
	int dir = -1;
	int dx, dy;
	size_t idx;
	union html_drag_owner drag_owner;
	int pixel_offset;
	plot_font_style_t fstyle;

	if (!mouse) {
		/* End of selection drag */
		if (selection_dragging_start(html->sel)) {
			dir = 1;
		}

		idx = html_selection_drag_end(html, mouse, x, y, dir);

		if (idx != 0) {
			selection_track(html->sel, mouse, idx);
		}

		drag_owner.no_owner = true;
		html_set_drag_type(html, HTML_DRAG_NONE, drag_owner, NULL);

		return NSERROR_OK;
	}

	if (selection_dragging_start(html->sel)) {
		dir = 1;
	}

	box = box_pick_text_box(html, x, y, dir, &dx, &dy);
	if (box != NULL) {
		font_plot_style_from_css(&html->unit_len_ctx, box->style, &fstyle);

		guit->layout->position(&fstyle,
				       box->text,
				       box->length,
				       dx,
				       &idx,
				       &pixel_offset);

		selection_track(html->sel, mouse, box->byte_offset + idx);
	}
	return NSERROR_OK;
}


/**
 * handle html mouse action when a scrollbar drag is being performed
 *
 */
static nserror
mouse_action_drag_scrollbar(html_content *html,
			    struct browser_window *bw,
			    browser_mouse_state mouse,
			    int x, int y)
{
	struct scrollbar *scr;
	struct html_scrollbar_data *data;
	struct box *box;
	int box_x = 0;
	int box_y = 0;
	const char *status;
	int scroll_mouse_x = 0, scroll_mouse_y = 0;
	scrollbar_mouse_status scrollbar_status;

	scr = html->drag_owner.scrollbar;

	if (!mouse) {
		/* drag end: scrollbar */
		html_overflow_scroll_drag_end(scr, mouse, x, y);
	}

	data = scrollbar_get_data(scr);

	box = data->box;

	box_coords(box, &box_x, &box_y);

	if (scrollbar_is_horizontal(scr)) {
		scroll_mouse_x = x - box_x ;
		scroll_mouse_y = y - (box_y + box->padding[TOP] +
				      box->height + box->padding[BOTTOM] -
				      SCROLLBAR_WIDTH);
		scrollbar_status = scrollbar_mouse_action(scr,
							  mouse,
							  scroll_mouse_x,
							  scroll_mouse_y);
	} else {
		scroll_mouse_x = x - (box_x + box->padding[LEFT] +
				      box->width + box->padding[RIGHT] -
				      SCROLLBAR_WIDTH);
		scroll_mouse_y = y - box_y;

		scrollbar_status = scrollbar_mouse_action(scr,
							  mouse,
							  scroll_mouse_x,
							  scroll_mouse_y);
	}
	status = scrollbar_mouse_status_to_message(scrollbar_status);

	if (status != NULL) {
		union content_msg_data msg_data;

		msg_data.explicit_status_text = status;
		content_broadcast((struct content *)html,
				  CONTENT_MSG_STATUS,
				  &msg_data);
	}

	return NSERROR_OK;
}


/**
 * handle mouse actions while dragging in a text area
 */
static nserror
mouse_action_drag_textarea(html_content *html,
			    struct browser_window *bw,
			    browser_mouse_state mouse,
			    int x, int y)
{
	struct box *box;
	int box_x = 0;
	int box_y = 0;

	box = html->drag_owner.textarea;

	assert(box->gadget != NULL);
	assert(box->gadget->type == GADGET_TEXTAREA ||
	       box->gadget->type == GADGET_PASSWORD ||
	       box->gadget->type == GADGET_TEXTBOX);

	box_coords(box, &box_x, &box_y);
	textarea_mouse_action(box->gadget->data.text.ta,
			      mouse,
			      x - box_x,
			      y - box_y);

	/* TODO: Set appropriate statusbar message */
	return NSERROR_OK;
}


/**
 * handle mouse actions while dragging in a content
 */
static nserror
mouse_action_drag_content(html_content *html,
			  struct browser_window *bw,
			  browser_mouse_state mouse,
			  int x, int y)
{
	struct box *box;
	int box_x = 0;
	int box_y = 0;

	box = html->drag_owner.content;
	assert(box->object != NULL);

	box_coords(box, &box_x, &box_y);
	content_mouse_track(box->object,
			    bw, mouse,
			    x - box_x,
			    y - box_y);
	return NSERROR_OK;
}


/**
 * local structure containing all the mouse action state information
 */
struct mouse_action_state {
	struct {
		const char *status; /**< status text */
		browser_pointer_shape pointer; /**< pointer shape */
		enum {
		      ACTION_NONE,
		      ACTION_NOSEND, /**< do not send status and pointer message */
		      ACTION_SUBMIT,
		      ACTION_GO,
		      ACTION_JS,
		} action;
	} result;

	/** dom node */
	struct dom_node *node;

	/** html object */
	struct {
		struct box *box;
		int pos_x;
		int pos_y;
	} html_object;

	/** non html object */
	hlcache_handle *object;

	/** iframe */
	struct browser_window *iframe;

	/** link either from href or imagemap */
	struct {
		struct box *box;
		nsurl *url;
		const char *target;
		bool is_imagemap;
	} link;

	/** gadget */
	struct {
		struct form_control *control;
		struct box *box;
		int box_x;
		int box_y;
		const char *target;
	} gadget;

	/** title */
	const char *title;

	/** candidate box for drag operation */
	struct box *drag_candidate;

	/** scrollbar */
	struct {
		struct scrollbar *bar;
		int mouse_x;
		int mouse_y;
	} scroll;

	/** text in box */
	struct {
		struct box *box;
		int box_x;
	} text;
};


/**
 * The inline element a text box is in.  Text has no node of its own, and
 * inline boxes are its siblings, not its parents: <span>text</span> is
 * INLINE, TEXT, INLINE_END in a row.
 *
 * \return the innermost one's node, or NULL if the text is directly in a block
 */
static dom_node *text_inline_node(const struct box *text)
{
	const struct box *b;

	for (b = text->prev; b != NULL; b = b->prev) {
		if (b->type == BOX_INLINE_END && b->inline_end != NULL) {
			/* closed before the text: over it */
			const struct box *start = b->inline_end;
			const struct box *p;
			for (p = b->prev; p != NULL && p != start; p = p->prev)
				;
			if (p == NULL)
				return NULL;	/* began in another line box */
			b = p;
		} else if (b->type == BOX_INLINE && b->inline_end != NULL &&
			   b->node != NULL) {
			return b->node;
		}
	}
	return NULL;
}

/**
 * iterate the box tree for deepest node at coordinates
 *
 * extracts mouse action node information by descending through
 *  visible boxes setting more specific values for:
 *
 * box - deepest box at point
 * html_object_box - html object
 * html_object_pos_x - html object
 * html_object_pos_y - html object
 * object - non html object
 * iframe - iframe
 * url - href or imagemap
 * target - href or imagemap or gadget
 * url_box - href or imagemap
 * imagemap - imagemap
 * gadget - gadget
 * gadget_box - gadget
 * gadget_box_x - gadget
 * gadget_box_y - gadget
 * title - title
 * pointer
 *
 * drag_candidate - first box with scroll
 * padding_left - box with scroll
 * padding_right
 * padding_top
 * padding_bottom
 * scrollbar - inside padding box stops decent
 * scroll_mouse_x - inside padding box stops decent
 * scroll_mouse_y - inside padding box stops decent
 *
 * text_box - text box
 * text_box_x - text_box
 */
#ifdef __webos__
/* exported data documented in html/interaction.h */
struct html_tap_event html_tap_event;

/** how deep positioned boxes are followed */
#define HIT_CHAIN_MAX 24

/** a layer a box is painted in, and its level in the one around it */
struct hit_layer {
	struct box *box;
	int32_t level;
};

/**
 * The layers a box is in, outermost first: each box with a z-index (or
 * fixed) makes one for all that is in it, a positioned box without one is
 * painted at level 0 of the layer around it (CSS 2.1 appendix E).
 */
static int hit_chain(struct box *b, struct hit_layer *out)
{
	struct hit_layer tmp[HIT_CHAIN_MAX];
	int n = 0, i;

	for (; b != NULL && n < HIT_CHAIN_MAX; b = b->parent) {
		int32_t z = 0;
		uint8_t pos;

		if (b->style == NULL)
			continue;
		pos = css_computed_position(b->style);
		if (pos == CSS_POSITION_STATIC)
			continue;
		if (css_computed_z_index(b->style, &z) == CSS_Z_INDEX_SET) {
			z /= 1024;	/* libcss's fixed point */
		} else {
			z = 0;
			/* not a layer for others: only the innermost counts */
			if (n > 0 && pos != CSS_POSITION_FIXED)
				continue;
		}
		tmp[n].box = b;
		tmp[n].level = z;
		n++;
	}
	for (i = 0; i < n; i++)
		out[i] = tmp[n - 1 - i];
	return n;
}

/**
 * Whether a block is painted under a float that was hit before it.
 *
 * Floats are walked before the blocks beside them (and before their own
 * parent, when an outer block holds the float) but painted after all of
 * those (CSS 2.1 appendix E, steps 4 and 5).
 */
static bool hit_under_float(const struct box *b, const struct box *last)
{
	const struct box *f, *p;

	switch (b->type) {
	case BOX_BLOCK:
	case BOX_INLINE_CONTAINER:
	case BOX_TABLE:
	case BOX_TABLE_ROW_GROUP:
	case BOX_TABLE_ROW:
	case BOX_TABLE_CELL:
	case BOX_FLEX:
		break;
	default:
		return false;
	}
	for (f = last; f != NULL; f = f->parent) {
		if (f->type != BOX_FLOAT_LEFT && f->type != BOX_FLOAT_RIGHT)
			continue;
		for (p = b; p != NULL && p != f; p = p->parent)
			;
		/* (in the float itself the usual order holds) */
		return p == NULL;
	}
	return false;
}

/* exported function documented in html/interaction.h */
bool html_hit_over(struct box *b, struct html_hit *hit)
{
	struct hit_layer was[HIT_CHAIN_MAX], now[HIT_CHAIN_MAX];
	int nw, nn, i;
	bool over;

	if (hit->last == NULL) {
		hit->last = b;
		return true;
	}

	nw = hit_chain(hit->last, was);
	nn = hit_chain(b, now);
	for (i = 0; i < nw && i < nn && was[i].box == now[i].box; i++)
		;
	if (i < nw && i < nn) {
		/* two layers side by side: the later one wins a tie */
		over = now[i].level >= was[i].level;
	} else if (i < nn) {
		/* a layer inside the one of the last: a negative z-index is
		 * over its background and under the content there */
		over = now[i].level >= 0 || hit->last->parent == NULL ||
			(i > 0 && hit->last == was[i - 1].box);
	} else if (i < nw) {
		/* content of the layer the last one's is in */
		over = was[i].level < 0;
	} else {
		over = !hit_under_float(b, hit->last);
	}
	if (over)
		hit->last = b;
	return over;
}

/* exported interface documented in html/interaction.h */
bool html_hit_skip(const struct box *b)
{
	/* an anonymous box has its parent's inherited properties */
	while (b != NULL && b->style == NULL)
		b = b->parent;
	return b != NULL &&
	       (css_computed_visibility(b->style) == CSS_VISIBILITY_HIDDEN ||
		css_computed_pointer_events(b->style) ==
			CSS_POINTER_EVENTS_NONE);
}

#endif

#ifdef __webos__
/** whether a node is in another one, or is it */
static bool hit_node_within(dom_node *node, dom_node *in)
{
	dom_node *n = dom_node_ref(node), *up;

	while (n != NULL && n != in) {
		if (dom_node_get_parent_node(n, &up) != DOM_NO_ERR)
			up = NULL;
		dom_node_unref(n);
		n = up;
	}
	if (n == NULL)
		return false;
	dom_node_unref(n);
	return true;
}

/**
 * What a link or a control below was found to be is not what the finger is
 * on when something that is not part of it lies on top (a player's bar over
 * the links of the page).
 */
static void hit_covers(struct mouse_action_state *man, const struct box *box)
{
	dom_node *node = box->node;

	if (node == NULL)
		return;
	if (man->link.box != NULL && box->href == NULL &&
	    man->link.box->node != NULL &&
	    !hit_node_within(node, man->link.box->node) &&
	    !hit_node_within(man->link.box->node, node))
		memset(&man->link, 0, sizeof man->link);
	if (man->gadget.box != NULL && box->gadget == NULL &&
	    man->gadget.box->node != NULL &&
	    !hit_node_within(node, man->gadget.box->node) &&
	    !hit_node_within(man->gadget.box->node, node))
		memset(&man->gadget, 0, sizeof man->gadget);
}
#endif

static nserror
get_mouse_action_node(html_content *html,
		      int x, int y,
		      struct mouse_action_state *man)
{
	struct box *box;
	int box_x = 0;
	int box_y = 0;
#ifdef __webos__
	/* the layer of what was last hit: a box later in the tree but
	 * painted below it (in-flow content after a positioned overlay)
	 * is not what the finger is on (CSS 2.1 appendix E order) */
	struct html_hit hit = { NULL };
#endif

	/* initialise the mouse action state data */
	memset(man, 0, sizeof(struct mouse_action_state));
	man->node = html->layout->node; /* Default dom node to the <HTML> */
	man->result.pointer = BROWSER_POINTER_DEFAULT;

	/* search the box tree for a link, imagemap, form control, or
	 * box with scrollbars
	 */
	box = html->layout;

	/* Consider the margins of the html page now */
	box_x = box->margin[LEFT];
	box_y = box->margin[TOP];

	do {
		/* skip hidden boxes; taps go through pointer-events: none to
		 * what is behind */
		if (html_hit_skip(box))
			goto next_box;

#ifdef __webos__
		if (!html_hit_over(box, &hit))
			goto next_box;
		hit_covers(man, box);
#endif
		if (box->node != NULL) {
			man->node = box->node;
		} else if (box->type == BOX_TEXT) {
			dom_node *in = text_inline_node(box);
			if (in != NULL)
				man->node = in;
		}

		if (box->object) {
			if (content_get_type(box->object) == CONTENT_HTML) {
				man->html_object.box = box;
				man->html_object.pos_x = box_x;
				man->html_object.pos_y = box_y;
			} else {
				man->object = box->object;
			}
		}

		if (box->iframe) {
			man->iframe = box->iframe;
		}

		if (box->href) {
			man->link.url = box->href;
			man->link.target = box->target;
			man->link.box = box;
			man->link.is_imagemap = false;
		}

		if (box->usemap) {
			man->link.url = imagemap_get(html,
						     box->usemap,
						     box_x,
						     box_y,
						     x, y,
						     &man->link.target);
			man->link.box = box;
			man->link.is_imagemap = true;
		}

		if (box->gadget) {
			man->gadget.control = box->gadget;
			man->gadget.box = box;
			man->gadget.box_x = box_x;
			man->gadget.box_y = box_y;
			if (box->gadget->form) {
				man->gadget.target = box->gadget->form->target;
			}
		}

		if (box->title) {
			man->title = box->title;
		}

		man->result.pointer = get_pointer_shape(box, false);

		if ((box->scroll_x != NULL) ||
		    (box->scroll_y != NULL)) {
			int padding_left;
			int padding_right;
			int padding_top;
			int padding_bottom;

			if (man->drag_candidate == NULL) {
				man->drag_candidate = box;
			}

			padding_left = box_x +
					scrollbar_get_offset(box->scroll_x);
			padding_right = padding_left + box->padding[LEFT] +
					box->width + box->padding[RIGHT];
			padding_top = box_y +
					scrollbar_get_offset(box->scroll_y);
			padding_bottom = padding_top + box->padding[TOP] +
					box->height + box->padding[BOTTOM];

			if ((x > padding_left) &&
			    (x < padding_right) &&
			    (y > padding_top) &&
			    (y < padding_bottom)) {
				/* mouse inside padding box */

				if (!box_shows_scrollbars(box)) {
					/* nothing there to hold */
				} else if ((box->scroll_y != NULL) &&
				    (x > (padding_right - SCROLLBAR_WIDTH))) {
					/* mouse above vertical box scroll */

					man->scroll.bar = box->scroll_y;
					man->scroll.mouse_x = x - (padding_right - SCROLLBAR_WIDTH);
					man->scroll.mouse_y = y - padding_top;
					break;

				} else if ((box->scroll_x != NULL) &&
					   (y > (padding_bottom -
							SCROLLBAR_WIDTH))) {
					/* mouse above horizontal box scroll */

					man->scroll.bar = box->scroll_x;
					man->scroll.mouse_x = x - padding_left;
					man->scroll.mouse_y = y - (padding_bottom - SCROLLBAR_WIDTH);
					break;
				}
			}
		}

		if (box->text && !box->object) {
			man->text.box = box;
			man->text.box_x = box_x;
		}

	next_box:
		/* iterate to next box */
		box = box_at_point(&html->unit_len_ctx, box, x, y, &box_x, &box_y);
	} while (box != NULL);

	/* use of box_x, box_y, or content below this point is probably a
	 * mistake; they will refer to the last box returned by box_at_point */

	assert(man->node != NULL);

	return NSERROR_OK;
}


/**
 * process mouse activity on a form gadget
 */
static nserror
gadget_mouse_action(html_content *html,
		    browser_mouse_state mouse,
		    int x, int y,
		    struct mouse_action_state *mas)
{
	struct content *c = (struct content *)html;
	textarea_mouse_status ta_status;
	union content_msg_data msg_data;
	nserror res;
	bool click;
	click = mouse & (BROWSER_MOUSE_PRESS_1 | BROWSER_MOUSE_PRESS_2 |
			 BROWSER_MOUSE_CLICK_1 | BROWSER_MOUSE_CLICK_2 |
			 BROWSER_MOUSE_DRAG_1 | BROWSER_MOUSE_DRAG_2);

	switch (mas->gadget.control->type) {
	case GADGET_SELECT:
		mas->result.status = messages_get("FormSelect");
		mas->result.pointer = BROWSER_POINTER_MENU;
		if (mouse & BROWSER_MOUSE_CLICK_1 &&
		    nsoption_bool(core_select_menu)) {
			html->visible_select_menu = mas->gadget.control;
			res = form_open_select_menu(c,
						    mas->gadget.control,
						    form_select_menu_callback,
						    c);
			if (res != NSERROR_OK) {
				NSLOG(netsurf, ERROR, "%s",
				      messages_get_errorcode(res));
				html->visible_select_menu = NULL;
			}
			mas->result.pointer = BROWSER_POINTER_DEFAULT;
		} else if (mouse & BROWSER_MOUSE_CLICK_1) {
			msg_data.select_menu.gadget = mas->gadget.control;
			content_broadcast(c,
					  CONTENT_MSG_SELECTMENU,
					  &msg_data);
		}
		break;

	case GADGET_CHECKBOX:
		mas->result.status = messages_get("FormCheckbox");
		if (mouse & BROWSER_MOUSE_CLICK_1) {
			mas->gadget.control->selected = !mas->gadget.control->selected;
			dom_html_input_element_set_checked(
				(dom_html_input_element *)(mas->gadget.control->node),
				mas->gadget.control->selected);
			html__redraw_a_box(html, mas->gadget.box);
#ifdef __webos__
			/* :checked rules (CSS-only menus and toggles) */
			html_webos_tree_changed(html);
#endif
		}
		break;

	case GADGET_RADIO:
		mas->result.status = messages_get("FormRadio");
		if (mouse & BROWSER_MOUSE_CLICK_1) {
			form_radio_set(mas->gadget.control);
		}
		break;

	case GADGET_IMAGE:
		/* This falls through to SUBMIT */
		if (mouse & BROWSER_MOUSE_CLICK_1) {
			struct image_input_coords *coords, *oldcoords;
			/** \todo Find a way to not ignore errors */
			coords = calloc(1, sizeof(*coords));
			if (coords == NULL) {
				return NSERROR_OK;
			}
			coords->x = x - mas->gadget.box_x;
			coords->y = y - mas->gadget.box_y;
			if (dom_node_set_user_data(
				mas->gadget.control->node,
				corestring_dom___ns_key_image_coords_node_data,
				coords,
				html__image_coords_dom_user_data_handler,
				&oldcoords) != DOM_NO_ERR) {
				return NSERROR_OK;
			}
			free(oldcoords);
		}
		/* Fall through */

	case GADGET_SUBMIT:
		if (mas->gadget.control->form) {
			static char status_buffer[200];

			snprintf(status_buffer,
				 sizeof status_buffer,
				 messages_get("FormSubmit"),
				 mas->gadget.control->form->action);
			mas->result.status = status_buffer;
			mas->result.pointer = get_pointer_shape(mas->gadget.box,
								false);
			if (mouse & (BROWSER_MOUSE_CLICK_1 |
				     BROWSER_MOUSE_CLICK_2)) {
				mas->result.action = ACTION_SUBMIT;
			}
		} else {
			dom_node *f = html_forms_dom_form(mas->gadget.control);

			if (f == NULL) {
				mas->result.status =
						messages_get("FormBadSubmit");
				break;
			}
			/* a script made the form */
			dom_node_unref(f);
			mas->result.pointer = get_pointer_shape(mas->gadget.box,
								false);
			if (mouse & (BROWSER_MOUSE_CLICK_1 |
				     BROWSER_MOUSE_CLICK_2))
				mas->result.action = ACTION_SUBMIT;
		}
		break;

	case GADGET_TEXTBOX:
	case GADGET_PASSWORD:
	case GADGET_TEXTAREA:
		if (mas->gadget.control->type == GADGET_TEXTAREA) {
			mas->result.status = messages_get("FormTextarea");
		} else {
			mas->result.status = messages_get("FormTextbox");
		}

		if (click &&
		    (html->selection_type != HTML_SELECTION_TEXTAREA ||
		     html->selection_owner.textarea != mas->gadget.box)) {
			union html_selection_owner sel_owner;
			sel_owner.none = true;
			html_set_selection(html,
					   HTML_SELECTION_NONE,
					   sel_owner,
					   true);
		}

#ifdef __webos__
		if (mouse & BROWSER_MOUSE_CLICK_1)
			html_login_tap(html, mas->gadget.control);
#endif
		ta_status = textarea_mouse_action(mas->gadget.control->data.text.ta,
						  mouse,
						  x - mas->gadget.box_x,
						  y - mas->gadget.box_y);

		if (ta_status & TEXTAREA_MOUSE_EDITOR) {
			mas->result.pointer = get_pointer_shape(mas->gadget.box, false);
		} else {
			mas->result.pointer = BROWSER_POINTER_DEFAULT;
			mas->result.status = scrollbar_mouse_status_to_message(ta_status >> 3);
		}
		break;

	case GADGET_HIDDEN:
		/* not possible: no box generated */
		break;

	case GADGET_RESET:
		mas->result.status = messages_get("FormReset");
		break;

	case GADGET_FILE:
		mas->result.status = messages_get("FormFile");
		if (mouse & BROWSER_MOUSE_CLICK_1) {
			msg_data.gadget_click.gadget = mas->gadget.control;
			content_broadcast(c,
					  CONTENT_MSG_GADGETCLICK,
					  &msg_data);
		}
		break;

	case GADGET_BUTTON:
		/* This gadget cannot be activated */
		mas->result.status = messages_get("FormButton");
		break;
	}

	return NSERROR_OK;
}


/**
 * process mouse activity on an iframe
 */
static nserror
iframe_mouse_action(struct browser_window *bw,
		    browser_mouse_state mouse,
		    int x, int y,
		    struct mouse_action_state *mas)
{
	int pos_x, pos_y;
	float scale;

	scale = browser_window_get_scale(bw);

	browser_window_get_position(mas->iframe, false, &pos_x, &pos_y);

	if (mouse & BROWSER_MOUSE_CLICK_1 ||
	    mouse & BROWSER_MOUSE_CLICK_2) {
		browser_window_mouse_click(mas->iframe,
					   mouse,
					   (x * scale) - pos_x,
					   (y * scale) - pos_y);
	} else {
		browser_window_mouse_track(mas->iframe,
					   mouse,
					   (x * scale) - pos_x,
					   (y * scale) - pos_y);
	}
	mas->result.action = ACTION_NOSEND;

	return NSERROR_OK;
}


/**
 * process mouse activity on an html object
 */
static nserror
html_object_mouse_action(html_content *html,
			 struct browser_window *bw,
			 browser_mouse_state mouse,
			 int x, int y,
			 struct mouse_action_state *mas)
{
	bool click;
	click = mouse & (BROWSER_MOUSE_PRESS_1 | BROWSER_MOUSE_PRESS_2 |
			 BROWSER_MOUSE_CLICK_1 | BROWSER_MOUSE_CLICK_2 |
			 BROWSER_MOUSE_DRAG_1 | BROWSER_MOUSE_DRAG_2);

	if (click &&
	    (html->selection_type != HTML_SELECTION_CONTENT ||
	     html->selection_owner.content != mas->html_object.box)) {
		union html_selection_owner sel_owner;
		sel_owner.none = true;
		html_set_selection(html, HTML_SELECTION_NONE, sel_owner, true);
	}

	if (mouse & BROWSER_MOUSE_CLICK_1 ||
	    mouse & BROWSER_MOUSE_CLICK_2) {
		content_mouse_action(mas->html_object.box->object,
				     bw,
				     mouse,
				     x - mas->html_object.pos_x,
				     y - mas->html_object.pos_y);
	} else {
		content_mouse_track(mas->html_object.box->object,
				    bw,
				    mouse,
				    x - mas->html_object.pos_x,
				    y - mas->html_object.pos_y);
	}

	mas->result.action = ACTION_NOSEND;
	return NSERROR_OK;
}


/**
 * determine if a url has a javascript scheme
 *
 * \param urm The url to check.
 * \return true if the url is a javascript scheme else false
 */
static bool is_javascript_navigate_url(nsurl *url)
{
	bool is_js = false;
	lwc_string *scheme;

	scheme = nsurl_get_component(url, NSURL_SCHEME);
	if (scheme != NULL) {
		if (scheme == corestring_lwc_javascript) {
			is_js = true;
		}
		lwc_string_unref(scheme);
	}
	return is_js;
}


/**
 * process mouse activity on a link
 */
static nserror
link_mouse_action(html_content *html,
		  struct browser_window *bw,
		  browser_mouse_state mouse,
		  int x, int y,
		  struct mouse_action_state *mas)
{
	nserror res;
	char *url_s = NULL;
	size_t url_l = 0;
	static char status_buffer[200];
	union content_msg_data msg_data;

	if (nsoption_bool(display_decoded_idn) == true) {
		res = nsurl_get_utf8(mas->link.url, &url_s, &url_l);
		if (res != NSERROR_OK) {
			/* Unable to obtain a decoded IDN. This is not
			 *  a fatal error.  Ensure the string pointer
			 *  is NULL so we use the encoded version.
			 */
			url_s = NULL;
		}
	}

	if (mas->title) {
		snprintf(status_buffer,
			 sizeof status_buffer,
			 "%s: %s",
			 url_s ? url_s : nsurl_access(mas->link.url),
			 mas->title);
	} else {
		snprintf(status_buffer,
			 sizeof status_buffer,
			 "%s",
			 url_s ? url_s : nsurl_access(mas->link.url));
	}

	if (url_s != NULL) {
		free(url_s);
	}

	mas->result.status = status_buffer;

	mas->result.pointer = get_pointer_shape(mas->link.box,
						mas->link.is_imagemap);

	if (mouse & BROWSER_MOUSE_CLICK_1 &&
	    mouse & BROWSER_MOUSE_MOD_1) {
		/* force download of link */
		browser_window_navigate(bw,
					mas->link.url,
					content_get_url((struct content *)html),
					BW_NAVIGATE_DOWNLOAD,
					NULL,
					NULL,
					NULL);

	} else if (mouse & BROWSER_MOUSE_CLICK_2 &&
		   mouse & BROWSER_MOUSE_MOD_1) {
		msg_data.savelink.url = mas->link.url;
		msg_data.savelink.title = mas->title;
		content_broadcast((struct content *)html,
				  CONTENT_MSG_SAVELINK,
				  &msg_data);

	} else if (mouse & (BROWSER_MOUSE_CLICK_1 | BROWSER_MOUSE_CLICK_2)) {
		if (is_javascript_navigate_url(mas->link.url)) {
			mas->result.action = ACTION_JS;
		} else {
			mas->result.action = ACTION_GO;
		}
	}

	return NSERROR_OK;
}




#ifdef __webos__
static bool summary_node_named(dom_node *n, const char *name);

/* was the link around n one that saves (<a download>)? */
static bool html_link_saved(html_content *html, dom_node *n, nsurl *url)
{
	dom_node *up;
	bool saved = false;

	n = n != NULL ? dom_node_ref(n) : NULL;
	while (n != NULL && !summary_node_named(n, "a") &&
	       !summary_node_named(n, "area")) {
		up = NULL;
		if (dom_node_get_parent_node(n, &up) != DOM_NO_ERR)
			up = NULL;
		dom_node_unref(n);
		n = up;
	}
	if (n == NULL)
		return false;
	if (html->jsthread != NULL) {
		saved = js_call_with_node(html->jsthread, "__nsSaveLink", n);
	} else {
		/* (without scripts, by the name in the address) */
		dom_string *name = NULL;
		bool has = false;
		if (dom_string_create((const uint8_t *) "download", 8,
				&name) == DOM_NO_ERR) {
			dom_element_has_attribute(n, name, &has);
			dom_string_unref(name);
		}
		if (has && nsurl_compare(url, content_get_url(&html->base),
				NSURL_SCHEME | NSURL_HOST | NSURL_PORT)) {
			browser_window_navigate(html->bw, url,
					content_get_url(&html->base),
					BW_NAVIGATE_DOWNLOAD, NULL, NULL,
					NULL);
			saved = true;
		}
	}
	dom_node_unref(n);
	return saved;
}
#endif

/* is n an element called name (case-insensitive)? */
static bool summary_node_named(dom_node *n, const char *name)
{
	dom_string *nm = NULL;
	bool is = false;
	dom_node_type t;
	if (dom_node_get_node_type(n, &t) != DOM_NO_ERR ||
	    t != DOM_ELEMENT_NODE)
		return false;
	if (dom_node_get_node_name(n, &nm) == DOM_NO_ERR && nm != NULL) {
		is = strcasecmp(dom_string_data(nm), name) == 0;
		dom_string_unref(nm);
	}
	return is;
}

/* the page cancelled the click on a check box or radio button */
static void html_check_restore(html_content *html, dom_node *node, bool on)
{
	struct form_control *g = html->forms != NULL ?
		html_forms_get_control_for_node(html->forms, node) : NULL;

	dom_html_input_element_set_checked((dom_html_input_element *) node, on);
	if (g != NULL) {
		g->selected = on;
		if (g->box != NULL)
			html__redraw_a_box(html, g->box);
	}
#ifdef __webos__
	html_webos_tree_changed(html);
#endif
}

/* the first form control inside a label */
static dom_node *label_inner_control(dom_node *n)
{
	static const char *names[] = { "input", "select", "textarea",
		"button", NULL };
	dom_node *c = NULL, *next, *found = NULL;
	int i;

	dom_node_get_first_child(n, &c);
	while (c != NULL && found == NULL) {
		for (i = 0; names[i] != NULL && found == NULL; i++)
			if (summary_node_named(c, names[i]))
				found = dom_node_ref(c);
		if (found == NULL)
			found = label_inner_control(c);
		next = NULL;
		if (found == NULL)
			dom_node_get_next_sibling(c, &next);
		dom_node_unref(c);
		c = next;
	}
	return found;
}

/**
 * HTML activation behaviour of <label>: a click on it (not on something
 * interactive inside it) is a click on its form control.
 *
 * \return true if there was a label
 */
static bool html_label_activate(html_content *html, dom_node *node)
{
	static const char *stop[] = { "a", "button", "input", "select",
		"textarea", "summary", NULL };
	dom_node *n = dom_node_ref(node), *up, *control = NULL;
	struct form_control *g;
	int i;

	while (n != NULL && !summary_node_named(n, "label")) {
		for (i = 0; stop[i] != NULL; i++)
			if (summary_node_named(n, stop[i])) {
				dom_node_unref(n);
				return false;
			}
		up = NULL;
		html_composed_parent(n, &up);
		dom_node_unref(n);
		n = up;
	}
	if (n == NULL)
		return false;

	{
		dom_string *k = NULL, *id = NULL;
		dom_element *e = NULL;
		if (dom_string_create((const uint8_t *)"for", 3, &k) ==
				DOM_NO_ERR) {
			if (dom_element_get_attribute(n, k, &id) !=
					DOM_NO_ERR)
				id = NULL;
			dom_string_unref(k);
		}
		if (id != NULL) {
			if (dom_document_get_element_by_id(html->document, id,
					&e) == DOM_NO_ERR && e != NULL)
				control = (dom_node *) e;
			dom_string_unref(id);
		} else {
			control = label_inner_control(n);
		}
	}
	dom_node_unref(n);
	if (control == NULL)
		return true;

	if (html->jsthread != NULL && js_label_click(html->jsthread, control)) {
		dom_node_unref(control);
		return true;
	}
	/* without scripts */
	g = html->forms != NULL ? html_forms_get_control_for_node(html->forms,
			control) : NULL;
	if (g != NULL && g->type == GADGET_CHECKBOX) {
		g->selected = !g->selected;
		dom_html_input_element_set_checked(
			(dom_html_input_element *) control, g->selected);
		if (g->box != NULL)
			html__redraw_a_box(html, g->box);
#ifdef __webos__
		html_webos_tree_changed(html);
#endif
	} else if (g != NULL && g->type == GADGET_RADIO && g->box != NULL) {
		form_radio_set(g);
	} else if (g != NULL && g->type == GADGET_FILE) {
		union content_msg_data msg_data;
		msg_data.gadget_click.gadget = g;
		content_broadcast((struct content *) html,
				CONTENT_MSG_GADGETCLICK, &msg_data);
	}
	dom_node_unref(control);
	return true;
}

/**
 * HTML activation behaviour of <summary>: a click on a details element's
 * summary (not on interactive content inside it) toggles the details'
 * open attribute and then fires "toggle" at the details.
 */
static void html_summary_activate(dom_node *node)
{
	static const char *stop[] = { "a", "button", "input", "select",
		"textarea", "label", "details", NULL };
	dom_node *n = dom_node_ref(node), *up;
	while (n != NULL) {
		int i;
		for (i = 0; stop[i] != NULL; i++)
			if (summary_node_named(n, stop[i]))
				break;
		if (stop[i] != NULL)
			break;
		if (summary_node_named(n, "summary")) {
			dom_node *d = NULL, *c = NULL, *nx;
			if (dom_node_get_parent_node(n, &d) == DOM_NO_ERR &&
			    d != NULL && summary_node_named(d, "details")) {
				/* only the first summary child counts */
				dom_node_get_first_child(d, &c);
				while (c != NULL && !summary_node_named(c, "summary")) {
					nx = NULL;
					dom_node_get_next_sibling(c, &nx);
					dom_node_unref(c);
					c = nx;
				}
				if (c == n) {
					dom_string *open = NULL, *tog = NULL, *e = NULL;
					bool has = false;
					if (dom_string_create((const uint8_t *)"open", 4, &open) == DOM_NO_ERR &&
					    dom_string_create((const uint8_t *)"toggle", 6, &tog) == DOM_NO_ERR &&
					    dom_string_create((const uint8_t *)"", 0, &e) == DOM_NO_ERR) {
						dom_element_has_attribute(d, open, &has);
						if (has)
							dom_element_remove_attribute(d, open);
						else
							dom_element_set_attribute(d, open, e);
						fire_generic_dom_event(tog, d, false, false);
					}
					if (open) dom_string_unref(open);
					if (tog) dom_string_unref(tog);
					if (e) dom_string_unref(e);
				}
				if (c != NULL)
					dom_node_unref(c);
			}
			if (d != NULL)
				dom_node_unref(d);
			break;
		}
		up = NULL;
		html_composed_parent(n, &up);
		dom_node_unref(n);
		n = up;
	}
	if (n != NULL)
		dom_node_unref(n);
}

/**
 * process mouse activity if it is not anything else
 */
static nserror
default_mouse_action(html_content *html,
		  struct browser_window *bw,
		  browser_mouse_state mouse,
		  int x, int y,
		  struct mouse_action_state *mas)
{
	struct content *c = (struct content *)html;
	bool done = false;

	/* frame resizing */
	if (browser_window_frame_resize_start(bw, mouse, x, y, &mas->result.pointer)) {
		if (mouse & (BROWSER_MOUSE_DRAG_1 | BROWSER_MOUSE_DRAG_2)) {
			mas->result.status = messages_get("FrameDrag");
		}
		done = true;
	}

	/* if clicking in the main page, remove the selection from any
	 * text areas */
	if (!done) {
		union html_selection_owner sel_owner;
		bool click;
		click = mouse & (BROWSER_MOUSE_PRESS_1 | BROWSER_MOUSE_PRESS_2 |
				 BROWSER_MOUSE_CLICK_1 | BROWSER_MOUSE_CLICK_2 |
				 BROWSER_MOUSE_DRAG_1 | BROWSER_MOUSE_DRAG_2);

		if (click && html->focus_type != HTML_FOCUS_SELF) {
			union html_focus_owner fo;
			fo.self = true;
			html_set_focus(html, HTML_FOCUS_SELF, fo,
				       true, 0, 0, 0, NULL);
		}
		if (click && html->selection_type != HTML_SELECTION_SELF) {
			sel_owner.none = true;
			html_set_selection(html, HTML_SELECTION_NONE,
					   sel_owner, true);
		}

		if (mas->text.box) {
			int pixel_offset;
			size_t idx;
			plot_font_style_t fstyle;

			font_plot_style_from_css(&html->unit_len_ctx,
						 mas->text.box->style,
						 &fstyle);

			guit->layout->position(&fstyle,
					       mas->text.box->text,
					       mas->text.box->length,
					       x - mas->text.box_x,
					       &idx,
					       &pixel_offset);

			if (selection_click(html->sel,
					    html->bw,
					    mouse,
					    mas->text.box->byte_offset + idx)) {
				/* key presses must be directed at the
				 * main browser window, paste text
				 * operations ignored */
				html_drag_type drag_type;
				union html_drag_owner drag_owner;

				if (selection_dragging(html->sel)) {
					drag_type = HTML_DRAG_SELECTION;
					drag_owner.no_owner = true;
					html_set_drag_type(html,
							   drag_type,
							   drag_owner,
							   NULL);
					mas->result.status = messages_get("Selecting");
				}

				done = true;
			}

		} else if (mouse & BROWSER_MOUSE_PRESS_1) {
			sel_owner.none = true;
			selection_clear(html->sel, true);
		}

		if (selection_active(html->sel)) {
			sel_owner.none = false;
			html_set_selection(html,
					   HTML_SELECTION_SELF,
					   sel_owner,
					   true);
		} else if (click &&
			   html->selection_type != HTML_SELECTION_NONE) {
			sel_owner.none = true;
			html_set_selection(html,
					   HTML_SELECTION_NONE,
					   sel_owner,
					   true);
		}
	}

	if (!done) {
		union content_msg_data msg_data;
		if (mas->title) {
			mas->result.status = mas->title;
		}

		if (mouse & BROWSER_MOUSE_DRAG_1) {
			if (mouse & BROWSER_MOUSE_MOD_2) {
				msg_data.dragsave.type = CONTENT_SAVE_COMPLETE;
				msg_data.dragsave.content = NULL;
				content_broadcast(c,
						  CONTENT_MSG_DRAGSAVE,
						  &msg_data);
			} else {
				if (mas->drag_candidate == NULL) {
					browser_window_page_drag_start(bw,
								       x, y);
				} else {
					html_box_drag_start(mas->drag_candidate,
							    x, y);
				}
				mas->result.pointer = BROWSER_POINTER_MOVE;
			}
		} else if (mouse & BROWSER_MOUSE_DRAG_2) {
			if (mouse & BROWSER_MOUSE_MOD_2) {
				msg_data.dragsave.type = CONTENT_SAVE_SOURCE;
				msg_data.dragsave.content = NULL;
				content_broadcast(c,
						  CONTENT_MSG_DRAGSAVE,
						  &msg_data);
			} else {
				if (mas->drag_candidate == NULL) {
					browser_window_page_drag_start(bw,
								       x, y);
				} else {
					html_box_drag_start(mas->drag_candidate,
							    x, y);
				}
				mas->result.pointer = BROWSER_POINTER_MOVE;
			}
		}
	}

	if (mouse && mouse < BROWSER_MOUSE_MOD_1) {
		/* ensure key presses still act on the browser window */
		union html_focus_owner fo;
		fo.self = true;
		html_set_focus(html, HTML_FOCUS_SELF, fo, true, 0, 0, 0, NULL);
	}

	return NSERROR_OK;
}


#ifdef __webos__
/**
 * Select the word of text under (x, y): a touch long press, which the
 * front end sends as a lone BROWSER_MOUSE_DOUBLE_CLICK.
 */
static bool
html_select_word(html_content *html, int x, struct mouse_action_state *mas)
{
	struct box *tb = mas->text.box;
	plot_font_style_t fstyle;
	union html_selection_owner sel_owner;
	union html_focus_owner fo;
	size_t idx, s, e;
	int pixel_offset;

#define WORD_CHAR(c) (((unsigned char)(c) >= 0x80) || \
		      ((c) >= '0' && (c) <= '9') || \
		      ((c) >= 'a' && (c) <= 'z') || \
		      ((c) >= 'A' && (c) <= 'Z') || \
		      (c) == '_' || (c) == '\'')

	if (tb == NULL || tb->text == NULL || tb->length == 0)
		return false;

	font_plot_style_from_css(&html->unit_len_ctx, tb->style, &fstyle);
	guit->layout->position(&fstyle, tb->text, tb->length,
			       x - mas->text.box_x, &idx, &pixel_offset);
	if (idx >= tb->length)
		idx = tb->length - 1;

	s = e = idx;
	if (WORD_CHAR(tb->text[idx])) {
		while (s > 0 && WORD_CHAR(tb->text[s - 1]))
			s--;
		while (e < tb->length && WORD_CHAR(tb->text[e]))
			e++;
	} else {
		/* not on a word: select the single character */
		e = idx + 1;
		while (e < tb->length &&
		       ((unsigned char)tb->text[e] & 0xC0) == 0x80)
			e++;
	}
#undef WORD_CHAR

	fo.self = true;
	html_set_focus(html, HTML_FOCUS_SELF, fo, true, 0, 0, 0, NULL);
	selection_clear(html->sel, true);
	selection_set_position(html->sel,
			       tb->byte_offset + s, tb->byte_offset + e);
	sel_owner.none = false;
	html_set_selection(html, HTML_SELECTION_SELF, sel_owner, true);
	return true;
}

/**
 * The text box holding byte idx of the selection's text representation.
 * An end may lie at a box's end (or after its trailing space).
 */
static struct box *html_webos_sel_box(struct box *root, unsigned idx, bool end)
{
	struct box *b = root;

	while (b != NULL) {
		if (b->text != NULL && b->object == NULL &&
		    b->type == BOX_TEXT) {
			unsigned off = b->byte_offset, len = b->length;
			if (end ? (idx > off && idx <= off + len + 1) :
				  (idx >= off && idx < off + len))
				return b;
		}
		if (b->children != NULL) {
			b = b->children;
			continue;
		}
		while (b != NULL && b != root && b->next == NULL)
			b = b->parent;
		if (b == NULL || b == root)
			break;
		b = b->next;
	}
	return NULL;
}

/* x of byte idx within text box b, relative to the box */
static int html_webos_sel_x(html_content *html, struct box *b, unsigned idx)
{
	plot_font_style_t fs;
	size_t n = idx - b->byte_offset;
	int w = 0;

	if (n > b->length)
		n = b->length;
	font_plot_style_from_css(&html->unit_len_ctx, b->style, &fs);
	if (n > 0 && guit->layout->width(&fs, b->text, n, &w) != NSERROR_OK)
		w = 0;
	return w;
}

/* exported interface documented in html/webos_sel.h */
bool html_webos_selection_ends(struct content *c, int *sx, int *sy, int *sh,
		int *ex, int *ey, int *eh)
{
	html_content *html = (html_content *) c;
	struct box *b;
	unsigned s, e;
	int x, y;

	if (c == NULL || html->layout == NULL || html->sel == NULL ||
	    html->selection_type != HTML_SELECTION_SELF ||
	    !selection_get_range(html->sel, &s, &e))
		return false;
	b = html_webos_sel_box(html->layout, s, false);
	if (b == NULL || b->style == NULL)
		return false;
	box_coords(b, &x, &y);
	*sx = x + html_webos_sel_x(html, b, s);
	*sy = y;
	*sh = b->height;
	b = html_webos_sel_box(html->layout, e, true);
	if (b == NULL || b->style == NULL)
		return false;
	box_coords(b, &x, &y);
	*ex = x + html_webos_sel_x(html, b, e);
	*ey = y;
	*eh = b->height;
	return true;
}

/* exported interface documented in html/webos_sel.h */
int html_webos_selection_move(struct content *c, int which, int x, int y)
{
	html_content *html = (html_content *) c;
	struct box *box;
	plot_font_style_t fs;
	unsigned s, e, anchor, idx;
	size_t i = 0;
	int dx, dy, pix;

	if (html->layout == NULL || html->sel == NULL ||
	    !selection_get_range(html->sel, &s, &e))
		return which;
	box = box_pick_text_box(html, x, y, which ? 1 : -1, &dx, &dy);
	if (box == NULL || box->text == NULL)
		return which;
	font_plot_style_from_css(&html->unit_len_ctx, box->style, &fs);
	guit->layout->position(&fs, box->text, box->length, dx, &i, &pix);
	idx = box->byte_offset + i;

	anchor = which ? s : e;
	if (idx == anchor)
		return which;
	if (idx < anchor) {
		s = idx;
		e = anchor;
		which = 0;
	} else {
		s = anchor;
		e = idx;
		which = 1;
	}
	selection_set_position(html->sel, s, e);
	return which;
}
#endif

/**
 * handle non dragging mouse actions
 */

#ifdef __webos__
/*
 * Touch hover.  A touch screen has no pointer, so the element last tapped
 * (and its ancestors) are :hover, and get mouseover / mouseenter (and
 * mouseout / mouseleave when the hover moves on), as in mobile browsers.
 * When that reveals content (a drop-down menu opened by :hover or by a
 * mouseover handler), the tap only opens it: a second tap activates.
 */

#define HOVER_CHAIN_MAX 48

/* ns_web.c */
void nsweb_box_page_rect(struct box *b, int *px0, int *py0, int *px1,
		int *py1);

enum touch_hover_result {
	TOUCH_HOVER_NONE,	/**< box tree unchanged: carry on */
	TOUCH_HOVER_REBOXED,	/**< box tree rebuilt: hit test again */
	TOUCH_HOVER_CONSUMED,	/**< the tap opened something: stop */
};

/* the element chain from n (or its parent element) up; refs held */
static unsigned int touch_hover_chain(dom_node *n, dom_node **chain)
{
	unsigned int count = 0;

	if (n == NULL)
		return 0;
	dom_node_ref(n);
	while (n != NULL && count < HOVER_CHAIN_MAX) {
		dom_node *parent = NULL;
		dom_node_type type;
		if (dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE) {
			chain[count++] = n;
		} else {
			dom_node_unref(n);
		}
		if (html_flat_parent(n, &parent) != DOM_NO_ERR)
			parent = NULL;
		n = parent;
	}
	if (n != NULL)
		dom_node_unref(n);
	return count;
}

static void touch_hover_chain_free(dom_node **chain, unsigned int count)
{
	unsigned int i;
	for (i = 0; i < count; i++)
		dom_node_unref(chain[i]);
}

static bool touch_hover_in(dom_node **chain, unsigned int count, dom_node *n)
{
	unsigned int i;
	for (i = 0; i < count; i++)
		if (chain[i] == n)
			return true;
	return false;
}

/* elements that never show, hidden or not */
static bool touch_hover_ignored(dom_node *el)
{
	static const char *const names[] = { "SCRIPT", "STYLE", "TEMPLATE",
		"NOSCRIPT", "LINK", "META", "TITLE", "HEAD", "BR", "WBR",
		"OPTION", "OPTGROUP", "DATALIST", "PARAM", "SOURCE", "TRACK",
		"AREA", "MAP", "BASE", "COL", "COLGROUP", NULL };
	dom_string *name = NULL;
	bool ignored = false;
	unsigned int i;

	if (dom_node_get_node_name(el, &name) != DOM_NO_ERR || name == NULL)
		return true;
	for (i = 0; names[i] != NULL; i++)
		if (strcasecmp(dom_string_data(name), names[i]) == 0) {
			ignored = true;
			break;
		}
	if (!ignored && strcasecmp(dom_string_data(name), "INPUT") == 0) {
		dom_string *type = NULL;
		if (dom_element_get_attribute(el, corestring_dom_type, &type) ==
				DOM_NO_ERR && type != NULL) {
			ignored = strcasecmp(dom_string_data(type),
					"hidden") == 0;
			dom_string_unref(type);
		}
	}
	dom_string_unref(name);
	return ignored;
}

/* has e a child or grandchild element that is not shown: no box, or
 * visibility: hidden (the usual drop-down menu) */
static bool touch_hover_has_hidden(dom_node *e, int depth)
{
	dom_node *c = NULL, *next;
	bool found = false;

	if (dom_node_get_first_child(e, &c) != DOM_NO_ERR)
		return false;
	while (c != NULL && !found) {
		dom_node_type type;
		if (dom_node_get_node_type(c, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE && !touch_hover_ignored(c)) {
			struct box *b = box_for_node(c);
			if (b == NULL || (b->style != NULL &&
					css_computed_visibility(b->style) ==
					CSS_VISIBILITY_HIDDEN))
				found = true;
			else if (depth > 1)
				found = touch_hover_has_hidden(c, depth - 1);
		}
		next = NULL;
		if (dom_node_get_next_sibling(c, &next) != DOM_NO_ERR)
			next = NULL;
		dom_node_unref(c);
		c = next;
	}
	if (c != NULL)
		dom_node_unref(c);
	return found;
}

/* how much there is to see: visible text, images, controls and frames, and
 * the ones among them with an area.  (Not mere boxes: a button's ripple or
 * focus ring appearing is no menu, and the tap is meant for the button.)
 * \param actions  count only what can be used: links and controls */
static unsigned long touch_hover_measure(struct box *root, bool actions)
{
	unsigned long m = 0;
	struct box *b = root;

	while (b != NULL) {
		bool shown = true;
		if (b->style != NULL) {
			css_fixed opacity = INTTOFIX(1);
			if (css_computed_visibility(b->style) ==
					CSS_VISIBILITY_HIDDEN)
				shown = false;
			else if (css_computed_opacity(b->style, &opacity) ==
					CSS_OPACITY_SET && opacity <= 0)
				shown = false;
		}
		if (shown && (actions ? b->href != NULL || b->gadget != NULL :
			      (b->type == BOX_TEXT && b->length > 0) ||
			      b->object != NULL || b->gadget != NULL ||
			      b->iframe != NULL)) {
			m++;
			if (b->width > 0 && b->height > 0)
				m++;
		}
		if (shown && b->children != NULL) {
			b = b->children;
			continue;
		}
		while (b != NULL && b != root && b->next == NULL)
			b = b->parent;
		if (b == NULL || b == root)
			break;
		b = b->next;
	}
	return m;
}

/* the box to measure for an element: what an inline one shows is beside it */
static struct box *touch_hover_box(dom_node *n)
{
	struct box *b = n != NULL ? box_for_node(n) : NULL;
	while (b != NULL && b->parent != NULL && (b->type == BOX_INLINE ||
			b->type == BOX_INLINE_CONTAINER))
		b = b->parent;
	return b;
}

/* is an element something one taps, going by what it is or says it is */
static bool tap_is_control(dom_node *el)
{
	static const char *const names[] = { "BUTTON", "SELECT", "SUMMARY",
		"LABEL", NULL };
	static const char *const roles[] = { "button", "link", "option",
		"menuitem", "menuitemcheckbox", "menuitemradio", "tab",
		"checkbox", "radio", "switch", "treeitem", NULL };
	static dom_string *role_name, *onclick_name;
	dom_string *v = NULL;
	bool hit = false, has = false;
	int i;

	if (dom_node_get_node_name(el, &v) == DOM_NO_ERR && v != NULL) {
		const char *n = dom_string_data(v);
		for (i = 0; names[i] != NULL && !hit; i++)
			hit = strcasecmp(n, names[i]) == 0;
		if (strcasecmp(n, "A") == 0 &&
		    dom_element_has_attribute(el, corestring_dom_href,
				&has) == DOM_NO_ERR)
			hit = has;
		if (strcasecmp(n, "VIDEO") == 0 ||
		    strcasecmp(n, "AUDIO") == 0) {
			struct box *b = box_for_node(el);
			hit = b != NULL && (b->flags & PLAY_BUTTON);
		}
		if (strcasecmp(n, "INPUT") == 0) {
			struct box *b = box_for_node(el);
			hit = b != NULL && b->gadget != NULL &&
				b->gadget->type != GADGET_TEXTBOX &&
				b->gadget->type != GADGET_PASSWORD &&
				b->gadget->type != GADGET_TEXTAREA;
		}
		dom_string_unref(v);
	}
	if (hit)
		return true;
	if (onclick_name == NULL && dom_string_create((const uint8_t *)
			"onclick", 7, &onclick_name) != DOM_NO_ERR)
		return false;
	if (dom_element_has_attribute(el, onclick_name, &has) ==
			DOM_NO_ERR && has)
		return true;
	if (role_name == NULL && dom_string_create((const uint8_t *) "role",
			4, &role_name) != DOM_NO_ERR)
		return false;
	v = NULL;
	if (dom_element_get_attribute(el, role_name, &v) == DOM_NO_ERR &&
	    v != NULL) {
		for (i = 0; roles[i] != NULL && !hit; i++)
			hit = strcasecmp(dom_string_data(v), roles[i]) == 0;
		dom_string_unref(v);
	}
	return hit;
}

static bool tap_has_pointer(dom_node *el)
{
	struct box *b = box_for_node(el);
	lwc_string **urls = NULL;
	return b != NULL && b->style != NULL &&
		css_computed_cursor(b->style, &urls) == CSS_CURSOR_POINTER;
}

/* the element a tap in this chain (innermost first) is for: the nearest
 * control, else the outermost of those with the pointing hand */
static dom_node *tap_target(dom_node **chain, unsigned int count)
{
	unsigned int i;
	dom_node *hand = NULL;

	for (i = 0; i < count && i < 12; i++) {
		if (tap_is_control(chain[i]))
			return chain[i];
		if (tap_has_pointer(chain[i]))
			hand = chain[i];
		else if (hand != NULL)
			break;
	}
	return hand;
}

/* exported function documented in html/private.h */
bool html_webos_tap_rect(struct content *c, struct browser_window *bw,
		int x, int y, struct rect *r)
{
	html_content *html = (html_content *) c;
	static struct mouse_action_state mas;
	dom_node *chain[HOVER_CHAIN_MAX], *t;
	unsigned int n;
	struct box *b;
	bool ok = false;

	if (html->layout == NULL || html->reflowing ||
	    get_mouse_action_node(html, x, y, &mas) != NSERROR_OK ||
	    mas.scroll.bar != NULL)
		return false;
	if (mas.iframe != NULL) {
		struct browser_window *frame = mas.iframe;
		float scale = browser_window_get_scale(bw);
		int px, py;
		browser_window_get_position(frame, false, &px, &py);
		if (scale <= 0 || !browser_window_webos_tap_rect(frame,
				x * scale - px, y * scale - py, r))
			return false;
		r->x0 = (r->x0 + px) / scale;
		r->y0 = (r->y0 + py) / scale;
		r->x1 = (r->x1 + px) / scale;
		r->y1 = (r->y1 + py) / scale;
		return true;
	}
	n = touch_hover_chain(mas.node, chain);
	t = tap_target(chain, n);
	b = t != NULL ? box_for_node(t) : NULL;
	if (b != NULL && b->node == t) {
		nsweb_box_page_rect(b, &r->x0, &r->y0, &r->x1, &r->y1);
		/* (something drawn away from its element: no telling where) */
		ok = r->x1 > r->x0 && r->y1 > r->y0 &&
			x >= r->x0 - 4 && x <= r->x1 + 4 &&
			y >= r->y0 - 4 && y <= r->y1 + 4;
	}
	touch_hover_chain_free(chain, n);
	return ok;
}

/* exported function documented in html/private.h */
int html_webos_touch(struct content *c, struct browser_window *bw, int phase,
		int x, int y, int fx, int fy, struct browser_window **frame)
{
	html_content *html = (html_content *) c;
	static struct mouse_action_state mas;
	dom_node *node;
	int r;

	if (html->webos_paused)
		return 0;	/* just scroll */
	if (phase > 0)
		return js_touch(html->jsthread, NULL, phase, x, y, x, y);
	if (html->layout == NULL || html->reflowing ||
	    get_mouse_action_node(html, fx, fy, &mas) != NSERROR_OK ||
	    mas.scroll.bar != NULL)
		return 0;
	if (mas.iframe != NULL) {
		float scale = browser_window_get_scale(bw);
		int px, py;
		if (scale <= 0)
			return 0;
		*frame = mas.iframe;
		browser_window_get_position(mas.iframe, false, &px, &py);
		return browser_window_webos_touch_in(mas.iframe, phase,
				x * scale - px, y * scale - py,
				fx * scale - px, fy * scale - py, frame);
	}
	/* text fields and the like have their own use for a finger */
	if (!html->webos_touchy || mas.node == NULL ||
	    mas.gadget.control != NULL)
		return 0;
	if (phase < 0)
		return 1;
	node = dom_node_ref(mas.node);
	r = js_touch(html->jsthread, node, 0, x, y, fx, fy);
	dom_node_unref(node);
	return r;
}

/* does following this link leave the document */
static bool touch_hover_link_leaves(html_content *html, nsurl *url)
{
	nsurl *doc = content_get_url(&html->base);
	lwc_string *scheme;
	bool web = false;

	if (url == NULL || doc == NULL)
		return false;
	scheme = nsurl_get_component(url, NSURL_SCHEME);
	if (scheme != NULL) {
		bool m1 = false, m2 = false;
		lwc_string_caseless_isequal(scheme, corestring_lwc_http, &m1);
		lwc_string_caseless_isequal(scheme, corestring_lwc_https, &m2);
		web = m1 || m2;
		lwc_string_unref(scheme);
	}
	return web && !nsurl_compare(url, doc,
			NSURL_COMPLETE & ~NSURL_FRAGMENT);
}

/* (desktop/browser_window.c) */
extern struct browser_window *browser_window_get_root(
		struct browser_window *bw);
extern void browser_window_webos_pause(struct browser_window *bw, bool pause);

static enum touch_hover_result
touch_hover(html_content *html, struct mouse_action_state *mas)
{
	dom_node *oldc[HOVER_CHAIN_MAX], *newc[HOVER_CHAIN_MAX];
	unsigned int no, nn, i;
	unsigned int mut0;
	bool candidate = false, mutated, revealed, closing;
	unsigned long before, after;
	dom_node *target = mas->node, *near = NULL;
	bool link = mas->link.url != NULL, control, whole;

	if (html->layout == NULL || html->document == NULL || target == NULL)
		return TOUCH_HOVER_NONE;

	nn = touch_hover_chain(target, newc);
	if (nn == 0)
		return TOUCH_HOVER_NONE;
	no = touch_hover_chain(html->hover_node, oldc);
	control = !link && tap_target(newc, nn) != NULL;

	if (no > 0 && oldc[0] == newc[0]) {
		/* the same element again: a normal tap.  What a plain
		 * element had revealed closes first (a menu's title) */
		enum touch_hover_result r = TOUCH_HOVER_NONE;
		if (html->hover_revealed && !link && !control &&
		    mas->gadget.control == NULL) {
			for (i = 0; i < no; i++)
				fire_generic_dom_event(corestring_dom_mouseleave,
						oldc[i], false, false);
			fire_generic_dom_event(corestring_dom_mouseout,
					oldc[0], true, true);
			nscss_hover_set(html, NULL);
			dom_node_unref(html->hover_node);
			html->hover_node = NULL;
			html->hover_revealed = false;
			if (html_webos_rebox_sync(html))
				r = TOUCH_HOVER_REBOXED;
			else
				html_webos_tree_changed(html);
		}
		touch_hover_chain_free(oldc, no);
		touch_hover_chain_free(newc, nn);
		return r;
	}

	/* would hovering show something hidden near the tapped element */
	for (i = 0; i < nn && i < 4 && !candidate; i++)
		if (!touch_hover_in(oldc, no, newc[i]))
			candidate = touch_hover_has_hidden(newc[i], 2);

	/* what shows up counts near the tapped element; for a link, whose menu
	 * may be anywhere, in the whole page, unless the page was changing
	 * already */
	whole = link && !html->webos_rebox_pending;
	near = dom_node_ref(newc[nn > 5 ? 3 : 0]);

	mut0 = html->mut_generation;
	if (no > 0) {
		fire_generic_dom_event(corestring_dom_mouseout, oldc[0],
				true, true);
		for (i = 0; i < no; i++)
			if (!touch_hover_in(newc, nn, oldc[i]))
				fire_generic_dom_event(
						corestring_dom_mouseleave,
						oldc[i], false, false);
	}
	fire_generic_dom_event(corestring_dom_mouseover, newc[0], true, true);
	for (i = nn; i-- > 0; )
		if (!touch_hover_in(oldc, no, newc[i]))
			fire_generic_dom_event(corestring_dom_mouseenter,
					newc[i], false, false);
	mutated = html->mut_generation != mut0;

	if (html->hover_node != NULL)
		dom_node_unref(html->hover_node);
	html->hover_node = newc[0];
	dom_node_ref(html->hover_node);
	nscss_hover_set(html, html->hover_node);
	touch_hover_chain_free(oldc, no);
	touch_hover_chain_free(newc, nn);

	closing = html->hover_revealed;
	if (!candidate && !mutated && !closing) {
		dom_node_unref(near);
		return TOUCH_HOVER_NONE;
	}
	if (!candidate && !mutated &&
	    touch_hover_link_leaves(html, mas->link.url)) {
		/* leaving the page anyway: no point closing a menu */
		html->hover_revealed = false;
		dom_node_unref(near);
		return TOUCH_HOVER_NONE;
	}

	before = touch_hover_measure(whole ? html->layout :
			touch_hover_box(near), link);
	if (!html_webos_rebox_sync(html)) {
		/* busy: restyle soon instead */
		html_webos_tree_changed(html);
		dom_node_unref(near);
		return TOUCH_HOVER_NONE;
	}
	after = touch_hover_measure(whole ? html->layout :
			touch_hover_box(near), link);
	dom_node_unref(near);
	revealed = after > before;
	html->hover_revealed = revealed;
	NSLOG(netsurf, INFO, "touch hover: candidate %d mutated %d "
			"shown %lu -> %lu", candidate, mutated, before, after);

	/* (never keep a tap from something made to be tapped: it may never
	 * get one otherwise, as when hovering a row adds a hint to it) */
	if (revealed && (candidate || mutated) && !control &&
	    mas->gadget.control == NULL)
		return TOUCH_HOVER_CONSUMED;
	return TOUCH_HOVER_REBOXED;
}
#endif

static nserror
mouse_action_drag_none(html_content *html,
		       struct browser_window *bw,
		       browser_mouse_state mouse,
		       int x, int y)
{
	nserror res;
	struct content *c = (struct content *)html;
	union content_msg_data msg_data;
	lwc_string *path;

	/**
	 * computed state
	 *
	 * not on heap to avoid allocation or stack because it is large
	 */
	static struct mouse_action_state mas;
	bool check_was = false;	/* a radio button's state before */

	res = get_mouse_action_node(html, x, y, &mas);
	if (res != NSERROR_OK) {
		return res;
	}

#ifdef __webos__
	if (mouse & (BROWSER_MOUSE_CLICK_1 | BROWSER_MOUSE_PRESS_1))
		nsu_getmonotonic_ms(&html->webos_tap_ms);
	/* a page the user stopped goes on when something in it is used.  A
	 * link that leaves it needs none of its scripts */
	if ((mouse & BROWSER_MOUSE_CLICK_1) && html->webos_paused &&
	    mas.iframe == NULL && mas.scroll.bar == NULL) {
		bool use = mas.gadget.control != NULL;
		if (!use && mas.link.url != NULL) {
			use = !touch_hover_link_leaves(html, mas.link.url);
		} else if (!use && mas.node != NULL) {
			dom_node *chain[HOVER_CHAIN_MAX];
			unsigned int n = touch_hover_chain(mas.node, chain);
			use = tap_target(chain, n) != NULL;
			touch_hover_chain_free(chain, n);
		}
		if (use)
			browser_window_webos_pause(browser_window_get_root(bw),
					false);
	}
	/* a form control does its own thing when tapped (a checkbox laid
	 * over a menu button opens the menu by :checked): hovering it first
	 * would only rebuild the page once more */
	if ((mouse & BROWSER_MOUSE_CLICK_1) &&
	    mouse != BROWSER_MOUSE_DOUBLE_CLICK && mas.scroll.bar == NULL &&
	    mas.iframe == NULL && mas.gadget.control == NULL) {
		switch (touch_hover(html, &mas)) {
		case TOUCH_HOVER_CONSUMED:
			return NSERROR_OK;
		case TOUCH_HOVER_REBOXED:
			if (html->layout == NULL)
				return NSERROR_OK;
			res = get_mouse_action_node(html, x, y, &mas);
			if (res != NSERROR_OK)
				return res;
			break;
		case TOUCH_HOVER_NONE:
			break;
		}
	}
	/* what comes before a click: pointerdown, mousedown, pointerup and
	 * mouseup, where the finger is */
	if ((mouse & BROWSER_MOUSE_CLICK_1) &&
	    mouse != BROWSER_MOUSE_DOUBLE_CLICK && mas.scroll.bar == NULL &&
	    mas.iframe == NULL && mas.html_object.box == NULL &&
	    mas.node != NULL) {
		dom_node *tapped = dom_node_ref(mas.node);

		html_tap_event.x = x;
		html_tap_event.y = y;
		html_tap_event.on = true;
		if (fire_generic_dom_event(corestring_dom_pointerdown, tapped,
				true, true)) {
			fire_generic_dom_event(corestring_dom_mousedown,
					tapped, true, true);
			fire_generic_dom_event(corestring_dom_pointerup,
					tapped, true, true);
			fire_generic_dom_event(corestring_dom_mouseup,
					tapped, true, true);
		} else {
			/* cancelled: no mouse events, but still a click */
			fire_generic_dom_event(corestring_dom_pointerup,
					tapped, true, true);
		}
		html_tap_event.on = false;
		/* a script may have had the page laid out again: the boxes
		 * found before are gone */
		if (html->layout == NULL) {
			dom_node_unref(tapped);
			return NSERROR_OK;
		}
		res = get_mouse_action_node(html, x, y, &mas);
		if (res != NSERROR_OK) {
			dom_node_unref(tapped);
			return res;
		}
		if (mas.node != tapped) {
			/* something else is there now (a menu that opened
			 * under the finger): that wasn't tapped */
			html_tap_event.on = true;
			fire_generic_dom_event(corestring_dom_click, tapped,
					true, true);
			html_tap_event.on = false;
			dom_node_unref(tapped);
			return NSERROR_OK;
		}
		dom_node_unref(tapped);
	}
	if (mouse == BROWSER_MOUSE_DOUBLE_CLICK &&
	    mas.gadget.control == NULL &&
	    mas.iframe == NULL &&
	    mas.text.box != NULL) {
		html_select_word(html, x, &mas);
		return NSERROR_OK;
	}
#endif

	if (mas.scroll.bar) {
		mas.result.status = scrollbar_mouse_status_to_message(
				scrollbar_mouse_action(mas.scroll.bar,
						       mouse,
						       mas.scroll.mouse_x,
						       mas.scroll.mouse_y));
		mas.result.pointer = BROWSER_POINTER_DEFAULT;

	} else if (mas.gadget.control) {
		check_was = mas.gadget.control->selected;
		res = gadget_mouse_action(html, mouse, x, y, &mas);

	} else if ((mas.object != NULL) && (mouse & BROWSER_MOUSE_MOD_2)) {

		if (mouse & BROWSER_MOUSE_DRAG_2) {
			msg_data.dragsave.type = CONTENT_SAVE_NATIVE;
			msg_data.dragsave.content = mas.object;
			content_broadcast(c, CONTENT_MSG_DRAGSAVE, &msg_data);

		} else if (mouse & BROWSER_MOUSE_DRAG_1) {
			msg_data.dragsave.type = CONTENT_SAVE_ORIG;
			msg_data.dragsave.content = mas.object;
			content_broadcast(c, CONTENT_MSG_DRAGSAVE, &msg_data);
		}

		/* \todo should have a drag-saving object msg */

	} else if (mas.iframe != NULL) {
		/* the page in there has done it all, events too.  (mas is
		 * static and now holds what that page found: going on would
		 * click its element a second time, from here) */
		return iframe_mouse_action(bw, mouse, x, y, &mas);

	} else if (mas.html_object.box != NULL) {
		return html_object_mouse_action(html, bw, mouse, x, y, &mas);

	} else if (mas.link.url != NULL) {
		res = link_mouse_action(html, bw, mouse, x, y, &mas);

	} else {
		res = default_mouse_action(html, bw, mouse, x, y, &mas);

	}
	if (res != NSERROR_OK) {
		return res;
	}

	/* send status and pointer message */
	if (mas.result.action != ACTION_NOSEND) {
		msg_data.explicit_status_text = mas.result.status;
		content_broadcast(c, CONTENT_MSG_STATUS, &msg_data);

		msg_data.pointer = mas.result.pointer;
		content_broadcast(c, CONTENT_MSG_POINTER, &msg_data);
	}

	/* fire dom click event */
	if (mouse & BROWSER_MOUSE_CLICK_1) {
		/* a cancelled click skips the activation behaviour (link
		 * follow, submit): SPA routers handle the link themselves */
		dom_node *check = NULL;
		bool was = false, is = false;

		if (mas.gadget.control != NULL &&
		    (mas.gadget.control->type == GADGET_CHECKBOX ||
		     mas.gadget.control->type == GADGET_RADIO)) {
			check = dom_node_ref(mas.gadget.control->node);
			is = mas.gadget.control->selected;
			was = mas.gadget.control->type == GADGET_CHECKBOX ?
					!is : check_was;
		}
		bool go;

#ifdef __webos__
		html_tap_event.x = x;
		html_tap_event.y = y;
		html_tap_event.on = true;
#endif
		go = fire_generic_dom_event(corestring_dom_click, mas.node,
				true, true);
#ifdef __webos__
		html_tap_event.on = false;
#endif
		if (!go) {
			if (check != NULL && was != is) {
				/* cancelled: as it was */
				html_check_restore(html, check, was);
				is = was;
			}
			if (mas.result.action == ACTION_GO ||
			    mas.result.action == ACTION_JS ||
			    mas.result.action == ACTION_SUBMIT)
				mas.result.action = ACTION_NONE;
		} else if (mas.node != NULL && mas.link.url == NULL &&
			   mas.gadget.control == NULL &&
			   (mas.result.action == ACTION_NONE ||
			    mas.result.action == ACTION_NOSEND)) {
			if (!html_label_activate(html, mas.node))
				html_summary_activate(mas.node);
		}
		if (check != NULL) {
			if (was != is) {
				fire_generic_dom_event(corestring_dom_input,
						check, true, false);
				fire_generic_dom_event(corestring_dom_change,
						check, true, false);
			}
			dom_node_unref(check);
		}
	}

	/* deferred actions that can cause this browser_window to be destroyed
	 * and must therefore be done after set_status/pointer
	 */
	switch (mas.result.action) {
	case ACTION_SUBMIT:
		if (mas.gadget.control->form == NULL) {
			res = html_forms_submit_script_made(html,
					mas.gadget.control,
					browser_window_find_target(bw,
						mas.gadget.target, mouse),
					true);
			break;
		}
#ifdef __webos__
		if (mas.gadget.control->form != NULL &&
		    mas.gadget.control->form->node != NULL)
			html_login_submit(html, mas.gadget.control->form->node);
#endif
#ifdef __webos__
		{
			extern struct dom_node *html_form_submitter;
			bool go;
			html_form_submitter = mas.gadget.control->node;
			go = form_submit_event(mas.gadget.control->form);
			html_form_submitter = NULL;
			if (!go)
				break;
		}
#else
		if (!form_submit_event(mas.gadget.control->form))
			break;
#endif
		/* as the page has it now: the event may have changed it */
		res = html_forms_refresh(html, mas.gadget.control->form,
				mas.gadget.control);
		if (res != NSERROR_OK)
			break;
		res = form_submit(content_get_url(c),
				  browser_window_find_target(bw,
					mas.gadget.control->form->target,
							     mouse),
				  mas.gadget.control->form,
				  mas.gadget.control);
		break;

	case ACTION_GO:
#ifdef __webos__
		if (html_link_saved(html, mas.node, mas.link.url))
			break;
#endif
		res = browser_window_navigate(
				browser_window_find_target(bw,
							   mas.link.target,
							   mouse),
				mas.link.url,
				content_get_url(c),
				BW_NAVIGATE_HISTORY,
				NULL,
				NULL,
				NULL);
		break;

	case ACTION_JS:
		path = nsurl_get_component(mas.link.url, NSURL_PATH);
		if (path != NULL) {
			/* a javascript: URL's script is its percent-decoded
			 * path (URL spec / HTML "navigate to a javascript:
			 * URL"); the stored URL has spaces as %20 etc. */
			const char *p = lwc_string_data(path);
			size_t pl = lwc_string_length(path), i, o = 0;
			char *src = malloc(pl + 1);
			if (src != NULL) {
				for (i = 0; i < pl; i++) {
					if (p[i] == '%' && i + 2 < pl &&
					    isxdigit((unsigned char)p[i + 1]) &&
					    isxdigit((unsigned char)p[i + 2])) {
						char h[3] = { p[i + 1], p[i + 2], 0 };
						src[o++] = (char)strtol(h, NULL, 16);
						i += 2;
					} else {
						src[o++] = p[i];
					}
				}
				src[o] = 0;
				html_exec(c, src, o);
				free(src);
			}
			lwc_string_unref(path);
		}
		break;

	case ACTION_NOSEND:
	case ACTION_NONE:
		res = NSERROR_OK;
		break;
	}

	return res;
}


/* exported interface documented in html/interaction.h */
nserror html_mouse_track(struct content *c,
			 struct browser_window *bw,
			 browser_mouse_state mouse,
			 int x, int y)
{
	return html_mouse_action(c, bw, mouse, x, y);
}


/* exported interface documented in html/interaction.h */
nserror
html_mouse_action(struct content *c,
		  struct browser_window *bw,
		  browser_mouse_state mouse,
		  int x, int y)
{
	html_content *html = (html_content *)c;
	nserror res;

	/* handle open select menu */
	if (html->visible_select_menu != NULL) {
		return mouse_action_select_menu(html, bw, mouse, x, y);
	}

	/* handle content drag */
	switch (html->drag_type) {
	case HTML_DRAG_SELECTION:
		res = mouse_action_drag_selection(html, bw, mouse, x, y);
		break;

	case HTML_DRAG_SCROLLBAR:
		res = mouse_action_drag_scrollbar(html, bw, mouse, x, y);
		break;

	case HTML_DRAG_TEXTAREA_SELECTION:
	case HTML_DRAG_TEXTAREA_SCROLLBAR:
		res = mouse_action_drag_textarea(html, bw, mouse, x, y);
		break;

	case HTML_DRAG_CONTENT_SELECTION:
	case HTML_DRAG_CONTENT_SCROLL:
		res = mouse_action_drag_content(html, bw, mouse, x, y);
		break;

	case HTML_DRAG_NONE:
		res =  mouse_action_drag_none(html, bw, mouse, x, y);
		break;

	default:
		/* Unknown content related drag type */
		assert(0 && "Unknown content related drag type");
	}

	if (res != NSERROR_OK) {
		NSLOG(netsurf, ERROR, "%s", messages_get_errorcode(res));
	}

	return res;
}


#ifdef __webos__
static bool html_webos_letter_waits(void);
/* frontends/framebuffer/gui.c */
extern void webos_show_typed(void);

static void html_webos_typed_cb(void *p)
{
	/* more of them wait: they go in together */
	if (html_webos_letter_waits())
		guit->misc->schedule(20, html_webos_typed_cb, p);
	else
		html_webos_typed_flush(p);
}

/* exported interface documented in html/private.h */
void html_webos_typed_free(html_content *c)
{
	guit->misc->schedule(-1, html_webos_typed_cb, c);
	memset(c->webos_typed, 0, sizeof c->webos_typed);
	c->webos_typed_n = 0;
	if (c->webos_typed_node != NULL)
		dom_node_unref(c->webos_typed_node);
	c->webos_typed_node = NULL;
}

/* exported interface documented in html/private.h */
void html_webos_typed_flush(html_content *c)
{
	uint32_t key[HTML_TYPED_MAX];
	int i, n = c->webos_typed_n;
	dom_node *target, *gn = NULL;
	struct form_control *g;
	char *before = NULL;

	if (n == 0)
		return;
	memcpy(key, c->webos_typed, sizeof key);
	target = c->webos_typed_node;
	c->webos_typed_node = NULL;
	html_webos_typed_free(c);
	textarea_preview_clear();

	/* into what has the focus now, as each would have gone */
	if (c->focus_type == HTML_FOCUS_TEXTAREA &&
	    (g = c->focus_owner.textarea->gadget) != NULL) {
		if (g->node != NULL)
			gn = dom_node_ref((dom_node *) g->node);
		before = strdup(g->value != NULL ? g->value : "");
		for (i = 0; i < n; i++) {
			box_textarea_keypress(c, c->focus_owner.textarea,
					key[i]);
			html_webos_assist_typed(c, key[i]);
		}
		if (gn != NULL && before != NULL &&
		    strcmp(before, g->value != NULL ? g->value : "") != 0)
			fire_generic_dom_event(corestring_dom_input, gn,
					true, false);
		if (before != NULL)
			memset(before, 0, strlen(before));
		free(before);
		if (gn != NULL)
			dom_node_unref(gn);
	}
	if (target != NULL) {
		for (i = 0; i < n; i++)
			fire_dom_keyboard_event(corestring_dom_keyup, target,
					true, true, key[i]);
		dom_node_unref(target);
	}
	memset(key, 0, sizeof key);
}

/** is the next key waiting another letter? */
static bool html_webos_letter_waits(void)
{
	extern int webos_waiting_keys(char *buf, int max);
	char k = 0;

	return webos_waiting_keys(&k, 1) > 0 && k >= 0x20;
}

/**
 * May this letter wait for the next one, to go in with it?
 *
 * Only where the page is slow to handle a key, and never in the one letter
 * boxes of a code (their script moves on after each).
 */
static bool html_webos_may_hold(html_content *c, struct form_control *g,
		uint32_t key)
{
	size_t len = g->value != NULL ? strlen(g->value) : 0;

	return key >= 0x20 && key < 0x7F && c->webos_key_cost >= 60 &&
			c->webos_typed_n < HTML_TYPED_MAX - 1 && len >= 2 &&
			len + c->webos_typed_n + 2 <= g->maxlength &&
			html_webos_letter_waits();
}
#endif

/**
 * Handle keypresses.
 *
 * \param  c	content of type HTML
 * \param  key	The UCS4 character codepoint
 * \return true if key handled, false otherwise
 */
#ifdef __webos__
static bool html_webos_keypress(struct content *c, uint32_t key);

/* the page is being told of a key: see webos_script_input() */
bool html_webos_key_busy;

bool html_keypress(struct content *c, uint32_t key)
{
	html_content *html = (html_content *) c;
	uint64_t t0, t1;
	bool ok, was = html_webos_key_busy;

	nsu_getmonotonic_ms(&t0);
	html_webos_key_busy = true;
	ok = html_webos_keypress(c, key);
	html_webos_key_busy = was;
	nsu_getmonotonic_ms(&t1);
	html->webos_key_now = 0;
	html->webos_key_took = t1 - t0 + 1;
	return ok;
}

static bool html_webos_keypress(struct content *c, uint32_t key)
#else
bool html_keypress(struct content *c, uint32_t key)
#endif
{
	html_content *html = (html_content *) c;
	struct selection *sel = html->sel;

	/** \todo
	 * At the moment, the front end interface for keypress only gives
	 * us a UCS4 key value.  This doesn't doesn't have all the information
	 * we need to fill out the event properly.  We don't get to know about
	 * modifier keys, and things like CTRL+C are passed in as
	 * \ref NS_KEY_COPY_SELECTION, a magic value outside the valid Unicode
	 * range.
	 *
	 * We need to:
	 *
	 * 1. Update the front end interface so that both press and release
	 *    events reach the core.
	 * 2. Stop encoding the special keys like \ref NS_KEY_COPY_SELECTION as
	 *    magic values in the front ends, so we just get the events, e.g.:
	 *    1. Press ctrl
	 *    2. Press c
	 *    3. Release c
	 *    4. Release ctrl
	 * 3. Pass all the new info to the DOM KeyboardEvent events.
	 * 4. If there is a focused element, fire the event at that, instead of
	 *    `html->layout->node`.
	 * 5. Rebuild the \ref NS_KEY_COPY_SELECTION values from the info we
	 *    now get given, and use that for the code below this
	 *    \ref fire_dom_keyboard_event call.
	 * 6. Move the code after this \ref fire_dom_keyboard_event call into
	 *    the default action handler for DOM events.
	 *
	 * This will mean that if the JavaScript event listener does
	 * `event.preventDefault()` then we won't handle the event when
	 * we're not supposed to.
	 */
#ifdef __webos__
	/* the key goes to the focused element (else the body), as
	 * keydown, keypress for characters, the edit and its input event,
	 * then keyup; a cancelled keydown or keypress stops the edit */
	dom_node *ktarget = NULL;
	bool printable = (key >= 0x20 && key < 0x7F) || key > 0x9F ||
			key == NS_KEY_CR || key == NS_KEY_NL;
	bool go = true;

	{
		uint64_t now;
		nsu_getmonotonic_ms(&now);
		if (html->webos_key_behind)
			html->webos_key_cost = now - html->webos_key_ms;
		html->webos_key_behind = false;
		html->webos_key_ms = now;
	}
	/* Enter, an arrow, ...: what was typed before it is in by then */
	if (key < 0x20 || key >= 0x7F)
		html_webos_typed_flush(html);
	html_webos_focus_flush(html);
	if (html->webos_focus_node != NULL) {
		ktarget = dom_node_ref(html->webos_focus_node);
	} else if (html->layout != NULL && html->layout->node != NULL) {
		ktarget = dom_node_ref(html->layout->node);
		{
			dom_html_element *body = NULL;
			if (dom_html_document_get_body(html->document, &body) ==
			    DOM_NO_ERR && body != NULL) {
				dom_node_unref(ktarget);
				ktarget = (dom_node *) body;
			}
		}
	}
	if (ktarget != html->webos_typed_node)
		html_webos_typed_flush(html);
	if (key >= 'a') {
		char held[HTML_TYPED_MAX];
		int i;
		for (i = 0; i < html->webos_typed_n; i++)
			held[i] = (char) html->webos_typed[i];
		key = html_webos_autocap(html, held, i, key, true);
	}
	/* a page can take long over a key: what it types shows before that */
	if (((key >= 0x20 && key < 0x7F) || key == NS_KEY_DELETE_LEFT) &&
	    html->focus_type == HTML_FOCUS_TEXTAREA) {
		html->webos_key_now = key;
		if (html->webos_key_took == 0 || html->webos_key_took >= 25)
			webos_show_typed();
	}
	if (ktarget != NULL) {
		go = fire_dom_keyboard_event(corestring_dom_keydown,
				ktarget, true, true, key);
		if (go && printable)
			go = fire_dom_keyboard_event(corestring_dom_keypress,
					ktarget, true, true, key);
	}
	html->webos_key_now = 0;
	if (!go) {
		if (!html_webos_letter_waits())
			html_webos_typed_flush(html);
		fire_dom_keyboard_event(corestring_dom_keyup, ktarget,
				true, true, key);
		dom_node_unref(ktarget);
		return true;
	}

	switch (html->focus_type) {
	case HTML_FOCUS_CONTENT:
		if (ktarget != NULL)
			dom_node_unref(ktarget);
		return content_keypress(html->focus_owner.content->object, key);

	case HTML_FOCUS_TEXTAREA:
	{
		struct form_control *g = html->focus_owner.textarea->gadget;
		if (g == NULL) {
			if (ktarget != NULL)
				dom_node_unref(ktarget);
			return false;
		}
		if (html->webos_typed_n > 0 ||
		    html_webos_may_hold(html, g, key)) {
			bool more = html_webos_may_hold(html, g, key);

			if (html->webos_typed_n == 0) {
				html->webos_typed_node = ktarget;
				ktarget = NULL;
			}
			html->webos_typed[html->webos_typed_n++] = key;
			if (ktarget != NULL)
				dom_node_unref(ktarget);
			if (more) {
				/* should the next one not come here */
				guit->misc->schedule(50, html_webos_typed_cb,
						html);
			} else {
				html_webos_typed_flush(html);
			}
			return true;
		}
		dom_node *gn = (g->node != NULL) ?
				dom_node_ref((dom_node *) g->node) : NULL;
		char *before = strdup(g->value != NULL ? g->value : "");
		bool ok = (key == NS_KEY_DELETE_LEFT &&
				html_webos_assist_delete(html)) ||
			box_textarea_keypress(html,
				html->focus_owner.textarea, key) == NSERROR_OK;
		html_webos_assist_typed(html, key);
		if (gn != NULL && before != NULL &&
		    strcmp(before, g->value != NULL ? g->value : "") != 0)
			fire_generic_dom_event(corestring_dom_input, gn,
					true, false);
		free(before);
		if (gn != NULL)
			dom_node_unref(gn);
		if (ktarget != NULL) {
			fire_dom_keyboard_event(corestring_dom_keyup,
					ktarget, true, true, key);
			dom_node_unref(ktarget);
		}
		html->webos_key_behind = html_webos_letter_waits();
		return ok;
	}

	default:
		if (ktarget != NULL) {
			fire_dom_keyboard_event(corestring_dom_keyup,
					ktarget, true, true, key);
			dom_node_unref(ktarget);
		}
		break;
	}
#else
	if (html->layout != NULL && html->layout->node != NULL) {
		fire_dom_keyboard_event(corestring_dom_keydown,
				html->layout->node, true, true, key);
	}

	switch (html->focus_type) {
	case HTML_FOCUS_CONTENT:
		return content_keypress(html->focus_owner.content->object, key);

	case HTML_FOCUS_TEXTAREA:
		if (box_textarea_keypress(html, html->focus_owner.textarea, key) == NSERROR_OK) {
			return true;
		} else {
			return false;
		}

	default:
		/* Deal with it below */
		break;
	}
#endif

	switch (key) {
	case NS_KEY_COPY_SELECTION:
		selection_copy_to_clipboard(sel);
		return true;

	case NS_KEY_CLEAR_SELECTION:
		selection_clear(sel, true);
		return true;

	case NS_KEY_SELECT_ALL:
		selection_select_all(sel);
		return true;

	case NS_KEY_ESCAPE:
		/* if there's no selection, leave Escape for the caller */
		return selection_clear(sel, true);
	}

	return false;
}


/**
 * Callback for in-page scrollbars.
 */
void html_overflow_scroll_callback(void *client_data,
		struct scrollbar_msg_data *scrollbar_data)
{
	struct html_scrollbar_data *data = client_data;
	html_content *html = (html_content *)data->c;
	struct box *box = data->box;
	union content_msg_data msg_data;
	html_drag_type drag_type;
	union html_drag_owner drag_owner;

	switch(scrollbar_data->msg) {
	case SCROLLBAR_MSG_MOVED:

		if (html->reflowing == true) {
			/* Can't redraw during layout, and it will
			 * be redrawn after layout anyway. */
			break;
		}

		html__redraw_a_box(html, box);
#ifdef __webos__
		html_webos_scrolled_box(html, box);
#endif
		break;
	case SCROLLBAR_MSG_SCROLL_START:
	{
		struct rect rect = {
			.x0 = scrollbar_data->x0,
			.y0 = scrollbar_data->y0,
			.x1 = scrollbar_data->x1,
			.y1 = scrollbar_data->y1
		};
		drag_type = HTML_DRAG_SCROLLBAR;
		drag_owner.scrollbar = scrollbar_data->scrollbar;
		html_set_drag_type(html, drag_type, drag_owner, &rect);
	}
		break;
	case SCROLLBAR_MSG_SCROLL_FINISHED:
		drag_type = HTML_DRAG_NONE;
		drag_owner.no_owner = true;
		html_set_drag_type(html, drag_type, drag_owner, NULL);

		msg_data.pointer = BROWSER_POINTER_AUTO;
		content_broadcast(data->c, CONTENT_MSG_POINTER, &msg_data);
		break;
	}
}


/* Documented in html_internal.h */
void html_set_drag_type(html_content *html, html_drag_type drag_type,
		union html_drag_owner drag_owner, const struct rect *rect)
{
	union content_msg_data msg_data;

	assert(html != NULL);

	html->drag_type = drag_type;
	html->drag_owner = drag_owner;

	switch (drag_type) {
	case HTML_DRAG_NONE:
		assert(drag_owner.no_owner == true);
		msg_data.drag.type = CONTENT_DRAG_NONE;
		break;

	case HTML_DRAG_SCROLLBAR:
	case HTML_DRAG_TEXTAREA_SCROLLBAR:
	case HTML_DRAG_CONTENT_SCROLL:
		msg_data.drag.type = CONTENT_DRAG_SCROLL;
		break;

	case HTML_DRAG_SELECTION:
		assert(drag_owner.no_owner == true);
		/* Fall through */
	case HTML_DRAG_TEXTAREA_SELECTION:
	case HTML_DRAG_CONTENT_SELECTION:
		msg_data.drag.type = CONTENT_DRAG_SELECTION;
		break;
	}
	msg_data.drag.rect = rect;

	/* Inform of the content's drag status change */
	content_broadcast((struct content *)html, CONTENT_MSG_DRAG, &msg_data);
}

#ifdef __webos__
/* the value of a text control, for its change event (NULL: not one) */
static char *html_webos_text_value(html_content *c, dom_node *n)
{
	struct form_control *g;

	if (n == NULL || c->forms == NULL)
		return NULL;
	g = html_forms_get_control_for_node(c->forms, n);
	if (g == NULL || (g->type != GADGET_TEXTBOX &&
			  g->type != GADGET_PASSWORD &&
			  g->type != GADGET_TEXTAREA))
		return NULL;
	return strdup(g->value != NULL ? g->value : "");
}

static void html_webos_focus_cb(void *p)
{
	html_webos_focus_flush(p);
}

/* exported interface documented in html/private.h */
bool html_webos_user_active(html_content *c)
{
	uint64_t now;

	nsu_getmonotonic_ms(&now);
	return (c->webos_tap_ms != 0 && now - c->webos_tap_ms < 1000) ||
	       (c->webos_key_ms != 0 && now - c->webos_key_ms < 1000);
}

/** is the focus on n to be shown (:focus-visible)?  Where one types, and what
 * was not tapped: the keys moved it, or a script */
static bool html_webos_focus_shows(html_content *c, dom_node *n)
{
	uint64_t now;
	char *v;

	if (n == NULL)
		return false;
	v = html_webos_text_value(c, n);
	if (v != NULL) {
		free(v);
		return true;
	}
	if (nscss_form_state(n) & NSCSS_STATE_WRITABLE)
		return true;
	nsu_getmonotonic_ms(&now);
	return c->webos_tap_ms == 0 || now - c->webos_tap_ms > 1000 ||
			c->webos_key_ms > c->webos_tap_ms;
}

/* exported interface documented in html/private.h */
void html_webos_set_focus_node(html_content *c, dom_node *n, bool now)
{
	if (nscss_focus_set(c, n, html_webos_focus_shows(c, n)))
		html_webos_tree_changed(c);
	if (n == c->webos_focus_node)
		return;
	if (!c->webos_focus_queued) {
		/* the reference moves to the pending "from" */
		c->webos_focus_from = c->webos_focus_node;
		c->webos_focus_queued = true;
	} else if (c->webos_focus_node != NULL) {
		dom_node_unref(c->webos_focus_node);
	}
	c->webos_focus_node = (n != NULL) ? dom_node_ref(n) : NULL;
	if (now && !c->webos_focus_firing)
		html_webos_focus_flush(c);
	else
		guit->misc->schedule(0, html_webos_focus_cb, c);
}

/* exported interface documented in html/private.h */
void html_webos_focus_flush(html_content *c)
{
	dom_node *from, *to;
	char *v;

	if (!c->webos_focus_queued || c->webos_focus_firing)
		return;
	guit->misc->schedule(-1, html_webos_focus_cb, c);
	c->webos_focus_queued = false;
	from = c->webos_focus_from;
	c->webos_focus_from = NULL;
	to = c->webos_focus_node;
	if (to != NULL)
		dom_node_ref(to);

	c->webos_focus_firing = true;
	if (from != to) {
		if (from != NULL) {
			/* change (if the user edited it), blur, focusout */
			v = html_webos_text_value(c, from);
			if (v != NULL && c->webos_focus_value != NULL &&
			    strcmp(v, c->webos_focus_value) != 0)
				fire_generic_dom_event(corestring_dom_change,
						from, true, false);
			free(v);
			fire_generic_dom_event(corestring_dom_blur, from,
					false, false);
			fire_generic_dom_event(corestring_dom_focusout, from,
					true, false);
		}
		free(c->webos_focus_value);
		c->webos_focus_value = html_webos_text_value(c, to);
		if (to != NULL) {
			fire_generic_dom_event(corestring_dom_focus, to,
					false, false);
			fire_generic_dom_event(corestring_dom_focusin, to,
					true, false);
		}
	}
	c->webos_focus_firing = false;
	if (from != NULL)
		dom_node_unref(from);
	if (to != NULL)
		dom_node_unref(to);
	/* a handler moved focus again: that fires soon */
	if (c->webos_focus_queued)
		guit->misc->schedule(0, html_webos_focus_cb, c);
}

/* the content goes: drop focus state, fire nothing */
void html_webos_focus_free(html_content *c)
{
	guit->misc->schedule(-1, html_webos_focus_cb, c);
	nscss_focus_set(c, NULL, false);
	if (c->webos_focus_node != NULL)
		dom_node_unref(c->webos_focus_node);
	if (c->webos_focus_from != NULL)
		dom_node_unref(c->webos_focus_from);
	c->webos_focus_node = c->webos_focus_from = NULL;
	c->webos_focus_queued = false;
	free(c->webos_focus_value);
	c->webos_focus_value = NULL;
}
#endif

/* Documented in html_internal.h */
void html_set_focus(html_content *html, html_focus_type focus_type,
		union html_focus_owner focus_owner, bool hide_caret,
		int x, int y, int height, const struct rect *clip)
{
	union content_msg_data msg_data;
	int x_off = 0;
	int y_off = 0;
	struct rect cr;
	bool textarea_lost_focus = html->focus_type == HTML_FOCUS_TEXTAREA &&
			focus_type != HTML_FOCUS_TEXTAREA;

	assert(html != NULL);

	switch (focus_type) {
	case HTML_FOCUS_SELF:
		assert(focus_owner.self == true);
		if (html->focus_type == HTML_FOCUS_SELF) {
#ifdef __webos__
			/* an element a script focused loses it */
			html_webos_set_focus_node(html, NULL, false);
#endif
			/* Don't need to tell anyone anything */
			return;
		}
		break;

	case HTML_FOCUS_CONTENT:
		box_coords(focus_owner.content, &x_off, &y_off);
		break;

	case HTML_FOCUS_TEXTAREA:
		box_coords(focus_owner.textarea, &x_off, &y_off);
		break;
	}

	html->focus_type = focus_type;
	html->focus_owner = focus_owner;

#ifdef __webos__
	if (focus_type == HTML_FOCUS_TEXTAREA &&
	    focus_owner.textarea->gadget != NULL)
		html_webos_set_focus_node(html,
				focus_owner.textarea->gadget->node, false);
	else if (focus_type == HTML_FOCUS_SELF)
		html_webos_set_focus_node(html, NULL, false);
#endif

	if (textarea_lost_focus) {
		msg_data.caret.type = CONTENT_CARET_REMOVE;
	} else if (focus_type != HTML_FOCUS_SELF && hide_caret) {
		msg_data.caret.type = CONTENT_CARET_HIDE;
	} else {
		if (clip != NULL) {
			cr = *clip;
			cr.x0 += x_off;
			cr.y0 += y_off;
			cr.x1 += x_off;
			cr.y1 += y_off;
		}

		msg_data.caret.type = CONTENT_CARET_SET_POS;
		msg_data.caret.pos.x = x + x_off;
		msg_data.caret.pos.y = y + y_off;
		msg_data.caret.pos.height = height;
		msg_data.caret.pos.clip = (clip == NULL) ? NULL : &cr;
	}

	/* Inform of the content's drag status change */
	content_broadcast((struct content *)html, CONTENT_MSG_CARET, &msg_data);
}

/* Documented in html_internal.h */
void html_set_selection(html_content *html, html_selection_type selection_type,
		union html_selection_owner selection_owner, bool read_only)
{
	union content_msg_data msg_data;
	struct box *box;
	bool changed = false;
	bool same_type = html->selection_type == selection_type;

	assert(html != NULL);

	if ((selection_type == HTML_SELECTION_NONE &&
			html->selection_type != HTML_SELECTION_NONE) ||
			(selection_type != HTML_SELECTION_NONE &&
			html->selection_type == HTML_SELECTION_NONE))
		/* Existance of selection has changed, and we'll need to
		 * inform our owner */
		changed = true;

	/* Clear any existing selection */
	if (html->selection_type != HTML_SELECTION_NONE) {
		switch (html->selection_type) {
		case HTML_SELECTION_SELF:
			if (same_type)
				break;
			selection_clear(html->sel, true);
			break;
		case HTML_SELECTION_TEXTAREA:
			if (same_type && html->selection_owner.textarea ==
					selection_owner.textarea)
				break;
			box = html->selection_owner.textarea;
			textarea_clear_selection(box->gadget->data.text.ta);
			break;
		case HTML_SELECTION_CONTENT:
			if (same_type && html->selection_owner.content ==
					selection_owner.content)
				break;
			box = html->selection_owner.content;
			content_clear_selection(box->object);
			break;
		default:
			break;
		}
	}

	html->selection_type = selection_type;
	html->selection_owner = selection_owner;

	if (!changed)
		/* Don't need to report lack of change to owner */
		return;

	/* Prepare msg */
	switch (selection_type) {
	case HTML_SELECTION_NONE:
		assert(selection_owner.none == true);
		msg_data.selection.selection = false;
		break;
	case HTML_SELECTION_SELF:
		assert(selection_owner.none == false);
		/* fall through */
	case HTML_SELECTION_TEXTAREA:
	case HTML_SELECTION_CONTENT:
		msg_data.selection.selection = true;
		break;
	default:
		break;
	}
	msg_data.selection.read_only = read_only;

	/* Inform of the content's selection status change */
	content_broadcast((struct content *)html, CONTENT_MSG_SELECTION,
			&msg_data);
}
