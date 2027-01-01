/*
 * Copyright 2007 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2010 Michael Drake <tlsa@netsurf-browser.org>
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
 * Implementation of HTML content handling.
 */

#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <nsutils/time.h>

#include "utils/utils.h"
#include "utils/config.h"
#include "utils/corestrings.h"
#include "utils/http.h"
#include "utils/libdom.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "utils/talloc.h"
#include "utils/utf8.h"
#include "utils/nsoption.h"
#include "utils/string.h"
#include "utils/ascii.h"
#include "netsurf/content.h"
#include "netsurf/fetch.h"
#include "netsurf/browser_window.h"
#include "netsurf/utf8.h"
#include "netsurf/keypress.h"
#include "netsurf/layout.h"
#include "netsurf/misc.h"
#include "content/hlcache.h"
#include "content/content_factory.h"
#include "content/textsearch.h"
#include "desktop/selection.h"
#include "desktop/scrollbar.h"
#include "desktop/textarea.h"
#include "netsurf/bitmap.h"
#include "javascript/js.h"
#include "desktop/gui_internal.h"

#include "html/html.h"
#include "html/private.h"
#include "html/login.h"
#include "html/shadow.h"
#include "html/html_cq.h"
#include "desktop/browser_private.h"
#include "html/site_js.h"

int html_live_contents;	/* DEBUG: memory reports */
#include "html/dom_event.h"
#include "html/css.h"
#include "html/object.h"
#include "html/html_save.h"
#include "html/interaction.h"
#include "html/box.h"
#include "html/box_construct.h"
#include "html/box_inspect.h"
#include "html/box_manipulate.h"
#include "html/form_internal.h"
#include "html/imagemap.h"
#include "html/layout.h"
#include "html/textselection.h"
#ifdef __webos__
#include "desktop/frames.h"
#include "css/select.h"
#endif

#define CHUNK 4096

/* Change these to 1 to cause a dump to stderr of the frameset or box
 * when the trees have been built.
 */
#define ALWAYS_DUMP_FRAMESET 0
#define ALWAYS_DUMP_BOX 0

static const char *html_types[] = {
	"application/xhtml+xml",
	"text/html"
};

/**
 * Fire an event at the DOM
 *
 * Helper that swallows DOM errors.
 *
 * \param[in] event   the event to fire at the DOM
 * \param[in] target  the event target
 * \return true on success
 */
static bool fire_dom_event(dom_event *event, dom_node *target)
{
	dom_exception exc;
	bool result;

	exc = dom_event_target_dispatch_event(target, event, &result);
	if (exc != DOM_NO_ERR) {
		return false;
	}

	return result;
}

/* Exported interface, see html_internal.h */
bool fire_generic_dom_event(dom_string *type, dom_node *target,
		bool bubbles, bool cancelable)
{
	dom_exception exc;
	dom_event *evt;
	bool result;

	exc = dom_event_create(&evt);
	if (exc != DOM_NO_ERR) return false;
	exc = dom_event_init(evt, type, bubbles, cancelable);
	if (exc != DOM_NO_ERR) {
		dom_event_unref(evt);
		return false;
	}
	NSLOG(netsurf, INFO, "Dispatching '%*s' against %p",
	      (int)dom_string_length(type), dom_string_data(type), target);
	result = fire_dom_event(evt, target);
	dom_event_unref(evt);
	return result;
}

/* Exported interface, see html_internal.h */
bool fire_dom_keyboard_event(dom_string *type, dom_node *target,
		bool bubbles, bool cancelable, uint32_t key)
{
	bool is_special = key <= 0x001F || (0x007F <= key && key <= 0x009F);
	dom_string *dom_key = NULL;
	dom_keyboard_event *evt;
	dom_exception exc;
	bool result;

	if (is_special) {
		switch (key) {
		case NS_KEY_ESCAPE:
			dom_key = dom_string_ref(corestring_dom_Escape);
			break;
		case NS_KEY_CR:
		case NS_KEY_NL:
			dom_key = dom_string_ref(corestring_dom_Enter);
			break;
		case NS_KEY_DELETE_LEFT:
			dom_key = dom_string_ref(corestring_dom_Backspace);
			break;
		case NS_KEY_TAB:
			dom_key = dom_string_ref(corestring_dom_Tab);
			break;
		case NS_KEY_DELETE_RIGHT:
			dom_key = dom_string_ref(corestring_dom_Delete);
			break;
		case NS_KEY_LEFT:
			dom_key = dom_string_ref(corestring_dom_ArrowLeft);
			break;
		case NS_KEY_RIGHT:
			dom_key = dom_string_ref(corestring_dom_ArrowRight);
			break;
		case NS_KEY_UP:
			dom_key = dom_string_ref(corestring_dom_ArrowUp);
			break;
		case NS_KEY_DOWN:
			dom_key = dom_string_ref(corestring_dom_ArrowDown);
			break;
		case NS_KEY_PAGE_UP:
			dom_key = dom_string_ref(corestring_dom_PageUp);
			break;
		case NS_KEY_PAGE_DOWN:
			dom_key = dom_string_ref(corestring_dom_PageDown);
			break;
		case NS_KEY_TEXT_START:
			dom_key = dom_string_ref(corestring_dom_Home);
			break;
		case NS_KEY_TEXT_END:
			dom_key = dom_string_ref(corestring_dom_End);
			break;
		default:
			dom_key = NULL;
			break;
		}
	} else {
		char utf8[6];
		size_t length = utf8_from_ucs4(key, utf8);
		utf8[length] = '\0';

		exc = dom_string_create((const uint8_t *)utf8, strlen(utf8),
				&dom_key);
		if (exc != DOM_NO_ERR) {
			return true;
		}
	}

	exc = dom_keyboard_event_create(&evt);
	if (exc != DOM_NO_ERR) {
		dom_string_unref(dom_key);
		return false;
	}

	exc = dom_keyboard_event_init(evt, type, bubbles, cancelable, NULL,
			dom_key, NULL, DOM_KEY_LOCATION_STANDARD, false,
			false, false, false, false, false);
	dom_string_unref(dom_key);
	if (exc != DOM_NO_ERR) {
		dom_event_unref(evt);
		return false;
	}

	NSLOG(netsurf, INFO, "Dispatching '%*s' against %p",
			(int)dom_string_length(type), dom_string_data(type), target);

	result = fire_dom_event((dom_event *) evt, target);
	dom_event_unref(evt);
	return result;
}

#ifdef __webos__
static void html_webos_control_states(html_content *c);
#endif

/**
 * Perform post-box-creation conversion of a document
 *
 * \param c        HTML content to complete conversion of
 * \param success  Whether box tree construction was successful
 */
static void html_box_convert_done(html_content *c, bool success)
{
	nserror err;
	dom_exception exc; /* returned by libdom functions */
	dom_node *html;

#ifdef __webos__
	{
		uint64_t now;
		nsu_getmonotonic_ms(&now);
		c->webos_conv_ms = (unsigned int) (now - c->webos_conv_start);
	}
#endif

	NSLOG(netsurf, INFO, "DOM to box conversion complete (content %p)", c);

	c->box_conversion_context = NULL;

	/* Clean up and report error if unsuccessful or aborted */
	if ((success == false) || (c->aborted)) {
		html_object_free_objects(c);

		if (success == false) {
			content_broadcast_error(&c->base, NSERROR_BOX_CONVERT, NULL);
		} else {
			content_broadcast_error(&c->base, NSERROR_STOPPED, NULL);
		}

		content_set_error(&c->base);
		return;
	}


#if ALWAYS_DUMP_BOX
	box_dump(stderr, c->layout->children, 0, true);
#endif
#if ALWAYS_DUMP_FRAMESET
	if (c->frameset)
		html_dump_frameset(c->frameset, 0);
#endif

	exc = dom_document_get_document_element(c->document, (void *) &html);
	if ((exc != DOM_NO_ERR) || (html == NULL)) {
		/** @todo should this call html_object_free_objects(c);
		 * like the other error paths
		 */
		NSLOG(netsurf, INFO, "error retrieving html element from dom");
		content_broadcast_error(&c->base, NSERROR_DOM, NULL);
		content_set_error(&c->base);
		return;
	}

	/* extract image maps - can't do this sensibly in dom_to_box */
	err = imagemap_extract(c);
	if (err != NSERROR_OK) {
		NSLOG(netsurf, INFO, "imagemap extraction failed");
		html_object_free_objects(c);
		content_broadcast_error(&c->base, err, NULL);
		content_set_error(&c->base);
		dom_node_unref(html);
		return;
	}
	/*imagemap_dump(c);*/

	/* Destroy the parser binding */
	dom_hubbub_parser_destroy(c->parser);
	c->parser = NULL;

	content_set_ready(&c->base);
	/* the first layout normally starts them sooner */
	html_webos_schedule_post_paint(c, c->had_initial_layout ? 100 : 2000);

	html_proceed_to_done(c);

	dom_node_unref(html);
}


/* ---- the load event ----------------------------------------------------
 * Fired at the window once the page and everything it loads -- images,
 * stylesheets and the documents in its iframes -- has finished, as in
 * other browsers (scripts rely on iframe documents existing by then).
 */

#define HTML_LOAD_WAIT_MS 15000

static bool html_load_iframes_pending(html_content *htmlc)
{
	struct content_html_iframe *f;

	for (f = htmlc->iframe; f != NULL; f = f->next) {
		struct browser_window *bw;
		struct hlcache_handle *h;

		if (f->box == NULL)
			continue;
		bw = f->box->iframe;
		if (bw == NULL)
			return true;	/* not created yet */
		if (bw->loading_content != NULL)
			return true;
		h = bw->current_content;
		if (h != NULL && content_get_status(h) != CONTENT_STATUS_DONE &&
		    content_get_status(h) != CONTENT_STATUS_ERROR)
			return true;
	}
	return false;
}

void html_load_event_check(void *p)
{
	html_content *htmlc = p;

	if (htmlc->load_fired)
		return;
	if (htmlc->webos_paused) {
		guit->misc->schedule(HTML_PAUSED_MS, html_load_event_check,
				htmlc);
		return;
	}
	if (html_load_iframes_pending(htmlc) &&
	    htmlc->load_wait_ms < HTML_LOAD_WAIT_MS) {
		htmlc->load_wait_ms += 50;
		guit->misc->schedule(50, html_load_event_check, htmlc);
		return;
	}
	htmlc->load_fired = true;
	/* fire a simple event named load at the Document's Window
	 * object, but with its target set to the Document object (and
	 * the currentTarget set to the Window object) */
	if (htmlc->jsthread != NULL)
		js_fire_event(htmlc->jsthread, "load", htmlc->document, NULL);
}

/* load events for <iframe>/<object> elements: queued when their content
 * finishes and fired from the scheduler, so a handler that removes the
 * element cannot free a window while its fetch callback is running */
/* a frame without an address: its document is empty or its srcdoc, and is
 * there as soon as the frame is in the page */
static bool html_frame_has_no_src(struct dom_node *node)
{
	dom_string *s = NULL;
	bool none = true;

	if (dom_element_get_attribute(node, corestring_dom_src, &s) ==
	    DOM_NO_ERR && s != NULL) {
		none = dom_string_byte_length(s) == 0;
		dom_string_unref(s);
	}
	return none;
}

