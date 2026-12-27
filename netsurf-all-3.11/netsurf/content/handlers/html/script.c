/*
 * Copyright 2012 Vincent Sanders <vince@netsurf-browser.org>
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
 * implementation of content handling for text/html scripts.
 */

#include <assert.h>
#include <ctype.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>

#include "utils/config.h"
#include "utils/corestrings.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "netsurf/content.h"
#include "javascript/js.h"
#include "content/content_protected.h"
#include "content/content_factory.h"
#include "content/fetch.h"
#include "content/hlcache.h"

#include "html/html.h"
#include "html/private.h"
#include "html/shadow.h"
#include <nsutils/time.h>
#include "desktop/gui_internal.h"
#include "netsurf/misc.h"

typedef bool (script_handler_t)(struct jsthread *jsthread, const uint8_t *data, size_t size, const char *name);


/* exported interface documented in private.h */
struct dom_string *html_script_ordered_key(void)
{
	static dom_string *key;

	if (key == NULL)
		dom_string_create((const uint8_t *) "__ns_key_ordered", 16,
				&key);
	return key;
}

static script_handler_t *select_script_handler(content_type ctype)
{
	if (ctype == CONTENT_JS) {
		return js_exec;
	}
	return NULL;
}


/* script element load/error events: queued and fired from the scheduler,
 * as a handler may remove the element or start more scripts */
static void script_evt_fire(void *p)
{
	html_content *c = p;
	uintptr_t *e = c->script_evts;
	unsigned int i, n = c->script_evt_count;

#ifdef __webos__
	if (c->webos_paused) {
		guit->misc->schedule(HTML_PAUSED_MS, script_evt_fire, c);
		return;
	}
#endif
	c->script_evts = NULL;
	c->script_evt_count = 0;
	for (i = 0; i < n; i++) {
		dom_node *node = (dom_node *)(e[i] & ~(uintptr_t)1);
		if (c->jsthread != NULL)
			fire_generic_dom_event((e[i] & 1) ?
					corestring_dom_error :
					corestring_dom_load,
					node, false, false);
		dom_node_unref(node);
	}
	free(e);
}

static void script_evt_queue(html_content *c, struct html_script *s, bool err)
{
	uintptr_t *e;

	if (s->node == NULL || c->jsthread == NULL)
		return;
	e = realloc(c->script_evts, (c->script_evt_count + 1) * sizeof(*e));
	if (e == NULL)
		return;
	c->script_evts = e;
	/* the queue takes the script's reference: one event per script */
	e[c->script_evt_count++] = (uintptr_t)s->node | (err ? 1 : 0);
	s->node = NULL;
	guit->misc->schedule(0, script_evt_fire, c);
}

/* exported interface documented in private.h */
void html_node_evt_queue(html_content *c, struct dom_node *node, bool err)
{
	uintptr_t *e;

	if (node == NULL || c->jsthread == NULL)
		return;
	e = realloc(c->script_evts, (c->script_evt_count + 1) * sizeof(*e));
	if (e == NULL)
		return;
	c->script_evts = e;
	e[c->script_evt_count++] = (uintptr_t)dom_node_ref(node) | (err ? 1 : 0);
	guit->misc->schedule(0, script_evt_fire, c);
}

/* a script fetch that failed: content_get_status() reports ERROR also for
 * a fetch still queued (no content yet), which is only waiting */
static bool script_fetch_failed(struct hlcache_handle *h)
{
	return hlcache_handle_get_content(h) != NULL &&
			content_get_status(h) == CONTENT_STATUS_ERROR;
}

static bool script_defer_pending(html_content *c)
{
	unsigned int i;
	for (i = 0; i != c->scripts_count; i++) {
		struct html_script *s = &c->scripts[i];
		if (s->type == HTML_SCRIPT_INLINE && s->module &&
		    !s->already_started)
			return true;
		if (s->type == HTML_SCRIPT_DEFER && !s->already_started &&
		    s->data.handle != NULL &&
		    !script_fetch_failed(s->data.handle))
			return true;
	}
	return false;
}

/* deferred scripts that have arrived, in order; DOMContentLoaded once
 * they all ran */
