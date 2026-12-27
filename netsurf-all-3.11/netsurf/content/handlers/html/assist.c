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
 * Help with typing on the on screen keyboard: capitals at the start of a
 * sentence, and the correction of a mistyped word once it is finished.
 *
 * The system does this for its own text fields only.  Its settings for it
 * (Text Assist) are followed.
 */

#ifdef __webos__

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <dom/dom.h>

#include "utils/corestrings.h"
#include "netsurf/content.h"
#include "content/content_protected.h"
#include "css/utils.h"
#include "netsurf/keypress.h"
#include "desktop/textarea.h"
#include "html/html.h"
#include "html/private.h"
#include "html/box.h"
#include "html/form_internal.h"

#define WORD_MAX 40	/* bytes */
#define REJECTS 16
#define ASKS 4

/* frontends/framebuffer */
extern bool webos_keyboard_over(void);
extern bool webos_spell_ask(const char *word, unsigned int serial);
void html_webos_assist_prefs(bool caps, bool spell);
void html_webos_assist_reply(unsigned int serial, const char *text);

/** what the user has the system do, see there */
static bool want_caps = true, want_spell = true;

enum caps { CAPS_NONE, CAPS_SENTENCES, CAPS_WORDS, CAPS_ALL };

/** a word in a text control */
struct word {
	html_content *c;		/**< NULL: none */
	struct form_control *g;
	unsigned int serial;
	size_t start;			/**< in the text, bytes */
	char word[WORD_MAX + 1];	/**< as typed */
	char fixed[WORD_MAX + 1];	/**< put in its place */
};

/** the words asked about: on a slow page several may be on their way */
static struct word asked[ASKS];
static unsigned int serial;

/** the word corrected last, for a backspace to take back */
static struct word fix;

/** words the user took back, not to be corrected again */
static char reject[REJECTS][WORD_MAX + 1];
static unsigned int reject_n;

/** the last capital made here, and one that was taken back */
static struct {
	struct form_control *g;
	size_t at;
} cap_made, cap_off;

/* exported interface documented in html/private.h */
void html_webos_assist_forget(html_content *c)
{
	int i;

	for (i = 0; i < ASKS; i++)
		if (asked[i].c == c)
			memset(&asked[i], 0, sizeof asked[i]);
	if (fix.c == c)
		memset(&fix, 0, sizeof fix);
	cap_made.g = cap_off.g = NULL;
}

/** (called by the front end) what the system is set to do */
void html_webos_assist_prefs(bool caps, bool spell)
{
	want_caps = caps;
	want_spell = spell;
}

/** an attribute's value in lower case; false if it is not there */
static bool attr(dom_node *n, const char *name, char *out, size_t size)
{
	dom_string *s, *val = NULL;
	size_t i, l;

	out[0] = 0;
	if (n == NULL || dom_string_create((const uint8_t *) name,
			strlen(name), &s) != DOM_NO_ERR)
		return false;
	if (dom_element_get_attribute(n, s, &val) != DOM_NO_ERR)
		val = NULL;
	dom_string_unref(s);
	if (val == NULL)
		return false;
	l = dom_string_byte_length(val);
	for (i = 0; i < l && i < size - 1; i++) {
		char ch = dom_string_data(val)[i];
		out[i] = ch >= 'A' && ch <= 'Z' ? ch + 32 : ch;
	}
	out[i] = 0;
	dom_string_unref(val);
	return true;
}

