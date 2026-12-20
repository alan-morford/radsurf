/*
 * Touch text selection handles (webOS): where the selection's ends are and
 * moving one of them.  Coordinates are document coordinates.
 */
#ifndef NETSURF_HTML_WEBOS_SEL_H
#define NETSURF_HTML_WEBOS_SEL_H

#include <stdbool.h>

struct content;

/** the selection's start (left x, top y, line height) and end (right x,
 * top y, line height); false when nothing in the page text is selected */
bool html_webos_selection_ends(struct content *c, int *sx, int *sy, int *sh,
		int *ex, int *ey, int *eh);

/** move the selection's start (which 0) or end (1) to the text nearest
 * (x, y); returns which end is now being moved (they swap on crossing) */
int html_webos_selection_move(struct content *c, int which, int x, int y);

#endif
