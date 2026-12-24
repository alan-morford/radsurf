#include <string.h>
/*
 * Copyright 2009 Vincent Sanders <vince@simtec.co.uk>
 *
 * This file is part of libnsfb, http://www.netsurf-browser.org/
 * Licenced under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 */

#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <SDL/SDL.h>

#include "libnsfb.h"
#include "libnsfb_event.h"
#include "libnsfb_plot.h"
#include "libnsfb_plot_util.h"

#include "nsfb.h"
#include "surface.h"
#include "palette.h"
#include "plot.h"
#include "cursor.h"

#ifdef __webos__
/* debugging aid: last SDL call made (read from a signal handler) */
const char * volatile nsfb_webos_stage = "init";
/* how long (SDL ms) to hold presents back waiting for SDL_VIDEOEXPOSE: a
 * full screen PDK app can deadlock presenting before it, but a hybrid
 * plugin never gets one, so the frontend lowers this for hybrids */
volatile unsigned nsfb_webos_present_gate_ms = 3000;
/* SDL ms when SDL_SetVideoMode returned: a slow one (Palm's SDL waited
 * out a timeout) means the surface is not ready for a while yet */
static unsigned webos_vm_ticks = 0;
#define STAGE(x) (nsfb_webos_stage = (x))
static void webos_mark_dirty(const nsfb_bbox_t *box);
#else
#define STAGE(x)
#endif

enum nsfb_key_code_e sdl_nsfb_map[] = {
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_BACKSPACE,
    NSFB_KEY_TAB,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_CLEAR,
    NSFB_KEY_RETURN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_PAUSE,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_ESCAPE,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_SPACE,
    NSFB_KEY_EXCLAIM,
    NSFB_KEY_QUOTEDBL,
    NSFB_KEY_HASH,
    NSFB_KEY_DOLLAR,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_AMPERSAND,
    NSFB_KEY_QUOTE,
    NSFB_KEY_LEFTPAREN,
    NSFB_KEY_RIGHTPAREN,
    NSFB_KEY_ASTERISK,
    NSFB_KEY_PLUS,
    NSFB_KEY_COMMA,
    NSFB_KEY_MINUS,
    NSFB_KEY_PERIOD,
    NSFB_KEY_SLASH,
    NSFB_KEY_0,
    NSFB_KEY_1,
    NSFB_KEY_2,
    NSFB_KEY_3,
    NSFB_KEY_4,
    NSFB_KEY_5,
    NSFB_KEY_6,
    NSFB_KEY_7,
    NSFB_KEY_8,
    NSFB_KEY_9,
    NSFB_KEY_COLON,
    NSFB_KEY_SEMICOLON,
    NSFB_KEY_LESS,
    NSFB_KEY_EQUALS,
    NSFB_KEY_GREATER,
    NSFB_KEY_QUESTION,
    NSFB_KEY_AT,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_LEFTBRACKET,
    NSFB_KEY_BACKSLASH,
    NSFB_KEY_RIGHTBRACKET,
    NSFB_KEY_CARET,
    NSFB_KEY_UNDERSCORE,
    NSFB_KEY_BACKQUOTE,
    NSFB_KEY_a,
    NSFB_KEY_b,
    NSFB_KEY_c,
    NSFB_KEY_d,
    NSFB_KEY_e,
    NSFB_KEY_f,
    NSFB_KEY_g,
    NSFB_KEY_h,
    NSFB_KEY_i,
    NSFB_KEY_j,
    NSFB_KEY_k,
    NSFB_KEY_l,
    NSFB_KEY_m,
    NSFB_KEY_n,
    NSFB_KEY_o,
    NSFB_KEY_p,
    NSFB_KEY_q,
    NSFB_KEY_r,
    NSFB_KEY_s,
    NSFB_KEY_t,
    NSFB_KEY_u,
    NSFB_KEY_v,
    NSFB_KEY_w,
    NSFB_KEY_x,
    NSFB_KEY_y,
    NSFB_KEY_z,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_DELETE,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_KP0,
    NSFB_KEY_KP1,
    NSFB_KEY_KP2,
    NSFB_KEY_KP3,
    NSFB_KEY_KP4,
    NSFB_KEY_KP5,
    NSFB_KEY_KP6,
    NSFB_KEY_KP7,
    NSFB_KEY_KP8,
    NSFB_KEY_KP9,
    NSFB_KEY_KP_PERIOD,
    NSFB_KEY_KP_DIVIDE,
    NSFB_KEY_KP_MULTIPLY,
    NSFB_KEY_KP_MINUS,
    NSFB_KEY_KP_PLUS,
    NSFB_KEY_KP_ENTER,
    NSFB_KEY_KP_EQUALS,
    NSFB_KEY_UP,
    NSFB_KEY_DOWN,
    NSFB_KEY_RIGHT,
    NSFB_KEY_LEFT,
    NSFB_KEY_INSERT,
    NSFB_KEY_HOME,
    NSFB_KEY_END,
    NSFB_KEY_PAGEUP,
    NSFB_KEY_PAGEDOWN,
    NSFB_KEY_F1,
    NSFB_KEY_F2,
    NSFB_KEY_F3,
    NSFB_KEY_F4,
    NSFB_KEY_F5,
    NSFB_KEY_F6,
    NSFB_KEY_F7,
    NSFB_KEY_F8,
    NSFB_KEY_F9,
    NSFB_KEY_F10,
    NSFB_KEY_F11,
    NSFB_KEY_F12,
    NSFB_KEY_F13,
    NSFB_KEY_F14,
    NSFB_KEY_F15,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_UNKNOWN,
    NSFB_KEY_NUMLOCK,
    NSFB_KEY_CAPSLOCK,
    NSFB_KEY_SCROLLOCK,
    NSFB_KEY_RSHIFT,
    NSFB_KEY_LSHIFT,
    NSFB_KEY_RCTRL,
    NSFB_KEY_LCTRL,
    NSFB_KEY_RALT,
    NSFB_KEY_LALT,
    NSFB_KEY_RMETA,
    NSFB_KEY_LMETA,
    NSFB_KEY_LSUPER,
    NSFB_KEY_RSUPER,
    NSFB_KEY_MODE,
    NSFB_KEY_COMPOSE,
    NSFB_KEY_HELP,
    NSFB_KEY_PRINT,
    NSFB_KEY_SYSREQ,
    NSFB_KEY_BREAK,
    NSFB_KEY_MENU,
    NSFB_KEY_POWER,
    NSFB_KEY_EURO,
    NSFB_KEY_UNDO,
};

