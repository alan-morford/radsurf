/*
 * Copyright 2026 NetSurf webOS port contributors
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 */

/**
 * \file
 * HP/Palm webOS (TouchPad) platform glue for the framebuffer frontend.
 */

#ifndef NETSURF_FB_WEBOS_H
#define NETSURF_FB_WEBOS_H

#ifdef __webos__
/** plot_font_style flag selecting the system UI face (Prelude) */
#define FONTF_WEBOS_UI 0x80
/** pixel height of toolbar text */
#define WEBOS_UI_FONT_PX 16
/** selected text background in the address pill (0xAABBGGRR) */
#define WEBOS_SELECT_COLOUR 0xFF66FEFE /* yellow, as webOS selections */
/** text caret colour */
#define WEBOS_CARET_COLOUR 0xFFFFC070
#else
#define WEBOS_SELECT_COLOUR 0xFFF0C8A0
#define WEBOS_CARET_COLOUR 0xFF0000FF
#endif

#ifdef __webos__

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <libnsfb.h>

/** writable per-user directory (bind mounted rw into the PDK jail) */
#define WEBOS_USER_DIR "/media/internal/.netsurf"
/**
 * Path of a file or directory that is private to the app: in its own
 * folder, which is encrypted and not on the drive a computer sees over USB
 * (WEBOS_USER_DIR is).  App updates keep it.  Falls back to WEBOS_USER_DIR.
 * Returns a string that stays valid for "" , "Cookies" and "storage".
 */
const char *webos_private_path(const char *name);
/** screen y of the top of the system keyboard (it overlays the app) */
#define WEBOS_KEYBOARD_TOP webos_keyboard_top()

/** where downloads are saved */
#define WEBOS_DOWNLOAD_DIR "/media/internal/downloads"

/**
 * Early platform setup: log redirection, working directory, launch
 * parameter parsing (removes the JSON launch argument from argv).
 */
void webos_early_init(int *argc, char **argv);

/** URL passed in the launch parameters or NULL */
const char *webos_launch_url(void);

/** Is webos_launch_url() words to search for rather than an address? */
bool webos_launch_search(void);

/** Initialise PDL; must be called before SDL is initialised. */
void webos_pdl_init(void);

/** Text entry focus changed; show/hide the system keyboard. */
void webos_keyboard_want(bool want);

/** Put the keyboard away: a page starts to load. */
void webos_keyboard_dismiss(void);

/* the caret is being put back after a new layout: not a user action */
extern bool webos_caret_restoring;

/** last SDL call/main loop stage (libnsfb), for hang diagnosis */
extern const char * volatile nsfb_webos_stage;
extern volatile unsigned nsfb_webos_present_gate_ms;

/* ---- webOS style chrome (webos_chrome.c) ---- */

/** font file for the browser chrome */
#define WEBOS_UI_FONT "/usr/share/fonts/Prelude-Medium.ttf"

/** height of the action bar */
#define WEBOS_TOOLBAR_HEIGHT 54
/** address pill geometry within the action bar */
#define WEBOS_PILL_Y 12
#define WEBOS_PILL_H 30
/* the address bar widget reaches under its pill, for selection arrows */
#define WEBOS_URL_H (WEBOS_TOOLBAR_HEIGHT - WEBOS_PILL_Y - 1)
/* selection arrows, as the webOS browser's */
#define WEBOS_HANDLE_COLOUR 0xFFD96F1E /* 0xAABBGGRR: #1E6FD9 */
/* address pill extent, and the three stock buttons right of it (share,
 * new card, bookmarks), as laid out in the webOS 3 browser */
#define WEBOS_PILL_LEFT 165	/* after back, forward and home */
#define WEBOS_PILL_RIGHT 167
#define WEBOS_CHROME_BUTTON_W 50
#define WEBOS_CHROME_BUTTONS_X 153	/* from the right edge */
#define WEBOS_PILL_RADIUS 8.5f
/** widget background meaning "paint the chrome under me" (alpha 0) */
#define FBTK_CHROME_BG 0x00C0FFEE

/** paint the action bar background (gradient, pill, progress) in box */
void webos_chrome_paint(nsfb_t *nsfb, const nsfb_bbox_t *box);
/** horizontal extent of the address pill */
void webos_chrome_pill(int *x0, int *x1);
/** set the screen width the chrome is laid out for */
void webos_chrome_set_width(int width);

/**
 * Set up the popup bubble painted for FBTK_CHROME_BG widgets inside it:
 * body (x0,y0)-(x1,y1) with a pointer at ax below (down) or above it,
 * and item separators at the given x positions. Snapshots the screen
 * under it, so call before creating the widgets.
 */
void webos_bubble_set(nsfb_t *nsfb, int x0, int y0, int x1, int y1,
		      int ax, bool down, const int *seps, int nsep);
