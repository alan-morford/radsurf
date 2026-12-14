/*
 * Per-site JavaScript: sites whose setting differs from the global
 * "Enable JavaScript" preference.
 */

#ifndef NETSURF_HTML_SITE_JS_H
#define NETSURF_HTML_SITE_JS_H

#include <stdbool.h>

struct nsurl;

/** May scripts run on this page?  The global preference unless the
 * page's host (or a parent domain) has an exception. */
bool site_js_allowed(struct nsurl *url);

/** The key a URL's site is stored under (host without "www."), or NULL.
 * The caller frees it. */
char *site_js_key(struct nsurl *url);

/** Is JavaScript on for this site key, all things considered? */
bool site_js_effective(const char *key);

/** Set JavaScript on or off for a site key; saves the list. */
void site_js_set(const char *key, bool on);

#endif
