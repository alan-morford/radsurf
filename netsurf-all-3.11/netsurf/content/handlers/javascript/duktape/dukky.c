#include <time.h>
#include <malloc.h>
#include <unistd.h>
/*
 * Copyright 2012 Vincent Sanders <vince@netsurf-browser.org>
 * Copyright 2015 Daniel Dilverstone <dsilvers@netsurf-browser.org>
 * Copyright 2016 Michael Drake <tlsa@netsurf-browser.org>
 * Copyright 2016 John-Mark Bell <jmb@netsurf-browser.org>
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
 * Duktapeish implementation of javascript engine functions.
 */

#include <stdint.h>
#include <nsutils/time.h>

#include "netsurf/inttypes.h"
#include "utils/utils.h"
#include "utils/nsoption.h"
#include "utils/log.h"
#include "utils/corestrings.h"
#include "content/content.h"

#include "javascript/js.h"
#include "javascript/content.h"

#include "duktape/binding.h"
#include "duktape/generics.js.inc"
#include "duktape/polyfill.js.inc"

#include "duktape.h"
#ifdef NETSURF_JS_QUICKJS
#include "ns_web.h"
#include "duktape/modern.js.inc"
#endif
#include "dukky.h"
#include "desktop/gui_internal.h"
#include "netsurf/misc.h"
#include "netsurf/browser_window.h"
#include "netsurf/content.h"
#include "content/hlcache.h"
#include "content/handlers/html/private.h"
#include "content/handlers/html/box.h"
#include "content/handlers/html/interaction.h"

#include <dom/dom.h>

#define EVENT_MAGIC MAGIC(EVENT_MAP)
#define HANDLER_LISTENER_MAGIC MAGIC(HANDLER_LISTENER_MAP)
#define HANDLER_MAGIC MAGIC(HANDLER_MAP)
#define EVENT_LISTENER_JS_MAGIC MAGIC(EVENT_LISTENER_JS_MAP)
#define GENERICS_MAGIC MAGIC(GENERICS_TABLE)
#define THREAD_MAP MAGIC(THREAD_MAP)

/**
 * dukky javascript heap
 */
static void dukky_drain_jobs(void *p);

struct jsheap {
	duk_context *ctx; /**< duktape base context */
	duk_uarridx_t next_thread; /**< monotonic thread counter */
	bool pending_destroy; /**< Whether this heap is pending destruction */
	unsigned int paused; /**< threads of a page the user stopped */
	unsigned int live_threads; /**< number of live threads */
	uint64_t exec_start_time;
	unsigned int exec_budget; /**< ms this run may take (0: default) */
	bool timed_out; /**< the last run was stopped at its budget */
	/** script files whose code ran into the time limit on this page:
	 * a later run with one of them on the stack gets HOT_BUDGET_MS
	 * (a script that fails at the limit and retries would otherwise
	 * freeze the page for the whole limit, again and again) */
	char *hot[8];
	int n_hot;
	char *page; /**< the page's own URL, as its inline scripts' name */
	uint64_t own_checked;
	uint64_t hot_checked;
	/** a long run's memory use, see dukky_makes_progress() */
	uint64_t grow_run, grow_checked, grow_last;
	size_t grow_peak;
};

/* DEBUG: memory reports */
int dukky_live_threads, dukky_deferred_threads;

/**
 * dukky javascript thread
 */
struct jsthread {
	bool pending_destroy; /**< Whether this thread is pending destruction */
	unsigned int in_use; /**< The number of times this thread is in use */
	jsheap *heap; /**< The heap this thread belongs to */
	duk_context *ctx; /**< The duktape thread context */
	duk_uarridx_t thread_idx; /**< The thread number */
	uintptr_t serial; /**< Never given to another thread */
	struct jsthread *next; /**< The next of the threads there are */
};

/** The threads there are */
static struct jsthread *dukky_threads;

static duk_ret_t dukky_populate_object(duk_context *ctx, void *udata)
{
	/* ... obj args protoname nargs */
	int nargs = duk_get_int(ctx, -1);
	duk_pop(ctx);
	/* ... obj args protoname */
	duk_get_global_string(ctx, PROTO_MAGIC);
	/* .. obj args protoname prototab */
	duk_dup(ctx, -2);
	/* ... obj args protoname prototab protoname */
	duk_get_prop(ctx, -2);
	/* ... obj args protoname prototab {proto/undefined} */
	if (duk_is_undefined(ctx, -1)) {
		NSLOG(dukky, WARNING,
		      "Unable to find dukky prototype for `%s` - falling back to HTMLUnknownElement",
		      duk_get_string(ctx, -3) + 2 /* Skip the two unprintables */);
		duk_pop(ctx);
		duk_push_string(ctx, PROTO_NAME(HTMLUNKNOWNELEMENT));
		duk_get_prop(ctx, -2);
	}
	/* ... obj args protoname prototab proto */
	duk_remove(ctx, -3);
	/* ... obj args prototab proto */
	duk_dup(ctx, -1);
	/* ... obj args prototab proto proto */
	duk_set_prototype(ctx, -(nargs+4));
	/* ... obj[proto] args prototab proto */
	duk_get_prop_string(ctx, -1, INIT_MAGIC);
	/* ... obj[proto] args prototab proto initfn */
	duk_insert(ctx, -(nargs+4));
	/* ... initfn obj[proto] args prototab proto */
	duk_pop_2(ctx);
	/* ... initfn obj[proto] args */
	NSLOG(dukky, DEEPDEBUG, "Call the init function");
	duk_call(ctx, nargs + 1);
	return 1; /* The object */
}

duk_ret_t dukky_create_object(duk_context *ctx, const char *name, int args)
{
	duk_ret_t ret;
	NSLOG(dukky, DEEPDEBUG, "name=%s nargs=%d", name + 2, args);
	bool target = false;

	/* ... args */
	if (strcmp(name, PROTO_NAME(NODELIST)) == 0 ||
	    strcmp(name, PROTO_NAME(DOMTOKENLIST)) == 0 ||
	    strcmp(name, PROTO_NAME(DOMSETTABLETOKENLIST)) == 0)
		duk_qjs_push_collection(ctx, 0);
	else if (strcmp(name, PROTO_NAME(NAMEDNODEMAP)) == 0)
		duk_qjs_push_collection(ctx, 1);
	else if (strcmp(name, PROTO_NAME(HTMLCOLLECTION)) == 0)
		duk_qjs_push_collection(ctx, 2);
	else {
		duk_push_object(ctx);
		target = true;
	}
	/* ... args obj */
	if (target) {
		/* handler maps, for what may be an event target */
		duk_push_object(ctx);
		/* ... args obj handlers */
		duk_put_prop_string(ctx, -2, HANDLER_LISTENER_MAGIC);
		/* ... args obj */
		duk_push_object(ctx);
		/* ... args obj handlers */
		duk_put_prop_string(ctx, -2, HANDLER_MAGIC);
	}
	/* ... args obj */
	duk_insert(ctx, -(args+1));
	/* ... obj args */
	duk_push_string(ctx, name);
	/* ... obj args name */
	duk_push_int(ctx, args);
	/* ... obj args name nargs */
	if ((ret = duk_safe_call(ctx, dukky_populate_object, NULL, args + 3, 1))
	    != DUK_EXEC_SUCCESS)
		return ret;
	NSLOG(dukky, DEEPDEBUG, "created");
	return DUK_EXEC_SUCCESS;
}



/**
 * Elements libdom has no class for (video, time, dialog...) come as
 * HTMLElement; modern.js keeps the prototypes of their own classes in
 * __nsTagProto, by tag name.  The new wrapper is on top of the stack.
 */
static void
dukky_tag_prototype(duk_context *ctx, struct dom_node *node, const char *klass)
{
	dom_string *name = NULL;
	char tag[16];
	size_t i, n;

	if (node == NULL || klass == NULL ||
	    strcmp(klass, PROTO_NAME(HTMLELEMENT)) != 0)
		return;
	if (dom_node_get_node_name(node, &name) != DOM_NO_ERR || name == NULL)
		return;
	n = dom_string_byte_length(name);
	if (n < sizeof(tag)) {
		for (i = 0; i < n; i++) {
			char ch = dom_string_data(name)[i];
			tag[i] = ch >= 'A' && ch <= 'Z' ? ch + 32 : ch;
		}
		tag[n] = 0;
		duk_get_global_string(ctx, "__nsTagProto");
		if (duk_is_object(ctx, -1)) {
			duk_get_prop_string(ctx, -1, tag);
			if (duk_is_object(ctx, -1))
				duk_set_prototype(ctx, -3);
			else
				duk_pop(ctx);
		}
		duk_pop(ctx);
	}
	dom_string_unref(name);
}

duk_bool_t
dukky_push_node_stacked(duk_context *ctx)
{
	int top_at_fail = duk_get_top(ctx) - 2;
	/* ... nodeptr klass */
	duk_get_global_string(ctx, NODE_MAGIC);
	/* ... nodeptr klass nodes */
	duk_dup(ctx, -3);
	/* ... nodeptr klass nodes nodeptr */
	duk_get_prop(ctx, -2);
	/* ... nodeptr klass nodes node/undefined */
	if (duk_is_undefined(ctx, -1)) {
		/* ... nodeptr klass nodes undefined */
		duk_pop(ctx);
		/* ... nodeptr klass nodes */
		duk_push_object(ctx);
		/* (duk_get_prop_string makes its handler maps when they are
		 * asked for: two more objects for each node otherwise) */
		/* ... nodeptr klass nodes obj */
		duk_dup(ctx, -4);
		/* ... nodeptr klass nodes obj nodeptr */
		duk_dup(ctx, -4);
		/* ... nodeptr klass nodes obj nodeptr klass */
		duk_push_int(ctx, 1);
		/* ... nodeptr klass nodes obj nodeptr klass 1 */
		if (duk_safe_call(ctx, dukky_populate_object, NULL, 4, 1)
		    != DUK_EXEC_SUCCESS) {
			duk_set_top(ctx, top_at_fail);
			NSLOG(dukky, ERROR, "Failed to populate object prototype");
			return false;
		}
		/* ... nodeptr klass nodes node */
		dukky_tag_prototype(ctx, duk_get_pointer(ctx, -4),
				duk_get_string(ctx, -3));
		/* ... nodeptr klass nodes node */
		duk_dup(ctx, -4);
		/* ... nodeptr klass nodes node nodeptr */
		duk_dup(ctx, -2);
		/* ... nodeptr klass nodes node nodeptr node */
		duk_put_prop(ctx, -4);
		/* ... nodeptr klass nodes node */
	}
	/* ... nodeptr klass nodes node */
	duk_insert(ctx, -4);
	/* ... node nodeptr klass nodes */
	duk_pop_3(ctx);
	/* ... node */
	if (NSLOG_COMPILED_MIN_LEVEL <= NSLOG_LEVEL_DEEPDEBUG) {
		duk_dup(ctx, -1);
		const char * what = duk_safe_to_string(ctx, -1);
		NSLOG(dukky, DEEPDEBUG, "Created: %s", what);
		duk_pop(ctx);
	}
	return true;
}

