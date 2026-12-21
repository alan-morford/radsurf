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
#include "utils/nsoption.h"
/* phone/tablet style agent for the "Request Mobile Sites" preference */
static char *webos_mobile_ua;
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
	if (nsoption_bool(webos_mobile_ua)) {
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