/** Which help a field is to have: none where not plain language is typed */
static void field_wants(struct form_control *g, enum caps *caps, bool *spell)
{
	static const char * const codes[] = {
		/* names of fields for a login, an address, a code */
		"user", "login", "email", "e-mail", "passw", "captcha",
		"code", "coupon", "url", "query", "search"
	};
	const struct form_control *o;
	dom_node *n = g->node;
	char a[80];
	size_t i;

	*caps = CAPS_NONE;
	*spell = false;
	if ((g->type != GADGET_TEXTBOX && g->type != GADGET_TEXTAREA) ||
	    n == NULL || g->data.text.ta == NULL ||
	    (textarea_get_flags(g->data.text.ta) & TEXTAREA_READONLY))
		return;
	if (g->type == GADGET_TEXTBOX) {
		if (attr(n, "type", a, sizeof a) && a[0] != 0 &&
		    strcmp(a, "text") != 0)
			return;
		if (g->maxlength < 8)
			return;
		/* the user name goes with a password */
		for (o = g->form != NULL ? g->form->controls : NULL; o != NULL;
				o = o->next)
			if (o->type == GADGET_PASSWORD)
				return;
		for (i = 0; i < sizeof codes / sizeof *codes; i++) {
			if (attr(n, "name", a, sizeof a) &&
			    strstr(a, codes[i]) != NULL)
				return;
			if (attr(n, "id", a, sizeof a) &&
			    strstr(a, codes[i]) != NULL)
				return;
		}
	}
	if (attr(n, "inputmode", a, sizeof a) && a[0] != 0 &&
	    strcmp(a, "text") != 0)
		return;
	if (attr(n, "role", a, sizeof a) && (strcmp(a, "searchbox") == 0 ||
			strcmp(a, "combobox") == 0))
		return;

	*caps = CAPS_SENTENCES;
	/* the dictionary is English: not for a page that is not */
	*spell = true;
	for (n = dom_node_ref(g->node); n != NULL; ) {
		dom_node *up = NULL;
		dom_node_type type;
		if (dom_node_get_node_type(n, &type) == DOM_NO_ERR &&
		    type == DOM_ELEMENT_NODE &&
		    attr(n, "lang", a, sizeof a) && a[0] != 0) {
			*spell = strncmp(a, "en", 2) == 0;
			dom_node_unref(n);
			break;
		}
		if (dom_node_get_parent_node(n, &up) != DOM_NO_ERR)
			up = NULL;
		dom_node_unref(n);
		n = up;
	}
	n = g->node;
	if (attr(n, "autocomplete", a, sizeof a) && a[0] != 0 &&
	    strcmp(a, "on") != 0 && strcmp(a, "off") != 0) {
		/* a name, an address: a word there may well be unknown */
		*spell = false;
		if (strstr(a, "username") || strstr(a, "email") ||
		    strstr(a, "password") || strstr(a, "code") ||
		    strstr(a, "url") || strstr(a, "cc-"))
			*caps = CAPS_NONE;
	}
	if ((attr(n, "autocorrect", a, sizeof a) && strcmp(a, "off") == 0) ||
	    (attr(n, "spellcheck", a, sizeof a) && strcmp(a, "false") == 0))
		*spell = false;
	if (!attr(n, "autocapitalize", a, sizeof a) && g->form != NULL &&
	    !g->form->orphans)
		attr(g->form->node, "autocapitalize", a, sizeof a);
	if (strcmp(a, "none") == 0 || strcmp(a, "off") == 0)
		*caps = CAPS_NONE;
	else if (strcmp(a, "words") == 0)
		*caps = CAPS_WORDS;
	else if (strcmp(a, "characters") == 0)
		*caps = CAPS_ALL;
}

/** the control being typed in, with the caret and no selection */
static struct form_control *field(html_content *c, const char **text,
		size_t *caret)
{
	struct form_control *g;
	unsigned int len;
	int at;

	if (c->focus_type != HTML_FOCUS_TEXTAREA ||
	    c->focus_owner.textarea == NULL ||
	    (g = c->focus_owner.textarea->gadget) == NULL ||
	    (g->type != GADGET_TEXTBOX && g->type != GADGET_TEXTAREA) ||
	    g->data.text.ta == NULL)
		return NULL;
	*text = textarea_data(g->data.text.ta, &len);
	at = textarea_caret_byte(g->data.text.ta);
	if (len <= 1)	/* (its end is counted) */
		at = 0;		/* a script may have emptied it, the caret stays */
	if (at < 0 || *text == NULL || (unsigned int) at > len)
		return NULL;
	*caret = at;
	return g;
}

/* exported interface documented in html/private.h */
uint32_t html_webos_autocap(html_content *c, const char *tail, int n,
		uint32_t key, bool typed)
{
	const char *t;
	struct form_control *g;
	size_t at, i;
	bool space = false, start = false, spell;
	enum caps caps;

	if (!((key >= 'a' && key <= 'z') ||
	      (key >= 0xE0 && key <= 0xFE && key != 0xF7)) || !want_caps ||
	    !webos_keyboard_over() || (g = field(c, &t, &at)) == NULL)
		return key;

	/* (the letters in tail are on their way into the text) */
#define BEFORE(i) ((i) > at ? tail[(i) - at - 1] : t[(i) - 1])
	i = at + n;
	/* an opening quote or bracket belongs to the word */
	while (i > 0 && strchr("\"'([", BEFORE(i)) != NULL)
		i--;
	for (; i > 0 && BEFORE(i) == ' '; i--)
		space = true;
	if (i == 0 || BEFORE(i) == '\n') {
		start = true;
	} else if (space) {
		while (i > 1 && strchr("\"')]", BEFORE(i)) != NULL)
			i--;
		start = strchr(".!?", BEFORE(i)) != NULL;
	}
#undef BEFORE

	field_wants(g, &caps, &spell);
	if (!(caps == CAPS_ALL || (caps == CAPS_WORDS && (space || start)) ||
	      (caps == CAPS_SENTENCES && start)))
		return key;
	at += n;
	if (cap_off.g == g && cap_off.at == at) {
		/* the user had it off (this time) */
		if (typed)
			cap_off.g = NULL;
		return key;
	}
	if (typed) {
		cap_made.g = g;
		cap_made.at = at;
	}
	return key - 32;
}

