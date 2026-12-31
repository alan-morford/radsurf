#include <dirent.h>
#include <malloc.h>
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
 * HP/Palm webOS (TouchPad) platform glue for the framebuffer frontend.
 *
 * When LunaSysMgr launches a PDK app it runs jailed, with stdout/stderr
 * going nowhere, the working directory set to the (read only) app
 * directory and the launch parameters as a JSON string in argv[1].
 * This file deals with all of that, plus the system on-screen keyboard.
 */

#ifdef __webos__

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/file.h>
#include <fcntl.h>

#include <PDL.h>

#include <libcss/libcss.h>
#include "utils/utf8.h"
#include "utils/log.h"
#include "netsurf/misc.h"
#include "framebuffer/schedule.h"
#include "content/llcache.h"
#include "content/handlers/image/image_cache.h"
#include <libnsfb.h>
#include <libnsfb_event.h>
#include "framebuffer/webos.h"
#include "framebuffer/webos_report.h"
#include "framebuffer/webos_shot.h"
#include "framebuffer/webos_spell.h"

static void webos_install_stage_dump(void);
static void jsq_push(const char *a0, const char *a1, const char *a2);
static bool webos_user_abort(void);
extern bool (*dukky_user_abort)(void);
static bool js_bridge;
static int screen_height = 768;
static char *launch_url = NULL;
static bool launch_search;	/* it is words to search for */
static bool kbd_wanted = false;
static bool kbd_shown = false;
static bool kbd_over = false;	/* the system says it is on screen */
static bool kbd_dismissed = false;	/* put away while it was wanted */
static bool kbd_pending = false;
static bool kbd_manual = false;
static void webos_fbstate(void);
void webos_fbstate_pub(void);
void webos_fbstate_pub(void) { webos_fbstate(); }

/* create a directory and any missing parents */
static void mkdir_p(const char *path)
{
	char tmp[512];
	char *p;

	snprintf(tmp, sizeof(tmp), "%s", path);
	for (p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = 0;
			mkdir(tmp, 0755);
			*p = '/';
		}
	}
	mkdir(tmp, 0755);
}

/**
 * Pull a string value for key out of a flat JSON object.
 * Good enough for the launch parameters the system hands us
 * (e.g. {"target":"http://example.com/"}). Returns malloced string.
 */
static char *json_get_string(const char *json, const char *key)
{
	char pat[64];
	const char *p, *s;
	char *out, *o;

	snprintf(pat, sizeof(pat), "\"%s\"", key);
	p = strstr(json, pat);
	if (p == NULL)
		return NULL;
	p += strlen(pat);
	while (*p == ' ' || *p == '\t' || *p == ':')
		p++;
	if (*p != '"')
		return NULL;
	p++;
	out = o = malloc(strlen(p) + 1);
	if (out == NULL)
		return NULL;
	for (s = p; *s && *s != '"'; s++) {
		if (*s == '\\' && s[1] != 0) {
			s++;
			switch (*s) {
			case 'n': *o++ = '\n'; break;
			case 't': *o++ = '\t'; break;
			default: *o++ = *s; break;
			}
		} else {
			*o++ = *s;
		}
	}
	*o = 0;
	if (out[0] == 0) {
		free(out);
		return NULL;
	}
	return out;
}

/* ---- the app's private files ---- */

static char private_dir[512];	/* "" until found usable */
static bool private_ok;

/* exported interface documented in webos.h */
const char *webos_private_path(const char *name)
{
	static char cookies[600], storage[600];
	char *out = strcmp(name, "Cookies") == 0 ? cookies : storage;

	if (name[0] == 0)
		return private_ok ? private_dir : WEBOS_USER_DIR;
	snprintf(out, sizeof cookies, "%s/%s",
			private_ok ? private_dir : WEBOS_USER_DIR, name);
	return out;
}

/* copy a file so that it is either whole at "to" or not there at all */
static bool copy_file(const char *from, const char *to)
{
	char tmp[700], buf[8192];
	FILE *in, *out;
	size_t n;
	bool ok = true;

	in = fopen(from, "rb");
	if (in == NULL)
		return false;
	snprintf(tmp, sizeof tmp, "%s.%d.tmp", to, (int) getpid());
	out = fopen(tmp, "wb");
	if (out == NULL) {
		fclose(in);
		return false;
	}
	while (ok && (n = fread(buf, 1, sizeof buf, in)) > 0)
		ok = fwrite(buf, 1, n, out) == n;
	ok = ok && !ferror(in) && fflush(out) == 0 && fsync(fileno(out)) == 0;
	ok = (fclose(out) == 0) && ok;
	fclose(in);
	ok = ok && rename(tmp, to) == 0;
	if (!ok)
		unlink(tmp);
	return ok;
}

/* move a file into the private folder; an older copy left behind by an
 * earlier version does not replace a newer private one */
static bool private_move(const char *from, const char *to)
{
	if (access(from, F_OK) != 0)
		return true;
	if (access(to, F_OK) != 0 && !copy_file(from, to))
		return false;
	return unlink(from) == 0;
}

/* Find the private folder, and move what used to be on the USB drive for
 * anyone to read there: cookies and sites' stored data, which hold the
 * keys to signed in sessions. Called in the application's directory. */
