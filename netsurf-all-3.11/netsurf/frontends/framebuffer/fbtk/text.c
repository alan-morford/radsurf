/*
 * Copyright 2010 Vincent Sanders <vince@simtec.co.uk>
 *
 * Framebuffer windowing toolkit scrollbar widgets.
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

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <libnsfb.h>
#include <libnsfb_plot.h>
#include <libnsfb_plot_util.h>
#include <libnsfb_event.h>

#include "utils/log.h"
#include "utils/utils.h"
#include "netsurf/browser_window.h"
#include "netsurf/plotters.h"

#include "framebuffer/gui.h"
#include "framebuffer/fbtk.h"
#include "framebuffer/font.h"
#include "framebuffer/framebuffer.h"
#include "framebuffer/image_data.h"
#include "framebuffer/webos.h"

#include "widget.h"

//#define TEXT_WIDGET_BORDER 3 /**< The pixel border round a text widget. */

/* Lighten a colour by taking seven eights of each channel's intensity
 * and adding a full eighth
 */
#define brighten_colour(c1)					\
	(((((7 * ((c1 >> 16) & 0xff)) >> 3) + 32) << 16) |	\
	 ((((7 * ((c1 >> 8) & 0xff)) >> 3) + 32) << 8) |	\
	 ((((7 * (c1 & 0xff)) >> 3) + 32) << 0))

/* Convert pixels to points, assuming a DPI of 90 */
#define px_to_pt(x) (((x) * 72) / FBTK_DPI)

/* Get a font style for a text input */
/* the height the text is laid out in: the address bar reaches below its
 * pill, to make room for the selection arrows, but its text stays in the
 * pill */
static inline int text_h(fbtk_widget_t *widget)
{
#ifdef __webos__
	if (widget->u.text.enter != NULL && widget->height > WEBOS_PILL_H)
		return WEBOS_PILL_H;
#endif
	return widget->height;
}

static inline void
fb_text_font_style(fbtk_widget_t *widget, int *font_height, int *padding,
		plot_font_style_t *font_style)
{
	if (widget->u.text.outline)
		*padding = 1;
	else
		*padding = 0;

#ifdef FB_USE_FREETYPE
	*padding += text_h(widget) / 6;
	*font_height = text_h(widget) - *padding - *padding;
#ifdef __webos__
	/* tall touch friendly widgets; keep the text a sensible size */
	if (*font_height > WEBOS_UI_FONT_PX) {
		*padding += (*font_height - WEBOS_UI_FONT_PX) / 2;
		*font_height = WEBOS_UI_FONT_PX;
	}
#endif
#else
	*font_height = FB_FONT_HEIGHT;
	*padding = (widget->height - *padding - *font_height) / 2;
#endif

	font_style->family = PLOT_FONT_FAMILY_SANS_SERIF;
	font_style->size = px_to_pt(*font_height * PLOT_STYLE_SCALE);
	font_style->weight = 400;
	font_style->flags = FONTF_NONE;
#ifdef __webos__
	font_style->flags = FONTF_WEBOS_UI;
#endif
	font_style->background = widget->bg;
	/* widget colours are 0xAABBGGRR; in a font style the top byte is how
	 * transparent the text is */
	font_style->foreground = widget->fg & 0xFFFFFF;
}

/** Text redraw callback.
 *
 * Called when a text widget requires redrawing.
 *
 * @param widget The widget to be redrawn.
 * @param cbi The callback parameters.
 * @return The callback result.
 */
