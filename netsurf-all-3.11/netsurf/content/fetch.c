/*
 * Copyright 2006,2007 Daniel Silverstone <dsilvers@digital-scurf.org>
 * Copyright 2007 James Bursa <bursa@users.sourceforge.net>
 * Copyright 2003 Phil Mellor <monkeyson@users.sourceforge.net>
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

/**
 * \file
 * Implementation of fetching of data from a URL.
 *
 * The implementation is the fetch factory and the generic operations
 * around the fetcher specific methods.
 *
 * Active fetches are held in the circular linked list ::fetch_ring. There may
 * be at most nsoption max_fetchers_per_host active requests per Host: header.
 * There may be at most nsoption max_fetchers active requests overall. Inactive
 * fetches are stored in the ::queue_ring waiting for use.
 */

#include <stdlib.h>
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#ifdef WITH_NSPSL
#include <nspsl.h>
#endif
#include <libwapcaplet/libwapcaplet.h>

#include "utils/config.h"
#include "utils/corestrings.h"
#include "utils/nsoption.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "utils/nsurl.h"
#include "utils/ring.h"
#include "netsurf/misc.h"
#include "desktop/gui_internal.h"

#include "content/fetch.h"
#include "content/fetchers.h"
#include "content/fetchers/resource.h"
#include "content/fetchers/about/about.h"
#include "content/fetchers/curl.h"
#include "content/fetchers/data.h"
#include "content/fetchers/file/file.h"
#include "javascript/fetcher.h"
#include "content/urldb.h"
#include "utils/useragent.h"

/** The maximum number of fetchers that can be added */
#define MAX_FETCHERS 10

/** The time in ms between polling the fetchers.
 *
 * \todo The schedule timeout should be profiled to see if there is a
 * better value or even if it needs to be dynamic.
 */
#define SCHEDULE_TIME 10

/** The fdset timeout in ms */
#define FDSET_TIMEOUT 1000

/**
 * Information about a fetcher for a given scheme.
 */
typedef struct scheme_fetcher_s {
	lwc_string *scheme; /**< The scheme. */

	struct fetcher_operation_table ops; /**< The fetchers operations. */
	int refcount; /**< When zero the fetcher is no longer in use. */
} scheme_fetcher;

static scheme_fetcher fetchers[MAX_FETCHERS];

/** Information for a single fetch. */
struct fetch {
	fetch_callback callback;/**< Callback function. */
	nsurl *url;		/**< URL. */
	nsurl *referer;		/**< Referer URL. */
	bool verifiable;	/**< Transaction is verifiable */
	bool script;		/**< Made by a script (fetch(), XHR) */
	void *p;		/**< Private data for callback. */
	lwc_string *host;	/**< Host part of URL, interned */
	long http_code;		/**< HTTP response code, or 0. */
	int fetcherd;           /**< Fetcher descriptor for this fetch */
	void *fetcher_handle;	/**< The handle for the fetcher. */
	bool fetch_is_active;	/**< This fetch is active. */
	fetch_msg_type last_msg;/**< The last message sent for this fetch */
	struct fetch *r_prev;	/**< Previous active fetch in ::fetch_ring. */
	struct fetch *r_next;	/**< Next active fetch in ::fetch_ring. */
};

static struct fetch *fetch_ring = NULL;	/**< Ring of active fetches. */
static struct fetch *queue_ring = NULL;	/**< Ring of queued fetches */

bool fetch_from_script;	/**< the next fetch_start() is for a script */
nsurl *fetch_script_page;	/**< the page that makes it (borrowed) */

/******************************************************************************
 * fetch internals							      *
 ******************************************************************************/

static inline void fetch_ref_fetcher(int fetcherd)
{
	fetchers[fetcherd].refcount++;
}

static inline void fetch_unref_fetcher(int fetcherd)
{
	fetchers[fetcherd].refcount--;
	if (fetchers[fetcherd].refcount == 0) {
		fetchers[fetcherd].ops.finalise(fetchers[fetcherd].scheme);
		lwc_string_unref(fetchers[fetcherd].scheme);
	}
}

/**
 * Find a suitable fetcher for a scheme.
 */
static int get_fetcher_for_scheme(lwc_string *scheme)
{
	int fetcherd;
	bool match;

	for (fetcherd = 0; fetcherd < MAX_FETCHERS; fetcherd++) {
		if ((fetchers[fetcherd].refcount > 0) &&
		    (lwc_string_isequal(fetchers[fetcherd].scheme,
					scheme, &match) == lwc_error_ok) &&
		    (match == true)) {
			return fetcherd;
	       }
	}
	return -1;
}