/* is it in the page, not in something kept apart from it? */
static bool html_node_in_page(html_content *htmlc, struct dom_node *node)
{
	struct dom_node *n = dom_node_ref(node), *up;

	while (n != NULL && n != (struct dom_node *) htmlc->document) {
		up = NULL;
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

static void html_frame_load_fire(void *p)
{
	html_content *htmlc = p;
	struct dom_node **nodes = htmlc->frame_load_nodes;
	unsigned int i, n = htmlc->frame_load_count;

	if (htmlc->webos_paused) {
		guit->misc->schedule(HTML_PAUSED_MS, html_frame_load_fire,
				htmlc);
		return;
	}
	htmlc->frame_load_nodes = NULL;
	htmlc->frame_load_count = 0;
	for (i = 0; i < n; i++) {
		uintptr_t v = (uintptr_t) nodes[i];
		bool empty = (v & 1) != 0;
		nodes[i] = (struct dom_node *) (v & ~(uintptr_t) 1);
		/* (one given an address since loads that instead) */
		if (htmlc->jsthread != NULL &&
		    (!empty || (html_frame_has_no_src(nodes[i]) &&
				html_node_in_page(htmlc, nodes[i]))))
			fire_generic_dom_event(corestring_dom_load, nodes[i],
					false, false);
		dom_node_unref(nodes[i]);
	}
	free(nodes);
}

static void html_frame_load_free(html_content *htmlc)
{
	unsigned int i;
	guit->misc->schedule(-1, html_frame_load_fire, htmlc);
	for (i = 0; i < htmlc->frame_load_count; i++)
		dom_node_unref((struct dom_node *) ((uintptr_t)
				htmlc->frame_load_nodes[i] & ~(uintptr_t) 1));
	free(htmlc->frame_load_nodes);
	htmlc->frame_load_nodes = NULL;
	htmlc->frame_load_count = 0;
}

void html_frame_load_queue(html_content *htmlc, struct dom_node *node)
{
	struct dom_node **n;
	if (node == NULL || htmlc->jsthread == NULL)
		return;
	n = realloc(htmlc->frame_load_nodes,
			(htmlc->frame_load_count + 1) * sizeof(*n));
	if (n == NULL)
		return;
	htmlc->frame_load_nodes = n;
	n[htmlc->frame_load_count++] = dom_node_ref(node);
	guit->misc->schedule(0, html_frame_load_fire, htmlc);
}

/* exported function documented in html/private.h */
void html_frame_inserted(html_content *htmlc, struct dom_node *node)
{
	unsigned int i, n = htmlc->frame_load_count;

	if (!html_frame_has_no_src(node))
		return;
	for (i = 0; i < n; i++)
		if (((uintptr_t) htmlc->frame_load_nodes[i] & ~(uintptr_t) 1)
				== (uintptr_t) node)
			return;
	html_frame_load_queue(htmlc, node);
	/* the low bit marks it as one without an address */
	if (htmlc->frame_load_count > n)
		htmlc->frame_load_nodes[n] = (struct dom_node *)
			((uintptr_t) htmlc->frame_load_nodes[n] | 1);
}

/* Exported interface, see html.h */
void html_iframe_loaded(struct hlcache_handle *parent,
		struct browser_window *child)
{
	html_content *htmlc;

	if (parent == NULL || content_get_type(parent) != CONTENT_HTML)
		return;
	htmlc = (html_content *) hlcache_handle_get_content(parent);
	if (htmlc == NULL)
		return;
	if (child->webos_node != NULL)
		html_frame_load_queue(htmlc, child->webos_node);
}

void html_load_event_begin(html_content *htmlc)
{
	if (!htmlc->load_fired)
		guit->misc->schedule(0, html_load_event_check, htmlc);
}

/** is there a password field in the page?  (for the frontend) */
bool html_has_password_field(struct hlcache_handle *h);
bool html_has_password_field(struct hlcache_handle *h)
{
	const html_content *c;
	const struct form *f;
	const struct form_control *g;

	if (h == NULL || content_get_type(h) != CONTENT_HTML)
		return false;
	c = (const html_content *) hlcache_handle_get_content(h);
	if (c == NULL)
		return false;
	for (f = c->forms; f != NULL; f = f->prev)
		for (g = f->controls; g != NULL; g = g->next)
			if (g->type == GADGET_PASSWORD)
				return true;
	return false;
}

/* exported function documented in html/private.h */
void html_check_done(html_content *html)
{
	if (content__get_status(&html->base) == CONTENT_STATUS_READY &&
	    html->base.active == 0 && !html->webos_dcl_pending)
		(void) html_proceed_to_done(html);
}

/* Documented in html_internal.h */
nserror
html_proceed_to_done(html_content *html)
{
	switch (content__get_status(&html->base)) {
	case CONTENT_STATUS_READY:
		if (html->base.active == 0 && !html->webos_dcl_pending) {
			content_set_done(&html->base);
			html_load_event_begin(html);
			return NSERROR_OK;
		}
		break;
	case CONTENT_STATUS_DONE:
		/* fallthrough */
	case CONTENT_STATUS_LOADING:
		return NSERROR_OK;
	default:
		NSLOG(netsurf, ERROR, "Content status unexpectedly not LOADING/READY/DONE");
		break;
	}
	return NSERROR_UNKNOWN;
}


#ifdef __webos__

static html_content *html_webos_rebuilding; /**< its boxes are being made */

/** the page's view has another size: tell its scripts */
static void html_webos_resized_tell(void *p)
{
	html_content *c = p;

	if (html_webos_rebuilding != NULL && !c->webos_closed) {
		guit->misc->schedule(20, html_webos_resized_tell, c);
		return;
	}
	if (c->jsthread != NULL && !c->webos_paused && !c->webos_closed)
		js_fire_event(c->jsthread, "resize", c->document, NULL);
}
#endif

/** ask for the size of the page's view; whether it is another width */
static bool html_get_dimensions(html_content *htmlc)
{
	css_fixed device_dpi = nscss_screen_dpi;
	unsigned f_size;
	unsigned f_min;
	unsigned w = 0;
	unsigned h = 0;
	bool resized = false, wider = false;
	union content_msg_data msg_data = {
		.getdims = {
			.viewport_width = &w,
			.viewport_height = &h,
		},
	};

	content_broadcast(&htmlc->base, CONTENT_MSG_GETDIMS, &msg_data);

	htmlc->unit_len_ctx.device_dpi = device_dpi;
	/* nobody to ask yet (no window): keep the viewport we have */
	if (w != 0 && h != 0) {
		w = css_unit_device2css_px(INTTOFIX(w), device_dpi);
		h = css_unit_device2css_px(INTTOFIX(h), device_dpi);
		resized = htmlc->media.width != 0 &&
				((unsigned) htmlc->media.width != w ||
				 (unsigned) htmlc->media.height != h);
		wider = resized && (unsigned) htmlc->media.width != w;

		htmlc->media.width  = w;
		htmlc->media.height = h;
		htmlc->unit_len_ctx.viewport_width  = w;
		htmlc->unit_len_ctx.viewport_height = h;
	}

	/** \todo Change nsoption font sizes to px. */
	f_size = FDIV(FMUL(F_96, FDIV(INTTOFIX(nsoption_int(font_size)), F_10)), F_72);
	f_min  = FDIV(FMUL(F_96, FDIV(INTTOFIX(nsoption_int(font_min_size)), F_10)), F_72);

	htmlc->unit_len_ctx.font_size_default = f_size;
	htmlc->unit_len_ctx.font_size_minimum = f_min;
	if (resized) {
		html_css_links_media(htmlc);
#ifdef __webos__
		guit->misc->schedule(60, html_webos_resized_tell, htmlc);
#endif
	}
	return wider;
}

/* exported function documented in html/html_internal.h */
#ifdef __webos__
/* scripts can ask for computed styles before conversion finishes: media
 * queries and font sizes need the viewport by then, not 0 */
void html_webos_ensure_dims(html_content *htmlc)
{
	if (htmlc->media.width == 0)
		html_get_dimensions(htmlc);
}
#endif

void html_finish_conversion(html_content *htmlc)
{
#ifdef __webos__
	unsigned int n_added;
#endif
	union content_msg_data msg_data;
	dom_exception exc; /* returned by libdom functions */
	dom_node *html;
	nserror error;

	/* Bail out if we've been aborted */
	if (htmlc->aborted) {
		content_broadcast_error(&htmlc->base, NSERROR_STOPPED, NULL);
		content_set_error(&htmlc->base);
		return;
	}

	/* If we already have a selection context, then we have already
	 * "finished" conversion.  We can get here twice if e.g. some JS
	 * adds a new stylesheet, and the stylesheet gets added after
	 * the HTML content is initially finished.
	 *
	 * If we didn't do this, the HTML content would try to rebuild the
	 * box tree for the html content when this new stylesheet is ready.
	 * NetSurf has no concept of dynamically changing documents, so this
	 * would break badly.
	 */
	if (htmlc->select_ctx != NULL) {
#ifdef __webos__
		/* rebuild the layout with the new stylesheet (which
		 * html_css_restyle_key() tells of) */
		html_webos_tree_changed(htmlc);
#else
		NSLOG(netsurf, INFO,
				"Ignoring style change: NS layout is static.");
#endif
		return;
	}

	/* create new css selection context */
	error = html_css_new_selection_context(htmlc, &htmlc->select_ctx);
	if (error != NSERROR_OK) {
		content_broadcast_error(&htmlc->base, error, NULL);
		content_set_error(&htmlc->base);
		return;
	}



	/* parsing is finished: DOMContentLoaded (load waits for the
	 * page's resources and iframes, see html_load_event_check) */
	if (htmlc->jsthread != NULL && !htmlc->webos_dcl_pending)
		js_fire_event(htmlc->jsthread, "DOMContentLoaded",
				htmlc->document, NULL);

	/* convert dom tree to box tree */
	NSLOG(netsurf, INFO, "DOM to box (%p)", htmlc);
	content_set_status(&htmlc->base, messages_get("Processing"));
	msg_data.explicit_status_text = NULL;
	content_broadcast(&htmlc->base, CONTENT_MSG_STATUS, &msg_data);

	exc = dom_document_get_document_element(htmlc->document, (void *) &html);
	if ((exc != DOM_NO_ERR) || (html == NULL)) {
		NSLOG(netsurf, INFO, "error retrieving html element from dom");
		content_broadcast_error(&htmlc->base, NSERROR_DOM, NULL);
		content_set_error(&htmlc->base);
		return;
	}

	html_get_dimensions(htmlc);

	htmlc->box_generation = htmlc->dom_generation;
#ifdef __webos__
	/* what changes from here on is noted for the first rebuild */
	nscss_webos_clear_node_data(html);
	htmlc->webos_restyle_all = false;
	n_added = 0;
	html_css_restyle_check(htmlc, NULL, &n_added);
	html_webos_control_states(htmlc);
	nscss_webos_has_forget(htmlc);
	nsu_getmonotonic_ms(&htmlc->webos_conv_start);
#endif
	error = dom_to_box(html, htmlc, html_box_convert_done, &htmlc->box_conversion_context);
	if (error != NSERROR_OK) {
		NSLOG(netsurf, INFO, "box conversion failed");
		dom_node_unref(html);
		html_object_free_objects(htmlc);
		content_broadcast_error(&htmlc->base, error, NULL);
		content_set_error(&htmlc->base);
		return;
	}

	dom_node_unref(html);
}


#ifdef __webos__
/* ---- rebuilding the layout after the document changes ----
 *
 * NetSurf builds its box tree once.  To show what scripts do after that
 * (and stylesheets that arrive late) the whole tree is rebuilt from the
 * DOM, a short while after the last change, in one synchronous pass; the
 * old tree stays untouched until the new one is complete.  Finished
 * images are handed over to the new boxes, iframes keep their windows.
 */

static bool html_webos_rebox_ok;

/** the page whose new boxes are being made, while its old ones are whole */
static int *html_webos_old_bctx;
static void html_webos_fixed_apply(html_content *c, int x, int y, bool redraw);

/* exported function documented in html/html.h */
bool html_webos_can_show_old(void)
{
	return html_webos_rebuilding != NULL;
}

/* exported function documented in html/html.h */
void html_webos_show_old(bool begin)
{
	html_content *c = html_webos_rebuilding;
	int *bctx;

	if (c == NULL)
		return;
	bctx = c->bctx;
	c->bctx = html_webos_old_bctx;
	html_webos_old_bctx = bctx;
	/* (fixed boxes are in their first place while boxes are made) */
	html_webos_fixed_apply(c, begin ? c->webos_fixed_x : 0,
			begin ? c->webos_fixed_y : 0, false);
}

static void html_destroy_frameset(struct content_html_frames *frameset);
static void html_destroy_iframe(struct content_html_iframe *iframe);

static void html_webos_rebox_done(html_content *c, bool success)
{
	html_webos_rebox_ok = success;
}

/* scroll offsets of scrolling boxes survive a rebox (by DOM node) */
static void html_webos_scroll_clear(html_content *c)
{
	unsigned int i;
	for (i = 0; i < c->webos_scroll_n; i++)
		dom_node_unref(c->webos_scroll[i].node);
	free(c->webos_scroll);
	c->webos_scroll = NULL;
	c->webos_scroll_n = 0;
}

static void html_webos_scroll_expire(void *p)
{
	html_webos_scroll_clear(p);
}

/* record the offsets of boxes that have scrollbars; entries for nodes whose
 * box has none yet (rebuilt again before a redraw) are kept */
static void html_webos_scroll_save_box(html_content *c, struct box *b,
		unsigned int *cap)
{
	for (; b != NULL; b = b->next) {
		if ((b->scroll_x != NULL || b->scroll_y != NULL) &&
		    b->node != NULL) {
			int x = b->scroll_x ? scrollbar_get_offset(b->scroll_x) : 0;
			int y = b->scroll_y ? scrollbar_get_offset(b->scroll_y) : 0;
			unsigned int i;
			for (i = 0; i < c->webos_scroll_n; i++)
				if (c->webos_scroll[i].node == b->node)
					break;
			if (i == c->webos_scroll_n) {
				if (x == 0 && y == 0)
					goto kids;
				if (c->webos_scroll_n == *cap) {
					unsigned int nc = *cap ? *cap * 2 : 8;
					struct html_webos_scroll *n = realloc(
						c->webos_scroll, nc * sizeof(*n));
					if (n == NULL)
						return;
					c->webos_scroll = n;
					*cap = nc;
				}
				c->webos_scroll[i].node = dom_node_ref(b->node);
				c->webos_scroll_n++;
			}
			c->webos_scroll[i].x = x;
			c->webos_scroll[i].y = y;
		}
kids:
		if (b->children != NULL)
			html_webos_scroll_save_box(c, b->children, cap);
	}
}

/* restoring happens while drawing: draw everything again afterwards */
static void html_webos_scroll_redraw(void *p)
{
	html_content *c = p;
	content__request_redraw(&c->base, 0, 0, c->base.width,
				c->base.height);
}

/* offsets are being put back: nothing was scrolled */
static bool html_webos_restoring;
bool html_webos_scroll_probe;

/* exported function documented in html/private.h */
void html_webos_scroll_restore(html_content *c, struct box *box)
{
	unsigned int i;
	if (c->webos_scroll_n == 0 || box->node == NULL)
		return;
	for (i = 0; i < c->webos_scroll_n; i++) {
		struct html_webos_scroll *e = &c->webos_scroll[i];
		if (e->node != box->node)
			continue;
		/* the entry stays until shortly after the rebox: layout may
		 * make the scrollbars more than once */
		html_webos_restoring = true;
		if (box->scroll_y != NULL && e->y != 0)
			scrollbar_set(box->scroll_y, e->y, false);
		if (box->scroll_x != NULL && e->x != 0)
			scrollbar_set(box->scroll_x, e->x, false);
		html_webos_restoring = false;
		guit->misc->schedule(0, html_webos_scroll_redraw, c);
		return;
	}
}

/* exported function documented in html/private.h */
bool html_webos_box_scroll(html_content *c, struct box *box, const int *x,
		const int *y, int *rx, int *ry)
{
	uint8_t ox, oy;
	bool h, v;

	*rx = *ry = 0;
	if (box->style == NULL || box->parent == NULL || box->gadget != NULL ||
	    box->object != NULL || box->iframe != NULL)
		return false;
	ox = box_overflow_x(box);
	oy = box_overflow_y(box);
	if (ox == CSS_OVERFLOW_VISIBLE && oy == CSS_OVERFLOW_VISIBLE)
		return true;	/* it stays at 0, 0 */
	/* (layout does not keep how much is in one that hides it all) */
	if (box->type == BOX_BR || box->type == BOX_TABLE ||
	    box->type == BOX_INLINE ||
	    (ox == CSS_OVERFLOW_HIDDEN && oy == CSS_OVERFLOW_HIDDEN))
		return false;
	/* the scrollbars are made when it is drawn: that may be to come */
	h = ox == CSS_OVERFLOW_SCROLL ||
		(ox == CSS_OVERFLOW_AUTO && box_hscrollbar_present(box));
	v = oy == CSS_OVERFLOW_SCROLL ||
		(oy == CSS_OVERFLOW_AUTO && box_vscrollbar_present(box));
	if (box_handle_scrollbars(&c->base, box, h, v) != NSERROR_OK)
		return false;
	if (x != NULL && box->scroll_x != NULL)
		scrollbar_set(box->scroll_x, *x, false);
	if (y != NULL && box->scroll_y != NULL)
		scrollbar_set(box->scroll_y, *y, false);
	*rx = scrollbar_get_offset(box->scroll_x);
	*ry = scrollbar_get_offset(box->scroll_y);
	return true;
}

/* put the scrolled boxes of a rebuilt tree back in place before it is drawn:
 * scrollbars are otherwise made after a box's contents are drawn, and these
 * would be seen at the top for a moment, at every rebuild */
static void html_webos_scroll_replace(html_content *c)
{
	unsigned int i;
	int x, y;

	for (i = 0; i < c->webos_scroll_n; i++) {
		struct box *box = box_for_node(c->webos_scroll[i].node);
		if (box != NULL && box->scroll_x == NULL &&
		    box->scroll_y == NULL)
			html_webos_box_scroll(c, box, NULL, NULL, &x, &y);
	}
}

/* tell the elements that were scrolled, once they have come to rest */
static void html_webos_scrolled_tell(void *p)
{
	html_content *c = p;
	struct dom_node *n[NOF_ELEMENTS(c->webos_scrolled_el)];
	unsigned int i;

	if (html_webos_rebuilding != NULL && !c->webos_closed) {
		guit->misc->schedule(20, html_webos_scrolled_tell, c);
		return;
	}
	memcpy(n, c->webos_scrolled_el, sizeof n);
	memset(c->webos_scrolled_el, 0, sizeof c->webos_scrolled_el);
	for (i = 0; i < NOF_ELEMENTS(n) && n[i] != NULL; i++) {
		if (c->jsthread != NULL && !c->webos_paused &&
		    !c->webos_closed)
			js_element_scrolled(c->jsthread, n[i]);
		dom_node_unref(n[i]);
	}
}

/* exported function documented in html/private.h */
void html_webos_scrolled_box(html_content *c, struct box *box)
{
	unsigned int i;

	if (html_webos_restoring || box->node == NULL ||
	    c->jsthread == NULL || c->webos_paused || c->webos_closed)
		return;
	for (i = 0; i < NOF_ELEMENTS(c->webos_scrolled_el); i++) {
		if (c->webos_scrolled_el[i] == NULL)
			c->webos_scrolled_el[i] = dom_node_ref(box->node);
		if (c->webos_scrolled_el[i] == box->node)
			break;
	}
	guit->misc->schedule(60, html_webos_scrolled_tell, c);
}

static void html_webos_scrolled_free(html_content *c)
{
	unsigned int i;

	guit->misc->schedule(-1, html_webos_resized_tell, c);
	guit->misc->schedule(-1, html_webos_scrolled_tell, c);
	for (i = 0; i < NOF_ELEMENTS(c->webos_scrolled_el); i++) {
		if (c->webos_scrolled_el[i] != NULL)
			dom_node_unref(c->webos_scrolled_el[i]);
		c->webos_scrolled_el[i] = NULL;
	}
}

/**
 * Is this page about to be replaced?  True while its window (or a window
 * above, for an iframe's page) is loading another page: the old page's
 * scripts and layout rebuilds then wait, so they do not slow the new one.
 */
static bool html_webos_navigating_away(html_content *c)
{
	struct browser_window *bw = c->bw;
	struct content *cur;

	if (bw == NULL)
		return false;
	/* this window: only while we are its current page */
	cur = bw->current_content != NULL ?
			hlcache_handle_get_content(bw->current_content) : NULL;
	if (cur != &c->base)
		return false;
	for (; bw != NULL; bw = bw->parent)
		if (bw->loading_content != NULL)
			return true;
	return false;
}

/* exported variable documented in html/private.h */
colour html_webos_caret_colour;
bool html_webos_caret_fixed;
int html_webos_caret_dx, html_webos_caret_dy;

/* exported function documented in html/private.h */
void html_webos_caret_note(const struct box *box)
{
	html_webos_caret_colour = textarea_caret_colour(
			box->gadget->data.text.ta);
	html_webos_caret_fixed = false;
	for (; box != NULL; box = box->parent)
		if (box->style != NULL && css_computed_position(box->style) ==
				CSS_POSITION_FIXED)
			html_webos_caret_fixed = true;
}

/* show the caret of the focused text control again, after a new layout */
void html_webos_caret_restore(struct content *cc);
void html_webos_caret_restore(struct content *cc)
{
	html_content *c = (html_content *) cc;
	struct box *b;

	if (c->webos_closed || c->focus_type != HTML_FOCUS_TEXTAREA)
		return;
	b = c->focus_owner.textarea;
	if (b != NULL && b->gadget != NULL &&
	    (b->gadget->type == GADGET_TEXTBOX ||
	     b->gadget->type == GADGET_PASSWORD ||
	     b->gadget->type == GADGET_TEXTAREA) &&
	    b->gadget->data.text.ta != NULL)
		textarea_report_caret(b->gadget->data.text.ta);
}

/* show keys typed while a script runs in the focused text control */
bool html_webos_type_ahead(struct content *cc, const char *keys, int len);
bool html_webos_type_ahead(struct content *cc, const char *keys, int len)
{
	html_content *c = (html_content *) cc;
	union content_msg_data msg;
	struct form_control *g;
	struct box *b;
	int x, y, h, bx, by;
	char all[HTML_TYPED_MAX + 1 + 64];
	int i;

	if (c->webos_typed_n > 0 || c->webos_key_now != 0) {
		/* letters taken but held back come first, then the one the
		 * page is being told of */
		for (i = 0; i < c->webos_typed_n; i++)
			all[i] = (char)c->webos_typed[i];
		if (c->webos_key_now != 0)
			all[i++] = c->webos_key_now;
		if (len > 64)
			len = 64;
		if (len > 0)
			memcpy(all + i, keys, len);
		len += i;
		keys = all;
	}

	if (len <= 0 || c->webos_closed || c->reflowing || c->layout == NULL ||
	    c->focus_type != HTML_FOCUS_TEXTAREA)
		return false;
	b = c->focus_owner.textarea;
	if (b == NULL || (g = b->gadget) == NULL || g->box != b ||
	    (g->type != GADGET_TEXTBOX && g->type != GADGET_PASSWORD &&
	     g->type != GADGET_TEXTAREA) || g->data.text.ta == NULL ||
	    len > (int) sizeof all)
		return false;
	/* with the capitals they will get */
	for (i = 0; i < len; i++) {
		uint8_t k = keys[i];
		all[i] = k < 0x80 ? html_webos_autocap(c, all, i, k, false) : k;
	}
	if (!textarea_preview(g->data.text.ta, all, len, &x, &y, &h))
		return false;

	box_coords(b, &bx, &by);
	html_webos_caret_note(b);
	msg.caret.type = CONTENT_CARET_SET_POS;
	msg.caret.pos.x = x + bx;
	msg.caret.pos.y = y + by;
	msg.caret.pos.height = h;
	msg.caret.pos.clip = NULL;
	content_broadcast(cc, CONTENT_MSG_CARET, &msg);
	return true;
}

/* the box trees scripts had replaced while they ran */
static void html_webos_old_trees_free(void *p)
{
	html_content *c = p;
	struct box *b;

	if (c->webos_old_trees == NULL)
		return;
	/* a tap being handled meanwhile may have put the focus in an old
	 * box: move it to the new one of the same control */
	if (c->focus_type == HTML_FOCUS_TEXTAREA &&
	    (b = c->focus_owner.textarea) != NULL && b->gadget != NULL &&
	    b->gadget->box != b) {
		if (b->gadget->box != NULL) {
			c->focus_owner.textarea = b->gadget->box;
		} else {
			c->focus_type = HTML_FOCUS_SELF;
			c->focus_owner.self = true;
		}
	}
	talloc_free(c->webos_old_trees);
	c->webos_old_trees = NULL;
}

/** a form control and the box it has */
struct html_webos_control_box {
	struct form_control *control;
	struct box *box;
};

/**
 * Take the boxes away from all form controls of a page.
 *
 * \param c    The page
 * \param out  Where to note them, or NULL to only count
 * \param n    Entries in out
 * \return number of controls that have a box
 */
static unsigned int html_webos_control_boxes(html_content *c,
		struct html_webos_control_box *out, unsigned int n)
{
	struct form *f;
	struct form_control *g;
	unsigned int k = 0;

	for (f = c->forms; f != NULL; f = f->prev) {
		for (g = f->controls; g != NULL; g = g->next) {
			if (g->box == NULL)
				continue;
			if (out != NULL && k < n) {
				out[k].control = g;
				out[k].box = g->box;
				g->box = NULL;
			}
			k++;
		}
	}
	return k;
}

static void html_webos_fixed_apply(html_content *c, int x, int y, bool redraw);

/** Mark the form controls whose state selectors asked for, and which is not
 * what it was (typing, tapping and scripts change it, not attributes) */
static void html_webos_control_states(html_content *c)
{
	struct form *f;
	struct form_control *g;

	nscss_focus_check(c);
	for (f = c->forms; f != NULL; f = f->prev) {
		for (g = f->controls; g != NULL; g = g->next) {
			unsigned int st;
			if (g->node == NULL || (*dom_node_style_bits(g->node) &
					DOM_STYLE_DEP_STATE) == 0)
				continue;
			st = nscss_form_state(g->node) | 0x8000;
			if (g->type == GADGET_CHECKBOX ||
			    g->type == GADGET_RADIO) {
				bool on = false;
				dom_html_input_element_get_checked(
					(dom_html_input_element *) g->node, &on);
				st |= on ? 0x4000 : 0;
			}
			if (st != g->webos_state)
				dom_node_style_mark(g->node, DOM_STYLE_AGAIN);
			g->webos_state = st;
		}
	}
}

#ifdef NS_RESTYLE_CHECK
static void html_webos_rebox(void *p);

/** Diagnostic: do styles taken over equal those of a full restyle? */
static void html_webos_restyle_check(html_content *c)
{
	static bool busy;
	static struct { dom_node *n; void *nd; } *a;
	dom_node *n = NULL, *x;
	unsigned int cnt = 0, cap = 0, i, bad = 0;

	if (busy || c->webos_restyle_cq ||	/* (known to be outdated) */
	    dom_document_get_document_element(c->document,
			(void *) &n) != DOM_NO_ERR || n == NULL)
		return;
	busy = true;
	while (n != NULL) {
		dom_node_type t;
		if (dom_node_get_node_type(n, &t) == DOM_NO_ERR &&
		    t == DOM_ELEMENT_NODE) {
			if (cnt == cap)
				a = realloc(a, (cap = cap * 2 + 256) *
						sizeof(*a));
			a[cnt].n = dom_node_ref(n);
			a[cnt++].nd = nscss_node_data_detach(n);
		}
		x = NULL;
		/* its shadow tree first, then its children */
		if (dom_node_shadow_root(n) != NULL)
			dom_node_get_first_child((dom_node *)
					dom_node_shadow_root(n), &x);
		if (x == NULL)
			dom_node_get_first_child(n, &x);
		while (x == NULL && n != NULL) {
			dom_node *up = NULL;
			dom_node_get_next_sibling(n, &x);
			if (x == NULL) {
				dom_node_get_parent_node(n, &up);
				if (dom_node_shadow_host(up) != NULL) {
					dom_node *h = dom_node_ref(
						dom_node_shadow_host(up));
					dom_node_unref(up);
					up = h;
					dom_node_get_first_child(h, &x);
				}
			}
			dom_node_unref(n);
			n = up;
		}
		if (n != NULL)
			dom_node_unref(n);
		n = x;
	}
	c->webos_restyle_all = true;
	html_webos_rebox(c);
	for (i = 0; i < cnt; i++) {
		void *now = nscss_node_data_detach(a[i].n);
		/* (nothing inside display:none is selected for) */
		if (a[i].nd != NULL && now != NULL &&
		    !css_node_data_same_styles(a[i].nd, now) && bad++ < 8) {
			dom_string *nm = NULL, *cl = NULL;
			dom_node_get_node_name(a[i].n, &nm);
			dom_element_get_attribute(a[i].n, corestring_dom_class,
					&cl);
			fprintf(stderr, "RESTYLE DIFF %s .%.60s bits %x\n",
				nm ? dom_string_data(nm) : "?",
				cl ? dom_string_data(cl) : "",
				*dom_node_style_bits(a[i].n));
			if (nm) dom_string_unref(nm);
			if (cl) dom_string_unref(cl);
		}
		nscss_node_data_restore(a[i].n, a[i].nd);
		nscss_node_data_restore(a[i].n, now);
		dom_node_unref(a[i].n);
	}
	fprintf(stderr, "RESTYLE CHECK %u elements, %u differ\n", cnt, bad);
	free(a);
	a = NULL;
	busy = false;
}
#endif

static void html_webos_rebox(void *p)
{
	html_content *c = p;
	dom_node *html = NULL;
	int *old_bctx;
	struct box *old_layout;
	struct content_html_iframe *old_iframes;
	struct form_control *focus_gadget = NULL;
	css_select_ctx *old_select;
	struct html_webos_control_box *ctl_boxes = NULL;
	unsigned int n_ctl, ci;
	uint64_t t0, t1, tb;
	css_stylesheet *added[8];	/* sheets */
	unsigned int n_added;
	bool part;

	c->webos_rebox_pending = false;
	if (c->aborted || c->webos_closed)
		return;
	if (c->webos_paused) {
		c->webos_paused_layout = true;
		return;
	}
	if (html_webos_navigating_away(c)) {
		/* not now: kept for when the navigation is cancelled */
		c->webos_rebox_pending = true;
		guit->misc->schedule(500, html_webos_rebox, c);
		return;
	}
	if (c->base.locked || c->reflowing ||
	    c->box_conversion_context != NULL || c->layout == NULL ||
	    c->had_initial_layout == false || c->select_ctx == NULL ||
	    (c->base.status != CONTENT_STATUS_READY &&
	     c->base.status != CONTENT_STATUS_DONE)) {
		/* busy right now: try again shortly rather than lose the change
		 * (give up after about a minute, e.g. a page never laid out) */
		if (c->webos_rebox_retries++ < 240) {
			c->webos_rebox_pending = true;
			guit->misc->schedule(250, html_webos_rebox, c);
		}
		return;
	}
	c->webos_rebox_retries = 0;
	if ((c->webos_rebox_css_wait < 1500 && html_css_sheets_settling(c)) ||
	    (c->webos_rebox_css_wait < 20000 &&
	     html_css_big_style_settling(c))) {
		c->webos_rebox_css_wait += 50;
		c->webos_rebox_pending = true;
		guit->misc->schedule(50, html_webos_rebox, c);
		return;
	}
	c->webos_rebox_css_wait = 0;
	if (dom_document_get_document_element(c->document, (void *)&html) !=
	    DOM_NO_ERR || html == NULL) {
		return;
	}

	nsu_getmonotonic_ms(&t0);

	/* nothing may point into the old tree any more */
	if (c->focus_type == HTML_FOCUS_TEXTAREA &&
	    c->focus_owner.textarea != NULL)
		focus_gadget = c->focus_owner.textarea->gadget;
	selection_clear(c->sel, false);
	c->drag_type = HTML_DRAG_NONE;
	c->drag_owner.no_owner = true;
	c->selection_type = HTML_SELECTION_NONE;
	c->selection_owner.none = true;
	c->focus_type = HTML_FOCUS_SELF;
	c->focus_owner.self = true;

	old_select = c->select_ctx;
	n_added = NOF_ELEMENTS(added);
	html_webos_control_states(c);
	part = html_css_restyle_check(c, added, &n_added) &&
			!c->webos_restyle_all;
#if defined(NS_STALL) || defined(NS_RESTYLE_CHECK)
	fprintf(stderr, "RESTYLE part %d: all %d shadow %d added %u of %u\n",
			part, c->webos_restyle_all, c->webos_shadow, n_added,
			c->webos_restyle_nsheets);
#endif
	if (!part || n_added > 0) {
		/* a new selection context picks up stylesheets added since */
		c->select_ctx = NULL;
		if (html_css_new_selection_context(c, &c->select_ctx) !=
		    NSERROR_OK) {
			c->select_ctx = old_select;
			c->webos_restyle_all = true;
			dom_node_unref(html);
			return;
		}
	}

	old_bctx = c->bctx;
	{
		unsigned int cap = c->webos_scroll_n;
		html_webos_scroll_save_box(c, c->layout, &cap);
		if (c->webos_scroll_n > 0)
			guit->misc->schedule(3000, html_webos_scroll_expire, c);
	}
	old_layout = c->layout;
	/* (a new tree has its fixed boxes in their first place) */
	html_webos_fixed_apply(c, 0, 0, false);
	old_iframes = c->iframe;
	c->bctx = NULL;
	c->iframe = NULL;
	html_object_rebox_begin(c);

	if (part) {
		nscss_webos_restyle_changed(c, html, c->webos_restyle_cq,
				added, n_added);
	} else {
		nscss_webos_has_forget(c);
		nscss_webos_clear_node_data(html);
		nscss_webos_restyle_shadows(c, html, false, false);
	}
	/* (true if this rebuild fails; set again by changes from here on) */
	c->webos_restyle_all = false;
	c->webos_restyle_cq = false;
	c->webos_restyle_part = part;
	html_cq_invalidate();

	/* a control gets its box when it is built; inside something no longer
	 * displayed it is not, and must not keep the one about to be freed */
	n_ctl = html_webos_control_boxes(c, NULL, 0);
	if (n_ctl > 0) {
		ctl_boxes = malloc(n_ctl * sizeof(*ctl_boxes));
		if (ctl_boxes != NULL)
			html_webos_control_boxes(c, ctl_boxes, n_ctl);
	}

	html_webos_rebox_ok = false;
	c->box_generation = c->dom_generation;
	if (!c->webos_script_layout && html_webos_rebuilding == NULL) {
		html_webos_old_bctx = old_bctx;
		html_webos_rebuilding = c;
	}
	if (dom_to_box_sync(html, c, html_webos_rebox_done) != NSERROR_OK)
		html_webos_rebox_ok = false;
	if (html_webos_rebuilding == c)
		html_webos_rebuilding = NULL;
	c->webos_restyle_part = false;
	nsu_getmonotonic_ms(&tb);
	dom_node_unref(html);

	if (!html_webos_rebox_ok || c->layout == old_layout) {
		/* keep the old tree; leak the partial new one rather
		 * than risk objects pointing into it */
		NSLOG(netsurf, WARNING, "layout rebuild failed");
		for (ci = 0; ctl_boxes != NULL && ci < n_ctl; ci++)
			ctl_boxes[ci].control->box = ctl_boxes[ci].box;
		free(ctl_boxes);
		html_object_rebox_end(c, false);
		c->layout = old_layout;
		c->bctx = old_bctx;
		c->iframe = old_iframes;
		if (c->select_ctx != old_select) {
			css_select_ctx_destroy(c->select_ctx);
			c->select_ctx = old_select;
		}
		c->webos_restyle_all = true;
		html_webos_fixed_apply(c, c->webos_fixed_x, c->webos_fixed_y,
				false);
		return;
	}
	free(ctl_boxes);
	if (c->select_ctx != old_select)
		css_select_ctx_destroy(old_select);
	html_object_rebox_end(c, true);

	/* iframes: those still in the page keep their window */
	if (c->bw != NULL)
		browser_window_webos_rebind_iframes(c->bw);

	imagemap_destroy(c);
	(void) imagemap_extract(c);

	/* old boxes go now (their talloc destructors free styles,
	 * scrollbars and iframe descriptors), or once the script is done */
	if (c->webos_script_layout && (c->webos_old_trees != NULL ||
			(c->webos_old_trees = talloc_zero(0, int)) != NULL)) {
		talloc_steal(c->webos_old_trees, old_bctx);
		guit->misc->schedule(0, html_webos_old_trees_free, c);
	} else {
		talloc_free(old_bctx);
	}

	if (focus_gadget != NULL && focus_gadget->box != NULL) {
		c->focus_type = HTML_FOCUS_TEXTAREA;
		c->focus_owner.textarea = focus_gadget->box;
	} else if (focus_gadget != NULL) {
		/* what had the focus is not displayed any more */
		union content_msg_data msg_data;
		html_webos_set_focus_node(c, NULL, false);
		msg_data.caret.type = CONTENT_CARET_REMOVE;
		content_broadcast(&c->base, CONTENT_MSG_CARET, &msg_data);
	}

	if (c->visible_select_menu != NULL &&
	    c->visible_select_menu->box == NULL)
		c->visible_select_menu = NULL;

	content__reformat(&c->base, false, c->base.available_width,
			  c->base.available_height);

	/* matches of a search refer to boxes */
	content_textsearch_refresh(&c->base);

	if (c->bw != NULL && c->iframe != NULL)
		browser_window_create_iframes(c->bw);

	nsu_getmonotonic_ms(&t1);
	c->webos_rebox_ms = (unsigned int)(t1 - t0);
	c->webos_rebox_count++;
#ifdef NS_STALL
	{ extern unsigned int nscss_stat[12];
	fprintf(stderr, "RESTYLE reused %u vars %u new %u | cleared: again %u "
		"place %u inline %u container %u above %u changed %u sheet %u\n", nscss_stat[0],
		nscss_stat[1], nscss_stat[2], nscss_stat[3], nscss_stat[4],
		nscss_stat[5], nscss_stat[6], nscss_stat[7],
		nscss_stat[8], nscss_stat[9]);
	memset(nscss_stat, 0, 12 * sizeof(int)); }
#endif
	fprintf(stderr, "REBOX %u took %u ms (boxes %u%s)\n",
	      c->webos_rebox_count, c->webos_rebox_ms,
	      (unsigned int)(tb - t0), part ? "" : ", all styles");
#ifdef NS_RESTYLE_CHECK
	if (part)
		html_webos_restyle_check(c);
#endif
}

/* exported function documented in html/private.h */
/* DEBUG: one line about an html content's load state */
void html_webos_debug_content(FILE *f, struct content *cc)
{
	html_content *c = (html_content *) cc;
	fprintf(f, "  status %d active %u conv %p layout %p initial %d gen %u/%u "
		"objects %u scripts %u url %.120s\n",
		cc->status, cc->active, c->box_conversion_context,
		(void *) c->layout, c->had_initial_layout,
		c->dom_generation, c->box_generation,
		c->num_objects, c->scripts_count,
		cc->llcache ? nsurl_access(llcache_handle_get_url(cc->llcache)) : "-");
}

unsigned int html_webos_paused_n;

/* exported function documented in html/private.h */
void html_webos_pause(struct content *cc, bool pause)
{
	html_content *c = (html_content *) cc;

	if (c->webos_paused == pause)
		return;
	/* (a page still being parsed is given up, html_stop()) */
	if (pause && (c->webos_closed || c->aborted ||
		      (cc->status != CONTENT_STATUS_READY &&
		       cc->status != CONTENT_STATUS_DONE)))
		return;
	c->webos_paused = pause;
	html_webos_paused_n += pause ? 1 : -1;
	if (c->jsthread != NULL)
		js_pausethread(c->jsthread, pause);
	if (pause) {
		c->webos_paused_layout = c->webos_rebox_pending ||
				c->object_reformat_pending;
		c->webos_paused_scripts = false;
		guit->misc->schedule(-1, html_webos_rebox, c);
		c->webos_rebox_pending = false;
		guit->misc->schedule(-1, html_object_reformat_cb, c);
		c->object_reformat_pending = false;
		return;
	}
	if (c->webos_closed)
		return;
	if (c->webos_paused_layout)
		html_webos_tree_changed(c);
	if (c->webos_paused_scripts && c->jsthread != NULL) {
		html_script_exec(c, false);
		html_webos_run_deferred(c);
	}
}

bool html_webos_defer_scripts(html_content *htmlc)
{
	uint64_t now = 0;
	if (htmlc != NULL && (htmlc->webos_closed ||
			      htmlc->webos_paused ||
			      html_webos_navigating_away(htmlc)))
		return true;
	if (htmlc == NULL || htmlc->box_conversion_context == NULL ||
	    htmlc->layout != NULL || htmlc->had_initial_layout)
		return false;
	nsu_getmonotonic_ms(&now);
	return now - htmlc->webos_conv_start < 8000;
}

/* exported function documented in html/private.h */
bool html_webos_rebox_sync(html_content *c)
{
	unsigned int n = c->webos_rebox_count;

	if (c->base.locked || c->reflowing ||
	    c->box_conversion_context != NULL || c->layout == NULL ||
	    c->had_initial_layout == false || c->select_ctx == NULL ||
	    c->aborted || c->webos_closed || c->webos_paused ||
	    (c->base.status != CONTENT_STATUS_READY &&
	     c->base.status != CONTENT_STATUS_DONE))
		return false;
	/* not without the page's main styles: when they are parsed */
	if (c->webos_rebox_css_wait < 20000 && html_css_big_style_settling(c))
		return false;
	guit->misc->schedule(-1, html_webos_rebox, c);
	c->webos_rebox_css_wait = 1500;	/* now: sheets as they are */
	html_webos_rebox(c);
	if (c->webos_rebox_pending) {
		/* it put itself off: leave it scheduled */
		return false;
	}
	return c->webos_rebox_count != n;
}

/* scripts may spend this much on layouts at once, and this share of the time
 * after that */
#define SCRIPT_LAYOUT_BURST_MS 700
#define SCRIPT_LAYOUT_SHARE 6	/* one sixth */
#define SCRIPT_LAYOUT_TAP_MS 2500

/* exported function documented in html/private.h */
void html_webos_layout_for_script(html_content *c)
{
	extern int dukky_running_threads;
	uint64_t t0, t1;
	int cost;
	bool tap;

	if (c->dom_generation == c->box_generation || c->layout == NULL ||
	    !c->had_initial_layout || c->webos_script_layout)
		return;
	/* a frame's script measuring the page around it: the layout may do
	 * away with the frame, and so with the script */
	if (dukky_running_threads > 1 || html_webos_navigating_away(c))
		return;

	nsu_getmonotonic_ms(&t0);
	if (c->webos_script_t == 0) {
		c->webos_script_ms = SCRIPT_LAYOUT_BURST_MS;
	} else {
		uint64_t add = (t0 - c->webos_script_t) / SCRIPT_LAYOUT_SHARE;
		if (add == 0 && t0 != c->webos_script_t)
			goto budget;	/* (count on from there) */
		if (add > SCRIPT_LAYOUT_BURST_MS)
			add = SCRIPT_LAYOUT_BURST_MS;
		c->webos_script_ms = min(SCRIPT_LAYOUT_BURST_MS,
				c->webos_script_ms + (int) add);
	}
	c->webos_script_t = t0;
budget:
	/* (before the first rebuild: what the first layout took) */
	cost = c->webos_rebox_count > 0 ? c->webos_rebox_ms : c->webos_conv_ms;
	/* what a tap opens is placed by its size: once for each tap that may
	 * cost more */
	tap = c->webos_tap_ms != 0 && t0 - c->webos_tap_ms < 1500 &&
		c->webos_script_tap != c->webos_tap_ms &&
		cost <= SCRIPT_LAYOUT_TAP_MS;
	if (cost > c->webos_script_ms) {
		if (!tap)
			return;
		c->webos_script_tap = c->webos_tap_ms;
	}
	c->webos_script_layout = true;
	html_webos_rebox_sync(c);
	c->webos_script_layout = false;
	nsu_getmonotonic_ms(&t1);
	c->webos_script_ms = max(-SCRIPT_LAYOUT_TAP_MS,
			c->webos_script_ms - (int) (t1 - t0));
}

/* a layout asked for while the page is parsed may take this long, and all of
 * them for one page together */
#ifndef EARLY_LAYOUT_MS
#define EARLY_LAYOUT_MS 600
#define EARLY_LAYOUT_ALL_MS 800
#endif
/* not with more <style> text than this to be parsed first: that cannot be
 * stopped part-way, and takes seconds for a megabyte */
#define EARLY_LAYOUT_STYLE (96 * 1024)

bool html_webos_measuring;
static uint64_t html_webos_measure_from;
static unsigned int html_webos_measure_ms;	/* may take */
static unsigned int html_webos_measure_done, html_webos_measure_all;
static bool html_webos_measure_stop;

static void html_viewport_overflow(struct box *layout);

/* exported function documented in html/private.h */
bool html_webos_measure_over(void)
{
	uint64_t now;
	unsigned int ms;

	if (html_webos_measure_stop)
		return true;
	html_webos_measure_done++;
	nsu_getmonotonic_ms(&now);
	ms = (unsigned int) (now - html_webos_measure_from);
	/* a page that will clearly not make it is given up early on (some
	 * elements are not displayed, and the first ones cost more) */
	if (ms > html_webos_measure_ms || (ms > 150 &&
			(uint64_t) ms * html_webos_measure_all >
			(uint64_t) 2 * html_webos_measure_ms *
					html_webos_measure_done))
		html_webos_measure_stop = true;
	return html_webos_measure_stop;
}

/** elements below n, as far as limit */
static unsigned int html_webos_count_elements(dom_node *root,
		unsigned int limit)
{
	dom_node *n = dom_node_ref(root), *x;
	unsigned int count = 0;

	while (n != NULL) {
		dom_node_type type;
		if (dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE && ++count >= limit)
			break;
		x = NULL;
		dom_node_get_first_child(n, &x);
		while (x == NULL && n != root) {
			dom_node *up = NULL;
			dom_node_get_next_sibling(n, &x);
			if (x != NULL)
				break;
			dom_node_get_parent_node(n, &up);
			dom_node_unref(n);
			n = up;
			if (n == NULL)
				return count;
		}
		dom_node_unref(n);
		n = x;
	}
	if (n != NULL)
		dom_node_unref(n);
	return count;
}

/* exported function documented in html/private.h */
bool html_webos_measure_early(html_content *c, void (*told)(html_content *c))
{
	dom_node *html = NULL;
	css_select_ctx *ctx;
	css_stylesheet **temps;
	unsigned int ntemps;
	struct content_html_iframe *frames = c->iframe;
	struct content_html_frames *frameset = c->frameset;
	int *bctx = c->bctx;
	struct form *f;
	struct form_control *g;
	uint64_t t1;
	bool ok = false;

	if (html_webos_measuring || html_webos_rebuilding != NULL ||
	    c->webos_early_off || c->webos_early_ms >= EARLY_LAYOUT_ALL_MS ||
	    c->layout != NULL || c->had_initial_layout || c->reflowing ||
	    c->box_conversion_context != NULL || c->select_ctx != NULL ||
	    c->aborted || c->webos_closed || c->webos_paused ||
	    c->base.status != CONTENT_STATUS_LOADING || c->document == NULL ||
	    html_webos_navigating_away(c) || !html_css_sheets_in(c))
		return false;
	if (c->webos_early_ms + c->webos_early_last > EARLY_LAYOUT_ALL_MS) {
		c->webos_early_off = true;	/* (another would not fit) */
		return false;
	}
	if (html_css_style_to_parse(c) > EARLY_LAYOUT_STYLE) {
		c->webos_early_off = true;
		fprintf(stderr, "EARLY layout not tried: long styles\n");
		return false;
	}
	if (dom_document_get_document_element(c->document, (void *) &html) !=
			DOM_NO_ERR || html == NULL)
		return false;

	nsu_getmonotonic_ms(&html_webos_measure_from);
	html_webos_measure_ms = min(EARLY_LAYOUT_MS,
			EARLY_LAYOUT_ALL_MS - c->webos_early_ms);
	html_webos_measure_done = 0;
	html_webos_measure_stop = false;
	html_webos_measure_all = html_webos_count_elements(html, 20000);

	ctx = html_css_sync_select_ctx(c, &temps, &ntemps);
	if (ctx == NULL) {
		dom_node_unref(html);
		return false;
	}
	html_get_dimensions(c);
	html_webos_measuring = true;
	c->select_ctx = ctx;
	c->bctx = NULL;
	c->iframe = NULL;
	c->frameset = NULL;
	nscss_webos_clear_node_data(html);
	html_webos_rebox_ok = false;
	if (dom_to_box_sync(html, c, html_webos_rebox_done) == NSERROR_OK &&
	    html_webos_rebox_ok && c->layout != NULL) {
		int w = FIXTOINT(css_unit_css2device_px(c->media.width,
				c->unit_len_ctx.device_dpi));
		int h = FIXTOINT(css_unit_css2device_px(c->media.height,
				c->unit_len_ctx.device_dpi));
		c->reflowing = true;
		c->unit_len_ctx.viewport_width = css_unit_device2css_px(
				INTTOFIX(w), c->unit_len_ctx.device_dpi);
		c->unit_len_ctx.viewport_height = css_unit_device2css_px(
				INTTOFIX(h), c->unit_len_ctx.device_dpi);
		c->unit_len_ctx.root_style = c->layout->style;
		html_viewport_overflow(c->layout);
		ok = layout_document(c, w, h);
		c->reflowing = false;
		if (ok)
			told(c);
	}

	/* as if it had never been */
	for (f = c->forms; f != NULL; f = f->prev)
		for (g = f->controls; g != NULL; g = g->next)
			g->box = NULL;
	c->layout = NULL;
	c->unit_len_ctx.root_style = NULL;
	if (c->frameset != NULL)
		html_destroy_frameset(c->frameset);
	if (c->iframe != NULL)
		html_destroy_iframe(c->iframe);
	if (c->bctx != NULL)
		talloc_free(c->bctx);
	c->bctx = bctx;
	c->iframe = frames;
	c->frameset = frameset;
	nscss_webos_clear_node_data(html);
	c->select_ctx = NULL;
	html_cq_invalidate();
	html_css_sync_select_ctx_done(c, ctx, temps, ntemps);
	dom_node_unref(html);
	html_webos_measuring = false;

	nsu_getmonotonic_ms(&t1);
	c->webos_early_last = (unsigned int) (t1 - html_webos_measure_from);
	c->webos_early_ms += c->webos_early_last;
	if (!ok)
		c->webos_early_off = true;
	fprintf(stderr, "EARLY layout %s: %u ms, %u ms in all, %u of %u "
			"elements\n", ok ? "done" : "given up",
			(unsigned int) (t1 - html_webos_measure_from),
			c->webos_early_ms, html_webos_measure_done,
			html_webos_measure_all);
	return ok;
}

void html_webos_document_changed(html_content *htmlc)
{
	htmlc->webos_restyle_all = true;
	html_webos_tree_changed(htmlc);
}

/* exported function documented in html/private.h */
void html_webos_tree_changed(html_content *htmlc)
{
	unsigned int delay;

	htmlc->dom_generation++;

	if (htmlc->webos_paused) {
		htmlc->webos_paused_layout = true;
		return;
	}
	if (htmlc->webos_rebox_pending || htmlc->had_initial_layout == false ||
	    htmlc->box_conversion_context != NULL || htmlc->layout == NULL ||
	    htmlc->aborted)
		return;
	/* at most about a quarter of the time is spent rebuilding */
	delay = htmlc->webos_rebox_ms * 3;
	if (delay < 300)
		delay = 300;
	{
		/* the answer to a tap (a menu opening, a checkbox's :checked
		 * style) is shown as soon as the tap's events are done */
		uint64_t now;
		nsu_getmonotonic_ms(&now);
		if (htmlc->webos_tap_ms != 0 && now - htmlc->webos_tap_ms < 700)
			delay = 10;
	}
	htmlc->webos_rebox_retries = 0;
	htmlc->webos_rebox_pending = true;
	guit->misc->schedule(delay, html_webos_rebox, htmlc);
}
#endif

static void
html_document_user_data_handler(dom_node_operation operation,
				dom_string *key, void *data,
				struct dom_node *src,
				struct dom_node *dst)
{
	if (dom_string_isequal(corestring_dom___ns_key_html_content_data,
			       key) == false || data == NULL) {
		return;
	}

	switch (operation) {
	case DOM_NODE_CLONED:
		NSLOG(netsurf, INFO, "Cloned");
		break;
	case DOM_NODE_RENAMED:
		NSLOG(netsurf, INFO, "Renamed");
		break;
	case DOM_NODE_IMPORTED:
		NSLOG(netsurf, INFO, "imported");
		break;
	case DOM_NODE_ADOPTED:
		NSLOG(netsurf, INFO, "Adopted");
		break;
	case DOM_NODE_DELETED:
		/* This is the only path I expect */
		break;
	default:
		NSLOG(netsurf, INFO, "User data operation not handled.");
		assert(0);
	}
}


static nserror
html_create_html_data(html_content *c, const http_parameter *params)
{
	lwc_string *charset;
	nserror nerror;
	dom_hubbub_parser_params parse_params;
	dom_hubbub_error error;
	dom_exception err;
	void *old_node_data;
	const char *prefer_color_mode = (nsoption_bool(prefer_dark_mode)) ?
			"dark" : "light";

	c->parser = NULL;
	c->parse_completed = false;
	c->conversion_begun = false;
	c->document = NULL;
	c->quirks = DOM_DOCUMENT_QUIRKS_MODE_NONE;
	c->encoding = NULL;
	c->base_url = nsurl_ref(content_get_url(&c->base));
	c->base_target = NULL;
	c->aborted = false;
	c->refresh = false;
	c->reflowing = false;
	c->title = NULL;
	c->bctx = NULL;
	c->layout = NULL;
	c->background_colour = NS_TRANSPARENT;
	c->stylesheet_count = 0;
	c->stylesheets = NULL;
	c->select_ctx = NULL;
	c->media.type = CSS_MEDIA_SCREEN;
	c->universal = NULL;
	c->num_objects = 0;
	c->object_list = NULL;
	c->forms = NULL;
	c->imagemaps = NULL;
	c->bw = NULL;
	c->frameset = NULL;
	c->iframe = NULL;
	c->page = NULL;
	c->font_func = guit->layout;
	c->drag_type = HTML_DRAG_NONE;
	c->drag_owner.no_owner = true;
	c->selection_type = HTML_SELECTION_NONE;
	c->selection_owner.none = true;
	c->focus_type = HTML_FOCUS_SELF;
	c->focus_owner.self = true;
	c->scripts_count = 0;
	c->scripts = NULL;
	c->jsthread = NULL;

	/* the global preference, or this site's exception */
	c->enable_scripting = site_js_allowed(c->base_url);
#ifdef __webos__
	{
		/* the Home page has none, and is not to wait for them */
		extern bool webos_is_start_page(const char *url);
		if (webos_is_start_page(nsurl_access(c->base_url)))
			c->enable_scripting = false;
	}
#endif
	c->base.active = 1; /* The html content itself is active */

	if (lwc_intern_string("*", SLEN("*"), &c->universal) != lwc_error_ok) {
		return NSERROR_NOMEM;
	}

	if (lwc_intern_string(prefer_color_mode, strlen(prefer_color_mode),
			&c->media.prefers_color_scheme) != lwc_error_ok) {
		lwc_string_unref(c->universal);
		c->universal = NULL;
		return NSERROR_NOMEM;
	}

	c->sel = selection_create((struct content *)c);

	nerror = http_parameter_list_find_item(params, corestring_lwc_charset, &charset);
	if (nerror == NSERROR_OK) {
		c->encoding = strdup(lwc_string_data(charset));

		lwc_string_unref(charset);

		if (c->encoding == NULL) {
			lwc_string_unref(c->universal);
			c->universal = NULL;
			lwc_string_unref(c->media.prefers_color_scheme);
			c->media.prefers_color_scheme = NULL;
			return NSERROR_NOMEM;

		}
		c->encoding_source = DOM_HUBBUB_ENCODING_SOURCE_HEADER;
	}

	/* Create the parser binding */
	parse_params.enc = c->encoding;
	parse_params.fix_enc = true;
	parse_params.enable_script = c->enable_scripting;
	parse_params.msg = NULL;
	parse_params.script = html_process_script;
	parse_params.ctx = c;
	parse_params.daf = html_dom_event_fetcher;

	error = dom_hubbub_parser_create(&parse_params,
					 &c->parser,
					 &c->document);
	if ((error != DOM_HUBBUB_OK) && (c->encoding != NULL)) {
		/* Ok, we don't support the declared encoding. Bailing out
		 * isn't exactly user-friendly, so fall back to autodetect */
		free(c->encoding);
		c->encoding = NULL;

		parse_params.enc = c->encoding;

		error = dom_hubbub_parser_create(&parse_params,
						 &c->parser,
						 &c->document);
	}
	if (error != DOM_HUBBUB_OK) {
		nsurl_unref(c->base_url);
		c->base_url = NULL;

		lwc_string_unref(c->universal);
		c->universal = NULL;
		lwc_string_unref(c->media.prefers_color_scheme);
		c->media.prefers_color_scheme = NULL;

		return libdom_hubbub_error_to_nserror(error);
	}

	err = dom_node_set_user_data(c->document,
				     corestring_dom___ns_key_html_content_data,
				     c, html_document_user_data_handler,
				     (void *) &old_node_data);
	if (err != DOM_NO_ERR) {
		dom_hubbub_parser_destroy(c->parser);
		c->parser = NULL;
		nsurl_unref(c->base_url);
		c->base_url = NULL;

		lwc_string_unref(c->universal);
		c->universal = NULL;
		lwc_string_unref(c->media.prefers_color_scheme);
		c->media.prefers_color_scheme = NULL;

		NSLOG(netsurf, INFO, "Unable to set user data.");
		return NSERROR_DOM;
	}

	assert(old_node_data == NULL);

	return NSERROR_OK;

}

/**
 * Part a document from its content, before the content (or its scripts) go
 *
 * Ending a page's scripts can still run some that were waiting, and other
 * frames can hold its nodes: what they do to the document must not reach
 * the content any more.
 */
static void html_document_let_go(html_content *html)
{
	void *old_node_data;

	if (html->document == NULL)
		return;
	dom_document_forget_client(html->document);
	dom_node_set_user_data(html->document,
			corestring_dom___ns_key_html_content_data,
			NULL, NULL, (void *) &old_node_data);
}

/**
 * Create a CONTENT_HTML.
 *
 * The content_html_data structure is initialized and the HTML parser is
 * created.
 */

static nserror
html_create(const content_handler *handler,
	    lwc_string *imime_type,
	    const http_parameter *params,
	    llcache_handle *llcache,
	    const char *fallback_charset,
	    bool quirks,
	    struct content **c)
{
	html_content *html;
	nserror error;

	html = calloc(1, sizeof(html_content));
	if (html != NULL)
		html_live_contents++;
	if (html == NULL)
		return NSERROR_NOMEM;

	error = content__init(&html->base, handler, imime_type, params,
			llcache, fallback_charset, quirks);
	if (error != NSERROR_OK) {
		free(html);
		return error;
	}

	error = html_create_html_data(html, params);
	if (error != NSERROR_OK) {
		content_broadcast_error(&html->base, error, NULL);
		free(html);
		return error;
	}

	error = html_css_new_stylesheets(html);
	if (error != NSERROR_OK) {
		content_broadcast_error(&html->base, error, NULL);
		free(html);
		return error;
	}

	*c = (struct content *) html;

	return NSERROR_OK;
}



static nserror
html_process_encoding_change(struct content *c,
			     const char *data,
			     unsigned int size)
{
	html_content *html = (html_content *) c;
	dom_hubbub_parser_params parse_params;
	dom_hubbub_error error;
	const char *encoding;
	const uint8_t *source_data;
	size_t source_size;
	void *old_node_data;
	unsigned int n;

	/* Retrieve new encoding */
	encoding = dom_hubbub_parser_get_encoding(html->parser,
						  &html->encoding_source);
	if (encoding == NULL) {
		return NSERROR_NOMEM;
	}

	if (html->encoding != NULL) {
		free(html->encoding);
		html->encoding = NULL;
	}

	html->encoding = strdup(encoding);
	if (html->encoding == NULL) {
		return NSERROR_NOMEM;
	}

	html_document_let_go(html);

	/* The page starts again: what scripts did to the first document goes
	 * with it, and none of its scripts still waiting may run */
	for (n = 0; n != html->scripts_count; n++) {
		if (html->scripts[n].type != HTML_SCRIPT_SYNC)
			html->scripts[n].already_started = true;
	}
	if (html->jsthread != NULL) {
		js_destroythread(html->jsthread);
		html->jsthread = NULL;
	}

	/* Destroy binding */
	dom_hubbub_parser_destroy(html->parser);
	html->parser = NULL;

	if (html->document != NULL) {
		dom_node_unref(html->document);
		html->document = NULL;
	}

	parse_params.enc = html->encoding;
	parse_params.fix_enc = true;
	parse_params.enable_script = html->enable_scripting;
	parse_params.msg = NULL;
	parse_params.script = html_process_script;
	parse_params.ctx = html;
	parse_params.daf = html_dom_event_fetcher;

	/* Create new binding, using the new encoding */
	error = dom_hubbub_parser_create(&parse_params,
					 &html->parser,
					 &html->document);
	if (error != DOM_HUBBUB_OK) {
		/* Ok, we don't support the declared encoding. Bailing out
		 * isn't exactly user-friendly, so fall back to Windows-1252 */
		free(html->encoding);
		html->encoding = strdup("Windows-1252");
		if (html->encoding == NULL) {
			return NSERROR_NOMEM;
		}
		parse_params.enc = html->encoding;

		error = dom_hubbub_parser_create(&parse_params,
						 &html->parser,
						 &html->document);

		if (error != DOM_HUBBUB_OK) {
			return libdom_hubbub_error_to_nserror(error);
		}

	}

	/* scripts find the page through its document (cookies, styles) */
	if (dom_node_set_user_data(html->document,
				   corestring_dom___ns_key_html_content_data,
				   html, html_document_user_data_handler,
				   (void *) &old_node_data) != DOM_NO_ERR) {
		return NSERROR_DOM;
	}

	source_data = content__get_source_data(c, &source_size);

	/* Reprocess all the data.  This is safe because
	 * the encoding is now specified at parser start which means
	 * it cannot be changed again.
	 */
	error = dom_hubbub_parser_parse_chunk(html->parser,
					      source_data,
					      source_size);

	return libdom_hubbub_error_to_nserror(error);
}


/**
 * Process data for CONTENT_HTML.
 */

static bool
html_process_data(struct content *c, const char *data, unsigned int size)
{
	html_content *html = (html_content *) c;
	dom_hubbub_error dom_ret;
	nserror err = NSERROR_OK; /* assume its all going to be ok */

	dom_ret = dom_hubbub_parser_parse_chunk(html->parser,
					      (const uint8_t *) data,
					      size);

	err = libdom_hubbub_error_to_nserror(dom_ret);

	/* deal with encoding change */
	if (err == NSERROR_ENCODING_CHANGE) {
		 err = html_process_encoding_change(c, data, size);
	}

	/* broadcast the error if necessary */
	if (err != NSERROR_OK) {
		content_broadcast_error(c, err, NULL);
		return false;
	}

	return true;
}


/**
 * Convert a CONTENT_HTML for display.
 *
 * The following steps are carried out in order:
 *
 *  - parsing to an XML tree is completed
 *  - stylesheets are fetched
 *  - the XML tree is converted to a box tree and object fetches are started
 *
 * On exit, the content status will be either CONTENT_STATUS_DONE if the
 * document is completely loaded or CONTENT_STATUS_READY if objects are still
 * being fetched.
 */

static bool html_convert(struct content *c)
{
	html_content *htmlc = (html_content *) c;
	dom_exception exc; /* returned by libdom functions */

	/* The quirk check and associated stylesheet fetch is "safe"
	 * once the root node has been inserted into the document
	 * which must have happened by this point in the parse.
	 *
	 * faliure to retrive the quirk mode or to start the
	 * stylesheet fetch is non fatal as this "only" affects the
	 * render and it would annoy the user to fail the entire
	 * render for want of a quirks stylesheet.
	 */
	exc = dom_document_get_quirks_mode(htmlc->document, &htmlc->quirks);
	if (exc == DOM_NO_ERR) {
		html_css_quirks_stylesheets(htmlc);
		NSLOG(netsurf, INFO, "quirks set to %d", htmlc->quirks);
	}

	htmlc->base.active--; /* the html fetch is no longer active */
	NSLOG(netsurf, INFO, "%d fetches active (%p)", htmlc->base.active, c);

	/* The parse cannot be completed here because it may be paused
	 * untill all the resources being fetched have completed.
	 */

	/* if there are no active fetches in progress no scripts are
	 * being fetched or they completed already.
	 */
	if (html_can_begin_conversion(htmlc)) {
		return html_begin_conversion(htmlc);
	}
	return true;
}

/* Exported interface documented in html_internal.h */
bool html_can_begin_conversion(html_content *htmlc)
{
	unsigned int i;

	/* Cannot begin conversion if we're still fetching stuff (async and
	 * deferred scripts excepted: they run after the first paint) */
	if (htmlc->base.active != htmlc->webos_script_fetches)
		return false;

	for (i = 0; i != htmlc->stylesheet_count; i++) {
		/* Cannot begin conversion if the stylesheets are modified */
		if (htmlc->stylesheets[i].modified &&
		    !htmlc->stylesheets[i].unused)
			return false;
	}

	/* All is good, begin */
	return true;
}

bool
html_begin_conversion(html_content *htmlc)
{
	dom_node *html;
	nserror ns_error;
	struct form *f;
	dom_exception exc; /* returned by libdom functions */
	dom_string *node_name = NULL;
	dom_hubbub_error error;

	/* The act of completing the parse can result in additional data
	 * being flushed through the parser. This may result in new style or
	 * script nodes, upon which the conversion depends. Thus, once we
	 * have completed the parse, we must check again to see if we can
	 * begin the conversion. If we can't, we must stop and wait for the
	 * new styles/scripts to be processed. Once they have been processed,
	 * we will be called again to begin the conversion for real. Thus,
	 * we must also ensure that we don't attempt to complete the parse
	 * multiple times, so store a flag to indicate that parsing is
	 * complete to avoid repeating the completion pointlessly.
	 */
	if (htmlc->parse_completed == false) {
		NSLOG(netsurf, INFO, "Completing parse (%p)", htmlc);
		/* complete parsing */
		error = dom_hubbub_parser_completed(htmlc->parser);
		if (error == DOM_HUBBUB_HUBBUB_ERR_PAUSED && htmlc->base.active > 0) {
			/* The act of completing the parse failed because we've
			 * encountered a sync script which needs to run
			 */
			NSLOG(netsurf, INFO, "Completing parse brought synchronous JS to light, cannot complete yet");
			return true;
		}
		if (error != DOM_HUBBUB_OK) {
			NSLOG(netsurf, INFO, "Parsing failed");

			content_broadcast_error(&htmlc->base,
						libdom_hubbub_error_to_nserror(error),
						NULL);

			return false;
		}
		htmlc->parse_completed = true;
	}

	if (html_can_begin_conversion(htmlc) == false) {
		NSLOG(netsurf, INFO, "Can't begin conversion (%p)", htmlc);
		/* We can't proceed (see commentary above) */
		return true;
	}

	/* Give up processing if we've been aborted */
	if (htmlc->aborted) {
		NSLOG(netsurf, INFO, "Conversion aborted (%p) (active: %u)",
		      htmlc, htmlc->base.active);
		content_set_error(&htmlc->base);
		content_broadcast_error(&htmlc->base, NSERROR_STOPPED, NULL);
		return false;
	}

	/* called again (a stylesheet arrived later): the scripts, forms and
	 * DOMContentLoaded are done already */
	if (htmlc->conversion_begun) {
		if (htmlc->base.active == htmlc->webos_script_fetches)
			html_finish_conversion(htmlc);
		return true;
	}

	/* Conversion begins proper at this point */
	htmlc->conversion_begun = true;

	html_shadow_templates(htmlc);

	/* complete script execution, including deferred scripts */
	if (htmlc->jsthread != NULL)
		htmlc->webos_dcl_pending = true;	/* after the first paint */
	else
		html_script_exec(htmlc, true);

	/* fire a simple event that bubbles named DOMContentLoaded at
	 * the Document.
	 */

	/* get encoding */
	if (htmlc->encoding == NULL) {
		const char *encoding;

		encoding = dom_hubbub_parser_get_encoding(htmlc->parser,
					&htmlc->encoding_source);
		if (encoding == NULL) {
			content_broadcast_error(&htmlc->base,
						NSERROR_NOMEM,
						NULL);
			return false;
		}

		htmlc->encoding = strdup(encoding);
		if (htmlc->encoding == NULL) {
			content_broadcast_error(&htmlc->base,
						NSERROR_NOMEM,
						NULL);
			return false;
		}
	}

	/* locate root element and ensure it is html */
	exc = dom_document_get_document_element(htmlc->document, (void *) &html);
	if ((exc != DOM_NO_ERR) || (html == NULL)) {
		NSLOG(netsurf, INFO, "error retrieving html element from dom");
		content_broadcast_error(&htmlc->base, NSERROR_DOM, NULL);
		return false;
	}

	exc = dom_node_get_node_name(html, &node_name);
	if ((exc != DOM_NO_ERR) ||
	    (node_name == NULL) ||
	    (!dom_string_caseless_lwc_isequal(node_name,
			corestring_lwc_html))) {
		NSLOG(netsurf, INFO, "root element not html");
		content_broadcast_error(&htmlc->base, NSERROR_DOM, NULL);
		dom_node_unref(html);
		return false;
	}
	dom_string_unref(node_name);

	/* Retrieve forms from parser */
	htmlc->forms = html_forms_get_forms(htmlc->encoding,
			(dom_html_document *) htmlc->document);
	for (f = htmlc->forms; f != NULL; f = f->prev) {
		nsurl *action;

		/* Make all actions absolute */
		if (f->action == NULL || f->action[0] == '\0') {
			/* HTML5 4.10.22.3 step 9 */
			nsurl *doc_addr = content_get_url(&htmlc->base);
			ns_error = nsurl_join(htmlc->base_url,
					      nsurl_access(doc_addr),
					      &action);
		} else {
			ns_error = nsurl_join(htmlc->base_url,
					      f->action,
					      &action);
		}

		if (ns_error != NSERROR_OK) {
			content_broadcast_error(&htmlc->base, ns_error, NULL);

			dom_node_unref(html);
			return false;
		}

		free(f->action);
		f->action = strdup(nsurl_access(action));
		nsurl_unref(action);
		if (f->action == NULL) {
			content_broadcast_error(&htmlc->base,
						NSERROR_NOMEM,
						NULL);

			dom_node_unref(html);
			return false;
		}

		/* Ensure each form has a document encoding */
		if (f->document_charset == NULL) {
			f->document_charset = strdup(htmlc->encoding);
			if (f->document_charset == NULL) {
				content_broadcast_error(&htmlc->base,
							NSERROR_NOMEM,
							NULL);
				dom_node_unref(html);
				return false;
			}
		}
	}

	/* controls in no known form are kept here (see forms.c) */
	{
		struct form *o = calloc(1, sizeof(*o));
		if (o != NULL) {
			o->orphans = true;
			if (htmlc->forms == NULL) {
				htmlc->forms = o;
			} else {
				for (f = htmlc->forms; f->prev != NULL;
				     f = f->prev)
					;
				f->prev = o;
			}
		}
	}

	dom_node_unref(html);

	if (htmlc->base.active == htmlc->webos_script_fetches) {
		html_finish_conversion(htmlc);
	}

	return true;
}


/**
 * Stop loading a CONTENT_HTML.
 *
 * called when the content is aborted. This must clean up any state
 * created during the fetch.
 */

static void html_stop(struct content *c)
{
	html_content *htmlc = (html_content *) c;

	switch (c->status) {
	case CONTENT_STATUS_LOADING:
		/* Still loading; simply flag that we've been aborted
		 * html_convert/html_finish_conversion will do the rest */
		htmlc->aborted = true;
		if (htmlc->jsthread != NULL) {
			/* Close the JS thread to cancel out any callbacks */
			js_closethread(htmlc->jsthread);
		}
		break;

	case CONTENT_STATUS_READY:
		html_object_abort_objects(htmlc);

		/* If there are no further active fetches and we're still
		 * in the READY state, transition to the DONE state. */
		if (c->status == CONTENT_STATUS_READY && c->active == 0) {
			content_set_done(c);
			html_load_event_begin(htmlc);
		}

		break;

	case CONTENT_STATUS_DONE:
		/* Nothing to do */
		break;

	default:
		NSLOG(netsurf, INFO, "Unexpected status %d (%p)", c->status,
		      c);
		assert(0);
	}
}


/**
 * Reformat a CONTENT_HTML to a new width.
 */

#ifdef __webos__
/* ---- position: fixed ----
 * The layout puts a fixed box where it belongs with the page scrolled to its
 * top.  Once a scroll comes to rest the boxes are moved along (while it goes
 * on they move with the page: the screen's contents are copied then, which is
 * what makes scrolling fast here). */

/* move the fixed boxes in and under box by dx, dy; with redraw set the places
 * they leave and come to are drawn again.  True if there were any. */
static bool html_webos_fixed_move(html_content *c, struct box *box,
		int dx, int dy, bool redraw)
{
	struct box *b, *p;
	bool any = false;

	for (b = box->children; b != NULL; b = b->next) {
		int x, y, px, py;

		if (b->style == NULL || css_computed_position(b->style) !=
				CSS_POSITION_FIXED) {
			if (b->children != NULL && html_webos_fixed_move(c, b,
					dx, dy, redraw))
				any = true;
			continue;
		}
		/* (fixed ones inside it go with it) */
		any = true;
		if (redraw) {
			box_coords(b, &x, &y);
			content__request_redraw(&c->base,
				x + b->descendant_x0 - 1,
				y + b->descendant_y0 - 1,
				b->descendant_x1 - b->descendant_x0 + 2,
				b->descendant_y1 - b->descendant_y0 + 2);
		}
		b->x += dx;
		b->y += dy;
		/* what is outside of a box's bounds is not drawn */
		px = b->x;
		py = b->y;
		for (p = b->parent; p != NULL; p = p->parent) {
			p->descendant_x0 = min(p->descendant_x0,
					px + b->descendant_x0);
			p->descendant_y0 = min(p->descendant_y0,
					py + b->descendant_y0);
			p->descendant_x1 = max(p->descendant_x1,
					px + b->descendant_x1);
			p->descendant_y1 = max(p->descendant_y1,
					py + b->descendant_y1);
			px += p->x;
			py += p->y;
		}
		if (redraw) {
			box_coords(b, &x, &y);
			content__request_redraw(&c->base,
				x + b->descendant_x0 - 1,
				y + b->descendant_y0 - 1,
				b->descendant_x1 - b->descendant_x0 + 2,
				b->descendant_y1 - b->descendant_y0 + 2);
		}
	}
	return any;
}

static void html_webos_fixed_apply(html_content *c, int x, int y, bool redraw)
{
	int dx = x - c->webos_fixed_ax, dy = y - c->webos_fixed_ay;

	if (c->layout == NULL || (dx == 0 && dy == 0))
		return;
	html_webos_fixed_move(c, c->layout, dx, dy, redraw);
	c->webos_fixed_ax = x;
	c->webos_fixed_ay = y;
}

/* exported function documented in html/html.h */
void html_webos_scrolled(struct hlcache_handle *h, int x, int y, int w, int ht)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);
	int vw, vh;

	if (c == NULL || content_get_type(h) != CONTENT_HTML ||
	    c->webos_closed || c->layout == NULL || c->reflowing)
		return;
	/* zoomed in, the screen moves about inside the viewport and only
	 * takes it along at its edges */
	vw = c->base.available_width;
	vh = c->base.available_height;
	c->webos_fixed_x = max(min(c->webos_fixed_x, x), x + w - vw);
	c->webos_fixed_y = max(min(c->webos_fixed_y, y), y + ht - vh);
	if (c->webos_fixed_x > x)
		c->webos_fixed_x = x;
	if (c->webos_fixed_y > y)
		c->webos_fixed_y = y;
	html_webos_caret_dx = c->webos_fixed_x - c->webos_fixed_ax;
	html_webos_caret_dy = c->webos_fixed_y - c->webos_fixed_ay;
	if (!html_webos_caret_fixed || c->focus_type != HTML_FOCUS_TEXTAREA)
		html_webos_caret_dx = html_webos_caret_dy = 0;
	html_webos_fixed_apply(c, c->webos_fixed_x, c->webos_fixed_y, true);

	/* (no scripts while boxes are made: the next redraw tells them) */
	if ((x != c->webos_scrolled_x || y != c->webos_scrolled_y) &&
	    html_webos_rebuilding == NULL && c->jsthread != NULL &&
	    !c->webos_paused) {
		c->webos_scrolled_x = x;
		c->webos_scrolled_y = y;
		js_fire_event(c->jsthread, "scroll", c->document, NULL);
	}
}
#endif

