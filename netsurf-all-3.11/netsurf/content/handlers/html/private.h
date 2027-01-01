/*
 * Copyright 2004 James Bursa <bursa@users.sourceforge.net>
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
 * Private data for text/html content.
 */

#ifndef NETSURF_HTML_PRIVATE_H
#define NETSURF_HTML_PRIVATE_H

#include <dom/bindings/hubbub/parser.h>

#include "netsurf/types.h"
#include "content/content_protected.h"
#include "content/handlers/css/utils.h"


struct gui_layout_table;
struct scrollbar_msg_data;
struct content_redraw_data;
struct selection;

typedef enum {
	HTML_DRAG_NONE,			/** No drag */
	HTML_DRAG_SELECTION,		/** Own; Text selection */
	HTML_DRAG_SCROLLBAR,		/** Not own; drag in scrollbar widget */
	HTML_DRAG_TEXTAREA_SELECTION,	/** Not own; drag in textarea widget */
	HTML_DRAG_TEXTAREA_SCROLLBAR,	/** Not own; drag in textarea widget */
	HTML_DRAG_CONTENT_SELECTION,	/** Not own; drag in child content */
	HTML_DRAG_CONTENT_SCROLL	/** Not own; drag in child content */
} html_drag_type;

/**
 * For drags we don't own
 */
union html_drag_owner {
	bool no_owner;
	struct box *content;
	struct scrollbar *scrollbar;
	struct box *textarea;
};

typedef enum {
	HTML_SELECTION_NONE,		/** No selection */
	HTML_SELECTION_TEXTAREA,	/** Selection in one of our textareas */
	HTML_SELECTION_SELF,		/** Selection in this html content */
	HTML_SELECTION_CONTENT		/** Selection in child content */
} html_selection_type;

/**
 * For getting at selections in this content or things in this content
 */
union html_selection_owner {
	bool none;
	struct box *textarea;
	struct box *content;
};

typedef enum {
	HTML_FOCUS_SELF,		/**< Focus is our own */
	HTML_FOCUS_CONTENT,		/**< Focus belongs to child content */
	HTML_FOCUS_TEXTAREA		/**< Focus belongs to textarea */
} html_focus_type;

/**
 * For directing input
 */
union html_focus_owner {
	bool self;
	struct box *textarea;
	struct box *content;
};

/**
 * Data specific to CONTENT_HTML.
 */
