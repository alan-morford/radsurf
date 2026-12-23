/*
 * Copyright 2014 Vincent Sanders <vince@netsurf-browser.org>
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

/** \file
 * Interfaces for fetch table.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

#include "utils/nsurl.h"
#include "utils/log.h"
#include "utils/filepath.h"
#include "utils/file.h"
#include "netsurf/fetch.h"

#include "framebuffer/findfile.h"
#include "framebuffer/fetch.h"


/**
 * Translate resource to full url.
 *
 * Transforms a resource: path into a full URL. The returned URL
 * is used as the target for a redirect. The caller takes ownership of
 * the returned nsurl including unrefing it when finished with it.
 *
 * \param path The path of the resource to locate.
 * \return A string containing the full URL of the target object or
 *         NULL if no suitable resource can be found.
 */
static nsurl *get_resource_url(const char *path)
{
	char buf[PATH_MAX];
	nsurl *url = NULL;

	if (strcmp(path, "favicon.ico") == 0)
		path = "favicon.png";

	netsurf_path_to_nsurl(filepath_sfind(respaths, buf, path), &url);

	return url;
}

/**
 * filetype -- determine the MIME type of a local file
 */
static const char *fetch_filetype(const char *unix_path)
{
	static const struct { const char *ext; const char *type; } types[] = {
		{ "html", "text/html" }, { "htm", "text/html" },
		{ "xhtml", "application/xhtml+xml" },
		{ "css", "text/css" }, { "f79", "text/css" },
		{ "js", "text/javascript" }, { "mjs", "text/javascript" },
		{ "cjs", "text/javascript" },
		{ "json", "application/json" }, { "map", "application/json" },
		{ "txt", "text/plain" }, { "text", "text/plain" },
		{ "md", "text/plain" }, { "log", "text/plain" },
		{ "csv", "text/csv" }, { "xml", "application/xml" },
		{ "jpg", "image/jpeg" }, { "jpeg", "image/jpeg" },
		{ "gif", "image/gif" }, { "png", "image/png" },
		{ "b60", "image/png" }, { "jng", "image/jng" },
		{ "svg", "image/svg+xml" }, { "bmp", "image/bmp" },
		{ "ico", "image/x-icon" }, { "webp", "image/webp" },
		{ "avif", "image/avif" },
		{ "woff", "font/woff" }, { "woff2", "font/woff2" },
		{ "ttf", "font/ttf" }, { "otf", "font/otf" },
		{ "mp4", "video/mp4" }, { "m4v", "video/x-m4v" },
		{ "mov", "video/quicktime" }, { "3gp", "video/3gpp" },
		{ "webm", "video/webm" }, { "mp3", "audio/mpeg" },
		{ "m4a", "audio/mp4" }, { "aac", "audio/aac" },
		{ "wav", "audio/wav" }, { "ogg", "audio/ogg" },
		{ "doc", "application/msword" }, { "docx",
		"application/vnd.openxmlformats-officedocument.wordprocessingml.document" },
		{ "xls", "application/vnd.ms-excel" }, { "xlsx",
		"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet" },
		{ "ppt", "application/vnd.ms-powerpoint" }, { "pptx",
		"application/vnd.openxmlformats-officedocument.presentationml.presentation" },
		{ "rtf", "application/rtf" },
		{ "pdf", "application/pdf" }, { "zip", "application/zip" },
	};
	const char *dot, *slash;
	size_t i;

	NSLOG(netsurf, INFO, "unix path %s", unix_path);
	dot = strrchr(unix_path, '.');
	slash = strrchr(unix_path, '/');
	if (dot != NULL && (slash == NULL || dot > slash)) {
		for (i = 0; i < sizeof(types) / sizeof(types[0]); i++)
			if (strcasecmp(dot + 1, types[i].ext) == 0)
				return types[i].type;
	}
	return "text/html";
}

/* table for fetch operations */
static struct gui_fetch_table fetch_table = {
	.filetype = fetch_filetype,

	.get_resource_url = get_resource_url,
};

struct gui_fetch_table *framebuffer_fetch_table = &fetch_table;
