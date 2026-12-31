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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "utils/config.h"
#include "utils/utsname.h"
#include "desktop/version.h"
#include "utils/log.h"
#include "utils/useragent.h"

static const char *core_user_agent_string = NULL;

#ifndef NETSURF_UA_FORMAT_STRING
#define NETSURF_UA_FORMAT_STRING "Mozilla/5.0 (%s) NetSurf/%d.%d"
#endif

/**
 * Prepare core_user_agent_string with a string suitable for use as a
 * user agent in HTTP requests.
 */
static void
user_agent_build_string(void)
{
        struct utsname un;
        const char *sysname = "Unknown";
        char *ua_string;
        int len;

        if (uname(&un) >= 0) {
                sysname = un.sysname;
                if (strcmp(sysname, "Linux") == 0) {
			/* Force desktop, not mobile */
                        sysname = "X11; Linux";
                }
        }

        len = snprintf(NULL, 0, NETSURF_UA_FORMAT_STRING,
                       sysname,
                       netsurf_version_major,
                       netsurf_version_minor);
        ua_string = malloc(len + 1);
        if (!ua_string) {
                /** \todo this needs handling better */
                return;
        }
        snprintf(ua_string, len + 1,
                 NETSURF_UA_FORMAT_STRING,
                 sysname,
                 netsurf_version_major,
                 netsurf_version_minor);

        core_user_agent_string = ua_string;

        NSLOG(netsurf, INFO, "Built user agent \"%s\"",
              core_user_agent_string);
}

#ifdef __webos__
#include <strings.h>
#include <time.h>
#include <sys/stat.h>
#include "utils/nsoption.h"
#include "utils/nsurl.h"
/* phone/tablet style agent for the "Request Mobile Sites" preference */
static char *webos_mobile_ua;

/* sites asked for the other kind of page than the preference says: one
 * "+host" (mobile) or "-host" (desktop) a line */
#define SITE_UA_FILE "/media/internal/.netsurf/SiteUA"
#define SITE_UA_MAX 200
static struct { char *host; bool mobile; } site_ua[SITE_UA_MAX];
static int site_ua_n;
static struct site_file site_ua_file;
static nsurl *ua_page_url;

/* exported interface documented in utils/useragent.h */
bool site_file_changed(const char *path, struct site_file *was)
{
	extern bool webos_private;	/* see webos.h */
	struct stat st;

	/* (a private card's own choices are nowhere but in it) */
	if (was->known && webos_private)
		return false;
	if (stat(path, &st) != 0)
		memset(&st, 0, sizeof st);
	if (was->known && was->time == st.st_mtime &&
	    was->size == st.st_size && was->ino == st.st_ino)
		return false;
	was->known = true;
	was->time = st.st_mtime;
	was->size = st.st_size;
	was->ino = st.st_ino;
	return true;
}

/* how much of a host names the mobile form of a site: "m." and the like
 * before it, or "m." inside it (en.m.wikipedia.org), and where that is */
static size_t host_mobile_part(const char *s, size_t *at)
{
	static const char *const pre[] = { "m.", "mobile.", "touch." };
	const char *dot = strchr(s, '.');
	unsigned int i;

	*at = 0;
	for (i = 0; i < sizeof pre / sizeof pre[0]; i++) {
		size_t n = strlen(pre[i]);
		/* what is left has to be a site still: not m.com */
		if (strncasecmp(s, pre[i], n) == 0 &&
		    strchr(s + n, '.') != NULL)
			return n;
	}
	if (dot != NULL && strncasecmp(dot + 1, "m.", 2) == 0 &&
	    strchr(dot + 3, '.') != NULL) {
		*at = (size_t) (dot + 1 - s);
		return 2;
	}
	return 0;
}

/* host of a url without "www." or what names a mobile site, or NULL: both
 * are one site, and each sends the browser on to the other */
