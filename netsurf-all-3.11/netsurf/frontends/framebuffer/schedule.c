/*
 * Copyright 2008 Vincent Sanders <vince@simtec.co.uk>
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

#include <time.h>
#include <stdlib.h>

#include "utils/sys_time.h"
#include "utils/log.h"

#include "framebuffer/schedule.h"

/* linked list of scheduled callbacks */
static struct nscallback *schedule_list = NULL;

/**
 * scheduled callback.
 */
struct nscallback
{
        struct nscallback *next;
	struct timeval tv;
	void (*callback)(void *p);
	void *p;
};

/**
 * Unschedule a callback.
 *
 * \param  callback  callback function
 * \param  p         user parameter, passed to callback function
 *
 * All scheduled callbacks matching both callback and p are removed.
 */
static nserror schedule_remove(void (*callback)(void *p), void *p)
{
        struct nscallback *cur_nscb;
        struct nscallback *prev_nscb;
        struct nscallback *unlnk_nscb;

	/* check there is something on the list to remove */
        if (schedule_list == NULL) {
                return NSERROR_OK;
	}

	NSLOG(schedule, DEBUG, "removing %p, %p", callback, p);

        cur_nscb = schedule_list;
        prev_nscb = NULL;

        while (cur_nscb != NULL) {
                if ((cur_nscb->callback ==  callback) &&
                    (cur_nscb->p ==  p)) {
                        /* item to remove */

                        NSLOG(schedule, DEBUG,
			      "callback entry %p removing  %p(%p)",
                             cur_nscb, cur_nscb->callback, cur_nscb->p);

                        /* remove callback */
                        unlnk_nscb = cur_nscb;
                        cur_nscb = unlnk_nscb->next;

                        if (prev_nscb == NULL) {
                                schedule_list = cur_nscb;
                        } else {
                                prev_nscb->next = cur_nscb;
                        }
                        free (unlnk_nscb);
                } else {
                        /* move to next element */
                        prev_nscb = cur_nscb;
                        cur_nscb = prev_nscb->next;
                }
        }

	return NSERROR_OK;
}

/* exported function documented in framebuffer/schedule.h */
nserror framebuffer_schedule(int tival, void (*callback)(void *p), void *p)
{
	struct nscallback *nscb;
	struct timeval tv;
	nserror ret;

	/* ensure uniqueness of the callback and context */
	ret = schedule_remove(callback, p);
	if ((tival < 0) || (ret != NSERROR_OK)) {
		return ret;
	}

	NSLOG(schedule, DEBUG, "Adding %p(%p) in %d", callback, p, tival);

        tv.tv_sec = tival / 1000; /* miliseconds to seconds */
        tv.tv_usec = (tival % 1000) * 1000; /* remainder to microseconds */

	nscb = calloc(1, sizeof(struct nscallback));

	gettimeofday(&nscb->tv, NULL);
	timeradd(&nscb->tv, &tv, &nscb->tv);

	nscb->callback = callback;
	nscb->p = p;

	/* keep the list in due-time order, ties in the order they were
	 * scheduled: pages rely on setTimeout(f, 0); setTimeout(g, 0)
	 * running f before g */
	{
		struct nscallback **pp = &schedule_list;
		while (*pp != NULL && !timercmp(&nscb->tv, &(*pp)->tv, <))
			pp = &(*pp)->next;
		nscb->next = *pp;
		*pp = nscb;
	}

	return NSERROR_OK;
}

#define UI_CALLBACKS_MAX 16
static void (*ui_callbacks[UI_CALLBACKS_MAX])(void *p);
static int ui_callbacks_n;
static bool (*schedule_hold)(void);

/* exported function documented in framebuffer/schedule.h */
void schedule_set_hold(bool (*hold)(void))
{
	schedule_hold = hold;
}