static void private_init(void)
{
	char probe[560], from[700], to[900];
	struct dirent *e;
	DIR *d;
	int fd, moved = 0, left = 0;

	if (getcwd(private_dir, sizeof private_dir - 16) == NULL ||
	    strncmp(private_dir, "/media/cryptofs/", 16) != 0)
		return;
	strcat(private_dir, "/private");
	mkdir(private_dir, 0700);
	snprintf(probe, sizeof probe, "%s/.w%d", private_dir, (int) getpid());
	fd = open(probe, O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (fd < 0) {
		fprintf(stderr, "private folder not usable: %s\n",
				strerror(errno));
		return;
	}
	close(fd);
	unlink(probe);
	private_ok = true;

	if (!private_move(WEBOS_USER_DIR "/Cookies",
			webos_private_path("Cookies"))) {
		left++;
		if (access(webos_private_path("Cookies"), F_OK) != 0) {
			/* (no room?) stay signed in: go on as before */
			fprintf(stderr, "private folder: cookies not moved\n");
			private_ok = false;
			return;
		}
	}
	mkdir(webos_private_path("storage"), 0700);
	d = opendir(WEBOS_USER_DIR "/storage");
	if (d == NULL)
		return;
	while ((e = readdir(d)) != NULL) {
		if (e->d_name[0] == '.')
			continue;
		snprintf(from, sizeof from, WEBOS_USER_DIR "/storage/%s",
				e->d_name);
		snprintf(to, sizeof to, "%s/%s",
				webos_private_path("storage"), e->d_name);
		if (private_move(from, to))
			moved++;
		else
			left++;
	}
	closedir(d);
	if (left == 0)
		rmdir(WEBOS_USER_DIR "/storage");
	fprintf(stderr, "private folder: moved %d stored files, %d left\n",
			moved, left);
}

/* exported interface documented in webos.h */
/* which NetSurf card this process is (0 = the first) */
int webos_instance;

/* exported interface documented in webos.h */
bool webos_private;

/* the log of the last run that ended without being closed */
#define REPORT_CRASH WEBOS_USER_DIR "/netsurf.crash.log"
#define REPORT_FILE WEBOS_USER_DIR "/radsurf-report.txt"
static char webos_log[64];	/* this run's log, empty if none */
static char private_start[600];	/* the private card's Home page */

/* exported interface documented in webos.h */
const char *webos_start_url(void)
{
	return webos_private ? private_start : "about:welcome";
}

/* exported interface documented in webos.h */
void webos_private_sweep(void)
{
	char path[128];
	int i;

	for (i = 0; i < 8; i++) {
		snprintf(path, sizeof path,
				WEBOS_USER_DIR "/reader-p%d-%d.html",
				webos_instance, i);
		unlink(path);
	}
}

void webos_early_init(int *pargc, char **argv)
{
	char exe[512];
	ssize_t len;
	int argc = *pargc;
	int i, o;

	/* writable per-user data lives on the USB partition, which is
	 * bind-mounted read/write into the PDK jail.
	 */
	mkdir_p(WEBOS_USER_DIR);
	mkdir_p(WEBOS_USER_DIR "/cache");
	mkdir_p(WEBOS_DOWNLOAD_DIR);

	/* When launched from the launcher stdout/stderr go nowhere, so
	 * send them to a log file. When run from a terminal leave them.
	 */
	/* each NetSurf card is its own process: the first keeps the usual
	 * log, others (new cards) get their own */
	webos_instance = 0;
	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
		while (*a == ' ')
			a++;
		if (*a == '{') {
			char *p = json_get_string(a, "private");
			webos_private = p != NULL && strcmp(p, "1") == 0;
			free(p);
		}
	}
	for (i = 0; i < 8; i++) {
		char lp[64];
		int fd;
		snprintf(lp, sizeof lp, WEBOS_USER_DIR "/card%d.lock", i);
		fd = open(lp, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
		if (fd < 0)
			break;
		if (flock(fd, LOCK_EX | LOCK_NB) == 0) {
			webos_instance = i;	/* held until exit */
			break;
		}
		close(fd);
	}
	webos_private_sweep();	/* (left by a crash) */
	if (webos_private && access(WEBOS_USER_DIR "/debug-inject", F_OK) != 0) {
		/* no log: it has the addresses of pages */
		int nul = open("/dev/null", O_WRONLY);
		if (nul >= 0) {
			dup2(nul, 1);
			dup2(nul, 2);
			close(nul);
		}
	} else if (!isatty(2)) {
		char logname[64];
		FILE *lf;
		if (webos_instance == 0)
			snprintf(logname, sizeof logname, WEBOS_USER_DIR "/netsurf.log");
		else
			snprintf(logname, sizeof logname, WEBOS_USER_DIR "/netsurf-%d.log",
				 webos_instance + 1);
		/* keep the last run's log: after a crash and relaunch it
		 * holds what led up to the crash */
		{
			char prev[72];
			size_t ln = strlen(logname);
			if (ln > 4 && ln + 6 < sizeof prev) {
				memcpy(prev, logname, ln - 4);
				memcpy(prev + ln - 4, ".prev.log", 10);
				/* (prev is gone after one more start) */
				webos_report_keep_crash(logname, REPORT_CRASH);
				rename(logname, prev);
				snprintf(webos_log, sizeof webos_log, "%s",
						logname);
			}
		}
		lf = fopen(logname, "w");
		if (lf != NULL) {
			dup2(fileno(lf), 1);
			dup2(fileno(lf), 2);
			fclose(lf);
			setvbuf(stdout, NULL, _IONBF, 0);
			setvbuf(stderr, NULL, _IONBF, 0);
		}
	}

	/* run from the application directory so ./res resolves */
	len = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
	if (len > 0) {
		char *slash;
		exe[len] = 0;
		slash = strrchr(exe, '/');
		if (slash != NULL) {
			*slash = 0;
			if (chdir(exe) != 0) {
				fprintf(stderr, "chdir(%s) failed: %s\n",
					exe, strerror(errno));
			}
		}
	}

	{
		char cwd[512];
		if (getcwd(cwd, sizeof cwd) != NULL)
			snprintf(private_start, sizeof private_start,
					"file://%s/res/private.html", cwd);
	}
	private_init();

	/* The launcher passes a JSON parameter object as an argument.
	 * Pick out a URL from it (target/url) and remove it from argv so
	 * the normal command line processing does not see it.
	 */
	for (i = 1, o = 1; i < argc; i++) {
		const char *a = argv[i];
		while (*a == ' ')
			a++;
		if (*a == '{') {
			char *u = json_get_string(a, "target");
			if (u == NULL)
				u = json_get_string(a, "url");
			if (u == NULL) {
				u = json_get_string(a, "search");
				launch_search = u != NULL;
			}
			if (u != NULL) {
				free(launch_url);
				launch_url = u;
			}
			continue;
		}
		argv[o++] = argv[i];
	}
	argv[o] = NULL;
	*pargc = o;

	webos_install_stage_dump();

	fprintf(stderr, "NetSurf webOS starting, launch url: %s\n",
		launch_url ? launch_url : "(none)");
}

/* exported interface documented in webos.h */
const char *webos_launch_url(void)
{
	return launch_url;
}

/* exported interface documented in webos.h */
bool webos_launch_search(void)
{
	return launch_search;
}

/* exported interface documented in webos.h */
void webos_pdl_init(void)
{
	if (PDL_Init(0) != PDL_NOERROR) {
		fprintf(stderr, "PDL_Init failed: %s\n", PDL_GetError());
	}
}

void webos_keyboard_apply(void *p)
{
	bool want = kbd_wanted || kbd_manual;

	kbd_pending = false;
	if (want == kbd_shown)
		return;
	if (js_bridge) {
		/* the Enyo side focuses the plugin and raises the keyboard */
		webos_js_call("keyboard", want ? "1" : "0");
		kbd_shown = want;
		return;
	}
	if (PDL_SetKeyboardState(want ? PDL_TRUE : PDL_FALSE) == PDL_NOERROR) {
		kbd_shown = want;
	} else {
		NSLOG(netsurf, INFO, "PDL_SetKeyboardState: %s",
		      PDL_GetError());
		kbd_shown = want;
	}
}

/* exported interface documented in webos.h */
bool webos_caret_restoring;

void webos_keyboard_want(bool want)
{
	if (want) {
		/* the user put the keyboard away: a new page layout does
		 * not bring it back, only going to a text field does */
		if (webos_caret_restoring && kbd_dismissed)
			return;
		kbd_dismissed = false;
	}
	kbd_wanted = want;
	if (!want)
		kbd_manual = false;
	/* Defer so that a caret moving between widgets (remove then
	 * place) does not make the keyboard bounce.
	 */
	if (!kbd_pending) {
		kbd_pending = true;
		framebuffer_schedule(100, webos_keyboard_apply, NULL);
	}
}

/* exported interface documented in webos.h */
void webos_keyboard_dismiss(void)
{
	if (kbd_wanted || kbd_manual || kbd_shown)
		webos_keyboard_want(false);
}

/* exported interface documented in webos.h */
void webos_keyboard_state(bool shown)
{
	/* the user closed (or opened) the keyboard themselves */
	kbd_shown = shown;
	kbd_over = shown;
	webos_gui_keyboard_over();
	if (!shown) {
		if (kbd_wanted)
			kbd_dismissed = true;
		kbd_manual = false;
	}
}

/* exported interface documented in webos.h */
bool webos_keyboard_up(void)
{
	return kbd_shown;
}

/* exported interface documented in webos.h */
bool webos_keyboard_over(void)
{
	return kbd_over;
}

/* exported interface documented in webos.h */
void webos_set_screen_height(int h)
{
	screen_height = h;
}

/* exported interface documented in webos.h */
int webos_keyboard_top(void)
{
	/* the keyboard covers the bottom 290 pixels of the screen */
	return screen_height - 290;
}

/* exported interface documented in webos.h */
void webos_keyboard_toggle(void)
{
	kbd_manual = !(kbd_shown);
	if (!kbd_manual)
		kbd_wanted = false;
	webos_keyboard_apply(NULL);
}

/*
 * Debug input injection.
 *
 * The TouchPad touch screen is not an evdev device, so input cannot be
 * synthesised from a shell. If WEBOS_USER_DIR/debug-inject exists at
 * startup, commands written to WEBOS_USER_DIR/inject are turned into SDL
 * events (one command per line):
 *   down X Y | move X Y | up X Y | tap X Y | key CHAR | sym N | sleep MS
 *   text STRING
 */
#include <SDL.h>
#include <signal.h>
#include "netsurf/browser_window.h"
#include "netsurf/content.h"
#include "framebuffer/gui.h"
#include "framebuffer/fbtk.h"

#define INJECT_FILE WEBOS_USER_DIR "/inject"
static char *inject_buf = NULL;
static char *inject_pos = NULL;

static void inject_mouse_f(int type, int x, int y, int finger)
{
	SDL_Event e;
	memset(&e, 0, sizeof(e));
	if (type == SDL_MOUSEMOTION) {
		e.type = SDL_MOUSEMOTION;
		e.motion.x = x;
		e.motion.y = y;
		e.motion.state = SDL_BUTTON(1);
		e.motion.which = finger;
	} else {
		e.type = type;
		e.button.button = SDL_BUTTON_LEFT;
		e.button.state = (type == SDL_MOUSEBUTTONDOWN) ?
			SDL_PRESSED : SDL_RELEASED;
		e.button.x = x;
		e.button.y = y;
		e.button.which = finger;
	}
	SDL_PushEvent(&e);
}

/* exported interface documented in webos.h */
enum webos_input_kind webos_peek_input(int *x, int *y)
{
	extern int nsfb_webos_peek(SDL_Event *ev);
	SDL_Event e;

	if (!nsfb_webos_peek(&e))
		return WEBOS_INPUT_NONE;
	switch (e.type) {
	case SDL_MOUSEMOTION:
		if (e.motion.which != 0)
			return WEBOS_INPUT_OTHER;
		*x = e.motion.x;
		*y = e.motion.y;
		return WEBOS_INPUT_MOVE;
	case SDL_MOUSEBUTTONDOWN:
	case SDL_MOUSEBUTTONUP:
		if (e.button.which != 0 || e.button.button != SDL_BUTTON_LEFT)
			return WEBOS_INPUT_OTHER;
		*x = e.button.x;
		*y = e.button.y;
		return e.type == SDL_MOUSEBUTTONDOWN ?
				WEBOS_INPUT_DOWN : WEBOS_INPUT_UP;
	case SDL_KEYDOWN:
	case SDL_KEYUP: {
		extern int nsfb_webos_code(const SDL_keysym *ks);
		*x = nsfb_webos_code(&e.key.keysym);
		return WEBOS_INPUT_KEY;
	}
	default:
		return WEBOS_INPUT_OTHER;
	}
}

static void inject_mouse(int type, int x, int y)
{
	inject_mouse_f(type, x, y, 0);
}

/* DEBUG: "tdrag x y0 y1 steps ms": a finger drag pushed in real time from
 * a thread, so it arrives while the main thread is busy (as a real finger
 * does), unlike the inject lines which wait for the scheduler */
#include <limits.h>
#include <pthread.h>
static int tdrag_a[5];
static int tdrag_wait;	/* ms before it starts */
static void *tdrag_thread(void *p)
{
	int x = tdrag_a[0], y0 = tdrag_a[1], y1 = tdrag_a[2];
	int steps = tdrag_a[3] > 0 ? tdrag_a[3] : 1, ms = tdrag_a[4], i;
	struct timespec ts;
	ts.tv_sec = ms / 1000;
	ts.tv_nsec = (ms % 1000) * 1000000L;
	if (tdrag_wait > 0)
		usleep(tdrag_wait * 1000);
	inject_mouse_f(SDL_MOUSEBUTTONDOWN, x, y0, 0);
	for (i = 1; i <= steps; i++) {
		nanosleep(&ts, NULL);
		inject_mouse_f(SDL_MOUSEMOTION, x, y0 + (y1 - y0) * i / steps, 0);
	}
	inject_mouse_f(SDL_MOUSEBUTTONUP, x, y1, 0);
	fprintf(stderr, "TDRAG pushed\n");
	return NULL;
}

static void inject_key_mod(int sym, int uni, int mod)
{
	SDL_Event e;
	memset(&e, 0, sizeof(e));
	e.type = SDL_KEYDOWN;
	e.key.state = SDL_PRESSED;
	e.key.keysym.sym = sym;
	e.key.keysym.unicode = uni;
	e.key.keysym.mod = mod;
	SDL_PushEvent(&e);
	e.type = SDL_KEYUP;
	e.key.state = SDL_RELEASED;
	SDL_PushEvent(&e);
}

static void inject_key(int sym, int uni)
{
	inject_key_mod(sym, uni, KMOD_NONE);
}

/* DEBUG: "ttext ms string": typing pushed in real time from a thread, as
 * the keyboard does ('<' is backspace, '_' a space) */
static char ttext_s[128];
static int ttext_ms;
static void *ttext_thread(void *p)
{
	const char *c;
	(void) p;
	for (c = ttext_s; *c; c++) {
		if (*c == '<')
			inject_key_mod(SDLK_BACKSPACE, 8, KMOD_NONE);
		else if (*c == '_')
			inject_key_mod(SDLK_SPACE, ' ', KMOD_NONE);
		else if (*c >= 'A' && *c <= 'Z')
			inject_key_mod(*c + 32, *c, KMOD_LSHIFT);
		else
			inject_key_mod(*c, *c, KMOD_NONE);
		usleep(ttext_ms * 1000);
	}
	return NULL;
}

static bool inject_enabled;

/* while a dialog waits: only "calljs" lines, so a test can answer it */
static void inject_poll_modal(void)
{
	FILE *f;
	char line[1024];
	if (!inject_enabled || (f = fopen(INJECT_FILE, "r")) == NULL)
		return;
	unlink(INJECT_FILE);
	while (fgets(line, sizeof line, f) != NULL) {
		char *sp;
		line[strcspn(line, "\r\n")] = 0;
		fprintf(stderr, "inject (modal): %s\n", line);
		if (strncmp(line, "calljs ", 7) != 0)
			continue;
		sp = strchr(line + 7, ' ');
		if (sp != NULL)
			*sp++ = 0;
		webos_js_call(line + 7, sp);
	}
	fclose(f);
}

/* DEBUG: sampling profiler for the C side.  "cprof on" samples the
 * interrupted pc and lr every 2 ms of CPU time; "cprof off" writes them to
 * cprof.txt (resolve on the host with addr2line -f -e nsfb). */
#include <sys/time.h>
#include <ucontext.h>
#define CPROF_MAX (400 * 1000)
static uint32_t *cprof_buf;
static volatile int cprof_n;
#ifdef NS_STALL
int webos_cprof_at(void);
int webos_cprof_at(void) { return cprof_n; }
void webos_cprof_dump(int from);
void webos_cprof_dump(int from)
{
	int i, n = cprof_n, step = (n - from) / 2 / 150 + 1;
	if (cprof_buf == NULL || n - from < 100)
		return;
	fprintf(stderr, "STALLPC");
	for (i = from & ~1; i + 1 < n; i += 2 * step)
		fprintf(stderr, " %x:%x", (unsigned) cprof_buf[i], (unsigned) cprof_buf[i + 1]);
	fprintf(stderr, "\n");
}
#endif
static void cprof_handler(int sig, siginfo_t *si, void *ucv)
{
	ucontext_t *uc = ucv;
	(void) sig; (void) si;
	if (cprof_buf != NULL && cprof_n < CPROF_MAX - 2) {
		cprof_buf[cprof_n] = uc->uc_mcontext.arm_pc;
		cprof_buf[cprof_n + 1] = uc->uc_mcontext.arm_lr;
		cprof_n += 2;
	}
}
static void cprof_start(void)
{
	struct sigaction sa;
	struct itimerval it;
	if (cprof_buf == NULL)
		cprof_buf = malloc(CPROF_MAX * sizeof(uint32_t));
	if (cprof_buf == NULL)
		return;
	cprof_n = 0;
	memset(&sa, 0, sizeof sa);
	sa.sa_sigaction = cprof_handler;
	sa.sa_flags = SA_SIGINFO | SA_RESTART;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGPROF, &sa, NULL);
	it.it_interval.tv_sec = 0;
	it.it_interval.tv_usec = 2000;
	it.it_value = it.it_interval;
	setitimer(ITIMER_PROF, &it, NULL);
	fprintf(stderr, "CPROF started\n");
}
/* DEBUG: SIGUSR2 writes the samples so far to cprof.txt from the signal
 * handler itself (works while the main loop is busy); sampling goes on */