static int
fb_redraw_text(fbtk_widget_t *widget, fbtk_callback_info *cbi )
{
	nsfb_bbox_t bbox;
	nsfb_bbox_t rect;
	fbtk_widget_t *root;
	plot_font_style_t font_style;
	int caret_x, caret_y, caret_h;
	int fh;
	int padding;
	int scroll = 0;
	bool caret = false;
	struct redraw_context ctx = {
		.interactive = true,
		.background_images = true,
		.plot = &fb_plotters
	};

	fb_text_font_style(widget, &fh, &padding, &font_style);

	if (fbtk_get_caret(widget, &caret_x, &caret_y, &caret_h)) {
		caret = true;
	}

	root = fbtk_get_root_widget(widget);

	fbtk_get_bbox(widget, &bbox);

	rect = bbox;

	nsfb_claim(root->u.root.fb, &bbox);

	/* clear background */
	if ((widget->bg & 0xFF000000) != 0) {
		/* transparent polygon filling isnt working so fake it */
		nsfb_plot_rectangle_fill(root->u.root.fb, &bbox, widget->bg);
	}
#ifdef __webos__
	else if (widget->bg == FBTK_CHROME_BG) {
		webos_chrome_paint(root->u.root.fb, &bbox);
	}
#endif

	/* widget can have a single pixel outline border */
	if (widget->u.text.outline) {
		rect.x1--;
		rect.y1--;
		nsfb_plot_rectangle(root->u.root.fb, &rect, 1,
				0x00000000, false, false);
	}

	if (widget->u.text.text != NULL) {
		int x = bbox.x0 + padding;
		int y = bbox.y0 + ((fh * 3 + 2) / 4) + padding;

#ifdef FB_USE_FREETYPE
		/* Freetype renders text higher */
		y += 1;
#endif

		if (caret && widget->u.text.select_all &&
		    widget->u.text.len > 0) {
			/* a selection: highlighted, with arrows at its ends
			 * once asked for */
			int ss = widget->u.text.sel_s, se = widget->u.text.sel_e;
			int xs = 0, xe = 0, avail, focus;
			int top = bbox.y0 + padding - 1;
			int bot = bbox.y0 + text_h(widget) - padding + 1;
			nsfb_bbox_t sel;
			plot_font_style_t fs = font_style;

			if (ss < 0) ss = 0;
			if (se > widget->u.text.len) se = widget->u.text.len;
			if (ss > se) ss = se;
			fb_font_width(&font_style, widget->u.text.text, ss, &xs);
			fb_font_width(&font_style, widget->u.text.text, se, &xe);
			/* keep the end being moved in view */
			avail = widget->width - padding - padding;
			focus = widget->u.text.drag == 0 ? xs :
				((widget->u.text.handles || ss > 0) ? xe : 0);
			if (focus > avail - 12)
				scroll = (avail - 12) - focus;
			if (scroll > 0)
				scroll = 0;
			x += scroll;

			sel.x0 = max(x + xs - 1, bbox.x0);
			sel.x1 = min(x + xe + 1, bbox.x1);
			sel.y0 = top;
			sel.y1 = bot;
			if (sel.x1 > sel.x0)
				nsfb_plot_rectangle_fill(root->u.root.fb, &sel,
							 WEBOS_SELECT_COLOUR);
			if (ss > 0)
				ctx.plot->text(&ctx, &font_style, x, y,
					       widget->u.text.text, ss);
			fs.background = WEBOS_SELECT_COLOUR;
#ifdef __webos__
			fs.foreground = 0x000000;
#endif
			if (se > ss)
				ctx.plot->text(&ctx, &fs, x + xs, y,
					       widget->u.text.text + ss, se - ss);
			if (widget->u.text.len > se)
				ctx.plot->text(&ctx, &font_style, x + xe, y,
					       widget->u.text.text + se,
					       widget->u.text.len - se);
			if (widget->u.text.handles) {
				int e;
				for (e = 0; e < 2; e++) {
					int cx = x + (e ? xe : xs), r;
					nsfb_bbox_t b;
					/* the bar along the text */
					b.x0 = cx - 1; b.x1 = cx + 1;
					b.y0 = top; b.y1 = bot;
					nsfb_plot_rectangle_fill(root->u.root.fb,
						&b, WEBOS_HANDLE_COLOUR);
					/* the head under it, pointing up */
					for (r = 0; bot + r < bbox.y1 - 1 &&
						     r < 11; r++) {
						b.x0 = cx - r; b.x1 = cx + r + 1;
						b.y0 = bot + r; b.y1 = bot + r + 1;
						nsfb_plot_rectangle_fill(
							root->u.root.fb, &b,
							WEBOS_HANDLE_COLOUR);
					}
				}
			}
			caret = false;
			widget->u.text.scroll = scroll;
			goto text_done;
		}

		if (caret && widget->width - padding - padding < caret_x) {
			scroll = (widget->width - padding - padding) - caret_x;
			x +=  scroll;
		}
		widget->u.text.scroll = scroll;

		/* Call the fb text plotting, baseline is 3/4 down the font */
		ctx.plot->text(&ctx,
			       &font_style,
			       x, y,
			       widget->u.text.text,
			       widget->u.text.len);
text_done:
		;
	}

	if (caret) {
		/* This widget has caret, so render it */
		nsfb_t *nsfb = fbtk_get_nsfb(widget);
		nsfb_bbox_t line;
		nsfb_plot_pen_t pen;

		line.x0 = bbox.x0 + caret_x + scroll;
		line.y0 = bbox.y0 + caret_y;
		line.x1 = bbox.x0 + caret_x + scroll;
		line.y1 = bbox.y0 + caret_y + caret_h;

		pen.stroke_type = NFSB_PLOT_OPTYPE_SOLID;
		pen.stroke_width = 1;
		pen.stroke_colour = WEBOS_CARET_COLOUR;
#ifdef __webos__
		pen.stroke_width = 2;
#endif

		nsfb_plot_line(nsfb, &line, &pen);
	}

	nsfb_update(root->u.root.fb, &bbox);

	return 0;
}

/** Text destroy callback.
 *
 * Called when a text widget is destroyed.
 *
 * @param widget The widget being destroyed.
 * @param cbi The callback parameters.
 * @return The callback result.
 */
