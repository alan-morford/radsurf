/*
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 * Licensed under the GNU General Public License,
 *                http://www.opensource.org/licenses/gpl-2.0.php
 */

/**
 * \file
 * Container queries (see html_cq.c).
 */

#ifndef NETSURF_HTML_CQ_H
#define NETSURF_HTML_CQ_H

#include <stdbool.h>

struct html_content;
struct dom_node;

/** Styles are about to be selected for this element */
void html_cq_begin(struct html_content *html, struct dom_node *node);
/** ... and have been */
void html_cq_end(void);

/** The boxes are being replaced */
void html_cq_invalidate(void);

/**
 * Note the containers' new sizes.
 * \return true if a query now has another answer, so styles are out of date
 */
bool html_cq_after_layout(struct html_content *html);

void html_cq_destroy(struct html_content *html);

#endif
