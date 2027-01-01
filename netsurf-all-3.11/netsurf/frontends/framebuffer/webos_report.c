/*
 * Copyright 2026 NetSurf webOS port contributors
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
 * The file that Report attaches to its email: what the log says about
 * loading, memory and crashes, and nothing private.
 *
 * The log has full addresses and what pages wrote to the console.  So lines
 * are never copied: the ones known below are read, and written anew from
 * their numbers and the names of sites.  All others are left out.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "framebuffer/webos_report.h"

/** the most of a log that is looked at, from its end */
#define REPORT_LOG_MAX (256 * 1024)
/** the most lines about one session, the last ones */
#define REPORT_LINES 300

/* exported function documented in webos_report.h */
void webos_report_site(const char *url, char *out, size_t size)
{
	const char *p, *end, *at;
	size_t n = 0;

	if (strncasecmp(url, "http://", 7) == 0)
		p = url + 7;
	else if (strncasecmp(url, "https://", 8) == 0)
		p = url + 8;
	else {
		snprintf(out, size, "%s",
				strncmp(url, "about:query/", 12) == 0 ?
				"(error page)" : url[0] == 0 ||
				strncmp(url, "about:", 6) == 0 ?
				"(Home)" : "(no site)");
		return;
	}
	end = p + strcspn(p, "/?#\\ \t\r\n");
	/* a name and password may come before the site */
	for (at = p; at < end; at++)
		if (*at == '@')
			p = at + 1;
	for (; p < end && n + 1 < size; p++) {
		char c = *p;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		      (c >= '0' && c <= '9') || strchr(".-:[]", c) != NULL))
			break;
		out[n++] = c;
	}
	out[n] = 0;
	if (p != end || n == 0)
		snprintf(out, size, "(no site)");
}

/** a name in a script, and nothing that a user may have typed */
static size_t report_name(const char *s)
{
	size_t n = 0;

	while ((s[n] >= 'a' && s[n] <= 'z') || (s[n] >= 'A' && s[n] <= 'Z') ||
			(s[n] >= '0' && s[n] <= '9') || s[n] == '_' ||
			s[n] == '$')
		n++;
	return n > 0 && n <= 40 && !(s[0] >= '0' && s[0] <= '9') ? n : 0;
}

/** Does a message begin as one of ours does (% stands for a name)?  It is
 * written anew from ours and the names; what follows is left out. */
static bool report_says(const char *at, const char *say, char *out, size_t size)
{
	size_t n = 0, l;

	for (; *say != 0; say++) {
		if (*say == '%') {
			l = report_name(at);
			if (l == 0 || n + l >= size)
				return false;
			memcpy(out + n, at, l);
			n += l;
			at += l;
		} else {
			if (*at != *say || n + 1 >= size)
				return false;
			out[n++] = *at++;
		}
	}
	out[n] = 0;
	return true;
}

/** An error in a page's script: its kind, and what our own engine and
 * modern.js say of it (what pages make up themselves is left out), and the
 * place. */