static int fb_destroy_text(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_TEXT)) {
		return 0;
	}

	if (widget->u.text.text != NULL) {
		free(widget->u.text.text);
	}

	return 0;
}

/** Text button redraw callback.
 *
 * Called when a text widget requires redrawing.
 *
 * @param widget The widget to be redrawn.
 * @param cbi The callback parameters.
 * @return The callback result.
 */
static int
fb_redraw_text_button(fbtk_widget_t *widget, fbtk_callback_info *cbi )
{
	nsfb_bbox_t bbox;
	nsfb_bbox_t rect;
	nsfb_bbox_t line;
	nsfb_plot_pen_t pen;
	plot_font_style_t font_style;
	int fh;
	int border;
	fbtk_widget_t *root = fbtk_get_root_widget(widget);
	struct redraw_context ctx = {
		.interactive = true,
		.background_images = true,
		.plot = &fb_plotters
	};

	fb_text_font_style(widget, &fh, &border, &font_style);

	pen.stroke_type = NFSB_PLOT_OPTYPE_SOLID;
	pen.stroke_width = 1;
	pen.stroke_colour = brighten_colour(widget->bg);

	fbtk_get_bbox(widget, &bbox);

	rect = bbox;
	rect.x1--;
	rect.y1--;

	nsfb_claim(root->u.root.fb, &bbox);

	/* clear background */
	if ((widget->bg & 0xFF000000) != 0) {
		/* transparent polygon filling isnt working so fake it */
		nsfb_plot_rectangle_fill(root->u.root.fb, &rect, widget->bg);
	}
#ifdef __webos__
	else if (widget->bg == FBTK_CHROME_BG) {
		/* a webOS popup menu item: no outline, label centred */
		int tw = 0;
		webos_chrome_paint(root->u.root.fb, &bbox);
		if (widget->u.text.text != NULL &&
		    fb_font_width(&font_style, widget->u.text.text,
				  widget->u.text.len, &tw) == NSERROR_OK) {
			ctx.plot->text(&ctx, &font_style,
				       bbox.x0 + (widget->width - tw) / 2,
				       bbox.y0 + ((fh * 3) / 4) + border + 1,
				       widget->u.text.text,
				       widget->u.text.len);
		}
		nsfb_update(root->u.root.fb, &bbox);
		return 0;
	}
#endif

	if (widget->u.text.outline) {
		line.x0 = rect.x0;
		line.y0 = rect.y0;
		line.x1 = rect.x0;
		line.y1 = rect.y1;
		nsfb_plot_line(root->u.root.fb, &line, &pen);
		line.x0 = rect.x0;
		line.y0 = rect.y0;
		line.x1 = rect.x1;
		line.y1 = rect.y0;
		nsfb_plot_line(root->u.root.fb, &line, &pen);
		pen.stroke_colour = darken_colour(widget->bg);
		line.x0 = rect.x0;
		line.y0 = rect.y1;
		line.x1 = rect.x1;
		line.y1 = rect.y1;
		nsfb_plot_line(root->u.root.fb, &line, &pen);
		line.x0 = rect.x1;
		line.y0 = rect.y0;
		line.x1 = rect.x1;
		line.y1 = rect.y1;
		nsfb_plot_line(root->u.root.fb, &line, &pen);
	}

	if (widget->u.text.text != NULL) {
		/* Call the fb text plotting, baseline is 3/4 down the font */
		ctx.plot->text(&ctx,
			       &font_style,
			       bbox.x0 + border,
			       bbox.y0 + ((fh * 3) / 4) + border,
			       widget->u.text.text,
			       widget->u.text.len);
	}

	nsfb_update(root->u.root.fb, &bbox);

	return 0;
}

static void
fb_text_input_remove_caret_cb(fbtk_widget_t *widget)
{
	int c_x, c_y, c_h;

	if (fbtk_get_caret(widget, &c_x, &c_y, &c_h)) {
		fbtk_request_redraw(widget);
	}
}

/* put the caret at idx, drawn there */
static void text_place_caret(fbtk_widget_t *widget)
{
	plot_font_style_t font_style;
	int fh, border;

	fb_text_font_style(widget, &fh, &border, &font_style);
	if (widget->u.text.idx > widget->u.text.len)
		widget->u.text.idx = widget->u.text.len;
	if (widget->u.text.idx < 0)
		widget->u.text.idx = 0;
	fb_font_width(&font_style, widget->u.text.text,
			widget->u.text.idx, &widget->u.text.idx_offset);
	fbtk_set_caret(widget, true,
			widget->u.text.idx_offset + border,
			border,
			text_h(widget) - border - border,
			fb_text_input_remove_caret_cb);
}

