/*
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 * Licensed under the GNU General Public License, version 2.
 */

/**
 * \file
 * Saved logins: finding the user name and password fields of a page.
 *
 * The page side only notices that a login was submitted or that a login
 * field was tapped, and fills fields in when told to.  The front end asks
 * the user and keeps the passwords.  Only the top level page is considered,
 * and only over https (or from this device itself).
 */

#ifndef NETSURF_HTML_LOGIN_H
#define NETSURF_HTML_LOGIN_H

#include <stdbool.h>

struct content;
struct dom_node;
struct form_control;
struct html_content;

/** a form (or, for NULL, the fields in no form) is about to be submitted */
void html_login_submit(struct html_content *html, struct dom_node *form);

/** the user tapped a text field */
void html_login_tap(struct html_content *html, struct form_control *control);

/**
 * Fill a login in where the user last tapped.
 *
 * \param c       content showing now
 * \param origin  origin the login belongs to; must be that of the content
 * \return true if a password or user name was filled in
 */
bool html_login_fill(struct content *c, const char *origin,
		const char *user, const char *pass);

/** the page goes: a login being sent for it is not */
void html_login_forget(struct html_content *html);

#endif