/**
 * Dispatch a single job
 */
static bool fetch_dispatch_job(struct fetch *fetch)
{
	RING_REMOVE(queue_ring, fetch);
	NSLOG(fetch, DEBUG,
	      "Attempting to start fetch %p, fetcher %p, url %s", fetch,
	      fetch->fetcher_handle,
	      nsurl_access(fetch->url));

	if (!fetchers[fetch->fetcherd].ops.start(fetch->fetcher_handle)) {
		RING_INSERT(queue_ring, fetch); /* Put it back on the end of the queue */
		return false;
	} else {
		RING_INSERT(fetch_ring, fetch);
		fetch->fetch_is_active = true;
		return true;
	}
}

/**
 * Choose and dispatch a single job. Return false if we failed to dispatch
 * anything.
 *
 * We don't check the overall dispatch size here because we're not called unless
 * there is room in the fetch queue for us.
 */
static bool fetch_choose_and_dispatch(void)
{
	bool same_host;
	struct fetch *queueitem;
	queueitem = queue_ring;
	do {
		/* We can dispatch the selected item if there is room in the
		 * fetch ring
		 */
		int countbyhost;
		RING_COUNTBYLWCHOST(struct fetch, fetch_ring, countbyhost,
				    queueitem->host);
		if (countbyhost < nsoption_int(max_fetchers_per_host)) {
			/* We can dispatch this item in theory */
			return fetch_dispatch_job(queueitem);
		}
		/* skip over other items with the same host */
		same_host = true;
		while (same_host == true && queueitem->r_next != queue_ring) {
			if (lwc_string_isequal(queueitem->host,
					       queueitem->r_next->host, &same_host) ==
			    lwc_error_ok && same_host == true) {
				queueitem = queueitem->r_next;
			}
		}
		queueitem = queueitem->r_next;
	} while (queueitem != queue_ring);
	return false;
}

/**
 * Start what does not wait for its turn: the pages of windows, and what needs
 * no connection (file:, about:, data:...).
 *
 * The limits are for a page's own resources.  A page with several slow
 * requests to its server (long polling: a sign-in waiting for a phone) had
 * all of that host's places, and the page it then went to waited in the queue
 * for them to end, which they do only when the page is replaced.
 */
static void fetch_dispatch_urgent(void)
{
	struct fetch *q, *next;
	int n, i;

	RING_GETSIZE(struct fetch, queue_ring, n);
	for (q = queue_ring, i = 0; i < n && queue_ring != NULL; i++) {
		lwc_string *scheme = fetchers[q->fetcherd].scheme;
		bool net = scheme == corestring_lwc_http ||
				scheme == corestring_lwc_https;

		next = q->r_next;
		if ((q->verifiable && !q->script) || !net)
			fetch_dispatch_job(q);
		q = next;
	}
}

#ifndef __webos__
static void dump_rings(void)
{
	struct fetch *q;
	struct fetch *f;

	q = queue_ring;
	if (q) {
		do {
			NSLOG(fetch, DEBUG, "queue_ring: %s",
			      nsurl_access(q->url));
			q = q->r_next;
		} while (q != queue_ring);
	}
	f = fetch_ring;
	if (f) {
		do {
			NSLOG(fetch, DEBUG, "fetch_ring: %s",
			      nsurl_access(f->url));
			f = f->r_next;
		} while (f != fetch_ring);
	}
}
#endif

/**
 * Dispatch as many jobs as we have room to dispatch.
 *
 * @return true if there are active fetchers that require polling else false.
 */
static bool fetch_dispatch_jobs(void)
{
	int all_active;
	int all_queued;

	fetch_dispatch_urgent();
	RING_GETSIZE(struct fetch, queue_ring, all_queued);
	RING_GETSIZE(struct fetch, fetch_ring, all_active);

	NSLOG(fetch, DEBUG,
	      "queue_ring %i, fetch_ring %i",
	      all_queued,
	      all_active);
#ifndef __webos__
	dump_rings();	/* (walks both rings, log or no log) */
#endif

	while ((all_queued != 0) &&
	       (all_active < nsoption_int(max_fetchers)) &&
	       fetch_choose_and_dispatch()) {
			all_queued--;
			all_active++;
			NSLOG(fetch, DEBUG,
			      "%d queued, %d fetching",
			      all_queued,
			      all_active);
	}

	NSLOG(fetch, DEBUG, "Fetch ring is now %d elements.", all_active);
	NSLOG(fetch, DEBUG, "Queue ring is now %d elements.", all_queued);

	return (all_active > 0);
}