/* take the selected bytes out; the caret goes where they were */
static void text_cut_selection(fbtk_widget_t *widget)
{
	plot_font_style_t font_style;
	int fh, border;
	int ss = widget->u.text.sel_s, se = widget->u.text.sel_e;

	if (ss < 0) ss = 0;
	if (se > widget->u.text.len) se = widget->u.text.len;
	if (ss > se) ss = se;
	widget->u.text.select_all = false;
	widget->u.text.handles = false;
	widget->u.text.drag = -1;
	if (widget->u.text.text == NULL)
		return;
	memmove(widget->u.text.text + ss, widget->u.text.text + se,
		widget->u.text.len - se + 1);
	widget->u.text.len -= se - ss;
	widget->u.text.idx = ss;
	fb_text_font_style(widget, &fh, &border, &font_style);
	fb_font_width(&font_style, widget->u.text.text,
			widget->u.text.len, &widget->u.text.width);
}

/** Routine called when text events occour in writeable widget.
 *
 * @param widget The widget reciving input events.
 * @param cbi The callback parameters.
 * @return The callback result.
 */
static int
text_input(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	int value;
	static fbtk_modifier_type modifier = FBTK_MOD_CLEAR;
	char *temp;
	plot_font_style_t font_style;
	int fh;
	int border;
	bool caret_moved = false;

#ifdef __webos__
	/* a key typed: the keys held now (a release may have gone to
	 * another widget) */
	if (cbi->event != NULL && cbi->event->type == NSFB_EVENT_KEY_DOWN &&
	    cbi->event->value.keycode != NSFB_KEY_LSHIFT &&
	    cbi->event->value.keycode != NSFB_KEY_RSHIFT &&
	    cbi->event->value.keycode != NSFB_KEY_LCTRL &&
	    cbi->event->value.keycode != NSFB_KEY_RCTRL)
		modifier = webos_key_mods();
#endif

	fb_text_font_style(widget, &fh, &border, &font_style);

	if (cbi->event == NULL) {
		/* gain focus */
		if (widget->u.text.text == NULL)
			widget->u.text.text = calloc(1,1);

		return 0;
	}

	value = cbi->event->value.keycode;

	if (widget->u.text.select_all &&
	    cbi->event->type == NSFB_EVENT_KEY_DOWN) {
		switch (value) {
		case NSFB_KEY_LEFT:
		case NSFB_KEY_RIGHT:
		case NSFB_KEY_HOME:
		case NSFB_KEY_END:
		case NSFB_KEY_RETURN:
		case NSFB_KEY_RSHIFT:
		case NSFB_KEY_LSHIFT:
		case NSFB_KEY_RCTRL:
		case NSFB_KEY_LCTRL:
		case NSFB_KEY_UP:
		case NSFB_KEY_DOWN:
		case NSFB_KEY_PAGEUP:
		case NSFB_KEY_PAGEDOWN:
			/* keep the text, stop the selection; the caret
			 * starts from the end it is moving towards */
			widget->u.text.select_all = false;
			widget->u.text.handles = false;
			if (value == NSFB_KEY_LEFT || value == NSFB_KEY_UP)
				widget->u.text.idx = widget->u.text.sel_s;
			else
				widget->u.text.idx = widget->u.text.sel_e;
			if (value == NSFB_KEY_LEFT || value == NSFB_KEY_RIGHT) {
				/* the first press only collapses */
				text_place_caret(widget);
				fbtk_request_redraw(widget);
				return 0;
			}
			break;

		default:
			/* typing replaces the selected text */
			text_cut_selection(widget);
			if (value == NSFB_KEY_BACKSPACE ||
			    value == NSFB_KEY_DELETE) {
				text_place_caret(widget);
				fbtk_request_redraw(widget);
				return 0;
			}
			break;
		}
		fbtk_request_redraw(widget);
	}

	if (cbi->event->type != NSFB_EVENT_KEY_DOWN) {
		switch (value) {
		case NSFB_KEY_RSHIFT:
			modifier &= ~FBTK_MOD_RSHIFT;
			break;

		case NSFB_KEY_LSHIFT:
			modifier &= ~FBTK_MOD_LSHIFT;
			break;

		case NSFB_KEY_RCTRL:
			modifier &= ~FBTK_MOD_RCTRL;
			break;

		case NSFB_KEY_LCTRL:
			modifier &= ~FBTK_MOD_LCTRL;
			break;

		default:
			break;
		}
		return 0;
	}

	switch (value) {
	case NSFB_KEY_BACKSPACE:
		if (widget->u.text.idx <= 0)
			break;
		memmove(widget->u.text.text + widget->u.text.idx - 1,
				widget->u.text.text + widget->u.text.idx,
				widget->u.text.len - widget->u.text.idx);
		widget->u.text.idx--;
		widget->u.text.len--;
		widget->u.text.text[widget->u.text.len] = 0;

		fb_font_width(&font_style, widget->u.text.text,
				widget->u.text.len, &widget->u.text.width);

		caret_moved = true;
		break;

	case NSFB_KEY_RETURN:
#ifdef __webos__
		/* done editing: dismiss the caret (and so the keyboard) */
		widget->u.text.select_all = false;
		fbtk_set_caret(widget, false, 0, 0, 0, NULL);
		fbtk_request_redraw(widget);
		widget->u.text.enter(widget->u.text.pw, widget->u.text.text);
		return 0;
#else
		widget->u.text.enter(widget->u.text.pw, widget->u.text.text);
		break;
#endif

	case NSFB_KEY_RIGHT:
		if (widget->u.text.idx < widget->u.text.len) {
			if (modifier == FBTK_MOD_CLEAR)
				widget->u.text.idx++;
			else
				widget->u.text.idx = widget->u.text.len;

			caret_moved = true;
		}
		break;

	case NSFB_KEY_LEFT:
		if (widget->u.text.idx > 0) {
			if (modifier == FBTK_MOD_CLEAR)
				widget->u.text.idx--;
			else
				widget->u.text.idx = 0;

			caret_moved = true;
		}
		break;

	case NSFB_KEY_HOME:
		if (widget->u.text.idx > 0) {
			widget->u.text.idx = 0;

			caret_moved = true;
		}
		break;

	case NSFB_KEY_END:
		if (widget->u.text.idx < widget->u.text.len) {
			widget->u.text.idx = widget->u.text.len;

			caret_moved = true;
		}
		break;

	case NSFB_KEY_PAGEUP:
	case NSFB_KEY_PAGEDOWN:
	case NSFB_KEY_UP:
	case NSFB_KEY_DOWN:
		/* Not handling any of these correctly yet, but avoid putting
		 * charcters in the text widget when they're pressed. */
		break;

	case NSFB_KEY_RSHIFT:
		modifier |= FBTK_MOD_RSHIFT;
		break;

	case NSFB_KEY_LSHIFT:
		modifier |= FBTK_MOD_LSHIFT;
		break;

	case NSFB_KEY_RCTRL:
		modifier |= FBTK_MOD_RCTRL;
		break;

	case NSFB_KEY_LCTRL:
		modifier |= FBTK_MOD_LCTRL;
		break;

	default:
		if (modifier & FBTK_MOD_LCTRL || modifier & FBTK_MOD_RCTRL) {
			/* CTRL pressed, don't enter any text */
			if (value == NSFB_KEY_u) {
				/* CTRL+U: clear writable */
				widget->u.text.idx = 0;
				widget->u.text.len = 0;
				widget->u.text.text[widget->u.text.len] = '\0';
				widget->u.text.width = 0;
				caret_moved = true;
			}
			break;
		}

#ifdef __webos__
		/* the on-screen keyboard gives capitals and signs ready
		 * made, without saying that Shift is held */
		value = webos_key_char(value);
		if (value < 32 || value > 126)
			break;
#else
		value = fbtk_keycode_to_ucs4(value, modifier);
#endif

		/* allow for new character and null */
		temp = realloc(widget->u.text.text, widget->u.text.len + 2);
		if (temp == NULL) {
			break;
		}

		widget->u.text.text = temp;
		memmove(widget->u.text.text + widget->u.text.idx + 1,
				widget->u.text.text + widget->u.text.idx,
				widget->u.text.len - widget->u.text.idx);
		widget->u.text.text[widget->u.text.idx] = value;
		widget->u.text.idx++;
		widget->u.text.len++;
		widget->u.text.text[widget->u.text.len] = '\0';

		fb_font_width(&font_style, widget->u.text.text,
				widget->u.text.len, &widget->u.text.width);
		caret_moved = true;
		break;
	}

	if (caret_moved) {
		fb_font_width(&font_style, widget->u.text.text,
				widget->u.text.idx, &widget->u.text.idx_offset);
		fbtk_set_caret(widget, true,
				widget->u.text.idx_offset + border,
				border,
				text_h(widget) - border - border,
				fb_text_input_remove_caret_cb);
	}

	fbtk_request_redraw(widget);

	return 0;
}