void html_webos_run_deferred(html_content *c)
{
	if (!c->webos_dcl_pending || !c->webos_post_paint_started)
		return;
	if (c->webos_paused) {
		c->webos_paused_scripts = true;
		return;
	}
	if (c->jsthread != NULL)
		html_script_exec(c, true);
	if (c->jsthread != NULL && script_defer_pending(c))
		return;
	c->webos_dcl_pending = false;
	if (c->jsthread != NULL)
		js_fire_event(c->jsthread, "DOMContentLoaded", c->document,
				NULL);
	html_check_done(c);
}

static void script_post_paint(void *p)
{
	html_content *c = p;
	c->webos_post_paint_started = true;
	html_webos_run_deferred(c);
}

void html_webos_schedule_post_paint(html_content *c, int ms)
{
	if (!c->webos_dcl_pending || c->webos_post_paint_started)
		return;
	guit->misc->schedule(ms, script_post_paint, c);
}

/* exported internal interface documented in html/html_internal.h */
nserror html_script_exec(html_content *c, bool allow_defer)
{
	unsigned int i;
	struct html_script *s;
	script_handler_t *script_handler;
	bool have_run_something = false;
	bool defer_blocked = false;	/* deferred scripts run in order */
	bool order_blocked = false;	/* and those with async = false */

	if (c->jsthread == NULL) {
		return NSERROR_BAD_PARAMETER;
	}
#ifdef __webos__
	if (c->webos_closed)
		return NSERROR_OK;	/* the page is gone */
	if (c->webos_paused) {
		c->webos_paused_scripts = true;
		return NSERROR_OK;
	}
#endif

	for (i = 0, s = c->scripts; i != c->scripts_count; i++, s++) {
		if (s->already_started) {
			continue;
		}
#ifdef __webos__
		if (s->type == HTML_SCRIPT_INLINE && s->module) {
			char name[300];
			if (!allow_defer || defer_blocked)
				continue;
			snprintf(name, sizeof name, "%s#inline-module-%u",
				 nsurl_access(content_get_url(&c->base)), i);
			s->already_started = true;
			if (s->data.string != NULL)
				js_exec_module(c->jsthread,
					(const uint8_t *)dom_string_data(s->data.string),
					dom_string_byte_length(s->data.string), name);
			have_run_something = true;
			s = &(c->scripts[i]);
			continue;
		}
#endif

		if ((s->type == HTML_SCRIPT_ASYNC) ||
		    (allow_defer && (s->type == HTML_SCRIPT_DEFER))) {
			if (s->type == HTML_SCRIPT_DEFER && defer_blocked)
				continue;
			/* ensure script content is present */
			if (s->data.handle == NULL)
				continue;
			if (s->ordered) {
				/* (a failed one holds up nothing) */
				if (order_blocked)
					continue;
				if (hlcache_handle_get_content(s->data.handle)
						== NULL ||
				    (content_get_status(s->data.handle) !=
						CONTENT_STATUS_DONE &&
				     content_get_status(s->data.handle) !=
						CONTENT_STATUS_ERROR)) {
					order_blocked = true;
					continue;
				}
			}

			/* not fetched yet (queued): later deferred scripts
			 * wait for it */
			if (hlcache_handle_get_content(s->data.handle) ==
					NULL) {
				if (s->type == HTML_SCRIPT_DEFER)
					defer_blocked = true;
				continue;
			}

			/* ensure script content fetch status is not an error */
			if (content_get_status(s->data.handle) ==
					CONTENT_STATUS_ERROR)
				continue;

			/* ensure script handler for content type */
			script_handler = select_script_handler(
					content_get_type(s->data.handle));
			if (script_handler == NULL)
				continue; /* unsupported type */

			if (content_get_status(s->data.handle) ==
					CONTENT_STATUS_DONE) {
				/* external script is now available */
				const uint8_t *data;
				size_t size;
				data = content_get_source_data(
						s->data.handle, &size );
#ifdef __webos__
				if (s->module)
					js_exec_module(c->jsthread, data, size,
						       nsurl_access(hlcache_handle_get_url(s->data.handle)));
				else
#endif
				{
				js_set_current_script(c->jsthread, s->node);
				html_shadow_templates(c);
				script_handler(c->jsthread, data, size,
					       nsurl_access(hlcache_handle_get_url(s->data.handle)));
				js_set_current_script(c->jsthread, NULL);
				}
				have_run_something = true;
				/* We have to re-acquire this here since the
				 * c->scripts array may have been reallocated
				 * as a result of executing this script.
				 */
				s = &(c->scripts[i]);

				s->already_started = true;
				script_evt_queue(c, s, false);

			} else if (s->type == HTML_SCRIPT_DEFER) {
				/* still downloading: later ones wait for it */
				defer_blocked = true;
			}
		}
	}

	if (have_run_something) {
		return html_proceed_to_done(c);
	}

	return NSERROR_OK;
}