/* exported function documented in framebuffer/schedule.h */
void schedule_ui_callback(void (*callback)(void *p))
{
	if (ui_callbacks_n < UI_CALLBACKS_MAX)
		ui_callbacks[ui_callbacks_n++] = callback;
}

static bool is_ui_callback(void (*callback)(void *p))
{
	int i;
	for (i = 0; i < ui_callbacks_n; i++)
		if (ui_callbacks[i] == callback)
			return true;
	return false;
}

/**
 * Run the due UI callbacks only, leaving page work queued.
 * \return ms to wait for the next event (at most 50, to recheck the hold)
 */
static int schedule_run_ui(void)
{
	struct timeval tv, rettime;
	struct nscallback **pp, *cb;
	int next = 50;

	gettimeofday(&tv, NULL);
	pp = &schedule_list;
	while (*pp != NULL) {
		cb = *pp;
		if (!is_ui_callback(cb->callback)) {
			pp = &cb->next;
			continue;
		}
		if (timercmp(&tv, &cb->tv, >)) {
			/* unlink before the call: it may reschedule itself */
			*pp = cb->next;
			cb->callback(cb->p);
			free(cb);
			/* the list may have changed under us: start again,
			 * with "now" kept so this cannot loop forever */
			pp = &schedule_list;
			continue;
		}
		timersub(&cb->tv, &tv, &rettime);
		if (rettime.tv_sec == 0 && rettime.tv_usec / 1000 < next)
			next = rettime.tv_usec / 1000;
		break; /* in due order: the rest are later */
	}
	return next;
}

#define SAFE_CALLBACKS_MAX 8
static void (*safe_callbacks[SAFE_CALLBACKS_MAX])(void *p);
static int safe_callbacks_n;

/* exported function documented in framebuffer/schedule.h */
void schedule_script_safe_callback(void (*callback)(void *p))
{
	if (safe_callbacks_n < SAFE_CALLBACKS_MAX)
		safe_callbacks[safe_callbacks_n++] = callback;
}

/* exported function documented in framebuffer/schedule.h */
void schedule_run_script_safe(void)
{
	struct timeval tv;
	struct nscallback **pp, *cb;
	int i;

	gettimeofday(&tv, NULL);
	pp = &schedule_list;
	while (*pp != NULL && timercmp(&tv, &(*pp)->tv, >)) {
		cb = *pp;
		for (i = 0; i < safe_callbacks_n; i++)
			if (safe_callbacks[i] == cb->callback)
				break;
		if (i == safe_callbacks_n) {
			pp = &cb->next;
			continue;
		}
		*pp = cb->next;
		cb->callback(cb->p);
		free(cb);
		pp = &schedule_list;
	}
}

/* exported function documented in framebuffer/schedule.h */
void schedule_run_only(void (*const fn[])(void *p))
{
	struct timeval tv;
	struct nscallback **pp, *cb;
	int i;

	gettimeofday(&tv, NULL);
	pp = &schedule_list;
	while (*pp != NULL && timercmp(&tv, &(*pp)->tv, >)) {
		cb = *pp;
		for (i = 0; fn[i] != NULL && fn[i] != cb->callback; i++)
			;
		if (fn[i] == NULL) {
			pp = &cb->next;
			continue;
		}
		*pp = cb->next;
		cb->callback(cb->p);
		free(cb);
		pp = &schedule_list;
	}
}

/* exported function documented in framebuffer/schedule.h */
/* exported: ms spent so far in callbacks that held everything else up.  A
 * page's long time-outs do not count this time (Window.bnd) */
extern unsigned int schedule_blocked_ms;
unsigned int schedule_blocked_ms;