#ifdef __webos__
/* The Home page is on its way: it has to be there at once and has nothing to
 * get from the network, so what the page before it still has coming (which
 * can take a second of decrypting and unpacking) waits these moments. */
extern bool webos_gui_start_loading(void);
static bool fetch_waits(int fetcherd, bool home)
{
	return home && (fetchers[fetcherd].scheme == corestring_lwc_http ||
			fetchers[fetcherd].scheme == corestring_lwc_https);
}
#else
#define webos_gui_start_loading() false
#define fetch_waits(FD, HOME) false
#endif

static void fetcher_poll(void *unused)
{
	int fetcherd;
	bool home = webos_gui_start_loading();

	if (fetch_dispatch_jobs()) {
		NSLOG(fetch, DEBUG, "Polling fetchers");
		for (fetcherd = 0; fetcherd < MAX_FETCHERS; fetcherd++) {
			if (fetchers[fetcherd].refcount > 0 &&
			    !fetch_waits(fetcherd, home)) {
				/* fetcher present */
				fetchers[fetcherd].ops.poll(fetchers[fetcherd].scheme);
			}
		}

		/* schedule active fetchers to run again in 10ms */
		guit->misc->schedule(home ? 1 : SCHEDULE_TIME, fetcher_poll, NULL);
	}
}

/******************************************************************************
 * Public API								      *
 ******************************************************************************/

/* exported interface documented in content/fetch.h */
nserror fetcher_init(void)
{
	nserror ret;

#ifdef WITH_CURL
	ret = fetch_curl_register();
	if (ret != NSERROR_OK) {
		return ret;
	}
#endif

	ret = fetch_data_register();
	if (ret != NSERROR_OK) {
		return ret;
	}

	ret = fetch_file_register();
	if (ret != NSERROR_OK) {
		return ret;
	}

	ret = fetch_resource_register();
	if (ret != NSERROR_OK) {
		return ret;
	}

	ret = fetch_about_register();
	if (ret != NSERROR_OK) {
		return ret;
	}

	ret = fetch_javascript_register();

	return ret;
}

/* exported interface documented in content/fetchers.h */
void fetcher_quit(void)
{
	int fetcherd; /* fetcher index */
	for (fetcherd = 0; fetcherd < MAX_FETCHERS; fetcherd++) {
		if (fetchers[fetcherd].refcount > 1) {
			/* fetcher still has reference at quit. This
			 * should not happen as the fetch should have
			 * been aborted in llcache shutdown.
			 *
			 * This appears to be normal behaviour if a
			 * curl operation is still in progress at exit
			 * as the abort waits for curl to complete.
			 *
			 * We could make the user wait for curl to
			 * complete but we are exiting anyway so thats
			 * unhelpful. Instead we just log it and force
			 * the reference count to allow the fetcher to
			 * be stopped.
			 */
			NSLOG(fetch, INFO,
			      "Fetcher for scheme %s still has %d active users at quit.",
			      lwc_string_data(fetchers[fetcherd].scheme),
			      fetchers[fetcherd].refcount);

			fetchers[fetcherd].refcount = 1;
		}
		if (fetchers[fetcherd].refcount == 1) {

			fetch_unref_fetcher(fetcherd);
		}
	}
}

/* exported interface documented in content/fetchers.h */
nserror
fetcher_add(lwc_string *scheme, const struct fetcher_operation_table *ops)
{
	int fetcherd;

	/* find unused fetcher descriptor */
	for (fetcherd = 0; fetcherd < MAX_FETCHERS; fetcherd++) {
		if (fetchers[fetcherd].refcount == 0) {
			break;
		}
	}
	if (fetcherd == MAX_FETCHERS) {
		return NSERROR_INIT_FAILED;
	}

	if (!ops->initialise(scheme)) {
		return NSERROR_INIT_FAILED;
	}

	fetchers[fetcherd].scheme = scheme;
	fetchers[fetcherd].ops = *ops;

	fetch_ref_fetcher(fetcherd);

	return NSERROR_OK;
}

