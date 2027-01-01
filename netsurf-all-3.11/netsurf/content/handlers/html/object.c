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
 * Processing for html content object operations.
 */

#include <assert.h>
#include <ctype.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <nsutils/time.h>

#include "utils/corestrings.h"
#include "utils/config.h"
#include "utils/log.h"
#include "utils/nsoption.h"
#include "netsurf/content.h"
#include "netsurf/misc.h"
#include "content/hlcache.h"
#include "css/utils.h"
#include "desktop/scrollbar.h"
#include "desktop/gui_internal.h"

#include "html/html.h"
#include "html/private.h"
#include "html/interaction.h"
#include "html/box.h"
#include "html/box_inspect.h"
#include "html/object.h"

/* break reference loop */
static void html_object_refresh(void *p);

/**
 * Retrieve objects used by HTML document
 *
 * \param h  Content to retrieve objects from
 * \param n  Pointer to location to receive number of objects
 * \return Pointer to list of objects
 */
struct content_html_object *html_get_objects(hlcache_handle *h, unsigned int *n)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	assert(c != NULL);
	assert(n != NULL);

	*n = c->num_objects;

	return c->object_list;
}

/**
 * Handle object fetching or loading failure.
 *
 * \param  box         box containing object which failed to load
 * \param  content     document of type CONTENT_HTML
 * \param  background  the object was the background image for the box
 */

static void
html_object_failed(struct box *box, html_content *content, bool background)
{
	/* Nothing to do */
	return;
}

/**
 * Update a box whose content has completed rendering.
 */

static void
html_object_done(struct box *box,
		 hlcache_handle *object,
		 bool background)
{
	struct box *b;

	if (background) {
		box->background = object;
		return;
	}

	box->object = object;

	/* Normalise the box type, now it has been replaced. */
	switch (box->type) {
	case BOX_TABLE:
		box->type = BOX_BLOCK;
		break;
	default:
		/* TODO: Any other box types need mapping? */
		break;
	}

	if (!(box->flags & REPLACE_DIM)) {
		/* invalidate parent min, max widths */
		for (b = box; b; b = b->parent)
			b->max_width = UNKNOWN_MAX_WIDTH;

		/* delete any clones of this box */
		while (box->next && (box->next->flags & CLONE)) {
			/* box_free_box(box->next); */
			box->next = box->next->next;
		}
	}
}


/**
 * Relayout the page for objects that have arrived: one for all those
 * arriving together, and no sooner than reformat_time (three times the
 * last layout took).  A layout per object took 185 ms each on GitHub,
 * whose 20 icon copies froze the browser (and its fetches) for seconds.
 */
void html_object_reformat_cb(void *p)
{
	html_content *c = p;
	c->object_reformat_pending = false;
	if (c->webos_paused) {
		c->webos_paused_layout = true;
		return;
	}
	if (c->base.status == CONTENT_STATUS_READY ||
	    c->base.status == CONTENT_STATUS_DONE)
		content__reformat(&c->base, false, c->base.available_width,
				c->base.available_height);
}

void html_object_schedule_reformat(html_content *c)
{
	uint64_t now;
	int delay = 0;
	if (c->object_reformat_pending)
		return;
	nsu_getmonotonic_ms(&now);
	if (c->base.reformat_time > now)
		delay = (int)(c->base.reformat_time - now);
	c->object_reformat_pending = true;
	guit->misc->schedule(delay, html_object_reformat_cb, c);
}

/**
 * Callback for hlcache_handle_retrieve() for objects with no box.
 */
static nserror
html_object_nobox_callback(hlcache_handle *object,
			   const hlcache_event *event,
			   void *pw)
{
	struct content_html_object *chobject = pw;

	switch (event->type) {
	case CONTENT_MSG_ERROR:
		hlcache_handle_release(object);

		chobject->content = NULL;
		break;

	default:
		break;
	}

	return NSERROR_OK;
}


/**
 * Is this object box an <object> element (which has fallback content)?
 */