/* create new html script entry */
static struct html_script *
html_process_new_script(html_content *c,
			dom_string *mimetype,
			enum html_script_type type)
{
	struct html_script *nscript;
	/* add space for new script entry */
	nscript = realloc(c->scripts,
			  sizeof(struct html_script) * (c->scripts_count + 1));
	if (nscript == NULL) {
		return NULL;
	}

	c->scripts = nscript;

	/* increment script entry count */
	nscript = &c->scripts[c->scripts_count];
	c->scripts_count++;

	nscript->already_started = false;
	nscript->node = NULL;
	/* a failed retrieve leaves the handle untouched */
	nscript->data.handle = NULL;
	nscript->parser_inserted = false;
	nscript->force_async = true;
	nscript->ready_exec = false;
	nscript->async = false;
	nscript->defer = false;
	nscript->module = false;
	nscript->ordered = false;

	nscript->type = type;

	nscript->mimetype = dom_string_ref(mimetype); /* reference mimetype */

	return nscript;
}

/**
 * Callback for asyncronous scripts
 */
static nserror
convert_script_async_cb(hlcache_handle *script,
			  const hlcache_event *event,
			  void *pw)
{
	html_content *parent = pw;
	unsigned int i;
	struct html_script *s;

	/* Find script */
	for (i = 0, s = parent->scripts; i != parent->scripts_count; i++, s++) {
		if (s->type == HTML_SCRIPT_ASYNC && s->data.handle == script)
			break;
	}

	assert(i != parent->scripts_count);

	switch (event->type) {
	case CONTENT_MSG_LOADING:
		break;

	case CONTENT_MSG_READY:
		break;

	case CONTENT_MSG_DONE:
		NSLOG(netsurf, INFO, "script %d done '%s'", i,
		      nsurl_access(hlcache_handle_get_url(script)));
		parent->base.active--;
		if (parent->webos_script_fetches > 0)
			parent->webos_script_fetches--;
		NSLOG(netsurf, INFO, "%d fetches active", parent->base.active);

		break;

	case CONTENT_MSG_ERROR:
		fprintf(stderr, "script %.150s failed: %s\n",
		      nsurl_access(hlcache_handle_get_url(script)),
		      event->data.errordata.errormsg);

		hlcache_handle_release(script);
		s->data.handle = NULL;
		script_evt_queue(parent, s, true);
		parent->base.active--;
		if (parent->webos_script_fetches > 0)
			parent->webos_script_fetches--;
		NSLOG(netsurf, INFO, "%d fetches active", parent->base.active);

		break;

	default:
		break;
	}

	/* if there are no active fetches remaining begin post parse
	 * conversion
	 */
	if (!parent->conversion_begun && html_can_begin_conversion(parent)) {
		html_begin_conversion(parent);
	}

	/* if we have already started converting though, then we can handle the
	 * scripts as they come in.
	 */
	else if (parent->conversion_begun) {
		nserror res = html_script_exec(parent, false);
		html_check_done(parent);
		return res;
	}

	return NSERROR_OK;
}

/**
 * Callback for defer scripts
 */