/**
 * The overflow of <body> is the window's if <html> has none of its own (CSS
 * Overflow 3.3): with "body { height: 100%; overflow: auto }" the window
 * scrolls, not a box in it.
 */
static void html_viewport_overflow(struct box *root)
{
	struct box *b;

	if (root == NULL || root->style == NULL)
		return;
	for (b = root->children; b != NULL; b = b->next)
		if (b->type == BOX_BLOCK && b->style != NULL)
			break;
	if (b == NULL)
		return;
	b->flags &= ~VIEWPORT_OVERFLOW;
	if (css_computed_overflow_x(root->style) == CSS_OVERFLOW_VISIBLE &&
	    css_computed_overflow_y(root->style) == CSS_OVERFLOW_VISIBLE &&
	    (css_computed_overflow_y(b->style) == CSS_OVERFLOW_AUTO ||
	     css_computed_overflow_y(b->style) == CSS_OVERFLOW_SCROLL))
		b->flags |= VIEWPORT_OVERFLOW;
}

static void html_reformat(struct content *c, int width, int height)
{
	html_content *htmlc = (html_content *) c;
	struct box *layout;
	uint64_t ms_before;
	uint64_t ms_after;
	uint64_t ms_interval;

	nsu_getmonotonic_ms(&ms_before);

	htmlc->reflowing = true;

#ifdef __webos__
	/* the card turned, or the frame has another size: media queries
	 * have other answers now */
	if (htmlc->had_initial_layout && html_get_dimensions(htmlc))
		html_webos_tree_changed(htmlc);
#endif
	htmlc->unit_len_ctx.viewport_width = css_unit_device2css_px(
			INTTOFIX(width), htmlc->unit_len_ctx.device_dpi);
	htmlc->unit_len_ctx.viewport_height = css_unit_device2css_px(
			INTTOFIX(height), htmlc->unit_len_ctx.device_dpi);
	htmlc->unit_len_ctx.root_style = htmlc->layout->style;

#ifdef __webos__
	html_webos_fixed_apply(htmlc, 0, 0, false);
#endif
	html_viewport_overflow(htmlc->layout);
	layout_document(htmlc, width, height);
	layout = htmlc->layout;
#ifdef __webos__
	html_webos_scroll_replace(htmlc);
#endif

	/* width and height are at least margin box of document */
	c->width = layout->x + layout->padding[LEFT] + layout->width +
		layout->padding[RIGHT] + layout->border[RIGHT].width +
		layout->margin[RIGHT];
	c->height = layout->y + layout->padding[TOP] + layout->height +
		layout->padding[BOTTOM] + layout->border[BOTTOM].width +
		layout->margin[BOTTOM];

	/* if boxes overflow right or bottom edge, expand to contain it */
	if (c->width < layout->x + layout->descendant_x1 ||
	    c->height < layout->y + layout->descendant_y1) {
		/* fixed boxes do not count: they are in the viewport */
		int x1 = 0, y1 = 0;
		bool clip_x = false;
		layout_scroll_extent(&htmlc->unit_len_ctx, layout, &x1, &y1);
		/* overflow-x: hidden on the root (else on body) applies to
		 * the viewport: no sideways scrolling (CSS Overflow 3.3) */
		if (layout->style != NULL) {
			enum css_overflow_e o =
				css_computed_overflow_x(layout->style);
			struct box *b;
			if (o == CSS_OVERFLOW_VISIBLE) {
				for (b = layout->children; b != NULL;
						b = b->next)
					if (b->type == BOX_BLOCK &&
					    b->style != NULL)
						break;
				if (b != NULL)
					o = css_computed_overflow_x(b->style);
			}
			clip_x = o == CSS_OVERFLOW_HIDDEN;
		}
		if (!clip_x && c->width < layout->x + x1)
			c->width = layout->x + x1;
		if (c->height < layout->y + y1)
			c->height = layout->y + y1;
	}
#ifdef __webos__
	html_webos_fixed_apply(htmlc, htmlc->webos_fixed_x,
			htmlc->webos_fixed_y, false);
#endif

	selection_reinit(htmlc->sel);

	htmlc->reflowing = false;
#ifdef __webos__
	if (!htmlc->had_initial_layout) {
		extern void nsweb_early_drop(html_content *c);
		nsweb_early_drop(htmlc);
	}
	/* DOM changes made while the first box tree was being built (scripts
	 * run during the asynchronous conversion) were not seen: catch up */
	if (htmlc->had_initial_layout == false &&
	    htmlc->dom_generation != htmlc->box_generation) {
		htmlc->had_initial_layout = true;
		html_webos_tree_changed(htmlc);
	}
#endif
	if (!htmlc->had_initial_layout) {
		/* shown: now the deferred scripts */
		html_webos_schedule_post_paint(htmlc, 100);
	}
	htmlc->had_initial_layout = true;

	/* calculate next reflow time at three times what it took to reflow */
	nsu_getmonotonic_ms(&ms_after);

#ifdef __webos__
	if (html_cq_after_layout(htmlc)) {
		/* a container is not the size its contents were styled for.
		 * A big page that is still loading will change again soon:
		 * wait, so that one rebuild does for all */
		htmlc->dom_generation++;
		htmlc->webos_restyle_cq = true;
		if (!htmlc->webos_rebox_pending) {
			unsigned int delay = 10;
			if (ms_after - ms_before > 60)
				delay = htmlc->base.status !=
						CONTENT_STATUS_DONE ? 1500 :
						max(300, htmlc->webos_rebox_ms);
			htmlc->webos_rebox_retries = 0;
			htmlc->webos_rebox_pending = true;
			guit->misc->schedule(delay, html_webos_rebox, htmlc);
		}
	}
#endif

	ms_interval = (ms_after - ms_before) * 3;
	if (ms_interval < (nsoption_uint(min_reflow_period) * 10)) {
		ms_interval = nsoption_uint(min_reflow_period) * 10;
	}
	c->reformat_time = ms_after + ms_interval;
}