typedef struct html_content {
	struct content base;

	dom_hubbub_parser *parser; /**< Parser object handle */
	bool parse_completed; /**< Whether the parse has been completed */
	bool conversion_begun; /**< Whether or not the conversion has begun */

	/** Document tree */
	dom_document *document;
	/** Quirkyness of document */
	dom_document_quirks_mode quirks;

	/** Encoding of source, NULL if unknown. */
	char *encoding;
	/** Source of encoding information. */
	dom_hubbub_encoding_source encoding_source;

	/** Base URL (may be a copy of content->url). */
	struct nsurl *base_url;
	/** Base target */
	char *base_target;

	/** Content has been aborted in the LOADING state */
	bool aborted;

	/** Whether a meta refresh has been handled */
	bool refresh;

	/** Whether a layout (reflow) is in progress */
	bool reflowing;

	/** Whether an initial layout has been done */
	bool had_initial_layout;
	/** containers queried by stylesheets, or NULL */
	struct html_cq *cq;
	/** a relayout for objects that arrived is scheduled */
	bool object_reformat_pending;

#ifdef __webos__
	/** a layout rebuild after a document change is scheduled */
	bool webos_rebox_pending;
	/** when the first box conversion started (ms, monotonic) */
	uint64_t webos_conv_start;
	unsigned int webos_conv_ms;	/**< until its end */
	/** closed (no longer shown in a window): scripts, fetch callbacks
	 * and layout rebuilds stop */
	bool webos_closed;
	/** the user stopped the page (html_webos_pause()): scripts, their
	 * timers and responses, and layout rebuilds are held */
	bool webos_paused;
	/** what is to be made up for when it goes on */
	bool webos_paused_layout, webos_paused_scripts;
	/** count of DOM changes, and the count the box tree was built at:
	 * box styles are current only while they are equal */
	unsigned int dom_generation;
	/** bumped on every DOM insertion, removal and attribute change
	 * (selector result caches in JavaScript key on it) */
	unsigned int mut_generation;
	/** async/defer script fetches in flight: counted in base.active but
	 * they do not hold back the first render */
	unsigned int webos_script_fetches;
	/** deferred scripts and DOMContentLoaded wait for the first paint */
	bool webos_dcl_pending;
	bool webos_post_paint_started;
	unsigned int webos_rebox_css_wait;	/**< ms waited for sheets */
	/** getComputedStyle's selection context while <style>s are pending,
	 * kept while dom_generation == sync_gen */
	struct css_select_ctx *sync_ctx;
	struct css_stylesheet **sync_temps;
	unsigned int sync_ntemps;
	/** a big one of those is kept while its text is the same */
	struct css_stylesheet *sync_big;
	uint32_t sync_big_len, sync_big_hash;
	unsigned int sync_gen;
	unsigned int sync_nsheets; /**< stylesheet_count it was made with */
	unsigned int box_generation;
	/** the window's load event has been fired */
	bool load_fired;
	/** ms spent waiting for iframes before firing load */
	unsigned int load_wait_ms;
	/** iframe/object elements waiting for their load event */
	struct dom_node **frame_load_nodes;
	/** queued script element load/error events (low bit set: error) */
	uintptr_t *script_evts;
	unsigned int script_evt_count;
	unsigned int frame_load_count;
	/** time the last layout rebuild took, ms */
	unsigned int webos_rebox_ms;
	/** The next rebuild selects every style again: more changed than what
	 * enum dom_style_bits tells of */
	bool webos_restyle_all;
	/** Styles are being taken over from the last rebuild where the nodes
	 * still have them */
	bool webos_restyle_part;
	bool webos_shadow;	/**< it has shadow trees: all is selected again */
	bool webos_custom;	/**< its scripts define custom elements */
	bool webos_restyle_cq;	/**< a container's size changed */
	uint32_t webos_restyle_key;	/**< the viewport styles are for */
	struct css_stylesheet **webos_restyle_sheets;	/**< and the sheets */
	unsigned int webos_restyle_nsheets;
	struct nscss_has *webos_has;	/**< see css/select.c */
	/** number of layout rebuilds done */
	unsigned int webos_rebox_count;
	/** where the viewport of the fixed boxes is in the page (css px), and
	 * by how much the boxes of the current layout are moved for it */
	int webos_fixed_x, webos_fixed_y;
	int webos_fixed_ax, webos_fixed_ay;
	int webos_scrolled_x, webos_scrolled_y;	/**< last "scroll" event */
	unsigned int webos_rebox_retries;
	/** box trees replaced while a script ran: what called the script
	 * may still hold boxes of theirs, so they go when it is over */
	int *webos_old_trees;
	/** a script asked for the layout now running */
	bool webos_script_layout;
	/** ms of layout scripts may still ask for, and when last topped up */
	int webos_script_ms;
	uint64_t webos_script_t;
	/** the tap the budget was last waived for */
	uint64_t webos_script_tap;
	/** ms spent on layouts while the page is parsed; no more of them */
	unsigned int webos_early_ms, webos_early_last;
	bool webos_early_off;
	/** scroll offsets of scrolling boxes, kept across a rebox and put
	 * back when the new box's scrollbars are made */
	struct html_webos_scroll {
		struct dom_node *node;
		int x, y;
	} *webos_scroll;
	unsigned int webos_scroll_n;
	/** elements scrolled, not told so yet ("scroll" events) */
	struct dom_node *webos_scrolled_el[8];
	/** touch hover: the element last tapped; whether hovering it
	 * revealed content (a later tap elsewhere hides it again) */
	struct dom_node *hover_node;
	bool hover_revealed;
	/** when the user last tapped the page (monotonic ms): changes that
	 * follow it are its answer and are shown at once, not throttled */
	uint64_t webos_tap_ms;
	/** when a script last opened a window: one for each tap or key */
	uint64_t webos_popup_ms;
	/** scripts of the page want to know of a finger that moves */
	bool webos_touchy;
	/** the focused element (document.activeElement; NULL: the body),
	 * a reference; focus events not yet fired: the element focus left
	 * (a reference, may be NULL) and the value focus found, for change */
	struct dom_node *webos_focus_node;
	struct dom_node *webos_focus_from;
	bool webos_focus_queued;
	bool webos_focus_firing;
	char *webos_focus_value;
	/** when the user last pressed a key (monotonic ms) */
	uint64_t webos_key_ms;
	/** letters typed faster than the page handles them: they have had
	 * their keydown and keypress and go in together, with one input
	 * event (html_webos_typed_flush) */
#define HTML_TYPED_MAX 24
	uint32_t webos_typed[HTML_TYPED_MAX];
	int webos_typed_n;
	dom_node *webos_typed_node;	/**< had the key events (reference) */
	unsigned int webos_key_cost;	/**< ms the page needs for a key */
	bool webos_key_behind;		/**< more keys waited after the last */
	unsigned int webos_key_took;	/**< ms in the page for the last key */
	char webos_key_now;		/**< being handled, not in the text yet */
#endif

	/** Whether scripts are enabled for this content */
	bool enable_scripting;

	/* Title element node */
	dom_node *title;

	/** A talloc context purely for the render box tree */
	int *bctx;
	/** A context pointer for the box conversion, NULL if no conversion
	 * is in progress.
	 */
	void *box_conversion_context;
	/** Box tree, or NULL. */
	struct box *layout;
	/** Document background colour. */
	/** the root element has color-scheme: dark */
	bool dark_canvas;
	colour background_colour;

	/** Font callback table */
	const struct gui_layout_table *font_func;

	/** Number of entries in scripts */
	unsigned int scripts_count;
	/** Scripts */
	struct html_script *scripts;
	/** javascript thread in use */
	struct jsthread *jsthread;

	/** Number of entries in stylesheet_content. */
	unsigned int stylesheet_count;
	/** Stylesheets. Each may be NULL. */
	struct html_stylesheet *stylesheets;
	/**< Style selection context */
	css_select_ctx *select_ctx;
	/** shadow trees' stylesheets, or NULL (see html/shadow.h) */
	struct html_shadow *shadow;
	/**< Style selection media specification */
	css_media media;
	/** CSS length conversion context for document. */
	css_unit_ctx unit_len_ctx;
	/**< Universal selector */
	lwc_string *universal;

	/** Number of entries in object_list. */
	unsigned int num_objects;
	/** List of objects. */
	struct content_html_object *object_list;
	/** Forms, in reverse order to document. */
	struct form *forms;
	/** Hash table of imagemaps. */
	struct imagemap **imagemaps;

	/** Browser window containing this document, or NULL if not open. */
	struct browser_window *bw;

	/** Frameset information */
	struct content_html_frames *frameset;

	/** Inline frame information */
	struct content_html_iframe *iframe;

	/** Content of type CONTENT_HTML containing this, or NULL if not an
	 * object within a page. */
	struct html_content *page;

	/** Current drag type */
	html_drag_type drag_type;
	/** Widget capturing all mouse events */
	union html_drag_owner drag_owner;

	/** Current selection state */
	html_selection_type selection_type;
	/** Current selection owner */
	union html_selection_owner selection_owner;

	/** Current input focus target type */
	html_focus_type focus_type;
	/** Current input focus target */
	union html_focus_owner focus_owner;

	/** HTML content's own text selection object */
	struct selection *sel;

	/**
	 * Open core-handled form SELECT menu, or NULL if none
	 *  currently open.
	 */
	struct form_control *visible_select_menu;

} html_content;