/* exported interface documented in content/fetch.h */
nserror
fetch_fdset(fd_set *read_fd_set,
		      fd_set *write_fd_set,
		      fd_set *except_fd_set,
		      int *maxfd_out)
{
	int maxfd = -1;
	int fetcherd; /* fetcher index */
	bool home = webos_gui_start_loading();

	if (!fetch_dispatch_jobs()) {
		NSLOG(fetch, DEBUG, "No jobs");
		*maxfd_out = -1;
		return NSERROR_OK;
	}

	NSLOG(fetch, DEBUG, "Polling fetchers");

	for (fetcherd = 0; fetcherd < MAX_FETCHERS; fetcherd++) {
		if (fetchers[fetcherd].refcount > 0 &&
		    !fetch_waits(fetcherd, home)) {
			/* fetcher present */
			fetchers[fetcherd].ops.poll(fetchers[fetcherd].scheme);
		}
	}

	FD_ZERO(read_fd_set);
	FD_ZERO(write_fd_set);
	FD_ZERO(except_fd_set);

	if (home) {
		guit->misc->schedule(1, fetcher_poll, NULL);
		*maxfd_out = -1;
		return NSERROR_OK;
	}

	for (fetcherd = 0; fetcherd < MAX_FETCHERS; fetcherd++) {
		if ((fetchers[fetcherd].refcount > 0) &&
		    (fetchers[fetcherd].ops.fdset != NULL)) {
			/* fetcher present */
			int fetcher_maxfd;
			fetcher_maxfd = fetchers[fetcherd].ops.fdset(
				fetchers[fetcherd].scheme, read_fd_set,
				write_fd_set, except_fd_set);
			if (fetcher_maxfd > maxfd)
				maxfd = fetcher_maxfd;
		}
	}

	if (maxfd >= 0) {
		/* change the scheduled poll to happen is a 1000ms as
		 * we assume fetching an fdset means the fetchers will
		 * be run by the client waking up on data available on
		 * the fd and re-calling fetcher_fdset() if this does
		 * not happen the fetch polling will continue as
		 * usual.
		 */
		/** @note adjusting the schedule time is only done for
		 * curl currently. This is because as it is assumed to
		 * be the only fetcher that can possibly have fd to
		 * select on. All the other fetchers continue to need
		 * polling frequently.
		 */
		guit->misc->schedule(FDSET_TIMEOUT, fetcher_poll, NULL);
	}

	*maxfd_out = maxfd;

	return NSERROR_OK;
}

/* Ad and tracker hosts (and their subdomains).  Their scripts are the
 * slowest part of news and sports pages on this hardware and they keep
 * pages from ever finishing loading.  Only subresources are refused:
 * following a link to one of these hosts still works. */
static const char *const fetch_block_hosts[] = {
	"doubleclick.net", "googlesyndication.com", "googleadservices.com",
	"googletagservices.com", "adservice.google.com",
	"google-analytics.com", "googletagmanager.com", "imasdk.googleapis.com",
	"amazon-adsystem.com", "adnxs.com", "adsrvr.org", "criteo.com",
	"criteo.net", "rubiconproject.com", "pubmatic.com", "openx.net",
	"casalemedia.com", "indexww.com", "3lift.com", "sharethrough.com",
	"teads.tv", "33across.com", "smartadserver.com", "yieldmo.com",
	"sonobi.com", "gumgum.com", "media.net", "taboola.com", "outbrain.com",
	"mgid.com", "revcontent.com", "zemanta.com", "nativo.com",
	"moatads.com", "doubleverify.com", "adsafeprotected.com",
	"scorecardresearch.com", "quantserve.com", "quantcount.com",
	"chartbeat.com", "chartbeat.net", "hotjar.com", "optimizely.com",
	"krxd.net", "bluekai.com", "demdex.net", "everesttech.net",
	"permutive.com", "permutive.app", "liadm.com", "bat.bing.com",
	"connect.facebook.net", "ads-twitter.com", "analytics.twitter.com",
	"ads.linkedin.com", "px.ads.linkedin.com", "nr-data.net",
	"js-agent.newrelic.com", "browser-intake-datadoghq.com",
	"datadoghq-browser-agent.com", "ads.yahoo.com", "advertising.com",
	"adform.net", "bidswitch.net", "contextweb.com", "lijit.com",
	"sovrn.com", "id5-sync.com", "crwdcntrl.net", "tapad.com",
	"agkn.com", "mathtag.com", "turn.com", "rlcdn.com", "exelator.com",
	"adsymptotic.com",
	/* ad managers, and Ad-Shield: puts blocked ads back by hooking every
	 * DOM call of the page (minutes of script here) */
	"snigelweb.com", "pub.network", "btloader.com",
	"html-load.cc", "html-load.com", "coin.freshcheese.mobi",
	"perp.carefulmeadow.info", "rim.grandbonsai.com",
	"kiss.amusedstone.com",
	NULL
};