/** Routine called when click events occour in writeable widget.
 *
 * @param widget The widget reciving click events.
 * @param cbi The callback parameters.
 * @return The callback result.
 */
static int
text_input_click(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	plot_font_style_t font_style;
	int fh;
	int border;
	size_t idx;

	fb_text_font_style(widget, &fh, &border, &font_style);

#ifdef __webos__
	if (widget->u.text.enter != NULL) {
		/* as the webOS browser's address bar: the first tap selects
		 * everything (typing replaces it); a tap on the selection
		 * gives it arrows and Cut / Copy / Paste; another places the
		 * caret.  The arrows can be dragged.
		 */
		int c_x, c_y, c_h;
		bool focused = fbtk_get_caret(widget, &c_x, &c_y, &c_h);
		int tx = cbi->x - border - widget->u.text.scroll;
		bool down = cbi->event != NULL &&
			cbi->event->type == NSFB_EVENT_KEY_DOWN;

		if (!down) {
			if (widget->u.text.drag >= 0) {
				/* an arrow let go: the menu comes back */
				widget->u.text.drag = -1;
				widget->u.text.menu_wanted = true;
				fbtk_tgrab_pointer(widget);
				fbtk_request_redraw(widget);
			}
			return 0;
		}
		if (!focused || widget->u.text.text == NULL) {
			if (widget->u.text.text != NULL &&
			    widget->u.text.len > 0) {
				widget->u.text.select_all = true;
				widget->u.text.handles = false;
				widget->u.text.drag = -1;
				widget->u.text.sel_s = 0;
				widget->u.text.sel_e = widget->u.text.len;
				/* a caret marks the field as being edited */
				widget->u.text.idx = widget->u.text.len;
				text_place_caret(widget);
				fbtk_request_redraw(widget);
				return 0;
			}
		} else if (widget->u.text.select_all) {
			int xs = 0, xe = 0;
			fb_font_width(&font_style, widget->u.text.text,
				      widget->u.text.sel_s, &xs);
			fb_font_width(&font_style, widget->u.text.text,
				      widget->u.text.sel_e, &xe);
			if (widget->u.text.handles) {
				/* an arrow under the finger? */
				int ds = abs(tx - xs), de = abs(tx - xe);
				int end = ds < de ? 0 : 1;
				if ((end ? de : ds) < 30 &&
				    cbi->y > text_h(widget) / 2) {
					if (fbtk_tgrab_pointer(widget)) {
						widget->u.text.drag = end;
						return 0;
					}
				}
			} else if (tx >= xs - 20 && tx <= xe + 20) {
				widget->u.text.handles = true;
				widget->u.text.menu_wanted = true;
				fbtk_request_redraw(widget);
				return 0;
			}
			/* elsewhere: a caret there */
			widget->u.text.select_all = false;
			widget->u.text.handles = false;
		}
		fb_font_position(&font_style, widget->u.text.text,
				widget->u.text.len, tx, &idx,
				&widget->u.text.idx_offset);
		widget->u.text.idx = idx;
		text_place_caret(widget);
		fbtk_request_redraw(widget);
		return 0;
	}
#endif

	widget->u.text.idx = widget->u.text.len;

	fb_font_position(&font_style, widget->u.text.text,
			widget->u.text.len, cbi->x - border,
			&idx,
			&widget->u.text.idx_offset);
	widget->u.text.idx = idx;
	fbtk_set_caret(widget, true,
			widget->u.text.idx_offset + border,
			border,
			text_h(widget) - border - border,
			fb_text_input_remove_caret_cb);

	fbtk_request_redraw(widget);

	return 0;
}