/**
 * Render padding and margin box outlines in html_redraw().
 */
extern bool html_redraw_debug;


/* in html/html.c */

/**
 * redraw a box
 *
 * \param htmlc HTML content
 * \param box The box to redraw.
 */
void html__redraw_a_box(html_content *htmlc, struct box *box);


/**
 * Complete conversion of an HTML document
 *
 * \param htmlc Content to convert
 */
void html_finish_conversion(html_content *htmlc);

#ifdef __webos__
/**
 * The document changed after layout (scripts, late stylesheets): schedule
 * a rebuild of the box tree so the change shows.
 */
void html_webos_document_changed(html_content *htmlc);

/**
 * As html_webos_document_changed, for changes that enum dom_style_bits (or
 * the state of a form control) tells all about: only the styles these can
 * affect are selected again.
 */
void html_webos_tree_changed(html_content *htmlc);
/** Rebuild the box tree and lay it out now; false if it could not run. */
bool html_webos_rebox_sync(html_content *htmlc);
/** a script measures: lay the page out first if it changed since the last
 * time (unless that would take too much time altogether) */
void html_webos_layout_for_script(html_content *htmlc);
/**
 * A script measures before the page has a layout: lay out what there is of the
 * document, and call told while that layout stands.  Nothing of it is kept.
 *
 * \return false if it could not run, or would have taken too long
 */