bool fetch_host_blocked(nsurl *url)
{
	lwc_string *host;
	const char *h;
	size_t hl;
	int i;
	bool hit = false;

	if (!nsoption_bool(block_ad_hosts))
		return false;
	host = nsurl_get_component(url, NSURL_HOST);
	if (host == NULL)
		return false;
	h = lwc_string_data(host);
	hl = lwc_string_length(host);
	for (i = 0; fetch_block_hosts[i] != NULL && !hit; i++) {
		size_t bl = strlen(fetch_block_hosts[i]);
		if (hl < bl || strncasecmp(h + hl - bl,
				fetch_block_hosts[i], bl) != 0)
			continue;
		hit = (hl == bl || h[hl - bl - 1] == '.');
	}
	lwc_string_unref(host);
#ifdef __webos__
	/* (looked up only for the few urls that would be refused) */
	if (hit && site_ads_page_allowed())
		hit = false;
#endif
	return hit;
}

/* how many fetches were begun and how many are over, since the start: the
 * load bar shows their proportion (exported in content/fetch.h) */
unsigned int fetch_count_begun;
unsigned int fetch_count_over;

/* Video players.  Few of them can play here, yet a page's player libraries, streams and embedded players are among the
 * heaviest things it loads: megabytes of script that run for minutes on
 * this hardware.  Refused as subresources: player libraries by name,
 * stream and video files, and video hosts when embedded by another site
 * (visiting the host itself still works).  A library from the page's own
 * site is let through: there the player is often what the page is for. */
static const char *const fetch_media_hosts[] = {
	"youtube.com", "youtube-nocookie.com", "googlevideo.com",
	"player.vimeo.com", "vimeo.com", "players.brightcove.net",
	"brightcove.net", "brightcove.com", "brightcovecdn.com",
	"jwplayer.com", "jwpcdn.com", "jwpsrv.com", "jwplatform.com",
	"jwpltx.com", "dailymotion.com", "dmcdn.net", "dmxleo.com",
	"vidible.tv", "connatix.com", "anyclip.com", "primis.tech",
	"aniview.com", "ex.co", "playbuzz.com", "kaltura.com", "kaltura.net",
	"ooyala.com", "jwplayer.net", "springserve.com", "spotxchange.com",
	"vidazoo.com", "minutemedia-prebid.com", "stream.mux.com",
	"wistia.com", "wistia.net", "streamable.com", "twitch.tv",
	NULL
};
static const char *const fetch_media_paths[] = {
	"/hls.js", "/hls.min.js", "/hls.light", "hls.mjs", "/dash.all",
	"dash.mediaplayer", "shaka-player", "/video.js", "/video.min.js",
	"/video.es.js", "videojs", "jwplayer", "/betamax", "mux-player",
	"/plyr.", "mediaelement-and-player", "flowplayer", "/clappr",
	"/videoplayer", "/video-player", "/video_player", "bitmovinplayer",
	"/iframe_api", "/player_api", "www-widgetapi",
	NULL
};
static const char *const fetch_media_exts[] = {
	".m3u8", ".mpd", ".mp4", ".m4s", ".webm", ".m4v", ".mov", ".ogv",
	NULL
};

static bool host_ends(const char *h, size_t hl, const char *b)
{
	size_t bl = strlen(b);
	if (hl < bl || strncasecmp(h + hl - bl, b, bl) != 0)
		return false;
	return hl == bl || h[hl - bl - 1] == '.';
}

/* are both of one site ("av.example.org" and "example.org")? */
static bool fetch_same_site(nsurl *url, nsurl *referer)
{
	lwc_string *a, *b = NULL;
	const char *sa, *sb;
	bool same = false;

	if (referer == NULL)
		return false;
	a = nsurl_get_component(url, NSURL_HOST);
	b = nsurl_get_component(referer, NSURL_HOST);
	if (a != NULL && b != NULL) {
		sa = nspsl_getpublicsuffix(lwc_string_data(a));
		sb = nspsl_getpublicsuffix(lwc_string_data(b));
		same = (sa != NULL && sb != NULL) ? strcasecmp(sa, sb) == 0 :
				a == b;
	}
	if (a != NULL)
		lwc_string_unref(a);
	if (b != NULL)
		lwc_string_unref(b);
	return same;
}

