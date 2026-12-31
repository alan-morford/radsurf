/*
 * Per-site JavaScript exceptions (see site_js.h).
 *
 * The list lives in a text file, one "+host" (scripts on) or "-host"
 * (scripts off) per line.  An entry applies to the host and everything
 * below it: "-example.com" also covers "news.example.com".
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "utils/nsurl.h"
#include "utils/nsoption.h"
#include "utils/useragent.h"
#include "html/site_js.h"

#ifdef __webos__
#define SITE_JS_FILE "/media/internal/.netsurf/SiteJS"
#else
#define SITE_JS_FILE NULL
#endif

struct site_js {
	char *host;
	bool on;
};

static struct site_js *list;
static size_t count, cap;
#ifndef __webos__
static bool loaded;
#endif

static struct site_js *site_js_find(const char *host)
{
	size_t i;
	for (i = 0; i < count; i++)
		if (strcasecmp(list[i].host, host) == 0)
			return &list[i];
	return NULL;
}

static void site_js_add(const char *host, bool on)
{
	struct site_js *e = site_js_find(host);
	if (e != NULL) {
		e->on = on;
		return;
	}
	if (count == cap) {
		size_t nc = cap ? cap * 2 : 16;
		struct site_js *n = realloc(list, nc * sizeof *n);
		if (n == NULL)
			return;
		list = n;
		cap = nc;
	}
	list[count].host = strdup(host);
	if (list[count].host == NULL)
		return;
	list[count].on = on;
	count++;
}

static void site_js_load(void)
{
	char line[300];
	FILE *f;
#ifdef __webos__
	static struct site_file was;
	/* another window may have changed it: each is a process */
	if (!site_file_changed(SITE_JS_FILE, &was))
		return;
	while (count > 0)
		free(list[--count].host);
#else
	if (loaded)
		return;
	loaded = true;
#endif
	if (SITE_JS_FILE == NULL || (f = fopen(SITE_JS_FILE, "r")) == NULL)
		return;
	while (fgets(line, sizeof line, f) != NULL) {
		line[strcspn(line, "\r\n")] = 0;
		if ((line[0] == '+' || line[0] == '-') && line[1] != 0)
			site_js_add(line + 1, line[0] == '+');
	}
	fclose(f);
}

#ifdef __webos__
extern bool webos_private;	/* see webos.h */
#endif
static void site_js_save(void)
{
	char tmp[300];
	size_t i;
	FILE *f;
	if (SITE_JS_FILE == NULL)
		return;
#ifdef __webos__
	if (webos_private)
		return;
#endif
	snprintf(tmp, sizeof tmp, "%s.tmp", SITE_JS_FILE);
	if ((f = fopen(tmp, "w")) == NULL)
		return;
	for (i = 0; i < count; i++)
		fprintf(f, "%c%s\n", list[i].on ? '+' : '-', list[i].host);
	if (fclose(f) == 0)
		rename(tmp, SITE_JS_FILE);
	else
		remove(tmp);
}

/* exported interface documented in html/site_js.h */
bool site_js_effective(const char *host)
{
	const char *h = host;
	site_js_load();
	while (h != NULL && *h != 0) {
		struct site_js *e = site_js_find(h);
		if (e != NULL)
			return e->on;
		h = strchr(h, '.');
		if (h != NULL)
			h++;
	}
	return nsoption_bool(enable_javascript);
}

/* exported interface documented in html/site_js.h */
char *site_js_key(struct nsurl *url)
{
	lwc_string *host;
	char *key;
	if (url == NULL || (host = nsurl_get_component(url, NSURL_HOST)) == NULL)
		return NULL;
	key = strdup(lwc_string_data(host));
	lwc_string_unref(host);
	if (key != NULL && strncasecmp(key, "www.", 4) == 0 && key[4] != 0)
		memmove(key, key + 4, strlen(key + 4) + 1);
	return key;
}

/* exported interface documented in html/site_js.h */
bool site_js_allowed(struct nsurl *url)
{
	char *key;
	bool on;
#ifdef __webos__
	/* RadSurf's own Home page builds its tiles with a script: it runs
	 * whatever the JavaScript settings (it is local, not a web site) */
	if (url != NULL) {
		const char *u = nsurl_access(url);
		size_t n = strlen(u), e = sizeof("/res/welcome.html") - 1;
		if (strncmp(u, "file:///", 8) == 0 && n > e &&
		    strcmp(u + n - e, "/res/welcome.html") == 0)
			return true;
	}
#endif
	key = site_js_key(url);
	if (key == NULL)
		return nsoption_bool(enable_javascript);
	on = site_js_effective(key);
	free(key);
	return on;
}

/* exported interface documented in html/site_js.h */
void site_js_set(const char *key, bool on)
{
	struct site_js *e;
	site_js_load();
	/* drop the site's own entry, then add one only if it is still
	 * needed (a parent domain or the global setting may already agree) */
	e = site_js_find(key);
	if (e != NULL) {
		free(e->host);
		*e = list[--count];
	}
	if (site_js_effective(key) != on)
		site_js_add(key, on);
	site_js_save();
}
