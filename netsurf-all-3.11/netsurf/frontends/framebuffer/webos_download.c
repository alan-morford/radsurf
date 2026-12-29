/*
 * Downloads for the webOS frontend.
 *
 * A download is streamed straight to a ".part" file in the device's
 * downloads folder (it is never held in memory), renamed when complete,
 * and reported to the Enyo side, which shows system banners.
 */

#ifdef __webos__

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/stat.h>

#include "utils/log.h"
#include "utils/nsurl.h"
#include <nsutils/time.h>
#include "netsurf/download.h"
#include "desktop/download.h"

#include "framebuffer/webos.h"

#define DOWNLOAD_DIR "/media/internal/downloads"

struct gui_download_window {
	download_context *ctx;
	FILE *fp;
	char *path;		/* final name */
	char *part;		/* name while downloading */
	const char *name;	/* leaf of path */
	bool write_failed;	/* disk full etc.: fail at the end */
	unsigned long long got;
	unsigned long long total;
	int id;			/* for the app's downloads list */
	uint64_t last_note;	/* ms of the last progress report */
	struct gui_download_window *next;
};

static struct gui_download_window *downloads;
static int next_id = 1;

static void download_unlink(struct gui_download_window *dw)
{
	struct gui_download_window **p;
	for (p = &downloads; *p != NULL; p = &(*p)->next) {
		if (*p == dw) {
			*p = dw->next;
			return;
		}
	}
}

/* tell the Enyo side: {"state":..,"name":..,"got":..,"total":..} */
static void download_notify(struct gui_download_window *dw,
		const char *state, const char *msg)
{
	char json[1024];
	char esc[512];
	char uesc[400];
	const char *u = nsurl_access(download_context_get_url(dw->ctx));
	const char *s = msg != NULL ? msg : dw->name;
	size_t i, n = 0;

	for (i = 0; s[i] != '\0' && n < sizeof esc - 7; i++) {
		unsigned char c = s[i];
		if (c == '"' || c == '\\') {
			esc[n++] = '\\';
			esc[n++] = c;
		} else if (c < 0x20) {
			n += snprintf(esc + n, 7, "\\u%04x", c);
		} else {
			esc[n++] = c;
		}
	}
	esc[n] = '\0';
	/* the source url, for "Download" again: urls need no escaping
	 * but a stray quote or backslash */
	for (i = 0, n = 0; u != NULL && u[i] != '\0' && n < sizeof uesc - 1; i++)
		if (u[i] != '"' && u[i] != '\\' && (unsigned char) u[i] >= 0x20)
			uesc[n++] = u[i];
	uesc[n] = '\0';
	/* (there is no getting what a page made again) */
	if (strncmp(uesc, "blob:", 5) == 0)
		uesc[0] = '\0';
	snprintf(json, sizeof json,
		 "{\"id\":%d,\"state\":\"%s\",\"name\":\"%s\","
		 "\"path\":\"%s/%s\",\"url\":\"%s\",\"got\":%llu,\"total\":%llu}",
		 dw->id, state, esc, DOWNLOAD_DIR, msg != NULL ? "" : esc,
		 n < sizeof uesc - 1 ? uesc : "", dw->got, dw->total);
	webos_js_call("download", json);
}

/* a safe leaf name: no path separators, no leading dots */
static char *download_leaf(download_context *ctx)
{
	const char *f = download_context_get_filename(ctx);
	char *leaf;
	size_t i;

	if (f == NULL || *f == '\0')
		f = "download";
	while (*f == '.')
		f++;
	if (*f == '\0')
		f = "download";
	leaf = strdup(f);
	if (leaf == NULL)
		return NULL;
	for (i = 0; leaf[i] != '\0'; i++)
		if (leaf[i] == '/' || leaf[i] == '\\' ||
		    (unsigned char) leaf[i] < 0x20)
			leaf[i] = '_';
	if (i > 200)
		leaf[200] = '\0';
	return leaf;
}

/* DOWNLOAD_DIR/leaf, or leaf-1.ext etc. if that is taken */
static char *download_path(const char *leaf)
{
	const char *dot = strrchr(leaf, '.');
	size_t stem = dot != NULL && dot != leaf ? (size_t) (dot - leaf) :
			strlen(leaf);
	const char *ext = leaf + stem;
	size_t len = sizeof DOWNLOAD_DIR + strlen(leaf) + 24;
	char *path = malloc(len);
	struct stat st;
	int k;

	if (path == NULL)
		return NULL;
	for (k = 0; k < 1000; k++) {
		if (k == 0)
			snprintf(path, len, "%s/%s", DOWNLOAD_DIR, leaf);
		else
			snprintf(path, len, "%s/%.*s-%d%s", DOWNLOAD_DIR,
				 (int) stem, leaf, k, ext);
		if (stat(path, &st) != 0 && errno == ENOENT) {
			/* nor a download of that name in progress */
			char part[1024];
			snprintf(part, sizeof part, "%s.part", path);
			if (stat(part, &st) != 0 && errno == ENOENT)
				return path;
		}
	}
	free(path);
	return NULL;
}