static bool fetch_media_blocked(nsurl *url, nsurl *referer)
{
	lwc_string *host, *path, *rhost = NULL;
	const char *h, *p;
	size_t hl, pl;
	int i;
	bool hit = false;

	if (!nsoption_bool(block_media_players))
		return false;

	path = nsurl_get_component(url, NSURL_PATH);
	if (path != NULL) {
		p = lwc_string_data(path);
		pl = lwc_string_length(path);
		for (i = 0; fetch_media_exts[i] != NULL && !hit; i++) {
			size_t el = strlen(fetch_media_exts[i]);
			hit = pl > el && strncasecmp(p + pl - el,
					fetch_media_exts[i], el) == 0;
		}
		for (i = 0; fetch_media_paths[i] != NULL && !hit; i++)
			hit = strcasestr(p, fetch_media_paths[i]) != NULL &&
				!fetch_same_site(url, referer);
		lwc_string_unref(path);
		if (hit)
			return true;
	}

	host = nsurl_get_component(url, NSURL_HOST);
	if (host == NULL)
		return false;
	h = lwc_string_data(host);
	hl = lwc_string_length(host);
	if (referer != NULL)
		rhost = nsurl_get_component(referer, NSURL_HOST);
	for (i = 0; fetch_media_hosts[i] != NULL && !hit; i++) {
		if (!host_ends(h, hl, fetch_media_hosts[i]))
			continue;
		/* a video site's own pages load its own player */
		hit = rhost == NULL || !host_ends(lwc_string_data(rhost),
				lwc_string_length(rhost), fetch_media_hosts[i]);
	}
	if (rhost != NULL)
		lwc_string_unref(rhost);
	lwc_string_unref(host);
	return hit;
}

/* exported interface documented in content/fetch.h */
void fetch_log_refused(const char *what, nsurl *url)
{
#ifdef __webos__
	/* (Report tells of these: a page may wait for what is refused) */
	char *u = NULL;
	size_t l;

	if (nsurl_get(url, NSURL_SCHEME | NSURL_HOST, &u, &l) == NSERROR_OK)
		fprintf(stderr, "refused %s %.160s\n", what, u);
	free(u);
#endif
}

/* exported interface documented in content/fetch.h */
nserror
fetch_start(nsurl *url,
	    nsurl *referer,
	    fetch_callback callback,
	    void *p,
	    bool only_2xx,
	    const char *post_urlenc,
	    const struct fetch_multipart_data *post_multipart,
	    bool verifiable,
	    bool downgrade_tls,
	    const char *headers[],
	    struct fetch **fetch_out)
{
	struct fetch *fetch;
	lwc_string *scheme;
	bool from_script = fetch_from_script;

	nsurl *script_page = fetch_script_page;

	fetch_from_script = false;
	fetch_script_page = NULL;
	if (!verifiable && fetch_host_blocked(url)) {
		NSLOG(fetch, INFO, "blocked %s", nsurl_access(url));
		fetch_log_refused("ad server", url);
		return NSERROR_NO_FETCH_HANDLER;
	}
	if (!verifiable && fetch_media_blocked(url, referer)) {
		NSLOG(fetch, INFO, "blocked media %s", nsurl_access(url));
		fetch_log_refused("player", url);
		return NSERROR_NO_FETCH_HANDLER;
	}

	fetch = calloc(1, sizeof (*fetch));
	if (fetch == NULL) {
		return NSERROR_NOMEM;
	}

	/* The URL we're fetching must have a scheme */
	scheme = nsurl_get_component(url, NSURL_SCHEME);
	assert(scheme != NULL);

	/* try and obtain a fetcher for this scheme */
	fetch->fetcherd = get_fetcher_for_scheme(scheme);
	lwc_string_unref(scheme);
	if (fetch->fetcherd == -1) {
		free(fetch);
		return NSERROR_NO_FETCH_HANDLER;
	}

	NSLOG(fetch, DEBUG, "fetch %p, url '%s'", fetch, nsurl_access(url));

	/* construct a new fetch structure */
	fetch->callback = callback;
	fetch->url = nsurl_ref(url);
	fetch->verifiable = verifiable;
	fetch->script = from_script;
	fetch->p = p;
	fetch->host = nsurl_get_component(url, NSURL_HOST);

	if (referer != NULL) {
		fetch->referer = nsurl_ref(referer);
	} else if (script_page != NULL) {
		fetch->referer = nsurl_ref(script_page);
	}

	/* try and set up the fetch */
	fetch->fetcher_handle = fetchers[fetch->fetcherd].ops.setup(fetch, url,
						only_2xx, downgrade_tls,
						post_urlenc, post_multipart,
						headers);
	if (fetch->fetcher_handle == NULL) {

		if (fetch->host != NULL)
			lwc_string_unref(fetch->host);

		if (fetch->url != NULL)
			nsurl_unref(fetch->url);

		if (fetch->referer != NULL)
			nsurl_unref(fetch->referer);

		free(fetch);


	/** \todo The fetchers setup should return nserror and that be
	 * passed back rather than assuming a bad url
	 */
		return NSERROR_BAD_URL;
	}