static char *site_ua_key(nsurl *url)
{
	lwc_string *h = url != NULL ?
			nsurl_get_component(url, NSURL_HOST) : NULL;
	size_t at, n;
	char *key;

	if (h == NULL)
		return NULL;
	key = strdup(lwc_string_data(h));
	lwc_string_unref(h);
	if (key == NULL)
		return NULL;
	if (strncasecmp(key, "www.", 4) == 0 && strchr(key + 4, '.') != NULL)
		memmove(key, key + 4, strlen(key + 4) + 1);
	else if ((n = host_mobile_part(key, &at)) != 0)
		memmove(key + at, key + at + n, strlen(key + at + n) + 1);
	return key;
}

/* the name some sites get (user_agent_string) says what kind it is */
static bool url_host_is(nsurl *url, const char *host)
{
	lwc_string *h = url != NULL ?
			nsurl_get_component(url, NSURL_HOST) : NULL;
	bool r;

	if (h == NULL)
		return false;
	r = lwc_string_length(h) == strlen(host) &&
			strncasecmp(lwc_string_data(h), host,
				    strlen(host)) == 0;
	lwc_string_unref(h);
	return r;
}

/* Facebook's mobile site only says "not available on this browser" to us,
 * whatever we call ourselves, and its desktop site works: that is what the
 * preference for mobile sites means there (the choice for the one site still
 * counts), and where links to the mobile one lead. */
static bool site_mobile_is_shut(nsurl *url)
{
	static const char *const hosts[] = { "facebook.com",
		"www.facebook.com", "m.facebook.com", "touch.facebook.com",
		"fb.com", "www.fb.com", "fb.me", "m.me" };
	unsigned int i;

	for (i = 0; i < sizeof hosts / sizeof hosts[0]; i++)
		if (url_host_is(url, hosts[i]))
			return true;
	return false;
}

static bool site_has_own_name(nsurl *url)
{
	return url_host_is(url, "open.spotify.com") ||
			url_host_is(url, "m.soundcloud.com");
}

static int site_ua_find(const char *host)
{
	int i;
	for (i = 0; i < site_ua_n; i++)
		if (strcasecmp(site_ua[i].host, host) == 0)
			return i;
	return -1;
}

/* sites that sent the mobile agent round in circles, and how much plainer
 * theirs is now: 1 without "webOS", 2 the desktop one */
#define SITE_PLAIN_MAX 32
#define SITE_PLAIN_CPU 3	/* desktop, with the processor */
static struct { char *host; int level; } site_plain[SITE_PLAIN_MAX];
static int site_plain_n;

static int site_plain_find(const char *key)
{
	int i;
	for (i = 0; key != NULL && i < site_plain_n; i++)
		if (strcasecmp(site_plain[i].host, key) == 0)
			return i;
	return -1;
}

static void site_ua_load(void)
{
	char line[300];
	FILE *f;

	/* another window may have changed it: each is a process */
	if (!site_file_changed(SITE_UA_FILE, &site_ua_file))
		return;
	while (site_ua_n > 0)
		free(site_ua[--site_ua_n].host);
	f = fopen(SITE_UA_FILE, "r");
	if (f == NULL)
		return;
	while (site_ua_n < SITE_UA_MAX && fgets(line, sizeof line, f) != NULL) {
		line[strcspn(line, "\r\n")] = 0;
		if ((line[0] == '+' || line[0] == '-') && line[1] != 0 &&
		    (site_ua[site_ua_n].host = strdup(line + 1)) != NULL)
			site_ua[site_ua_n++].mobile = line[0] == '+';
	}
	fclose(f);
}