#define SET_HTML_CLASS(CLASS) \
		*html_class = PROTO_NAME(HTML##CLASS##ELEMENT); \
		*html_class_len = \
				SLEN(PROTO_NAME(HTML)) + \
				SLEN(#CLASS) + \
				SLEN("ELEMENT");

static void dukky_html_element_class_from_tag_type(dom_html_element_type type,
		const char **html_class, size_t *html_class_len)
{
	switch(type) {
	case DOM_HTML_ELEMENT_TYPE_HTML:
		SET_HTML_CLASS(HTML)
		break;
	case DOM_HTML_ELEMENT_TYPE_HEAD:
		SET_HTML_CLASS(HEAD)
		break;
	case DOM_HTML_ELEMENT_TYPE_META:
		SET_HTML_CLASS(META)
		break;
	case DOM_HTML_ELEMENT_TYPE_BASE:
		SET_HTML_CLASS(BASE)
		break;
	case DOM_HTML_ELEMENT_TYPE_TITLE:
		SET_HTML_CLASS(TITLE)
		break;
	case DOM_HTML_ELEMENT_TYPE_BODY:
		SET_HTML_CLASS(BODY)
		break;
	case DOM_HTML_ELEMENT_TYPE_DIV:
		SET_HTML_CLASS(DIV)
		break;
	case DOM_HTML_ELEMENT_TYPE_FORM:
		SET_HTML_CLASS(FORM)
		break;
	case DOM_HTML_ELEMENT_TYPE_LINK:
		SET_HTML_CLASS(LINK)
		break;
	case DOM_HTML_ELEMENT_TYPE_BUTTON:
		SET_HTML_CLASS(BUTTON)
		break;
	case DOM_HTML_ELEMENT_TYPE_INPUT:
		SET_HTML_CLASS(INPUT)
		break;
	case DOM_HTML_ELEMENT_TYPE_TEXTAREA:
		SET_HTML_CLASS(TEXTAREA)
		break;
	case DOM_HTML_ELEMENT_TYPE_OPTGROUP:
		SET_HTML_CLASS(OPTGROUP)
		break;
	case DOM_HTML_ELEMENT_TYPE_OPTION:
		SET_HTML_CLASS(OPTION)
		break;
	case DOM_HTML_ELEMENT_TYPE_SELECT:
		SET_HTML_CLASS(SELECT)
		break;
	case DOM_HTML_ELEMENT_TYPE_HR:
		SET_HTML_CLASS(HR)
		break;
	case DOM_HTML_ELEMENT_TYPE_DL:
		SET_HTML_CLASS(DLIST)
		break;
	case DOM_HTML_ELEMENT_TYPE_DIR:
		SET_HTML_CLASS(DIRECTORY)
		break;
	case DOM_HTML_ELEMENT_TYPE_MENU:
		SET_HTML_CLASS(MENU)
		break;
	case DOM_HTML_ELEMENT_TYPE_FIELDSET:
		SET_HTML_CLASS(FIELDSET)
		break;
	case DOM_HTML_ELEMENT_TYPE_LEGEND:
		SET_HTML_CLASS(LEGEND)
		break;
	case DOM_HTML_ELEMENT_TYPE_P:
		SET_HTML_CLASS(PARAGRAPH)
		break;
	case DOM_HTML_ELEMENT_TYPE_H1:
	case DOM_HTML_ELEMENT_TYPE_H2:
	case DOM_HTML_ELEMENT_TYPE_H3:
	case DOM_HTML_ELEMENT_TYPE_H4:
	case DOM_HTML_ELEMENT_TYPE_H5:
	case DOM_HTML_ELEMENT_TYPE_H6:
		SET_HTML_CLASS(HEADING)
		break;
	case DOM_HTML_ELEMENT_TYPE_BLOCKQUOTE:
	case DOM_HTML_ELEMENT_TYPE_Q:
		SET_HTML_CLASS(QUOTE)
		break;
	case DOM_HTML_ELEMENT_TYPE_PRE:
		SET_HTML_CLASS(PRE)
		break;
	case DOM_HTML_ELEMENT_TYPE_BR:
		SET_HTML_CLASS(BR)
		break;
	case DOM_HTML_ELEMENT_TYPE_LABEL:
		SET_HTML_CLASS(LABEL)
		break;
	case DOM_HTML_ELEMENT_TYPE_UL:
		SET_HTML_CLASS(ULIST)
		break;
	case DOM_HTML_ELEMENT_TYPE_OL:
		SET_HTML_CLASS(OLIST)
		break;
	case DOM_HTML_ELEMENT_TYPE_LI:
		SET_HTML_CLASS(LI)
		break;
	case DOM_HTML_ELEMENT_TYPE_FONT:
		SET_HTML_CLASS(FONT)
		break;
	case DOM_HTML_ELEMENT_TYPE_DEL:
	case DOM_HTML_ELEMENT_TYPE_INS:
		SET_HTML_CLASS(MOD)
		break;
	case DOM_HTML_ELEMENT_TYPE_A:
		SET_HTML_CLASS(ANCHOR)
		break;
	case DOM_HTML_ELEMENT_TYPE_BASEFONT:
		SET_HTML_CLASS(BASEFONT)
		break;
	case DOM_HTML_ELEMENT_TYPE_IMG:
		SET_HTML_CLASS(IMAGE)
		break;
	case DOM_HTML_ELEMENT_TYPE_OBJECT:
		SET_HTML_CLASS(OBJECT)
		break;
	case DOM_HTML_ELEMENT_TYPE_PARAM:
		SET_HTML_CLASS(PARAM)
		break;
	case DOM_HTML_ELEMENT_TYPE_APPLET:
		SET_HTML_CLASS(APPLET)
		break;
	case DOM_HTML_ELEMENT_TYPE_MAP:
		SET_HTML_CLASS(MAP)
		break;
	case DOM_HTML_ELEMENT_TYPE_AREA:
		SET_HTML_CLASS(AREA)
		break;
	case DOM_HTML_ELEMENT_TYPE_SCRIPT:
		SET_HTML_CLASS(SCRIPT)
		break;
	case DOM_HTML_ELEMENT_TYPE_CAPTION:
		SET_HTML_CLASS(TABLECAPTION)
		break;
	case DOM_HTML_ELEMENT_TYPE_TD:
	case DOM_HTML_ELEMENT_TYPE_TH:
		SET_HTML_CLASS(TABLECELL)
		break;
	case DOM_HTML_ELEMENT_TYPE_COL:
	case DOM_HTML_ELEMENT_TYPE_COLGROUP:
		SET_HTML_CLASS(TABLECOL)
		break;
	case DOM_HTML_ELEMENT_TYPE_THEAD:
	case DOM_HTML_ELEMENT_TYPE_TBODY:
	case DOM_HTML_ELEMENT_TYPE_TFOOT:
		SET_HTML_CLASS(TABLESECTION)
		break;
	case DOM_HTML_ELEMENT_TYPE_TABLE:
		SET_HTML_CLASS(TABLE)
		break;
	case DOM_HTML_ELEMENT_TYPE_TR:
		SET_HTML_CLASS(TABLEROW)
		break;
	case DOM_HTML_ELEMENT_TYPE_STYLE:
		SET_HTML_CLASS(STYLE)
		break;
	case DOM_HTML_ELEMENT_TYPE_FRAMESET:
		SET_HTML_CLASS(FRAMESET)
		break;
	case DOM_HTML_ELEMENT_TYPE_FRAME:
		SET_HTML_CLASS(FRAME)
		break;
	case DOM_HTML_ELEMENT_TYPE_IFRAME:
		SET_HTML_CLASS(IFRAME)
		break;
	case DOM_HTML_ELEMENT_TYPE_ISINDEX:
		SET_HTML_CLASS(ISINDEX)
		break;
	case DOM_HTML_ELEMENT_TYPE_CANVAS:
		SET_HTML_CLASS(CANVAS)
		break;
	case DOM_HTML_ELEMENT_TYPE__COUNT:
		assert(type != DOM_HTML_ELEMENT_TYPE__COUNT);
		/* fallthrough */
	case DOM_HTML_ELEMENT_TYPE__UNKNOWN:
		SET_HTML_CLASS(UNKNOWN)
		break;
	default:
		/* Known HTML element without a specialisation */
		*html_class = PROTO_NAME(HTMLELEMENT);
		*html_class_len =
				SLEN(PROTO_NAME(HTML)) +
				SLEN("ELEMENT");
		break;
	}
	return;
}

#undef SET_HTML_CLASS

static void
dukky_push_node_klass(duk_context *ctx, struct dom_node *node)
{
	dom_node_type nodetype;
	dom_exception err;

	err = dom_node_get_node_type(node, &nodetype);
	if (err != DOM_NO_ERR) {
		/* Oh bum, just node then */
		duk_push_string(ctx, PROTO_NAME(NODE));
		return;
	}

	switch(nodetype) {
	case DOM_ELEMENT_NODE: {
		dom_string *namespace;
		dom_html_element_type type;
		const char *html_class;
		size_t html_class_len;
		err = dom_node_get_namespace(node, &namespace);
		if (err != DOM_NO_ERR) {
			/* Feck it, element */
			NSLOG(dukky, ERROR,
			      "dom_node_get_namespace() failed");
			duk_push_string(ctx, PROTO_NAME(ELEMENT));
			break;
		}
		if (namespace == NULL) {
			/* No namespace, -> element */
			NSLOG(dukky, DEBUG, "no namespace");
			duk_push_string(ctx, PROTO_NAME(ELEMENT));
			break;
		}

		if (dom_string_isequal(namespace, corestring_dom_html_namespace) == false) {
			/* definitely not an HTML element of some kind */
			duk_push_string(ctx, PROTO_NAME(ELEMENT));
			dom_string_unref(namespace);
			break;
		}
		dom_string_unref(namespace);

		err = dom_html_element_get_tag_type(node, &type);
		if (err != DOM_NO_ERR) {
			type = DOM_HTML_ELEMENT_TYPE__UNKNOWN;
		}

		dukky_html_element_class_from_tag_type(type,
				&html_class, &html_class_len);

		duk_push_lstring(ctx, html_class, html_class_len);
		break;
	}
	case DOM_TEXT_NODE:
		duk_push_string(ctx, PROTO_NAME(TEXT));
		break;
	case DOM_COMMENT_NODE:
		duk_push_string(ctx, PROTO_NAME(COMMENT));
		break;
	case DOM_DOCUMENT_NODE:
		duk_push_string(ctx, PROTO_NAME(DOCUMENT));
		break;
	case DOM_DOCUMENT_TYPE_NODE:
		duk_push_string(ctx, PROTO_NAME(DOCUMENTTYPE));
		break;
	case DOM_DOCUMENT_FRAGMENT_NODE:
		duk_push_string(ctx, PROTO_NAME(DOCUMENTFRAGMENT));
		break;
	case DOM_PROCESSING_INSTRUCTION_NODE:
		duk_push_string(ctx, PROTO_NAME(PROCESSINGINSTRUCTION));
		break;
	case DOM_ATTRIBUTE_NODE:
	case DOM_NOTATION_NODE:
	case DOM_ENTITY_REFERENCE_NODE:
	case DOM_ENTITY_NODE:
	case DOM_CDATA_SECTION_NODE:
	default:
		/* Oh bum, just node then */
		duk_push_string(ctx, PROTO_NAME(NODE));
	}
}

/* Elements in the SVG namespace get the page's SVG prototype (modern.js
 * __nsSVGProto: SVGElement, which inherits Element) */
static void dukky_node_svg_proto(duk_context *ctx, struct dom_node *node)
{
	static const char svgns[] = "http://www.w3.org/2000/svg";
	dom_node_type t;
	dom_string *ns = NULL;
	bool svg;

	if (dom_node_shadow_host(node) != NULL) {
		/* a shadow root: modern.js's ShadowRoot.prototype */
		duk_get_global_string(ctx, "__nsShadowProto");
		if (duk_is_object(ctx, -1))
			duk_set_prototype(ctx, -2);
		else
			duk_pop(ctx);
		return;
	}
	if (dom_node_get_node_type(node, &t) != DOM_NO_ERR ||
	    t != DOM_ELEMENT_NODE)
		return;
	if (dom_node_get_namespace(node, &ns) != DOM_NO_ERR || ns == NULL)
		return;
	svg = dom_string_byte_length(ns) == sizeof(svgns) - 1 &&
		memcmp(dom_string_data(ns), svgns, sizeof(svgns) - 1) == 0;
	dom_string_unref(ns);
	if (!svg)
		return;
	/* ... node */
	duk_get_global_string(ctx, "__nsSVGProto");
	/* ... node proto */
	if (duk_is_object(ctx, -1))
		duk_set_prototype(ctx, -2);
	else
		duk_pop(ctx);
}

duk_bool_t
dukky_push_node(duk_context *ctx, struct dom_node *node)
{
	NSLOG(dukky, DEEPDEBUG, "Pushing node %p", node);
	/* First check if we can find the node */
	/* ... */
	duk_get_global_string(ctx, NODE_MAGIC);
	/* ... nodes */
	duk_push_pointer(ctx, node);
	/* ... nodes nodeptr */
	duk_get_prop(ctx, -2);
	/* ... nodes node/undefined */
	if (!duk_is_undefined(ctx, -1)) {
		/* ... nodes node */
		duk_insert(ctx, -2);
		/* ... node nodes */
		duk_pop(ctx);
		/* ... node */
		if (NSLOG_COMPILED_MIN_LEVEL <= NSLOG_LEVEL_DEEPDEBUG) {
			duk_dup(ctx, -1);
			const char * what = duk_safe_to_string(ctx, -1);
			NSLOG(dukky, DEEPDEBUG, "Found it memoised: %s", what);
			duk_pop(ctx);
		}
		return true;
	}
	/* ... nodes undefined */
	duk_pop_2(ctx);
	/* ... */
	/* We couldn't, so now we determine the node type and then
	 * we ask for it to be created
	 */
	duk_push_pointer(ctx, node);
	/* ... nodeptr */
	dukky_push_node_klass(ctx, node);
	/* ... nodeptr klass */
	if (!dukky_push_node_stacked(ctx))
		return false;
	/* ... node */
	dukky_node_svg_proto(ctx, node);
	return true;
}

static duk_ret_t
dukky_bad_constructor(duk_context *ctx)
{
	return duk_error(ctx, DUK_ERR_ERROR, "Bad constructor");
}

void
dukky_inject_not_ctr(duk_context *ctx, int idx, const char *name)
{
	/* ... p[idx] ... proto */
	duk_push_c_function(ctx, dukky_bad_constructor, 0);
	/* ... p[idx] ... proto cons */
	duk_insert(ctx, -2);
	/* ... p[idx] ... cons proto */
	duk_put_prop_string(ctx, -2, "prototype");
	/* ... p[idx] ... cons[proto] */
	duk_put_prop_string(ctx, idx, name);
	/* ... p ... */
	return;
}

/* Duktape heap utility functions */

/* We need to override the defaults because not all platforms are fully ANSI
 * compatible.  E.g. RISC OS gets upset if we malloc or realloc a zero byte
 * block, as do debugging tools such as Electric Fence by Bruce Perens.
 */

static void *dukky_alloc_function(void *udata, duk_size_t size)
{
	if (size == 0)
		return NULL;

	return malloc(size);
}

static void *dukky_realloc_function(void *udata, void *ptr, duk_size_t size)
{
	if (ptr == NULL && size == 0)
		return NULL;

	if (size == 0) {
		free(ptr);
		return NULL;
	}

	return realloc(ptr, size);
}


static void dukky_free_function(void *udata, void *ptr)
{
	if (ptr != NULL)
		free(ptr);
}

/* exported interface documented in js.h */
void js_initialise(void)
{
	/** TODO: Forces JS on for our testing, needs changing before a release
	 * lest we incur the wrath of others.
	 */
	/* Disabled force-on for forthcoming release */
	/* nsoption_set_bool(enable_javascript, true);
	 */
	javascript_init();
}


/* exported interface documented in js.h */
void js_finalise(void)
{
	/* NADA for now */
}


/* exported interface documented in js.h */
nserror
js_newheap(int timeout, jsheap **heap)
{
	duk_context *ctx;
	jsheap *ret = calloc(1, sizeof(*ret));
	*heap = NULL;
	NSLOG(dukky, DEBUG, "Creating new duktape javascript heap");
	if (ret == NULL) return NSERROR_NOMEM;
	ctx = ret->ctx = duk_create_heap(
		dukky_alloc_function,
		dukky_realloc_function,
		dukky_free_function,
		ret,
		NULL);
	if (ret->ctx == NULL) { free(ret); return NSERROR_NOMEM; }
	/* Create the prototype stuffs */
	duk_push_global_object(ctx);
	duk_push_boolean(ctx, true);
	duk_put_prop_string(ctx, -2, "protos");
	duk_put_global_string(ctx, PROTO_MAGIC);
	/* Create prototypes here */
	dukky_create_prototypes(ctx);
	/* Now create the thread map */
	duk_push_object(ctx);
	duk_put_global_string(ctx, THREAD_MAP);

	*heap = ret;
	return NSERROR_OK;
}


static void dukky_destroyheap(jsheap *heap)
{
	assert(heap->pending_destroy == true);
	assert(heap->live_threads == 0);
	NSLOG(dukky, DEBUG, "Destroying duktape javascript context");
	guit->misc->schedule(-1, dukky_drain_jobs, heap->ctx);
	duk_destroy_heap(heap->ctx);
	while (heap->n_hot > 0)
		free(heap->hot[--heap->n_hot]);
	free(heap->page);
	free(heap);
}

/* exported interface documented in js.h */
void js_destroyheap(jsheap *heap)
{
	extern void nsweb_computed_cache_flush(void);
	nsweb_computed_cache_flush();
	heap->pending_destroy = true;
	if (heap->live_threads == 0) {
		dukky_destroyheap(heap);
	}
}

/* Just for here, the CTX is in ret, not thread */
#define CTX (ret->ctx)

/* exported interface documented in js.h */
nserror js_newthread(jsheap *heap, void *win_priv, void *doc_priv, jsthread **thread)
{
	jsthread *ret;
	assert(heap != NULL);
	assert(heap->pending_destroy == false);

	ret = calloc(1, sizeof (*ret));
	if (ret == NULL) {
		NSLOG(dukky, ERROR, "Unable to allocate new JS thread structure");
		return NSERROR_NOMEM;
	}

	NSLOG(dukky, DEBUG,
	      "New javascript/duktape thread, win_priv=%p, doc_priv=%p",
	      win_priv, doc_priv);

	/* create new thread */
	duk_get_global_string(heap->ctx, THREAD_MAP); /* ... threads */
	duk_push_thread(heap->ctx); /* ... threads thread */
	ret->heap = heap;
	/* (a page that was stopped is on its way out) */
	heap->paused = 0;
	dukky_live_threads++;
	ret->ctx = duk_require_context(heap->ctx, -1);
	{
		static uintptr_t serial;
		ret->serial = ++serial;
		ret->next = dukky_threads;
		dukky_threads = ret;
	}
	ret->thread_idx = heap->next_thread++;
	duk_put_prop_index(heap->ctx, -2, ret->thread_idx);
	heap->live_threads++;
	duk_pop(heap->ctx); /* ... */
#ifdef NETSURF_JS_QUICKJS
	if (access("/media/internal/.netsurf/sharedprotos", F_OK) != 0) {	/* DEBUG switch */
		/* Each page gets its own prototypes.  Shared ones (made once
		 * per heap) carried whatever a page or modern.js put on them
		 * into every later page in the window, with functions that
		 * still pointed at the old document, and kept those old pages
		 * alive. */
		uint64_t pt0, pt1;
		nsu_getmonotonic_ms(&pt0);
		/* the script time limit counts from the last call: start it
		 * afresh, or building the prototypes after a quiet spell is
		 * cut off part way */
		dukky_reset_start_time(CTX);
		duk_push_object(CTX);
		duk_set_global_object(CTX);
		duk_push_global_object(CTX);
		duk_push_boolean(CTX, true);
		duk_put_prop_string(CTX, -2, "protos");
		duk_put_global_string(CTX, PROTO_MAGIC);
		dukky_create_prototypes(CTX);
		nsu_getmonotonic_ms(&pt1);
		if (duk_qjs_prof_on())
			fprintf(stderr, "JSTIME prototypes %u ms\n",
				(unsigned)(pt1 - pt0));
	}
#endif
	duk_push_int(CTX, 0);
	duk_push_int(CTX, 1);
	duk_push_int(CTX, 2);
	/* Manufacture a Window object */
	/* win_priv is a browser_window, doc_priv is an html content struct */
	duk_push_pointer(CTX, win_priv);
	duk_push_pointer(CTX, doc_priv);
	dukky_create_object(CTX, PROTO_NAME(WINDOW), 2);
	duk_push_global_object(CTX);
	duk_put_prop_string(CTX, -2, PROTO_MAGIC);
	duk_set_global_object(CTX);

	/* Now we need to prepare our node mapping table */
	duk_push_object(CTX);
	duk_push_pointer(CTX, NULL);
	duk_push_null(CTX);
	duk_put_prop(CTX, -3);
	duk_put_global_string(CTX, NODE_MAGIC);

	/* And now the event mapping table */
	duk_push_object(CTX);
	duk_put_global_string(CTX, EVENT_MAGIC);

	/* Now load the polyfills */
	/* ... */
	duk_push_string(CTX, "polyfill.js");
	/* ..., polyfill.js */
	if (duk_pcompile_lstring_filename(CTX, DUK_COMPILE_EVAL,
					  (const char *)polyfill_js, polyfill_js_len) != 0) {
		NSLOG(dukky, CRITICAL, "%s", duk_safe_to_string(CTX, -1));
		NSLOG(dukky, CRITICAL, "Unable to compile polyfill.js, thread aborted");
		js_destroythread(ret);
		return NSERROR_INIT_FAILED;
	}
	/* ..., (generics.js) */
	if (dukky_pcall(CTX, 0, true) != 0) {
		{ /* DEBUG */
			static const char dbg[] = "(function(){var p=Object.getPrototypeOf(globalThis),n=0;try{n=Object.getOwnPropertyNames(p).length}catch(e){}"
				"return 'win own='+Object.getOwnPropertyNames(globalThis).length+' proto own='+n+' DTL='+typeof globalThis.DOMTokenList+' Node='+typeof globalThis.Node+' doc='+typeof globalThis.document;})()";
			duk_push_string(CTX, "dbg");
			if (duk_pcompile_lstring_filename(CTX, DUK_COMPILE_EVAL, dbg, sizeof dbg - 1) == 0 && dukky_pcall(CTX, 0, true) == 0)
				fprintf(stderr, "POLYFILL-FAIL %s\n", duk_safe_to_string(CTX, -1));
			duk_pop(CTX);
			fprintf(stderr, "POLYFILL-FAIL own realm %d\n", duk_qjs_own_realm(CTX));
		}
		NSLOG(dukky, CRITICAL, "Unable to run polyfill.js, thread aborted");
		js_destroythread(ret);
		return NSERROR_INIT_FAILED;
	}
	/* ..., result */
	duk_pop(CTX);
	/* ... */

	/* Now load the NetSurf table in */
	/* ... */
	duk_push_string(CTX, "generics.js");
	/* ..., generics.js */
	if (duk_pcompile_lstring_filename(CTX, DUK_COMPILE_EVAL,
					  (const char *)generics_js, generics_js_len) != 0) {
		NSLOG(dukky, CRITICAL, "%s", duk_safe_to_string(CTX, -1));
		NSLOG(dukky, CRITICAL, "Unable to compile generics.js, thread aborted");
		js_destroythread(ret);
		return NSERROR_INIT_FAILED;
	}
	/* ..., (generics.js) */
	if (dukky_pcall(CTX, 0, true) != 0) {
		NSLOG(dukky, CRITICAL, "Unable to run generics.js, thread aborted");
		js_destroythread(ret);
		return NSERROR_INIT_FAILED;
	}
	/* ..., result */
	duk_pop(CTX);
	/* ... */
	duk_push_global_object(CTX);
	/* ..., Win */
	duk_get_prop_string(CTX, -1, "NetSurf");
	/* ..., Win, NetSurf */
	duk_put_global_string(CTX, GENERICS_MAGIC);
	/* ..., Win */
	duk_del_prop_string(CTX, -1, "NetSurf");
#ifdef NETSURF_JS_QUICKJS
	/* native page networking, then the modern web API layer */
	nsweb_install(CTX);
	duk_pop(CTX);
	uint64_t mt0, mt1, mt2;
	nsu_getmonotonic_ms(&mt0);
	if (access("/media/internal/.netsurf/nomodern", F_OK) == 0) { /* DEBUG */ } else
	if (duk_qjs_pcompile_cached(CTX, "modern.js",
				    (const char *)modern_js, modern_js_len) != 0) {
		NSLOG(dukky, CRITICAL, "%s", duk_safe_to_string(CTX, -1));
		NSLOG(dukky, CRITICAL, "Unable to compile modern.js");
		duk_pop(CTX);
	} else {
		nsu_getmonotonic_ms(&mt1);
		if (dukky_pcall(CTX, 0, true) != 0)
			NSLOG(dukky, CRITICAL, "Unable to run modern.js");
		duk_pop(CTX);
		nsu_getmonotonic_ms(&mt2);
		if (duk_qjs_prof_on())
			fprintf(stderr, "JSTIME modern.js load %u run %u ms\n",
				(unsigned)(mt1 - mt0), (unsigned)(mt2 - mt1));
	}
#else
	duk_pop(CTX);
#endif
	/* ... */

	dukky_log_stack_frame(CTX, "New thread created");
	NSLOG(dukky, DEBUG, "New thread is %p in heap %p", thread, heap);
	*thread = ret;

	return NSERROR_OK;
}

/* Now switch to the long term CTX behaviour */
#undef CTX
#define CTX (thread->ctx)

/* exported interface documented in js.h */
nserror js_closethread(jsthread *thread)
{
	/* We can always close down a thread, it might just confuse
	 * the code running, though we don't mind since we're in the
	 * process of destruction at this point
	 */
	duk_int_t top = duk_get_top(CTX);

	/* Closing down the extant thread */
	NSLOG(dukky, DEBUG, "Closing down extant thread %p in heap %p", thread, thread->heap);
	duk_get_global_string(CTX, MAGIC(closedownThread));
	dukky_pcall(CTX, 0, true);

	/* its browser window may be gone from here on, while a script of the
	 * page is still running (one that led to the closing) */
#ifdef __webos__
	{
		extern void nsweb_forget_window(duk_context *ctx);
		nsweb_forget_window(CTX);
	}
#endif

	/* Restore whatever stack we had */
	duk_set_top(CTX, top);

	return NSERROR_OK;
}

/**
 * Destroy a Duktape thread
 */
static void dukky_destroythread(jsthread *thread)
{
	jsheap *heap = thread->heap;

	assert(thread->in_use == 0);
	assert(thread->pending_destroy == true);

	/* Closing down the extant thread */
	NSLOG(dukky, DEBUG, "Closing down extant thread %p in heap %p", thread, heap);
	duk_get_global_string(CTX, MAGIC(closedownThread));
	dukky_pcall(CTX, 0, true);
#ifdef NETSURF_JS_QUICKJS
	nsweb_thread_gone(CTX);
#endif

	for (struct jsthread **tp = &dukky_threads; *tp != NULL;
			tp = &(*tp)->next) {
		if (*tp == thread) {
			*tp = thread->next;
			break;
		}
	}

	/* Now delete the thread from the heap */
	duk_get_global_string(heap->ctx, THREAD_MAP); /* ... threads */
	duk_del_prop_index(heap->ctx, -1, thread->thread_idx);
	duk_pop(heap->ctx); /* ... */

	/* We can now free the thread object */
	free(thread);
	dukky_live_threads--;

	/* Finally give the heap a chance to clean up */
	duk_gc(heap->ctx, 0);
	duk_gc(heap->ctx, DUK_GC_COMPACT);
	heap->live_threads--;
#ifdef __webos__
	/* a page's worth of memory was just freed: hand what we can back
	 * to the system, which closes apps that hold too much */
	malloc_trim(0);
	{
		/* once the rest of the page has gone too */
		extern void webos_release_later(void);
		webos_release_later();
	}
#endif

	/* And if the heap should now go, blow it away */
	if (heap->pending_destroy == true && heap->live_threads == 0) {
		dukky_destroyheap(heap);
	}
}

/* exported interface documented in js.h */
void js_destroythread(jsthread *thread)
{
	thread->pending_destroy = true;
	if (thread->in_use == 0) {
		dukky_destroythread(thread);
	} else {
		dukky_deferred_threads++;
	}
}

/* threads (pages, frames) a script of which is running, one calling into
 * another counted each */
int dukky_running_threads;

static void dukky_enter_thread(jsthread *thread)
{
	assert(thread != NULL);
	if (thread->in_use++ == 0)
		dukky_running_threads++;
}

static void dukky_leave_thread(jsthread *thread)
{
	assert(thread != NULL);
	assert(thread->in_use > 0);

	thread->in_use--;
	if (thread->in_use == 0)
		dukky_running_threads--;
	if (thread->in_use == 0 && thread->pending_destroy == true) {
		dukky_deferred_threads--;
		dukky_destroythread(thread);
	}
}

/* exported interface documented in js.h */
void js_pausethread(jsthread *thread, bool pause)
{
	if (pause)
		thread->heap->paused++;
	else if (thread->heap->paused > 0)
		thread->heap->paused--;
}

/* a thread's context for a call from outside script (cross-frame
 * messages): NULL when the thread is going away; pair with
 * dukky_thread_leave */
duk_context *dukky_thread_enter(jsthread *thread)
{
	if (thread == NULL || thread->pending_destroy)
		return NULL;
	dukky_enter_thread(thread);
	return thread->ctx;
}

void dukky_thread_leave(jsthread *thread)
{
	dukky_leave_thread(thread);
}

/* set by the front end: true when the user asked to leave the page (a
 * new address, back, stop...) while its script runs; the script is then
 * stopped instead of the user waiting for it (React hydration on GitHub
 * runs ~5 s in one task here) */
bool (*dukky_user_abort)(void);
/* set by the front end while the browser is out of sight (card in the
 * background, screen off): page timers wait until it is back */
volatile int dukky_page_hidden;
/* set by the front end: is this the heap of a page under an opened window
 * (window.open) whose own page is still loading?  There is one thread for
 * both: a long script down there (a captcha's sums, 7 s with WebAssembly) would keep the
 * user waiting in front of an empty window */
bool (*dukky_heap_covered)(void *heap);
#define COVERED_BUDGET_MS 15000
/* WebAssembly is there for long sums (a captcha's proof of work takes 5 to
 * 30 s here, by luck), and stopping it breaks its module for good: it gets
 * longer.  The user can still leave the page. */
bool dukky_in_wasm;
#define COVERED_WASM_BUDGET_MS 30000
#define JS_EXEC_WASM_TIMEOUT_MS 30000

#define HOT_BUDGET_MS 2000
extern bool duk_qjs_stack_file(int idx, char *out, size_t outlen);

/* A long script that keeps building up data is getting somewhere: stopped,
 * it leaves the page dead (SoundCloud's playlist search makes objects for
 * every track of every list, 64 s here, and showed its spinner for ever).  A
 * loop that goes round in circles does not grow and stops at the usual limit.
 * The user can leave the page at any time. */
#define JS_EXEC_GROWING_TIMEOUT_MS 100000
#define GROW_FROM_MS 10000	/* first look at the memory */
#define GROW_LOOK_MS 2500	/* time between looks (each walks the heap) */
#define GROW_WITHIN_MS 10000	/* it has to have grown in this time... */
#define GROW_BYTES (1024 * 1024)	/* ...by this much */

static bool dukky_makes_progress(jsheap *heap, uint64_t now)
{
	if (now < heap->exec_start_time + GROW_FROM_MS)
		return false;
	if (heap->grow_run != heap->exec_start_time ||
	    now - heap->grow_checked >= GROW_LOOK_MS) {
		size_t used = (size_t) mallinfo().uordblks;
		if (heap->grow_run != heap->exec_start_time) {
			heap->grow_run = heap->exec_start_time;
			heap->grow_peak = used;
			heap->grow_last = 0;
		} else if (used >= heap->grow_peak + GROW_BYTES) {
			heap->grow_peak = used;
			heap->grow_last = now;
		}
		heap->grow_checked = now;
	}
	return heap->grow_last != 0 &&
		now - heap->grow_last <= GROW_WITHIN_MS &&
		now <= heap->exec_start_time + JS_EXEC_GROWING_TIMEOUT_MS;
}
/* DEBUG: nonzero while a test-harness script (inject "jsfile") runs: the
 * page time limit does not apply to it */
unsigned int dukky_debug_budget_ms = 0;
duk_bool_t dukky_check_timeout(void *udata)
{
/* One render of a framework page is a single task (MLB ~9 s, Yahoo 15 s,
 * Netflix's sign-in 15-20 s here) and stopping it leaves the page dead.  The
 * code is often served from another host than the page, so the host says
 * nothing about whose script it is. */
#define JS_EXEC_TIMEOUT_MS 25000
#define JS_EXEC_OWN_TIMEOUT_MS 40000
	jsheap *heap = (jsheap *) udata;
	uint64_t now;
	static uint64_t wasm_last;
	bool wasm;

	(void) nsu_getmonotonic_ms(&now);
	/* (its JavaScript glue, between two calls, counts as well) */
	if (dukky_in_wasm)
		wasm_last = now;
	wasm = now - wasm_last < 3000;

	/* This function may be called during duk heap construction,
	 * so only test for execution timeout if we've recorded a
	 * start time.
	 */
	if (heap->exec_start_time != 0 && dukky_user_abort != NULL &&
	    now > heap->exec_start_time + 300) {
		static uint64_t last;
		if (now - last >= 50) {
			last = now;
			if (dukky_user_abort()) {
				NSLOG(netsurf, INFO, "script stopped after %d ms: user left the page",
				      (int)(now - heap->exec_start_time));
				return true;
			}
		}
	}
	if (heap->exec_start_time != 0 && dukky_heap_covered != NULL &&
	    now > heap->exec_start_time + (wasm ?
			COVERED_WASM_BUDGET_MS : COVERED_BUDGET_MS) &&
	    dukky_debug_budget_ms == 0 && dukky_heap_covered(heap)) {
		NSLOG(netsurf, WARNING, "script stopped after %d ms: under a window that loads",
		      (int)(now - heap->exec_start_time));
		heap->timed_out = true;
		return true;
	}
	if (heap->exec_start_time != 0 && heap->n_hot > 0 && dukky_debug_budget_ms == 0 &&
	    heap->exec_budget == 0 && !wasm &&
	    now > heap->exec_start_time + HOT_BUDGET_MS &&
	    now - heap->hot_checked >= 100) {
		char file[512];
		int idx, i;
		heap->hot_checked = now;
		for (idx = 0; idx < 64 &&
			     duk_qjs_stack_file(idx, file, sizeof file); idx++) {
			file[strcspn(file, "?#")] = '\0';
			for (i = 0; i < heap->n_hot; i++) {
				if (strcmp(heap->hot[i], file) == 0) {
					NSLOG(netsurf, WARNING, "script stopped after %d ms: %s timed out before on this page",
					      (int)(now - heap->exec_start_time), file);
					heap->timed_out = true;
					return true;
				}
			}
		}
	}
	if (heap->exec_start_time != 0 && heap->exec_budget == 0 && !wasm &&
	    dukky_debug_budget_ms == 0 && dukky_makes_progress(heap, now))
		return false;
	/* a page's own inline script may take longer: that is where sites
	 * have the "checking your browser" step before the page proper (17 s
	 * here for Amazon's sign-in).  The user can still leave the page. */
	if (heap->exec_start_time != 0 && heap->exec_budget == 0 &&
	    heap->page != NULL &&
	    now > heap->exec_start_time + JS_EXEC_TIMEOUT_MS &&
	    now <= heap->exec_start_time + JS_EXEC_OWN_TIMEOUT_MS) {
		char file[512];
		int idx;
		if (now - heap->own_checked < 100)
			return false;
		for (idx = 0; idx < 64 &&
			     duk_qjs_stack_file(idx, file, sizeof file); idx++) {
			if (strncmp(file, "http://", 7) != 0 &&
			    strncmp(file, "https://", 8) != 0)
				continue;
			file[strcspn(file, "?#")] = '\0';
			if (strcmp(file, heap->page) == 0) {
				heap->own_checked = now;
				return false;
			}
			break;
		}
	}
	if (heap->exec_start_time != 0 && dukky_debug_budget_ms == 0 &&
	    now > heap->exec_start_time + (heap->exec_budget != 0 ?
			heap->exec_budget : wasm ?
			JS_EXEC_WASM_TIMEOUT_MS : JS_EXEC_TIMEOUT_MS)) {
		char file[512];
		int idx;
		heap->timed_out = true;
		/* remember the innermost page script running now */
		for (idx = 0; idx < 64 &&
			     duk_qjs_stack_file(idx, file, sizeof file); idx++) {
			if (strncmp(file, "http://", 7) != 0 &&
			    strncmp(file, "https://", 8) != 0 &&
			    strncmp(file, "file://", 7) != 0)
				continue;
			file[strcspn(file, "?#")] = '\0';
			if (heap->n_hot < 8 && !wasm) {
				int i;
				for (i = 0; i < heap->n_hot; i++)
					if (strcmp(heap->hot[i], file) == 0)
						break;
				if (i == heap->n_hot) {
					heap->hot[i] = strdup(file);
					if (heap->hot[i] != NULL)
						heap->n_hot++;
				}
			}
			NSLOG(netsurf, WARNING, "script hit the time limit in %s", file);
			break;
		}
		return true;
	}
	return false;
}

static void dukky_dump_error(duk_context *ctx)
{
	/* stack is ..., errobj */
	duk_dup_top(ctx);
	/* ..., errobj, errobj */
	NSLOG(jserrors, WARNING, "Uncaught error in JS: %s", duk_safe_to_stacktrace(ctx, -1));
	/* ..., errobj, errobj.stackstring */
	duk_pop(ctx);
	/* ..., errobj */
}

/* promise jobs run after a script returns (duk_qjs dq_idle): a fresh
 * time budget for them */
void dukky_jobs_start(void *udata);
void dukky_jobs_start(void *udata)
{
	jsheap *heap = udata;
	if (heap == NULL || heap->exec_start_time == 0)
		return;
	(void) nsu_getmonotonic_ms(&heap->exec_start_time);
	heap->exec_budget = 0;
}

/* the user took time to answer a dialog: the script starts afresh */
void dukky_restart_time(duk_context *ctx)
{
	duk_memory_functions funcs;
	duk_get_memory_functions(ctx, &funcs);
	(void) nsu_getmonotonic_ms(&((jsheap *) funcs.udata)->exec_start_time);
}

void dukky_reset_start_time(duk_context *ctx)
{
	duk_memory_functions funcs;
	jsheap *heap;
	duk_get_memory_functions(ctx, &funcs);
	heap = funcs.udata;
	/* an event a running script causes is part of that script's time: a
	 * promise chain that never ends and changes the document each time
	 * had its time limit put off for ever, and with it the browser */
	if (duk_qjs_busy(ctx) && heap->exec_start_time != 0)
		return;
	(void) nsu_getmonotonic_ms(&heap->exec_start_time);
	heap->exec_budget = 0;
	{
		/* a new task: getComputedStyle's cache is for one task */
		extern unsigned int nsweb_task_serial;
		extern void nsweb_computed_cache_flush(void);
		nsweb_task_serial++;
		nsweb_computed_cache_flush();
	}
	heap->timed_out = false;
}

/*
 * Scripts that ran into the time limit.  Such a script (typically an
 * obfuscated bot detection or fingerprinting script) is stopped there every
 * time, having blocked the page for the whole limit for nothing; it is
 * remembered (by host and path, kept across runs) and later given a short
 * budget instead.  Finishing inside the budget takes it off the list.
 */
#define SLOW_SCRIPT_MAX 48
#define SLOW_SCRIPT_BUDGET_MS 2000
#ifdef __webos__
#define SLOW_SCRIPT_FILE "/media/internal/.netsurf/slowscripts"
#endif
static char *slow_scripts[SLOW_SCRIPT_MAX];
static int slow_script_count = -1;

/* the key for a script url: no query or fragment; NULL for inline code */
static char *slow_script_key(const char *name)
{
	size_t n;
	char *k;
	if (name == NULL || (strncmp(name, "http://", 7) != 0 &&
			     strncmp(name, "https://", 8) != 0 &&
			     strncmp(name, "file://", 7) != 0))
		return NULL;
	n = strcspn(name, "?#");
	if (n > 400)
		return NULL;
	k = malloc(n + 1);
	if (k != NULL) {
		memcpy(k, name, n);
		k[n] = '\0';
	}
	return k;
}

static void slow_scripts_load(void)
{
	slow_script_count = 0;
#ifdef SLOW_SCRIPT_FILE
	FILE *f = fopen(SLOW_SCRIPT_FILE, "r");
	char line[512];
	if (f == NULL)
		return;
	while (slow_script_count < SLOW_SCRIPT_MAX &&
	       fgets(line, sizeof line, f) != NULL) {
		line[strcspn(line, "\r\n")] = '\0';
		if (line[0] != '\0')
			slow_scripts[slow_script_count++] = strdup(line);
	}
	fclose(f);
#endif
}

extern bool webos_private;	/* see webos.h */
static void slow_scripts_save(void)
{
#ifdef SLOW_SCRIPT_FILE
	FILE *f = webos_private ? NULL : fopen(SLOW_SCRIPT_FILE ".tmp", "w");
	int i;
	if (f == NULL)
		return;
	for (i = 0; i < slow_script_count; i++)
		if (slow_scripts[i] != NULL)
			fprintf(f, "%s\n", slow_scripts[i]);
	if (fclose(f) == 0)
		rename(SLOW_SCRIPT_FILE ".tmp", SLOW_SCRIPT_FILE);
#endif
}

static int slow_script_find(const char *key)
{
	int i;
	if (slow_script_count < 0)
		slow_scripts_load();
	for (i = 0; i < slow_script_count; i++)
		if (slow_scripts[i] != NULL && strcmp(slow_scripts[i], key) == 0)
			return i;
	return -1;
}

static void slow_script_note(const char *key, bool slow)
{
	int i = slow_script_find(key);
	if (slow && i < 0) {
		if (slow_script_count == SLOW_SCRIPT_MAX) {
			/* forget the oldest */
			free(slow_scripts[0]);
			memmove(slow_scripts, slow_scripts + 1,
				(SLOW_SCRIPT_MAX - 1) * sizeof(char *));
			slow_script_count--;
		}
		slow_scripts[slow_script_count++] = strdup(key);
		NSLOG(netsurf, INFO, "slow script remembered: %s", key);
		slow_scripts_save();
	} else if (!slow && i >= 0) {
		free(slow_scripts[i]);
		memmove(slow_scripts + i, slow_scripts + i + 1,
			(slow_script_count - i - 1) * sizeof(char *));
		slow_script_count--;
		NSLOG(netsurf, INFO, "slow script forgotten: %s", key);
		slow_scripts_save();
	}
}

static jsheap *dukky_heap_of(duk_context *ctx)
{
	duk_memory_functions funcs;
	duk_get_memory_functions(ctx, &funcs);
	return funcs.udata;
}

duk_int_t dukky_pcall(duk_context *ctx, duk_size_t argc, bool reset_timeout)
{
	if (reset_timeout) {
		dukky_reset_start_time(ctx);
	}

	uint64_t jt0, jt1;
	extern unsigned nsweb_find_calls, nsweb_find_nodes, nsweb_find_ms;
	unsigned fc = nsweb_find_calls, fn = nsweb_find_nodes, fm = nsweb_find_ms;
	char fname[64] = "";
	duk_get_prop_string(ctx, -(duk_idx_t)argc - 1, "name");
	snprintf(fname, sizeof fname, "%s", duk_safe_to_string(ctx, -1));
	duk_pop(ctx);
	if (argc > 0 && duk_qjs_prof_on()) {
		size_t l = strlen(fname);
		duk_dup(ctx, -(duk_idx_t)argc);
		snprintf(fname + l, sizeof fname - l, "(%.40s)",
			 duk_safe_to_string(ctx, -1));
		duk_pop(ctx);
	}
	nsu_getmonotonic_ms(&jt0);
	clock_t jc0 = clock();
	duk_int_t ret = duk_pcall(ctx, argc);
	clock_t jc1 = clock();
	nsu_getmonotonic_ms(&jt1);
	if (jt1 - jt0 >= 100 && duk_qjs_prof_on()) fprintf(stderr, "JSTIME callback %s %u ms (cpu %u): nsfind %u calls %u nodes %u ms\n", fname, (unsigned)(jt1 - jt0), (unsigned)((jc1 - jc0) * 1000 / CLOCKS_PER_SEC), nsweb_find_calls - fc, nsweb_find_nodes - fn, nsweb_find_ms - fm);
	if (ret) {
		/* Something went wrong calling this... */
		dukky_dump_error(ctx);
	}

	return ret;
}


void dukky_push_generics(duk_context *ctx, const char *generic)
{
	/* ... */
	duk_get_global_string(ctx, GENERICS_MAGIC);
	/* ..., generics */
	duk_get_prop_string(ctx, -1, generic);
	/* ..., generics, generic */
	duk_remove(ctx, -2);
	/* ..., generic */
}

static duk_int_t dukky_push_context_dump(duk_context *ctx, void *udata)
{
	duk_push_context_dump(ctx);
	return 1;
}

void dukky_log_stack_frame(duk_context *ctx, const char * reason)
{
	if (duk_safe_call(ctx, dukky_push_context_dump, NULL, 0, 1) != 0) {
		duk_pop(ctx);
		duk_push_string(ctx, "[???]");
	}
	NSLOG(dukky, DEEPDEBUG, "%s, stack is: %s", reason, duk_safe_to_string(ctx, -1));
	duk_pop(ctx);
}


/* exported interface documented in js.h */
void js_set_current_script(jsthread *thread, struct dom_node *node)
{
	if (thread == NULL || thread->pending_destroy)
		return;
	/* a stack: a script may run another (inserted inline) script; set
	 * pushes, NULL pops back to the outer one */
	dukky_enter_thread(thread);
	duk_push_global_object(CTX);
	/* ... global */
	if (!duk_get_prop_string(CTX, -1, "__nsCurScripts") ||
	    !duk_is_object(CTX, -1)) {
		duk_pop(CTX);
		duk_push_array(CTX);
		duk_dup(CTX, -1);
		duk_put_prop_string(CTX, -3, "__nsCurScripts");
	}
	/* ... global stack */
	{
		duk_size_t n = duk_get_length(CTX, -1);
		if (node != NULL) {
			if (!dukky_push_node(CTX, node))
				duk_push_null(CTX);
			duk_put_prop_index(CTX, -2, n);
			n++;
		} else if (n > 0) {
			n--;
			duk_push_uint(CTX, (duk_uint_t) n);
			duk_put_prop_string(CTX, -2, "length");
		}
		if (n > 0)
			duk_get_prop_index(CTX, -1, n - 1);
		else
			duk_push_null(CTX);
	}
	/* ... global stack top */
	duk_put_prop_string(CTX, -3, "__nsCurScript");
	duk_pop_2(CTX);
	dukky_leave_thread(thread);
}

/* exported interface documented in js.h */
bool
js_exec(jsthread *thread, const uint8_t *txt, size_t txtlen, const char *name)
{
	bool ret = false;
	assert(thread);

	if (txt == NULL || txtlen == 0) {
		return false;
	}

	if (thread->pending_destroy) {
		NSLOG(dukky, DEEPDEBUG, "Skipping exec call because thread is dead");
		return false;
	}

	dukky_enter_thread(thread);

	duk_set_top(CTX, 0);
	NSLOG(dukky, DEEPDEBUG, "Running %"PRIsizet" bytes from %s", txtlen, name);
	/* NSLOG(dukky, DEEPDEBUG, "\n%s\n", txt); */

	uint64_t jt0, jt1, jt2;
	/* inline code (named \001 + its page's URL): not a script URL to
	 * remember as slow */
	bool inline_code = name != NULL && name[0] == '\001';
	if (inline_code) {
		jsheap *heap = dukky_heap_of(CTX);
		name++;
		free(heap->page);
		heap->page = slow_script_key(name);
	}
	char *slow_key = inline_code ? NULL : slow_script_key(name);
	bool known_slow = false;
	nsu_getmonotonic_ms(&jt0);
	dukky_reset_start_time(CTX);
	if (slow_key != NULL && slow_script_find(slow_key) >= 0) {
		known_slow = true;
		dukky_heap_of(CTX)->exec_budget = SLOW_SCRIPT_BUDGET_MS;
	}
	if (name != NULL) {
		duk_push_string(CTX, name);
	} else {
		duk_push_string(CTX, "?unknown source?");
	}
	if (duk_pcompile_lstring_filename(CTX,
					  DUK_COMPILE_EVAL,
					  (const char *)txt,
					  txtlen) != 0) {
		NSLOG(dukky, DEBUG, "Failed to compile JavaScript input");
		NSLOG(jserrors, WARNING, "Could not compile %.200s (%u bytes): %.*s",
		      name ? name : "?", (unsigned) txtlen,
		      (int)(txtlen < 160 ? txtlen : 160), (const char *) txt);
		goto handle_error;
	}

	nsu_getmonotonic_ms(&jt1);
	if (duk_pcall(CTX, 0/*nargs*/) == DUK_EXEC_ERROR) {
		nsu_getmonotonic_ms(&jt2);
		if (slow_key != NULL && dukky_heap_of(CTX)->timed_out &&
		    !known_slow)
			slow_script_note(slow_key, true);
		if (duk_qjs_prof_on()) fprintf(stderr, "JSTIME script compile %u run %u ms %u bytes %s (error)\n", (unsigned)(jt1-jt0), (unsigned)(jt2-jt1), (unsigned)txtlen, name ? name : "?");
		NSLOG(dukky, DEBUG, "Failed to execute JavaScript");
		goto handle_error;
	}

	nsu_getmonotonic_ms(&jt2);
	if (known_slow)
		slow_script_note(slow_key, false);
	if (duk_qjs_prof_on()) fprintf(stderr, "JSTIME script compile %u run %u ms %u bytes %s\n", (unsigned)(jt1-jt0), (unsigned)(jt2-jt1), (unsigned)txtlen, name ? name : "?");
	if (duk_get_top(CTX) == 0) duk_push_boolean(CTX, false);
	NSLOG(dukky, DEEPDEBUG, "Returning %s",
	      duk_get_boolean(CTX, 0) ? "true" : "false");
	ret = duk_get_boolean(CTX, 0);
	goto out;

handle_error:
	dukky_dump_error(CTX);
out:
	free(slow_key);
	dukky_leave_thread(thread);
	return ret;
}

/* exported interface documented in js.h */
bool
js_exec_module(jsthread *thread, const uint8_t *txt, size_t txtlen, const char *name)
{
#ifdef NETSURF_JS_QUICKJS
	assert(thread);
	if (txt == NULL || thread->pending_destroy)
		return false;
	dukky_enter_thread(thread);
	duk_set_top(CTX, 0);
	duk_push_global_object(CTX);
	duk_get_prop_string(CTX, -1, "__nsRunModule");
	if (!duk_is_function(CTX, -1)) {
		duk_set_top(CTX, 0);
		dukky_leave_thread(thread);
		return false;
	}
	duk_push_string(CTX, name ? name : "about:blank#module");
	duk_push_lstring(CTX, (const char *)txt, txtlen);
	(void) dukky_pcall(CTX, 2, true);
	duk_set_top(CTX, 0);
	dukky_leave_thread(thread);
	return true;
#else
	return js_exec(thread, txt, txtlen, name);
#endif
}

static const char* dukky_event_proto(dom_event *evt)
{
	const char *ret = PROTO_NAME(EVENT);
	dom_string *type = NULL;
	dom_exception err;

	err = dom_event_get_type(evt, &type);
	if (err != DOM_NO_ERR || type == NULL) {
		goto out;
	}

	if (dom_string_isequal(type, corestring_dom_keydown)) {
		ret = PROTO_NAME(KEYBOARDEVENT);
		goto out;
	} else if (dom_string_isequal(type, corestring_dom_keyup)) {
		ret = PROTO_NAME(KEYBOARDEVENT);
		goto out;
	} else if (dom_string_isequal(type, corestring_dom_keypress)) {
		ret = PROTO_NAME(KEYBOARDEVENT);
		goto out;
	} else {
		/* libdom's mutation events */
		static const char *const mut[] = { "DOMNodeInserted",
			"DOMNodeRemoved", "DOMNodeInsertedIntoDocument",
			"DOMNodeRemovedFromDocument", "DOMAttrModified",
			"DOMCharacterDataModified", "DOMSubtreeModified" };
		size_t i, l = dom_string_byte_length(type);
		for (i = 0; i < sizeof(mut) / sizeof(mut[0]); i++) {
			if (l == strlen(mut[i]) &&
			    memcmp(dom_string_data(type), mut[i], l) == 0) {
				ret = PROTO_NAME(MUTATIONEVENT);
				goto out;
			}
		}
	}

out:
	if (type != NULL) {
		dom_string_unref(type);
	}

	return ret;
}

/*** New style event handling ***/

/** wrappers of events held by the pages' event maps since a dispatch, by the
 * event's address (no more than this: 0 is certain).  Most events are about a
 * change of the document that no script listens to, and have none. */
static uint16_t dukky_events_held[256];
#define EVENT_HELD(E) dukky_events_held[((uintptr_t) (E) >> 4 ^ \
		(uintptr_t) (E) >> 12) & 255]

