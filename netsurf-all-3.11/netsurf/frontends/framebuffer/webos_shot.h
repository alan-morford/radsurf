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
 * The system's screenshots, with the page in them.
 */

#ifndef FRAMEBUFFER_WEBOS_SHOT_H
#define FRAMEBUFFER_WEBOS_SHOT_H

#include <libnsfb.h>

/**
 * Watch for screenshots.
 *
 * \param begun	called, on a thread of its own, when one is being written with
 *		us in front: to have the main thread call webos_shot_take()
 */
void webos_shot_init(void (*begun)(void));

/** Keep what is on the screen for the screenshot being written */
void webos_shot_take(nsfb_t *nsfb);

#endif