/**
 * Redraw a box.
 *
 * \param  h	content containing the box, of type CONTENT_HTML
 * \param  box  box to redraw
 */

void html_redraw_a_box(hlcache_handle *h, struct box *box)
{
	int x, y;

	box_coords(box, &x, &y);

	content_request_redraw(h, x, y,
			box->padding[LEFT] + box->width + box->padding[RIGHT],
			box->padding[TOP] + box->height + box->padding[BOTTOM]);
}


/**
 * Redraw a box.
 *
 * \param html  content containing the box, of type CONTENT_HTML
 * \param box  box to redraw.
 */

void html__redraw_a_box(struct html_content *html, struct box *box)
{
	int x, y;

	if (box == NULL)
		return;	/* a form control that is not displayed */

	box_coords(box, &x, &y);

	content__request_redraw((struct content *)html, x, y,
			box->padding[LEFT] + box->width + box->padding[RIGHT],
			box->padding[TOP] + box->height + box->padding[BOTTOM]);
}

static void html_destroy_frameset(struct content_html_frames *frameset)
{
	int i;

	if (frameset->name) {
		talloc_free(frameset->name);
		frameset->name = NULL;
	}
	if (frameset->url) {
		talloc_free(frameset->url);
		frameset->url = NULL;
	}
	if (frameset->children) {
		for (i = 0; i < (frameset->rows * frameset->cols); i++) {
			if (frameset->children[i].name) {
				talloc_free(frameset->children[i].name);
				frameset->children[i].name = NULL;
			}
			if (frameset->children[i].url) {
				nsurl_unref(frameset->children[i].url);
				frameset->children[i].url = NULL;
			}
			if (frameset->children[i].children)
				html_destroy_frameset(&frameset->children[i]);
		}
		talloc_free(frameset->children);
		frameset->children = NULL;
	}
}

