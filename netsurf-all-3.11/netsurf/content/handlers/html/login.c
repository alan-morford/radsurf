/*
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 * Licensed under the GNU General Public License, version 2.
 */

/**
 * \file
 * Saved logins: finding the user name and password fields of a page.
 */

#ifdef __webos__

#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <dom/dom.h>

#include "utils/corestrings.h"
#include "utils/nsurl.h"
#include "netsurf/content.h"
#include "content/content_protected.h"
#include "css/utils.h"
#include "netsurf/browser_window.h"
#include "desktop/browser_private.h"
#include "desktop/textarea.h"

#include "html/html.h"
#include "html/private.h"
#include "html/box.h"
#include "html/form_internal.h"
#include "html/login.h"

/* front end (webos.c) */
void webos_login_submitted(const char *origin, const char *user,
		const char *pass);
void webos_login_tapped(const char *origin);

/** the fields of one login form */
struct login_fields {
	struct form_control *user;	/**< user name, or NULL */
	struct form_control *pass[3];	/**< password fields, in order */
	int npass;
	bool new_pass;		/**< the page asks for a new password */
};

/** form and page last tapped in: only compared, never followed */
static const void *tapped_form, *tapped_page;

/** user name given on a page of its own, before the password's page */
static char *step_origin, *step_user;

/** wipe and free a string that may hold a password */
static void login_wipe(char *s)
{
	volatile char *p = s;

	if (s == NULL)
		return;
	while (*p != '\0')
		*p++ = '\0';
	free(s);
}

/** scheme://host[:port] logins may be kept for, or NULL.  Caller frees. */
static char *login_origin(nsurl *url)
{
	const char *u, *host, *end, *at;
	char *o;
	size_t n;

	if (url == NULL)
		return NULL;
	u = nsurl_access(url);
	host = strstr(u, "://");
	if (host == NULL)
		return NULL;
	host += 3;
	end = host + strcspn(host, "/?#");
	/* user:password@ is no part of it */
	at = memchr(host, '@', end - host);
	if (at != NULL)
		host = at + 1;
	n = end - host;
	if (n == 0)
		return NULL;
	if (strncmp(u, "https://", 8) != 0) {
		/* pages from this device itself cannot be listened to */
		size_t h = strcspn(host, ":/?#");
		if (strncmp(u, "http://", 7) != 0 ||
		    !((h == 9 && strncmp(host, "127.0.0.1", 9) == 0) ||
		      (h == 9 && strncmp(host, "localhost", 9) == 0)))
			return NULL;
	}
	o = malloc(n + 9);
	if (o != NULL)
		sprintf(o, "%s%.*s", u[4] == 's' ? "https://" : "http://",
				(int) n, host);
	return o;
}

/** the origin of a page logins are handled on, or NULL */
static char *login_page_origin(html_content *html)
{
	/* not in frames: whose page asks would not be clear to the user */
	if (html == NULL || html->bw == NULL || html->bw->parent != NULL)
		return NULL;
	return login_origin(content_get_url(&html->base));
}

/** whether a control's autocomplete attribute has a word */
static bool login_autocomplete(const struct form_control *c, const char *word,
		bool prefix)
{
	dom_string *name, *val = NULL;
	bool found = false;
	size_t wl = strlen(word);

	if (c->node == NULL || dom_string_create(
			(const uint8_t *) "autocomplete", 12, &name) !=
			DOM_NO_ERR)
		return false;
	if (dom_element_get_attribute(c->node, name, &val) == DOM_NO_ERR &&
	    val != NULL) {
		const char *s = dom_string_data(val);
		const char *e = s + dom_string_byte_length(val);
		while (s < e && !found) {
			size_t n = 0;
			while (s < e && (*s == ' ' || *s == '\n' || *s == '\t'))
				s++;
			while (s + n < e && s[n] != ' ' && s[n] != '\n' &&
					s[n] != '\t')
				n++;
			found = (prefix ? n >= wl : n == wl) &&
					strncasecmp(s, word, wl) == 0;
			s += n;
		}
		dom_string_unref(val);
	}
	dom_string_unref(name);
	return found;
}

/** whether the user can see (and so means) a field */
static bool login_visible(const struct form_control *c)
{
	return c->box != NULL && c->box->style != NULL &&
		c->box->width != UNKNOWN_WIDTH &&
		c->box->width > 8 && c->box->height > 4 &&
		css_computed_visibility(c->box->style) ==
				CSS_VISIBILITY_VISIBLE;
}

/** the form element a control is in, as an address to compare */
static const void *login_form_of(const struct form_control *c)
{
	dom_node *f = html_forms_dom_form(c);

	if (f == NULL)
		return NULL;
	dom_node_unref(f);	/* the document keeps it */
	return f;
}

static bool login_has_text(const struct form_control *c)
{
	return c->value != NULL && c->value[0] != '\0';
}

/**
 * Find the login fields of a form.  By the DOM, as forms made by scripts
 * are not in the list of forms (their controls are).
 */
static void login_find(html_content *html, const void *form,
		struct login_fields *l)
{
	struct form *f;
	struct form_control *c, *text = NULL, *named = NULL, *hidden = NULL;
	struct form_control *passkey = NULL;
	bool later = false;