static nserror
convert_script_defer_cb(hlcache_handle *script,
			  const hlcache_event *event,
			  void *pw)
{
	html_content *parent = pw;
	unsigned int i;
	struct html_script *s;

	/* Find script */
	for (i = 0, s = parent->scripts; i != parent->scripts_count; i++, s++) {
		if (s->type == HTML_SCRIPT_DEFER && s->data.handle == script)
			break;
	}

	assert(i != parent->scripts_count);

	switch (event->type) {

	case CONTENT_MSG_DONE:
		NSLOG(netsurf, INFO, "script %d done '%s'", i,
		      nsurl_access(hlcache_handle_get_url(script)));
		parent->base.active--;
		if (parent->webos_script_fetches > 0)
			parent->webos_script_fetches--;
		NSLOG(netsurf, INFO, "%d fetches active", parent->base.active);

		break;

	case CONTENT_MSG_ERROR:
		fprintf(stderr, "script %.150s failed: %s\n",
		      nsurl_access(hlcache_handle_get_url(script)),
		      event->data.errordata.errormsg);

		hlcache_handle_release(script);
		s->data.handle = NULL;
		script_evt_queue(parent, s, true);
		parent->base.active--;
		if (parent->webos_script_fetches > 0)
			parent->webos_script_fetches--;
		NSLOG(netsurf, INFO, "%d fetches active", parent->base.active);

		break;

	default:
		break;
	}

	/* if there are no active fetches remaining begin post parse
	 * conversion
	 */
	if (!parent->conversion_begun && html_can_begin_conversion(parent)) {
		html_begin_conversion(parent);
	} else if (parent->conversion_begun) {
		html_webos_run_deferred(parent);
	}
	html_check_done(parent);

	return NSERROR_OK;
}

/**
 * Callback for syncronous scripts
 */
static nserror
convert_script_sync_cb(hlcache_handle *script,
			  const hlcache_event *event,
			  void *pw)
{
	html_content *parent = pw;
	unsigned int i;
	struct html_script *s;
	script_handler_t *script_handler;
	dom_hubbub_error err;
	unsigned int active_sync_scripts = 0;

	/* Count sync scripts which have yet to complete (other than us) */
	for (i = 0, s = parent->scripts; i != parent->scripts_count; i++, s++) {
		if (s->type == HTML_SCRIPT_SYNC &&
		    s->data.handle != script && s->already_started == false) {
			active_sync_scripts++;
		}
	}

	/* Find script */
	for (i = 0, s = parent->scripts; i != parent->scripts_count; i++, s++) {
		if (s->type == HTML_SCRIPT_SYNC && s->data.handle == script)
			break;
	}

	assert(i != parent->scripts_count);

	switch (event->type) {
	case CONTENT_MSG_DONE:
		NSLOG(netsurf, INFO, "script %d done '%s'", i,
		      nsurl_access(hlcache_handle_get_url(script)));
		parent->base.active--;
		NSLOG(netsurf, INFO, "%d fetches active", parent->base.active);

		s->already_started = true;

		/* attempt to execute script */
		script_handler = select_script_handler(content_get_type(s->data.handle));
		if (script_handler != NULL && parent->jsthread != NULL) {
			/* script has a handler */
			const uint8_t *data;
			size_t size;
			data = content_get_source_data(s->data.handle, &size );
			js_set_current_script(parent->jsthread, s->node);
			html_shadow_templates(parent);
			script_handler(parent->jsthread, data, size,
				       nsurl_access(hlcache_handle_get_url(s->data.handle)));
			s = &parent->scripts[i];
			js_set_current_script(parent->jsthread, NULL);
		}
		script_evt_queue(parent, s, false);

		/* continue parse */
		if (parent->parser != NULL && active_sync_scripts == 0) {
			err = dom_hubbub_parser_pause(parent->parser, false);
			if (err != DOM_HUBBUB_OK) {
				NSLOG(netsurf, INFO, "unpause returned 0x%x", err);
			}
		}

		break;

	case CONTENT_MSG_ERROR:
		fprintf(stderr, "script %.150s failed: %s\n",
		      nsurl_access(hlcache_handle_get_url(script)),
		      event->data.errordata.errormsg);

		hlcache_handle_release(script);
		s->data.handle = NULL;
		script_evt_queue(parent, s, true);
		parent->base.active--;

		NSLOG(netsurf, INFO, "%d fetches active", parent->base.active);

		s->already_started = true;

		/* continue parse */
		if (parent->parser != NULL && active_sync_scripts == 0) {
			err = dom_hubbub_parser_pause(parent->parser, false);
			if (err != DOM_HUBBUB_OK) {
				NSLOG(netsurf, INFO, "unpause returned 0x%x", err);
			}
		}

		break;

	default:
		break;
	}

	/* if there are no active fetches remaining begin post parse
	 * conversion
	 */
	if (!parent->conversion_begun && html_can_begin_conversion(parent)) {
		html_begin_conversion(parent);
	}
	html_check_done(parent);

	return NSERROR_OK;
}