	/* Rah, got it, so ref the fetcher. */
	fetch_ref_fetcher(fetch->fetcherd);

	/* Dump new fetch in the queue. */
	fetch_count_begun++;
	RING_INSERT(queue_ring, fetch);

	/* Ask the queue to run. */
	if (fetch_dispatch_jobs()) {
		NSLOG(fetch, DEBUG, "scheduling poll");
		/* schedule active fetchers to run again in 10ms */
		guit->misc->schedule(10, fetcher_poll, NULL);
	}

	*fetch_out = fetch;
	return NSERROR_OK;
}

/* exported interface documented in content/fetch.h */
void fetch_abort(struct fetch *f)
{
	assert(f);
	f->last_msg = FETCH__INTERNAL_ABORTED;
	NSLOG(fetch, DEBUG,
	      "fetch %p, fetcher %p, url '%s'", f, f->fetcher_handle,
	     nsurl_access(f->url));
	fetchers[f->fetcherd].ops.abort(f->fetcher_handle);
}

/* exported interface documented in content/fetch.h */
void fetch_free(struct fetch *f)
{
	fetch_count_over++;
	if (f->last_msg < FETCH_MIN_FINISHED_MSG) {
		/* We didn't finish, so tell our user that an error occurred */
		fetch_msg msg;

		msg.type = FETCH_ERROR;
		msg.data.error = "FetchFailedToFinish";

		NSLOG(fetch, CRITICAL,
		      "During the fetch of %s, the fetcher did not finish.",
		      nsurl_access(f->url));

		fetch_send_callback(&msg, f);
	}

	NSLOG(fetch, DEBUG,
	      "Freeing fetch %p, fetcher %p",
	      f,
	      f->fetcher_handle);

	fetchers[f->fetcherd].ops.free(f->fetcher_handle);

	fetch_unref_fetcher(f->fetcherd);

	nsurl_unref(f->url);
	if (f->referer != NULL) {
		nsurl_unref(f->referer);
	}
	if (f->host != NULL) {
		lwc_string_unref(f->host);
	}
	free(f);
}



/* exported interface documented in content/fetch.h */
bool fetch_can_fetch(const nsurl *url)
{
	lwc_string *scheme = nsurl_get_component(url, NSURL_SCHEME);
	int fetcherd;

	fetcherd = get_fetcher_for_scheme(scheme);
	lwc_string_unref(scheme);

	if (fetcherd == -1) {
		return false;
	}

	return fetchers[fetcherd].ops.acceptable(url);
}

/* exported interface documented in content/fetch.h */
void fetch_change_callback(struct fetch *fetch,
			   fetch_callback callback,
			   void *p)
{
	assert(fetch);
	fetch->callback = callback;
	fetch->p = p;
}

/* exported interface documented in content/fetch.h */
long fetch_http_code(struct fetch *fetch)
{
	return fetch->http_code;
}


/* exported interface documented in content/fetch.h */
struct fetch_multipart_data *
fetch_multipart_data_clone(const struct fetch_multipart_data *list)
{
	struct fetch_multipart_data *clone, *last = NULL;
	struct fetch_multipart_data *result = NULL;

	for (; list != NULL; list = list->next) {
		clone = calloc(1, sizeof(struct fetch_multipart_data));
		if (clone == NULL) {
			if (result != NULL)
				fetch_multipart_data_destroy(result);

			return NULL;
		}

		clone->file = list->file;

		clone->name = strdup(list->name);
		if (clone->name == NULL) {
			free(clone);
			if (result != NULL)
				fetch_multipart_data_destroy(result);

			return NULL;
		}

		clone->value = strdup(list->value);
		if (clone->value == NULL) {
			free(clone->name);
			free(clone);
			if (result != NULL)
				fetch_multipart_data_destroy(result);

			return NULL;
		}

		if (clone->file) {
			clone->rawfile = strdup(list->rawfile);
			if (clone->rawfile == NULL) {
				free(clone->value);
				free(clone->name);
				free(clone);
				if (result != NULL)
					fetch_multipart_data_destroy(result);

				return NULL;
			}
		} else {
			clone->rawfile = NULL;
		}

		clone->whole = list->whole;
		if (list->mime != NULL)
			clone->mime = strdup(list->mime);
		if (list->bytes != NULL) {
			clone->bytes = malloc(list->bytes_len + 1);
			if (clone->bytes == NULL) {
				clone->next = NULL;
				fetch_multipart_data_destroy(clone);
				fetch_multipart_data_destroy(result);
				return NULL;
			}
			memcpy(clone->bytes, list->bytes, list->bytes_len);
			clone->bytes_len = list->bytes_len;
		}

		clone->next = NULL;

		if (result == NULL)
			result = clone;
		else
			last->next = clone;

		last = clone;
	}

	return result;
}