bool html_webos_measure_early(html_content *c, void (*told)(html_content *c));
/** such a layout is being made */
extern bool html_webos_measuring;
/** its boxes have taken too long; called for each element.  (Once they are made
 * the layout is not stopped any more: one left half done is not safe to use.) */
bool html_webos_measure_over(void);
/** the focused element changes (n NULL: the body); events fire now or soon */
void html_webos_set_focus_node(html_content *c, struct dom_node *n, bool now);
/** fire focus events not yet fired */
void html_webos_focus_flush(html_content *c);

/** the letters held back go into the text control now */
void html_webos_typed_flush(html_content *c);

/** drop them (the page goes away) */
void html_webos_typed_free(html_content *c);

/**
 * The capital for a letter that starts a sentence (assist.c), else the key
 * itself.
 *
 * \param tail	letters typed that are not in the text yet
 * \param n	how many
 * \param typed	it is being typed now, not just shown ahead of time
 */
uint32_t html_webos_autocap(html_content *c, const char *tail, int n,
		uint32_t key, bool typed);
/** Backspace: take back a correction just made.  False if there is none, and
 * the key does what it always does */
bool html_webos_assist_delete(html_content *c);
/** A key went into the text control in focus: a word may be finished */
void html_webos_assist_typed(html_content *c, uint32_t key);
/** The content goes: nothing is to come back to it */
void html_webos_assist_forget(html_content *c);
/** a user action (tap or key) happened in the last second */
bool html_webos_user_active(html_content *c);

/** The box of what a tap at (x, y) would be for: a link, a button, anything
 * made to be tapped.  False when there is nothing of the kind. */
bool html_webos_tap_rect(struct content *c, struct browser_window *bw,
		int x, int y, struct rect *r);
/** A finger that moves over the page, content co-ordinates.
 *
 * \param phase -1: is there a script that wants to know (no script is run);
 *              0: the drag starts at (fx, fy) and is at (x, y) now; 1: it
 *              moves; 2: it ends; 3: it is a scroll after all
 * \param frame for -1 and 0, updated to the frame it is in
 * \return -1, 0: 0 nobody wants it, 1 the page takes it, 2 the page listens
 *         but leaves the scrolling to us */
int html_webos_touch(struct content *c, struct browser_window *bw, int phase,
		int x, int y, int fx, int fy, struct browser_window **frame);
/** the key of a script element's "async was set to false" (user data) */
struct dom_string *html_script_ordered_key(void);
/** the content goes: drop focus state, fire nothing */
void html_webos_focus_free(html_content *c);

/**
 * Should the page's timer and fetch callbacks wait?  True while the first
 * box conversion runs (for at most a few seconds): the page shows first,
 * and scripts then see real geometry rather than an empty layout.
 */
bool html_webos_defer_scripts(html_content *htmlc);