static bool report_error(const char *line, char *out, size_t size)
{
	static const char *const kinds[] = { "TypeError", "ReferenceError",
		"SyntaxError", "RangeError", "InternalError", "URIError",
		"Error", NULL };
	/* (a longer one before its beginning) */
	static const char *const says[] = {
		"cannot read property '%' of undefined",
		"cannot read property '%' of null",
		"cannot read property of undefined",
		"cannot read property of null",
		"cannot set property '%' of undefined",
		"cannot set property '%' of null",
		"private class field '%' does not exist",
		"'%' is not defined", "% is not defined",
		"% is not initialized", "'%' is read-only",
		"no setter for property", "object is not extensible",
		"property is not configurable", "not configurable",
		"setter is forbidden", "cannot create numeric index",
		"Cannot assign to read only property",
		"could not delete property", "cannot define variable '%'",
		"not a function", "not an object", "not a constructor",
		"not a symbol", "not a string", "not a number",
		"not a Date object", "not a TypedArray", "not a BigInt",
		"must be called with new",
		"class constructors must be invoked with 'new'",
		"constructor requires 'new'",
		"parent class must be constructor",
		"parent prototype must be an object or null",
		"cannot convert to object", "cannot convert to BigInt",
		"cannot convert symbol to string",
		"cannot convert symbol to number",
		"cannot convert BigInt to number",
		"iterator must return an object", "toPrimitive",
		"circular reference", "circular prototype chain",
		"proxy: ", "revoked proxy", "promise self resolution",
		"argument must be a function", "string expected",
		"Getter must be a function", "Setter must be a function",
		"Property description must be an object",
		"Invalid property descriptor", "ArrayBuffer is detached",
		"regexp must have the 'g' flag", "import.meta not supported",
		"null or undefined are forbidden",
		"Object.defineProperties called on non-object",
		"Object prototype may only be an Object or null",
		"object prototype may only be an Object or null",
		"interrupted", "out of memory", "stack overflow",
		"stack underflow", "nip_catch: no catch op",
		"undefined is not an object", "null is not an object",
		"Cannot convert undefined or null to object",
		"value is not iterable", "value has no property",
		"unexpected token", "invalid ", "expecting ", "unsupported ",
		"% object expected",
		/* modern.js */
		"Failed to fetch module", "Failed to fetch",
		"Failed to resolve module specifier",
		"Failed to execute '%' on '%'", "Failed to execute '%'",
		"Failed to construct '%'", "Constructor Intl.%",
		"Illegal constructor", "Illegal invocation",
		"Body has already been consumed",
		"Response body is already used",
		"ReadableStream is locked", "WritableStream is locked",
		"Cannot cancel a locked stream", "The stream is already closed",
		"Cannot enqueue a chunk", "Cannot write to a closed stream",
		"Reader released", "parameter 1 is not of type",
		"parameter is not of type", "MutationObserver: callback",
		"The encoded data was not valid for encoding",
		"Key data must be an object", "Fullscreen is not supported",
		NULL };
	const char *p = strstr(line, "Uncaught"), *at, *slash;
	const char *what = "message left out", *who = "script error";
	char said[128], site[128], file[41];
	int i, k;
	size_t n;

	if (p == NULL && strncmp(line, "JS console: ", 12) == 0) {
		/* an Error that the page caught and logged; modern.js adds
		 * where it was made */
		if (strstr(line, " @     at ") == NULL)
			return false;
		p = line + 11;
		who = "error told by the page";
	} else if (p == NULL || (p != line &&
			strncmp(line, "JS console: ", 12) != 0 &&
			strncmp(line, "JS console error: ", 18) != 0 &&
			line[0] != '(')) {
		return false;
	}
	for (k = 0; kinds[k] != NULL; k++) {
		at = strstr(p, kinds[k]);
		if (at != NULL && at - p < 48 && at > p && at[-1] == ' ' &&
		    at[strlen(kinds[k])] == ':')
			break;
	}
	if (kinds[k] == NULL) {
		snprintf(out, size, "%s (made by the page)", who);
		return true;
	}
	at += strlen(kinds[k]) + 1;
	at += strspn(at, " ");
	for (i = 0; says[i] != NULL; i++) {
		if (report_says(at, says[i], said, sizeof said)) {
			what = said;
			break;
		}
	}
	n = (size_t) snprintf(out, size, "%s: %s: %s", who,
			kinds[k], what);
	/* where: (https://site/dir/file.js?x:line:col) */
	if (n >= size)
		return true;
	p = at;
	at = strstr(p, "(http");
	if (at == NULL) {
		/* nothing of the page's was running: it comes from us */
		unsigned int l, m;
		at = strstr(p, "(modern.js:");
		if (at != NULL && sscanf(at, "(modern.js:%9u:%9u)", &l, &m) == 2)
			snprintf(out + n, size - n, " in RadSurf %u:%u", l, m);
		return true;
	}
	at++;
	webos_report_site(at, site, sizeof site);
	p = at + strcspn(at, ") \t");
	{
		const char *q = at + strcspn(at, "?#) \t"), *c = p;
		unsigned int l = 0, m = 0;
		slash = q;
		while (slash > at && slash[-1] != '/')
			slash--;
		for (i = 0; slash + i < q && i < 40; i++) {
			char ch = slash[i];
			if (ch == ':' || ch == ';' || ch == '@' || ch == '%' ||
			    ch == '=' || (unsigned char) ch <= ' ')
				break;
			file[i] = ch;
		}
		file[i] = 0;
		/* (only what is named as a script is: the rest of an address
		 * may be anybody's) */
		if (strstr(file, ".js") == NULL && strstr(file, ".mjs") == NULL)
			file[0] = 0;
		/* the last two numbers */
		for (i = 0; c > at && i < 2; ) {
			c--;
			if (*c == ':')
				i++;
			else if (*c < '0' || *c > '9')
				break;
		}
		if (i == 2)
			sscanf(c, ":%9u:%9u", &l, &m);
		snprintf(out + n, size - n, " at %s %s %u:%u", site, file, l, m);
	}
	return true;
}

