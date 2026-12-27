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
		snprintf(out, size, "%s", url[0] == 0 ||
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
	} else if (sscanf(line, "REBOX %9u took %9u ms (boxes %9u",
			&u, &v, &w) == 3) {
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
	char line[256];
	unsigned int lines = 0, skip;
	int pass;

	if (d == NULL)
		return false;
	/* (a page may have logged a zero byte) */
	for (p = d; p < d + len; p++)
		if (*p == 0)
			*p = ' ';
	skip = 0;
	for (pass = 0; pass < 2; pass++) {
		for (p = d; *p != 0; p = next) {
			char *e = p + strcspn(p, "\n"), was = *e;
			next = was != 0 ? e + 1 : e;
			*e = 0;
			if (webos_report_line(p, line, sizeof line)) {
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
			"What pages wrote is left out.\n\n");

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