static void download_free(struct gui_download_window *dw)
{
	download_unlink(dw);
	if (dw->fp != NULL)
		fclose(dw->fp);
	free(dw->path);
	free(dw->part);
	free(dw);
}

static struct gui_download_window *
webos_download_create(download_context *ctx, struct gui_window *parent)
{
	struct gui_download_window *dw;
	char *leaf;

	(void) parent;

	dw = calloc(1, sizeof *dw);
	if (dw == NULL)
		return NULL;
	dw->ctx = ctx;
	dw->id = next_id++;
	dw->total = download_context_get_total_length(ctx);

	mkdir(DOWNLOAD_DIR, 0777);
	leaf = download_leaf(ctx);
	dw->path = leaf != NULL ? download_path(leaf) : NULL;
	free(leaf);
	if (dw->path != NULL) {
		dw->part = malloc(strlen(dw->path) + 6);
		if (dw->part != NULL) {
			sprintf(dw->part, "%s.part", dw->path);
			dw->fp = fopen(dw->part, "wb");
		}
	}
	if (dw->fp == NULL) {
		NSLOG(netsurf, ERROR, "download: cannot create %s",
		      dw->part != NULL ? dw->part : "file");
		dw->name = "download";
		download_notify(dw, "failed", "Could not save the download");
		download_free(dw);
		return NULL;
	}
	dw->name = strrchr(dw->path, '/') + 1;

	fprintf(stderr, "DOWNLOAD start %s (%llu bytes) from %.300s\n", dw->path,
		dw->total, nsurl_access(download_context_get_url(ctx)));
	download_notify(dw, "start", NULL);
	nsu_getmonotonic_ms(&dw->last_note);
	dw->next = downloads;
	downloads = dw;
	return dw;
}

static nserror webos_download_data(struct gui_download_window *dw,
		const char *data, unsigned int size)
{
	if (!dw->write_failed && fwrite(data, 1, size, dw->fp) != size) {
		NSLOG(netsurf, ERROR, "download: write to %s failed", dw->part);
		dw->write_failed = true;
	}
	dw->got += size;
	{
		uint64_t now;
		nsu_getmonotonic_ms(&now);
		if (now - dw->last_note >= 500) {
			dw->last_note = now;
			download_notify(dw, "progress", NULL);
		}
	}
	return NSERROR_OK;
}

static void webos_download_error(struct gui_download_window *dw,
		const char *error_msg)
{
	fprintf(stderr, "DOWNLOAD failed %s after %llu bytes: %s\n",
		dw->path, dw->got, error_msg != NULL ? error_msg : "?");
	fclose(dw->fp);
	dw->fp = NULL;
	unlink(dw->part);
	download_notify(dw, "failed", NULL);
	/* the core sends nothing after an error */
	download_context_destroy(dw->ctx);
	download_free(dw);
}

static void webos_download_done(struct gui_download_window *dw)
{
	bool ok = dw->fp != NULL;

	if (ok) {
		ok = fclose(dw->fp) == 0 && !dw->write_failed;
		dw->fp = NULL;
		if (ok && dw->total != 0 && dw->got != dw->total)
			ok = false;	/* cut short */
		if (ok)
			ok = rename(dw->part, dw->path) == 0;
		if (!ok) {
			unlink(dw->part);
			download_notify(dw, "failed", NULL);
		}
		fprintf(stderr, "DOWNLOAD %s %s (%llu of %llu bytes)\n",
			ok ? "done" : "failed", dw->path, dw->got, dw->total);
		if (ok)
			download_notify(dw, "done", NULL);
	}
	download_context_destroy(dw->ctx);
	download_free(dw);
}

static struct gui_download_table download_table = {
	.create = webos_download_create,
	.data = webos_download_data,
	.error = webos_download_error,
	.done = webos_download_done,
};

struct gui_download_table *webos_download_table = &download_table;

/* exported interface documented in webos.h */
void webos_download_cancel(int id)
{
	struct gui_download_window *dw;

	for (dw = downloads; dw != NULL; dw = dw->next) {
		if (dw->id == id) {
			fprintf(stderr, "DOWNLOAD cancelled %s\n", dw->path);
			download_context_abort(dw->ctx);
			fclose(dw->fp);
			dw->fp = NULL;
			unlink(dw->part);
			download_notify(dw, "cancelled", NULL);
			download_context_destroy(dw->ctx);
			download_free(dw);
			return;
		}
	}
}

#endif