	memset(l, 0, sizeof *l);
	for (f = html->forms; f != NULL; f = f->prev) {
		for (c = f->controls; c != NULL; c = c->next) {
			if (c->type != GADGET_TEXTBOX &&
			    c->type != GADGET_PASSWORD &&
			    c->type != GADGET_HIDDEN)
				continue;
			if (c->disabled || c->node == NULL ||
			    login_form_of(c) != form)
				continue;
			if (c->type == GADGET_HIDDEN || !login_visible(c)) {
				if (c->type == GADGET_PASSWORD)
					later = true;
				/* the name given a page earlier is often
				 * passed on out of sight */
				if (hidden == NULL && login_has_text(c) &&
				    (strchr(c->value, '@') != NULL ||
				     login_autocomplete(c, "username", false)))
					hidden = c;
				continue;
			}
			/* card numbers and one time codes are no logins */
			if (login_autocomplete(c, "cc-", true) ||
			    login_autocomplete(c, "one-time-code", false))
				continue;
			if (c->type == GADGET_PASSWORD) {
				if (login_autocomplete(c, "new-password",
						false))
					l->new_pass = true;
				if (l->npass < 3)
					l->pass[l->npass++] = c;
			} else {
				if (login_autocomplete(c, "username", false))
					named = c;
				if (login_autocomplete(c, "webauthn", false))
					passkey = c;
				if (l->npass == 0)
					text = c;
			}
		}
	}
	if (l->npass > 1)
		l->new_pass = true;
	/* without a password to see, a field counts that is marked as a user
	 * name, that takes passkeys, or whose form has the password out of
	 * sight (pages that ask for the name first) */
	l->user = named != NULL ? named : l->npass > 0 ? text :
			passkey != NULL ? passkey : later ? text : NULL;
	if (l->user == NULL && l->npass > 0)
		l->user = hidden;
}

/* exported interface documented in html/login.h */
void html_login_submit(html_content *html, dom_node *form)
{
	char *origin = login_page_origin(html);
	struct login_fields l;
	const char *user, *pass;

	if (origin == NULL)
		return;
	login_find(html, form, &l);
	user = l.user != NULL && login_has_text(l.user) ? l.user->value : NULL;

	if (l.npass == 0) {
		if (user != NULL) {
			free(step_origin);
			free(step_user);
			step_origin = strdup(origin);
			step_user = strdup(user);
		}
		free(origin);
		return;
	}

	/* old, new (and new again) when a password is changed; new and new
	 * again when an account is made */
	pass = l.npass == 1 ? l.pass[0]->value : l.pass[1]->value;
	if (user == NULL && step_origin != NULL && step_user != NULL &&
	    strcmp(step_origin, origin) == 0)
		user = step_user;
	if (pass != NULL && pass[0] != '\0')
		webos_login_submitted(origin, user != NULL ? user : "", pass);
	free(origin);
}

/* exported interface documented in html/login.h */
void html_login_tap(html_content *html, struct form_control *control)
{
	struct login_fields l;
	const void *form;
	char *origin;

	if (control->type != GADGET_TEXTBOX && control->type != GADGET_PASSWORD)
		return;
	origin = login_page_origin(html);
	if (origin == NULL)
		return;
	form = login_form_of(control);
	login_find(html, form, &l);
	/* nothing to offer once there is a password */
	if (!l.new_pass && (l.npass == 0 || !login_has_text(l.pass[0])) &&
	    (control == l.user || control == l.pass[0])) {
		tapped_form = form;
		tapped_page = html;
		webos_login_tapped(origin);
	}
	free(origin);
}

/** put text in a field, as if it was typed */
static bool login_set(html_content *html, struct form_control *c,
		const char *text)
{
	dom_node *node;
	char *value;

	if (c == NULL || text[0] == '\0' || !login_visible(c) ||
	    (c->type != GADGET_TEXTBOX && c->type != GADGET_PASSWORD) ||
	    c->data.text.ta == NULL || c->node == NULL)
		return false;
	value = strdup(text);
	if (value == NULL)
		return false;
	if (!textarea_set_text(c->data.text.ta, text)) {
		login_wipe(value);
		return false;
	}
	form_gadget_update_value(c, value);	/* takes the copy */
	html__redraw_a_box(html, c->box);

	/* scripts may rebuild the form in these: c is not used after */
	node = dom_node_ref((dom_node *) c->node);
	fire_generic_dom_event(corestring_dom_input, node, true, false);
	fire_generic_dom_event(corestring_dom_change, node, true, false);
	dom_node_unref(node);
	return true;
}

/* exported interface documented in html/login.h */
bool html_login_fill(struct content *c, const char *origin,
		const char *user, const char *pass)
{
	html_content *html = (html_content *) c;
	struct login_fields l;
	char *here;
	bool ok, done;

	if (c == NULL || c->handler->type() != CONTENT_HTML)
		return false;
	/* the page may have changed since the user was asked */
	here = login_page_origin(html);
	ok = here != NULL && strcmp(here, origin) == 0 && tapped_page == html;
	free(here);
	if (!ok)
		return false;

	login_find(html, tapped_form, &l);
	if (l.new_pass)
		return false;
	done = login_set(html, l.user, user);
	/* a script may have changed the form: look again */
	login_find(html, tapped_form, &l);
	if (l.npass == 1 && !l.new_pass)
		done = login_set(html, l.pass[0], pass) || done;
	return done;
}

#endif