static bool html_object_is_object_element(struct content_html_object *o)
{
	dom_html_element_type et;
	if (o->background || o->box == NULL || o->box->node == NULL)
		return false;
	return dom_html_element_get_tag_type(o->box->node, &et) ==
			DOM_NO_ERR && et == DOM_HTML_ELEMENT_TYPE_OBJECT;
}

/**
 * An <object>'s resource failed: show its fallback content.  The element
 * is marked (box_object reads the mark) and the boxes are rebuilt later.
 */
static void html_object_fallback(html_content *c, struct content_html_object *o)
{
	void *old = NULL;
	if (!html_object_is_object_element(o))
		return;
	if (dom_node_set_user_data(o->box->node,
			corestring_dom___ns_key_object_fallback, (void *) 1,
			NULL, &old) != DOM_NO_ERR || old != NULL)
		return;
#ifdef __webos__
	html_webos_tree_changed(c);
#endif
}

/* the load/error event of an <img>: once per image, not again when the
 * box tree is rebuilt and the (cached) image is attached anew */
static void html_object_img_evt(html_content *c, struct dom_node *node,
		struct hlcache_handle *object, bool err)
{
	void *done = err ? (void *) &html_object_img_evt :
			(void *) hlcache_handle_get_content(object);
	void *old = NULL;

	if (dom_node_get_user_data(node, corestring_dom___ns_key_img_evt_data,
			&old) == DOM_NO_ERR && old == done)
		return;
	if (dom_node_set_user_data(node, corestring_dom___ns_key_img_evt_data,
			done, NULL, &old) != DOM_NO_ERR)
		return;
	html_node_evt_queue(c, node, err);
}

/**
 * Callback for hlcache_handle_retrieve() for objects with a box.
 */