static void html_destroy_iframe(struct content_html_iframe *iframe)
{
	struct content_html_iframe *next;
	next = iframe;
	while ((iframe = next) != NULL) {
		next = iframe->next;
		if (iframe->name)
			talloc_free(iframe->name);
		if (iframe->url) {
			nsurl_unref(iframe->url);
			iframe->url = NULL;
		}
		talloc_free(iframe);
	}
}


static void html_free_layout(html_content *htmlc)
{
#ifdef __webos__
	html_webos_old_trees_free(htmlc);
#endif
	if (htmlc->bctx != NULL) {
		/* freeing talloc context should let the entire box
		 * set be destroyed
		 */
		talloc_free(htmlc->bctx);
	}
}

/**
 * Destroy a CONTENT_HTML and free all resources it owns.
 */

static void html_destroy(struct content *c)
{
	html_content *html = (html_content *) c;
	html_live_contents--;
	struct form *f, *g;
#ifdef __webos__
	{
		extern void nsweb_html_gone(html_content *c);
		nsweb_html_gone(html);
	}
#endif

	NSLOG(netsurf, INFO, "content %p", c);
	html_document_let_go(html);
	guit->misc->schedule(-1, html_object_reformat_cb, html);

#ifdef __webos__
	guit->misc->schedule(-1, html_load_event_check, html);
	html_frame_load_free(html);
	html_css_sync_select_ctx_free(html);
	html_css_sync_big_free(html);
	guit->misc->schedule(-1, html_webos_rebox, html);
	guit->misc->schedule(-1, html_webos_old_trees_free, html);
	guit->misc->schedule(-1, html_webos_scroll_redraw, html);
	nscss_hover_set(html, NULL);
	if (html->hover_node != NULL) {
		dom_node_unref(html->hover_node);
		html->hover_node = NULL;
	}
	html_webos_typed_free(html);
	html_webos_assist_forget(html);
	html_webos_focus_free(html);
	html_login_forget(html);
	guit->misc->schedule(-1, html_webos_scroll_expire, html);
	html_webos_scroll_clear(html);
	html_webos_scrolled_free(html);
#endif
	/* If we're still converting a layout, cancel it */
	if (html->box_conversion_context != NULL) {
		if (cancel_dom_to_box(html->box_conversion_context) != NSERROR_OK) {
			NSLOG(netsurf, CRITICAL, "WARNING, Unable to cancel conversion context, browser may crash");
		}
	}

	selection_destroy(html->sel);

	/* Destroy forms */
	for (f = html->forms; f != NULL; f = g) {
		g = f->prev;

		form_free(f);
	}

	imagemap_destroy(html);

	if (c->refresh)
		nsurl_unref(c->refresh);

	if (html->base_url)
		nsurl_unref(html->base_url);

	/* At this point we can be moderately confident the JS is offline
	 * so we destroy the JS thread.
	 */
	if (html->jsthread != NULL) {
		js_destroythread(html->jsthread);
		html->jsthread = NULL;
	}

	if (html->parser != NULL) {
		dom_hubbub_parser_destroy(html->parser);
		html->parser = NULL;
	}

	if (html->document != NULL) {
		dom_node_unref(html->document);
		html->document = NULL;
	}

	if (html->title != NULL) {
		dom_node_unref(html->title);
		html->title = NULL;
	}

	/* Free encoding */
	if (html->encoding != NULL) {
		free(html->encoding);
		html->encoding = NULL;
	}

	/* Free base target */
	if (html->base_target != NULL) {
		free(html->base_target);
		html->base_target = NULL;
	}

	/* Free frameset */
	if (html->frameset != NULL) {
		html_destroy_frameset(html->frameset);
		talloc_free(html->frameset);
		html->frameset = NULL;
	}

	/* Free iframes */
	if (html->iframe != NULL) {
		html_destroy_iframe(html->iframe);
		html->iframe = NULL;
	}

	html_cq_destroy(html);
	nscss_webos_has_forget(html);
	free(html->webos_restyle_sheets);
	html->webos_restyle_sheets = NULL;

	/* Destroy selection context */
	if (html->select_ctx != NULL) {
		css_select_ctx_destroy(html->select_ctx);
		html->select_ctx = NULL;
	}

	if (html->universal != NULL) {
		lwc_string_unref(html->universal);
		html->universal = NULL;
	}

	if (html->media.prefers_color_scheme != NULL) {
		lwc_string_unref(html->media.prefers_color_scheme);
		html->media.prefers_color_scheme = NULL;
	}

	/* Free stylesheets */
	html_css_free_stylesheets(html);

	/* Free scripts */
	html_script_free(html);

	/* Free objects */
	html_object_free_objects(html);

	/* free layout */
	html_free_layout(html);
}