/* exported interface documented in utils/useragent.h */
bool user_agent_site_mobile(nsurl *url)
{
	char *key = site_ua_key(url);
	const char *h = key;
	bool m = (nsoption_bool(webos_mobile_ua) &&
			!site_mobile_is_shut(url)) || site_has_own_name(url);

	site_ua_load();
	/* the host's own entry, else its parent domain's */
	while (h != NULL && *h != 0) {
		int i = site_ua_find(h);
		if (i >= 0) {
			m = site_ua[i].mobile;
			break;
		}
		h = strchr(h, '.');
		if (h != NULL)
			h++;
	}
	free(key);
	return m;
}

/* exported interface documented in utils/useragent.h */
bool user_agent_page_mobile(nsurl *url)
{
	lwc_string *h = url != NULL ?
			nsurl_get_component(url, NSURL_HOST) : NULL;
	size_t at;
	bool m = false;

	if (h != NULL) {
		m = host_mobile_part(lwc_string_data(h), &at) != 0;
		lwc_string_unref(h);
	}
	return m || user_agent_site_mobile(url);
}

/* the address a mobile page was reached by, if it was sent on from there */
static nsurl *sent_from, *sent_to;

/* A site may send a mobile browser to its mobile pages, whose script finds
 * the screen too wide and goes back, for ever (slashdot.org): then it gets
 * the desktop agent. */
static void sent_in_circles(nsurl *from, nsurl *to)
{
	static nsurl *last;
	static struct timespec when;
	static int times;
	struct timespec now;
	lwc_string *h = nsurl_get_component(to, NSURL_HOST);
	size_t at;
	bool mobile = h != NULL &&
			host_mobile_part(lwc_string_data(h), &at) != 0;

	if (h != NULL)
		lwc_string_unref(h);
	if (!mobile)
		return;
	clock_gettime(CLOCK_MONOTONIC, &now);
	if (last != NULL && nsurl_compare(last, from, NSURL_COMPLETE) &&
	    now.tv_sec - when.tv_sec < 10) {
		times++;
	} else {
		times = 1;
		if (last != NULL)
			nsurl_unref(last);
		last = nsurl_ref(from);
	}
	when = now;
	if (times < 3)
		return;
	times = 0;
	if (user_agent_site_plainer(from, 2)) {
		(void) user_agent_site_plainer(from, 2);
		fprintf(stderr, "sent in circles: asking as a desktop\n");
	}
}

/* exported interface documented in utils/useragent.h */
void user_agent_page_sent(nsurl *from, nsurl *to)
{
	char *a, *b;
	bool first = sent_to == NULL ||
			!nsurl_compare(sent_to, from, NSURL_COMPLETE);

	/* (one after another: the first is what was asked for) */
	if (first) {
		if (sent_from != NULL)
			nsurl_unref(sent_from);
		sent_from = nsurl_ref(from);
	}
	if (sent_to != NULL)
		nsurl_unref(sent_to);
	sent_to = nsurl_ref(to);
	a = site_ua_key(sent_from);
	b = site_ua_key(to);
	if (a == NULL || b == NULL || strcasecmp(a, b) != 0) {
		/* another site altogether */
		nsurl_unref(sent_from);
		sent_from = nsurl_ref(to);
	} else if (first) {
		/* (redirects alone are counted where they are followed) */
		sent_in_circles(from, to);
	}
	free(a);
	free(b);
	user_agent_page(to);
}