/* keysym to nsfb key; out of range keysyms are unknown */
static enum nsfb_key_code_e sdl_key_map(const SDL_keysym *ks)
{
#ifdef __webos__
	/* the webOS keyboard's cursor tool sends these private codes */
	switch ((int)ks->sym) {
	case 0xE0A0: return NSFB_KEY_UP;
	case 0xE0A1: return NSFB_KEY_DOWN;
	case 0xE0A2: return NSFB_KEY_LEFT;
	case 0xE0A3: return NSFB_KEY_RIGHT;
	default: break;
	}
#endif
	if ((unsigned)ks->sym >= sizeof(sdl_nsfb_map) / sizeof(sdl_nsfb_map[0]))
		return NSFB_KEY_UNKNOWN;
	return sdl_nsfb_map[ks->sym];
}



static void
set_palette(nsfb_t *nsfb)
{
    SDL_Surface *sdl_screen = nsfb->surface_priv;
    SDL_Color palette[256];
    int loop = 0;

    /* Get libnsfb palette */
    nsfb_palette_generate_nsfb_8bpp(nsfb->palette);

    /* Create SDL palette from nsfb palette */
    for (loop = 0; loop < 256; loop++) {
        palette[loop].r = (nsfb->palette->data[loop]      ) & 0xFF;
        palette[loop].g = (nsfb->palette->data[loop] >>  8) & 0xFF;
        palette[loop].b = (nsfb->palette->data[loop] >> 16) & 0xFF;
        palette[loop].unused = 0; /* Suppress valgrind uninitialised values */
    }

    /* Set SDL palette */
    SDL_SetColors(sdl_screen, palette, 0, 256);

}