/* exported interface documented in content/fetch.h */
const char *
fetch_multipart_data_find(const struct fetch_multipart_data *list,
			  const char *name)
{
	while (list != NULL) {
		if (strcmp(list->name, name) == 0) {
			return list->value;
		}
		list = list->next;
	}

	return NULL;
}


/* exported interface documented in content/fetch.h */
void fetch_multipart_data_destroy(struct fetch_multipart_data *list)
{
	struct fetch_multipart_data *next;

	for (; list != NULL; list = next) {
		next = list->next;
		free(list->name);
		free(list->value);
		if (list->file) {
			NSLOG(fetch, DEBUG,
			      "Freeing rawfile: %s", list->rawfile);
			free(list->rawfile);
		}
		free(list->mime);
		free(list->bytes);
		free(list);
	}
}


/* exported interface documented in content/fetch.h */
nserror
fetch_multipart_data_new_kv(struct fetch_multipart_data **list,
			    const char *name,
			    const char *value)
{
	struct fetch_multipart_data *newdata;

	assert(list);

	newdata = calloc(sizeof(*newdata), 1);

	if (newdata == NULL) {
		return NSERROR_NOMEM;
	}

	newdata->name = strdup(name);
	if (newdata->name == NULL) {
		free(newdata);
		return NSERROR_NOMEM;
	}

	newdata->value = strdup(value);
	if (newdata->value == NULL) {
		free(newdata->name);
		free(newdata);
		return NSERROR_NOMEM;
	}

	newdata->next = *list;
	*list = newdata;

	return NSERROR_OK;
}


/* exported interface documented in content/fetch.h */
void
fetch_send_callback(const fetch_msg *msg, struct fetch *fetch)
{
	/* Bump the last_msg to the greatest seen msg */
	if (msg->type > fetch->last_msg)
		fetch->last_msg = msg->type;
	fetch->callback(msg, fetch->p);
}


/* exported interface documented in content/fetch.h */
void fetch_remove_from_queues(struct fetch *fetch)
{
	int all_active;
	int all_queued;

	NSLOG(fetch, DEBUG,
	      "Fetch %p, fetcher %p can be freed",
	      fetch,
	      fetch->fetcher_handle);

	/* Go ahead and free the fetch properly now */
	if (fetch->fetch_is_active) {
		RING_REMOVE(fetch_ring, fetch);
	} else {
		RING_REMOVE(queue_ring, fetch);
	}


	RING_GETSIZE(struct fetch, fetch_ring, all_active);
	RING_GETSIZE(struct fetch, queue_ring, all_queued);

	NSLOG(fetch, DEBUG, "Fetch ring is now %d elements.", all_active);
	NSLOG(fetch, DEBUG, "Queue ring is now %d elements.", all_queued);
}


/* exported interface documented in content/fetch.h */
void fetch_set_http_code(struct fetch *fetch, long http_code)
{
	NSLOG(fetch, DEBUG, "Setting HTTP code to %ld", http_code);

	fetch->http_code = http_code;
}


/* exported interface documented in content/fetch.h */
void fetch_set_cookie(struct fetch *fetch, const char *data)
{
	assert(fetch && data);

	/* If the fetch is unverifiable err on the side of caution and
	 * do not set the cookie */

	if (fetch->verifiable) {
		/* If the transaction's verifiable, we don't require
		 * that the request uri and the parent domain match,
		 * so don't pass in any referer/parent in this case. */
		urldb_set_cookie(data, fetch->url, NULL);
	} else if (fetch->referer != NULL) {
		/* Permit the cookie to be set if the fetch is unverifiable
		 * and the fetch URI domain matches the referer. */
		/** \todo Long-term, this needs to be replaced with a
		 * comparison against the origin fetch URI. In the case
		 * where a nested object requests a fetch, the origin URI
		 * is the nested object's parent URI, whereas the referer
		 * for the fetch will be the nested object's URI. */
		urldb_set_cookie(data, fetch->url, fetch->referer);
	}
}