/* exported function documented in webos_report.h */
bool webos_report_line(const char *line, char *out, size_t size)
{
	unsigned long long ms;
	long a, b;
	unsigned int u, v, w;
	int n = 0;
	char site[128];

#define IS(s) (strncmp(line, s, sizeof(s) - 1) == 0)
	if (IS("LOAD url=")) {
		webos_report_site(line + 9, site, sizeof site);
		snprintf(out, size, "opening %s", site);
	} else if (sscanf(line, "BENCH done ms=%20llu rss=%9ld hwm=%9ld url=%n",
			&ms, &a, &b, &n) == 3 && n > 0) {
		webos_report_site(line + n, site, sizeof site);
		snprintf(out, size, "loaded %s, memory %ld kB, most %ld kB",
				site, a, b);
	} else if (sscanf(line, "BENCH bar ms=%9u fetches %9u of %9u%n",
			&u, &v, &w, &n) == 3 && n > 0) {
		snprintf(out, size, "finished after %u ms, %u of %u files%s",
				u, v, w, strcmp(line + n, " (stalled)") == 0 ?
				" (stalled)" : "");
	} else if (IS("script goes to ")) {
		webos_report_site(line + 15, site, sizeof site);
		snprintf(out, size, "script goes to %s", site);
	} else if (report_error(line, out, size)) {
		/* a page's script failed */
	} else if (IS("ASKED as ") && strspn(line + 9,
			"abcdefghijklmnopqrstuvwxyz, ") == strlen(line + 9)) {
		snprintf(out, size, "asked as %s", line + 9);
	} else if (IS("redirect loop: asking ") ||
			IS("sent in circles: asking ") ||
			IS("refused: asking ")) {
		snprintf(out, size, "%.*s, asking again as another",
				(int) strcspn(line, ":"), line);
	} else if (sscanf(line, "page fetch %7[A-Z] %3u %n",
			site, &u, &n) == 2 && n > 0) {
		char verb[8];
		snprintf(verb, sizeof verb, "%s", site);
		webos_report_site(line + n, site, sizeof site);
		snprintf(out, size, "%s to %s: error %u", verb, site, u);
	} else if (IS("refused ad server ") || IS("refused player ")) {
		const char *u = line + (line[8] == 'a' ? 18 : 15);
		webos_report_site(u, site, sizeof site);
		snprintf(out, size, "not loaded (%s): %s", line[8] == 'a' ?
				"advert blocker" : "video player", site);
	} else if (sscanf(line, "HTTP/2 failed (%3u), again with HTTP/1.1: %n",
			&u, &n) == 1 && n > 0) {
		webos_report_site(line + n, site, sizeof site);
		snprintf(out, size, "HTTP/2 failed (%u), asked again: %s",
				u, site);
	} else if (n = 0, sscanf(line, "server hung up (%3u), again: %n",
			&u, &n) == 1 && n > 0) {
		webos_report_site(line + n, site, sizeof site);
		snprintf(out, size, "%s hung up (%u), asked again", site, u);
	} else if (n = 0, sscanf(line, "open failed (%3u): %n", &u, &n) == 1 &&
			n > 0) {
		webos_report_site(line + n, site, sizeof site);
		snprintf(out, size, "could not open %s: error %u", site, u);
	} else if (IS("page fetch failed ")) {
		webos_report_site(line + 18, site, sizeof site);
		snprintf(out, size, "request to %s failed", site);
	} else if (sscanf(line, "REBOX %9u took %9u ms (boxes %9u",
			&u, &v, &w) == 3) {
		if (v < 100)	/* (these crowd out the rest) */
			return false;
		snprintf(out, size, "layout %u: %u ms, %u boxes", u, v, w);
	} else if (sscanf(line, "memory gauge %9u", &u) == 1) {
		snprintf(out, size, "tablet low on memory, level %u", u);
	} else if (sscanf(line, "released %9u kB in %9u ms", &u, &v) == 2) {
		snprintf(out, size, "gave back %u kB", u);
	} else if (sscanf(line, "bg trim: heap %9ld -> %9ld kB", &a, &b) == 2) {
		snprintf(out, size, "hidden: heap %ld to %ld kB", a, b);
	} else if (IS("card hidden")) {
		snprintf(out, size, "card hidden");
	} else if (IS("card visible")) {
		snprintf(out, size, "card visible");
	} else if (IS("stopped by the user")) {
		snprintf(out, size, "stopped by the user");
	} else if (IS("quit requested")) {
		snprintf(out, size, "closed");
	} else if (IS("CRASH sig ")) {
		/* (the rest is in crash.log) */
		snprintf(out, size, "CRASH");
	} else {
		return false;
	}
#undef IS
	return true;
}