static nserror
html_object_callback(hlcache_handle *object,
		     const hlcache_event *event,
		     void *pw)
{
	struct content_html_object *o = pw;
	html_content *c = (html_content *) o->parent;
	int x, y;
	struct box *box;

	box = o->box;

	switch (event->type) {
	case CONTENT_MSG_LOADING:
		if (content_get_http_code(object) >= 400)
			html_object_fallback(c, o);
		if (c->base.status != CONTENT_STATUS_LOADING && c->bw != NULL)
			content_open(object,
					c->bw, &c->base,
					box->object_params);
		break;

	case CONTENT_MSG_READY:
		if (content_can_reformat(object)) {
			/* TODO: avoid knowledge of box internals here */
			content_reformat(object, false,
					box->max_width != UNKNOWN_MAX_WIDTH ?
							box->width : 0,
					box->max_width != UNKNOWN_MAX_WIDTH ?
							box->height : 0);

			/* Adjust parent content for new object size */
			html_object_done(box, object, o->background);
			if (c->base.status == CONTENT_STATUS_READY ||
					c->base.status == CONTENT_STATUS_DONE)
				html_object_schedule_reformat(c);
		}
		break;

	case CONTENT_MSG_DONE:
		c->base.active--;
		NSLOG(netsurf, INFO, "%d fetches active", c->base.active);

		html_object_done(box, object, o->background);

		/* <object>/<embed> elements get a load event */
		if (!o->background && box->node != NULL &&
		    content_get_http_code(object) < 400) {
			dom_html_element_type et = DOM_HTML_ELEMENT_TYPE__COUNT;
			if (dom_html_element_get_tag_type(box->node, &et) ==
					DOM_NO_ERR &&
			    (et == DOM_HTML_ELEMENT_TYPE_OBJECT ||
			     et == DOM_HTML_ELEMENT_TYPE_EMBED))
				html_frame_load_queue(c, box->node);
			/* and <img> ones, for scripts that wait on them
			 * (placeholders swapped for the loaded image) */
			else if (et == DOM_HTML_ELEMENT_TYPE_IMG)
				html_object_img_evt(c, box->node, object, false);
		}

		if (c->base.status != CONTENT_STATUS_LOADING &&
				box->flags & REPLACE_DIM) {
			union content_msg_data data;

			if (c->had_initial_layout == false) {
				break;
			}

			if (!box_visible(box))
				break;

			box_coords(box, &x, &y);

			data.redraw.x = x + box->padding[LEFT];
			data.redraw.y = y + box->padding[TOP];
			data.redraw.width = box->width;
			data.redraw.height = box->height;

			content_broadcast(&c->base, CONTENT_MSG_REDRAW, &data);
		}
		break;

	case CONTENT_MSG_ERROR:
		if (!o->background && box->node != NULL) {
			dom_html_element_type et;
			if (dom_html_element_get_tag_type(box->node, &et) ==
					DOM_NO_ERR &&
			    et == DOM_HTML_ELEMENT_TYPE_IMG)
				html_object_img_evt(c, box->node, object, true);
		}
		html_object_fallback(c, o);
		hlcache_handle_release(object);

		o->content = NULL;

		c->base.active--;
		NSLOG(netsurf, INFO, "%d fetches active", c->base.active);

		html_object_failed(box, c, o->background);

		break;

	case CONTENT_MSG_REDRAW:
		if (c->base.status != CONTENT_STATUS_LOADING) {
			union content_msg_data data = event->data;

			if (c->had_initial_layout == false) {
				break;
			}

			if (!box_visible(box))
				break;

			box_coords(box, &x, &y);

			if (object == box->background) {
				/* Redraw request is for background */
				css_fixed hpos = 0, vpos = 0;
				css_unit hunit = CSS_UNIT_PX;
				css_unit vunit = CSS_UNIT_PX;
				int width = box->padding[LEFT] + box->width +
						box->padding[RIGHT];
				int height = box->padding[TOP] + box->height +
						box->padding[BOTTOM];
				int t, h, l, w;

				/* Need to know background-position */
				css_computed_background_position(box->style,
						&hpos, &hunit, &vpos, &vunit);

				w = content_get_width(box->background);
				if (hunit == CSS_UNIT_PCT) {
					l = css_calc_px(box->style,
							&c->unit_len_ctx,
							hpos, width - w);
				} else {
					l = FIXTOINT(css_unit_len2device_px(
							box->style,
							&c->unit_len_ctx,
							hpos, hunit));
				}

				h = content_get_height(box->background);
				if (vunit == CSS_UNIT_PCT) {
					t = css_calc_px(box->style,
							&c->unit_len_ctx,
							vpos, height - h);
				} else {
					t = FIXTOINT(css_unit_len2device_px(
							box->style,
							&c->unit_len_ctx,
							vpos, vunit));
				}

				/* Redraw area depends on background-repeat */
				switch (css_computed_background_repeat(
						box->style)) {
				case CSS_BACKGROUND_REPEAT_REPEAT:
					data.redraw.x = 0;
					data.redraw.y = 0;
					data.redraw.width = box->width;
					data.redraw.height = box->height;
					break;

				case CSS_BACKGROUND_REPEAT_REPEAT_X:
					data.redraw.x = 0;
					data.redraw.y += t;
					data.redraw.width = box->width;
					break;

				case CSS_BACKGROUND_REPEAT_REPEAT_Y:
					data.redraw.x += l;
					data.redraw.y = 0;
					data.redraw.height = box->height;
					break;

				case CSS_BACKGROUND_REPEAT_NO_REPEAT:
					data.redraw.x += l;
					data.redraw.y += t;
					break;

				default:
					break;
				}

				/* Add offset to box */
				data.redraw.x += x;
				data.redraw.y += y;

			} else {
				/* Non-background case */
				int w = content_get_width(object);
				int h = content_get_height(object);

				if (w != 0 && box->width != w) {
					/* Not showing image at intrinsic
					 * width; need to scale the redraw
					 * request area. */
					data.redraw.x = data.redraw.x *
							box->width / w;
					data.redraw.width =
							data.redraw.width *
							box->width / w;
				}

				if (h != 0 && box->height != w) {
					/* Not showing image at intrinsic
					 * height; need to scale the redraw
					 * request area. */
					data.redraw.y = data.redraw.y *
							box->height / h;
					data.redraw.height =
							data.redraw.height *
							box->height / h;
				}

				data.redraw.x += x + box->padding[LEFT];
				data.redraw.y += y + box->padding[TOP];
			}

			content_broadcast(&c->base, CONTENT_MSG_REDRAW, &data);
		}
		break;

	case CONTENT_MSG_REFRESH:
		if (content_get_type(object) == CONTENT_HTML) {
			/* only for HTML objects */
			guit->misc->schedule(event->data.delay * 1000,
					html_object_refresh, o);
		}

		break;

	case CONTENT_MSG_LINK:
		/* Don't care about favicons that aren't on top level content */
		break;

	case CONTENT_MSG_GETTHREAD:
		/* Objects don't have JS threads */
		*(event->data.jsthread) = NULL;
		break;

	case CONTENT_MSG_GETDIMS:
		*(event->data.getdims.viewport_width) =
				content__get_width(&c->base);
		*(event->data.getdims.viewport_height) =
				content__get_height(&c->base);
		break;

	case CONTENT_MSG_SCROLL:
		if (box->scroll_x != NULL)
			scrollbar_set(box->scroll_x, event->data.scroll.x0,
					false);
		if (box->scroll_y != NULL)
			scrollbar_set(box->scroll_y, event->data.scroll.y0,
					false);
		break;

	case CONTENT_MSG_DRAGSAVE:
	{
		union content_msg_data msg_data;
		if (event->data.dragsave.content == NULL)
			msg_data.dragsave.content = object;
		else
			msg_data.dragsave.content =
					event->data.dragsave.content;

		content_broadcast(&c->base, CONTENT_MSG_DRAGSAVE, &msg_data);
	}
		break;

	case CONTENT_MSG_SAVELINK:
	case CONTENT_MSG_POINTER:
	case CONTENT_MSG_SELECTMENU:
	case CONTENT_MSG_GADGETCLICK:
		/* These messages are for browser window layer.
		 * we're not interested, so pass them on. */
		content_broadcast(&c->base, event->type, &event->data);
		break;

	case CONTENT_MSG_CARET:
	{
		union html_focus_owner focus_owner;
		focus_owner.content = box;

		switch (event->data.caret.type) {
		case CONTENT_CARET_REMOVE:
		case CONTENT_CARET_HIDE:
			html_set_focus(c, HTML_FOCUS_CONTENT, focus_owner,
					true, 0, 0, 0, NULL);
			break;
		case CONTENT_CARET_SET_POS:
			html_set_focus(c, HTML_FOCUS_CONTENT, focus_owner,
					false, event->data.caret.pos.x,
					event->data.caret.pos.y,
					event->data.caret.pos.height,
					event->data.caret.pos.clip);
			break;
		}
	}
		break;

	case CONTENT_MSG_DRAG:
	{
		html_drag_type drag_type = HTML_DRAG_NONE;
		union html_drag_owner drag_owner;
		drag_owner.content = box;

		switch (event->data.drag.type) {
		case CONTENT_DRAG_NONE:
			drag_type = HTML_DRAG_NONE;
			drag_owner.no_owner = true;
			break;
		case CONTENT_DRAG_SCROLL:
			drag_type = HTML_DRAG_CONTENT_SCROLL;
			break;
		case CONTENT_DRAG_SELECTION:
			drag_type = HTML_DRAG_CONTENT_SELECTION;
			break;
		}
		html_set_drag_type(c, drag_type, drag_owner,
				event->data.drag.rect);
	}
		break;

	case CONTENT_MSG_SELECTION:
	{
		html_selection_type sel_type;
		union html_selection_owner sel_owner;

		if (event->data.selection.selection) {
			sel_type = HTML_SELECTION_CONTENT;
			sel_owner.content = box;
		} else {
			sel_type = HTML_SELECTION_NONE;
			sel_owner.none = true;
		}
		html_set_selection(c, sel_type, sel_owner,
				event->data.selection.read_only);
	}
		break;

	default:
		break;
	}

	if (c->base.status == CONTENT_STATUS_READY &&
	    c->base.active == 0 &&
	    (event->type == CONTENT_MSG_LOADING ||
	     event->type == CONTENT_MSG_DONE ||
	     event->type == CONTENT_MSG_ERROR)) {
		/* all objects have arrived */
		if (c->object_reformat_pending) {
			guit->misc->schedule(-1, html_object_reformat_cb, c);
			c->object_reformat_pending = false;
		}
		content__reformat(&c->base, false, c->base.available_width,
				c->base.available_height);
		/* deferred scripts still to run: 'load' comes after them
		 * (html_webos_run_deferred), also when all is in the cache */
		if (!c->webos_dcl_pending) {
			content_set_done(&c->base);
			html_load_event_begin(c);
		}
	} else if (nsoption_bool(incremental_reflow) &&
		   event->type == CONTENT_MSG_DONE &&
		   box != NULL &&
		   !(box->flags & REPLACE_DIM) &&
		   (c->base.status == CONTENT_STATUS_READY ||
		    c->base.status == CONTENT_STATUS_DONE)) {
		/* 1) the configuration option to reflow pages while
		 *      objects are fetched is set
		 * 2) an object is newly fetched & converted,
		 * 3) the box's dimensions need to change due to being replaced
		 * 4) the object's parent HTML is ready for reformat,
		 */
		/* no sooner than the configured minimum time between
		 * reformats.  While loading, one too soon is dropped (the
		 * last object's arrival makes up for it); after DONE nothing
		 * would, so it is put off instead */
		uint64_t ms_now;
		nsu_getmonotonic_ms(&ms_now);
		if (c->webos_paused) {
			c->webos_paused_layout = true;
		} else if (ms_now > c->base.reformat_time) {
			if (c->object_reformat_pending) {
				guit->misc->schedule(-1, html_object_reformat_cb, c);
				c->object_reformat_pending = false;
			}
			content__reformat(&c->base, false,
					  c->base.available_width,
					  c->base.available_height);
		} else if (c->base.status == CONTENT_STATUS_DONE) {
			html_object_schedule_reformat(c);
		}
	}

	return NSERROR_OK;
}