#include <fcntl.h>
static void cprof_usr2(int sig)
{
	char line[24];
	int fd, i, n = cprof_n;
	(void) sig;
	fd = open(WEBOS_USER_DIR "/cprof.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0 || cprof_buf == NULL)
		return;
	for (i = 0; i + 1 < n; i += 2) {
		static const char hx[] = "0123456789abcdef";
		int k, p = 0;
		uint32_t v[2] = { cprof_buf[i], cprof_buf[i + 1] };
		for (k = 0; k < 2; k++) {
			int b;
			for (b = 28; b >= 0; b -= 4)
				line[p++] = hx[(v[k] >> b) & 15];
			line[p++] = k ? '\n' : ' ';
		}
		if (write(fd, line, p) != p)
			break;
	}
	close(fd);
}
static void cprof_stop(void)
{
	struct itimerval it;
	FILE *f;
	int i;
	memset(&it, 0, sizeof it);
	setitimer(ITIMER_PROF, &it, NULL);
	signal(SIGPROF, SIG_IGN);
	f = fopen(WEBOS_USER_DIR "/cprof.txt", "w");
	if (f != NULL && cprof_buf != NULL) {
		for (i = 0; i + 1 < cprof_n; i += 2)
			fprintf(f, "%x %x\n", cprof_buf[i], cprof_buf[i + 1]);
		fclose(f);
	}
	fprintf(stderr, "CPROF stopped: %d samples\n", cprof_n / 2);
}

static void inject_poll(void *p)
{
	int delay = 100;

	if (inject_buf == NULL) {
		FILE *f = fopen(INJECT_FILE, "r");
		if (f != NULL) {
			long len;
			fseek(f, 0, SEEK_END);
			len = ftell(f);
			fseek(f, 0, SEEK_SET);
			inject_buf = calloc(1, len + 1);
			if (inject_buf != NULL &&
			    fread(inject_buf, 1, len, f) != (size_t)len) {
				inject_buf[0] = 0;
			}
			fclose(f);
			unlink(INJECT_FILE);
			inject_pos = inject_buf;
		}
	}

	while (inject_buf != NULL) {
		char line[2048];
		char *nl;
		int x, y, n;

		if (*inject_pos == 0) {
			free(inject_buf);
			inject_buf = inject_pos = NULL;
			break;
		}
		nl = strchr(inject_pos, '\n');
		n = nl ? (int)(nl - inject_pos) : (int)strlen(inject_pos);
		if (n > (int)sizeof(line) - 1)
			n = sizeof(line) - 1;
		memcpy(line, inject_pos, n);
		line[n] = 0;
		inject_pos = nl ? nl + 1 : inject_pos + strlen(inject_pos);

		fprintf(stderr, "inject: %s\n", line);
		if (sscanf(line, "down2 %d %d", &x, &y) == 2) {
			inject_mouse_f(SDL_MOUSEBUTTONDOWN, x, y, 1);
		} else if (sscanf(line, "move2 %d %d", &x, &y) == 2) {
			inject_mouse_f(SDL_MOUSEMOTION, x, y, 1);
		} else if (sscanf(line, "up2 %d %d", &x, &y) == 2) {
			inject_mouse_f(SDL_MOUSEBUTTONUP, x, y, 1);
		} else if (sscanf(line, "down %d %d", &x, &y) == 2) {
			inject_mouse(SDL_MOUSEBUTTONDOWN, x, y);
		} else if (sscanf(line, "move %d %d", &x, &y) == 2) {
			inject_mouse(SDL_MOUSEMOTION, x, y);
		} else if (sscanf(line, "up %d %d", &x, &y) == 2) {
			inject_mouse(SDL_MOUSEBUTTONUP, x, y);
		} else if ((tdrag_wait = 0, sscanf(line,
				  "tdrag %d %d %d %d %d %d", &tdrag_a[0],
				  &tdrag_a[1], &tdrag_a[2], &tdrag_a[3],
				  &tdrag_a[4], &tdrag_wait)) >= 5) {
			pthread_t t;
			if (pthread_create(&t, NULL, tdrag_thread, NULL) == 0)
				pthread_detach(t);
		} else if (sscanf(line, "ttext %d %127s", &ttext_ms,
				  ttext_s) == 2) {
			pthread_t t;
			if (pthread_create(&t, NULL, ttext_thread, NULL) == 0)
				pthread_detach(t);
		} else if (sscanf(line, "tap %d %d", &x, &y) == 2) {
			inject_mouse(SDL_MOUSEBUTTONDOWN, x, y);
			inject_mouse(SDL_MOUSEBUTTONUP, x, y);
		} else if (sscanf(line, "sym %d", &x) == 1) {
			inject_key(x, 0);
		} else if (strcmp(line, "fbstate") == 0) {
			webos_fbstate();
		} else if (strncmp(line, "key ", 4) == 0) {
			inject_key((unsigned char)line[4],
				   (unsigned char)line[4]);
		} else if (strncmp(line, "text ", 5) == 0) {
			char *c;
			for (c = line + 5; *c; c++)
				inject_key((unsigned char)*c,
					   (unsigned char)*c);
		} else if (strncmp(line, "js ", 3) == 0) {
			/* js NAME [ARG1 [ARG2]] : as if called from Enyo */
			char *a[3] = { NULL, NULL, NULL };
			char *save = NULL;
			a[0] = strtok_r(line + 3, " ", &save);
			a[1] = strtok_r(NULL, " ", &save);
			a[2] = strtok_r(NULL, "", &save);
			jsq_push(a[0], a[1], a[2]);
		} else if (strncmp(line, "calljs ", 7) == 0) {
			char *sp = strchr(line + 7, ' ');
			if (sp != NULL)
				*sp++ = 0;
			webos_js_call(line + 7, sp);
		} else if (strcmp(line, "cprof on") == 0) {
			cprof_start();
		} else if (strcmp(line, "cprof off") == 0) {
			cprof_stop();
		} else if (strcmp(line, "mem") == 0) {
			/* DEBUG: what holds memory now */
			extern void duk_qjs_mem_report(FILE *f);
			extern int html_live_contents;
			extern int dukky_live_threads, dukky_deferred_threads;
			struct mallinfo mi = mallinfo();
			fprintf(stderr, "MEM malloc arena %d kB mmap %d kB inuse %d kB free %d kB html contents %d\n",
				mi.arena / 1024, mi.hblkhd / 1024,
				mi.uordblks / 1024, mi.fordblks / 1024,
				html_live_contents);
			fprintf(stderr, "MEM dukky threads %d (waiting to be destroyed: %d)\n",
				dukky_live_threads, dukky_deferred_threads);
			duk_qjs_mem_report(stderr);
			{
				extern struct gui_window *window_list;
				extern void browser_window_debug_state(FILE *f,
					struct browser_window *bw, int depth);
				if (window_list != NULL)
					browser_window_debug_state(stderr,
						window_list->bw, 0);
			}
		} else if (strncmp(line, "jsexec ", 7) == 0) {
			/* DEBUG: run script in the current page */
			extern struct gui_window *window_list;
			if (window_list != NULL)
				browser_window_exec(window_list->bw, line + 7,
						strlen(line + 7));
		} else if (strncmp(line, "jsfile ", 7) == 0) {
			/* DEBUG: run a script file in the current page (the
			 * compat probe is longer than an inject line) */
			extern struct gui_window *window_list;
			FILE *jf = fopen(line + 7, "r");
			if (jf != NULL) {
				long jl;
				char *src;
				fseek(jf, 0, SEEK_END);
				jl = ftell(jf);
				fseek(jf, 0, SEEK_SET);
				src = (jl > 0) ? malloc(jl + 1) : NULL;
				if (src != NULL && fread(src, 1, jl, jf) == (size_t)jl) {
					src[jl] = 0;
					extern unsigned int dukky_debug_budget_ms;
					dukky_debug_budget_ms = 1;
					if (window_list != NULL)
						browser_window_exec(window_list->bw, src, jl);
					dukky_debug_budget_ms = 0;
				}
				free(src);
				fclose(jf);
			}
		} else if (strncmp(line, "reftests ", 9) == 0) {
			extern void webos_reftests(const char *file);
			webos_reftests(line + 9);
		} else if (strcmp(line, "dump") == 0) {
			/* DEBUG: box tree of the current page */
			extern struct gui_window *window_list;
			FILE *df = fopen(WEBOS_USER_DIR "/boxdump.txt", "w");
			if (df != NULL && window_list != NULL)
				browser_window_debug_dump(window_list->bw, df,
						CONTENT_DEBUG_RENDER);
			if (df != NULL)
				fclose(df);
		} else if (sscanf(line, "sleep %d", &x) == 1) {
			delay = x;
			break;
		}
	}

	framebuffer_schedule(delay, inject_poll, NULL);
}

static void stage_dump(int sig)
{
	const char *st = nsfb_webos_stage;
	(void)sig;
	if (write(2, "STAGE: ", 7) < 0 ||
	    write(2, st, strlen(st)) < 0 ||
	    write(2, "\n", 1) < 0) {
		return;
	}
}

/** RadSurf's version, as in appinfo.json (in the working directory) */
static const char *webos_version(void)
{
	static char v[24];
	char buf[1024], *s;
	size_t n;
	FILE *f;

	if (v[0] != 0)
		return v;
	snprintf(v, sizeof v, "?");
	f = fopen("appinfo.json", "r");
	if (f != NULL) {
		n = fread(buf, 1, sizeof buf - 1, f);
		buf[n] = 0;
		fclose(f);
		s = json_get_string(buf, "version");
		if (s != NULL && s[0] != 0)
			snprintf(v, sizeof v, "%s", s);
		free(s);
	}
	return v;
}

/* Fatal signals: log where it happened (pc, lr, fault address and the
 * stack words that point into our code, for addr2line -f -e nsfb) before
 * dying, since there are no core dumps on the device. */
extern char __executable_start, etext;
static void crash_hex(char *b, int *n, uint32_t v)
{
	int i;
	for (i = 28; i >= 0; i -= 4)
		b[(*n)++] = "0123456789abcdef"[(v >> i) & 15];
}
/* end of the main stack (from /proc/self/maps at startup) and a log
 * that survives the relaunch truncating netsurf.log */
static uintptr_t crash_stack_end;
/* which RadSurf it was, made beforehand; the time is added */
static char crash_who[96];
static int crash_who_len;
static int crash_fd = -1;
static void crash_write(const char *b, int n)
{
	if (write(2, b, n) < 0) {
		/* ignore */
	}
	if (crash_fd >= 0 && write(crash_fd, b, n) < 0) {
		/* ignore */
	}
}
static void crash_handler(int sig, siginfo_t *si, void *ucv)
{
	ucontext_t *uc = ucv;
	uint32_t *sp = (uint32_t *) uc->uc_mcontext.arm_sp;
	uint32_t lo = (uint32_t) (uintptr_t) &__executable_start;
	uint32_t hi = (uint32_t) (uintptr_t) &etext;
	char b[160];
	int n = 0, i, found = 0;
	time_t now = time(NULL);

	if (crash_who_len > 0) {
		char d[12];
		memcpy(b, crash_who, crash_who_len);
		n = crash_who_len;
		for (i = 0; i < 11 && (now > 0 || i == 0); i++, now /= 10)
			d[i] = '0' + now % 10;
		while (i > 0)
			b[n++] = d[--i];
		b[n++] = '\n';
		crash_write(b, n);
		n = 0;
	}
	memcpy(b + n, "CRASH sig ", 10); n += 10;
	crash_hex(b, &n, sig);
	memcpy(b + n, " pc ", 4); n += 4;
	crash_hex(b, &n, uc->uc_mcontext.arm_pc);
	memcpy(b + n, " lr ", 4); n += 4;
	crash_hex(b, &n, uc->uc_mcontext.arm_lr);
	memcpy(b + n, " addr ", 6); n += 6;
	crash_hex(b, &n, (uint32_t) (uintptr_t) si->si_addr);
	b[n++] = '\n';
	crash_write(b, n);
	n = 0;
	memcpy(b + n, "CRASH stack", 11); n += 11;
	for (i = 0; i < 4096 && found < 48; i++) {
		uint32_t w = sp[i];
		if (w >= lo && w < hi) {
			b[n++] = ' ';
			crash_hex(b, &n, w);
			found++;
			if (n > 140) {
				b[n++] = '\n';
				crash_write(b, n);
				n = 0;
				memcpy(b + n, "CRASH stack", 11); n += 11;
			}
		}
		/* stop at the end of the stack (reading past it faults) */
		if (crash_stack_end == 0 ||
		    (uintptr_t) &sp[i + 1] >= crash_stack_end)
			break;
	}
	b[n++] = '\n';
	crash_write(b, n);
	{
		extern void duk_qjs_dump_compiling(void);
		duk_qjs_dump_compiling();
	}
	signal(sig, SIG_DFL);
	raise(sig);
}

/* a normal exit says so, to tell it from the process being killed */
static void webos_exit_note(void)
{
	static const char m[] = "EXIT normal\n";
	if (write(2, m, sizeof m - 1) < 0)
		return;
}

static void webos_install_stage_dump(void)
{
	static char altstack[16384];
	stack_t ss;
	struct sigaction sa;
	int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
	unsigned i;

	signal(SIGUSR1, stage_dump);
	atexit(webos_exit_note);
	/* "free(): invalid pointer" and the like go to the log */
	setenv("LIBC_FATAL_STDERR_", "1", 1);

	/* where the main stack ends, for the crash handler's walk */
	{
		FILE *m = fopen("/proc/self/maps", "r");
		char line[256];
		while (m != NULL && fgets(line, sizeof line, m) != NULL) {
			unsigned long a, e;
			if (strstr(line, "[stack]") != NULL &&
			    sscanf(line, "%lx-%lx", &a, &e) == 2) {
				crash_stack_end = e;
				break;
			}
		}
		if (m != NULL)
			fclose(m);
	}
	crash_who_len = snprintf(crash_who, sizeof crash_who,
			"CRASH version %.20s built " __DATE__ " " __TIME__
			" time ", webos_version());
	if (webos_instance == 0)
		webos_report_trim(WEBOS_USER_DIR "/crash.log", 64 * 1024);
	crash_fd = open(WEBOS_USER_DIR "/crash.log",
			O_WRONLY | O_CREAT | O_APPEND, 0644);

	ss.ss_sp = altstack;
	ss.ss_size = sizeof altstack;
	ss.ss_flags = 0;
	sigaltstack(&ss, NULL);
	memset(&sa, 0, sizeof sa);
	sa.sa_sigaction = crash_handler;
	sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
	sigemptyset(&sa.sa_mask);
	for (i = 0; i < sizeof sigs / sizeof sigs[0]; i++)
		sigaction(sigs[i], &sa, NULL);
}


/*
 * Hybrid (Enyo app + plugin) bridge.
 *
 * NetSurf runs as the plugin of a small Enyo application so that the
 * system status bar and the application menu are available, as in the
 * stock browser. The Enyo side calls the handlers registered here (on a
 * PDL thread); they only queue the request, which the main loop then
 * carries out. The plugin calls back into JavaScript with PDL_CallJS.
 */
#include <pthread.h>
#include <unistd.h>
#include <nsutils/time.h>
#include <dirent.h>
#include "utils/nsoption.h"
#include "utils/nsurl.h"
#include "utils/useragent.h"
#include "netsurf/url_db.h"
#include "netsurf/cookie_db.h"
#include "content/urldb.h"
#include "content/llcache.h"
#include "desktop/searchweb.h"

struct webos_jscmd {
	struct webos_jscmd *next;
	char *arg[3];
};

static pthread_mutex_t jsq_lock = PTHREAD_MUTEX_INITIALIZER;
static struct webos_jscmd *jsq_head = NULL, *jsq_tail = NULL;
static char *prefs_json = NULL;

static void jsq_push(const char *a0, const char *a1, const char *a2)
{
	struct webos_jscmd *c = calloc(1, sizeof(*c));
	SDL_Event e;

	if (c == NULL)
		return;
	c->arg[0] = strdup(a0 ? a0 : "");
	c->arg[1] = strdup(a1 ? a1 : "");
	c->arg[2] = strdup(a2 ? a2 : "");
	pthread_mutex_lock(&jsq_lock);
	if (jsq_tail != NULL)
		jsq_tail->next = c;
	else
		jsq_head = c;
	jsq_tail = c;
	pthread_mutex_unlock(&jsq_lock);

	/* wake the main loop */
	memset(&e, 0, sizeof(e));
	e.type = SDL_USEREVENT;
	SDL_PushEvent(&e);
}

/* JS: plugin.command(name, arg1, arg2) */
static PDL_bool js_command(PDL_JSParameters *p)
{
	int n = PDL_GetNumJSParams(p);
	jsq_push(n > 0 ? PDL_GetJSParamString(p, 0) : "",
		 n > 1 ? PDL_GetJSParamString(p, 1) : "",
		 n > 2 ? PDL_GetJSParamString(p, 2) : "");
	PDL_JSReply(p, "ok");
	return PDL_TRUE;
}

/* ---- page dialogs (alert/confirm/prompt) ---- */

static pthread_mutex_t dlg_lock = PTHREAD_MUTEX_INITIALIZER;
static int dlg_state;		/* 0 idle, 1 waiting, 2 answered */

/* DEBUG: why the screen may not change (inject "fbstate", SIGUSR1) */
static void webos_fbstate(void)
{
	extern void nsfb_webos_debug(char *buf, int len);
	extern void framebuffer_debug_layer(char *buf, int len);
	extern volatile int dukky_page_hidden;
	extern fbtk_widget_t *fbtk;
	char a[200], b[64];

	nsfb_webos_debug(a, sizeof a);
	framebuffer_debug_layer(b, sizeof b);
	fprintf(stderr, "FBSTATE %s | %s | redraw %d | dlg %d kbd want %d shown %d "
		"manual %d pending %d | hidden %d bridge %d\n", a, b,
		fbtk != NULL ? (int) fbtk_get_redraw_pending(fbtk) : -1,
		dlg_state, kbd_wanted, kbd_shown, kbd_manual, kbd_pending,
		dukky_page_hidden, js_bridge);
}
static bool dlg_ok;
static char *dlg_text;

/* JS: plugin.dialogResult(ok "1"/"0", text) */
/* JS: the card has handled "ready" and shows the plugin: presenting is
 * safe from now on (a hybrid gets no SDL_VIDEOEXPOSE; presenting before
 * this can block in Palm's SDL for good) */
static PDL_bool js_shown(PDL_JSParameters *p)
{
	SDL_Event e;

	(void) p;
	if (nsfb_webos_present_gate_ms != 0) {
		nsfb_webos_present_gate_ms = 0;
		memset(&e, 0, sizeof(e));
		e.type = SDL_USEREVENT;	/* wake the main loop to present */
		SDL_PushEvent(&e);
	}
	return PDL_TRUE;
}

/* the card went out of sight ("0") or came back ("1") */
static PDL_bool js_visible(PDL_JSParameters *p)
{
	extern volatile int dukky_page_hidden;
	int hidden = PDL_GetNumJSParams(p) > 0 &&
		strcmp(PDL_GetJSParamString(p, 0), "0") == 0;
	if (hidden != dukky_page_hidden) {
		fprintf(stderr, "card %s\n", hidden ? "hidden" : "visible");
		jsq_push("cardHidden", hidden ? "1" : "0", "");
	}
	dukky_page_hidden = hidden;
	return PDL_TRUE;
}

static PDL_bool js_dialog_result(PDL_JSParameters *p)
{
	int n = PDL_GetNumJSParams(p);
	pthread_mutex_lock(&dlg_lock);
	if (dlg_state == 1) {
		dlg_ok = n > 0 && strcmp(PDL_GetJSParamString(p, 0), "1") == 0;
		free(dlg_text);
		dlg_text = strdup(n > 1 ? PDL_GetJSParamString(p, 1) : "");
		dlg_state = 2;
	}
	pthread_mutex_unlock(&dlg_lock);
	PDL_JSReply(p, "ok");
	return PDL_TRUE;
}

static void dlg_json_str(char *out, size_t outlen, const char *s, size_t max)
{
	size_t o = 0, n = 0;
	if (outlen < 3) return;
	out[o++] = '"';
	for (; *s && o + 8 < outlen && n < max; s++, n++) {
		unsigned char c = *s;
		if (c == '"' || c == '\\') { out[o++] = '\\'; out[o++] = c; }
		else if (c == '\n') { out[o++] = '\\'; out[o++] = 'n'; }
		else if (c < 0x20) { o += snprintf(out + o, outlen - o, "\\u%04x", c); }
		else out[o++] = c;
	}
	out[o++] = '"';
	out[o] = 0;
}

/* exported interface documented in webos.h */
bool webos_js_dialog(const char *kind, const char *msg, const char *def,
		     char **out)
{
	char *json, km[32], *mm, *dm;
	size_t ml = strlen(msg) * 6 + 16, dl = strlen(def) * 6 + 16;
	uint64_t t0, now;
	bool ok;
	SDL_Event saved[64];
	int nsaved = 0, i;

	*out = NULL;
	if (!js_bridge || dlg_state != 0)
		return false;
	mm = malloc(ml); dm = malloc(dl);
	json = malloc(ml + dl + 128);
	if (mm == NULL || dm == NULL || json == NULL) {
		free(mm); free(dm); free(json);
		return false;
	}
	dlg_json_str(km, sizeof km, kind, 16);
	dlg_json_str(mm, ml, msg, 4000);
	dlg_json_str(dm, dl, def, 1000);
	sprintf(json, "{\"kind\":%s,\"message\":%s,\"value\":%s}", km, mm, dm);
	pthread_mutex_lock(&dlg_lock);
	dlg_state = 1;
	pthread_mutex_unlock(&dlg_lock);
	webos_js_call("jsDialog", json);
	free(json); free(mm); free(dm);

	/* modal: wait for the answer (handlers run on a PDL thread) */
	nsu_getmonotonic_ms(&t0);
	for (;;) {
		int st;
		pthread_mutex_lock(&dlg_lock);
		st = dlg_state;
		pthread_mutex_unlock(&dlg_lock);
		if (st == 2)
			break;
		nsu_getmonotonic_ms(&now);
		if (now - t0 > 10 * 60 * 1000)
			break;
		/* PDL delivers plugin->JS calls while SDL events are polled;
		 * keep input events to put back after the dialog */
		{
			SDL_Event ev;
			while (SDL_PollEvent(&ev)) {
				if (nsaved < (int)(sizeof saved / sizeof saved[0]) &&
				    ev.type != SDL_USEREVENT)
					saved[nsaved++] = ev;
			}
		}
		inject_poll_modal();
		usleep(20000);
	}
	pthread_mutex_lock(&dlg_lock);
	ok = dlg_state == 2 && dlg_ok;
	if (ok) {
		*out = dlg_text;
		dlg_text = NULL;
	}
	free(dlg_text);
	dlg_text = NULL;
	dlg_state = 0;
	pthread_mutex_unlock(&dlg_lock);
	for (i = 0; i < nsaved; i++)
		SDL_PushEvent(&saved[i]);
	return true;
}

/* JS: plugin.getPrefs() -> JSON string */
static PDL_bool js_get_prefs(PDL_JSParameters *p)
{
	pthread_mutex_lock(&jsq_lock);
	PDL_JSReply(p, prefs_json ? prefs_json : "{}");
	pthread_mutex_unlock(&jsq_lock);
	return PDL_TRUE;
}

/* append a JSON string literal */
static void json_str(char **buf, size_t *len, size_t *cap, const char *s)
{
	char tmp[8];
	const char *c;
	size_t need = strlen(s) * 6 + 3;

	if (*len + need >= *cap) {
		char *n = realloc(*buf, *cap + need + 256);
		if (n == NULL)
			return;
		*buf = n;
		*cap += need + 256;
	}
	(*buf)[(*len)++] = '"';
	for (c = s; *c; c++) {
		unsigned char ch = *c;
		if (ch == '"' || ch == '\\') {
			(*buf)[(*len)++] = '\\';
			(*buf)[(*len)++] = ch;
		} else if (ch < 0x20) {
			snprintf(tmp, sizeof(tmp), "\\u%04x", ch);
			memcpy(*buf + *len, tmp, 6);
			*len += 6;
		} else {
			(*buf)[(*len)++] = ch;
		}
	}
	(*buf)[(*len)++] = '"';
	(*buf)[*len] = 0;
}

static void json_raw(char **buf, size_t *len, size_t *cap, const char *s)
{
	size_t l = strlen(s);
	if (*len + l + 1 >= *cap) {
		char *n = realloc(*buf, *cap + l + 256);
		if (n == NULL)
			return;
		*buf = n;
		*cap += l + 256;
	}
	memcpy(*buf + *len, s, l + 1);
	*len += l;
}

/* the page the Home button opens, or "" for RadSurf's own Home page */
const char *webos_home_page(void)
{
	const char *h = nsoption_charp(homepage_url);

	return h != NULL && (strncasecmp(h, "http://", 7) == 0 ||
			strncasecmp(h, "https://", 8) == 0) ? h : "";
}

/* rebuild the preferences JSON handed to the Enyo preferences view */
static void webos_prefs_refresh(void)
{
	char *buf = NULL;
	size_t len = 0, cap = 0;
	char tmp[256];
	ssize_t it = 0;
	const char *name;
	bool first = true;

	snprintf(tmp, sizeof(tmp),
		 "{\"enableJavascript\":%s,"
		 "\"loadImages\":%s,\"blockAds\":%s,\"doNotTrack\":%s,"
		 "\"mobileSites\":%s,\"preferDark\":%s,"
		 "\"fontSize\":%d,\"searchProvider\":%d,\"providers\":[",
		 nsoption_bool(enable_javascript) ? "true" : "false",
		 nsoption_bool(foreground_images) ? "true" : "false",
		 nsoption_bool(block_advertisements) ? "true" : "false",
		 nsoption_bool(do_not_track) ? "true" : "false",
		 nsoption_bool(webos_mobile_ua) ? "true" : "false",
		 nsoption_bool(prefer_dark_mode) ? "true" : "false",
		 nsoption_int(font_size),
		 nsoption_int(search_provider));
	json_raw(&buf, &len, &cap, tmp);
	while ((it = search_web_iterate_providers(it, &name)) != -1) {
		if (!first)
			json_raw(&buf, &len, &cap, ",");
		first = false;
		json_str(&buf, &len, &cap, name);
	}
	json_raw(&buf, &len, &cap, "],\"homePage\":");
	json_str(&buf, &len, &cap, webos_home_page());
	json_raw(&buf, &len, &cap, "}");

	pthread_mutex_lock(&jsq_lock);
	free(prefs_json);
	prefs_json = buf;
	pthread_mutex_unlock(&jsq_lock);
}

/** the preferences file as this window knows it */
static struct site_file prefs_file;

static void webos_prefs_save(void)
{
	nsoption_write(WEBOS_USER_DIR "/Choices", NULL, NULL);
	(void) site_file_changed(WEBOS_USER_DIR "/Choices", &prefs_file);
	webos_prefs_refresh();
}

/* clearing private data */
struct cookie_ref { struct cookie_ref *next; char *d, *p, *n; };
static struct cookie_ref *cookie_refs;

static bool collect_cookie(const struct cookie_data *c)
{
	struct cookie_ref *r = calloc(1, sizeof(*r));
	if (r == NULL)
		return false;
	r->d = strdup(c->domain);
	r->p = strdup(c->path);
	r->n = strdup(c->name);
	r->next = cookie_refs;
	cookie_refs = r;
	return true;
}

static bool reset_visit(nsurl *url, const struct url_data *data)
{
	(void)data;
	urldb_reset_url_visit_data(url);
	return true;
}

static void webos_clear(const char *what)
{
	if (strcmp(what, "cookies") == 0) {
		cookie_refs = NULL;
		urldb_iterate_cookies(collect_cookie);
		while (cookie_refs != NULL) {
			struct cookie_ref *r = cookie_refs;
			cookie_refs = r->next;
			urldb_delete_cookie(r->d, r->p, r->n);
			free(r->d); free(r->p); free(r->n); free(r);
		}
		urldb_save_cookies(nsoption_charp(cookie_jar));
	} else if (strcmp(what, "history") == 0) {
		urldb_iterate_entries(reset_visit);
		if (webos_private)
			/* (this card's own history is not for the file) */
			unlink(WEBOS_USER_DIR "/URLs");
		else
			urldb_save(WEBOS_USER_DIR "/URLs");
	} else if (strcmp(what, "cache") == 0) {
		FILE *f;
		llcache_clean(true);
		/* the disk cache is in use; empty it at the next start */
		f = fopen(WEBOS_USER_DIR "/cache.clear", "w");
		if (f != NULL)
			fclose(f);
	}
}

static void rm_tree(const char *path)
{
	DIR *d = opendir(path);
	struct dirent *e;
	char sub[1024];
	struct stat st;

	if (d == NULL) {
		unlink(path);
		return;
	}
	while ((e = readdir(d)) != NULL) {
		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
			continue;
		snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
		if (lstat(sub, &st) == 0 && S_ISDIR(st.st_mode))
			rm_tree(sub);
		else
			unlink(sub);
	}
	closedir(d);
	rmdir(path);
}

/* Take over preferences another window saved while this one was away: each is
 * a process, and the next to save would put its old ones back. */
static void webos_prefs_again(void)
{
	static const enum nsoption_e ids[] = {
		NSOPTION_enable_javascript, NSOPTION_foreground_images,
		NSOPTION_background_images, NSOPTION_block_advertisements,
		NSOPTION_do_not_track, NSOPTION_webos_mobile_ua,
		NSOPTION_prefer_dark_mode, NSOPTION_font_size,
		NSOPTION_search_provider,
	};
	bool dark = nsoption_bool(prefer_dark_mode);
	int size = nsoption_int(font_size);
	int find = nsoption_int(search_provider);
	unsigned int i;

	if (!site_file_changed(WEBOS_USER_DIR "/Choices", &prefs_file))
		return;
	/* (what is as it is by default is not in the file) */
	for (i = 0; i < sizeof ids / sizeof ids[0]; i++)
		nsoptions[ids[i]].value = nsoptions_default[ids[i]].value;
	nsoption_read(WEBOS_USER_DIR "/Choices", NULL);
	webos_prefs_refresh();
	if (find != nsoption_int(search_provider))
		search_web_select_provider(nsoption_int(search_provider));
	if (dark != nsoption_bool(prefer_dark_mode))
		css_set_prefer_dark(nsoption_bool(prefer_dark_mode));
	if (dark != nsoption_bool(prefer_dark_mode) ||
	    size != nsoption_int(font_size))
		webos_gui_reload(dark != nsoption_bool(prefer_dark_mode));
}

static void webos_set_pref(const char *name, const char *value)
{
	bool b = (strcmp(value, "true") == 0 || strcmp(value, "1") == 0);
	bool relayout = false;

	if (strcmp(name, "enableJavascript") == 0) {
		nsoption_set_bool(enable_javascript, b);
		webos_gui_site_refresh();
	} else if (strcmp(name, "loadImages") == 0) {
		nsoption_set_bool(foreground_images, b);
		nsoption_set_bool(background_images, b);
	} else if (strcmp(name, "blockAds") == 0) {
		nsoption_set_bool(block_advertisements, b);
	} else if (strcmp(name, "doNotTrack") == 0) {
		nsoption_set_bool(do_not_track, b);
	} else if (strcmp(name, "mobileSites") == 0) {
		nsoption_set_bool(webos_mobile_ua, b);
		webos_gui_site_refresh();
	} else if (strcmp(name, "preferDark") == 0) {
		relayout = b != nsoption_bool(prefer_dark_mode);
		nsoption_set_bool(prefer_dark_mode, b);
		css_set_prefer_dark(b);
	} else if (strcmp(name, "fontSize") == 0) {
		int v = atoi(value);
		if (v >= 80 && v <= 300) {
			nsoption_set_int(font_size, v);
			relayout = true;
		}
	} else if (strcmp(name, "homePage") == 0) {
		nsurl *u = NULL;

		if (value[0] != 0) {
			/* (kept as the parser writes it: a valid address) */
			if (nsurl_create(value, &u) != NSERROR_OK)
				return;
			nsoption_set_charp(homepage_url,
					strdup(nsurl_access(u)));
			nsurl_unref(u);
		} else {
			nsoption_set_charp(homepage_url,
					strdup("about:welcome"));
		}
	} else if (strcmp(name, "searchProvider") == 0) {
		nsoption_set_int(search_provider, atoi(value));
		search_web_select_provider(atoi(value));
	} else {
		return;
	}
	webos_prefs_save();
	/* (all of it for the look: style sheets are kept as parsed) */
	if (relayout)
		webos_gui_reload(strcmp(name, "preferDark") == 0);
}

/* exported interface documented in webos.h */
bool webos_is_start_page(const char *url)
{
	return url != NULL && (strcmp(url, "about:welcome") == 0 ||
		(private_start[0] != 0 && strcmp(url, private_start) == 0));
}

static void webos_page_json_call(const char *fn, const char *url,
		const char *title);

void webos_page_loaded(const char *url, const char *title)
{
	if (url == NULL || webos_is_start_page(url))
		return;	/* (the start page is not history) */
	webos_page_json_call("pageLoaded", url, title);
}

/* exported interface documented in webos.h */
void webos_cf_blocked(const char *url, const char *title)
{
	if (url != NULL)
		webos_page_json_call("cfBlocked", url, title);
}

/* fn({"url": url, "title": title}) in the card */
static void webos_page_json_call(const char *fn, const char *url,
		const char *title)
{
	char *buf = NULL;
	size_t len = 0, cap = 0;

	json_str(&buf, &len, &cap, "");	/* allocate */
	len = 0;
	if (buf == NULL)
		return;
	buf[len++] = '{';
	buf[len] = 0;
	json_str(&buf, &len, &cap, "url");
	if (buf != NULL) { buf[len++] = ':'; buf[len] = 0; }
	json_str(&buf, &len, &cap, url);
	if (buf != NULL) { buf[len++] = ','; buf[len] = 0; }
	json_str(&buf, &len, &cap, "title");
	if (buf != NULL) { buf[len++] = ':'; buf[len] = 0; }
	json_str(&buf, &len, &cap, title != NULL ? title : "");
	if (buf == NULL || len + 2 >= cap) {
		free(buf);
		return;
	}
	buf[len++] = '}';
	buf[len] = 0;
	webos_js_call(fn, buf);
	free(buf);
}

/* clear a string that held a password */
static void wipe(char *s)
{
	volatile char *p = s;

	while (*p != 0)
		*p++ = 0;
}

/* the page side of saved logins (html/login.h) */
void webos_login_submitted(const char *origin, const char *user,
		const char *pass);
void webos_login_submitted(const char *origin, const char *user,
		const char *pass)
{
	char *buf = NULL;
	size_t len = 0, cap;

	/* room for all of it at once: growing would leave copies behind */
	cap = 6 * (strlen(origin) + strlen(user) + strlen(pass)) + 1024;
	buf = calloc(1, cap);
	if (buf == NULL)
		return;
	json_raw(&buf, &len, &cap, "{\"origin\":");
	json_str(&buf, &len, &cap, origin);
	json_raw(&buf, &len, &cap, ",\"user\":");
	json_str(&buf, &len, &cap, user);
	json_raw(&buf, &len, &cap, ",\"pass\":");
	json_str(&buf, &len, &cap, pass);
	json_raw(&buf, &len, &cap, "}");
	webos_js_call("loginSubmitted", buf);
	wipe(buf);
	free(buf);
}

void webos_login_tapped(const char *origin);
void webos_login_tapped(const char *origin)
{
	webos_js_call("loginTapped", origin);
}

/* exported interface documented in webos.h */
void webos_js_call(const char *fn, const char *arg)
{
	const char *params[1];

	if (!js_bridge)
		return;
	params[0] = arg ? arg : "";
	if (PDL_CallJS(fn, params, 1) != PDL_NOERROR) {
		NSLOG(netsurf, INFO, "PDL_CallJS(%s): %s", fn, PDL_GetError());
	}
}

/* a word should be another (on webos_spell.c's thread) */
static void spell_answer(unsigned int serial, const char *word)
{
	char n[16];

	snprintf(n, sizeof n, "%u", serial);
	jsq_push("spelled", n, word);
}

/* (for assist.c) look a word up; the answer, if there is one, comes to
 * html_webos_assist_reply() */
bool webos_spell_ask(const char *word, unsigned int serial);
bool webos_spell_ask(const char *word, unsigned int serial)
{
	return webos_spell_queue(word, serial, spell_answer);
}

/* exported interface documented in webos.h */
void webos_report(const char *url)
{
	struct stat st;
	size_t len = strlen(url) + 4;
	char *arg = malloc(len);
	/* a private card keeps no log, and tells nothing of the others */
	bool log = !webos_private && webos_log[0] != 0 &&
			webos_report_write(REPORT_FILE, webos_version(),
				webos_log, REPORT_CRASH);
	bool crash = stat(WEBOS_USER_DIR "/crash.log", &st) == 0 &&
			st.st_size > 0;

	/* which files there are, then the address */
	if (arg != NULL) {
		snprintf(arg, len, "%c%c %s", log ? 'r' : '-',
				crash ? 'c' : '-', url);
		webos_js_call("report", arg);
		free(arg);
	}
}

/* exported interface documented in webos.h */
bool webos_is_hybrid(void)
{
	return js_bridge;
}

/* ---- update check: once per launch, the GitHub releases of RadSurf go
 * to the card (updateChunk... updateDone), which picks the newest release
 * with an .ipk and offers it (Preware installs it).  The request goes
 * through NetSurf's own fetcher: webOS's stock TLS cannot reach GitHub.
 * <data>/update-test.json, when present, stands in for GitHub. */
#include "content/fetch.h"

#define UPDATE_URL "https://api.github.com/repos/alan-morford/radsurf/releases?per_page=10"
#define UPDATE_DELAY_MS 15000
#define UPDATE_TEST "/media/internal/.netsurf/update-test.json"

static struct fetch *update_fetch;
static char *update_body;
static size_t update_len, update_cap;

static void update_deliver(const char *b, size_t n)
{
	char chunk[4097];
	size_t i = 0;

	while (i < n) {
		size_t k = n - i > 4096 ? 4096 : n - i;
		/* never split a UTF-8 sequence between two calls */
		while (k > 1 && i + k < n && ((unsigned char)b[i + k] & 0xC0) == 0x80)
			k--;
		memcpy(chunk, b + i, k);
		chunk[k] = 0;
		webos_js_call("updateChunk", chunk);
		i += k;
	}
	webos_js_call("updateDone", "");
}

static void update_cb(const fetch_msg *msg, void *p)
{
	(void)p;
	switch (msg->type) {
	case FETCH_DATA: {
		size_t n = msg->data.header_or_data.len;
		if (update_len + n + 1 > update_cap) {
			size_t nc = update_cap ? update_cap * 2 : 32768;
			char *nb;
			while (nc < update_len + n + 1)
				nc *= 2;
			if (nc > 4u << 20 || (nb = realloc(update_body, nc)) == NULL)
				break;
			update_body = nb;
			update_cap = nc;
		}
		memcpy(update_body + update_len, msg->data.header_or_data.buf, n);
		update_len += n;
		break;
	}
	case FETCH_FINISHED:
		update_fetch = NULL;	/* frees itself */
		fprintf(stderr, "update check: %u bytes\n", (unsigned)update_len);
		if (update_body != NULL && update_len > 0) {
			update_body[update_len] = 0;
			update_deliver(update_body, update_len);
		}
		free(update_body);
		update_body = NULL;
		break;
	case FETCH_HEADER:
	case FETCH_PROGRESS:
	case FETCH_CERTS:	/* (every https fetch reports its chain) */
		break;
	default:
		/* offline, rate limited, ...: no update offer this time */
		fprintf(stderr, "update check: no answer (%d)\n", msg->type);
		if (update_fetch != NULL)
			fetch_abort(update_fetch);
		update_fetch = NULL;
		free(update_body);
		update_body = NULL;
		break;
	}
}

static void update_check(void *p)
{
	static const char *hdrs[] = {
		"Accept: application/vnd.github+json", NULL
	};
	nsurl *url;
	FILE *f;

	(void)p;
	f = fopen(UPDATE_TEST, "r");
	if (f != NULL) {
		char *b = malloc(1 << 20);
		size_t n = b ? fread(b, 1, (1 << 20) - 1, f) : 0;
		fclose(f);
		if (b != NULL) {
			fprintf(stderr, "update check: using %s\n", UPDATE_TEST);
			update_deliver(b, n);
			free(b);
		}
		return;
	}
	if (nsurl_create(UPDATE_URL, &url) != NSERROR_OK)
		return;
	update_len = 0;
	fprintf(stderr, "update check: asking GitHub\n");
	if (fetch_start(url, NULL, update_cb, NULL, true, NULL, NULL, false,
			false, hdrs, &update_fetch) != NSERROR_OK)
		update_fetch = NULL;
	nsurl_unref(url);
}

/* exported interface documented in webos.h */
void webos_js_init(void)
{
	if (PDL_IsPlugin() != PDL_TRUE) {
		webos_prefs_refresh();
		return;
	}
	PDL_RegisterJSHandler("command", js_command);
	dukky_user_abort = webos_user_abort;
	PDL_RegisterJSHandler("getPrefs", js_get_prefs);
	PDL_RegisterJSHandler("dialogResult", js_dialog_result);
	PDL_RegisterJSHandler("shown", js_shown);
	PDL_RegisterJSHandler("visible", js_visible);
	if (PDL_JSRegistrationComplete() != PDL_NOERROR) {
		fprintf(stderr, "PDL_JSRegistrationComplete: %s\n",
			PDL_GetError());
		return;
	}
	js_bridge = true;
	webos_prefs_refresh();
	webos_js_call("ready", "");
	fprintf(stderr, "hybrid bridge ready\n");
	if (access("/media/internal/.netsurf/no-update-check", F_OK) != 0)
		framebuffer_schedule(UPDATE_DELAY_MS, update_check, NULL);
}

/* free memory inside the heap goes back to the system (nsmalloc.c) */
size_t ns_malloc_release(size_t least);
static void webos_release(void *p)
{
	uint64_t t0 = 0, t1 = 0;
	size_t n;

	nsu_getmonotonic_ms(&t0);
	malloc_trim(0);
	/* later (p set): also the small gaps between what is in use */
	n = ns_malloc_release((p != NULL ? 12 : 64) * 1024);
	nsu_getmonotonic_ms(&t1);
	if (n > 1024 * 1024)
		fprintf(stderr, "released %u kB in %d ms\n",
			(unsigned int) (n / 1024), (int) (t1 - t0));
}

/* a page was left: give its memory back when the next one has settled */
void webos_release_later(void);
void webos_release_later(void)
{
	static int later;
	framebuffer_schedule(2500, webos_release, NULL);
	/* parts of a big page go only after a while */
	framebuffer_schedule(20000, webos_release, &later);
}

/* The card has been out of sight a while: give memory back.  webOS
 * holds a background native process to 64 MB and, when the system runs
 * short, kills the ones over it; what a hidden card keeps also counts
 * against new cards ("too many cards").  Decoded images are converted
 * again when drawn, unused cache entries are fetched again (from the
 * disc cache) and free heap pages go back to the system. */
static void webos_bg_trim(void *p)
{
	extern volatile int dukky_page_hidden;
	extern void duk_qjs_gc_all(void);
	extern void framebuffer_layer_release(void);
	struct mallinfo m0, m1;

	(void) p;
	if (!dukky_page_hidden)
		return;
	m0 = mallinfo();
	image_cache_purge();
	llcache_clean(true);
	duk_qjs_gc_all();
	framebuffer_layer_release();
	malloc_trim(0);
	ns_malloc_release(12 * 1024);
	m1 = mallinfo();
	fprintf(stderr, "bg trim: heap %d -> %d kB\n",
	      (int)(m0.arena + m0.hblkhd) / 1024,
	      (int)(m1.arena + m1.hblkhd) / 1024);
}

/* webOS's memory gauge (the one that refuses new cards past "low"):
 * while it is above normal, keep only what the page on screen needs */
static void webos_mem_watch(void *p)
{
	extern volatile int dukky_page_hidden;
	extern void duk_qjs_gc_all(void);
	extern void framebuffer_layer_release(void);
	static int last;
	char line[128];
	int level = 0;
	FILE *f = fopen("/sys/class/memnotify/meminfo", "r");

	(void) p;
	if (f != NULL) {
		while (fgets(line, sizeof line, f) != NULL) {
			if (strncmp(line, "Current Threshold:", 18) == 0) {
				if (strstr(line, "medium")) level = 1;
				else if (strstr(line, "low")) level = 2;
				else if (strstr(line, "critical") ||
					 strstr(line, "reboot")) level = 3;
				break;
			}
		}
		fclose(f);
	}
	if (level > 0) {
		if (level != last)
			fprintf(stderr, "memory gauge %d: trimming\n", level);
		if (dukky_page_hidden)
			image_cache_purge();
		/* nearly out: the page on screen matters most */
		if (level >= 3)
			webos_gui_drop_covered();
		llcache_clean(true);
		duk_qjs_gc_all();
		framebuffer_layer_release();
		malloc_trim(0);
		ns_malloc_release(12 * 1024);
	}
	last = level;
	framebuffer_schedule(level > 0 ? 5000 : 10000, webos_mem_watch, NULL);
}

/* ---- the Home page: the 15 pages visited most often.  It has to be there at
 * once, so RadSurf writes the whole page itself (about:welcome): no scripts,
 * nothing else to fetch but the icons. */

/* the bookmarked urls, a JSON object from the card, kept for the next start */
#define START_BOOKMARKS "/media/internal/.netsurf/startpage.js"
static char *start_json;

static void webos_start_bookmarks(const char *json, const char *reload)
{
	FILE *f = webos_private ? NULL : fopen(START_BOOKMARKS ".tmp", "w");
	if (f == NULL)
		return;
	free(start_json);
	start_json = strdup(json);
	/* {titles: [title], bookmarks: [url]} from the card */
	fprintf(f, "window.radStart = %s;\n", json[0] == '{' ? json : "{}");
	if (fclose(f) == 0)
		rename(START_BOOKMARKS ".tmp", START_BOOKMARKS);
	if (reload != NULL && reload[0] == '1')
		webos_gui_reload_start();
}

/* an address without its #fragment and closing slashes: how long it is */
static size_t start_key(const char *u, size_t n)
{
	const char *h = memchr(u, '#', n);

	if (h != NULL)
		n = h - u;
	while (n > 0 && u[n - 1] == '/')
		n--;
	return n;
}

/* the card's list, read from the last run's copy if it has not come yet */
static bool start_load(void)
{
	FILE *f;
	long size;

	if (start_json != NULL)
		return true;
	f = fopen(START_BOOKMARKS, "r");
	if (f == NULL)
		return false;
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	rewind(f);
	if (size > 0 && size < 2000000)
		start_json = calloc(1, size + 1);
	if (start_json != NULL &&
	    fread(start_json, 1, size, f) != (size_t) size)
		start_json[0] = 0;
	fclose(f);
	return start_json != NULL;
}

/* the next string of a JSON array of strings, unescaped into out (cut to
 * fit); NULL at the array's end, else where to go on */
static const char *start_string(const char *p, char *out, size_t cap)
{
	size_t n = 0;

	while (*p == ',' || *p == ' ')
		p++;
	if (*p != '"')
		return NULL;
	for (p++; *p != '"'; ) {
		char u[8];
		size_t l = 1;

		if (*p == '\0')
			return NULL;
		u[0] = *p++;
		if (u[0] == '\\') {
			unsigned int c;
			if (*p == '\0')
				return NULL;
			u[0] = *p++;
			if (u[0] == 'u') {
				if (sscanf(p, "%4x", &c) != 1 ||
				    strnlen(p, 4) < 4)
					return NULL;
				p += 4;
				if (c < 32 || (c >= 0xd800 && c < 0xe000))
					c = ' ';
				l = utf8_from_ucs4(c, u);
			} else if (strchr("nrtbf", u[0]) != NULL) {
				u[0] = ' ';
			}
		}
		if (n + l < cap) {
			memcpy(out + n, u, l);
			n += l;
		}
	}
	out[n] = '\0';
	return p + 1;
}

/* exported function documented in webos.h */
void webos_bookmarks_each(void (*cb)(const char *url, const char *title))
{
	const char *p, *t;
	char url[2100], title[400];

	if (!start_load() ||
	    (p = strstr(start_json, "\"bookmarks\":[")) == NULL)
		return;
	p += 13;
	/* (the titles, in the same order; lists of older versions have none) */
	t = strstr(start_json, "\"titles\":[");
	if (t != NULL)
		t += 10;
	while ((p = start_string(p, url, sizeof url)) != NULL) {
		title[0] = '\0';
		if (t != NULL)
			t = start_string(t, title, sizeof title);
		cb(url, title);
	}
}

static bool start_is_bookmark(const char *url)
{
	const char *p, *e;
	size_t n = start_key(url, strlen(url));

	if (!start_load())
		return false;
	p = strstr(start_json, "\"bookmarks\":[");
	if (p == NULL)
		return false;
	/* (addresses have no quotes or backslashes in them) */
	for (p += 13; (p = strchr(p, '"')) != NULL; p = e + 1) {
		p++;
		e = strchr(p, '"');
		if (e == NULL)
			break;
		if (start_key(p, e - p) == n && memcmp(p, url, n) == 0)
			return true;
	}
	return false;
}

/*
 * The most visited pages, by NetSurf's own visit counts (kept in the URLs
 * file), the latest visit breaking ties.
 */
#define TOP_N 15
static struct top_site {
	char *url, *title;
	unsigned int visits;
	time_t last;
} top_sites[TOP_N];
static int top_count;

static bool top_sites_cb(nsurl *url, const struct url_data *d)
{
	const char *u = nsurl_access(url);
	int i, j;

	if (d == NULL || d->visits == 0 || d->type != CONTENT_HTML ||
	    (strncmp(u, "http://", 7) != 0 && strncmp(u, "https://", 8) != 0) ||
	    strlen(u) > 1500)
		return true;
	/* redirect stubs and other untitled pages are not "sites" */
	if (d->title == NULL || d->title[0] == '\0' ||
	    strncmp(d->title, "http://", 7) == 0 ||
	    strncmp(d->title, "https://", 8) == 0)
		return true;
	/* where it ranks: more visits first, then the latest */
	for (i = 0; i < top_count; i++) {
		if (d->visits > top_sites[i].visits ||
		    (d->visits == top_sites[i].visits &&
		     d->last_visit > top_sites[i].last))
			break;
	}
	if (i >= TOP_N)
		return true;
	if (top_count == TOP_N) {
		free(top_sites[TOP_N - 1].url);
		free(top_sites[TOP_N - 1].title);
	} else {
		top_count++;
	}
	for (j = top_count - 1; j > i; j--)
		top_sites[j] = top_sites[j - 1];
	top_sites[i].url = strdup(u);
	top_sites[i].title = strdup(d->title != NULL ? d->title : "");
	top_sites[i].visits = d->visits;
	top_sites[i].last = d->last_visit;
	return true;
}

#define FAVICON_DIR "/media/internal/.netsurf/favicons"

/* the site's icon, as webos_save_favicon() keeps it: host.width.ext */
static bool start_icon(DIR *d, const char *host, size_t n, char *file,
		size_t size, int *width)
{
	struct dirent *e;

	if (d == NULL)
		return false;
	rewinddir(d);
	while ((e = readdir(d)) != NULL) {
		const char *r = e->d_name + n;
		if (strncmp(e->d_name, host, n) != 0 || r[0] != '.' ||
		    r[1] < '0' || r[1] > '9' ||
		    strspn(r + 1, "0123456789") + 1 !=
		    (size_t) (strrchr(r, '.') - r) ||
		    strlen(e->d_name) >= size)
			continue;
		strcpy(file, e->d_name);
		*width = atoi(r + 1);
		return true;
	}
	return false;
}

/** Tell the card which file has the icon of each of the hosts (separated by
 * spaces), as {"host":"file",...}: for its list of bookmarks */
static void webos_site_icons(const char *hosts)
{
	size_t size = 3, len = 1, n;
	const char *p, *p1;
	char *json = malloc(size), icon[300], *more;
	DIR *d = opendir(FAVICON_DIR);
	int w;

	if (json == NULL || d == NULL)
		goto out;
	strcpy(json, "{");
	for (p = hosts; *p != 0; p += n + (p[n] == ' ')) {
		n = strcspn(p, " ");
		/* (host names only, so nothing needs escaping) */
		if (n == 0 || n > 250 || strspn(p, "abcdefghijklmnopqrstuvwxyz"
				"0123456789.-") < n ||
		    !start_icon(d, p, n, icon, sizeof icon, &w))
			continue;
		p1 = strrchr(icon, '.');
		if (strcmp(p1, ".svg") == 0 || strcmp(p1, ".webp") == 0) {
			/* the card cannot show these: see icon_png() */
			char path[400];
			snprintf(icon, sizeof icon, "%.*s.p.png", (int) n, p);
			snprintf(path, sizeof path, FAVICON_DIR "/%s", icon);
			if (access(path, R_OK) != 0)
				continue;
		}
		size += n + strlen(icon) + 8;
		more = realloc(json, size);
		if (more == NULL)
			goto out;
		json = more;
		len += sprintf(json + len, "%s\"%.*s\":\"%s\"",
				len > 1 ? "," : "", (int) n, p, icon);
	}
	strcpy(json + len, "}");
	webos_js_call("siteIcons", json);
out:
	if (d != NULL)
		closedir(d);
	free(json);
}

static void start_text(FILE *f, const char *s, size_t n)
{
	for (; n > 0 && *s != 0; s++, n--) {
		if (*s == '<')
			fputs("&lt;", f);
		else if (*s == '&')
			fputs("&amp;", f);
		else if (*s == '"')
			fputs("&quot;", f);
		else
			fputc(*s, f);
	}
}

static const char start_css[] =
	"<!DOCTYPE html><html><head><meta charset=utf-8><title>Home</title><style>"
	"html,body{margin:0;padding:0;background:#141416}"
	"body{font-family:sans-serif;color:#eee}"
	"h1{font-size:22px;font-weight:normal;color:#cfcfd4;margin:0;padding:22px 0 10px 0}"
	".grid{margin:6px 0 30px 0;display:flex;flex-wrap:wrap}"
	"a{display:block;position:relative;height:160px;background:#232327;"
	"border-radius:14px;text-decoration:none;color:#eee;overflow:hidden;text-align:center}"
	".b{width:54px;padding-left:2px;height:51px;line-height:51px;padding-bottom:5px;"
	"border-radius:28px;font-size:26px;font-weight:bold;color:#fff;margin:16px auto 9px auto}"
	".i{width:56px;height:56px;margin:16px auto 9px auto;background:#f2f2f4;border-radius:13px}"
	".i img{margin-top:8px;width:40px;height:40px}"
	".i img.s{margin-top:12px;width:32px;height:32px}"
	".t{font-size:15px;line-height:19px;height:38px;overflow:hidden;word-wrap:break-word;padding:0 10px}"
	".h{font-size:12px;color:#8b8b93;padding:3px 10px 0 10px;white-space:nowrap;"
	"overflow:hidden;text-overflow:ellipsis}"
	".r{position:absolute;top:0;right:14px;width:14px;height:21px;background:url("
	"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAA4AAAAVCAYAAAB2Wd"
	"+JAAABa0lEQVR42u2UPUtCYRTHz/+5V6qppmgz3Fz8FPe6uASFUHsfQRoqEPoC4h"
	"DhhwgEF72Kgq5CFJiD6L2G4FZjeu/z/BtKsaHXLeg3HvidFzjngOQWyRsR2ZSvoY"
	"ggDMM9KZfLO7PZ7Jk/oFarHdnz+RxRFJlYLLbM+GE5kgAQhqGyRUTwirzFP+0VgA"
	"Cgkl/yL/4NkSSNMfyRuFgtpRRI8luiMcYAQL/ff6jX67cAYIwxn4rGGKOUUr7vTz"
	"OZTMF13YtGo3GnlFJa63eyvdqeZVnK9/2p67rF4XB4SVIDgOd5Z47jpKIo0rZtW0"
	"tRa60BYDQaTdPpdHEwGBRIzrPZLEheA6DneeeO46SWM5dKpW2SDIJgmkgkTkRkg6"
	"Ra3GU+n1ckLRE5qFarNyRZqVQOpdvt7vZ6vSCZTJ6KyPqqtGBF3u90Or12u31sic"
	"haLpd7Go/HVyRnAPj2CZa0Wi0CQLPZvI/H44+TyaT/AkhF/k71XyEBAAAAAElFTk"
	"SuQmCC"
	") no-repeat}"
	".empty{text-align:center;color:#8b8b93;font-size:16px;padding-top:60px}";

/* exported interface documented in webos.h */
char *webos_start_page(size_t *len)
{
	/* badge colours: a few to tell the sites apart */
	static const char *const cols[] = { "e60012", "1fae1f", "2f7fd8",
		"d9720b", "8e44c9", "c2185b", "00897b" };
	const int gap = 16;
	int width = webos_gui_page_width(), tw, left, i;
	char *out = NULL;
	FILE *f = open_memstream(&out, len);
	DIR *d;

	if (f == NULL)
		return NULL;
	top_count = 0;
	urldb_iterate_entries(top_sites_cb);
	/* five whole-pixel columns, centred (percentages round unevenly) */
	tw = (width - 56 - 4 * gap) / 5;
	left = (width - (5 * tw + 4 * gap)) / 2;
	fputs(start_css, f);
	fprintf(f, "a{width:%dpx;margin:0 %dpx %dpx 0}a.e{margin-right:0}"
		".grid{width:%dpx;margin-left:%dpx}h1{padding-left:%dpx}"
		"</style></head><body><h1>Home</h1>", tw, gap, gap,
		5 * tw + 4 * gap, left, left);
	if (top_count == 0)
		fputs("<div class=empty>Sites you visit show up here.</div>", f);
	else
		fputs("<div class=grid>", f);
	d = opendir(FAVICON_DIR);
	for (i = 0; i < top_count; i++) {
		struct top_site *s = &top_sites[i];
		const char *h = strstr(s->url, "://") + 3, *t = s->title;
		char icon[300];
		size_t n, k;
		int w;

		if (strncmp(h, "www.", 4) == 0)
			h += 4;
		n = strcspn(h, "/:?#");
		fprintf(f, "<a%s href=\"", i % 5 == 4 ? " class=e" : "");
		start_text(f, s->url, (size_t) -1);
		if (start_icon(d, h, n, icon, sizeof icon, &w)) {
			/* the site's own icon; small ones at twice their size */
			fprintf(f, "\"><div class=i><img%s alt=\"\" src=\"file://"
				FAVICON_DIR "/%s\"></div>",
				w > 0 && w < 32 ? " class=s" : "", icon);
		} else {
			int hash = 0, c = '?';
			for (k = 0; k < n; k++)
				hash = (int) ((unsigned) hash * 31 +
						(unsigned char) h[k]);
			for (k = n; k-- > 0; )
				if (isalnum((unsigned char) h[k]))
					c = toupper((unsigned char) h[k]);
			fprintf(f, "\"><div class=b style=\"background:#%s\">%c</div>",
				cols[(hash < 0 ? 0u - (unsigned) hash :
					(unsigned) hash) % 7], c);
		}
		fputs("<div class=t>", f);
		k = strspn(t, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ");
		if (t[0] == 0 || (k > 0 && strncmp(t + k, "://", 3) == 0))
			start_text(f, h, n);
		else
			start_text(f, t, (size_t) -1);
		fputs("</div><div class=h>", f);
		start_text(f, h, n);
		fprintf(f, "</div>%s</a>", start_is_bookmark(s->url) ?
			"<div class=r></div>" : "");
		free(s->url);
		free(s->title);
	}
	top_count = 0;
	if (d != NULL)
		closedir(d);
	fputs("</div></body></html>", f);
	if (fclose(f) != 0) {
		free(out);
		return NULL;
	}
	return out;
}

/* ---- file inputs: the card shows webOS's file picker and sends back the
 * paths the user picked.  The element is held meanwhile; its page may be
 * gone by then, and then nothing happens. */
#include <dom/dom.h>
#include "html/html.h"
static struct dom_node *pick_node;
static int pick_id;

static bool pick_attr(struct dom_node *n, const char *name, char *out,
		size_t size)
{
	dom_string *k = NULL, *v = NULL;
	bool has;

	out[0] = 0;
	if (dom_string_create((const uint8_t *) name, strlen(name), &k) !=
			DOM_NO_ERR)
		return false;
	if (dom_element_get_attribute((dom_element *) n, k, &v) != DOM_NO_ERR)
		v = NULL;
	dom_string_unref(k);
	has = v != NULL;
	if (has) {
		snprintf(out, size, "%.*s", (int) dom_string_byte_length(v),
				dom_string_data(v));
		dom_string_unref(v);
	}
	return has;
}

/* exported interface documented in webos.h */
void webos_pick_files(struct dom_node *input)
{
	char accept[400], x[8], esc[1000], json[1100];
	bool many;

	if (input == NULL || !js_bridge || pick_attr(input, "disabled", x,
			sizeof x))
		return;
	many = pick_attr(input, "multiple", x, sizeof x);
	pick_attr(input, "accept", accept, sizeof accept);
	if (pick_node != NULL)
		dom_node_unref(pick_node);
	pick_node = dom_node_ref(input);
	pick_id++;
	dlg_json_str(esc, sizeof esc, accept, 300);
	snprintf(json, sizeof json, "{\"id\":%d,\"many\":%s,\"accept\":%s}",
			pick_id, many ? "true" : "false", esc);
	webos_js_call("pickFile", json);
}

/* the user picked: paths, one to a line */
static void webos_files_chosen(int id, const char *paths)
{
	struct dom_node *n = pick_node;

	if (n == NULL || id != pick_id)
		return;
	pick_node = NULL;
	if (html_file_input_alive(n)) {
		if (paths[0] != 0)
			html_file_input_set(n, paths, true);
		else
			html_file_input_cancelled(n);
	}
	dom_node_unref(n);
}

/* a folder's files for the card's picker, as JSON in pieces (dirChunk...
 * dirDone): only of the USB drive, and nothing hidden */
#define PICK_ROOT "/media/internal"
static void webos_list_dir(const char *dir)
{
	char real[PATH_MAX], root[PATH_MAX], path[PATH_MAX], tmp[64], chunk[4097];
	char *buf = NULL;
	size_t len = 0, cap = 0, i, n;
	struct dirent *e;
	int count = 0;
	DIR *d = NULL;

	if (realpath(PICK_ROOT, root) != NULL && realpath(dir, real) != NULL) {
		n = strlen(root);
		if (strncmp(real, root, n) == 0 &&
		    (real[n] == 0 || real[n] == '/'))
			d = opendir(real);
	}
	json_raw(&buf, &len, &cap, "{\"dir\":");
	json_str(&buf, &len, &cap, dir);
	json_raw(&buf, &len, &cap, ",\"items\":[");
	while (d != NULL && count < 5000 && (e = readdir(d)) != NULL) {
		struct stat st;
		bool isdir;

		if (e->d_name[0] == '.')
			continue;
		snprintf(path, sizeof path, "%s/%s", real, e->d_name);
		/* (a link could lead out of the drive) */
		if (lstat(path, &st) != 0 ||
		    !(S_ISDIR(st.st_mode) || S_ISREG(st.st_mode)))
			continue;
		isdir = S_ISDIR(st.st_mode);
		json_raw(&buf, &len, &cap, count++ ? ",{\"n\":" : "{\"n\":");
		json_str(&buf, &len, &cap, e->d_name);
		snprintf(tmp, sizeof tmp, ",\"d\":%d,\"s\":%lld}", isdir,
			 isdir ? 0LL : (long long) st.st_size);
		json_raw(&buf, &len, &cap, tmp);
	}
	if (d != NULL)
		closedir(d);
	json_raw(&buf, &len, &cap, "]}");
	for (i = 0; buf != NULL && i < len; i += n) {
		n = len - i > 4096 ? 4096 : len - i;
		/* never split a UTF-8 sequence between two calls */
		while (n > 1 && i + n < len &&
		       ((unsigned char) buf[i + n] & 0xC0) == 0x80)
			n--;
		memcpy(chunk, buf + i, n);
		chunk[n] = 0;
		webos_js_call("dirChunk", chunk);
	}
	free(buf);
	webos_js_call("dirDone", "");
}

static void webos_run_command(char **a)
{
	if (strcmp(a[0], "loginFill") == 0) {
		/* origin NEWLINE user, password: never logged, not kept */
		char *user = strchr(a[1], '\n');
		if (user != NULL) {
			*user++ = 0;
			webos_gui_login_fill(a[1], user, a[2]);
		}
		wipe(a[2]);
		return;
	}
	NSLOG(netsurf, INFO, "js command %s(%s, %s)", a[0], a[1], a[2]);
	if (strcmp(a[0], "navigate") == 0) {
		webos_gui_user_active();
		webos_gui_navigate(a[1]);
	} else if (strcmp(a[0], "search") == 0) {
		webos_gui_search(a[1]);
	} else if (strcmp(a[0], "setPref") == 0) {
		webos_set_pref(a[1], a[2]);
	} else if (strcmp(a[0], "clear") == 0) {
		webos_clear(a[1]);
	} else if (strcmp(a[0], "startBookmarks") == 0) {
		webos_start_bookmarks(a[1], a[2]);
	} else if (strcmp(a[0], "homeRemove") == 0) {
		/* off the Home page: the page's visits start again from 0 */
		nsurl *u;
		if (nsurl_create(a[1], &u) == NSERROR_OK) {
			urldb_reset_url_visit_data(u);
			nsurl_unref(u);
		}
		webos_gui_reload_start();
	} else if (strcmp(a[0], "key") == 0) {
		/* a hardware keyboard key the card caught (SDL keysym, char) */
		inject_key(atoi(a[1]), atoi(a[2]));
	} else if (strcmp(a[0], "pasteLook") == 0) {
		webos_gui_paste_look();
	} else if (strcmp(a[0], "paste") == 0) {
		webos_gui_paste(a[1]);
	} else if (strcmp(a[0], "editMenu") == 0) {
		webos_gui_edit_menu(a[1]);
	} else if (strcmp(a[0], "saveImage") == 0) {
		webos_gui_save_image(a[1], a[2]);
	} else if (strcmp(a[0], "reader") == 0) {
		webos_gui_reader();
	} else if (strcmp(a[0], "listDir") == 0) {
		webos_list_dir(a[1]);
	} else if (strcmp(a[0], "filesChosen") == 0) {
		webos_files_chosen(atoi(a[1]), a[2]);
	} else if (strcmp(a[0], "find") == 0) {
		webos_gui_find(a[1], a[2]);
	} else if (strcmp(a[0], "report") == 0) {
		webos_gui_report();
	} else if (strcmp(a[0], "siteJs") == 0) {
		webos_gui_toggle_site_js();
	} else if (strcmp(a[0], "siteMobile") == 0) {
		webos_gui_toggle_site_mobile();
	} else if (strcmp(a[0], "siteAds") == 0) {
		webos_gui_toggle_site_ads();
	} else if (strcmp(a[0], "cancelDownload") == 0) {
		webos_download_cancel(atoi(a[1]));
	} else if (strcmp(a[0], "spelled") == 0) {
		extern void html_webos_assist_reply(unsigned int, const char *);
		html_webos_assist_reply(strtoul(a[1], NULL, 10), a[2]);
	} else if (strcmp(a[0], "textAssist") == 0) {
		extern void html_webos_assist_prefs(bool caps, bool spell);
		html_webos_assist_prefs(a[1][0] == '1', a[2][0] == '1');
	} else if (strcmp(a[0], "shot") == 0) {
		extern fbtk_widget_t *fbtk;
		webos_shot_take(fbtk_get_nsfb(fbtk));
	} else if (strcmp(a[0], "siteIcons") == 0) {
		webos_site_icons(a[1]);
	} else if (strcmp(a[0], "keyboard") == 0) {
		webos_keyboard_state(strcmp(a[1], "shown") == 0);
	} else if (strcmp(a[0], "cardHidden") == 0) {
		framebuffer_schedule(a[1][0] == '1' ? 3000 : -1,
				     webos_bg_trim, NULL);
		if (a[1][0] != '1') {
			webos_video_back(false);
			webos_prefs_again();
			webos_gui_site_refresh();
		}
	} else if (strcmp(a[0], "audioState") == 0) {
		webos_audio_told(a[1]);
	} else if (strcmp(a[0], "videoFailed") == 0) {
		webos_video_back(true);
	}
}

/* the page's script is stopped when the user leaves the page meanwhile
 * (dukky_check_timeout): a new address waiting in the command queue, or
 * a tap on back/forward/stop/reload waiting in SDL's event queue */
static bool webos_user_abort(void)
{
	struct webos_jscmd *c;
	SDL_Event ev[16];
	bool nav = false;
	int i, n;

	pthread_mutex_lock(&jsq_lock);
	for (c = jsq_head; c != NULL && !nav; c = c->next)
		nav = strcmp(c->arg[0], "navigate") == 0;
	pthread_mutex_unlock(&jsq_lock);
	if (nav)
		return true;
	/* debug injection (tests) stands in for both: peek, don't consume */
	if (inject_enabled) {
		FILE *f = fopen(INJECT_FILE, "r");
		if (f != NULL) {
			char line[1024];
			int x, y;
			while (!nav && fgets(line, sizeof line, f) != NULL)
				nav = strncmp(line, "js navigate ", 12) == 0 ||
				      (sscanf(line, "tap %d %d", &x, &y) == 2 &&
				       webos_gui_toolbar_nav_hit(x, y));
			fclose(f);
			if (nav)
				return true;
		}
	}
	/* Enter in the address bar */
	if (webos_gui_url_focused()) {
		n = SDL_PeepEvents(ev, 16, SDL_PEEKEVENT,
				   SDL_EVENTMASK(SDL_KEYDOWN));
		for (i = 0; i < n; i++)
			if (ev[i].key.keysym.sym == SDLK_RETURN ||
			    ev[i].key.keysym.sym == SDLK_KP_ENTER)
				return true;
	}
	n = SDL_PeepEvents(ev, 16, SDL_PEEKEVENT,
			   SDL_EVENTMASK(SDL_MOUSEBUTTONDOWN));
	for (i = 0; i < n; i++)
		if (ev[i].button.button == SDL_BUTTON_LEFT &&
		    webos_gui_toolbar_nav_hit(ev[i].button.x, ev[i].button.y))
			return true;
	return false;
}

/* exported interface documented in webos.h */
void webos_js_poll(void)
{
	struct webos_jscmd *list, *c;

	if (jsq_head == NULL)
		return;
	pthread_mutex_lock(&jsq_lock);
	list = jsq_head;
	jsq_head = jsq_tail = NULL;
	pthread_mutex_unlock(&jsq_lock);
	while (list != NULL) {
		c = list;
		list = c->next;
		webos_run_command(c->arg);
		free(c->arg[0]); free(c->arg[1]); free(c->arg[2]);
		free(c);
	}
}

/* exported interface documented in webos.h */
void webos_user_options(void)
{
	/* user preferences, written by the preferences view */
	nsoption_read(WEBOS_USER_DIR "/Choices", NULL);
	(void) site_file_changed(WEBOS_USER_DIR "/Choices", &prefs_file);
	css_set_prefer_dark(nsoption_bool(prefer_dark_mode));
	if (access(WEBOS_USER_DIR "/cache.clear", F_OK) == 0) {
		rm_tree(WEBOS_USER_DIR "/cache");
		mkdir_p(WEBOS_USER_DIR "/cache");
		unlink(WEBOS_USER_DIR "/cache.clear");
	}
}

/* the system is writing a screenshot (on webos_shot.c's thread) */
static void shot_begun(void)
{
	jsq_push("shot", "", "");
}

/* exported interface documented in webos.h */
void webos_debug_init(void)
{
	webos_shot_init(shot_begun);
	framebuffer_schedule(10000, webos_mem_watch, NULL);
	/* (the Home page's lists up to 0.4.0) */
	unlink(WEBOS_USER_DIR "/topsites.js");
	unlink(WEBOS_USER_DIR "/favicons.js");

	if (access(WEBOS_USER_DIR "/cprof-start", F_OK) == 0) {
		signal(SIGUSR2, cprof_usr2);
		cprof_start();
	}
	if (access(WEBOS_USER_DIR "/debug-inject", F_OK) == 0) {
		fprintf(stderr, "debug input injection enabled\n");
		unlink(INJECT_FILE);
		inject_enabled = true;
		schedule_ui_callback(inject_poll);
		framebuffer_schedule(500, inject_poll, NULL);
	}
}

#endif


/*
 * Favicons for the Home page: each site's icon is kept as
 * FAVICON_DIR/<host>.<width>.<ext> (host lower case, without "www.").
 */
#include <strings.h>
#include "content/hlcache.h"
#define FAVICON_MAX (64 * 1024)

#include <png.h>
#include "netsurf/plotters.h"
#include "netsurf/content.h"
#include "framebuffer/framebuffer.h"
#define ICON_PNG 64	/* pixels each way */

/* An icon of a kind the card's own WebKit cannot show, drawn on white as a
 * PNG for its list of bookmarks. */
static void icon_png(struct hlcache_handle *icon, const char *path)
{
	struct redraw_context ctx = {
		.interactive = false,
		.background_images = true,
		.plot = &fb_plotters
	};
	png_structp png = NULL;
	png_infop info = NULL;
	nsfb_t *bm = nsfb_new(NSFB_SURFACE_RAM), *current;
	uint8_t *px;
	int len, y;
	FILE *f = NULL;
	bool ok = false;

	if (bm == NULL)
		return;
	nsfb_set_geometry(bm, ICON_PNG, ICON_PNG, NSFB_FMT_XBGR8888);
	if (nsfb_init(bm) == -1 || nsfb_get_buffer(bm, &px, &len) != 0)
		goto out;
	for (y = 0; y < ICON_PNG; y++)
		memset(px + y * len, 0xFF, ICON_PNG * 4);
	current = framebuffer_set_surface(bm);
	ok = content_scaled_redraw(icon, ICON_PNG, ICON_PNG, &ctx);
	framebuffer_set_surface(current);
	if (!ok)
		goto out;
	ok = false;
	f = fopen(path, "wb");
	png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
	if (png != NULL)
		info = png_create_info_struct(png);
	if (f == NULL || info == NULL || setjmp(png_jmpbuf(png)))
		goto out;
	png_init_io(png, f);
	png_set_IHDR(png, info, ICON_PNG, ICON_PNG, 8, PNG_COLOR_TYPE_RGB,
			PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT,
			PNG_FILTER_TYPE_DEFAULT);
	png_write_info(png, info);
	png_set_filler(png, 0, PNG_FILLER_AFTER);
	for (y = 0; y < ICON_PNG; y++)
		png_write_row(png, px + y * len);
	png_write_end(png, info);
	ok = true;
out:
	if (png != NULL)
		png_destroy_write_struct(&png, info != NULL ? &info : NULL);
	if (f != NULL && fclose(f) != 0)
		ok = false;
	if (f != NULL && !ok)
		unlink(path);
	nsfb_free(bm);
}

/* exported interface documented in webos.h */
void webos_save_favicon(const char *page, struct hlcache_handle *icon)
{
	char host[256], path[400], old[400], shown[400];
	const char *h, *m, *ext;
	const uint8_t *data;
	size_t size = 0, n = 0;
	lwc_string *mime;
	struct stat st;
	DIR *d;
	struct dirent *e;
	FILE *f;
	bool ok;

	if (webos_private || page == NULL || icon == NULL ||
	    (strncmp(page, "http://", 7) != 0 &&
	     strncmp(page, "https://", 8) != 0))
		return;
	/* NetSurf's own stand-in, when the site has none */
	if (strncmp(nsurl_access(hlcache_handle_get_url(icon)),
		    "resource:", 9) == 0)
		return;
	data = content_get_source_data(icon, &size);
	if (data == NULL || size == 0 || size > FAVICON_MAX)
		return;
	h = strstr(page, "://") + 3;
	if (strncasecmp(h, "www.", 4) == 0)
		h += 4;
	for (; h[n] != 0 && h[n] != '/' && h[n] != ':' && h[n] != '?' &&
		     h[n] != '#' && n < sizeof host - 1; n++) {
		char c = h[n];
		if (c >= 'A' && c <= 'Z')
			c += 'a' - 'A';
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
		      c == '.' || c == '-'))
			return;
		host[n] = c;
	}
	host[n] = 0;
	if (n == 0)
		return;

	mime = content_get_mime_type(icon);
	m = mime != NULL ? lwc_string_data(mime) : "";
	ext = strstr(m, "png") ? "png" : strstr(m, "gif") ? "gif" :
	      strstr(m, "jpeg") ? "jpg" : strstr(m, "svg") ? "svg" :
	      strstr(m, "webp") ? "webp" : strstr(m, "bmp") ? "bmp" :
	      strstr(m, "icon") ? "ico" : NULL;
	if (mime != NULL)
		lwc_string_unref(mime);
	if (ext == NULL)
		return;
	snprintf(path, sizeof path, FAVICON_DIR "/%s.%d.%s", host,
		 content_get_width(icon), ext);
	snprintf(shown, sizeof shown, FAVICON_DIR "/%s.p.png", host);
	/* the same icon as last time: nothing to do */
	if (stat(path, &st) == 0 && (size_t)st.st_size == size) {
		if ((strcmp(ext, "svg") == 0 || strcmp(ext, "webp") == 0) &&
		    access(shown, F_OK) != 0)
			icon_png(icon, shown);
		return;
	}

	mkdir(FAVICON_DIR, 0755);
	/* this host's older icon goes */
	d = opendir(FAVICON_DIR);
	if (d != NULL) {
		while ((e = readdir(d)) != NULL) {
			char *dot = strchr(e->d_name, '.');
			if (strncmp(e->d_name, host, n) == 0 &&
			    e->d_name[n] == '.' && dot != NULL &&
			    e->d_name[n + 1] >= '0' && e->d_name[n + 1] <= '9') {
				snprintf(old, sizeof old, FAVICON_DIR "/%s",
					 e->d_name);
				unlink(old);
			}
		}
		closedir(d);
	}
	unlink(shown);
	f = fopen(path, "wb");
	if (f == NULL)
		return;
	ok = fwrite(data, 1, size, f) == size;
	if (fclose(f) != 0 || !ok) {
		unlink(path);
		return;
	}
	if (strcmp(ext, "svg") == 0 || strcmp(ext, "webp") == 0)
		icon_png(icon, shown);
}