void webos_bubble_clear(void);
/** height of the bubble's pointer */
int webos_bubble_arrow(void);
/** set load progress 0..1, or <0 to hide; true if a redraw is needed */
bool webos_chrome_set_progress(float progress);

struct fbtk_bitmap;
/** glowing variant of a toolbar image, or NULL if it has none */
struct fbtk_bitmap *webos_pressed_image(struct fbtk_bitmap *image);

/** Enable debug input injection if requested. */
void webos_debug_init(void);

/** User asked for the keyboard to be toggled. */
void webos_keyboard_toggle(void);

/** top of the system keyboard in our co-ordinates */
int webos_keyboard_top(void);
void webos_set_screen_height(int h);
/** the keyboard was shown or hidden by the system / user */
void webos_keyboard_state(bool shown);

/** the user did something: a page that loads now keeps the screen on */
void webos_gui_user_active(void);

/* hybrid (Enyo app + plugin) bridge */
void webos_js_init(void);
void webos_js_poll(void);
void webos_js_call(const char *fn, const char *arg);
/** write the files for a report about the page url, and have the card mail it */
void webos_report(const char *url);

/* downloads to /media/internal/downloads (webos_download.c) */
extern struct gui_download_table *webos_download_table;
bool webos_is_hybrid(void);

/**
 * Show a page dialog (kind "alert", "confirm" or "prompt") in the hybrid
 * app and wait for the user. Returns false if it could not be shown;
 * otherwise *out is the entered text ("" for alert/confirm) on OK, or
 * NULL on cancel.
 */
bool webos_js_dialog(const char *kind, const char *msg, const char *def,
		     char **out);
/** read the user's saved preferences (after the defaults) */
void webos_user_options(void);

/* provided by gui.c for the bridge */
void webos_gui_navigate(const char *url);

/** Search the web for some words, whatever they look like. */
void webos_gui_search(const char *text);

/** reload the Home page (and the data it loads), if it is showing */
void webos_gui_reload_start(void);

/** the Home page's HTML, to be freed, or NULL */
char *webos_start_page(size_t *len);
/** call cb with the address and title ("" if unknown) of each bookmark */
void webos_bookmarks_each(void (*cb)(const char *url, const char *title));
/** is the page on screen on its way to the Home page */
bool webos_gui_wants_start(void);
/** the same, until its icons are there too (two seconds at most) */
bool webos_gui_start_loading(void);
/** the width pages are laid out for */
int webos_gui_page_width(void);

/** the Shift / Ctrl keys held when the key being handled was pressed, as
 * fbtk_modifier_type bits: widgets track them from their own key events,
 * which miss a release when the focus moves while a key is held */
int webos_key_mods(void);

/** the character the key being handled types, or -1; code is its nsfb code */
int webos_key_char(int code);

/** the text typed that waits to be handled ('\b' for a backspace), left
 * queued; returns its length */
int webos_waiting_keys(char *buf, int max);

struct hlcache_handle;
/** keep the site's favicon for the Home page (page: the page's url) */
void webos_save_favicon(const char *page, struct hlcache_handle *icon);

/** whether a tap at x,y is on back/forward (when usable), stop or reload */
bool webos_gui_toolbar_nav_hit(int x, int y);

/** whether the address bar has the input focus */
bool webos_gui_url_focused(void);

/** raise or lower the keyboard as last wanted (a scheduled callback) */
void webos_keyboard_apply(void *p);
void webos_gui_paste(const char *text);

/** the card looks whether the clipboard has anything ("pasteLook"): the key
 * the system pastes with is not for the page */
void webos_gui_paste_look(void);
void webos_gui_reload(bool all);
void webos_gui_toggle_site_js(void);
/** ask the site showing for its mobile pages, or no longer */
void webos_gui_toggle_site_mobile(void);

/** let the adverts of the site showing through, or no longer */
void webos_gui_toggle_site_ads(void);
void webos_gui_site_refresh(void);
void webos_gui_reader(void);

/** Find in Page.  text: what to find ("" ends it); how: "new" (from what is
 * on screen on), "next" or "prev" */
void webos_gui_find(const char *text, const char *how);

/** a private card: what it does is not kept.  It starts without cookies,
 * history or stored site data, and writes none to disk, nor any other
 * record of the pages: caches, icons, site lists, logs. */
extern bool webos_private;

/** what a new card shows: the Home page, or a private card's own */
const char *webos_start_url(void);

/** remove the page files a private card made (at start and exit) */
void webos_private_sweep(void);

/** the page the Home button opens, or "" for RadSurf's own Home page */
const char *webos_home_page(void);

struct dom_node;
/** ask the user for files for a file input (the card shows webOS's picker) */
void webos_pick_files(struct dom_node *input);

/** the video the user last started (webos_video.c) */
enum webos_video_state {
	WEBOS_VIDEO_IDLE,	/* none, or the user is back from it */
	WEBOS_VIDEO_CHECKING,
	WEBOS_VIDEO_PLAYING,
	WEBOS_VIDEO_FAILED
};