void dukky_push_event(duk_context *ctx, dom_event *evt)
{
	/* ... */
	duk_get_global_string(ctx, EVENT_MAGIC);
	/* ... events */
	duk_push_pointer(ctx, evt);
	/* ... events eventptr */
	duk_get_prop(ctx, -2);
	/* ... events event? */
	if (duk_is_object(ctx, -1) && !duk_is_function(ctx, -1)) {
		/* after a dispatch the entry is { __w: WeakRef(wrapper) }:
		 * reuse the wrapper while script still holds it */
		if (duk_get_prop_string(ctx, -1, "__w")) {
			/* ... events entry wref */
			duk_get_prop_string(ctx, -1, "deref");
			duk_dup(ctx, -2);
			if (duk_pcall_method(ctx, 0) != 0) {
				duk_pop(ctx);
				duk_push_undefined(ctx);
			}
			/* ... events entry wref wrapper? */
			duk_remove(ctx, -2);
			duk_remove(ctx, -2);
			/* ... events wrapper? */
			if (!duk_is_undefined(ctx, -1)) {
				/* live again: hold it strongly for this dispatch */
				duk_push_pointer(ctx, evt);
				duk_dup(ctx, -2);
				duk_put_prop(ctx, -4);
				EVENT_HELD(evt)++;
			}
		} else {
			duk_pop(ctx);
		}
	}
	if (duk_is_undefined(ctx, -1)) {
		/* ... events undefined */
		duk_pop(ctx);
		/* ... events */
		duk_push_pointer(ctx, evt);
		if (dukky_create_object(ctx, dukky_event_proto(evt), 1) != DUK_EXEC_SUCCESS) {
			/* ... events err */
			duk_pop(ctx);
			/* ... events */
			duk_push_object(ctx);
			/* ... events eobj[meh] */
		}
		if (html_tap_event.on) {
			/* a tap's event is a PointerEvent or MouseEvent */
			if (duk_get_global_string(ctx, "__nsTapInit")) {
				duk_dup(ctx, -2);
				duk_push_int(ctx, html_tap_event.x);
				duk_push_int(ctx, html_tap_event.y);
				duk_pcall(ctx, 3);
			}
			duk_pop(ctx);
		}
		/* ... events eobj */
		duk_push_pointer(ctx, evt);
		/* ... events eobj eventptr */
		duk_dup(ctx, -2);
		/* ... events eobj eventptr eobj */
		duk_put_prop(ctx, -4);
		EVENT_HELD(evt)++;
		/* ... events eobj */
	}
	/* ... events event */
	duk_replace(ctx, -2);
	/* ... event */
}