/**
 * Start a fetch for an object required by a page, replacing an existing object.
 *
 * \param  object          Object to replace
 * \param  url             URL of object to fetch (copied)
 * \return  true on success, false on memory exhaustion
 */
static bool html_replace_object(struct content_html_object *object, nsurl *url)
{
	html_content *c;
	hlcache_child_context child;
	html_content *page;
	nserror error;

	assert(object != NULL);
	assert(object->box != NULL);

	c = (html_content *) object->parent;

	child.charset = c->encoding;
	child.quirks = c->base.quirks;

	if (object->content != NULL) {
		/* remove existing object */
		if (content_get_status(object->content) != CONTENT_STATUS_DONE) {
			c->base.active--;
			NSLOG(netsurf, INFO, "%d fetches active",
			      c->base.active);
		}

		hlcache_handle_release(object->content);
		object->content = NULL;

		object->box->object = NULL;
	}

	/* initialise fetch */
	error = hlcache_handle_retrieve(url, HLCACHE_RETRIEVE_SNIFF_TYPE,
			content_get_url(&c->base), NULL,
			html_object_callback, object, &child,
			object->permitted_types,
			&object->content);

	if (error != NSERROR_OK)
		return false;

	for (page = c; page != NULL; page = page->page) {
		page->base.active++;
		NSLOG(netsurf, INFO, "%d fetches active", c->base.active);

		page->base.status = CONTENT_STATUS_READY;
	}

	return true;
}