static nserror html_clone(const struct content *old, struct content **newc)
{
	/** \todo Clone HTML specifics */

	/* In the meantime, we should never be called, as HTML contents
	 * cannot be shared and we're not intending to fix printing's
	 * cloning of documents. */
	assert(0 && "html_clone should never be called");

	return true;
}


/**
 * Handle a window containing a CONTENT_HTML being opened.
 */

static nserror
html_open(struct content *c,
	  struct browser_window *bw,
	  struct content *page,
	  struct object_params *params)
{
	html_content *html = (html_content *) c;

	html->bw = bw;
	html->page = (html_content *) page;
#ifdef __webos__
	html->webos_closed = false;
#endif

	html->drag_type = HTML_DRAG_NONE;
	html->drag_owner.no_owner = true;

	/* text selection */
	selection_init(html->sel);
	html->selection_type = HTML_SELECTION_NONE;
	html->selection_owner.none = true;

	html_object_open_objects(html, bw);

	return NSERROR_OK;
}


/**
 * Handle a window containing a CONTENT_HTML being closed.
 */

static nserror html_close(struct content *c)
{
	html_content *htmlc = (html_content *) c;
	nserror ret = NSERROR_OK;

	selection_clear(htmlc->sel, false);

	/* clear the html content reference to the browser window */
	htmlc->bw = NULL;
#ifdef __webos__
	html_webos_pause(c, false);
	htmlc->webos_closed = true;
	{
		extern void webos_audio_closed(struct html_content *c);
		webos_audio_closed(htmlc);
	}
	html_webos_typed_free(htmlc);
	html_webos_assist_forget(htmlc);
	html_login_forget(htmlc);
#endif

	/* remove all object references from the html content */
	html_object_close_objects(htmlc);

	if (htmlc->jsthread != NULL) {
		/* Close, but do not destroy (yet) the JS thread */
		ret = js_closethread(htmlc->jsthread);
	}

	return ret;
}