static void dukky_push_handler_code_(duk_context *ctx, dom_string *name,
				     dom_event_target *et)
{
	dom_string *onname, *val;
	dom_element *ele = (dom_element *)et;
	dom_exception exc;
	dom_node_type ntype;

	/* If et is NULL, then we're actually dealing with the Window object
	 * which has no default handlers and no way to assign handlers
	 * which aren't directly stored in the HANDLER_MAGIC
	 */
	if (et == NULL) {
		duk_push_lstring(ctx, "", 0);
		return;
	}

	/* The rest of this assumes et is a proper event target and expands
	 * out from there based on the assumption that all valid event targets
	 * are nodes.
	 */
	exc = dom_node_get_node_type(et, &ntype);
	if (exc != DOM_NO_ERR) {
		duk_push_lstring(ctx, "", 0);
		return;
	}

	if (ntype != DOM_ELEMENT_NODE) {
		duk_push_lstring(ctx, "", 0);
		return;
	}

	exc = dom_string_concat(corestring_dom_on, name, &onname);
	if (exc != DOM_NO_ERR) {
		duk_push_lstring(ctx, "", 0);
		return;
	}

	exc = dom_element_get_attribute(ele, onname, &val);
	if ((exc != DOM_NO_ERR) || (val == NULL)) {
		dom_string_unref(onname);
		duk_push_lstring(ctx, "", 0);
		return;
	}

	dom_string_unref(onname);
	duk_push_lstring(ctx, dom_string_data(val), dom_string_byte_length(val));
	dom_string_unref(val);
}