/**
 * schedule callback for object refresh
 */
static void html_object_refresh(void *p)
{
	struct content_html_object *object = p;
	nsurl *refresh_url;

	assert(content_get_type(object->content) == CONTENT_HTML);

	refresh_url = content_get_refresh_url(object->content);

	/* Ignore if refresh URL has gone
	 * (may happen if fetch errored) */
	if (refresh_url == NULL)
		return;

	content_invalidate_reuse_data(object->content);

	if (!html_replace_object(object, refresh_url)) {
		/** \todo handle memory exhaustion */
	}
}


/* exported interface documented in html/object.h */
nserror html_object_open_objects(html_content *html, struct browser_window *bw)
{
	struct content_html_object *object, *next;

	for (object = html->object_list; object != NULL; object = next) {
		next = object->next;

		if (object->content == NULL || object->box == NULL)
			continue;

		if (content_get_type(object->content) == CONTENT_NONE)
			continue;

		content_open(object->content,
			     bw,
			     &html->base,
			     object->box->object_params);
	}
	return NSERROR_OK;
}


/* exported interface documented in html/object.h */
nserror html_object_abort_objects(html_content *htmlc)
{
	struct content_html_object *object;

	for (object = htmlc->object_list;
	     object != NULL;
	     object = object->next) {
		if (object->content == NULL)
			continue;

		switch (content_get_status(object->content)) {
		case CONTENT_STATUS_DONE:
			/* already loaded: do nothing */
			break;

		case CONTENT_STATUS_READY:
			hlcache_handle_abort(object->content);
			/* Active count will be updated when
			 * html_object_callback receives
			 * CONTENT_MSG_DONE from this object
			 */
			break;

		default:
			hlcache_handle_abort(object->content);
			hlcache_handle_release(object->content);
			object->content = NULL;
			if (object->box != NULL) {
				htmlc->base.active--;
				NSLOG(netsurf, INFO, "%d fetches active",
				      htmlc->base.active);
			}
			break;

		}
	}

	return NSERROR_OK;
}