/**
 * The user stopped the page (or it goes on again).  Nothing of the page runs
 * by itself any more, so that it scrolls well whatever its scripts were up
 * to.  All of it is held rather than dropped: libraries wait for the timers
 * they set, and would never draw again without them.
 */
void html_webos_pause(struct content *c, bool pause);

/** how often to see if a stopped page goes on */
#define HTML_PAUSED_MS 500

/** number of pages that are stopped */
extern unsigned int html_webos_paused_n;
void html_webos_ensure_dims(html_content *htmlc);

struct box;
/** Fire the load event once iframes have loaded too (call when done). */
void html_load_event_begin(html_content *htmlc);
void html_frame_load_queue(html_content *htmlc, struct dom_node *node);
/** The colour of the caret last placed (for the frontend, which draws it) */
extern colour html_webos_caret_colour;
/** Whether it is in something that does not scroll with the page */
extern bool html_webos_caret_fixed;
/** How far html_webos_scrolled moved the box the caret is in: the front end
 * takes the caret along */
extern int html_webos_caret_dx, html_webos_caret_dy;
/** Set both, for a caret in the text control of box */
void html_webos_caret_note(const struct box *box);

/** An iframe came into the page: one without an address has its (empty)
 * document at once, and its load event is due */
void html_frame_inserted(struct html_content *htmlc, struct dom_node *node);

void html_load_event_check(void *p);

/** Give a new scrolling box the offsets its node had before a rebox. */
void html_webos_scroll_restore(html_content *c, struct box *box);

/**
 * Where a scrolling box is scrolled to, after moving it if asked.
 *
 * \param c    content
 * \param box  the box (of the current layout)
 * \param x    where to scroll to, or NULL to leave it
 * \param y    where to scroll to, or NULL to leave it
 * \param rx   updated to where it is
 * \param ry   updated to where it is
 * \return false if the box is not one that scrolls
 */
bool html_webos_box_scroll(html_content *c, struct box *box, const int *x,
		const int *y, int *rx, int *ry);

/** a box of the page has been scrolled: its element gets an event */
void html_webos_scrolled_box(html_content *c, struct box *box);

/** only ask whether there is something to scroll (html_scroll_at_point) */
extern bool html_webos_scroll_probe;
#endif


/**
 * Test if an HTML content conversion can begin
 *
 * \param htmlc		html content to test
 * \return true iff the html content conversion can begin
 */
bool html_can_begin_conversion(html_content *htmlc);


/**
 * Begin conversion of an HTML document
 *
 * \param htmlc Content to convert
 */
bool html_begin_conversion(html_content *htmlc);


/**
 * execute some text as a script element
 */
bool html_exec(struct content *c, const char *src, size_t srclen);


/**
 * Attempt script execution for defer and async scripts
 *
 * execute scripts using algorithm found in:
 * http://www.whatwg.org/specs/web-apps/current-work/multipage/scripting-1.html#the-script-element
 *
 * \param htmlc html content.
 * \param allow_defer allow deferred execution, if not, only async scripts.
 * \return NSERROR_OK error code.
 */
nserror html_script_exec(html_content *htmlc, bool allow_defer);


/**
 * Free all script resources and references for a html content.
 *
 * \param htmlc html content.
 * \return NSERROR_OK or error code.
 */
nserror html_script_free(html_content *htmlc);

/**
 * Queue a load (or error) event for an element (a <link> stylesheet),
 * fired from the scheduler like those of scripts.
 */
void html_node_evt_queue(html_content *c, struct dom_node *node, bool err);


/**
 * Check if any of the scripts loaded were insecure
 */
bool html_saw_insecure_scripts(html_content *htmlc);


/**
 * Complete the HTML content state machine *iff* all scripts are finished
 */
nserror html_proceed_to_done(html_content *html);

/**
 * A fetch of the page's finished after it was laid out: when nothing is
 * left loading, move on to DONE.  (Callbacks for late stylesheets and
 * scripts, which do not otherwise get there, call this.)
 */
void html_check_done(html_content *html);