bool dukky_get_current_value_of_event_handler(duk_context *ctx,
					      dom_string *name,
					      dom_event_target *et)
{
	/* Must be entered as:
	 * ... node(et)
	 */
	duk_get_prop_string(ctx, -1, HANDLER_MAGIC);
	/* ... node handlers */
	duk_push_lstring(ctx, dom_string_data(name), dom_string_byte_length(name));
	/* ... node handlers name */
	duk_get_prop(ctx, -2);
	/* ... node handlers handler? */
	if (duk_is_undefined(ctx, -1)) {
		/* ... node handlers undefined */
		duk_pop_2(ctx);
		/* ... node */
		dukky_push_handler_code_(ctx, name, et);
		/* ... node handlercode? */
		if (duk_get_length(ctx, -1) == 0) {
			/* no handler and no onX attribute: the value is null
			 * (not an empty function, compiled for every event) */
			duk_pop(ctx);
			duk_push_null(ctx);
			duk_insert(ctx, -2);
			/* ... null node */
			return true;
		}
		/* TODO: If this is null, clean up and propagate */
		/* ... node handlercode */
		/** @todo This is entirely wrong, but it's hard to get right */
		duk_push_string(ctx, "function (event) {");
		/* ... node handlercode prefix */
		duk_insert(ctx, -2);
		/* ... node prefix handlercode */
		duk_push_string(ctx, "}");
		/* ... node prefix handlercode suffix */
		duk_concat(ctx, 3);
		/* ... node fullhandlersrc */
		duk_push_string(ctx, "internal raw uncompiled handler");
		/* ... node fullhandlersrc filename */
		if (duk_pcompile(ctx, DUK_COMPILE_FUNCTION) != 0) {
			/* ... node err */
			NSLOG(dukky, DEBUG,
			      "Unable to proceed with handler, could not compile");
			duk_pop_2(ctx);
			return false;
		}
		/* ... node handler */
		duk_insert(ctx, -2);
		/* ... handler node */
	} else {
		/* ... node handlers handler */
		duk_insert(ctx, -3);
		/* ... handler node handlers */
		duk_pop(ctx);
		/* ... handler node */
	}
	/* ... handler node */
	return true;
}

