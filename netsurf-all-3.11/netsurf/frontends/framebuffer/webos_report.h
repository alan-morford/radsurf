/*
 * Copyright 2026 NetSurf webOS port contributors
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 */

/**
 * \file
 * The file that Report attaches to its email.
 */

#ifndef FRAMEBUFFER_WEBOS_REPORT_H
#define FRAMEBUFFER_WEBOS_REPORT_H

#include <stdbool.h>
#include <stddef.h>

/** the name of the site in an address, or a note in brackets */
void webos_report_site(const char *url, char *out, size_t size);

/**
 * What can be told of a line of the log.
 * \return false if it is to be left out
 */
bool webos_report_line(const char *line, char *out, size_t size);

/** Keep a copy of the last run's log if that run was not closed */
void webos_report_keep_crash(const char *log, const char *keep);

/** Cut a crash log over max bytes to its last entries */
void webos_report_trim(const char *path, size_t max);

/**
 * Write the report.
 *
 * \param path		the file to write
 * \param version	RadSurf's version
 * \param log		this run's log
 * \param crash		the log kept by webos_report_keep_crash()
 */
bool webos_report_write(const char *path, const char *version,
		const char *log, const char *crash);

#endif