/**
 * process a script with a src tag
 */
#ifdef __webos__
static dom_string *corestring_dom_nomodule_webos(void)
{
	static dom_string *s = NULL;
	if (s == NULL)
		dom_string_create((const uint8_t *)"nomodule", 8, &s);
	return s;
}

/** is this <script> a module script (type="module")? */
static bool script_is_module(dom_node *node)
{
	dom_string *t = NULL;
	bool r = false;
	if (dom_element_get_attribute(node, corestring_dom_type, &t) ==
	    DOM_NO_ERR && t != NULL) {
		r = dom_string_byte_length(t) == 6 &&
			strncasecmp(dom_string_data(t), "module", 6) == 0;
		dom_string_unref(t);
	}
	return r;
}
#endif

static dom_hubbub_error
exec_src_script(html_content *c,
		dom_node *node,
		dom_string *mimetype,
		dom_string *src)
{
	nserror ns_error;
	nsurl *joined;
	hlcache_child_context child;
	struct html_script *nscript;
	bool async;
	bool defer;
	void *ordered = NULL;
	enum html_script_type script_type;
	hlcache_handle_callback script_cb;
	dom_hubbub_error ret = DOM_HUBBUB_OK;
	dom_exception exc; /* returned by libdom functions */

	/* src url */
	ns_error = nsurl_join(c->base_url, dom_string_data(src), &joined);
	if (ns_error != NSERROR_OK) {
		content_broadcast_error(&c->base, NSERROR_NOMEM, NULL);
		return DOM_HUBBUB_NOMEM;
	}

	NSLOG(netsurf, INFO, "script %i '%s'", c->scripts_count,
	      nsurl_access(joined));

	/* there are three ways to process the script tag at this point:
	 *
	 * Syncronously  pause the parent parse and continue after
	 *                 the script has downloaded and executed. (default)
	 * Async         Start the script downloading and execute it when it
	 *                 becomes available.
	 * Defered       Start the script downloading and execute it when
	 *                 the page has completed parsing, may be set along
	 *                 with async where it is ignored.
	 */

	/* we interpret the presence of the async and defer attribute
	 * as true and ignore its value, technically only the empty
	 * value or the attribute name itself are valid. However
	 * various browsers interpret this in various ways the most
	 * compatible approach is to be liberal and accept any
	 * value. Note setting the values to "false" still makes them true!
	 */
	exc = dom_element_has_attribute(node, corestring_dom_async, &async);
	if (exc != DOM_NO_ERR) {
		return DOM_HUBBUB_OK; /* dom error */
	}

	/* a script made by another with async = false: "in order as soon as
	 * possible" (HTML standard, prepare the script element) */
	if (!async && html_script_ordered_key() != NULL)
		dom_node_get_user_data(node, html_script_ordered_key(),
				&ordered);

	if (c->parse_completed || ordered != NULL) {
		/* After parse completed, all scripts are essentially async */
		async = true;
		defer = false;
	}

	if (async) {
		/* asyncronous script */
		script_type = HTML_SCRIPT_ASYNC;
		script_cb = convert_script_async_cb;

	} else {
		exc = dom_element_has_attribute(node,
						corestring_dom_defer, &defer);
		if (exc != DOM_NO_ERR) {
			return DOM_HUBBUB_OK; /* dom error */
		}

#ifdef __webos__
		/* module scripts are deferred unless async */
		if (!defer && script_is_module(node))
			defer = true;
#endif
		if (defer) {
			/* defered script */
			script_type = HTML_SCRIPT_DEFER;
			script_cb = convert_script_defer_cb;
		} else {
			/* syncronous script */
			script_type = HTML_SCRIPT_SYNC;
			script_cb = convert_script_sync_cb;
		}
	}

	nscript = html_process_new_script(c, mimetype, script_type);
	if (nscript == NULL) {
		nsurl_unref(joined);
		content_broadcast_error(&c->base, NSERROR_NOMEM, NULL);
		return DOM_HUBBUB_NOMEM;
	}
#ifdef __webos__
	nscript->module = script_is_module(node);
#endif
	nscript->ordered = ordered != NULL;
	nscript->node = dom_node_ref(node);

	/* set up child fetch encoding and quirks */
	child.charset = c->encoding;
	child.quirks = c->base.quirks;

	ns_error = hlcache_handle_retrieve(joined,
					   0,
					   content_get_url(&c->base),
					   NULL,
					   script_cb,
					   c,
					   &child,
					   CONTENT_SCRIPT,
					   &nscript->data.handle);


	nsurl_unref(joined);

	if (ns_error != NSERROR_OK) {
		/* @todo Deal with fetch error better. currently assume
		 * fetch never became active
		 */
		/* mark duff script fetch as already started */
		nscript->already_started = true;
		script_evt_queue(c, nscript, true);
		NSLOG(netsurf, INFO, "Fetch failed with error %d", ns_error);
	} else {
		/* update base content active fetch count */
		c->base.active++;
		if (script_type != HTML_SCRIPT_SYNC)
			c->webos_script_fetches++;
		NSLOG(netsurf, INFO, "%d fetches active", c->base.active);

		switch (script_type) {
		case HTML_SCRIPT_SYNC:
			ret =  DOM_HUBBUB_HUBBUB_ERR | HUBBUB_PAUSED;

		case HTML_SCRIPT_ASYNC:
			break;

		case HTML_SCRIPT_DEFER:
			break;

		default:
			assert(0);
		}
	}

	return ret;
}