static void dukky_generic_event_handler0(dom_event *evt, void *pw);
static void dukky_generic_event_handler1(dom_event *evt, void *pw);

/* deferred microtask checkpoint after parser-driven mutation events */
static void dukky_drain_jobs(void *p)
{
	duk_memory_functions funcs;

	duk_get_memory_functions((duk_context *)p, &funcs);
	if (((jsheap *)funcs.udata)->paused > 0) {
		guit->misc->schedule(500, dukky_drain_jobs, p);
		return;
	}
	/* a new task: its own time budget (left alone, the start time was
	 * that of the last script run, maybe minutes ago, and every promise
	 * job drained here was stopped at once as over the time limit) */
	dukky_reset_start_time((duk_context *)p);
	duk_qjs_run_jobs((duk_context *)p);
}

/* what a DOM listener gets to find its thread by: the thread may be gone
 * before the node is */
static void *dukky_listener_pw(duk_context *ctx)
{
	struct jsthread *t;

	for (t = dukky_threads; t != NULL; t = t->next) {
		if (t->ctx == ctx)
			return (void *) t->serial;
	}
	return NULL;
}

/* The context a listener runs in: that of the page or frame it was made
 * by, or, when that is gone (a frame that listened to the page around it),
 * of the page the node is in, whose own listeners hang on it as well. */
static duk_context *dukky_listener_ctx(dom_event *evt, void *pw)
{
	struct jsthread *t;
	dom_event_target *targ = NULL;
	struct html_content *c;

	for (t = dukky_threads; t != NULL; t = t->next) {
		if (t->serial == (uintptr_t) pw)
			return t->ctx;
	}
	if (dom_event_get_current_target(evt, &targ) != DOM_NO_ERR ||
	    targ == NULL)
		return NULL;
	c = nsweb_node_html((dom_node *) targ);
	dom_node_unref(targ);
	return c != NULL && c->jsthread != NULL ? c->jsthread->ctx : NULL;
}

static void dukky_generic_event_handler(dom_event *evt, void *pw)
{
	duk_context *ctx = dukky_listener_ctx(evt, pw);
	dom_string *name = NULL;
	bool mut = false;

	if (ctx == NULL)
		return;
	pw = ctx;
	if (nsweb_ctx_paused(ctx))
		return;		/* the user stopped the page */
	/* Mutation events fired while no script is running come from the
	 * parser (or other native DOM changes).  Draining promise jobs after
	 * each one ran MutationObserver callbacks once per parsed node, which
	 * made observers that query the whole document quadratic (CNN never
	 * finished loading).  Queue the jobs and drain once the parser has
	 * returned to the main loop, as browsers do per task. */
	if (dom_event_get_type(evt, &name) == DOM_NO_ERR && name != NULL) {
		mut = dom_string_byte_length(name) > 3 &&
			memcmp(dom_string_data(name), "DOM", 3) == 0;
		dom_string_unref(name);
	}
	if (!mut) {
		dukky_generic_event_handler0(evt, pw);
		return;
	}
	duk_qjs_defer_jobs(ctx, 1);
	dukky_generic_event_handler1(evt, pw);
	duk_qjs_defer_jobs(ctx, -1);
	if (duk_qjs_jobs_pending(ctx))
		guit->misc->schedule(0, dukky_drain_jobs, duk_qjs_root(ctx));
}


/* window.event (HTML "current event"): the event being dispatched, for
 * the duration of its listeners, nested dispatches included */
static void dukky_generic_event_handler0(dom_event *evt, void *pw)
{
	duk_context *ctx = (duk_context *)pw;
	duk_get_global_string(ctx, "__nsCurEvent");
	/* ... prev */
	dukky_push_event(ctx, evt);
	duk_put_global_string(ctx, "__nsCurEvent");
	dukky_generic_event_handler1(evt, pw);
	/* ... prev */
	duk_put_global_string(ctx, "__nsCurEvent");
}