static bool 
sdlcopy(nsfb_t *nsfb, nsfb_bbox_t *srcbox, nsfb_bbox_t *dstbox)
{
    SDL_Rect src;
    SDL_Rect dst;
    SDL_Surface *sdl_screen = nsfb->surface_priv;
    nsfb_bbox_t allbox;
    struct nsfb_cursor_s *cursor = nsfb->cursor;

    nsfb_plot_add_rect(srcbox, dstbox, &allbox);

    /* clear the cursor if its within the region to be altered */
    if ((cursor != NULL) &&
        (cursor->plotted == true) &&
        (nsfb_plot_bbox_intersect(&allbox, &cursor->loc))) {
        nsfb_cursor_clear(nsfb, cursor);
    }

    src.x = srcbox->x0;
    src.y = srcbox->y0;
    src.w = srcbox->x1 - srcbox->x0;
    src.h = srcbox->y1 - srcbox->y0;
 
    dst.x = dstbox->x0;
    dst.y = dstbox->y0;
    dst.w = dstbox->x1 - dstbox->x0;
    dst.h = dstbox->y1 - dstbox->y0;
 
#ifdef __webos__
    /* Palm's SDL blits an overlapping area moving down (scrolling up)
     * about ten times slower than one moving up: move the rows ourselves,
     * bottom up when the area moves down */
    if (src.w == dst.w && src.h == dst.h && src.w > 0 && src.h > 0 &&
        src.x >= 0 && src.y >= 0 && dst.x >= 0 && dst.y >= 0 &&
        src.x + src.w <= sdl_screen->w && dst.x + dst.w <= sdl_screen->w &&
        src.y + src.h <= sdl_screen->h && dst.y + dst.h <= sdl_screen->h &&
        (!SDL_MUSTLOCK(sdl_screen) || SDL_LockSurface(sdl_screen) == 0)) {
        int bpp = sdl_screen->format->BytesPerPixel;
        int pitch = sdl_screen->pitch;
        Uint8 *base = sdl_screen->pixels;
        size_t len = (size_t)src.w * bpp;
        int row;
        if (dst.y > src.y) {
            for (row = src.h - 1; row >= 0; row--)
                memmove(base + (dst.y + row) * pitch + dst.x * bpp,
                        base + (src.y + row) * pitch + src.x * bpp, len);
        } else {
            for (row = 0; row < src.h; row++)
                memmove(base + (dst.y + row) * pitch + dst.x * bpp,
                        base + (src.y + row) * pitch + src.x * bpp, len);
        }
        if (SDL_MUSTLOCK(sdl_screen))
            SDL_UnlockSurface(sdl_screen);
    } else
#endif
    SDL_BlitSurface(sdl_screen, &src, sdl_screen , &dst);

    if ((cursor != NULL) && 
        (cursor->plotted == false)) {
        nsfb_cursor_plot(nsfb, cursor);
    }

#ifdef __webos__
    webos_mark_dirty(dstbox);
#else
    STAGE("SDL_UpdateRect:416");
    SDL_UpdateRect(sdl_screen, dst.x, dst.y, dst.w, dst.h);
#endif

    return true;

}

static int sdl_set_geometry(nsfb_t *nsfb, int width, int height,
        enum nsfb_format_e format)
{
    SDL_Surface *sdl_screen;

    nsfb->width = width;
    nsfb->height = height;
    nsfb->format = format;

    /* select default sw plotters for format */
    select_plotters(nsfb);

    nsfb->plotter_fns->copy = sdlcopy;

    if (nsfb->surface_priv != NULL) {
        STAGE("SDL_SetVideoMode:438");
        sdl_screen = SDL_SetVideoMode(nsfb->width,
                                      nsfb->height,
                                      nsfb->bpp,
                                      SDL_SWSURFACE | SDL_RESIZABLE);
        if (sdl_screen == NULL ) {
            fprintf(stderr, "Unable to resize video: %s\n", SDL_GetError());
            return -1;
        }

        nsfb->surface_priv = sdl_screen;
        nsfb->ptr = sdl_screen->pixels;
        nsfb->linelen = sdl_screen->pitch;
    }

