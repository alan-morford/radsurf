/*
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 * Licensed under the GNU General Public License, version 2.
 */

/**
 * \file
 * Lets the front end serve its address bar during long jobs of the engine.
 */

#ifndef NETSURF_UTILS_WEBOS_BUSY_H
#define NETSURF_UTILS_WEBOS_BUSY_H

#ifdef __webos__
/** set by the front end; must not touch the page being worked on */
extern void (*webos_busy_hook)(void);

/** the same for jobs that leave the page shown alone, as scripts do: it can be
 * scrolled and drawn meanwhile */
extern void (*webos_page_hook)(void);

/** to be put where a long job passes often; costs a counter mostly */
#define WEBOS_BUSY() do {						\
		static unsigned int webos_busy_n;			\
		if ((++webos_busy_n & 31) == 0 && webos_busy_hook != NULL) \
			webos_busy_hook();				\
	} while (0)
#else
#define WEBOS_BUSY() do { } while (0)
#endif

#endif