/** the last part of a file, as a string; NULL if there is none */
static char *report_tail(const char *path, size_t max, size_t *len)
{
	FILE *f = fopen(path, "r");
	char *d = NULL;
	long size;

	if (f == NULL)
		return NULL;
	if (fseek(f, 0, SEEK_END) == 0 && (size = ftell(f)) >= 0) {
		long from = size > (long) max ? size - (long) max : 0;
		d = malloc(size - from + 1);
		if (d != NULL) {
			if (fseek(f, from, SEEK_SET) != 0)
				size = from;
			*len = fread(d, 1, size - from, f);
			d[*len] = 0;
		}
	}
	fclose(f);
	return d;
}

/** write what can be told of a log; false if there is no such log */
static bool report_log(FILE *out, const char *path)
{
	size_t len = 0;
	char *d = report_tail(path, REPORT_LOG_MAX, &len), *p, *next;
	char line[256], last[256] = "";
	unsigned int lines = 0, skip;
	int pass;

	if (d == NULL)
		return false;
	/* (a page may have logged a zero byte) */
	for (p = d; p < d + len; p++)
		if (*p == 0)
			*p = ' ';
	/* where a script's error happened is on the lines after it */
	for (p = d; (p = strstr(p, "Uncaught error in JS")) != NULL; ) {
		int i;
		for (i = 0; i < 6 && (p = strchr(p, '\n')) != NULL &&
				strncmp(p, "\n    at ", 8) == 0; i++)
			*p++ = ' ';
		if (p == NULL)
			break;
	}
	skip = 0;
	for (pass = 0; pass < 2; pass++) {
		last[0] = 0;
		for (p = d; *p != 0; p = next) {
			char *e = p + strcspn(p, "\n"), was = *e;
			next = was != 0 ? e + 1 : e;
			*e = 0;
			if (webos_report_line(p, line, sizeof line)) {
				/* the same over and over is told once */
				if (strcmp(line, last) == 0) {
					*e = was;
					continue;
				}
				memcpy(last, line, sizeof last);
				if (pass == 0)
					lines++;
				else if (skip > 0)
					skip--;
				else
					fprintf(out, "%s\n", line);
			}
			*e = was;
		}
		if (lines > REPORT_LINES)
			skip = lines - REPORT_LINES;
	}
	free(d);
	return true;
}

