/*
 * Copyright 2013 Michael Drake <tlsa@netsurf-browser.org>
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
 * Box tree treeview box replacement (implementation).
 */

#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <dom/dom.h>

#include "utils/config.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "utils/corestrings.h"
#include "netsurf/keypress.h"
#include "netsurf/misc.h"
#include "desktop/textarea.h"

#include "html/private.h"
#include "html/interaction.h"
#include "html/box.h"
#include "html/box_inspect.h"
#include "html/box_textarea.h"
#include "html/font.h"
#include "html/form_internal.h"
#include "html/login.h"


/** the maxlength attribute as it is now, for the control and its widget */
static void box_textarea_max_length(struct form_control *gadget)
{
	dom_string *s = NULL;
	long max = -1;

	if (gadget->node != NULL &&
	    dom_element_get_attribute(gadget->node, corestring_dom_maxlength,
			&s) == DOM_NO_ERR && s != NULL) {
		char *end, *v = strndup(dom_string_data(s),
				dom_string_byte_length(s));
		if (v != NULL) {
			max = strtol(v, &end, 10);
			if (end == v)
				max = -1;
			free(v);
		}
		dom_string_unref(s);
	}
	/* 0 (nothing may be typed) is as rare as it is useless */
	gadget->maxlength = max > 0 ? (unsigned int)max : UINT_MAX;
	textarea_set_max_length(gadget->data.text.ta, max > 0 ? max : 0);
}

nserror box_textarea_keypress(html_content *html, struct box *box, uint32_t key)
{
	struct form_control *gadget = box->gadget;
	struct textarea *ta = gadget->data.text.ta;
	struct form* form = box->gadget->form;
	struct content *c = (struct content *)html;
	nserror res = NSERROR_OK;

	assert(ta != NULL);
	box_textarea_max_length(gadget);

	if (gadget->type == GADGET_TEXTAREA) {
		if (textarea_keypress(ta, key)) {
			return NSERROR_OK;
		} else {
			return NSERROR_INVALID;
		}
	}

	/* non textarea input */
	switch (key) {
	case NS_KEY_NL:
	case NS_KEY_CR:
		if (form == NULL)
			res = html_forms_submit_script_made(html, gadget,
					html->bw, false);
#ifdef __webos__
		if (form != NULL && form->node != NULL)
			html_login_submit(html, form->node);
#endif
#ifdef __webos__
		/* the page's scripts are there: the form's first submit
		 * button is clicked (HTML, "implicit submission") */
		if (form != NULL && html->jsthread != NULL &&
		    js_call_with_node(html->jsthread, "__nsImplicitSubmit",
				gadget->node))
			break;
#endif
		if (form && form_submit_event(form) &&
		    (res = html_forms_refresh(html, form, NULL)) ==
				NSERROR_OK) {
			res = form_submit(content_get_url(c),
					  html->bw,
					  form,
					  NULL);
		}
		break;

	case NS_KEY_TAB:
		{
			struct form_control *next_input;
			/* Find next text entry field that is actually
			 * displayed (i.e. has an associated box) */
			for (next_input = gadget->next;
			     next_input &&
				     ((next_input->type != GADGET_TEXTBOX &&
				       next_input->type != GADGET_TEXTAREA &&
				       next_input->type != GADGET_PASSWORD) ||
				      !next_input->box);
			     next_input = next_input->next)
				;

			if (next_input != NULL) {
				textarea_set_caret(ta, -1);
				textarea_set_caret(next_input->data.text.ta, 0);
			}
		}
		break;

	case NS_KEY_SHIFT_TAB:
		{
			struct form_control *prev_input;
			/* Find previous text entry field that is actually
			 * displayed (i.e. has an associated box) */
			for (prev_input = gadget->prev;
			     prev_input &&
				     ((prev_input->type != GADGET_TEXTBOX &&
				       prev_input->type != GADGET_TEXTAREA &&
				       prev_input->type != GADGET_PASSWORD) ||
				      !prev_input->box);
			     prev_input = prev_input->prev)
				;

			if (prev_input != NULL) {
				textarea_set_caret(ta, -1);
				textarea_set_caret(prev_input->data.text.ta, 0);
			}
		}
		break;

	default:
		/* Pass to textarea widget */
		if (!textarea_keypress(ta, key)) {
			res = NSERROR_INVALID;
		}
		break;
	}

	return res;
}