#ifdef __webos__
/* a finger dragging an arrow of the selection */
static int
text_input_move(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	plot_font_style_t font_style;
	int fh, border, off;
	size_t idx;

	if (widget->u.text.drag < 0 || !widget->u.text.select_all ||
	    widget->u.text.text == NULL)
		return 0;
	fb_text_font_style(widget, &fh, &border, &font_style);
	fb_font_position(&font_style, widget->u.text.text,
			widget->u.text.len,
			cbi->x - border - widget->u.text.scroll, &idx, &off);
	if (widget->u.text.drag == 0) {
		if ((int)idx >= widget->u.text.sel_e)
			idx = widget->u.text.sel_e > 0 ?
				widget->u.text.sel_e - 1 : 0;
		widget->u.text.sel_s = idx;
	} else {
		if ((int)idx <= widget->u.text.sel_s)
			idx = widget->u.text.sel_s + 1;
		if ((int)idx > widget->u.text.len)
			idx = widget->u.text.len;
		widget->u.text.sel_e = idx;
	}
	fbtk_request_redraw(widget);
	return 0;
}

/* exported function documented in fbtk.h */
bool fbtk_text_select_all(fbtk_widget_t *widget)
{
	if (widget == NULL || widget->type != FB_WIDGET_TYPE_TEXT ||
	    widget->u.text.text == NULL || widget->u.text.len <= 0)
		return false;
	widget->u.text.select_all = true;
	widget->u.text.handles = true;
	widget->u.text.drag = -1;
	widget->u.text.menu_wanted = false;
	widget->u.text.sel_s = 0;
	widget->u.text.sel_e = widget->u.text.len;
	widget->u.text.idx = widget->u.text.len;
	text_place_caret(widget);
	fbtk_request_redraw(widget);
	return true;
}

/* exported function documented in fbtk.h */
bool fbtk_text_take_menu(fbtk_widget_t *widget)
{
	bool m;
	if (widget == NULL || widget->type != FB_WIDGET_TYPE_TEXT)
		return false;
	m = widget->u.text.menu_wanted && widget->u.text.select_all &&
		widget->u.text.handles;
	widget->u.text.menu_wanted = false;
	return m;
}