/* exported interface documented in html/object.h */
nserror html_object_close_objects(html_content *html)
{
	struct content_html_object *object, *next;

	for (object = html->object_list; object != NULL; object = next) {
		next = object->next;

		if (object->content == NULL || object->box == NULL)
			continue;

		if (content_get_type(object->content) == CONTENT_NONE)
			continue;

		if (content_get_type(object->content) == CONTENT_HTML) {
			guit->misc->schedule(-1, html_object_refresh, object);
		}

		content_close(object->content);
	}
	return NSERROR_OK;
}


/* exported interface documented in html/object.h */
nserror html_object_free_objects(html_content *html)
{
	while (html->object_list != NULL) {
		struct content_html_object *victim = html->object_list;

		if (victim->content != NULL) {
			NSLOG(netsurf, INFO, "object %p", victim->content);

			if (content_get_type(victim->content) == CONTENT_HTML) {
				guit->misc->schedule(-1, html_object_refresh, victim);
			}
			hlcache_handle_release(victim->content);
		}

		html->object_list = victim->next;
		if (victim->asked != NULL)
			nsurl_unref(victim->asked);
		free(victim);
	}
	return NSERROR_OK;
}


#ifdef __webos__
/** objects of the layout being replaced, available for reuse */
static struct content_html_object *html_object_spare = NULL;

/* exported interface documented in html/object.h */
void html_object_rebox_begin(html_content *c)
{
	html_object_spare = c->object_list;
	c->object_list = NULL;
	c->num_objects = 0;
}

/* exported interface documented in html/object.h */
void html_object_rebox_end(html_content *c, bool commit)
{
	struct content_html_object *spare = html_object_spare;
	html_object_spare = NULL;

	if (!commit) {
		/* keep everything alive: append old objects again */
		struct content_html_object **pp = &c->object_list;
		while (*pp != NULL)
			pp = &(*pp)->next;
		*pp = spare;
		return;
	}
	/* release objects the new layout did not take over */
	while (spare != NULL) {
		struct content_html_object *victim = spare;
		spare = victim->next;
		if (victim->content != NULL) {
			if (content_get_type(victim->content) == CONTENT_HTML)
				guit->misc->schedule(-1, html_object_refresh, victim);
			if (victim->box != NULL &&
			    content_get_status(victim->content) != CONTENT_STATUS_DONE &&
			    c->base.active > 0) {
				c->base.active--;
			}
			/* the old box may outlive this (a script that forced
			 * the layout is still running, webos_old_trees) and
			 * an element taken out of the page leads to it */
			if (victim->box != NULL) {
				if (victim->box->object == victim->content)
					victim->box->object = NULL;
				if (victim->box->background == victim->content)
					victim->box->background = NULL;
			}
			/* release only, as html_object_free_objects does:
			 * aborting a fetch other boxes share (map tiles of
			 * one url) could leave them never drawn */
			hlcache_handle_release(victim->content);
		}
		if (victim->asked != NULL)
			nsurl_unref(victim->asked);
		free(victim);
	}
}