/**
 * Callback for html form textareas.
 */
static void box_textarea_callback(void *data, struct textarea_msg *msg)
{
	struct form_textarea_data *d = data;
	struct form_control *gadget = d->gadget;
	struct html_content *html = d->gadget->html;
	struct box *box = gadget->box;

	/* a control that is not displayed only has its value */
	if (box == NULL && msg->type != TEXTAREA_MSG_TEXT_MODIFIED)
		return;

	switch (msg->type) {
	case TEXTAREA_MSG_DRAG_REPORT:
		if (msg->data.drag == TEXTAREA_DRAG_NONE) {
			/* Textarea drag finished */
			html_drag_type drag_type = HTML_DRAG_NONE;
			union html_drag_owner drag_owner;
			drag_owner.no_owner = true;

			html_set_drag_type(html, drag_type, drag_owner,
					NULL);
		} else {
			/* Textarea drag started */
			struct rect rect = {
				.x0 = INT_MIN,
				.y0 = INT_MIN,
				.x1 = INT_MAX,
				.y1 = INT_MAX
			};
			union html_drag_owner drag_owner;
			drag_owner.textarea = box;

			switch (msg->data.drag) {
			case TEXTAREA_DRAG_SCROLLBAR:
				html_set_drag_type(html,
						   HTML_DRAG_TEXTAREA_SCROLLBAR,
						   drag_owner,
						   &rect);
				break;

			case TEXTAREA_DRAG_SELECTION:
				html_set_drag_type(html,
						   HTML_DRAG_TEXTAREA_SELECTION,
						   drag_owner,
						   &rect);
				break;

			default:
				NSLOG(netsurf, INFO,
				      "Drag type %d not handled.",
				      msg->data.drag);
				/* This is a logic faliure in the
				 * front end code so abort.
				 */
				assert(0);
				break;
			}
		}
		break;

	case TEXTAREA_MSG_REDRAW_REQUEST:
	{
		/* Request redraw of the required textarea rectangle */
		int x, y;

		if (html->reflowing == true) {
			/* Can't redraw during layout, and it will
			 * be redrawn after layout anyway. */
			break;
		}
		if (box == NULL)
			break;	/* not laid out now */

		box_coords(box, &x, &y);

		content__request_redraw((struct content *)html,
				x + msg->data.redraw.x0,
				y + msg->data.redraw.y0,
				msg->data.redraw.x1 - msg->data.redraw.x0,
				msg->data.redraw.y1 - msg->data.redraw.y0);
	}
		break;

	case TEXTAREA_MSG_SELECTION_REPORT:
		if (msg->data.selection.have_selection) {
			/* Textarea now has a selection */
			union html_selection_owner sel_owner;
			sel_owner.textarea = box;

			html_set_selection(html, HTML_SELECTION_TEXTAREA,
					sel_owner,
					msg->data.selection.read_only);
		} else {
			/* The textarea now has no selection */
			union html_selection_owner sel_owner;
			sel_owner.none = true;

			html_set_selection(html, HTML_SELECTION_NONE,
					sel_owner, true);
		}
		break;

	case TEXTAREA_MSG_CARET_UPDATE:
		if (html->bw == NULL)
			break;

		if (msg->data.caret.type == TEXTAREA_CARET_HIDE) {
			union html_focus_owner focus_owner;
			focus_owner.textarea = box;
			html_set_focus(html, HTML_FOCUS_TEXTAREA,
					focus_owner, true, 0, 0, 0, NULL);
		} else {
			union html_focus_owner focus_owner;
			focus_owner.textarea = box;
			html_webos_caret_note(box);
			html_set_focus(html, HTML_FOCUS_TEXTAREA,
					focus_owner, false,
					msg->data.caret.pos.x,
					msg->data.caret.pos.y,
					msg->data.caret.pos.height,
					msg->data.caret.pos.clip);
		}
		break;

	case TEXTAREA_MSG_TEXT_MODIFIED:
		form_gadget_update_value(gadget,
					 strndup(msg->data.modified.text,
						 msg->data.modified.len));
		break;
	}
}