/* exported interface documented in utils/useragent.h */
nsurl *user_agent_desktop_url(nsurl *url)
{
	lwc_string *h;
	nsurl *r = NULL;
	char *was, *now, *p;
	size_t at, n;

	h = url != NULL ? nsurl_get_component(url, NSURL_HOST) : NULL;
	if (h == NULL)
		return NULL;
	n = host_mobile_part(lwc_string_data(h), &at);
	if (n == 0) {
		lwc_string_unref(h);
		return NULL;
	}
	if (sent_to != NULL && nsurl_compare(sent_to, url, NSURL_COMPLETE)) {
		lwc_string *f = nsurl_get_component(sent_from, NSURL_HOST);
		size_t x;
		bool plain = f != NULL &&
				host_mobile_part(lwc_string_data(f), &x) == 0;
		if (f != NULL)
			lwc_string_unref(f);
		if (plain) {
			lwc_string_unref(h);
			return nsurl_ref(sent_from);
		}
	}
	/* the same address without what names the mobile site: the host is
	 * the first thing after the scheme, but for a user's name */
	was = strdup(nsurl_access(url));
	p = was != NULL ? strstr(was, "://") : NULL;
	if (p != NULL && strncasecmp(p + 3, lwc_string_data(h),
			lwc_string_length(h)) == 0) {
		now = p + 3 + at;
		memmove(now, now + n, strlen(now + n) + 1);
		if (nsurl_create(was, &r) != NSERROR_OK)
			r = NULL;
	}
	free(was);
	lwc_string_unref(h);
	return r;
}

/* exported interface documented in utils/useragent.h */
nsurl *user_agent_page_instead(nsurl *url)
{
	return site_mobile_is_shut(url) && !user_agent_site_mobile(url) ?
			user_agent_desktop_url(url) : NULL;
}

/* exported interface documented in utils/useragent.h */
void user_agent_site_set(nsurl *url, bool mobile, bool keep)
{
	char *key = site_ua_key(url);
	int i;
	FILE *f;

	if (key == NULL)
		return;
	site_ua_load();
	/* (a new chance for a site that had to get a plainer agent) */
	i = site_plain_find(key);
	if (i >= 0)
		site_plain[i].level = 0;
	i = site_ua_find(key);
	if (i >= 0) {
		free(site_ua[i].host);
		site_ua[i] = site_ua[--site_ua_n];
	}
	if (user_agent_site_mobile(url) != mobile) {
		if (site_ua_n == SITE_UA_MAX) {
			/* the oldest makes room */
			free(site_ua[0].host);
			memmove(site_ua, site_ua + 1,
				--site_ua_n * sizeof site_ua[0]);
		}
		site_ua[site_ua_n].host = key;
		site_ua[site_ua_n++].mobile = mobile;
	} else {
		free(key);
	}
	if (!keep || (f = fopen(SITE_UA_FILE ".tmp", "w")) == NULL)
		return;
	for (i = 0; i < site_ua_n; i++)
		fprintf(f, "%c%s\n", site_ua[i].mobile ? '+' : '-',
			site_ua[i].host);
	if (fclose(f) == 0)
		rename(SITE_UA_FILE ".tmp", SITE_UA_FILE);
	(void) site_file_changed(SITE_UA_FILE, &site_ua_file);
}

/* how much plainer the agent for a page is to be */
static int site_plain_level(nsurl *url)
{
	char *key;
	int i;

	if (site_plain_n == 0)
		return 0;
	key = site_ua_key(url);
	i = site_plain_find(key);
	free(key);
	return i >= 0 ? site_plain[i].level : 0;
}

/* exported interface documented in utils/useragent.h */
bool user_agent_site_plainer(nsurl *url, int most)
{
	char *key;
	int i;

	if (url == NULL)
		url = ua_page_url;
	if (!user_agent_site_mobile(url) || site_has_own_name(url) ||
	    (key = site_ua_key(url)) == NULL)
		return false;
	i = site_plain_find(key);
	if (i < 0 && site_plain_n < SITE_PLAIN_MAX) {
		i = site_plain_n++;
		site_plain[i].host = key;
		site_plain[i].level = 0;
	} else {
		free(key);
	}
	if (i < 0 || site_plain[i].level >= most)
		return false;
	site_plain[i].level++;
	return true;
}