/* exported function documented in webos_report.h */
void webos_report_keep_crash(const char *log, const char *keep)
{
	size_t len = 0;
	char *d = report_tail(log, REPORT_LOG_MAX, &len);
	FILE *f;

	if (d == NULL)
		return;
	/* one that was closed says so near its end; a crash in closing too */
	{
		char *t = d + (len > 2048 ? len - 2048 : 0);
		if (len == 0 || (strstr(t, "\nCRASH sig ") == NULL &&
		    (strstr(t, "\nquit requested") != NULL ||
		     strstr(t, "\nEXIT normal") != NULL))) {
			free(d);
			return;
		}
	}
	f = fopen(keep, "w");
	if (f != NULL) {
		struct stat st;
		if (stat(log, &st) == 0)
			fprintf(f, "ENDED %ld\n", (long) st.st_mtime);
		fwrite(d, 1, len, f);
		fclose(f);
	}
	free(d);
}

/* exported function documented in webos_report.h */
void webos_report_trim(const char *path, size_t max)
{
	struct stat st;
	size_t len = 0;
	char *d, *from;
	FILE *f;

	if (stat(path, &st) != 0 || (size_t) st.st_size <= max)
		return;
	d = report_tail(path, max / 2, &len);
	if (d == NULL)
		return;
	from = strstr(d, "\nCRASH ");
	f = fopen(path, "w");
	if (f != NULL) {
		if (from != NULL)
			fputs(from + 1, f);
		fclose(f);
	}
	free(d);
}

static void report_time(FILE *out, time_t t)
{
	char s[32];
	struct tm *tm = gmtime(&t);

	if (tm != NULL && strftime(s, sizeof s, "%Y-%m-%d %H:%M UTC", tm) > 0)
		fprintf(out, "%s", s);
}

/* exported function documented in webos_report.h */
bool webos_report_write(const char *path, const char *version,
		const char *log, const char *crash)
{
	static const char *const mem[] = { "MemTotal:", "MemFree:", "Cached:",
			"SwapTotal:", "SwapFree:", NULL };
	FILE *out = fopen(path, "w"), *f;
	char line[256];
	long when;
	int i;

	if (out == NULL)
		return false;
	fprintf(out, "RadSurf %s\nWritten ", version);
	report_time(out, time(NULL));
	fprintf(out, "\n\nPage addresses are shortened to the site's name. "
			"What pages wrote is left out; of errors in their "
			"scripts the kind and the place are told.\n\n");

	f = fopen("/etc/palm-build-info", "r");
	while (f != NULL && fgets(line, sizeof line, f) != NULL)
		if (strncmp(line, "PRODUCT_VERSION_STRING=", 23) == 0)
			fprintf(out, "%s", line + 23);
		else if (strncmp(line, "BUILDNAME=", 10) == 0)
			fprintf(out, "%s", line + 10);
	if (f != NULL)
		fclose(f);
	f = fopen("/proc/meminfo", "r");
	while (f != NULL && fgets(line, sizeof line, f) != NULL)
		for (i = 0; mem[i] != NULL; i++)
			if (strncmp(line, mem[i], strlen(mem[i])) == 0)
				fprintf(out, "%s", line);
	if (f != NULL)
		fclose(f);

	fprintf(out, "\n== The last time RadSurf ended without being closed ==\n");
	f = fopen(crash, "r");
	if (f != NULL) {
		if (fgets(line, sizeof line, f) != NULL &&
		    sscanf(line, "ENDED %ld", &when) == 1) {
			report_time(out, (time_t) when);
			fprintf(out, "\n");
		}
		fclose(f);
		report_log(out, crash);
	} else {
		fprintf(out, "(none noted)\n");
	}
	fprintf(out, "\n== Now ==\n");
	if (!report_log(out, log))
		fprintf(out, "(no log)\n");
	return fclose(out) == 0;
}