/**
 * Give a text control's placeholder the colour and opacity its
 * ::placeholder rules say, if any.
 */
static void box_textarea_placeholder_style(struct box *box)
{
	const css_computed_style *ps = box->styles == NULL ? NULL :
			box->styles->styles[CSS_PSEUDO_ELEMENT_PLACEHOLDER];
	css_color own = 0xff000000, col = 0xff000000;
	css_fixed op = INTTOFIX(1);
	int percent = TEXTAREA_PLACEHOLDER_PERCENT, align = 0;

	css_computed_color(box->style, &own);
	col = own;
	if (ps != NULL) {
		css_computed_color(ps, &col);
		if (col != own)
			percent = (int)(col >> 24) * 100 / 255;
		if (css_computed_opacity(ps, &op) == CSS_OPACITY_SET)
			percent = FIXTOINT(FMUL(op, INTTOFIX(percent)));
		if (css_computed_visibility(ps) == CSS_VISIBILITY_HIDDEN)
			percent = 0;
		if (percent < 0)
			percent = 0;
		if (percent > 100)
			percent = 100;
		/* (the field's own text-align is not one its text follows) */
		switch (css_computed_text_align(ps)) {
		case CSS_TEXT_ALIGN_CENTER:
		case CSS_TEXT_ALIGN_LIBCSS_CENTER:
			align = 1;
			break;
		case CSS_TEXT_ALIGN_RIGHT:
		case CSS_TEXT_ALIGN_LIBCSS_RIGHT:
			align = 2;
			break;
		default:
			break;
		}
		if (css_computed_text_align(ps) ==
				css_computed_text_align(box->style))
			align = 0;
	}
	textarea_set_placeholder_style(box->gadget->data.text.ta,
			nscss_color_to_ns(col), percent, align);
}

/* Exported interface, documented in box_textarea.h */
void box_textarea_placeholder_text(struct box *box, struct dom_node *node)
{
	dom_string *ph = NULL;

	if (box->gadget == NULL || (box->gadget->type != GADGET_TEXTBOX &&
			box->gadget->type != GADGET_PASSWORD &&
			box->gadget->type != GADGET_TEXTAREA) ||
			box->gadget->data.text.ta == NULL)
		return;

	if (dom_element_get_attribute(node, corestring_dom_placeholder,
			&ph) != DOM_NO_ERR)
		ph = NULL;
	textarea_set_placeholder(box->gadget->data.text.ta,
			ph != NULL ? dom_string_data(ph) : NULL,
			ph != NULL ? dom_string_byte_length(ph) : 0);
	if (ph != NULL)
		dom_string_unref(ph);
}

/* Exported interface, documented in box_textarea.h */
bool box_textarea_create_textarea(html_content *html,
		struct box *box, struct dom_node *node)
{
	dom_string *dom_text = NULL;
	dom_exception err;
	textarea_setup ta_setup;
	textarea_flags ta_flags;
	plot_font_style_t fstyle = {
		.family = PLOT_FONT_FAMILY_SANS_SERIF,
		.size = 10 * PLOT_STYLE_SCALE,
		.weight = 400,
		.flags = FONTF_NONE,
		.background = 0,
		.foreground = 0,
	};
	bool read_only = false;
	bool disabled = false;
	struct form_control *gadget = box->gadget;
	const char *text;

	assert(gadget != NULL);
	assert(gadget->type == GADGET_TEXTAREA ||
			gadget->type == GADGET_TEXTBOX ||
			gadget->type == GADGET_PASSWORD);