static dom_hubbub_error
exec_inline_script(html_content *c, dom_node *node, dom_string *mimetype)
{
	dom_string *script;
	dom_exception exc; /* returned by libdom functions */
	struct lwc_string_s *lwcmimetype;
	script_handler_t *script_handler;
	struct html_script *nscript;

	/* does not appear to be a src so script is inline content */
	exc = dom_node_get_text_content(node, &script);
	if ((exc != DOM_NO_ERR) || (script == NULL)) {
		return DOM_HUBBUB_OK; /* no contents, skip */
	}

	nscript = html_process_new_script(c, mimetype, HTML_SCRIPT_INLINE);
	if (nscript == NULL) {
		dom_string_unref(script);

		content_broadcast_error(&c->base, NSERROR_NOMEM, NULL);
		return DOM_HUBBUB_NOMEM;

	}

	nscript->data.string = script;
	nscript->already_started = true;

	/* ensure script handler for content type */
	exc = dom_string_intern(mimetype, &lwcmimetype);
	if (exc != DOM_NO_ERR) {
		return DOM_HUBBUB_DOM;
	}

	script_handler = select_script_handler(content_factory_type_from_mime_type(lwcmimetype));
	lwc_string_unref(lwcmimetype);

#ifdef __webos__
	if (script_handler != NULL && script_is_module(node) &&
	    !c->conversion_begun) {
		bool async = false;
		dom_element_has_attribute(node, corestring_dom_async, &async);
		if (!async) {
			/* an inline module is deferred like an external
			 * one: it runs in document order with them, after
			 * the parse (it may use what they define) */
			nscript->module = true;
			nscript->already_started = false;
			return DOM_HUBBUB_OK;
		}
	}
	if (script_handler != NULL && script_is_module(node)) {
		char name[300];
		snprintf(name, sizeof name, "%s#inline-module-%u",
			 nsurl_access(content_get_url(&c->base)),
			 (unsigned)c->scripts_count);
		js_exec_module(c->jsthread,
			       (const uint8_t *)dom_string_data(script),
			       dom_string_byte_length(script), name);
		return DOM_HUBBUB_OK;
	}
#endif
	if (script_handler != NULL) {
		/* an inline script's source is its document (error stacks
		 * name the page's URL, as in browsers); the leading \001
		 * tells js_exec that it is inline */
		char iname[1024];
		const char *pu = nsurl_access(content_get_url(&c->base));
		size_t pl = strcspn(pu, "#");
		snprintf(iname, sizeof iname, "\001%.*s",
			 (int)(pl < sizeof iname - 2 ? pl : sizeof iname - 2), pu);
		js_set_current_script(c->jsthread, node);
		html_shadow_templates(c);
		script_handler(c->jsthread,
			       (const uint8_t *)dom_string_data(script),
			       dom_string_byte_length(script),
			       iname);
		js_set_current_script(c->jsthread, NULL);
	}
	return DOM_HUBBUB_OK;
}


