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
static bool site_ua_loaded;
static nsurl *ua_page_url;

/* host of a url without "www." or the "m." of a mobile site, or NULL: both
 * are one site, and each sends the browser on to the other */
static char *site_ua_key(nsurl *url)
{
	static const char *const pre[] = { "www.", "m.", "mobile.", "touch." };
	unsigned int i;
	lwc_string *h = url != NULL ?
			nsurl_get_component(url, NSURL_HOST) : NULL;
	const char *s;
	char *key;

	if (h == NULL)
		return NULL;
	s = lwc_string_data(h);
	for (i = 0; i < sizeof pre / sizeof pre[0]; i++) {
		size_t n = strlen(pre[i]);
		/* what is left has to be a site still: not m.com */
		if (strncasecmp(s, pre[i], n) == 0 &&
		    strchr(s + n, '.') != NULL) {
			s += n;
			break;
		}
	}
	key = strdup(s);
	lwc_string_unref(h);
	return key;
}

static int site_ua_find(const char *host)
{
	int i;
	for (i = 0; i < site_ua_n; i++)
		if (strcasecmp(site_ua[i].host, host) == 0)
			return i;
	return -1;
}

static void site_ua_load(void)
{
	char line[300];
	FILE *f;

	if (site_ua_loaded)
		return;
	site_ua_loaded = true;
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
	bool m = nsoption_bool(webos_mobile_ua);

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
void user_agent_site_set(nsurl *url, bool mobile, bool keep)
{
	char *key = site_ua_key(url);
	int i;
	FILE *f;

	if (key == NULL)
		return;
	site_ua_load();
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
static bool site_ads_loaded;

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

	if (site_ads_loaded)
		return;
	site_ads_loaded = true;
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
	if (user_agent_site_mobile(ua_page_url)) {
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