/* in html/redraw.c */
bool html_redraw(struct content *c, struct content_redraw_data *data,
		const struct rect *clip, const struct redraw_context *ctx);


/* in html/redraw_border.c */
bool html_redraw_borders(struct box *box, int x_parent, int y_parent,
		int p_width, int p_height, const struct rect *clip, float scale,
		const struct redraw_context *ctx);


bool html_redraw_inline_borders(struct box *box, struct rect b,
		const struct rect *clip, float scale, bool first, bool last,
		const struct redraw_context *ctx);


/* in html/script.c */
dom_hubbub_error html_process_script(void *ctx, dom_node *node);


/* in html/forms.c */
struct form *html_forms_get_forms(const char *docenc, dom_html_document *doc);

/**
 * The form element a control belongs to, going by the document: a form a
 * script made is not in the content's list of forms.
 * \return the element (the caller unreferences it) or NULL
 */
struct dom_node *html_forms_dom_form(const struct form_control *control);

/**
 * Take a form's action, method, target and charset from the DOM again: what
 * counts is how they are when it is submitted.
 *
 * \param html   content
 * \param form   the form
 * \param button the submit button used, or NULL; its formaction, formmethod,
 *		formenctype and formtarget override the form's
 */
nserror html_forms_refresh(struct html_content *html, struct form *form,
		const struct form_control *button);

/**
 * Submit the form a control is in, when the control has no struct form
 * because a script made the form: asks the page (submit event) first.
 *
 * \param html    content
 * \param control the control
 * \param target  where to load the answer
 * \param button  whether control is the submit button used
 */
nserror html_forms_submit_script_made(struct html_content *html,
		struct form_control *control, struct browser_window *target,
		bool button);
struct form_control *html_forms_get_control_for_node(struct form *forms,
		dom_node *node);


/* in html/css_fetcher.c */
/**
 * Register the fetcher for the pseudo x-ns-css scheme.
 *
 * \return NSERROR_OK on successful registration or error code on failure.
 */
nserror html_css_fetcher_register(void);
nserror html_css_fetcher_add_item(dom_string *data, struct nsurl *base_url,
		uint32_t *key);


/* Events */
/**
 * Construct an event and fire it at the DOM
 *
 */
/* webOS: run deferred scripts / DOMContentLoaded after the first paint */
void html_webos_schedule_post_paint(html_content *c, int ms);
void html_object_reformat_cb(void *p);
/** Relayout the page soon (coalesced). */
void html_object_schedule_reformat(html_content *c);
bool html_css_sheets_settling(html_content *c);

/** is a big new <style> (Gmail adds one of 5 MB) still being parsed?  A
 * browser applies those at once, so the page must not show without it */
bool html_css_big_style_settling(html_content *c);
void html_webos_run_deferred(html_content *c);

bool fire_generic_dom_event(dom_string *type, dom_node *target,
		    bool bubbles, bool cancelable);

/**
 * Construct a keyboard event and fire it at the DOM
 */
bool fire_dom_keyboard_event(dom_string *type, dom_node *target,
		bool bubbles, bool cancelable, uint32_t key);

/* Useful dom_string pointers */
struct dom_string;

extern struct dom_string *html_dom_string_map;
extern struct dom_string *html_dom_string_id;
extern struct dom_string *html_dom_string_name;
extern struct dom_string *html_dom_string_area;
extern struct dom_string *html_dom_string_a;
extern struct dom_string *html_dom_string_nohref;
extern struct dom_string *html_dom_string_href;
extern struct dom_string *html_dom_string_target;
extern struct dom_string *html_dom_string_shape;
extern struct dom_string *html_dom_string_default;
extern struct dom_string *html_dom_string_rect;
extern struct dom_string *html_dom_string_rectangle;
extern struct dom_string *html_dom_string_coords;
extern struct dom_string *html_dom_string_circle;
extern struct dom_string *html_dom_string_poly;
extern struct dom_string *html_dom_string_polygon;
extern struct dom_string *html_dom_string_text_javascript;
extern struct dom_string *html_dom_string_type;
extern struct dom_string *html_dom_string_src;

#endif