/**
 * process script node parser callback
 *
 *
 */
dom_hubbub_error
html_process_script(void *ctx, dom_node *node)
{
	html_content *c = (html_content *)ctx;
	dom_exception exc; /* returned by libdom functions */
	dom_string *src, *mimetype;
	dom_hubbub_error err = DOM_HUBBUB_OK;

	/* ensure javascript context is available */
	/* We should only ever be here if scripting was enabled for this
	 * content so it's correct to make a javascript context if there
	 * isn't one already. */
	if (c->jsthread == NULL) {
		union content_msg_data msg_data;

		msg_data.jsthread = &c->jsthread;
		content_broadcast(&c->base, CONTENT_MSG_GETTHREAD, &msg_data);
		NSLOG(netsurf, INFO, "javascript context %p ", c->jsthread);
		if (c->jsthread == NULL) {
			/* no context and it could not be created, abort */
			return DOM_HUBBUB_OK;
		}
	}

	NSLOG(netsurf, INFO, "content %p parser %p node %p", c, c->parser,
	      node);

#ifdef __webos__
	/* we run module scripts, so skip their legacy fallbacks */
	{
		bool nomodule = false;
		if (dom_element_has_attribute(node, corestring_dom_nomodule_webos(),
					      &nomodule) == DOM_NO_ERR && nomodule)
			return DOM_HUBBUB_OK;
	}
	if (script_is_module(node)) {
		mimetype = dom_string_ref(corestring_dom_text_javascript);
	} else
#endif
	{
	exc = dom_element_get_attribute(node, corestring_dom_type, &mimetype);
	if (exc != DOM_NO_ERR || mimetype == NULL) {
		mimetype = dom_string_ref(corestring_dom_text_javascript);
	}
	}

	exc = dom_element_get_attribute(node, corestring_dom_src, &src);
	if (exc != DOM_NO_ERR || src == NULL) {
		err = exec_inline_script(c, node, mimetype);
	} else {
		err = exec_src_script(c, node, mimetype, src);
		dom_string_unref(src);
	}

	dom_string_unref(mimetype);

	return err;
}

/* exported internal interface documented in html/html_internal.h */
bool html_saw_insecure_scripts(html_content *htmlc)
{
	struct html_script *s;
	unsigned int i;

	for (i = 0, s = htmlc->scripts; i != htmlc->scripts_count; i++, s++) {
		if (s->type == HTML_SCRIPT_INLINE) {
			/* Inline scripts are no less secure than their
			 * containing HTML content
			 */
			continue;
		}
		if (s->data.handle == NULL) {
			/* We've not begun loading this? */
			continue;
		}
		if (content_saw_insecure_objects(s->data.handle)) {
			return true;
		}
	}

	return false;
}

/* exported internal interface documented in html/html_internal.h */
nserror html_script_free(html_content *html)
{
	unsigned int i;

	guit->misc->schedule(-1, script_evt_fire, html);
	guit->misc->schedule(-1, script_post_paint, html);
	for (i = 0; i < html->script_evt_count; i++)
		dom_node_unref((dom_node *)(html->script_evts[i] &
				~(uintptr_t)1));
	free(html->script_evts);
	html->script_evts = NULL;
	html->script_evt_count = 0;

	for (i = 0; i != html->scripts_count; i++) {
		if (html->scripts[i].mimetype != NULL) {
			dom_string_unref(html->scripts[i].mimetype);
		}
		if (html->scripts[i].node != NULL) {
			dom_node_unref(html->scripts[i].node);
		}

		switch (html->scripts[i].type) {
		case HTML_SCRIPT_INLINE:
			if (html->scripts[i].data.string != NULL) {
				dom_string_unref(html->scripts[i].data.string);
			}
			break;
		case HTML_SCRIPT_SYNC:
			/* fallthrough */
		case HTML_SCRIPT_ASYNC:
			/* fallthrough */
		case HTML_SCRIPT_DEFER:
			if (html->scripts[i].data.handle != NULL) {
				hlcache_handle_release(html->scripts[i].data.handle);
			}
			break;
		}
	}
	free(html->scripts);

	return NSERROR_OK;
}