/**
 * Return an HTML content's selection context
 */

static void html_clear_selection(struct content *c)
{
	html_content *html = (html_content *) c;

	switch (html->selection_type) {
	case HTML_SELECTION_NONE:
		/* Nothing to do */
		assert(html->selection_owner.none == true);
		break;
	case HTML_SELECTION_TEXTAREA:
		textarea_clear_selection(html->selection_owner.textarea->
				gadget->data.text.ta);
		break;
	case HTML_SELECTION_SELF:
		assert(html->selection_owner.none == false);
		selection_clear(html->sel, true);
		break;
	case HTML_SELECTION_CONTENT:
		content_clear_selection(html->selection_owner.content->object);
		break;
	default:
		break;
	}

	/* There is no selection now. */
	html->selection_type = HTML_SELECTION_NONE;
	html->selection_owner.none = true;
}


/**
 * Return an HTML content's selection context
 */

static char *html_get_selection(struct content *c)
{
	html_content *html = (html_content *) c;

	switch (html->selection_type) {
	case HTML_SELECTION_TEXTAREA:
		return textarea_get_selection(html->selection_owner.textarea->
				gadget->data.text.ta);
	case HTML_SELECTION_SELF:
		assert(html->selection_owner.none == false);
		return selection_get_copy(html->sel);
	case HTML_SELECTION_CONTENT:
		return content_get_selection(
				html->selection_owner.content->object);
	case HTML_SELECTION_NONE:
		/* Nothing to do */
		assert(html->selection_owner.none == true);
		break;
	default:
		break;
	}

	return NULL;
}


/**
 * Get access to any content, link URLs and objects (images) currently
 * at the given (x, y) coordinates.
 *
 * \param[in] c html content to look inside
 * \param[in] x x-coordinate of point of interest
 * \param[in] y y-coordinate of point of interest
 * \param[out] data Positional features struct to be updated with any
 *             relevent content, or set to NULL if none.
 * \return NSERROR_OK on success else appropriate error code.
 */
static nserror
html_get_contextual_content(struct content *c, int x, int y,
			    struct browser_window_features *data)
{
	html_content *html = (html_content *) c;

	struct box *box = html->layout;
	struct box *next;
	int box_x = 0, box_y = 0;

	while ((next = box_at_point(&html->unit_len_ctx, box, x, y,
			&box_x, &box_y)) != NULL) {
		box = next;

		/* hidden boxes are ignored */
		if ((box->style != NULL) &&
		    css_computed_visibility(box->style) == CSS_VISIBILITY_HIDDEN) {
			continue;
		}

		if (box->iframe) {
			float scale = browser_window_get_scale(box->iframe);
			browser_window_get_features(box->iframe,
						    (x - box_x) * scale,
						    (y - box_y) * scale,
						    data);
		}

		if (box->object)
			content_get_contextual_content(box->object,
					x - box_x, y - box_y, data);

		if (box->object)
			data->object = box->object;

		if (box->href)
			data->link = box->href;

		if (box->usemap) {
			const char *target = NULL;
			nsurl *url = imagemap_get(html, box->usemap, box_x,
					box_y, x, y, &target);
			/* Box might have imagemap, but no actual link area
			 * at point */
			if (url != NULL)
				data->link = url;
		}
		if (box->gadget) {
			switch (box->gadget->type) {
			case GADGET_TEXTBOX:
			case GADGET_TEXTAREA:
			case GADGET_PASSWORD:
				data->form_features = CTX_FORM_TEXT;
				data->text_lines = box->gadget->type ==
						GADGET_TEXTAREA;
				data->text_secret = box->gadget->type ==
						GADGET_PASSWORD;
				data->text_empty =
					box->gadget->data.text.ta == NULL ||
					textarea_get_text(
						box->gadget->data.text.ta,
						NULL, 0) <= 1;
				break;

			case GADGET_FILE:
				data->form_features = CTX_FORM_FILE;
				break;

			default:
				data->form_features = CTX_FORM_NONE;
				break;
			}
		}
	}
	return NSERROR_OK;
}


/**
 * Scroll deepest thing within the content which can be scrolled at given point
 *
 * \param c	html content to look inside
 * \param x	x-coordinate of point of interest
 * \param y	y-coordinate of point of interest
 * \param scrx	number of px try to scroll something in x direction
 * \param scry	number of px try to scroll something in y direction
 * \return true iff scroll was consumed by something in the content
 */
static bool
html_scroll_at_point(struct content *c, int x, int y, int scrx, int scry)
{
	html_content *html = (html_content *) c;
#ifdef __webos__
	/* a box's own scrolling would call scripts, and is saved already */
	if (html_webos_rebuilding != NULL)
		return false;
#endif

	struct box *box = html->layout;
	struct box *next;
	int box_x = 0, box_y = 0;
	bool handled_scroll = false;

	/* TODO: invert order; visit deepest box first */

	while ((next = box_at_point(&html->unit_len_ctx, box, x, y,
			&box_x, &box_y)) != NULL) {
		box = next;

		if (box->style && css_computed_visibility(box->style) ==
				CSS_VISIBILITY_HIDDEN)
			continue;

		/* Pass into iframe */
		if (box->iframe) {
			float scale = browser_window_get_scale(box->iframe);

			if (browser_window_scroll_at_point(box->iframe,
							   (x - box_x) * scale,
							   (y - box_y) * scale,
							   scrx, scry) == true)
				return true;
		}

		/* Pass into textarea widget */
		if (!html_webos_scroll_probe && box->gadget && (box->gadget->type == GADGET_TEXTAREA ||
				box->gadget->type == GADGET_PASSWORD ||
				box->gadget->type == GADGET_TEXTBOX) &&
				textarea_scroll(box->gadget->data.text.ta,
						scrx, scry) == true)
			return true;

		/* Pass into object */
		if (box->object != NULL && content_scroll_at_point(
				box->object, x - box_x, y - box_y,
				scrx, scry) == true)
			return true;

#ifdef __webos__
		/* rebuilt and not drawn yet: its scrollbars are to be made */
		if (box->scroll_x == NULL && box->scroll_y == NULL) {
			int px, py;
			html_webos_box_scroll(html, box, NULL, NULL, &px, &py);
		}
		if (html_webos_scroll_probe &&
		    ((scry != 0 && scrollbar_get_range(box->scroll_y) > 0) ||
		     (scrx != 0 && scrollbar_get_range(box->scroll_x) > 0)))
			return true;
		if (html_webos_scroll_probe)
			continue;
#endif
		/* Handle box scrollbars */
		if (box->scroll_y && scrollbar_scroll(box->scroll_y, scry))
			handled_scroll = true;

		if (box->scroll_x && scrollbar_scroll(box->scroll_x, scrx))
			handled_scroll = true;

		if (handled_scroll == true)
			return true;
	}

	return false;
}

/** Helper for file gadgets to store their filename unencoded on the
 * dom node associated with the gadget.
 *
 * \todo Get rid of this crap eventually
 */
static void html__dom_user_data_handler(dom_node_operation operation,
		dom_string *key, void *_data, struct dom_node *src,
		struct dom_node *dst)
{
	char *oldfile;
	char *data = (char *)_data;

	if (!dom_string_isequal(corestring_dom___ns_key_file_name_node_data,
				key) || data == NULL) {
		return;
	}

	switch (operation) {
	case DOM_NODE_CLONED:
		if (dom_node_set_user_data(dst,
					   corestring_dom___ns_key_file_name_node_data,
					   strdup(data), html__dom_user_data_handler,
					   &oldfile) == DOM_NO_ERR) {
			if (oldfile != NULL)
				free(oldfile);
		}
		break;

	case DOM_NODE_RENAMED:
	case DOM_NODE_IMPORTED:
	case DOM_NODE_ADOPTED:
		break;

	case DOM_NODE_DELETED:
		free(data);
		break;
	default:
		NSLOG(netsurf, INFO, "User data operation not handled.");
		assert(0);
	}
}

static void html__set_file_gadget_filename(struct content *c,
	struct form_control *gadget, const char *fn)
{
	nserror ret;
	char *utf8_fn, *oldfile = NULL;
	html_content *html = (html_content *)c;
	struct box *file_box = gadget->box;

	ret = guit->utf8->local_to_utf8(fn, 0, &utf8_fn);
	if (ret != NSERROR_OK) {
		assert(ret != NSERROR_BAD_ENCODING);
		NSLOG(netsurf, INFO,
		      "utf8 to local encoding conversion failed");
		/* Load was for us - just no memory */
		return;
	}

	form_gadget_update_value(gadget, utf8_fn);

	/* corestring_dom___ns_key_file_name_node_data */
	if (dom_node_set_user_data((dom_node *)file_box->gadget->node,
				   corestring_dom___ns_key_file_name_node_data,
				   strdup(fn), html__dom_user_data_handler,
				   &oldfile) == DOM_NO_ERR) {
		if (oldfile != NULL)
			free(oldfile);
	}

	/* Redraw box. */
	html__redraw_a_box(html, file_box);
}

/* exported interface documented in html/html.h */
const char *html_file_input_paths(struct dom_node *node)
{
	char *paths = NULL;

	if (dom_node_get_user_data(node,
			corestring_dom___ns_key_file_name_node_data,
			(void *) &paths) != DOM_NO_ERR ||
	    paths == NULL || paths[0] == 0)
		return NULL;
	return paths;
}

/* exported interface documented in html/html.h */
void html_file_input_set(struct dom_node *node, const char *paths, bool events)
{
	char *old = NULL, *now = NULL;
	html_content *c = NULL;
	struct form_control *g;
	dom_document *doc = NULL;

	if (paths != NULL && paths[0] != 0)
		now = strdup(paths);
	if (dom_node_set_user_data(node,
			corestring_dom___ns_key_file_name_node_data,
			now, html__dom_user_data_handler,
			(void *) &old) != DOM_NO_ERR) {
		free(now);
		return;
	}
	free(old);

	if (dom_node_get_owner_document(node, &doc) == DOM_NO_ERR &&
	    doc != NULL) {
		dom_node_get_user_data(doc,
				corestring_dom___ns_key_html_content_data,
				(void *) &c);
		dom_node_unref(doc);
	}
	if (c != NULL && c->layout != NULL) {
		g = html_forms_get_control_for_node(c->forms, node);
		if (g != NULL && g->box != NULL)
			html__redraw_a_box(c, g->box);
	}
	if (events) {
		fire_generic_dom_event(corestring_dom_input, node, true, false);
		fire_generic_dom_event(corestring_dom_change, node, true, false);
	}
}

/* exported interface documented in html/html.h */
void html_file_input_cancelled(struct dom_node *node)
{
	dom_string *type = NULL;

	if (dom_string_create((const uint8_t *) "cancel", 6, &type) !=
			DOM_NO_ERR)
		return;
	fire_generic_dom_event(type, node, true, false);
	dom_string_unref(type);
}

/* exported interface documented in html/html.h */
bool html_file_input_alive(struct dom_node *node)
{
	html_content *c = NULL;
	dom_document *doc = NULL;

	if (dom_node_get_owner_document(node, &doc) != DOM_NO_ERR ||
	    doc == NULL)
		return false;
	dom_node_get_user_data(doc, corestring_dom___ns_key_html_content_data,
			(void *) &c);
	dom_node_unref(doc);
#ifdef __webos__
	return c != NULL && !c->webos_closed;
#else
	return c != NULL;
#endif
}

/* exported interface documented in html/html.h */
const char *html_file_type(const char *path)
{
	const char *t = guit->fetch->filetype(path);
	const char *dot = strrchr(path, '.');

	/* (what the front end says of names it does not know) */
	if (strcmp(t, "text/html") == 0 && (dot == NULL ||
	    (strcasecmp(dot, ".html") != 0 && strcasecmp(dot, ".htm") != 0)))
		return "application/octet-stream";
	return t;
}

void html_set_file_gadget_filename(struct hlcache_handle *hl,
	struct form_control *gadget, const char *fn)
{
	return html__set_file_gadget_filename(hlcache_handle_get_content(hl),
		gadget, fn);
}

/**
 * Drop a file onto a content at a particular point, or determine if a file
 * may be dropped onto the content at given point.
 *
 * \param c	html content to look inside
 * \param x	x-coordinate of point of interest
 * \param y	y-coordinate of point of interest
 * \param file	path to file to be dropped, or NULL to know if drop allowed
 * \return true iff file drop has been handled, or if drop possible (NULL file)
 */
static bool html_drop_file_at_point(struct content *c, int x, int y, char *file)
{
	html_content *html = (html_content *) c;

	struct box *box = html->layout;
	struct box *next;
	struct box *file_box = NULL;
	struct box *text_box = NULL;
	int box_x = 0, box_y = 0;

	/* Scan box tree for boxes that can handle drop */
	while ((next = box_at_point(&html->unit_len_ctx, box, x, y,
			&box_x, &box_y)) != NULL) {
		box = next;

		if (box->style &&
		    css_computed_visibility(box->style) == CSS_VISIBILITY_HIDDEN)
			continue;

		if (box->iframe) {
			float scale = browser_window_get_scale(box->iframe);
			return browser_window_drop_file_at_point(
				box->iframe,
				(x - box_x) * scale,
				(y - box_y) * scale,
				file);
		}

		if (box->object &&
		    content_drop_file_at_point(box->object,
					x - box_x, y - box_y, file) == true)
			return true;

		if (box->gadget) {
			switch (box->gadget->type) {
				case GADGET_FILE:
					file_box = box;
				break;

				case GADGET_TEXTBOX:
				case GADGET_TEXTAREA:
				case GADGET_PASSWORD:
					text_box = box;
					break;

				default:	/* appease compiler */
					break;
			}
		}
	}

	if (!file_box && !text_box)
		/* No box capable of handling drop */
		return false;

	if (file == NULL)
		/* There is a box capable of handling drop here */
		return true;

	/* Handle the drop */
	if (file_box) {
		/* File dropped on file input */
		html__set_file_gadget_filename(c, file_box->gadget, file);

	} else {
		/* File dropped on text input */

		size_t file_len;
		FILE *fp = NULL;
		char *buffer;
		char *utf8_buff;
		nserror ret;
		unsigned int size;
		int bx, by;

		/* Open file */
		fp = fopen(file, "rb");
		if (fp == NULL) {
			/* Couldn't open file, but drop was for us */
			return true;
		}

		/* Get filesize */
		fseek(fp, 0, SEEK_END);
		file_len = ftell(fp);
		fseek(fp, 0, SEEK_SET);

		if ((long)file_len == -1) {
			/* unable to get file length, but drop was for us */
			fclose(fp);
			return true;
		}

		/* Allocate buffer for file data */
		buffer = malloc(file_len + 1);
		if (buffer == NULL) {
			/* No memory, but drop was for us */
			fclose(fp);
			return true;
		}

		/* Stick file into buffer */
		if (file_len != fread(buffer, 1, file_len, fp)) {
			/* Failed, but drop was for us */
			free(buffer);
			fclose(fp);
			return true;
		}

		/* Done with file */
		fclose(fp);

		/* Ensure buffer's string termination */
		buffer[file_len] = '\0';

		/* TODO: Sniff for text? */

		/* Convert to UTF-8 */
		ret = guit->utf8->local_to_utf8(buffer, file_len, &utf8_buff);
		if (ret != NSERROR_OK) {
			/* bad encoding shouldn't happen */
			NSLOG(netsurf, ERROR,
			      "local to utf8 encoding failed (%s)",
			      messages_get_errorcode(ret));
			assert(ret != NSERROR_BAD_ENCODING);
			free(buffer);
			return true;
		}

		/* Done with buffer */
		free(buffer);

		/* Get new length */
		size = strlen(utf8_buff);

		/* Simulate a click over the input box, to place caret */
		box_coords(text_box, &bx, &by);
		textarea_mouse_action(text_box->gadget->data.text.ta,
				BROWSER_MOUSE_PRESS_1, x - bx, y - by);

		/* Paste the file as text */
		textarea_drop_text(text_box->gadget->data.text.ta,
				utf8_buff, size);

		free(utf8_buff);
	}

	return true;
}


/**
 * set debug status.
 *
 * \param c The content to debug
 * \param op The debug operation type
 */
static nserror
html_debug(struct content *c, enum content_debug op)
{
	html_redraw_debug = !html_redraw_debug;

	return NSERROR_OK;
}


/**
 * Dump debug info concerning the html_content
 *
 * \param c The content to debug
 * \param f The file to dump to
 * \param op The debug dump type
 */