    return 0;
}

static int sdl_initialise(nsfb_t *nsfb)
{
    SDL_Surface *sdl_screen;
    SDL_PixelFormat *sdl_fmt;
    enum nsfb_format_e fmt;

    if (nsfb->surface_priv != NULL)
        return -1;

    /* sanity checked depth. */
    if ((nsfb->bpp != 32) && (nsfb->bpp != 16) && (nsfb->bpp != 8))
        return -1;

    /* initialise SDL library */
    STAGE("SDL_Init:470");
#ifdef __webos__
    /* no SDL timers are used here; SDL 1.2's timer thread wakes every
     * millisecond and costs several percent CPU when idle */
    if (SDL_Init(SDL_INIT_VIDEO) < 0 ) {
#else
    if (SDL_Init(SDL_INIT_TIMER | SDL_INIT_VIDEO) < 0 ) {
#endif
        fprintf(stderr, "Unable to init SDL: %s\n", SDL_GetError());
        return -1;
    }

    STAGE("SDL_SetVideoMode:476");
    sdl_screen = SDL_SetVideoMode(nsfb->width,
                                  nsfb->height,
                                  nsfb->bpp,
                                  SDL_SWSURFACE | SDL_RESIZABLE);
#ifdef __webos__
    webos_vm_ticks = SDL_GetTicks();
#endif

    if (sdl_screen == NULL ) {
        fprintf(stderr, "Unable to set video: %s\n", SDL_GetError());
        return -1;
    }

    /* find out what pixel format we got */
    sdl_fmt = sdl_screen->format;

    switch (sdl_fmt->BitsPerPixel) {
    case 32:
        if (sdl_fmt->Rshift == 0)
            fmt = NSFB_FMT_XBGR8888;
        else
            fmt = NSFB_FMT_XRGB8888;
        break;

    default:
        fmt = nsfb->format;
        break;
    }

    /* If we didn't get what we asked for, reselect plotters */
    if (nsfb->format != fmt) {
        nsfb->format = fmt;

        if (sdl_set_geometry(nsfb, nsfb->width, nsfb->height,
                nsfb->format) != 0) {
            return -1;
        }
    }

    nsfb->surface_priv = sdl_screen;

    if (nsfb->bpp == 8) {
        nsfb_palette_new(&nsfb->palette, nsfb->width);
        set_palette(nsfb);
    }

    nsfb->ptr = sdl_screen->pixels;
    nsfb->linelen = sdl_screen->pitch;

    SDL_ShowCursor(SDL_DISABLE);
#ifdef __webos__
    SDL_EnableUNICODE(1);
#endif
    SDL_EnableKeyRepeat(300, 50);

    return 0;
}

static int sdl_finalise(nsfb_t *nsfb)
{
    nsfb=nsfb;
    SDL_Quit();
    return 0;
}

#ifndef __webos__
static uint32_t wakeeventtimer(uint32_t ival, void *param)
{
    SDL_Event event;
    ival = ival;
    param = param;

    event.type = SDL_USEREVENT;
    event.user.code = 0;
    event.user.data1 = 0;
    event.user.data2 = 0;
    
    SDL_PushEvent(&event);

    return 0;
}
#endif

#ifdef __webos__
/* Touch screen support for HP/Palm webOS.
 *
 * A finger landing somewhere new produces a button event without a
 * preceding motion event, so the button event is held back and a move
 * to its position is delivered first. Only the first finger is used.
 */
static nsfb_bbox_t webos_dirty = { 0, 0, 0, 0 };
struct nsfb_touch_s nsfb_touch2;
static bool webos_exposed = false;
/* DEBUG state (fbstate): presents made, SDL ticks of the last one, flushes
 * held back by the expose gate, and the dirty area waiting */
volatile unsigned nsfb_webos_presents, nsfb_webos_present_tick;
volatile unsigned nsfb_webos_held;
void nsfb_webos_debug(char *buf, int len);
void nsfb_webos_debug(char *buf, int len)
{
    snprintf(buf, len, "exposed %d gate %u presents %u last %u now %u held %u dirty %d,%d-%d,%d",
             webos_exposed, nsfb_webos_present_gate_ms, nsfb_webos_presents,
             nsfb_webos_present_tick, (unsigned) SDL_GetTicks(),
             nsfb_webos_held, webos_dirty.x0, webos_dirty.y0,
             webos_dirty.x1, webos_dirty.y1);
}

static void webos_mark_dirty(const nsfb_bbox_t *box)
{
    if (webos_dirty.x1 <= webos_dirty.x0) {
        webos_dirty = *box;
    } else {
        if (box->x0 < webos_dirty.x0) webos_dirty.x0 = box->x0;
        if (box->y0 < webos_dirty.y0) webos_dirty.y0 = box->y0;
        if (box->x1 > webos_dirty.x1) webos_dirty.x1 = box->x1;
        if (box->y1 > webos_dirty.y1) webos_dirty.y1 = box->y1;
    }
}

/* present accumulated updates to the screen */
static void webos_flush(nsfb_t *nsfb)
{
    SDL_Surface *sdl_screen = nsfb->surface_priv;
    nsfb_bbox_t d = webos_dirty;

    if (d.x1 <= d.x0 || d.y1 <= d.y0)
        return;
    /* Presenting before the compositor has exposed our window can
     * deadlock Palm's SDL, so hold updates back until then.
     */
    if (!webos_exposed) {
        unsigned gate = nsfb_webos_present_gate_ms;
        /* early presents (the card said it shows us) only when the
         * video mode came up promptly; after a slow one, presenting
         * before ~3 s blocks in Palm's SDL for good */
        if (webos_vm_ticks > 1000 && gate < 3000)
            gate = 3000;
        if (SDL_GetTicks() < gate) {
            nsfb_webos_held++;
            return;
        }
    }
    webos_dirty.x0 = webos_dirty.y0 = webos_dirty.x1 = webos_dirty.y1 = 0;
    if (d.x0 < 0) d.x0 = 0;
    if (d.y0 < 0) d.y0 = 0;
    if (d.x1 > sdl_screen->w) d.x1 = sdl_screen->w;
    if (d.y1 > sdl_screen->h) d.y1 = sdl_screen->h;
#ifndef WEBOS_USE_FLIP
    STAGE("SDL_UpdateRect:flush");
    SDL_UpdateRect(sdl_screen, d.x0, d.y0, d.x1 - d.x0, d.y1 - d.y0);
#else
    STAGE("SDL_Flip:flush");
    SDL_Flip(sdl_screen);
#endif
    STAGE("flushed");
    nsfb_webos_presents++;
    nsfb_webos_present_tick = SDL_GetTicks();
}

static SDL_Event webos_pending;
static bool webos_have_pending = false;
static int webos_px = -1, webos_py = -1;
#endif

#ifdef __webos__
/* the next input event sdl_input would see, left queued (NetSurf looks at
 * it to decide whether it can handle input while a script runs) */
int nsfb_webos_peek(SDL_Event *ev);
int nsfb_webos_peek(SDL_Event *ev)
{
    if (webos_have_pending) {
        *ev = webos_pending;
        return 1;
    }
    return SDL_PeepEvents(ev, 1, SDL_PEEKEVENT, SDL_ALLEVENTS) == 1;
}
#endif

#ifdef __webos__
/* the key last read, with the modifiers held when it was pressed (not now:
 * it may have waited in the queue for a busy page) */
SDL_keysym nsfb_webos_key;

static enum nsfb_key_code_e webos_key_code(const SDL_keysym *ks)
{
    enum nsfb_key_code_e code = sdl_key_map(ks);

    /* on screen keyboard characters without their own keysym */
    if (code == NSFB_KEY_UNKNOWN && ks->unicode >= 32 && ks->unicode < 127)
        code = ks->unicode;
    return code;
}

/* the code a key's event has */
int nsfb_webos_code(const SDL_keysym *ks);
int nsfb_webos_code(const SDL_keysym *ks)
{
    return webos_key_code(ks);
}

/* show what was drawn now, without reading an event */
void nsfb_webos_flush(nsfb_t *nsfb);
void nsfb_webos_flush(nsfb_t *nsfb)
{
    webos_flush(nsfb);
}

/* the keys pressed that wait in the queue, up to the next touch: their
 * codes and what SDL says of them.  They stay queued. */
int nsfb_webos_peek_keys(int *code, SDL_keysym *key, int max);
int nsfb_webos_peek_keys(int *code, SDL_keysym *key, int max)
{
    static SDL_Event ev[128];
    int i, n, got = 0;

    if (webos_have_pending)
        return 0;
    SDL_PumpEvents();
    n = SDL_PeepEvents(ev, 128, SDL_PEEKEVENT, SDL_ALLEVENTS);
    for (i = 0; i < n && got < max; i++) {
        if (ev[i].type == SDL_MOUSEBUTTONDOWN)
            break;
        if (ev[i].type != SDL_KEYDOWN)
            continue;
        code[got] = webos_key_code(&ev[i].key.keysym);
        key[got++] = ev[i].key.keysym;
    }
    return got;
}
#endif

static bool sdl_input(nsfb_t *nsfb, nsfb_event_t *event, int timeout)
{
    int got_event;
    SDL_Event sdlevent;

    nsfb = nsfb; /* unused */

#ifdef __webos__
    webos_flush(nsfb);
    if (webos_have_pending) {
        sdlevent = webos_pending;
        webos_have_pending = false;
        got_event = 1;
    } else {
        /* Palm's SDL_WaitEvent blocks on a condition variable that the
         * SDL_AddTimer wake up does not reliably signal, which stalls
         * scheduled work until the user touches the screen. Poll instead,
         * as stock SDL 1.2 does internally.
         */
        static Uint32 last_input = 0;
        Uint32 start = SDL_GetTicks();
        for (;;) {
            Uint32 now;
            int nap;

            STAGE("SDL_PollEvent:589");
            got_event = SDL_PollEvent(&sdlevent);
            now = SDL_GetTicks();
            if (got_event != 0) {
                last_input = now;
                break;
            }
            if (timeout == 0)
                break;
            if (timeout > 0 && (int)(now - start) >= timeout)
                break;
            /* poll quickly while the user is interacting, back off
             * when idle to save battery */
            nap = ((now - last_input) < 500) ? 8 : 33;
            if (timeout > 0 && nap > timeout - (int)(now - start))
                nap = timeout - (int)(now - start);
            STAGE("SDL_Delay:595");
            SDL_Delay(nap);
        }
    }
#else
    if (timeout == 0) {
        STAGE("SDL_PollEvent:601");
        got_event = SDL_PollEvent(&sdlevent);
    } else {
        if (timeout > 0) {
            /* setup wake timer to ensure the wait event below exits no later
             * than when the timeout has occoured.
             */
            SDL_TimerID tid;
            tid = SDL_AddTimer(timeout, wakeeventtimer, NULL);
            got_event = SDL_WaitEvent(&sdlevent);
            if ((got_event == 0) || (sdlevent.type != SDL_USEREVENT)) {
                SDL_RemoveTimer(tid);
            }
        } else {
	    got_event = SDL_WaitEvent(&sdlevent);
        }
    }
#endif

    /* Do nothing if there was no event */
    if (got_event == 0) {
        return false;
    }

    event->type = NSFB_EVENT_NONE;

#ifdef __webos__
    switch (sdlevent.type) {
    case SDL_VIDEOEXPOSE:
        {
            /* (re)present the whole retained surface */
            SDL_Surface *scr = nsfb->surface_priv;
            nsfb_bbox_t all = { 0, 0, scr->w, scr->h };
            webos_exposed = true;
            webos_mark_dirty(&all);
        }
        return true;

    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
        if (sdlevent.button.which == 1) {
            nsfb_touch2.down = (sdlevent.type == SDL_MOUSEBUTTONDOWN);
            nsfb_touch2.x = sdlevent.button.x;
            nsfb_touch2.y = sdlevent.button.y;
            event->type = NSFB_EVENT_CONTROL;
            event->value.controlcode = NSFB_CONTROL_TOUCH2;
            return true;
        }
        if (sdlevent.button.which != 0) {
            return true; /* further fingers ignored */
        }
        if (sdlevent.button.x != webos_px || sdlevent.button.y != webos_py) {
            webos_pending = sdlevent;
            webos_have_pending = true;
            webos_px = sdlevent.button.x;
            webos_py = sdlevent.button.y;
            event->type = NSFB_EVENT_MOVE_ABSOLUTE;
            event->value.vector.x = webos_px;
            event->value.vector.y = webos_py;
            event->value.vector.z = 0;
            return true;
        }
        break;

    case SDL_MOUSEMOTION:
        if (sdlevent.motion.which == 1) {
            /* coalesce queued second finger motion too */
            for (;;) {
                SDL_Event next;
                if (SDL_PeepEvents(&next, 1, SDL_PEEKEVENT, SDL_ALLEVENTS) != 1)
                    break;
                if (next.type != SDL_MOUSEMOTION || next.motion.which != 1)
                    break;
                SDL_PeepEvents(&next, 1, SDL_GETEVENT, SDL_EVENTMASK(SDL_MOUSEMOTION));
                sdlevent = next;
            }
            nsfb_touch2.x = sdlevent.motion.x;
            nsfb_touch2.y = sdlevent.motion.y;
            event->type = NSFB_EVENT_CONTROL;
            event->value.controlcode = NSFB_CONTROL_TOUCH2;
            return true;
        }
        if (sdlevent.motion.which != 0) {
            return true;
        }
        /* coalesce queued motion so slow redraws do not lag the finger */
        for (;;) {
            SDL_Event next;
            if (SDL_PeepEvents(&next, 1, SDL_PEEKEVENT, SDL_ALLEVENTS) != 1)
                break;
            if (next.type != SDL_MOUSEMOTION || next.motion.which != 0)
                break;
            SDL_PeepEvents(&next, 1, SDL_GETEVENT, SDL_EVENTMASK(SDL_MOUSEMOTION));
            sdlevent = next;
        }
        webos_px = sdlevent.motion.x;
        webos_py = sdlevent.motion.y;
        break;
    }
#endif

    switch (sdlevent.type) {
    case SDL_KEYDOWN:
	event->type = NSFB_EVENT_KEY_DOWN;
#ifdef __webos__
	event->value.keycode = webos_key_code(&sdlevent.key.keysym);
	nsfb_webos_key = sdlevent.key.keysym;
#else
	event->value.keycode = sdl_key_map(&sdlevent.key.keysym);
#endif
	break;

    case SDL_KEYUP:
	event->type = NSFB_EVENT_KEY_UP;
	event->value.keycode = sdl_key_map(&sdlevent.key.keysym);
	break;

    case SDL_MOUSEBUTTONDOWN:
	event->type = NSFB_EVENT_KEY_DOWN;

	switch (sdlevent.button.button) {

	case SDL_BUTTON_LEFT:
	    event->value.keycode = NSFB_KEY_MOUSE_1;
	    break;

	case SDL_BUTTON_MIDDLE:
	    event->value.keycode = NSFB_KEY_MOUSE_2;
	    break;

	case SDL_BUTTON_RIGHT:
	    event->value.keycode = NSFB_KEY_MOUSE_3;
	    break;

	case SDL_BUTTON_WHEELUP:
	    event->value.keycode = NSFB_KEY_MOUSE_4;
	    break;

	case SDL_BUTTON_WHEELDOWN:
	    event->value.keycode = NSFB_KEY_MOUSE_5;
	    break;
	}
	break;

    case SDL_MOUSEBUTTONUP:
	event->type = NSFB_EVENT_KEY_UP;

	switch (sdlevent.button.button) {

	case SDL_BUTTON_LEFT:
	    event->value.keycode = NSFB_KEY_MOUSE_1;
	    break;

	case SDL_BUTTON_MIDDLE:
	    event->value.keycode = NSFB_KEY_MOUSE_2;
	    break;

	case SDL_BUTTON_RIGHT:
	    event->value.keycode = NSFB_KEY_MOUSE_3;
	    break;

	case SDL_BUTTON_WHEELUP:
	    event->value.keycode = NSFB_KEY_MOUSE_4;
	    break;

	case SDL_BUTTON_WHEELDOWN:
	    event->value.keycode = NSFB_KEY_MOUSE_5;
	    break;
	}
	break;

    case SDL_MOUSEMOTION:
	event->type = NSFB_EVENT_MOVE_ABSOLUTE;
	event->value.vector.x = sdlevent.motion.x;
	event->value.vector.y = sdlevent.motion.y;
	event->value.vector.z = 0;
	break;

    case SDL_QUIT:
	event->type = NSFB_EVENT_CONTROL;
	event->value.controlcode = NSFB_CONTROL_QUIT;
	break;

    case SDL_USEREVENT:
	event->type = NSFB_EVENT_CONTROL;
	event->value.controlcode = NSFB_CONTROL_TIMEOUT;
	break;

    case SDL_VIDEORESIZE:
	event->type = NSFB_EVENT_RESIZE;
	event->value.resize.w = sdlevent.resize.w;
	event->value.resize.h = sdlevent.resize.h;
	break;
    }

    return true;
}

static int sdl_claim(nsfb_t *nsfb, nsfb_bbox_t *box)
{
    struct nsfb_cursor_s *cursor = nsfb->cursor;

    if ((cursor != NULL) &&
        (cursor->plotted == true) &&
        (nsfb_plot_bbox_intersect(box, &cursor->loc))) {
        nsfb_cursor_clear(nsfb, cursor);
    }
    return 0;
}

static int
sdl_cursor(nsfb_t *nsfb, struct nsfb_cursor_s *cursor)
{
    SDL_Surface *sdl_screen = nsfb->surface_priv;
    nsfb_bbox_t redraw;
    nsfb_bbox_t fbarea;

    if ((cursor != NULL) && (cursor->plotted == true)) {
        nsfb_bbox_t loc_shift = cursor->loc;
        loc_shift.x0 -= cursor->hotspot_x;
        loc_shift.y0 -= cursor->hotspot_y;
        loc_shift.x1 -= cursor->hotspot_x;
        loc_shift.y1 -= cursor->hotspot_y;

        nsfb_plot_add_rect(&cursor->savloc, &loc_shift, &redraw);

        /* screen area */
        fbarea.x0 = 0;
        fbarea.y0 = 0;
        fbarea.x1 = nsfb->width;
        fbarea.y1 = nsfb->height;

        nsfb_plot_clip(&fbarea, &redraw);

        nsfb_cursor_clear(nsfb, cursor);

        nsfb_cursor_plot(nsfb, cursor);

        STAGE("SDL_UpdateRect:807");
        SDL_UpdateRect(sdl_screen,
                       redraw.x0,
                       redraw.y0,
                       redraw.x1 - redraw.x0,
                       redraw.y1 - redraw.y0);


    }
    return true;
}


static int sdl_update(nsfb_t *nsfb, nsfb_bbox_t *box)
{
    SDL_Surface *sdl_screen = nsfb->surface_priv;
    struct nsfb_cursor_s *cursor = nsfb->cursor;

    if ((cursor != NULL) &&
	(cursor->plotted == false)) {
        nsfb_cursor_plot(nsfb, cursor);
    }

#ifdef __webos__
    /* coalesced: presented once per event loop pass, see webos_flush */
    (void)sdl_screen;
    webos_mark_dirty(box);
#else
    STAGE("SDL_UpdateRect:830");
    SDL_UpdateRect(sdl_screen,
                   box->x0,
                   box->y0,
                   box->x1 - box->x0,
                   box->y1 - box->y0);
#endif

    return 0;
}

const nsfb_surface_rtns_t sdl_rtns = {
    .initialise = sdl_initialise,
    .finalise = sdl_finalise,
    .input = sdl_input,
    .claim = sdl_claim,
    .update = sdl_update,
    .cursor = sdl_cursor,
    .geometry = sdl_set_geometry,
};

NSFB_SURFACE_DEF(sdl, NSFB_SURFACE_SDL, &sdl_rtns)

/*
 * Local variables:
 *  c-basic-offset: 4
 *  tab-width: 8
 * End:
 */