/** can the object go on in a new box: finished, or still on its way (an html
 * one has a window tied to the box) */
static bool html_object_portable(const struct content_html_object *o)
{
	if (hlcache_handle_get_content(o->content) == NULL)
		return true;	/* not even the headers are in */
	switch (content_get_status(o->content)) {
	case CONTENT_STATUS_DONE:
		return true;
	case CONTENT_STATUS_LOADING:
		return content_get_type(o->content) != CONTENT_HTML;
	default:
		return false;
	}
}

/** take over an object with this url from the old layout.  The url asked for
 * counts too: pictures behind a redirect were all fetched again, and gone from
 * the screen meanwhile, at each change of the page (Google News) */
static bool html_object_reuse(html_content *c, nsurl *url, struct box *box,
		content_type permitted_types, bool background)
{
	struct content_html_object **pp, *o;

	if (box == NULL)
		return false;
	for (pp = &html_object_spare; (o = *pp) != NULL; pp = &o->next) {
		if (o->content == NULL || o->box == NULL ||
		    o->background != background)
			continue;
		if (!(o->asked != NULL && nsurl_compare(o->asked, url,
				NSURL_COMPLETE)) &&
		    !nsurl_compare(hlcache_handle_get_url(o->content), url,
				NSURL_COMPLETE))
			continue;
		if (o->permitted_types != permitted_types ||
		    !html_object_portable(o))
			continue;
		*pp = o->next;
		o->box = box;
		o->next = c->object_list;
		c->object_list = o;
		c->num_objects++;
		/* (one still loading is put in place by its callback) */
		if (hlcache_handle_get_content(o->content) != NULL &&
		    content_get_status(o->content) == CONTENT_STATUS_DONE)
			html_object_done(box, o->content, background);
		return true;
	}
	return false;
}
#endif

/* exported interface documented in html/object.h */
bool
html_fetch_object(html_content *c,
		  nsurl *url,
		  struct box *box,
		  content_type permitted_types,
		  bool background)
{
	struct content_html_object *object;
	hlcache_handle_callback object_callback;
	hlcache_child_context child;
	nserror error;

#ifdef __webos__
	if (html_webos_measuring)
		return true;	/* (nothing of this layout stays) */
#endif

	/* If we've already been aborted, don't bother attempting the fetch */
	if (c->aborted)
		return true;

#ifdef __webos__
	if (html_object_spare != NULL &&
	    html_object_reuse(c, url, box, permitted_types, background))
		return true;
#endif

	child.charset = c->encoding;
	child.quirks = c->base.quirks;

	object = calloc(1, sizeof(struct content_html_object));
	if (object == NULL) {
		return false;
	}

	if (box == NULL) {
		object_callback = html_object_nobox_callback;
	} else {
		object_callback = html_object_callback;
	}

	object->parent = (struct content *) c;
	object->next = NULL;
	object->content = NULL;
	object->box = box;
	object->permitted_types = permitted_types;
	object->background = background;
	object->asked = nsurl_ref(url);

	error = hlcache_handle_retrieve(url,
					HLCACHE_RETRIEVE_SNIFF_TYPE,
					content_get_url(&c->base),
					NULL,
					object_callback,
					object,
					&child,
					object->permitted_types,
					&object->content);
	if (error != NSERROR_OK) {
		nsurl_unref(object->asked);
		free(object);
		return error != NSERROR_NOMEM;
	}

	/* add to content object list */
	object->next = c->object_list;
	c->object_list = object;

	c->num_objects++;
	if (box != NULL) {
		c->base.active++;
		NSLOG(netsurf, INFO, "%d fetches active", c->base.active);
	}

	return true;
}