/* exported function documented in fbtk.h */
bool fbtk_text_dragging(fbtk_widget_t *widget)
{
	return widget != NULL && widget->type == FB_WIDGET_TYPE_TEXT &&
		widget->u.text.drag >= 0;
}

/* exported function documented in fbtk.h */
bool fbtk_text_typing_at_end(fbtk_widget_t *widget)
{
	int c_x, c_y, c_h;
	return widget != NULL && widget->type == FB_WIDGET_TYPE_TEXT &&
		widget->u.text.text != NULL && !widget->u.text.select_all &&
		widget->u.text.idx == widget->u.text.len &&
		fbtk_get_caret(widget, &c_x, &c_y, &c_h);
}

/* exported function documented in fbtk.h */
void fbtk_text_complete(fbtk_widget_t *widget, const char *full, int typed)
{
	plot_font_style_t font_style;
	int fh, border, n;
	char *t;

	if (widget == NULL || widget->type != FB_WIDGET_TYPE_TEXT)
		return;
	n = strlen(full);
	if (typed < 0 || typed >= n)
		return;
	t = strdup(full);
	if (t == NULL)
		return;
	free(widget->u.text.text);
	widget->u.text.text = t;
	widget->u.text.len = n;
	widget->u.text.idx = n;
	widget->u.text.select_all = true;
	widget->u.text.handles = false;
	widget->u.text.drag = -1;
	widget->u.text.sel_s = typed;
	widget->u.text.sel_e = n;
	fb_text_font_style(widget, &fh, &border, &font_style);
	fb_font_width(&font_style, t, n, &widget->u.text.width);
	text_place_caret(widget);
	fbtk_request_redraw(widget);
}

/* exported function documented in fbtk.h */
char *fbtk_text_get_selected(fbtk_widget_t *widget)
{
	int c_x, c_y, c_h, ss, se;

	if (widget == NULL || widget->type != FB_WIDGET_TYPE_TEXT ||
	    widget->u.text.text == NULL || !widget->u.text.select_all ||
	    !fbtk_get_caret(widget, &c_x, &c_y, &c_h))
		return NULL;
	ss = widget->u.text.sel_s;
	se = widget->u.text.sel_e;
	if (se > widget->u.text.len) se = widget->u.text.len;
	if (ss < 0 || ss >= se)
		return NULL;
	return strndup(widget->u.text.text + ss, se - ss);
}

/* exported function documented in fbtk.h */
void fbtk_text_replace_selection(fbtk_widget_t *widget, const char *text)
{
	int c_x, c_y, c_h, n;
	char *t;

	if (widget == NULL || widget->type != FB_WIDGET_TYPE_TEXT)
		return;
	if (widget->u.text.text == NULL)
		widget->u.text.text = calloc(1, 1);
	if (widget->u.text.text == NULL)
		return;
	if (!fbtk_get_caret(widget, &c_x, &c_y, &c_h)) {
		/* not being edited: the text is replaced */
		fbtk_set_text(widget, text);
		return;
	}
	if (widget->u.text.select_all)
		text_cut_selection(widget);
	n = strlen(text);
	t = realloc(widget->u.text.text, widget->u.text.len + n + 1);
	if (t == NULL)
		return;
	widget->u.text.text = t;
	if (widget->u.text.idx > widget->u.text.len)
		widget->u.text.idx = widget->u.text.len;
	memmove(t + widget->u.text.idx + n, t + widget->u.text.idx,
		widget->u.text.len - widget->u.text.idx + 1);
	memcpy(t + widget->u.text.idx, text, n);
	widget->u.text.len += n;
	widget->u.text.idx += n;
	{
		plot_font_style_t font_style;
		int fh, border;
		fb_text_font_style(widget, &fh, &border, &font_style);
		fb_font_width(&font_style, widget->u.text.text,
				widget->u.text.len, &widget->u.text.width);
	}
	text_place_caret(widget);
	fbtk_request_redraw(widget);
}
#endif

/** Routine called when "stripped of focus" event occours for writeable widget.
 *
 * @param widget The widget reciving "stripped of focus" event.
 * @param cbi The callback parameters.
 * @return The callback result.
 */
static int
text_input_strip_focus(fbtk_widget_t *widget, fbtk_callback_info *cbi)
{
	widget->u.text.select_all = false;
	widget->u.text.handles = false;
	widget->u.text.drag = -1;
	fbtk_set_caret(widget, false, 0, 0, 0, NULL);

	return 0;
}

/* exported function documented in fbtk.h */
void
fbtk_writable_text(fbtk_widget_t *widget, fbtk_enter_t enter, void *pw)
{
	widget->u.text.enter = enter;
	widget->u.text.pw = pw;

	fbtk_set_handler(widget, FBTK_CBT_INPUT, text_input, widget);
}