static nserror
html_debug_dump(struct content *c, FILE *f, enum content_debug op)
{
	html_content *htmlc = (html_content *)c;
	dom_node *html;
	dom_exception exc; /* returned by libdom functions */
	nserror ret;

	assert(htmlc != NULL);

	if (op == CONTENT_DEBUG_RENDER) {
		assert(htmlc->layout != NULL);
		box_dump(f, htmlc->layout, 0, true);
		ret = NSERROR_OK;
	} else {
		if (htmlc->document == NULL) {
			NSLOG(netsurf, INFO, "No document to dump");
			return NSERROR_DOM;
		}

		exc = dom_document_get_document_element(htmlc->document, (void *) &html);
		if ((exc != DOM_NO_ERR) || (html == NULL)) {
			NSLOG(netsurf, INFO, "Unable to obtain root node");
			return NSERROR_DOM;
		}

		ret = libdom_dump_structure(html, f, 0);

		NSLOG(netsurf, INFO, "DOM structure dump returning %d", ret);

		dom_node_unref(html);
	}

	return ret;
}


#if ALWAYS_DUMP_FRAMESET
/**
 * Print a frameset tree to stderr.
 */

static void
html_dump_frameset(struct content_html_frames *frame, unsigned int depth)
{
	unsigned int i;
	int row, col, index;
	const char *unit[] = {"px", "%", "*"};
	const char *scrolling[] = {"auto", "yes", "no"};

	assert(frame);

	fprintf(stderr, "%p ", frame);

	fprintf(stderr, "(%i %i) ", frame->rows, frame->cols);

	fprintf(stderr, "w%g%s ", frame->width.value, unit[frame->width.unit]);
	fprintf(stderr, "h%g%s ", frame->height.value,unit[frame->height.unit]);
	fprintf(stderr, "(margin w%i h%i) ",
			frame->margin_width, frame->margin_height);

	if (frame->name)
		fprintf(stderr, "'%s' ", frame->name);
	if (frame->url)
		fprintf(stderr, "<%s> ", frame->url);

	if (frame->no_resize)
		fprintf(stderr, "noresize ");
	fprintf(stderr, "(scrolling %s) ", scrolling[frame->scrolling]);
	if (frame->border)
		fprintf(stderr, "border %x ",
				(unsigned int) frame->border_colour);

	fprintf(stderr, "\n");

	if (frame->children) {
		for (row = 0; row != frame->rows; row++) {
			for (col = 0; col != frame->cols; col++) {
				for (i = 0; i != depth; i++)
					fprintf(stderr, "  ");
				fprintf(stderr, "(%i %i): ", row, col);
				index = (row * frame->cols) + col;
				html_dump_frameset(&frame->children[index],
						depth + 1);
			}
		}
	}
}

#endif

/**
 * Retrieve HTML document tree
 *
 * \param h  HTML content to retrieve document tree from
 * \return Pointer to document tree
 */
dom_document *html_get_document(hlcache_handle *h)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	assert(c != NULL);

	return c->document;
}

/**
 * Retrieve box tree
 *
 * \param h  HTML content to retrieve tree from
 * \return Pointer to box tree
 *
 * \todo This API must die, as must all use of the box tree outside of
 *         HTML content handler
 */
struct box *html_get_box_tree(hlcache_handle *h)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	assert(c != NULL);

	return c->layout;
}

/**
 * Retrieve the charset of an HTML document
 *
 * \param c Content to retrieve charset from
 * \param op The content encoding operation to perform.
 * \return Pointer to charset, or NULL
 */
static const char *html_encoding(const struct content *c, enum content_encoding_type op)
{
	html_content *html = (html_content *) c;
	static char enc_token[10] = "Encoding0";

	assert(html != NULL);

	if (op == CONTENT_ENCODING_SOURCE) {
		enc_token[8] = '0' + html->encoding_source;
		return messages_get(enc_token);
	}

	return html->encoding;
}


/**
 * Retrieve framesets used in an HTML document
 *
 * \param h  Content to inspect
 * \return Pointer to framesets, or NULL if none
 */
struct content_html_frames *html_get_frameset(hlcache_handle *h)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	assert(c != NULL);

	return c->frameset;
}

/**
 * Retrieve iframes used in an HTML document
 *
 * \param h  Content to inspect
 * \return Pointer to iframes, or NULL if none
 */
struct content_html_iframe *html_get_iframe(hlcache_handle *h)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	assert(c != NULL);

	return c->iframe;
}

/**
 * Retrieve an HTML content's base URL
 *
 * \param h  Content to retrieve base target from
 * \return Pointer to URL
 */
nsurl *html_get_base_url(hlcache_handle *h)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	assert(c != NULL);

	return c->base_url;
}

/**
 * Retrieve an HTML content's base target
 *
 * \param h  Content to retrieve base target from
 * \return Pointer to target, or NULL if none
 */
const char *html_get_base_target(hlcache_handle *h)
{
	html_content *c = (html_content *) hlcache_handle_get_content(h);

	assert(c != NULL);

	return c->base_target;
}


/**
 * Retrieve layout coordinates of box with given id
 *
 * \param h        HTML document to search
 * \param frag_id  String containing an element id
 * \param x        Updated to global x coord iff id found
 * \param y        Updated to global y coord iff id found
 * \return  true iff id found
 */
bool html_get_id_offset(hlcache_handle *h, lwc_string *frag_id, int *x, int *y)
{
	struct box *pos;
	struct box *layout;

	if (content_get_type(h) != CONTENT_HTML)
		return false;

	layout = html_get_box_tree(h);

	if ((pos = box_find_by_id(layout, frag_id)) != 0) {
		box_coords(pos, x, y);
		return true;
	}
	return false;
}

bool html_exec(struct content *c, const char *src, size_t srclen)
{
	html_content *htmlc = (html_content *)c;
	bool result = false;
	dom_exception err;
	dom_html_body_element *body_node;
	dom_string *dom_src;
	dom_text *text_node;
	dom_node *spare_node;
	dom_html_script_element *script_node;

	if (htmlc->document == NULL) {
		NSLOG(netsurf, DEEPDEBUG, "Unable to exec, no document");
		goto out_no_string;
	}

	err = dom_string_create((const uint8_t *)src, srclen, &dom_src);
	if (err != DOM_NO_ERR) {
		NSLOG(netsurf, DEEPDEBUG, "Unable to exec, could not create string");
		goto out_no_string;
	}

	err = dom_html_document_get_body(htmlc->document, &body_node);
	if (err != DOM_NO_ERR) {
		NSLOG(netsurf, DEEPDEBUG, "Unable to retrieve body element");
		goto out_no_body;
	}

	err = dom_document_create_text_node(htmlc->document, dom_src, &text_node);
	if (err != DOM_NO_ERR) {
		NSLOG(netsurf, DEEPDEBUG, "Unable to exec, could not create text node");
		goto out_no_text_node;
	}

	err = dom_document_create_element(htmlc->document, corestring_dom_SCRIPT, &script_node);
	if (err != DOM_NO_ERR) {
		NSLOG(netsurf, DEEPDEBUG, "Unable to exec, could not create script node");
		goto out_no_script_node;
	}

	err = dom_node_append_child(script_node, text_node, &spare_node);
	if (err != DOM_NO_ERR) {
		NSLOG(netsurf, DEEPDEBUG, "Unable to exec, could not insert code node into script node");
		goto out_unparented;
	}
	dom_node_unref(spare_node); /* We do not need the spare ref at all */

	err = dom_node_append_child(body_node, script_node, &spare_node);
	if (err != DOM_NO_ERR) {
		NSLOG(netsurf, DEEPDEBUG, "Unable to exec, could not insert script node into document body");
		goto out_unparented;
	}
	dom_node_unref(spare_node); /* Again no need for the spare ref */

	/* We successfully inserted the node into the DOM */

	result = true;

	/* Now we unwind, starting by removing the script from wherever it
	 * ended up parented
	 */

	err = dom_node_get_parent_node(script_node, &spare_node);
	if (err == DOM_NO_ERR && spare_node != NULL) {
		dom_node *second_spare;
		err = dom_node_remove_child(spare_node, script_node, &second_spare);
		if (err == DOM_NO_ERR) {
			dom_node_unref(second_spare);
		}
		dom_node_unref(spare_node);
	}

out_unparented:
	dom_node_unref(script_node);
out_no_script_node:
	dom_node_unref(text_node);
out_no_text_node:
	dom_node_unref(body_node);
out_no_body:
	dom_string_unref(dom_src);
out_no_string:
	return result;
}

/* See \ref content_saw_insecure_objects */
static bool
html_saw_insecure_objects(struct content *c)
{
	html_content *htmlc = (html_content *)c;
	struct content_html_object *obj = htmlc->object_list;

	/* Check through the object list */
	while (obj != NULL) {
		if (obj->content != NULL) {
			if (content_saw_insecure_objects(obj->content))
				return true;
		}
		obj = obj->next;
	}

	/* Now check the script list */
	if (html_saw_insecure_scripts(htmlc)) {
		return true;
	}

	/* Now check stylesheets */
	if (html_css_saw_insecure_stylesheets(htmlc)) {
		return true;
	}

	return false;
}

/**
 * Compute the type of a content
 *
 * \return CONTENT_HTML
 */
static content_type html_content_type(void)
{
	return CONTENT_HTML;
}


static void html_fini(void)
{
	html_css_fini();
}

/**
 * Finds all occurrences of a given string in an html box
 *
 * \param pattern   the string pattern to search for
 * \param p_len     pattern length
 * \param cur       pointer to the current box
 * \param case_sens whether to perform a case sensitive search
 * \param context   The search context to add the entry to.
 * \return true on success, false on memory allocation failure
 */
static nserror
find_occurrences_html_box(const char *pattern,
			  int p_len,
			  struct box *cur,
			  bool case_sens,
			  struct textsearch_context *context)
{
	struct box *a;
	nserror res = NSERROR_OK;

	/* ignore this box, if there's no visible text */
	if (!cur->object && cur->text) {
		const char *text = cur->text;
		unsigned length = cur->length;

		while (length > 0) {
			unsigned match_length;
			unsigned match_offset;
			const char *new_text;
			const char *pos;

			pos = content_textsearch_find_pattern(text,
					   length,
					   pattern,
					   p_len,
					   case_sens,
					   &match_length);
			if (!pos)
				break;

			/* found string in box => add to list */
			match_offset = pos - cur->text;

			res = content_textsearch_add_match(context,
					cur->byte_offset + match_offset,
					cur->byte_offset + match_offset + match_length,
					cur,
					cur);
			if (res != NSERROR_OK) {
				return res;
			}

			new_text = pos + match_length;
			length -= (new_text - text);
			text = new_text;
		}
	}

	/* and recurse */
	for (a = cur->children; a; a = a->next) {
		res = find_occurrences_html_box(pattern,
						p_len,
						a,
						case_sens,
						context);
		if (res != NSERROR_OK) {
			return res;
		}
	}

	return res;
}

/**
 * Finds all occurrences of a given string in the html box tree
 *
 * \param pattern   the string pattern to search for
 * \param p_len     pattern length
 * \param c The content to search
 * \param csens whether to perform a case sensitive search
 * \param context   The search context to add the entry to.
 * \return true on success, false on memory allocation failure
 */
#ifdef __webos__
#define FIND_MAX 1000	/* matches kept */

/* a run of text as it reads on the page: words are boxes of their own where
 * the line wraps or the style changes */
struct find_run {
	char *text;
	size_t len, cap;
	struct find_seg { size_t at; struct box *box; } *segs;
	size_t nsegs, segcap;
	const char *pattern;
	int p_len;
	bool case_sens;
	int found;
	struct textsearch_context *context;
};

static bool find_append(struct find_run *f, struct box *box)
{
	size_t need = f->len + box->length + 1;

	if (need > f->cap) {
		char *t = realloc(f->text, need * 2);
		if (t == NULL)
			return false;
		f->text = t;
		f->cap = need * 2;
	}
	if (f->nsegs == f->segcap) {
		size_t n = f->segcap ? f->segcap * 2 : 64;
		struct find_seg *s = realloc(f->segs, n * sizeof *s);
		if (s == NULL)
			return false;
		f->segs = s;
		f->segcap = n;
	}
	f->segs[f->nsegs].at = f->len;
	f->segs[f->nsegs++].box = box;
	memcpy(f->text + f->len, box->text, box->length);
	f->len += box->length;
	if (box->space != 0)
		f->text[f->len++] = ' ';
	return true;
}

/* the search in the text gathered so far */
static nserror find_flush(struct find_run *f)
{
	size_t i, seg = 0, last;
	int k;
	nserror res = NSERROR_OK;

	for (i = 0; i + f->p_len <= f->len && f->found < FIND_MAX; ) {
		for (k = 0; k < f->p_len; k++) {
			char a = f->text[i + k], b = f->pattern[k];
			if (a != b && (f->case_sens ||
			    ascii_to_upper(a) != ascii_to_upper(b)))
				break;
		}
		if (k < f->p_len) {
			i++;
			continue;
		}
		while (seg + 1 < f->nsegs && f->segs[seg + 1].at <= i)
			seg++;
		last = seg;
		while (last + 1 < f->nsegs &&
				f->segs[last + 1].at < i + f->p_len)
			last++;
		res = content_textsearch_add_match(f->context,
				f->segs[seg].box->byte_offset +
					(i - f->segs[seg].at),
				f->segs[last].box->byte_offset +
					(i + f->p_len - f->segs[last].at),
				f->segs[seg].box, f->segs[last].box);
		if (res != NSERROR_OK)
			break;
		f->found++;
		i += f->p_len;
	}
	f->len = 0;
	f->nsegs = 0;
	return res;
}

static nserror find_walk(struct find_run *f, struct box *box)
{
	struct box *b;
	nserror res = NSERROR_OK;
	bool in_line = box->type == BOX_INLINE || box->type == BOX_INLINE_END ||
			box->type == BOX_TEXT;

	if (!in_line)
		res = find_flush(f);
	if (res == NSERROR_OK && box->text != NULL && box->length > 0 &&
	    box->object == NULL && box->gadget == NULL &&
	    (box->style == NULL || css_computed_visibility(box->style) ==
			CSS_VISIBILITY_VISIBLE) && !find_append(f, box))
		res = NSERROR_NOMEM;
	for (b = box->children; b != NULL && res == NSERROR_OK; b = b->next)
		res = find_walk(f, b);
	if (res == NSERROR_OK && !in_line)
		res = find_flush(f);
	return res;
}
#endif

static nserror
html_textsearch_find(struct content *c,
		     struct textsearch_context *context,
		     const char *pattern,
		     int p_len,
		     bool csens)
{
	html_content *html = (html_content *)c;

	if (html->layout == NULL) {
		return NSERROR_INVALID;
	}

#ifdef __webos__
	{
		struct find_run f = {
			.pattern = pattern,
			.p_len = p_len,
			.case_sens = csens,
			.context = context
		};
		unsigned end;
		nserror res;

		/* where each box's text is in the page's */
		html_textselection_get_end(c, &end);
		res = find_walk(&f, html->layout);
		free(f.text);
		free(f.segs);
		return res;
	}
#endif
	return find_occurrences_html_box(pattern,
					 p_len,
					 html->layout,
					 csens,
					 context);
}


static nserror
html_textsearch_bounds(struct content *c,
		       unsigned start_idx,
		       unsigned end_idx,
		       struct box *start_box,
		       struct box *end_box,
		       struct rect *bounds)
{
	/* get box position and jump to it */
	box_coords(start_box, &bounds->x0, &bounds->y0);
	/* \todo: move x0 in by correct idx */
	box_coords(end_box, &bounds->x1, &bounds->y1);
	/* \todo: move x1 in by correct idx */
	bounds->x1 += end_box->width;
	bounds->y1 += end_box->height;

	return NSERROR_OK;
}


/**
 * HTML content handler function table
 */
static const content_handler html_content_handler = {
	.fini = html_fini,
	.create = html_create,
	.process_data = html_process_data,
	.data_complete = html_convert,
	.reformat = html_reformat,
	.destroy = html_destroy,
	.stop = html_stop,
	.mouse_track = html_mouse_track,
	.mouse_action = html_mouse_action,
	.keypress = html_keypress,
	.redraw = html_redraw,
	.open = html_open,
	.close = html_close,
	.get_selection = html_get_selection,
	.clear_selection = html_clear_selection,
	.get_contextual_content = html_get_contextual_content,
	.scroll_at_point = html_scroll_at_point,
	.drop_file_at_point = html_drop_file_at_point,
	.debug_dump = html_debug_dump,
	.debug = html_debug,
	.clone = html_clone,
	.get_encoding = html_encoding,
	.type = html_content_type,
	.exec = html_exec,
	.saw_insecure_objects = html_saw_insecure_objects,
	.textsearch_find = html_textsearch_find,
	.textsearch_bounds = html_textsearch_bounds,
	.textselection_redraw = html_textselection_redraw,
	.textselection_copy = html_textselection_copy,
	.textselection_get_end = html_textselection_get_end,
	.no_share = true,
};


/* exported function documented in html/html.h */
nserror html_init(void)
{
	uint32_t i;
	nserror error;

	error = html_css_init();
	if (error != NSERROR_OK)
		goto error;

	for (i = 0; i < NOF_ELEMENTS(html_types); i++) {
		error = content_factory_register_handler(html_types[i],
				&html_content_handler);
		if (error != NSERROR_OK)
			goto error;
	}

	return NSERROR_OK;

error:
	html_fini();

	return error;
}