	if (gadget->type == GADGET_TEXTAREA) {
		dom_html_text_area_element *textarea =
				(dom_html_text_area_element *) node;
		ta_flags = TEXTAREA_MULTILINE;

		err = dom_html_text_area_element_get_read_only(
				textarea, &read_only);
		if (err != DOM_NO_ERR)
			return false;

		err = dom_html_text_area_element_get_disabled(
				textarea, &disabled);
		if (err != DOM_NO_ERR)
			return false;

		/* Get the textarea's initial content */
		err = dom_html_text_area_element_get_value(textarea, &dom_text);
		if (err != DOM_NO_ERR)
			return false;

	} else {
		dom_html_input_element *input = (dom_html_input_element *) node;

		err = dom_html_input_element_get_read_only(
				input, &read_only);
		if (err != DOM_NO_ERR)
			return false;

		err = dom_html_input_element_get_disabled(
				input, &disabled);
		if (err != DOM_NO_ERR)
			return false;

		if (gadget->type == GADGET_PASSWORD)
			ta_flags = TEXTAREA_PASSWORD;
		else
			ta_flags = TEXTAREA_DEFAULT;

		/* Get initial text */
		err = dom_html_input_element_get_value(input, &dom_text);
		if (err != DOM_NO_ERR)
			return false;
	}

	if (dom_text != NULL) {
		text = dom_string_data(dom_text);
	} else {
		/* No initial text, or failed reading it;
		 * use a blank string */
		text = "";
	}

	if (read_only || disabled)
		ta_flags |= TEXTAREA_READONLY;

	gadget->data.text.data.gadget = gadget;

	/* a layout rebuild (rebox) makes new boxes for the same control: keep
	 * its text widget, so the caret, selection, scroll and any text not
	 * yet synced survive (a fresh one put the caret back at the start
	 * while the user typed, and leaked the old one) */
	if (gadget->data.text.ta != NULL) {
		const unsigned int m = TEXTAREA_DEFAULT | TEXTAREA_MULTILINE |
				TEXTAREA_PASSWORD | TEXTAREA_READONLY;
		if ((textarea_get_flags(gadget->data.text.ta) & m) ==
		    (ta_flags & m)) {
			if (dom_text != NULL)
				dom_string_unref(dom_text);
			box_textarea_placeholder_text(box, node);
			box_textarea_placeholder_style(box);
			return true;
		}
		textarea_destroy(gadget->data.text.ta);
		gadget->data.text.ta = NULL;
		if (gadget->data.text.initial != NULL) {
			dom_string_unref(gadget->data.text.initial);
			gadget->data.text.initial = NULL;
		}
	}

	/* Reset to correct values by layout */
	ta_setup.width = 200;
	ta_setup.height = 20;
	ta_setup.pad_top = 4;
	ta_setup.pad_right = 4;
	ta_setup.pad_bottom = 4;
	ta_setup.pad_left = 4;

	/* Set remaining data */
	ta_setup.border_width = 0;
	ta_setup.border_col = 0x000000;
	ta_setup.text = fstyle;
	ta_setup.text.background = NS_TRANSPARENT;
	/* Make selected text either black or white, as gives greatest contrast
	 * with background colour. */
#ifdef __webos__
	/* yellow selection with the text colour kept, as in the webOS browser */
	ta_setup.selected_bg = 0x0066FEFE;
	ta_setup.selected_text = fstyle.foreground;
#else
	ta_setup.selected_bg = fstyle.foreground;
	ta_setup.selected_text = colour_to_bw_furthest(ta_setup.selected_bg);
#endif

	/* Hand reference to dom text over to gadget */
	gadget->data.text.initial = dom_text;

	gadget->data.text.ta = textarea_create(ta_flags, &ta_setup,
			box_textarea_callback, &gadget->data.text.data);

	if (gadget->data.text.ta == NULL) {
		return false;
	}

	if (!textarea_set_text(gadget->data.text.ta, text))
		return false;
	box_textarea_max_length(gadget);

	box_textarea_placeholder_text(box, node);
	box_textarea_placeholder_style(box);

	return true;
}