#ifdef NS_STALL
/* Diagnostic: how long a finger waits, and in which callback (addr2line) */
#include <stdint.h>
#include <stdio.h>
static uint64_t stall_last, stall_max;
static uint64_t stall_now(void)
{
	struct timeval t;
	gettimeofday(&t, NULL);
	return (uint64_t) t.tv_sec * 1000 + t.tv_usec / 1000;
}
void webos_stall_seen(uint64_t unused);
void webos_stall_seen(uint64_t unused)
{
	uint64_t n = stall_now();
	(void) unused;
	if (n - stall_last > stall_max)
		stall_max = n - stall_last;
	stall_last = n;
}
extern int webos_cprof_at(void);
extern void webos_cprof_dump(int from);
static int stall_prof;
static void webos_stall_begin(void)
{
	stall_prof = webos_cprof_at();
	stall_last = stall_now();
	stall_max = 0;
}
static void webos_stall_end(void *cb)
{
	webos_stall_seen(0);
	if (stall_max > 200)
		fprintf(stderr, "STALL %d ms %p\n", (int) stall_max, cb);
	if (stall_max > 1200)
		webos_cprof_dump(stall_prof);
}
#endif

int schedule_run(void)
{
	struct timeval tv;
	struct timeval rettime;
	struct nscallback *cur_nscb;

	if (schedule_list == NULL)
		return -1;

	if (schedule_hold != NULL && schedule_hold())
		return schedule_run_ui();

	gettimeofday(&tv, NULL);

	/* the list is in due order: run from the front while due.  "now" is
	 * read once, so callbacks scheduling more work cannot loop forever.
	 * After about 30 ms the rest waits for the next pass, so input and
	 * redraws are handled in between (a busy page cannot freeze the
	 * browser for as long as its whole backlog of tasks takes) */
	{
		struct timeval start = tv, now, spent, last = tv;
		while (schedule_list != NULL &&
		       timercmp(&tv, &schedule_list->tv, >)) {
			cur_nscb = schedule_list;
			schedule_list = cur_nscb->next;
#ifdef NS_STALL
			webos_stall_begin();
#endif
			cur_nscb->callback(cur_nscb->p);
#ifdef NS_STALL
			webos_stall_end((void *) cur_nscb->callback);
#endif
			free(cur_nscb);
			gettimeofday(&now, NULL);
			timersub(&now, &last, &spent);
			if (spent.tv_sec > 0 || spent.tv_usec > 100000)
				schedule_blocked_ms += spent.tv_sec * 1000 +
						spent.tv_usec / 1000;
			last = now;
			timersub(&now, &start, &spent);
			if (spent.tv_sec > 0 || spent.tv_usec > 30000)
				break;
		}
	}

	if (schedule_list == NULL)
		return -1; /* no more callbacks scheduled */

	/* make the next due time relative to now: the callbacks above may
	 * have run for a while, so "now" is not the time read on entry (a
	 * 30 ms conversion slice that rescheduled itself at once was
	 * otherwise followed by a 30 ms sleep) */
	gettimeofday(&tv, NULL);
	timersub(&schedule_list->tv, &tv, &rettime);
	if (rettime.tv_sec < 0)
		return 0;

	NSLOG(schedule, DEBUG,
	      "returning time to next event as %ldms",
	      (rettime.tv_sec * 1000) + (rettime.tv_usec / 1000));

	/* return next event time in milliseconds (24days max wait) */
	return (rettime.tv_sec * 1000) + (rettime.tv_usec / 1000);
}

void list_schedule(void)
{
	struct timeval tv;
        struct nscallback *cur_nscb;

	gettimeofday(&tv, NULL);

        NSLOG(netsurf, INFO, "schedule list at %ld:%ld", tv.tv_sec,
              tv.tv_usec);

        cur_nscb = schedule_list;

        while (cur_nscb != NULL) {
                NSLOG(netsurf, INFO, "Schedule %p at %ld:%ld", cur_nscb,
                      cur_nscb->tv.tv_sec, cur_nscb->tv.tv_usec);
                cur_nscb = cur_nscb->next;
        }
}


/*
 * Local Variables:
 * c-basic-offset:8
 * End:
 */
