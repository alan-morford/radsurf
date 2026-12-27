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
 * What a mistyped English word was meant to be.
 */

#ifndef FRAMEBUFFER_WEBOS_SPELL_H
#define FRAMEBUFFER_WEBOS_SPELL_H

#include <stdbool.h>

/**
 * Look a word up.
 *
 * \param word		the word, in UTF-8
 * \param serial	given back with the answer
 * \param cb		called on another thread if it should be another word
 * \return false if it cannot be looked up now
 */
bool webos_spell_queue(const char *word, unsigned int serial,
		void (*cb)(unsigned int serial, const char *word));

/**
 * Pick the one that was surely meant from the suggestions for a word that is
 * not in the dictionary, into out (48 bytes); false if none is.
 */
bool webos_spell_pick(const char *word, char * const *list, int n, char *out);

#endif