/* exported interface documented in utils/useragent.h */
bool user_agent_site_refused(nsurl *url)
{
	char *key;
	int i;

	if (user_agent_site_mobile(url))
		return user_agent_site_plainer(url, 1);
	if ((key = site_ua_key(url)) == NULL)
		return false;
	i = site_plain_find(key);
	if (i < 0 && site_plain_n < SITE_PLAIN_MAX) {
		i = site_plain_n++;
		site_plain[i].host = key;
		site_plain[i].level = 0;
	} else {
		free(key);
	}
	if (i < 0 || site_plain[i].level == SITE_PLAIN_CPU)
		return false;
	site_plain[i].level = SITE_PLAIN_CPU;
	return true;
}

/* exported interface documented in utils/useragent.h */
const char *user_agent_kind(void)
{
	int level = site_plain_level(ua_page_url);

	if (user_agent_site_mobile(ua_page_url))
		return level == 1 ? "mobile, plainer" :
				level == 2 ? "desktop, after a loop" : "mobile";
	return level == SITE_PLAIN_CPU ? "desktop, after a refusal" :
			"desktop";
}

/* exported interface documented in utils/useragent.h */
void user_agent_page(nsurl *url)
{
	if (ua_page_url != NULL)
		nsurl_unref(ua_page_url);
	ua_page_url = nsurl_ref(url);
}

/* sites whose adverts are let through: one host a line */
#define SITE_ADS_FILE "/media/internal/.netsurf/SiteAds"
#define SITE_ADS_MAX 100
static char *site_ads[SITE_ADS_MAX];
static int site_ads_n;
static struct site_file site_ads_file;

/* the entry for a host or a parent domain of it, or -1 */
static int site_ads_find(const char *h)
{
	int i;
	while (h != NULL && *h != 0) {
		for (i = 0; i < site_ads_n; i++)
			if (strcasecmp(site_ads[i], h) == 0)
				return i;
		h = strchr(h, '.');
		if (h != NULL)
			h++;
	}
	return -1;
}

static void site_ads_load(void)
{
	char line[300];
	FILE *f;

	if (!site_file_changed(SITE_ADS_FILE, &site_ads_file))
		return;
	while (site_ads_n > 0)
		free(site_ads[--site_ads_n]);
	f = fopen(SITE_ADS_FILE, "r");
	if (f == NULL)
		return;
	while (site_ads_n < SITE_ADS_MAX && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (line[0] != 0 &&
		    (site_ads[site_ads_n] = strdup(line)) != NULL)
			site_ads_n++;
	}
	fclose(f);
}

/* exported interface documented in utils/useragent.h */
bool site_ads_allowed(nsurl *url)
{
	char *key;
	bool hit;

	site_ads_load();
	if (site_ads_n == 0)
		return false;
	key = site_ua_key(url);
	hit = site_ads_find(key) >= 0;
	free(key);
	return hit;
}

/* exported interface documented in utils/useragent.h */
bool site_ads_page_allowed(void)
{
	return site_ads_allowed(ua_page_url);
}

/* exported interface documented in utils/useragent.h */
void site_ads_set(nsurl *url, bool allow, bool keep)
{
	char *key = site_ua_key(url);
	int i;
	FILE *f;

	if (key == NULL)
		return;
	site_ads_load();
	while ((i = site_ads_find(key)) >= 0) {
		free(site_ads[i]);
		memmove(site_ads + i, site_ads + i + 1,
			(--site_ads_n - i) * sizeof site_ads[0]);
	}
	if (allow) {
		if (site_ads_n == SITE_ADS_MAX) {
			free(site_ads[0]);
			memmove(site_ads, site_ads + 1,
				--site_ads_n * sizeof site_ads[0]);
		}
		site_ads[site_ads_n++] = key;
	} else {
		free(key);
	}
	if (!keep || (f = fopen(SITE_ADS_FILE ".tmp", "w")) == NULL)
		return;
	for (i = 0; i < site_ads_n; i++)
		fprintf(f, "%s\n", site_ads[i]);
	if (fclose(f) == 0)
		rename(SITE_ADS_FILE ".tmp", SITE_ADS_FILE);
	(void) site_file_changed(SITE_ADS_FILE, &site_ads_file);
}
#endif