/* SDL's modifiers as fbtk_modifier_type bits */
static int key_mods(int m)
{
	return ((m & KMOD_LSHIFT) ? 1 : 0) | ((m & KMOD_RSHIFT) ? 2 : 0) |
		((m & KMOD_LCTRL) ? 4 : 0) | ((m & KMOD_RCTRL) ? 8 : 0);
}

/* exported interface documented in webos.h */
int webos_key_mods(void)
{
	extern SDL_keysym nsfb_webos_key;
	return key_mods(nsfb_webos_key.mod);
}

/* the character a key types: the one the keyboard says, which fbtk's own
 * tables (a UK keyboard, without '%', '^', '{'...) do not always match */
static int key_char(const SDL_keysym *k, int code)
{
	static const char shifted[] =
		"1!2@3#4$5%6^7&8*9(0)-_=+[{]}\\|;:'\",<.>/?`~";
	int m = key_mods(k->mod), u = k->unicode;

	if ((m & (FBTK_MOD_LCTRL | FBTK_MOD_RCTRL)) ||
	    !((u >= 32 && u < 127) || (u >= 160 && u < 0xD800)))
		return fbtk_keycode_to_ucs4(code, m);

	if (m != 0 && u == (int)k->sym) {
		/* the character without Shift was given */
		const char *p;
		if (u >= 'a' && u <= 'z')
			return u - 'a' + 'A';
		for (p = shifted; *p != 0; p += 2)
			if (*p == u)
				return p[1];
	}
	return u;
}

/* exported interface documented in webos.h */
int webos_key_char(int code)
{
	extern SDL_keysym nsfb_webos_key;
	return key_char(&nsfb_webos_key, code);
}

/* exported interface documented in webos.h */
int webos_waiting_keys(char *buf, int max)
{
	extern int nsfb_webos_peek_keys(int *code, SDL_keysym *key, int max);
	SDL_keysym key[64];
	int code[64], i, n, len = 0;

	n = nsfb_webos_peek_keys(code, key, 64);
	for (i = 0; i < n && len < max; i++) {
		int c, m = key_mods(key[i].mod);

		if (code[i] == NSFB_KEY_LSHIFT || code[i] == NSFB_KEY_RSHIFT)
			continue;
		c = key_char(&key[i], code[i]);
		/* anything else (Enter, an arrow, Ctrl) ends the text */
		if ((m & (FBTK_MOD_LCTRL | FBTK_MOD_RCTRL)) ||
		    !(c == 8 || (c >= 32 && c < 127)))
			break;
		buf[len++] = c;
	}
	return len;
}
