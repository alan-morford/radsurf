/* host test of webos_report.c: gcc -I<netsurf>/frontends test.c <...>/webos_report.c */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "framebuffer/webos_report.h"
static void put(const char *p, const char *s) { FILE *f = fopen(p, "w"); fputs(s, f); fclose(f); }
static char buf[200000];
static char *get(const char *p) { FILE *f = fopen(p, "r"); size_t n; if (!f) return NULL; n = fread(buf, 1, sizeof buf - 1, f); buf[n] = 0; fclose(f); return buf; }
#define SITE(u, want) do { char o[128]; webos_report_site(u, o, sizeof o); if (strcmp(o, want)) { printf("FAIL %s -> %s\n", u, o); bad = 1; } } while (0)
int main(void)
{
	int bad = 0, i; char *r; FILE *f;
	SITE("https://github.com/a/b?SECRET#SECRET", "github.com");
	SITE("https://user:SECRET@site.org:8080/x", "site.org:8080");
	SITE("https://a@SECRET@site.org/x", "site.org");
	SITE("https://site.org?SECRET", "site.org");
	SITE("https://site.org\\SECRET", "site.org");
	SITE("file:///media/internal/SECRET.html", "(no site)");
	SITE("data:text/html,SECRET", "(no site)");
	SITE("javascript:SECRET", "(no site)");
	SITE("about:welcome", "(Home)");
	SITE("https://bad%SECRET/", "(no site)");
	SITE("", "(Home)");
	/* a crash: kept; every private word gone, also what a page fakes */
	put("n.log", "NetSurf webOS starting, launch url: https://x.org/SECRET\n"
		"LOAD url=https://github.com/SECRET\n"
		"BENCH done ms=5 rss=10 hwm=20 url=https://duckduckgo.com/?q=SECRET\n"
		"BENCH bar ms=7 fetches 3 of 4 (stalled)\n"
		"JS console: SECRET\nSECRET second line\n"
		"JS console: x\nBENCH bar ms=1 fetches 1 of 1 SECRET\nREBOX 1 took 2 ms (boxes 3 SECRET\n"
		"memory gauge 2: SECRET\ncard hidden SECRET\n"
		"DOWNLOAD start /media/internal/downloads/SECRET.pdf (3 bytes) from https://x/SECRET\n"
		"script goes to https://login.example.com/reset/SECRET\n"
		"JS console: Uncaught (in promise) TypeError: cannot read property 'foo' of undefined @     at x (https://cdn.a.com/SECRET/app-1.js?SECRET:12:34)\n"
		"JS console: Uncaught (reported) Error: SECRET SECRET\n"
		"JS console: Uncaught (in promise) ReferenceError: 'SECRET@x.com' is not defined @ at x (https://a.com/SECRET:1:2)\n"
		"(1.2) [WARN jserrors] dukky.c:1 dukky_dump_error: Uncaught error in JS: ReferenceError: 'MediaSource' is not defined\n"
		"JS console: Uncaught TypeError: SECRET (https://SECRET@a.com/SECRET=1.js:3:4)\n"
		"JS console: I Uncaught SECRET\nASKED as SECRET\nASKED as mobile\nrefused: asking with a plainer agent SECRET\npage fetch failed https://api.a.com/SECRET\n"
		"JS console: Uncaught (in promise) TypeError: Failed to fetch @     at <anonymous> (modern.js:6031:40) |     at SECRET (native)\n"
		"JS console: SECRET TypeError: SECRET @     at x (https://b.com/SECRET/two.js:5:6)\n"
		"JS console: Uncaught TypeError: Failed to execute 'observe' on 'IntersectionObserver': SECRET\n"
		"JS console: TypeError: SECRET\nASKED as desktop, ads allowed\n"
		"server hung up (55), again: https://h4.com/SECRET\nHTTP/2 failed (16), again with HTTP/1.1: https://h2.com/SECRET\nopen failed (92): https://h3.com/SECRET\nrefused ad server https://ads.x.com\nrefused player https://vid.x.com/SECRET\n"
		"(1.2) [WARN jserrors] dukky.c:1 dukky_dump_error: Uncaught error in JS: TypeError: property is not configurable\n    at defineProperty (native)\n    at SECRET (https://www.p.com/SECRET/web-vendor.1.js:7:8)\n    at SECRET (https://z.com/SECRET.js:1:1)\n"
		"inject: SECRET\npage fetch GET 404 https://a.com/SECRET\nlast SECRET without newline");
	webos_report_keep_crash("n.log", "c.log");
	if (!get("c.log") || strncmp(buf, "ENDED ", 6)) bad = 1, puts("FAIL not kept");
	webos_report_write("r.txt", "9.9", "n.log", "c.log");
	r = get("r.txt"); if (strstr(r, "SECRET")) bad = 1, puts("FAIL leak");
	if (!strstr(r, "opening github.com\n") || !strstr(r, "login.example.com") || !strstr(r, "(stalled)") || !strstr(r, "TypeError: cannot read property 'foo' of undefined at cdn.a.com app-1.js 12:34\n") || !strstr(r, "'MediaSource' is not defined") || !strstr(r, "GET to a.com: error 404") || !strstr(r, "asked as mobile")) bad = 1, puts("FAIL missing");
	if (!strstr(r, "TypeError: property is not configurable at www.p.com web-vendor.1.js 7:8\n")) bad = 1, puts("FAIL stack lines");
	if (!strstr(r, "script error: TypeError: Failed to fetch in RadSurf 6031:40\n") || !strstr(r, "error told by the page: TypeError: message left out at b.com two.js 5:6\n") || !strstr(r, "Failed to execute 'observe' on 'IntersectionObserver'\n") || !strstr(r, "desktop, ads allowed\n") || !strstr(r, "not loaded (advert blocker): ads.x.com\n") || !strstr(r, "not loaded (video player): vid.x.com\n")) bad = 1, puts("FAIL missing 2");
	if (!strstr(r, "HTTP/2 failed (16), asked again: h2.com\n") || !strstr(r, "could not open h3.com: error 92\n")) bad = 1, puts("FAIL http2");
	if (!strstr(r, "h4.com hung up (55), asked again\n")) bad = 1, puts("FAIL hung up");
	puts(r);
	/* closed properly: the one before stays */
	put("n2.log", "LOAD url=https://other.com/\nquit requested, exiting\n");
	webos_report_keep_crash("n2.log", "c.log");
	if (strstr(get("c.log"), "other.com")) bad = 1, puts("FAIL closed one kept");
	put("n3.log", "quit requested, exiting\nCRASH sig 0000000b pc 1\nCRASH stack\n");
	webos_report_keep_crash("n3.log", "c3.log");
	if (!get("c3.log")) bad = 1, puts("FAIL crash in closing");
	webos_report_keep_crash("none.log", "c4.log"); if (get("c4.log")) bad = 1;
	/* long log: only the last lines */
	f = fopen("big.log", "w"); for (i = 0; i < 20000; i++) fprintf(f, "REBOX %d took 100 ms (boxes 1)\n", i); fclose(f);
	webos_report_write("r2.txt", "9.9", "big.log", "none.log"); r = get("r2.txt");
	if (!strstr(r, "layout 19999:") || strstr(r, "layout 19699:") || !strstr(r, "layout 19700:")) bad = 1, puts("FAIL lines");
	/* crash.log cut at an entry */
	f = fopen("cr.log", "w"); for (i = 0; i < 9000; i++) fprintf(f, "CRASH sig %d\n", i); fclose(f);
	webos_report_trim("cr.log", 65536); r = get("cr.log");
	if (strlen(r) > 32768 || strncmp(r, "CRASH sig ", 10) || !strstr(r, "CRASH sig 8999\n")) bad = 1, puts("FAIL trim");
	puts(bad ? "FAILED" : "ALL OK"); return bad;
}
