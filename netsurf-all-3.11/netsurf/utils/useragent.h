/*
 * Copyright 2007 Daniel Silverstone <dsilvers@digital-scurf.org>
 * Copyright 2007 Rob Kendrick <rjek@netsurf-browser.org>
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

#ifndef _NETSURF_UTILS_USERAGENT_H_
#define _NETSURF_UTILS_USERAGENT_H_

#include <stdbool.h>

/** Retrieve the core user agent for this release.
 *
 * The string returned can be relied upon to exist for the duration of
 * the execution of the program. There is no need to copy it.
 */
const char * user_agent_string(void);

/** Free any memory allocated for the user_agent_string
 *
 * After calling this, the value returned by \ref user_agent_string()
 * is to be considered invalid.
 */
void free_user_agent_string(void);

#ifdef __webos__
struct nsurl;

/** A page is about to be fetched: it and what it loads are asked for with
 * the agent its site is to be given. */
void user_agent_page(struct nsurl *url);

/** Whether a site is asked for its mobile pages: the preference, unless
 * chosen otherwise for that site. */
bool user_agent_site_mobile(struct nsurl *url);

/** Ask a site for its mobile pages or not from now on.
 * \param keep whether the choice is saved */
void user_agent_site_set(struct nsurl *url, bool mobile, bool keep);

/** A page asked for as a mobile one only led back to itself (some sites have
 * a rule for "webOS" that goes nowhere): give its site a plainer agent until
 * RadSurf ends.
 * \param url the page, or NULL for the one being fetched
 * \param most how plain: 1 without "webOS", 2 the desktop agent
 * \return true if there is one still to try, false if all were */
bool user_agent_site_plainer(struct nsurl *url, int most);

/** A site refused a page to the agent it was asked with (403).
 * \return true if there is another name of ours to try, once */
bool user_agent_site_refused(struct nsurl *url);

/** What the page now fetched is asked for as: "mobile", "desktop" ... */
const char *user_agent_kind(void);

/** Whether a page is a mobile one, as far as can be told: it was asked for as
 * one, or its address is that of a mobile site. */
bool user_agent_page_mobile(struct nsurl *url);

/** The page being fetched is somewhere else: a redirect. */
void user_agent_page_sent(struct nsurl *from, struct nsurl *to);

/** The desktop site's address for a page of a mobile site (many go on
 * showing it to a desktop browser).
 * \return the address, owned by the caller, or NULL if it is no such page */
struct nsurl *user_agent_desktop_url(struct nsurl *url);

/** A file of choices as it was when last read */
struct site_file {
	bool known;
	long long time, size;
	unsigned long long ino;
};

/** Whether a file of choices per site is to be read (again): the first time,
 * and after another window changed it. */
bool site_file_changed(const char *path, struct site_file *was);

/** The page to open instead of one on a mobile site that is known to be shut
 * to us, owned by the caller, or NULL to open what was asked for. */
struct nsurl *user_agent_page_instead(struct nsurl *url);

/** Whether the user allowed adverts on a site ("Allow Ads"). */
bool site_ads_allowed(struct nsurl *url);

/** Whether adverts are allowed on the page being loaded or shown (what its
 * frames load counts as the page's). */
bool site_ads_page_allowed(void);

/** Allow adverts on a site or not from now on.
 * \param keep whether the choice is saved */
void site_ads_set(struct nsurl *url, bool allow, bool keep);
#endif

#endif