/* This is a function so that later we can override it trivially */
const char *
user_agent_string(void)
{
#ifdef __webos__
	/* a user-agent the user chose to send instead (test switch: the
	 * file's first line; delete the file for the NetSurf one) */
	static int ovr_loaded;
	static char *ovr;
	int plain = site_plain_level(ua_page_url);
	/* Two sites play music only in browsers they know by name.  Their
	 * pages, and no others, get our own name with something added
	 * (approved by the user, 2026-12-30).  In others Spotify's Play tries
	 * to open its app ...  (Not if the user asked for the desktop
	 * site.) */
	if (url_host_is(ua_page_url, "open.spotify.com") &&
	    user_agent_site_mobile(ua_page_url)) {
		static char c[128];
		snprintf(c, sizeof(c), "Mozilla/5.0 (Linux; TouchPad; "
			 "Mobile) NetSurf/%d.%d Chrome/138.0.0.0",
			 netsurf_version_major, netsurf_version_minor);
		return c;
	}
	/* ... and SoundCloud's mobile site sends them to its desktop one,
	 * which has nothing for them; streams in pieces it only gives to
	 * browsers with "iPhone" in the name */
	if (url_host_is(ua_page_url, "m.soundcloud.com") &&
	    user_agent_site_mobile(ua_page_url)) {
		static char c[128];
		snprintf(c, sizeof(c), "Mozilla/5.0 (Linux; TouchPad; "
			 "Mobile; like iPhone) NetSurf/%d.%d",
			 netsurf_version_major, netsurf_version_minor);
		return c;
	}
	if (plain == SITE_PLAIN_CPU) {
		/* (asked for as a mobile page since, that counts) */
		if (!user_agent_site_mobile(ua_page_url)) {
			static char a[96];
			snprintf(a, sizeof(a), "Mozilla/5.0 (X11; Linux "
				 "armv7l) NetSurf/%d.%d",
				 netsurf_version_major, netsurf_version_minor);
			return a;
		}
		plain = 0;
	}
	if (plain == 1 && user_agent_site_mobile(ua_page_url)) {
		static char b[96];
		snprintf(b, sizeof(b), "Mozilla/5.0 (Linux; TouchPad; "
			 "Mobile) NetSurf/%d.%d",
			 netsurf_version_major, netsurf_version_minor);
		return b;
	}
	if (plain == 0 && user_agent_site_mobile(ua_page_url)) {
		if (webos_mobile_ua == NULL) {
			char b[128];
			snprintf(b, sizeof(b), "Mozilla/5.0 (Linux; webOS/3.0.5; "
				 "TouchPad; Mobile) NetSurf/%d.%d",
				 netsurf_version_major, netsurf_version_minor);
			webos_mobile_ua = strdup(b);
		}
		if (webos_mobile_ua != NULL)
			return webos_mobile_ua;
	}
	if (!ovr_loaded) {
		FILE *f = fopen("/media/internal/.netsurf/ua-override", "r");
		char b[512];
		ovr_loaded = 1;
		if (f != NULL) {
			if (fgets(b, sizeof b, f) != NULL) {
				size_t n = strcspn(b, "\r\n");
				b[n] = 0;
				if (n > 0)
					ovr = strdup(b);
			}
			fclose(f);
		}
		if (ovr != NULL)
			NSLOG(netsurf, INFO, "user agent override \"%s\"", ovr);
	}
	if (ovr != NULL)
		return ovr;
#endif
        if (core_user_agent_string == NULL)
                user_agent_build_string();
	return core_user_agent_string;
}

/* Public API documented in useragent.h */
void
free_user_agent_string(void)
{
	if (core_user_agent_string != NULL) {
		/* Nasty cast because we need to de-const it to free it */
		free((void *)core_user_agent_string);
		core_user_agent_string = NULL;
	}
}