/* exported interface documented in html/private.h */
bool html_webos_assist_delete(html_content *c)
{
	const char *t;
	size_t at, l;
	struct form_control *g = field(c, &t, &at);

	if (g == NULL)
		return false;
	if (cap_made.g == g && cap_made.at + 1 == at)
		cap_off = cap_made;
	cap_made.g = NULL;

	/* straight after a correction: it was not wanted */
	l = strlen(fix.fixed);
	if (fix.c != c || fix.g != g || l == 0)
		return false;
	fix.c = NULL;
	if (at <= fix.start + l || strncmp(t + fix.start, fix.fixed, l) != 0)
		return false;
	for (l += fix.start; l < at; l++)
		if (strchr(" .,!?;:)\"'", t[l]) == NULL)
			return false;
	strcpy(reject[reject_n++ % REJECTS], fix.word);
	textarea_correct(g->data.text.ta, fix.start,
			fix.start + strlen(fix.fixed), fix.word);
	return true;
}

/** may this byte be in a word? */
static bool in_word(const char *t, size_t i)
{
	unsigned char ch = t[i];
	return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
		ch >= 0x80 || ch == '\'';
}

/* exported interface documented in html/private.h */
void html_webos_assist_typed(html_content *c, uint32_t key)
{
	const char *t;
	struct form_control *g;
	size_t at, s, e, i;
	enum caps caps;
	bool spell;
	struct word *w;

	/* (backspace takes back only what was just corrected) */
	fix.c = NULL;
	if (key != ' ')
		return;
	if (!want_spell || !webos_keyboard_over() ||
	    (g = field(c, &t, &at)) == NULL || at < 2 || t[at - 1] != ' ')
		return;
	e = at - 1;
	while (e > 0 && strchr(".,!?;:)\"'", t[e - 1]) != NULL)
		e--;
	for (s = e; s > 0 && in_word(t, s - 1); s--)
		;
	while (s < e && t[s] == '\'')
		s++;
	if (s == e || e - s > WORD_MAX)
		return;
	/* a@b.c, #tag, x/y, 3rd: not a word of a language */
	if (s > 0 && strchr(" \n\"'(", t[s - 1]) == NULL)
		return;
	for (i = s + 1; i < e; i++)
		if (t[i] >= 'A' && t[i] <= 'Z')
			return;
	field_wants(g, &caps, &spell);
	if (!spell)
		return;
	w = &asked[++serial % ASKS];
	w->c = NULL;
	memcpy(w->word, t + s, e - s);
	w->word[e - s] = 0;
	for (i = 0; i < REJECTS; i++)
		if (strcasecmp(reject[i], w->word) == 0)
			return;
	w->start = s;
	w->g = g;
	w->serial = serial;
	if (webos_spell_ask(w->word, serial))
		w->c = c;
}

/** (called by the front end) the word to have instead, or "" */
void html_webos_assist_reply(unsigned int n, const char *text)
{
	struct word *w = &asked[n % ASKS];
	html_content *c = w->c;
	struct form_control *g;
	dom_node *node;
	const char *t;
	size_t at, l = strlen(w->word);
	int i;

	if (c == NULL || n != w->serial)
		return;
	w->c = NULL;
	/* the same field, with the word still in it as it was */
	if (text[0] == 0 || strlen(text) > WORD_MAX ||
	    strcmp(text, w->word) == 0 || c->webos_closed || c->reflowing ||
	    (g = field(c, &t, &at)) == NULL || g != w->g ||
	    at <= w->start + l || strncmp(t + w->start, w->word, l) != 0 ||
	    in_word(t, w->start + l) ||
	    (w->start > 0 && in_word(t, w->start - 1)))
		return;
	fix = *w;
	fix.c = c;
	strcpy(fix.fixed, text);
	for (i = 0; i < ASKS; i++)
		if (asked[i].c == c && asked[i].g == g &&
		    asked[i].start > fix.start)
			asked[i].start += strlen(text) - l;
	node = dom_node_ref((dom_node *) g->node);
	textarea_correct(g->data.text.ta, fix.start, fix.start + l, text);
	fire_generic_dom_event(corestring_dom_input, node, true, false);
	dom_node_unref(node);
}

#endif
