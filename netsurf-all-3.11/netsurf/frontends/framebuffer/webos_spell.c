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
 *
 * The system's own service for this is closed to apps.  Its spelling library
 * is not: with a dictionary of ours it says which words are none, and
 * suggests others.  It does not say how sure it is, so only plain slips are
 * corrected (letters swapped, an apostrophe or capital left out) and those
 * with one likely answer.
 *
 * All on a thread of its own: a word can take it a quarter of a second.
 */

#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "framebuffer/webos_spell.h"

#define QUEUE 4
#define WORD 48
#define IDLE_S 180	/* the dictionary is dropped after this long */

/** slips with more than one likely answer, or that are words themselves */
static const char * const known[][2] = {
	{"i", "I"}, {"im", "I'm"}, {"ive", "I've"}, {"cant", "can't"},
	{"wont", "won't"}, {"teh", "the"}, {"hte", "the"}, {"adn", "and"},
	{"nad", "and"}, {"taht", "that"}, {"thta", "that"}, {"thier", "their"},
	{"wierd", "weird"}, {"alot", "a lot"}, {"waht", "what"},
	{"yuo", "you"}, {"youre", "you're"}, {"theyre", "they're"},
	{"thats", "that's"}, {"whats", "what's"}, {"lets", "let's"},
	{"untill", "until"}, {"wich", "which"}, {"becuase", "because"},
	{"definately", "definitely"}, {"seperate", "separate"},
	{"realy", "really"}, {"adress", "address"}, {"suprise", "surprise"},
	{"tommorow", "tomorrow"}, {"tommorrow", "tomorrow"},
	{"tomorow", "tomorrow"}, {"happend", "happened"},
	{"webos", "webOS"}, {"english", "English"}, {"wensday", "Wednesday"}, {"tiem", "time"},
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t some = PTHREAD_COND_INITIALIZER;
static struct {
	char word[WORD];
	unsigned int serial;
} queue[QUEUE];
static int queued;
static bool running;
static void (*answer)(unsigned int serial, const char *word);

static struct {
	void *lib, *h;
	void *(*create)(const char *aff, const char *dic);
	void (*destroy)(void *h);
	int (*spell)(void *h, const char *word);
	int (*suggest)(void *h, char ***list, const char *word);
	void (*free_list)(void *h, char ***list, int n);
} hs;

static bool dictionary(void)
{
	if (hs.h != NULL)
		return true;
	if (hs.lib == NULL) {
		hs.lib = dlopen("libhunspell-1.3.so.0", RTLD_NOW | RTLD_LOCAL);
		if (hs.lib == NULL)
			return false;
		*(void **) &hs.create = dlsym(hs.lib, "Hunspell_create");
		*(void **) &hs.destroy = dlsym(hs.lib, "Hunspell_destroy");
		*(void **) &hs.spell = dlsym(hs.lib, "Hunspell_spell");
		*(void **) &hs.suggest = dlsym(hs.lib, "Hunspell_suggest");
		*(void **) &hs.free_list = dlsym(hs.lib, "Hunspell_free_list");
	}
	if (!hs.create || !hs.destroy || !hs.spell || !hs.suggest ||
	    !hs.free_list)
		return false;
	hs.h = hs.create("res/spell/en.aff", "res/spell/en.dic");
	return hs.h != NULL;
}

/** the word without its apostrophes, in lower case */
static void plain(const char *s, char *out)
{
	size_t n = 0;

	for (; *s != 0 && n < WORD - 1; s++)
		if (*s != '\'')
			out[n++] = tolower((unsigned char) *s);
	out[n] = 0;
}

/** are they the same but for two neighbours swapped? */
static bool swapped(const char *a, const char *b)
{
	size_t i = 0;

	if (strlen(a) != strlen(b))
		return false;
	while (a[i] != 0 && a[i] == b[i])
		i++;
	return a[i] != 0 && a[i + 1] != 0 && a[i] == b[i + 1] &&
			a[i + 1] == b[i] && strcmp(a + i + 2, b + i + 2) == 0;
}

/** are they the same but for one letter more, less or other? */
static bool one_off(const char *a, const char *b)
{
	size_t la = strlen(a), lb = strlen(b), i = 0;

	while (a[i] != 0 && a[i] == b[i])
		i++;
	if (la == lb)
		return a[i] != 0 && strcmp(a + i + 1, b + i + 1) == 0;
	if (la == lb + 1)
		return strcmp(a + i + 1, b + i) == 0;
	return lb == la + 1 && strcmp(a + i, b + i + 1) == 0;
}

/* exported interface documented in webos_spell.h */
bool webos_spell_pick(const char *word, char * const *list, int n, char *out)
{
	char w[WORD], s[WORD], other[WORD] = "", close[WORD] = "";
	int i, swaps = 0, near = 0;
	const char *swap = NULL, *best = NULL;

	plain(word, w);
	for (i = 0; i < n; i++) {
		if (strlen(list[i]) >= WORD ||
		    strpbrk(list[i], " -.") != NULL)
			continue;
		plain(list[i], s);
		if (strcmp(s, w) == 0) {
			/* (btw is not BTW) */
			const char *u = list[i];
			while (*u != 0 && !islower((unsigned char) *u))
				u++;
			if (*u == 0)
				return false;
			best = list[i];	/* an apostrophe, a capital */
			goto found;
		}
		if (swapped(w, s) && strcmp(s, other) != 0) {
			strcpy(other, s);
			if (i == 0 || near == 0)
				swap = list[i];
			swaps++;
		} else if (w[0] == s[0] && one_off(w, s) &&
			   strcmp(s, close) != 0) {
			/* (Government is government again) */
			strcpy(close, s);
			if (i == 0)
				best = list[i];
			near++;
		}
	}
	if (swaps == 1 && strlen(w) >= 4)
		best = swap;
	else if (swaps != 0 || near != 1 || strlen(w) < 5 ||
		 isupper((unsigned char) word[0]))
		return false;	/* (a capital: may well be a name) */
found:
	if (best == NULL)
		return false;
	strcpy(out, best);
	return true;
}

/** the word meant, or false */
static bool correct(const char *word, char *out)
{
	size_t i;
	char **list = NULL;
	bool ok;
	int n;

	for (i = 0; i < sizeof known / sizeof *known; i++) {
		if (strcasecmp(word, known[i][0]) == 0) {
			strcpy(out, known[i][1]);
			if (isupper((unsigned char) word[0]))
				out[0] = toupper((unsigned char) out[0]);
			return strcmp(out, word) != 0;
		}
	}
	if (strlen(word) < 3 || !dictionary() || hs.spell(hs.h, word))
		return false;
	n = hs.suggest(hs.h, &list, word);
	ok = n > 0 && webos_spell_pick(word, list, n, out);
	if (list != NULL)
		hs.free_list(hs.h, &list, n);
	return ok;
}

static void *spell_thread(void *p)
{
	char word[WORD], out[WORD];
	unsigned int serial;

	(void) p;
	pthread_mutex_lock(&lock);
	for (;;) {
		while (queued == 0) {
			struct timespec t;
			clock_gettime(CLOCK_REALTIME, &t);
			t.tv_sec += IDLE_S;
			if (pthread_cond_timedwait(&some, &lock, &t) ==
			    ETIMEDOUT && queued == 0) {
				/* no more typing: done until there is */
				if (hs.h != NULL)
					hs.destroy(hs.h);
				hs.h = NULL;
				running = false;
				pthread_mutex_unlock(&lock);
				return NULL;
			}
		}
		strcpy(word, queue[0].word);
		serial = queue[0].serial;
		memmove(queue, queue + 1, --queued * sizeof *queue);
		pthread_mutex_unlock(&lock);
		if (correct(word, out))
			answer(serial, out);
		memset(word, 0, sizeof word);
		pthread_mutex_lock(&lock);
	}
}

/* exported interface documented in webos_spell.h */
bool webos_spell_queue(const char *word, unsigned int serial,
		void (*cb)(unsigned int serial, const char *word))
{
	bool ok = false;

	if (strlen(word) >= WORD)
		return false;
	pthread_mutex_lock(&lock);
	answer = cb;
	if (!running) {
		pthread_attr_t a;
		pthread_t t;
		pthread_attr_init(&a);
		pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
		pthread_attr_setstacksize(&a, 512 * 1024);
		running = pthread_create(&t, &a, spell_thread, NULL) == 0;
		pthread_attr_destroy(&a);
	}
	if (running && queued < QUEUE) {
		strcpy(queue[queued].word, word);
		queue[queued++].serial = serial;
		pthread_cond_signal(&some);
		ok = true;
	}
	pthread_mutex_unlock(&lock);
	return ok;
}