static void dukky_generic_event_handler1(dom_event *evt, void *pw)
{
	duk_context *ctx = (duk_context *)pw;
	dom_string *name;
	dom_exception exc;
	dom_event_target *targ;
	dom_event_flow_phase phase;
	duk_uarridx_t idx;
	event_listener_flags flags;

	NSLOG(dukky, DEBUG, "Handling an event in duktape interface...");
	exc = dom_event_get_type(evt, &name);
	if (exc != DOM_NO_ERR) {
		NSLOG(dukky, DEBUG, "Unable to find the event name");
		return;
	}
	NSLOG(dukky, DEBUG, "Event's name is %*s", (int)dom_string_byte_length(name),
	      dom_string_data(name));
	exc = dom_event_get_event_phase(evt, &phase);
	if (exc != DOM_NO_ERR) {
		NSLOG(dukky, WARNING, "Unable to get event phase");
		return;
	}
	NSLOG(dukky, DEBUG, "Event phase is: %s (%d)",
	      phase == DOM_CAPTURING_PHASE ? "capturing" : phase == DOM_AT_TARGET ? "at-target" : phase == DOM_BUBBLING_PHASE ? "bubbling" : "unknown",
	      (int)phase);

	exc = dom_event_get_current_target(evt, &targ);
	if (exc != DOM_NO_ERR) {
		dom_string_unref(name);
		NSLOG(dukky, DEBUG, "Unable to find the event target");
		return;
	}

	/* If we're capturing right now, we skip the 'event handler'
	 * and go straight to the extras
	 */
	if (phase == DOM_CAPTURING_PHASE)
		goto handle_extras;

	/* ... */
	if (dukky_push_node(ctx, (dom_node *)targ) == false) {
		dom_string_unref(name);
		dom_node_unref(targ);
		NSLOG(dukky, DEBUG,
		      "Unable to push JS node representation?!");
		return;
	}
	/* ... node */
	if (dukky_get_current_value_of_event_handler(
		    ctx, name, (dom_event_target *)targ) == false) {
		/* ... */
		goto handle_extras;
	}
	/* ... handler node */
	if (!duk_is_function(ctx, -2)) {
		/* onX set to a non-function: browsers ignore it */
		duk_pop_2(ctx);
		goto handle_extras;
	}
	dukky_push_event(ctx, evt);
	/* ... handler node event */
	dukky_reset_start_time(ctx);
	if (duk_pcall_method(ctx, 1) != 0) {
		/* Failed to run the method */
		/* ... err */
		/* report it, as browsers do, and carry on with the
		 * other listeners */
		dukky_dump_error(ctx);
		duk_pop(ctx);
		/* ... */
		goto handle_extras;
	}
	/* ... result */
	if (duk_is_boolean(ctx, -1) &&
	    duk_to_boolean(ctx, -1) == 0) {
		dom_event_prevent_default(evt);
	}
	duk_pop(ctx);
handle_extras:
	/* ... */
	duk_push_lstring(ctx, dom_string_data(name), dom_string_byte_length(name));
	dukky_push_node(ctx, (dom_node *)targ);
	/* ... type node */
	if (dukky_event_target_push_listeners(ctx, true)) {
		/* Nothing to do */
		duk_pop(ctx);
		goto out;
	}
	/* ... sublisteners */
	duk_push_array(ctx);
	/* ... sublisteners copy */
	idx = 0;
	{
	duk_uarridx_t cidx = 0;	/* write index into the copy */
	while (duk_get_prop_index(ctx, -2, idx)) {
		/* ... sublisteners copy handler */
		duk_get_prop_index(ctx, -1, 1);
		/* ... sublisteners copy handler flags */
		if ((event_listener_flags)duk_to_int(ctx, -1) & ELF_ONCE) {
			duk_dup(ctx, -4);
			/* ... subl copy handler flags subl */
			dukky_shuffle_array(ctx, idx);
			duk_pop(ctx);
			/* ... subl copy handler flags */
			/* the next listener moved down into idx */
		} else {
			idx++;
		}
		duk_pop(ctx);
		/* ... sublisteners copy handler */
		duk_put_prop_index(ctx, -2, cidx++);
		/* ... sublisteners copy */
	}
	}
	/* ... sublisteners copy undefined */
	duk_pop(ctx);
	/* ... sublisteners copy */
	duk_insert(ctx, -2);
	/* ... copy sublisteners */
	duk_pop(ctx);
	/* ... copy */
	idx = 0;
	while (duk_get_prop_index(ctx, -1, idx++)) {
		/* ... copy handler */
		if (duk_get_prop_index(ctx, -1, 2)) {
			/* ... copy handler meh */
			duk_pop_2(ctx);
			continue;
		}
		duk_pop(ctx);
		duk_get_prop_index(ctx, -1, 0);
		duk_get_prop_index(ctx, -2, 1);
		/* ... copy handler callback flags */
		flags = (event_listener_flags)duk_get_int(ctx, -1);
		duk_pop(ctx);
		/* ... copy handler callback */
		/* at the target both kinds run (in the order added) */
		if (((phase == DOM_CAPTURING_PHASE) && !(flags & ELF_CAPTURE)) ||
		    ((phase == DOM_BUBBLING_PHASE) && (flags & ELF_CAPTURE))) {
			duk_pop_2(ctx);
			/* ... copy */
			continue;
		}
		/* ... copy handler callback */
		if (duk_is_function(ctx, -1)) {
			dukky_push_node(ctx, (dom_node *)targ);
			/* ... copy handler callback node */
		} else if (duk_is_object(ctx, -1) &&
			   duk_get_prop_string(ctx, -1, "handleEvent") &&
			   duk_is_function(ctx, -1)) {
			/* an EventListener object: its handleEvent, with
			 * the object as this */
			/* ... copy handler obj handleEvent */
			duk_insert(ctx, -2);
			/* ... copy handler handleEvent obj */
		} else {
			/* neither: nothing to call (browsers report a
			 * missing handleEvent at dispatch, quietly here) */
			if (duk_is_object(ctx, -1))
				duk_pop(ctx);	/* the handleEvent lookup */
			duk_pop_2(ctx);
			/* ... copy */
			continue;
		}
		dukky_push_event(ctx, evt);
		/* ... copy handler callback node event */
		dukky_reset_start_time(ctx);
		if (duk_pcall_method(ctx, 1) != 0) {
			/* Failed to run the method */
			/* ... copy handler err */
			dukky_dump_error(ctx);
			duk_pop_2(ctx);
			/* ... copy */
			continue;
		}
		/* ... copy handler result: ignored, as in browsers (only
		 * on* handlers cancel by returning false) */
		duk_pop_2(ctx);
		/* ... copy */
	}
	duk_pop_2(ctx);
out:
	/* ... */
	dom_node_unref(targ);
	dom_string_unref(name);
}

static void dukky_capture_event_handler(dom_event *evt, void *pw)
{
	dom_event_flow_phase phase;
	if (dom_event_get_event_phase(evt, &phase) == DOM_NO_ERR &&
	    phase == DOM_CAPTURING_PHASE)
		dukky_generic_event_handler(evt, pw);
}

void dukky_register_event_listener_for(duk_context *ctx,
				       struct dom_element *ele,
				       dom_string *name,
				       bool capture)
{
	dom_event_listener *listen = NULL;
	dom_exception exc;

	/* ... */
	if (ele == NULL) {
		/* A null element is the Window object */
		duk_push_global_object(ctx);
	} else {
		/* Non null elements must be pushed as a node object */
		if (dukky_push_node(ctx, (struct dom_node *)ele) == false)
			return;
	}
	/* ... node */
	duk_get_prop_string(ctx, -1, HANDLER_LISTENER_MAGIC);
	/* ... node handlers */
	duk_push_lstring(ctx, dom_string_data(name), dom_string_byte_length(name));
	/* ... node handlers name */
	if (duk_has_prop(ctx, -2)) {
		/* ... node handlers */
		duk_pop_2(ctx);
		/* ... */
		return;
	}
	/* ... node handlers */
	duk_push_lstring(ctx, dom_string_data(name), dom_string_byte_length(name));
	/* ... node handlers name */
	duk_push_boolean(ctx, true);
	/* ... node handlers name true */
	duk_put_prop(ctx, -3);
	/* ... node handlers */
	duk_pop_2(ctx);
	/* ... */
	if (ele == NULL) {
		/* Nothing more to do, Window doesn't register in the
		 * normal event listener flow
		 */
		return;
	}

	/* Otherwise add an event listener to the element */
	exc = dom_event_listener_create(dukky_generic_event_handler,
					dukky_listener_pw(ctx),
					&listen);
	if (exc != DOM_NO_ERR) return;
	/* JS listeners of both kinds share this registration, so listen in
	 * both phases: libdom calls capturing listeners only while capturing
	 * and the others at the target and while bubbling.  The handler picks
	 * the JS listeners for the phase. */
	(void)capture;
	exc = dom_event_target_add_event_listener(ele, name, listen, false);
	if (exc == DOM_NO_ERR) {
		/* libdom also calls capturing listeners at the target; this
		 * one only acts while capturing so targets see one call */
		dom_event_listener *cap = NULL;
		exc = dom_event_listener_create(dukky_capture_event_handler,
						dukky_listener_pw(ctx), &cap);
		if (exc == DOM_NO_ERR) {
			exc = dom_event_target_add_event_listener(
				ele, name, cap, true);
			dom_event_listener_unref(cap);
		}
	}
	if (exc != DOM_NO_ERR) {
		NSLOG(dukky, DEBUG,
		      "Unable to register listener for %p.%*s", ele,
		      (int)dom_string_byte_length(name), dom_string_data(name));
	} else {
		NSLOG(dukky, DEBUG, "have registered listener for %p.%*s",
		      ele, (int)dom_string_byte_length(name), dom_string_data(name));
	}
	dom_event_listener_unref(listen);
}

/* The sub-listeners are a list of {callback,flags} tuples */
/* We return true if we created a new sublistener table */
/* If we're told to not create, but we want to, we still return true */
bool dukky_event_target_push_listeners(duk_context *ctx, bool dont_create)
{
	bool ret = false;
	/* ... type this */
	duk_get_prop_string(ctx, -1, EVENT_LISTENER_JS_MAGIC);
	if (duk_is_undefined(ctx, -1)) {
		/* ... type this null */
		duk_pop(ctx);
		duk_push_object(ctx);
		duk_dup(ctx, -1);
		/* ... type this listeners listeners */
		duk_put_prop_string(ctx, -3, EVENT_LISTENER_JS_MAGIC);
		/* ... type this listeners */
	}
	/* ... type this listeners */
	duk_insert(ctx, -3);
	/* ... listeners type this */
	duk_pop(ctx);
	/* ... listeners type */
	duk_dup(ctx, -1);
	/* ... listeners type type */
	duk_get_prop(ctx, -3);
	/* ... listeners type ??? */
	if (duk_is_undefined(ctx, -1)) {
		/* ... listeners type ??? */
		if (dont_create == true) {
			duk_pop_3(ctx);
			duk_push_undefined(ctx);
			return true;
		}
		duk_pop(ctx);
		duk_push_array(ctx);
		duk_dup(ctx, -2);
		duk_dup(ctx, -2);
		/* ... listeners type sublisteners type sublisteners */
		duk_put_prop(ctx, -5);
		/* ... listeners type sublisteners */
		ret = true;
	}
	duk_insert(ctx, -3);
	/* ... sublisteners listeners type */
	duk_pop_2(ctx);
	/* ... sublisteners */
	return ret;
}

/* Shuffle a duktape array "down" one.  This involves iterating from
 * the index provided, shuffling elements down, until we reach an
 * undefined
 */
void dukky_shuffle_array(duk_context *ctx, duk_uarridx_t idx)
{
	/* ... somearr */
	while (duk_get_prop_index(ctx, -1, idx + 1)) {
		duk_put_prop_index(ctx, -2, idx);
		idx++;
	}
	/* ... somearr undefined */
	/* idx is now the last slot, whose value was copied down: drop it
	 * (upstream deleted idx + 1, which is already empty, so removing a
	 * listener duplicated the last one and the arrays only grew) */
	duk_del_prop_index(ctx, -2, idx);
	duk_pop(ctx);
}