/* exported function documented in fbtk.h */
const char *
fbtk_get_text(fbtk_widget_t *widget)
{
	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_TEXT))
		return NULL;
	return widget->u.text.text;
}

/* exported function documented in fbtk.h */
void
fbtk_set_text(fbtk_widget_t *widget, const char *text)
{
	plot_font_style_t font_style;
	int c_x, c_y, c_h;
	int fh;
	int border;

	if ((widget == NULL) || (widget->type != FB_WIDGET_TYPE_TEXT))
		return;
	if (widget->u.text.text != NULL) {
		if (strcmp(widget->u.text.text, text) == 0)
			return; /* text is being set to the same thing */
		free(widget->u.text.text);
	}
	widget->u.text.text = strdup(text);
	widget->u.text.len = strlen(text);
	widget->u.text.idx = widget->u.text.len;
	widget->u.text.select_all = false;
	widget->u.text.handles = false;
	widget->u.text.drag = -1;


	fb_text_font_style(widget, &fh, &border, &font_style);
	fb_font_width(&font_style, widget->u.text.text,
			widget->u.text.len, &widget->u.text.width);
	fb_font_width(&font_style, widget->u.text.text,
			widget->u.text.idx, &widget->u.text.idx_offset);

	if (fbtk_get_caret(widget, &c_x, &c_y, &c_h)) {
		/* Widget has caret; move it to end of new string */
		fbtk_set_caret(widget, true,
				widget->u.text.idx_offset + border,
				border,
				text_h(widget) - border - border,
				fb_text_input_remove_caret_cb);
	}

	fbtk_request_redraw(widget);
}

/* exported function documented in fbtk.h */
fbtk_widget_t *
fbtk_create_text(fbtk_widget_t *parent,
		 int x,
		 int y,
		 int width,
		 int height,
		 colour bg,
		 colour fg,
		 bool outline)
{
	fbtk_widget_t *neww;

	neww = fbtk_widget_new(parent, FB_WIDGET_TYPE_TEXT, x, y, width, height);
	neww->fg = fg;
	neww->bg = bg;
	neww->mapped = true;
	neww->u.text.outline = outline;

	fbtk_set_handler(neww, FBTK_CBT_REDRAW, fb_redraw_text, NULL);
	fbtk_set_handler(neww, FBTK_CBT_DESTROY, fb_destroy_text, NULL);

	return neww;
}

/* exported function documented in fbtk.h */
fbtk_widget_t *
fbtk_create_writable_text(fbtk_widget_t *parent,
			  int x,
			  int y,
			  int width,
			  int height,
			  colour bg,
			  colour fg,
			  bool outline,
			  fbtk_enter_t enter,
			  void *pw)
{
	fbtk_widget_t *neww;

	neww = fbtk_widget_new(parent, FB_WIDGET_TYPE_TEXT, x, y, width, height);
	neww->fg = fg;
	neww->bg = bg;
	neww->mapped = true;

	neww->u.text.outline = outline;
	neww->u.text.enter = enter;
	neww->u.text.pw = pw;

	fbtk_set_handler(neww, FBTK_CBT_REDRAW, fb_redraw_text, NULL);
	fbtk_set_handler(neww, FBTK_CBT_DESTROY, fb_destroy_text, NULL);
	fbtk_set_handler(neww, FBTK_CBT_CLICK, text_input_click, pw);
	fbtk_set_handler(neww, FBTK_CBT_STRIP_FOCUS, text_input_strip_focus, NULL);
	fbtk_set_handler(neww, FBTK_CBT_INPUT, text_input, neww);
#ifdef __webos__
	neww->u.text.drag = -1;
	fbtk_set_handler(neww, FBTK_CBT_POINTERMOVE, text_input_move, NULL);
#endif

	return neww;
}

/* exported function documented in fbtk.h */
fbtk_widget_t *
fbtk_create_text_button(fbtk_widget_t *parent,
			int x,
			int y,
			int width,
			int height,
			colour bg,
			colour fg,
			fbtk_callback click,
			void *pw)
{
	fbtk_widget_t *neww;

	neww = fbtk_widget_new(parent, FB_WIDGET_TYPE_TEXT, x, y, width, height);
	neww->fg = fg;
	neww->bg = bg;
	neww->mapped = true;

	neww->u.text.outline = true;

	fbtk_set_handler(neww, FBTK_CBT_REDRAW, fb_redraw_text_button, NULL);
	fbtk_set_handler(neww, FBTK_CBT_DESTROY, fb_destroy_text, NULL);
	fbtk_set_handler(neww, FBTK_CBT_CLICK, click, pw);
	fbtk_set_handler(neww, FBTK_CBT_POINTERENTER, fbtk_set_ptr, &hand_image);

	return neww;
}

/*
 * Local Variables:
 * c-basic-offset:8
 * End:
 */