/** Play a video in webOS's Video Player, if it can be played. */
void webos_video_play(const char *url, const char *title,
		const char *referer);
/** why the player cannot show the MP4 with this index, or NULL */
const char *webos_video_unplayable(const uint8_t *b, size_t n);

struct nsurl;
/** Serve the stream of an HLS playlist to the player: ready gets the local
 * address, or NULL and the reason (webos_relay.c) */
void webos_relay_start(struct nsurl *url, struct nsurl *referer, bool sound,
		void (*ready)(const char *url, const char *why));
void webos_relay_stop(void);
/** how long the stream being served is, in seconds; < 0: not known, live */
double webos_relay_length(void);

/** text into a JSON string at out + o; the new o */
size_t webos_json_put(char *out, size_t o, size_t size, const char *s);

/** a page's sound (webos_audio.c); an id is the page's name for one */
enum webos_audio_state {
	WEBOS_AUDIO_NONE = 0,
	WEBOS_AUDIO_LOADING,
	WEBOS_AUDIO_PLAYING,
	WEBOS_AUDIO_PAUSED
};
struct html_content;
struct dom_node;
/** whether the last sound was this page's: it may go on without a tap */
bool webos_audio_owned(struct html_content *c);
/** whether there is a sound of another page */
bool webos_audio_busy(struct html_content *c);
/** pieces: it is an HLS playlist; hold: only load it, to "resume" later */
void webos_audio_play(struct html_content *c, struct dom_node *node,
		unsigned int id, const char *url, const char *referer,
		bool pieces, double at, double volume, bool hold);
/** "pause", "resume", "seek", "volume" or "stop" */
void webos_audio_command(struct html_content *c, unsigned int id,
		const char *cmd, double value);
/** the card says "id what time length" */
void webos_audio_told(const char *text);
/** something else will be heard */
void webos_audio_interrupt(void);
void webos_audio_closed(struct html_content *c);
/** what is known of the sound of an element */
enum webos_audio_state webos_audio_look(struct dom_node *n, double *t,
		double *dur);
enum webos_video_state webos_video_status(void);

/** Tell the user something about a video. */
void webos_video_message(const char *text);

/** The card is in front again, or the player did not start. */
void webos_video_back(bool failed);

/** whether the on screen keyboard is showing */
bool webos_keyboard_up(void);

/** Is the on screen keyboard there, going by the system?  (webos_keyboard_up:
 * was it asked for.  With a keyboard connected it does not come.) */
bool webos_keyboard_over(void);

/** (gui.c) The on screen keyboard came or went */
void webos_gui_keyboard_over(void);
void webos_gui_report(void);

/** save the image the hold menu was opened on into dir ("saveImage") */
void webos_gui_save_image(const char *dir, const char *op);

/** an item of the card's edit menu was chosen ("editMenu") */
void webos_gui_edit_menu(const char *key);

/** fill a saved login in on the page showing, if it is still origin's */
void webos_gui_login_fill(const char *origin, const char *user,
		const char *pass);

/** a page finished loading: tell the app (history, share) */
void webos_page_loaded(const char *url, const char *title);

/**
 * Tell the card that a bot check (Cloudflare's) is not letting this page
 * through: it offers the link to open elsewhere (QR code, share).
 */
void webos_cf_blocked(const char *url, const char *title);

/** which NetSurf card this process is: 0 for the first */
extern int webos_instance;

/** stop download number id (as reported to the app) */
void webos_download_cancel(int id);
struct browser_window;
bool webos_reader_open(struct browser_window *bw);
/* is this address a reader view page */
bool webos_reader_is_page(struct nsurl *url);

#endif
/**
 * Whether a page script's scroll to the top should be ignored: the user has
 * scrolled this page and has not tapped or typed in the last 5 seconds.
 */
bool webos_ignore_script_scroll_to_top(void);

/** kinds of queued input, see webos_peek_input */
enum webos_input_kind {
	WEBOS_INPUT_NONE,	/**< nothing queued */
	WEBOS_INPUT_MOVE,	/**< first finger moved */
	WEBOS_INPUT_DOWN,	/**< first finger down */
	WEBOS_INPUT_UP,		/**< first finger lifted */
	WEBOS_INPUT_KEY,	/**< a key; *x is its nsfb code */
	WEBOS_INPUT_OTHER	/**< anything else (second finger...) */
};

/**
 * Look at the next queued input event without taking it.
 * \param x, y receive the position of a finger event
 */
enum webos_input_kind webos_peek_input(int *x, int *y);

/**
 * Whether a URL is the app's start page (res/welcome.html), which shows an
 * empty address bar and is left out of history.
 */
bool webos_is_start_page(const char *url);

/** a finger went down anywhere (closes the card's edit bar) */
void webos_touch_down_hook(void);

/** Nearly out of memory: close the page under an opened window (window.open) */
void webos_gui_drop_covered(void);

#endif