void js_handle_new_element(jsthread *thread, struct dom_element *node)
{
	assert(thread);
	assert(node);
	dom_namednodemap *map;
	dom_exception exc;
	dom_ulong idx;
	dom_ulong siz;
	dom_attr *attr = NULL;
	dom_string *key = NULL;
	dom_string *nodename;
	duk_bool_t is_body = false;

	exc = dom_node_get_node_name(node, &nodename);
	if (exc != DOM_NO_ERR) return;

	if (nodename == corestring_dom_BODY)
		is_body = true;

	dom_string_unref(nodename);

	exc = dom_node_get_attributes(node, &map);
	if (exc != DOM_NO_ERR) return;
	if (map == NULL) return;

	dukky_enter_thread(thread);

	exc = dom_namednodemap_get_length(map, &siz);
	if (exc != DOM_NO_ERR) goto out;

	for (idx = 0; idx < siz; idx++) {
		exc = dom_namednodemap_item(map, idx, &attr);
		if (exc != DOM_NO_ERR) goto out;
		exc = dom_attr_get_name(attr, &key);
		if (exc != DOM_NO_ERR) goto out;
		if (is_body && (
			    key == corestring_dom_onblur ||
			    key == corestring_dom_onerror ||
			    key == corestring_dom_onfocus ||
			    key == corestring_dom_onload ||
			    key == corestring_dom_onresize ||
			    key == corestring_dom_onscroll)) {
			/* This is a forwarded event, it doesn't matter,
			 * we should skip registering for it and later
			 * we will register it for Window itself
			 */
			goto skip_register;
		}
		if (dom_string_length(key) > 2) {
			/* Can be on* */
			const uint8_t *data = (const uint8_t *)dom_string_data(key);
			if (data[0] == 'o' && data[1] == 'n') {
				dom_string *sub = NULL;
				exc = dom_string_substr(
					key, 2, dom_string_length(key),
					&sub);
				if (exc == DOM_NO_ERR) {
					dukky_register_event_listener_for(
						CTX, node, sub, false);
					dom_string_unref(sub);
				}
			}
		}
	skip_register:
		dom_string_unref(key); key = NULL;
		dom_node_unref(attr); attr = NULL;
	}

out:
	if (key != NULL)
		dom_string_unref(key);

	if (attr != NULL)
		dom_node_unref(attr);

	dom_namednodemap_unref(map);

	dukky_leave_thread(thread);
}

void js_event_cleanup(jsthread *thread, struct dom_event *evt)
{
	bool released = true;

	assert(thread);
	if (EVENT_HELD(evt) == 0)
		return;
	dukky_enter_thread(thread);
	/* (the call below is not the page's: it must not run the promise jobs
	 * that dukky_generic_event_handler has put off to the end of the
	 * parser's turn, or observers run for every node parsed) */
	duk_qjs_defer_jobs(CTX, 1);
	/* ... */
	duk_get_global_string(CTX, EVENT_MAGIC);
	/* ... EVENT_MAP */
	/* keep only a weak link: script that kept the event object will
	 * see the same object (and its properties) on the next dispatch */
	if (duk_get_global_string(CTX, "__nsEvRel") &&
	    duk_is_function(CTX, -1)) {
		/* ... EVENT_MAP rel */
		duk_dup(CTX, -2);
		duk_push_pointer(CTX, evt);
		if (duk_pcall(CTX, 2) != 0) {
			/* drop it, as before */
			duk_pop(CTX);
			duk_push_pointer(CTX, evt);
			duk_del_prop(CTX, -2);
		} else {
			released = duk_get_boolean(CTX, -1);
			duk_pop(CTX);
		}
	} else {
		duk_pop(CTX);
		duk_push_pointer(CTX, evt);
		/* ... EVENT_MAP eventptr */
		duk_del_prop(CTX, -2);
	}
	/* ... EVENT_MAP */
	duk_pop(CTX);
	/* ... */
	if (released && EVENT_HELD(evt) > 0)
		EVENT_HELD(evt)--;
	duk_qjs_defer_jobs(CTX, -1);
	dukky_leave_thread(thread);
}

/* exported interface documented in js.h */
int js_touch(jsthread *thread, struct dom_node *node, int phase, int x, int y, int fx, int fy)
{
	int r = 0;

	if (thread == NULL || thread->pending_destroy)
		return 0;
	dukky_enter_thread(thread);
	duk_get_global_string(CTX, "__nsTouch");
	if (duk_is_function(CTX, -1)) {
		if (node == NULL)
			duk_push_null(CTX);
		if (node == NULL || dukky_push_node(CTX, node)) {
			duk_push_int(CTX, phase);
			duk_push_int(CTX, x);
			duk_push_int(CTX, y);
			duk_push_int(CTX, fx);
			duk_push_int(CTX, fy);
			dukky_reset_start_time(CTX);
			if (dukky_pcall(CTX, 6, true) == 0 &&
			    duk_is_number(CTX, -1))
				r = duk_to_int(CTX, -1);
		}
	}
	duk_pop(CTX);
	dukky_leave_thread(thread);
	return r;
}

/* exported interface documented in js.h */
bool js_call_with_node(jsthread *thread, const char *fn, struct dom_node *node)
{
	bool r = false;

	if (thread == NULL || thread->pending_destroy)
		return false;
	dukky_enter_thread(thread);
	duk_get_global_string(CTX, fn);
	if (duk_is_function(CTX, -1) && dukky_push_node(CTX, node)) {
		dukky_reset_start_time(CTX);
		r = dukky_pcall(CTX, 1, true) == 0 &&
			duk_is_boolean(CTX, -1) && duk_get_boolean(CTX, -1);
	}
	duk_pop(CTX);
	dukky_leave_thread(thread);
	return r;
}

/* exported interface documented in js.h */
void js_element_scrolled(jsthread *thread, struct dom_node *node)
{
	if (thread == NULL || thread->pending_destroy)
		return;
	dukky_enter_thread(thread);
	duk_get_global_string(CTX, "__nsFireScroll");
	if (duk_is_function(CTX, -1) && dukky_push_node(CTX, node)) {
		dukky_reset_start_time(CTX);
		(void) dukky_pcall(CTX, 1, true);
	}
	duk_pop(CTX);
	dukky_leave_thread(thread);
}

/* exported interface documented in js.h */
bool js_label_click(jsthread *thread, struct dom_node *control)
{
	bool done = false;

	if (thread == NULL || thread->pending_destroy)
		return false;
	dukky_enter_thread(thread);
	duk_get_global_string(CTX, "__nsLabelClick");
	if (duk_is_function(CTX, -1) && dukky_push_node(CTX, control)) {
		dukky_reset_start_time(CTX);
		(void) dukky_pcall(CTX, 1, true);
		done = true;
	}
	duk_pop(CTX);
	dukky_leave_thread(thread);
	return done;
}

bool js_fire_event(jsthread *thread, const char *type, struct dom_document *doc, struct dom_node *target)
{
	dom_exception exc;
	dom_event *evt;
	dom_event_target *body;

	NSLOG(dukky, DEBUG, "Event: %s (doc=%p, target=%p)", type, doc,
	      target);

	/** @todo Make this more generic, this only handles load and only
	 * targetting the window, so that we actually stand a chance of
	 * getting 3.4 out.
	 */

	if (target != NULL)
		/* Swallow non-Window-targetted events quietly */
		return true;

#ifdef NETSURF_JS_QUICKJS
	if (strcmp(type, "DOMContentLoaded") == 0 ||
	    strcmp(type, "scroll") == 0 || strcmp(type, "resize") == 0) {
		dukky_enter_thread(thread);
		duk_get_global_string(CTX, type[0] == 's' ? "__nsFireScroll" :
				type[0] == 'r' ? "__nsFireResize" :
				"__nsFireReady");
		if (duk_is_function(CTX, -1)) {
			dukky_reset_start_time(CTX);
			(void) dukky_pcall(CTX, 0, true);
		}
		duk_pop(CTX);
		dukky_leave_thread(thread);
		return true;
	}
#endif

	if (strcmp(type, "load") != 0)
		/* Swallow non-load events quietly */
		return true;

	/* Okay, we're processing load, targetted at Window, do the single
	 * thing which gets us there, which is to find the appropriate event
	 * handler and call it.  If we have no event handler on Window then
	 * we divert to the body, and if there's no event handler there
	 * we swallow the event silently
	 */

	exc = dom_event_create(&evt);
	if (exc != DOM_NO_ERR) return true;
	exc = dom_event_init(evt, corestring_dom_load, false, false);
	if (exc != DOM_NO_ERR) {
		dom_event_unref(evt);
		return true;
	}
	dukky_enter_thread(thread);
#ifdef NETSURF_JS_QUICKJS
	/* modern.js: DOMContentLoaded, readyState and addEventListener
	 * listeners on window; window.onload is still run below */
	duk_get_global_string(CTX, "__nsFireLoad");
	if (duk_is_function(CTX, -1)) {
		dukky_reset_start_time(CTX);
		(void) dukky_pcall(CTX, 0, true);
	}
	duk_pop(CTX);
#endif
	/* ... */
	duk_get_global_string(CTX, HANDLER_MAGIC);
	/* ... handlers */
	duk_push_lstring(CTX, "load", 4);
	/* ... handlers "load" */
	duk_get_prop(CTX, -2);
	/* ... handlers handler? */
	if (duk_is_undefined(CTX, -1)) {
		/* No handler here, *try* and retrieve a handler from
		 * the body
		 */
		duk_pop(CTX);
		/* ... handlers */
		exc = dom_html_document_get_body(doc, &body);
		if (exc != DOM_NO_ERR) {
			dom_event_unref(evt);
			dukky_leave_thread(thread);
			return true;
		}
		dukky_push_node(CTX, (struct dom_node *)body);
		/* ... handlers bodynode */
		if (dukky_get_current_value_of_event_handler(
			    CTX, corestring_dom_load, body) == false) {
			/* Unref the body, we don't need it any more */
			dom_node_unref(body);
			/* ... handlers */
			duk_pop(CTX);
			dukky_leave_thread(thread);
			return true;
		}
		/* Unref the body, we don't need it any more */
		dom_node_unref(body);
		/* ... handlers handler bodynode */
		duk_pop(CTX);
	}
	/* ... handlers handler */
	duk_insert(CTX, -2);
	/* ... handler handlers */
	duk_pop(CTX);
	/* ... handler */
	duk_push_global_object(CTX);
	/* ... handler Window */
	dukky_push_event(CTX, evt);
	/* ... handler Window event */
	if (!duk_is_function(CTX, -3)) {
		/* window.onload = null (or another non-function) */
		duk_pop_3(CTX);
		js_event_cleanup(thread, evt);
		dom_event_unref(evt);
		dukky_leave_thread(thread);
		return true;
	}
	dukky_reset_start_time(CTX);
	if (duk_pcall_method(CTX, 1) != 0) {
		/* Failed to run the handler */
		/* ... err */
		dukky_dump_error(CTX);
		duk_pop(CTX);
		/* ... */
		js_event_cleanup(thread, evt);
		dom_event_unref(evt);
		dukky_leave_thread(thread);
		return true;
	}
	/* ... result */
	duk_pop(CTX);
	/* ... */
	js_event_cleanup(thread, evt);
	dom_event_unref(evt);
	dukky_leave_thread(thread);
	return true;
}


/* exported interface documented in dukky.h */
struct dom_document *dukky_frame_document(struct dom_node *element)
{
	struct box *box = NULL;
	struct hlcache_handle *h = NULL;
	struct content *c;

	if (element == NULL ||
	    dom_node_get_user_data(element,
			corestring_dom___ns_key_box_node_data,
			(void *) &box) != DOM_NO_ERR || box == NULL)
		return NULL;
	if (box->iframe != NULL)
		h = browser_window_get_content(box->iframe);
	else if (box->object != NULL)
		h = box->object;
	if (h == NULL || content_get_type(h) != CONTENT_HTML)
		return NULL;
	c = hlcache_handle_get_content(h);
	if (c == NULL)
		return NULL;
	return ((html_content *) c)->document;
}


/* exported interface documented in dukky.h */
duk_ret_t dukky_throw_dom(duk_context *ctx, int err)
{
	static const char *names[] = { "Error", "IndexSizeError",
		"DOMStringSizeError", "HierarchyRequestError",
		"WrongDocumentError", "InvalidCharacterError",
		"NoDataAllowedError", "NoModificationAllowedError",
		"NotFoundError", "NotSupportedError", "InUseAttributeError",
		"InvalidStateError", "SyntaxError",
		"InvalidModificationError", "NamespaceError",
		"InvalidAccessError", "ValidationError", "TypeMismatchError" };
	const char *name;

	if (err <= 0 || err >= (int)(sizeof(names) / sizeof(names[0])))
		return duk_error(ctx, DUK_ERR_ERROR, "DOM error %d", err);
	name = names[err];
	duk_get_global_string(ctx, "__nsDOMErr");
	if (!duk_is_function(ctx, -1))
		return duk_error(ctx, DUK_ERR_ERROR, "%s", name);
	duk_push_string(ctx, name);
	duk_call(ctx, 1);
	return duk_qjs_throw_top(ctx);
}
