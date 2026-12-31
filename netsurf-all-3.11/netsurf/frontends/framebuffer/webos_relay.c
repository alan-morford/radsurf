/*
 * Copyright 2026 Alan Morford
 *
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 */

/** \file
 * Streams in pieces (HLS, RFC 8216) for webOS's Video Player.
 *
 * The player cannot follow a playlist, but it plays the pieces joined.  This
 * fetches them and serves them as one endless MP4 on the loopback address,
 * under a name nobody can guess.  Nothing is decoded: frames are taken out
 * of the pieces (MPEG-TS, MP4 or bare AAC) and put in fragments with video
 * and sound together.  At most two pieces of a stream are held.  Sound in
 * pieces of MP3 is one MP3 again when they are joined.
 *
 * The player's demuxer is old: it goes by the frames' lengths, not by the
 * fragments' times, and takes the place of a second track in a fragment to
 * be where the first one ended.  In MPEG-TS it knows no time at all (its
 * clock stands still), which is why only what cannot be taken apart here is
 * passed on as that.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include "utils/errors.h"
#include "utils/nsurl.h"
#include <nsutils/time.h>
#include "content/fetch.h"

#include "framebuffer/gui.h"
#include "framebuffer/schedule.h"
#include "framebuffer/webos.h"

#define LIST_MAX (4 * 1024 * 1024)	/* a playlist's bytes */
#define PIECE_MAX (24 * 1024 * 1024)
#define PIECES_MAX 20000
#define START_MS 25000		/* to the first piece */
#define IDLE_MS 600000		/* nobody asks any more */
#define TS 188
#define TSMASK ((UINT64_C(1) << 33) - 1)

/** something being fetched into memory */
struct load {
	struct fetch *f;
	nsurl *url;
	uint8_t *buf;
	size_t len, size, max;
	uint64_t from, want;	/* part asked for; want 0: all of it */
	uint64_t skip;		/* of a server that ignores ranges */
	int redirects, tries;
	bool done, failed;
	long code;
	void (*over)(struct load *l);
};

struct piece {
	char *url;
	uint64_t from, want;
	double dur;
	uint64_t seq;
	int map, key;		/* in maps, keys; -1 none */
	bool jump;		/* the timeline breaks before it */
	uint8_t iv[16];
	bool has_iv;
};

struct part {
	char *url;
	uint64_t from, want;
	double dur;		/* of the pieces using it */
};

struct list {
	struct piece *p;
	int n, room;
	struct part *maps;
	int nmaps;
	char **keys;
	int nkeys;
	double target;
	bool ended, locked;
};

/** a frame of video or of sound in a piece of MP4 */
struct frame {
	uint32_t at, size;
	int64_t dts;		/* 90 kHz, as sent */
	int32_t cts;
	bool sound, key;
};

/** what the player is told of the video or of the sound */
struct codec {
	uint8_t *stsd;		/* the box, whole; NULL: there is none */
	size_t len;
	int w, h;
};

struct slot {
	struct load l;
	int state;		/* 0 empty, 2 loading, 3 loaded, 4 ready */
	struct piece p;		/* (its url is not kept) */
	struct frame *fr;
	int nfr, fr_at;
};

/** what the head of an MP4 says of a track */
struct track {
	uint32_t id, scale;
	int64_t shift;		/* of its edit list, in its scale */
	uint32_t dur, size, flags;	/* defaults */
	bool sound;
	uint64_t end;		/* where its last fragment ended */
};

/** a playlist being followed: the video (with its sound), or the sound alone */
struct stream {
	nsurl *url;		/* NULL: there is none */
	struct list list;
	struct load pl, map, key;
	char *key_url;		/* of what key holds or is getting */
	int map_use;
	bool head;		/* map is read */
	struct track trk[4];
	int ntrk;
	uint64_t next;		/* sequence number to load next */
	uint64_t at;		/* when the playlist was asked for */
	struct slot s[2];	/* s[0] is being sent */
	bool timed;
	double out;		/* seconds: where the next piece starts */
	int64_t off;		/* added to every time, 90 kHz */
};

static struct {
	bool on, started, sent_any;
	bool want_sound;	/* there need not be a video */
	bool raw;		/* TS is passed on as it is */
	bool mp3;		/* (raw:) not TS, but MP3 */
	void (*ready)(const char *url, const char *why);
	nsurl *referer;
	struct stream v, a;	/* (sound alone is v) */
	bool master_done;
	size_t sent;		/* of the piece, or of mux */
	int lfd, fd;
	char name[40], req[2048];
	size_t req_len;
	bool answered;
	uint64_t idle_since;
	uint8_t cc[8192];	/* raw: last counter sent by PID; 0x80 none */
	struct codec vc, ac;
	uint8_t *mux;		/* on its way out */
	size_t mux_len, mux_size;
	bool head_sent;
	bool based;
	int64_t base;		/* the first frame's time */
	int64_t end[2];		/* video, sound: where the last frame sent ends */
	int64_t last[2];	/* its length */
	uint32_t fragment;
} R = { .lfd = -1, .fd = -1 };

static void relay_step(void *p);
static void relay_pump(void);

/* ---- fetching ---- */

static void load_drop(struct load *l)
{
	if (l->f != NULL)
		fetch_abort(l->f);
	if (l->url != NULL)
		nsurl_unref(l->url);
	free(l->buf);
	memset(l, 0, sizeof *l);
}

static void load_cb(const fetch_msg *msg, void *p);

static bool load_go(struct load *l)
{
	char range[80];
	const char *hdrs[] = { "Accept: */*", NULL, NULL };
	nsurl *ref = NULL;
	nserror err;

	if (l->want != 0) {
		snprintf(range, sizeof range, "Range: bytes=%llu-%llu",
			(unsigned long long) l->from,
			(unsigned long long) (l->from + l->want - 1));
		hdrs[1] = range;
	}
	l->len = 0;
	l->skip = 0;
	l->code = 0;
	/* another site learns only which site the page is on */
	if (R.referer != NULL) {
		if (nsurl_compare(R.referer, l->url, NSURL_SCHEME |
				NSURL_HOST | NSURL_PORT))
			ref = nsurl_ref(R.referer);
		else if (strncmp(nsurl_access(R.referer), "https:", 6) != 0 ||
			 strncmp(nsurl_access(l->url), "https:", 6) == 0) {
			nsurl *root;
			if (nsurl_join(R.referer, "/", &root) == NSERROR_OK)
				ref = root;
		}
	}
	err = fetch_start(l->url, ref, load_cb, l, false, NULL, NULL, true,
			false, hdrs, &l->f);
	if (ref != NULL)
		nsurl_unref(ref);
	return err == NSERROR_OK;
}

static bool load_start(struct load *l, const char *url, uint64_t from,
		uint64_t want, size_t max, void (*over)(struct load *l))
{
	load_drop(l);
	if (nsurl_create(url, &l->url) != NSERROR_OK)
		return false;
	l->from = from;
	l->want = want;
	l->max = max;
	l->over = over;
	return load_go(l);
}

static void load_again(void *p)
{
	struct load *l = p;

	if (R.on && l->url != NULL && l->f == NULL && !l->done &&
	    !load_go(l)) {
		l->failed = true;
		l->over(l);
	}
}

static void load_over(struct load *l, bool ok)
{
	if (!ok && ++l->tries < 3 && l->code != 403 && l->code != 404 &&
	    l->code != 410 && l->len < l->max) {
		framebuffer_schedule(700 * l->tries, load_again, l);
		return;
	}
	l->done = ok;
	l->failed = !ok;
	l->over(l);
}

static void load_cb(const fetch_msg *msg, void *p)
{
	struct load *l = p;
	nsurl *next;

	if (l->f == NULL)
		return;
	switch (msg->type) {
	case FETCH_HEADER:
		l->code = fetch_http_code(l->f);
		break;
	case FETCH_DATA: {
		const uint8_t *b = msg->data.header_or_data.buf;
		size_t n = msg->data.header_or_data.len;

		l->code = fetch_http_code(l->f);
		if (l->code >= 400)
			break;
		if (l->want != 0) {
			if (l->code == 200 && l->skip < l->from) {
				uint64_t k = l->from - l->skip;
				if (k > n)
					k = n;
				l->skip += k;
				b += k;
				n -= (size_t) k;
			}
			if (n > l->want - l->len)
				n = (size_t) (l->want - l->len);
		}
		if (n == 0)
			break;
		if (l->len + n > l->max) {
			fetch_abort(l->f);
			l->f = NULL;
			l->len = l->max;
			load_over(l, false);
			break;
		}
		if (l->len + n > l->size) {
			size_t size = l->want != 0 ? (size_t) l->want :
				l->size + l->size / 2 + n + 65536;
			uint8_t *nb;
			if (size > l->max)
				size = l->max;
			nb = realloc(l->buf, size);
			if (nb == NULL) {
				fetch_abort(l->f);
				l->f = NULL;
				l->len = l->max;
				load_over(l, false);
				break;
			}
			l->buf = nb;
			l->size = size;
		}
		memcpy(l->buf + l->len, b, n);
		l->len += n;
		if (l->want != 0 && l->len == l->want && l->code == 200) {
			fetch_abort(l->f);	/* the rest is not wanted */
			l->f = NULL;
			load_over(l, true);
		}
		break;
	}
	case FETCH_FINISHED:
		l->code = fetch_http_code(l->f);
		l->f = NULL;	/* frees itself */
		load_over(l, l->code < 400 && l->len > 0 &&
				(l->want == 0 || l->len == l->want));
		break;
	case FETCH_REDIRECT:
		fetch_abort(l->f);
		l->f = NULL;
		if (++l->redirects > 10 || nsurl_join(l->url,
				msg->data.redirect, &next) != NSERROR_OK) {
			l->tries = 9;
			load_over(l, false);
			break;
		}
		nsurl_unref(l->url);
		l->url = next;
		if (!load_go(l))
			load_over(l, false);
		break;
	case FETCH_PROGRESS:
	case FETCH_CERTS:
		break;
	default:
		if (msg->type != FETCH_ERROR && msg->type != FETCH_TIMEDOUT)
			fetch_abort(l->f);
		l->f = NULL;
		load_over(l, false);
		break;
	}
}

/* ---- stopping ---- */

static void list_free(struct list *l)
{
	int i;

	for (i = 0; i < l->n; i++)
		free(l->p[i].url);
	for (i = 0; i < l->nmaps; i++)
		free(l->maps[i].url);
	for (i = 0; i < l->nkeys; i++)
		free(l->keys[i]);
	free(l->p);
	free(l->maps);
	free(l->keys);
	memset(l, 0, sizeof *l);
}

static void relay_timeout(void *p);

static void slot_empty(struct slot *s)
{
	framebuffer_schedule(-1, load_again, &s->l);
	load_drop(&s->l);
	free(s->fr);
	memset(s, 0, sizeof *s);
}

static void stream_free(struct stream *t)
{
	struct load *all[] = { &t->pl, &t->map, &t->key };
	unsigned int i;

	for (i = 0; i < 3; i++) {
		framebuffer_schedule(-1, load_again, all[i]);
		load_drop(all[i]);
	}
	slot_empty(&t->s[0]);
	slot_empty(&t->s[1]);
	list_free(&t->list);
	free(t->key_url);
	if (t->url != NULL)
		nsurl_unref(t->url);
	memset(t, 0, sizeof *t);
}

/* exported interface documented in webos.h */
void webos_relay_stop(void)
{
	if (!R.on)
		return;
	framebuffer_schedule(-1, relay_step, NULL);
	framebuffer_schedule(-1, relay_timeout, NULL);
	stream_free(&R.v);
	stream_free(&R.a);
	free(R.mux);
	free(R.vc.stsd);
	free(R.ac.stsd);
	if (R.fd >= 0)
		close(R.fd);
	if (R.lfd >= 0)
		close(R.lfd);
	if (R.referer != NULL)
		nsurl_unref(R.referer);
	memset(&R, 0, sizeof R);
	R.fd = R.lfd = -1;
}

/* no good; said once, before the player is asked */
static void relay_fail(const char *why)
{
	void (*ready)(const char *, const char *) = R.started ? NULL : R.ready;

	fprintf(stderr, "relay: %s\n", why);
	webos_relay_stop();
	if (ready != NULL)
		ready(NULL, why);
}

static void relay_timeout(void *p)
{
	(void) p;
	if (R.on && !R.started)
		relay_fail("Stream isn't answering");
}

/* ---- playlists ---- */

/* value of an attribute in a tag's list */
static bool attr(const char *s, const char *name, char *out, size_t size)
{
	size_t n = strlen(name), o = 0;

	while (*s != 0) {
		const char *k = s;
		bool hit, quoted;

		while (*s != 0 && *s != '=')
			s++;
		if (*s == 0)
			return false;
		while (*k == ' ')
			k++;
		hit = (size_t) (s - k) == n && memcmp(k, name, n) == 0;
		s++;
		quoted = *s == '"';
		if (quoted)
			s++;
		while (*s != 0 && *s != (quoted ? '"' : ',')) {
			if (hit && o + 1 < size)
				out[o++] = *s;
			s++;
		}
		if (hit) {
			out[o] = 0;
			return true;
		}
		while (*s != 0 && *s != ',')
			s++;
		if (*s == ',')
			s++;
	}
	return false;
}

static char *absolute(nsurl *base, const char *rel)
{
	nsurl *u;
	char *s;

	if (nsurl_join(base, rel, &u) != NSERROR_OK)
		return NULL;
	s = strncmp(nsurl_access(u), "http", 4) == 0 ?
		strdup(nsurl_access(u)) : NULL;
	nsurl_unref(u);
	return s;
}

/* the next line, ended and without spaces at its end */
static char *line_of(char **at)
{
	char *s = *at, *e;

	if (*s == 0)
		return NULL;
	e = s + strcspn(s, "\r\n");
	*at = e + strspn(e, "\r\n");
	*e = 0;
	while (e > s && (e[-1] == ' ' || e[-1] == '\t'))
		*--e = 0;
	return s;
}

/* whether the player can show what CODECS names; why not */
static const char *codecs_bad(const char *c)
{
	static const char *const no[] = { "hvc1", "hev1", "dvh", "av01",
		"vp09", "ac-3", "ec-3", "fLaC", "Opus", NULL };
	const char *a = strstr(c, "avc");
	int i;

	for (i = 0; no[i] != NULL; i++)
		if (strstr(c, no[i]) != NULL)
			return "Can't play this video format";
	if (a == NULL && *c != 0 && !R.want_sound)
		return "Can't play this video format";	/* sound only */
	/* (avc1.64001f; an old way is avc1.100.31) */
	if (a != NULL && strlen(a) >= 11 && a[4] == '.' &&
	    strspn(a + 5, "0123456789abcdefABCDEF") >= 6 &&
	    strtol((char[3]) { a[9], a[10], 0 }, NULL, 16) >= 50)
		return "Video too heavy for tablet";
	return NULL;
}

/** a sound stream of its own a master playlist names */
struct sound {
	char group[80], uri[1200];
	bool def;
};
#define SOUNDS 24

/* the variant nearest to 480 lines; *sound: its sound, if that is apart */
static char *master_pick(char *text, nsurl *base, const char **why,
		char **sound)
{
	struct sound *snd = calloc(SOUNDS, sizeof *snd);
	char group[80] = "", best_group[80] = "";
	int nsnd = 0, i, use = -1;
	char *at = text, *s, v[300], best[2048] = "";
	double score = 1e12;
	bool take = false;
	double mine = 0;

	*why = "No playable video found";
	while ((s = line_of(&at)) != NULL) {
		if (strncmp(s, "#EXT-X-MEDIA:", 13) == 0) {
			struct sound *n = &snd[nsnd];

			if (snd == NULL || nsnd == SOUNDS ||
			    !attr(s + 13, "TYPE", v, sizeof v) ||
			    strcmp(v, "AUDIO") != 0 ||
			    !attr(s + 13, "GROUP-ID", n->group,
					sizeof n->group))
				continue;
			n->uri[0] = 0;	/* (none: it is with the video) */
			attr(s + 13, "URI", n->uri, sizeof n->uri);
			n->def = attr(s + 13, "DEFAULT", v, sizeof v) &&
				strcmp(v, "YES") == 0;
			nsnd++;
		} else if (strncmp(s, "#EXT-X-STREAM-INF:", 18) == 0) {
			const char *bad, *a = s + 18;
			int w = 0, h = 0;

			take = true;
			mine = 0;
			if (!attr(a, "AUDIO", group, sizeof group))
				group[0] = 0;
			if (attr(a, "CODECS", v, sizeof v) &&
			    (bad = codecs_bad(v)) != NULL) {
				*why = bad;
				take = false;
			}
			if (attr(a, "RESOLUTION", v, sizeof v) &&
			    sscanf(v, "%dx%d", &w, &h) == 2) {
				if (w < h)
					h = w;
				mine = h > 480 ? h - 480 : 480 - h;
				if (h > 720)
					mine += 1000;
			} else if (attr(a, "BANDWIDTH", v, sizeof v)) {
				mine = 100 + (atof(v) > 1.2e6 ?
					atof(v) - 1.2e6 : 1.2e6 - atof(v)) /
					3000;
			}
			if (attr(a, "FRAME-RATE", v, sizeof v) &&
			    atof(v) > 31)
				mine += 200;
			/* only the sound is wanted: the lightest */
			if (R.want_sound && attr(a, "BANDWIDTH", v,
					sizeof v))
				mine = atof(v) < 48000 ? 1e9 :
					atof(v) / 1000;
			/* (of two alike, the lighter) */
			if (attr(a, "BANDWIDTH", v, sizeof v))
				mine += atof(v) / 1e8;
		} else if (*s != 0 && *s != '#') {
			if (take && mine < score && strlen(s) < sizeof best) {
				score = mine;
				strcpy(best, s);
				strcpy(best_group, group);
			}
			take = false;
		}
	}
	*sound = NULL;
	if (best_group[0] != 0) {
		for (i = 0; i < nsnd; i++)
			if (strcmp(snd[i].group, best_group) == 0 &&
			    (use < 0 || (snd[i].def && !snd[use].def)))
				use = i;
		if (use >= 0 && snd[use].uri[0] != 0 && best[0] != 0)
			*sound = absolute(base, snd[use].uri);
	}
	free(snd);
	return best[0] != 0 ? absolute(base, best) : NULL;
}

static void byterange(const char *s, uint64_t *from, uint64_t *want,
		uint64_t after)
{
	char *e;

	*want = strtoull(s, &e, 10);
	*from = *e == '@' ? strtoull(e + 1, NULL, 10) : after;
}

static bool list_parse(char *text, nsurl *base, struct list *l)
{
	char *at = text, *s, v[2048];
	double dur = 0;
	uint64_t seq = 0, from = 0, want = 0, after = 0;
	bool jump = false, gap = false, has_iv = false;
	int map = -1, key = -1, i;
	uint8_t iv[16];

	memset(l, 0, sizeof *l);
	l->target = 6;
	while ((s = line_of(&at)) != NULL) {
		if (strncmp(s, "#EXTINF:", 8) == 0) {
			dur = atof(s + 8);
			if (!(dur > 0 && dur < 3600))
				dur = 0;
		} else if (strncmp(s, "#EXT-X-TARGETDURATION:", 22) == 0) {
			l->target = atof(s + 22);
			if (!(l->target >= 1 && l->target <= 60))
				l->target = 6;
		} else if (strncmp(s, "#EXT-X-MEDIA-SEQUENCE:", 22) == 0) {
			seq = strtoull(s + 22, NULL, 10);
		} else if (strncmp(s, "#EXT-X-BYTERANGE:", 17) == 0) {
			byterange(s + 17, &from, &want, after);
		} else if (strcmp(s, "#EXT-X-DISCONTINUITY") == 0) {
			jump = true;
		} else if (strcmp(s, "#EXT-X-GAP") == 0) {
			gap = true;
		} else if (strcmp(s, "#EXT-X-ENDLIST") == 0) {
			l->ended = true;
		} else if (strncmp(s, "#EXT-X-KEY:", 11) == 0) {
			char *u, **nk;

			key = -1;
			has_iv = false;
			if (!attr(s + 11, "METHOD", v, sizeof v) ||
			    strcmp(v, "NONE") == 0)
				continue;
			if (strcmp(v, "AES-128") != 0 ||
			    (attr(s + 11, "KEYFORMAT", v, sizeof v) &&
			     strcmp(v, "identity") != 0) ||
			    !attr(s + 11, "URI", v, sizeof v) ||
			    (u = absolute(base, v)) == NULL) {
				l->locked = true;
				return false;
			}
			for (i = 0; i < l->nkeys; i++)
				if (strcmp(l->keys[i], u) == 0)
					break;
			if (i < l->nkeys) {
				free(u);
			} else {
				nk = realloc(l->keys, (i + 1) * sizeof *nk);
				if (nk == NULL) {
					free(u);
					return false;
				}
				l->keys = nk;
				l->keys[l->nkeys++] = u;
			}
			key = i;
			if (attr(s + 11, "IV", v, sizeof v) &&
			    strlen(v) == 34) {
				has_iv = true;
				for (i = 0; i < 16; i++)
					iv[i] = strtol((char[3]) { v[2 + i * 2],
						v[3 + i * 2], 0 }, NULL, 16);
			}
		} else if (strncmp(s, "#EXT-X-MAP:", 11) == 0) {
			struct part m = { 0 }, *nm;

			if (!attr(s + 11, "URI", v, sizeof v) ||
			    (m.url = absolute(base, v)) == NULL)
				return false;
			if (attr(s + 11, "BYTERANGE", v, sizeof v))
				byterange(v, &m.from, &m.want, 0);
			for (i = 0; i < l->nmaps; i++)
				if (strcmp(l->maps[i].url, m.url) == 0 &&
				    l->maps[i].from == m.from)
					break;
			if (i < l->nmaps) {
				free(m.url);
			} else {
				nm = realloc(l->maps, (i + 1) * sizeof *nm);
				if (nm == NULL) {
					free(m.url);
					return false;
				}
				l->maps = nm;
				l->maps[l->nmaps++] = m;
			}
			map = i;
		} else if (*s != 0 && *s != '#') {
			struct piece *p;

			if (l->n == l->room) {
				int room = l->room * 2 + 64;
				p = realloc(l->p, room * sizeof *p);
				if (p == NULL || l->n >= PIECES_MAX) {
					if (p != NULL)
						l->p = p;
					return false;
				}
				l->p = p;
				l->room = room;
			}
			p = &l->p[l->n];
			memset(p, 0, sizeof *p);
			p->seq = seq++;
			after = from + want;
			if (!gap && (p->url = absolute(base, s)) != NULL) {
				p->from = from;
				p->want = want;
				p->dur = dur;
				p->map = map;
				p->key = key;
				p->jump = jump;
				p->has_iv = has_iv;
				if (has_iv)
					memcpy(p->iv, iv, 16);
				if (map >= 0)
					l->maps[map].dur += dur;
				l->n++;
				jump = false;
			}
			gap = false;
			from = want = 0;
		}
	}
	return l->n > 0;
}

/* ---- the pieces' times ---- */

static uint64_t pts_get(const uint8_t *p)
{
	return (uint64_t) (p[0] >> 1 & 7) << 30 | (uint64_t) p[1] << 22 |
		(uint64_t) (p[2] >> 1) << 15 | (uint64_t) p[3] << 7 | p[4] >> 1;
}

static void pts_put(uint8_t *p, uint64_t t)
{
	p[0] = (p[0] & 0xf1) | (uint8_t) (t >> 30 & 7) << 1;
	p[1] = (uint8_t) (t >> 22);
	p[2] = (uint8_t) (t >> 15 << 1) | 1;
	p[3] = (uint8_t) (t >> 7);
	p[4] = (uint8_t) (t << 1) | 1;
}

/* one packet: its clock and stamps are read (add NULL) or moved on */
static void ts_packet(uint8_t *k, const int64_t *add, uint64_t *first)
{
	int at = 4;
	uint64_t t;

	if (k[3] & 0x20) {
		if (k[4] >= 7 && (k[5] & 0x10)) {
			t = (uint64_t) k[6] << 25 | k[7] << 17 | k[8] << 9 |
				k[9] << 1 | k[10] >> 7;
			if (add == NULL) {
				if (t < *first)
					*first = t;
			} else {
				t = (t + (uint64_t) *add) & TSMASK;
				k[6] = (uint8_t) (t >> 25);
				k[7] = (uint8_t) (t >> 17);
				k[8] = (uint8_t) (t >> 9);
				k[9] = (uint8_t) (t >> 1);
				k[10] = (k[10] & 0x7f) | (uint8_t) (t & 1) << 7;
			}
		}
		at += 1 + k[4];
	}
	if (!(k[3] & 0x10) || !(k[1] & 0x40) || at + 19 > TS ||
	    k[at] != 0 || k[at + 1] != 0 || k[at + 2] != 1 ||
	    (k[at + 3] & 0xe0) == 0xa0 || k[at + 3] < 0xbd ||
	    k[at + 3] == 0xbe || k[at + 3] == 0xbf || k[at + 3] >= 0xf0)
		return;
	for (int i = 0; i < 2; i++) {
		if (!(k[at + 7] & (0x80 >> i)))
			break;
		t = pts_get(k + at + 9 + 5 * i);
		if (add == NULL) {
			if (t < *first)
				*first = t;
		} else {
			pts_put(k + at + 9 + 5 * i,
				(t + (uint64_t) *add) & TSMASK);
		}
	}
}

/* the kinds of stream in a program map: why the player cannot show them */
static const char *ts_bad(const uint8_t *k)
{
	int at = 4, n, end;

	if (!(k[1] & 0x40) || !(k[3] & 0x10))
		return NULL;
	if (k[3] & 0x20)
		at += 1 + k[4];
	if (at >= TS)
		return NULL;
	at += 1 + k[at];
	if (at + 12 > TS || k[at] != 2)
		return NULL;
	end = at + 3 + ((k[at + 1] & 15) << 8 | k[at + 2]) - 4;
	n = at + 12 + ((k[at + 10] & 15) << 8 | k[at + 11]);
	while (n + 5 <= end && n + 5 <= TS) {
		if (k[n] == 0x24)
			return "Can't play this video format";
		if (k[n] == 0xdb || k[n] == 0xcf)
			return "Video is copy-protected";
		n += 5 + ((k[n + 3] & 15) << 8 | k[n + 4]);
	}
	return NULL;
}

/* whether a piece that would start at at (seconds) does not follow */
static bool time_breaks(struct stream *t, double at, bool jump)
{
	return !t->timed || jump || at < t->out - 10 || at > t->out + 10;
}

static const char *ts_fix(uint8_t *b, size_t *len, const struct piece *p)
{
	size_t i, n = *len - *len % TS;
	uint64_t first = UINT64_MAX;
	uint8_t seen[8192 / 8];
	uint8_t add[8192];
	const char *bad;
	double at;

	if (n == 0 || b[0] != 0x47)
		return "Can't play this stream yet";
	*len = n;
	for (i = 0; i < n; i += TS) {
		if (b[i] != 0x47)
			return "Can't play this stream yet";
		/* (the first clock and stamps are near the start) */
		if (i < 2000 * TS || first == UINT64_MAX)
			ts_packet(b + i, NULL, &first);
		if (i < 200 * TS && (b[i + 1] & 0x1f) + b[i + 2] != 0 &&
		    (bad = ts_bad(b + i)) != NULL)
			return bad;
	}
	if (first == UINT64_MAX)
		first = 0;
	at = ((first + (uint64_t) R.v.off) & TSMASK) / 90000.0;
	if (time_breaks(&R.v, at, p->jump)) {
		if (!R.v.timed)
			R.v.out = 1;
		R.v.off = (int64_t) (R.v.out * 90000) - (int64_t) first;
		at = R.v.out;
	}
	R.v.timed = true;
	R.v.out = at + p->dur;
	/* counters go on across the join, or the player drops the start */
	memset(seen, 0, sizeof seen);
	for (i = 0; i < n; i += TS) {
		uint8_t *k = b + i;
		int pid = (k[1] & 0x1f) << 8 | k[2], c = k[3] & 15;

		ts_packet(k, &R.v.off, NULL);
		if (pid == 0x1fff)
			continue;
		if (!(seen[pid / 8] & 1 << pid % 8)) {
			seen[pid / 8] |= 1 << pid % 8;
			add[pid] = R.cc[pid] & 0x80 ? 0 :
				(R.cc[pid] + (k[3] & 0x10 ? 1 : 0) - c) & 15;
		}
		c = (c + add[pid]) & 15;
		k[3] = (k[3] & 0xf0) | c;
		R.cc[pid] = c;
	}
	return NULL;
}

/* ---- taking the pieces apart ---- */

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t) p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static uint64_t rd64(const uint8_t *p)
{
	return (uint64_t) rd32(p) << 32 | rd32(p + 4);
}

/* the next box called name in [b, e) or NULL; *n its size, at least min */
static const uint8_t *box(const uint8_t *b, const uint8_t *e,
		const char *name, size_t min, size_t *n)
{
	while (b != NULL && e - b >= 8) {
		size_t s = rd32(b);

		if (s == 0)
			s = (size_t) (e - b);
		if (s < 8 || s > (size_t) (e - b))
			return NULL;	/* (64-bit sizes: not in pieces) */
		if (memcmp(b + 4, name, 4) == 0 && s >= min) {
			*n = s;
			return b;
		}
		b += s;
	}
	return NULL;
}

/* a box in a box in a box: path of names, four letters each */
static const uint8_t *box_in(const uint8_t *b, size_t bn, const char *path,
		size_t min, size_t *n)
{
	const uint8_t *e = b + bn;

	b += 8;
	for (; *path != 0; path += 4) {
		b = box(b, e, path, path[4] == 0 ? min : 8, n);
		if (b == NULL)
			return NULL;
		if (path[4] != 0) {
			e = b + *n;
			b += 8;
		}
	}
	return b;
}

static void wr32(uint8_t *p, uint32_t v)
{
	p[0] = v >> 24;
	p[1] = v >> 16;
	p[2] = v >> 8;
	p[3] = v;
}

/* keeps the description of a track from an MP4's head */
static bool codec_copy(struct codec *c, const uint8_t *stsd, size_t n,
		bool sound)
{
	/* (its first entry begins at 16) */
	if (n < (sound ? 52 : 102) || (sound ?
	    memcmp(stsd + 20, "mp4a", 4) != 0 :
	    memcmp(stsd + 20, "avc", 3) != 0))
		return false;
	c->stsd = malloc(n);
	if (c->stsd == NULL)
		return false;
	memcpy(c->stsd, stsd, n);
	wr32(c->stsd, (uint32_t) n);
	c->len = n;
	if (!sound) {
		c->w = stsd[48] << 8 | stsd[49];
		c->h = stsd[50] << 8 | stsd[51];
	}
	return true;
}

/* the tracks of a stream, from its head */
static bool mp4_head(struct stream *t)
{
	const uint8_t *b = t->map.buf, *moov, *k, *h, *x;
	size_t n, kn, hn, xn;

	t->ntrk = 0;
	moov = box(b, b + t->map.len, "moov", 8, &n);
	if (moov == NULL)
		return false;
	for (k = box(moov + 8, moov + n, "trak", 8, &kn);
	     k != NULL && t->ntrk < 4;
	     k = box(k + kn, moov + n, "trak", 8, &kn)) {
		struct track *o = &t->trk[t->ntrk];
		bool sound;

		memset(o, 0, sizeof *o);
		h = box_in(k, kn, "tkhd", 32, &hn);
		if (h == NULL)
			continue;
		o->id = rd32(h + (h[8] == 1 ? 28 : 20));
		h = box_in(k, kn, "mdiamdhd", 32, &hn);
		if (h == NULL)
			continue;
		o->scale = rd32(h + (h[8] == 1 ? 28 : 20));
		h = box_in(k, kn, "mdiahdlr", 20, &hn);
		if (h == NULL || o->scale == 0)
			continue;
		sound = memcmp(h + 16, "soun", 4) == 0;
		if (!sound && memcmp(h + 16, "vide", 4) != 0)
			continue;
		if (!sound && t == &R.a)
			continue;
		h = box_in(k, kn, "mdiaminfstblstsd", 24, &hn);
		if (h == NULL)
			continue;
		if ((sound ? R.ac.stsd : R.vc.stsd) != NULL ||
		    !codec_copy(sound ? &R.ac : &R.vc, h, hn, sound))
			continue;
		o->sound = sound;
		h = box_in(k, kn, "edtselst", 28, &hn);
		if (h != NULL) {
			int e, ne = (int) rd32(h + 12), es = h[8] ? 20 : 12;
			for (e = 0; e < ne && 16 + (size_t) (e + 1) *
					(size_t) es <= hn; e++) {
				const uint8_t *q = h + 16 + e * es;
				int64_t m = h[8] ? (int64_t) rd64(q + 8) :
					(int32_t) rd32(q + 4);
				if (m >= 0)
					o->shift = m;
			}
		}
		x = box_in(moov, n, "mvex", 8, &xn);
		if (x != NULL) {
			size_t mn = xn, tn;
			const uint8_t *q;
			for (q = box(x + 8, x + mn, "trex", 32, &tn);
			     q != NULL;
			     q = box(q + tn, x + mn, "trex", 32, &tn))
				if (rd32(q + 12) == o->id) {
					o->dur = rd32(q + 20);
					o->size = rd32(q + 24);
					o->flags = rd32(q + 28);
				}
		}
		t->ntrk++;
	}
	return t->ntrk > 0;
}

/* a time in 90 kHz; damaged ones stay within a few centuries */
static int64_t ticks(double units, double scale)
{
	double v = units * 90000 / scale;

	if (!(v > -1e15))
		return -1000000000000000;
	return v < 1e15 ? (int64_t) v : 1000000000000000;
}

static int frame_order(const void *a, const void *b)
{
	const struct frame *x = a, *y = b;

	if (x->dts != y->dts)
		return x->dts < y->dts ? -1 : 1;
	return x->at < y->at ? -1 : x->at > y->at;
}

#define FRAMES_MAX 60000

/* one track's run of frames in a fragment; false: out of memory */
static bool mp4_run(struct slot *s, struct track *k, const uint8_t *r,
		size_t rn, int64_t base, uint32_t dur0, uint32_t size0,
		uint32_t flags0, int64_t *at, int *room)
{
	uint32_t fl = rd32(r + 8) & 0xffffff, n = rd32(r + 12), i;
	const uint8_t *q = r + 16, *e = r + rn;
	uint32_t first = flags0;

	if (fl & 1) {
		if (e - q < 4)
			return true;
		*at = base + (int32_t) rd32(q);
		q += 4;
	}
	if (fl & 4) {
		if (e - q < 4)
			return true;
		first = rd32(q);
		q += 4;
	}
	for (i = 0; i < n && s->nfr < FRAMES_MAX; i++) {
		uint32_t dur = dur0, size = size0;
		uint32_t flags = i == 0 ? first : flags0;
		int32_t cts = 0;
		int need = (fl & 0x100 ? 4 : 0) + (fl & 0x200 ? 4 : 0) +
			(fl & 0x400 ? 4 : 0) + (fl & 0x800 ? 4 : 0);
		struct frame *f;

		if (e - q < need)
			break;
		if (fl & 0x100) { dur = rd32(q); q += 4; }
		if (fl & 0x200) { size = rd32(q); q += 4; }
		if (fl & 0x400) { flags = rd32(q); q += 4; }
		if (fl & 0x800) { cts = (int32_t) rd32(q); q += 4; }
		if (*at < 0 || *at + size > (int64_t) s->l.len)
			break;
		if (s->nfr == *room) {
			*room = *room * 2 + 512;
			f = realloc(s->fr, (size_t) *room * sizeof *f);
			if (f == NULL)
				return false;
			s->fr = f;
		}
		if (size > 0) {
			f = &s->fr[s->nfr++];
			f->at = (uint32_t) *at;
			f->size = size;
			f->dts = ticks((double) k->end - (double) k->shift,
					k->scale);
			f->cts = (int32_t) (ticks(cts, k->scale) %
					(90000 * 600));
			f->sound = k->sound;
			f->key = !(flags & 0x10000);
		}
		*at += size;
		k->end += dur;
	}
	return true;
}

/* the frames of a piece in the order they are sent, on the timeline */
static const char *frames_place(struct stream *t, struct slot *s)
{
	int64_t add, first;
	double at;
	int i;

	/* (video and sound of a TS were read one after the other) */
	qsort(s->fr, (size_t) s->nfr, sizeof *s->fr, frame_order);
	/* sound that comes apart is on the video's timeline */
	first = s->fr[0].dts;
	add = t == &R.a && R.v.timed ? R.v.off : t->off;
	at = (double) (first + add) / 90000;
	if (t == &R.a && !t->timed && R.v.timed) {
		t->timed = true;
		t->out = at;
	}
	if (time_breaks(t, at, s->p.jump && t == &R.v)) {
		if (!t->timed)
			t->out = 1;
		add = (int64_t) (t->out * 90000) - first;
		at = t->out;
	}
	t->timed = true;
	t->off = add;
	t->out = at + s->p.dur;
	for (i = 0; i < s->nfr; i++)
		s->fr[i].dts += add;
	return NULL;
}

/* the frames of a loaded piece of MP4 */
static const char *mp4_open(struct stream *t, struct slot *s)
{
	const uint8_t *b = s->l.buf, *e = b + s->l.len, *m, *f, *h, *d, *r;
	size_t mn, fn, hn, dn, rn;
	int room = 0, i;

	for (m = box(b, e, "moof", 8, &mn); m != NULL;
	     m = box(m + mn, e, "moof", 8, &mn)) {
		for (f = box(m + 8, m + mn, "traf", 8, &fn); f != NULL;
		     f = box(f + fn, m + mn, "traf", 8, &fn)) {
			struct track *k = NULL;
			uint32_t fl, dur, size, flags;
			int64_t base = m - b, pos;
			const uint8_t *q, *he;

			h = box_in(f, fn, "tfhd", 16, &hn);
			if (h == NULL)
				continue;
			for (i = 0; i < t->ntrk; i++)
				if (t->trk[i].id == rd32(h + 12))
					k = &t->trk[i];
			if (k == NULL)
				continue;
			dur = k->dur;
			size = k->size;
			flags = k->flags;
			fl = rd32(h + 8);
			q = h + 16;
			he = h + hn;
			if ((fl & 1) && he - q >= 8) {
				base = (int64_t) ((rd64(q) - s->p.from) &
					INT64_MAX);
				q += 8;
			}
			if ((fl & 2) && he - q >= 4)
				q += 4;
			if ((fl & 8) && he - q >= 4) {
				dur = rd32(q);
				q += 4;
			}
			if ((fl & 16) && he - q >= 4) {
				size = rd32(q);
				q += 4;
			}
			if ((fl & 32) && he - q >= 4)
				flags = rd32(q);
			d = box_in(f, fn, "tfdt", 16, &dn);
			if (d != NULL && d[8] == 1 && dn >= 20)
				k->end = rd64(d + 12);
			else if (d != NULL && d[8] == 0)
				k->end = rd32(d + 12);
			if (base < 0 || base > (int64_t) s->l.len)
				continue;
			pos = base;
			for (r = box(f + 8, f + fn, "trun", 16, &rn);
			     r != NULL;
			     r = box(r + rn, f + fn, "trun", 16, &rn))
				if (!mp4_run(s, k, r, rn, base, dur, size,
						flags, &pos, &room))
					return "Not enough memory";
		}
	}
	if (s->nfr == 0)
		return "Can't play this stream yet";
	qsort(s->fr, (size_t) s->nfr, sizeof *s->fr, frame_order);
	return frames_place(t, s);
}

/* ---- MPEG-TS and bare AAC ---- */

/** bits of a parameter set */
struct bits {
	const uint8_t *b;
	int at, n;
};

static uint32_t bit(struct bits *q, int n)
{
	uint32_t v = 0;

	while (n-- > 0) {
		v <<= 1;
		if (q->at < q->n)
			v |= q->b[q->at >> 3] >> (7 - (q->at & 7)) & 1;
		q->at++;
	}
	return v;
}

static uint32_t golomb(struct bits *q)
{
	int z = 0;

	while (z < 31 && q->at < q->n && bit(q, 1) == 0)
		z++;
	return (1u << z) - 1 + bit(q, z);
}

static int32_t golomb_s(struct bits *q)
{
	uint32_t v = golomb(q);

	return v & 1 ? (int32_t) (v / 2 + 1) : -(int32_t) (v / 2);
}

/* width, height and the shape of a pixel, from a sequence parameter set */
static bool sps_read(const uint8_t *b, size_t n, int *w, int *h, int *sw,
		int *sh)
{
	static const uint8_t shape[][2] = { {1, 1}, {1, 1}, {12, 11},
		{10, 11}, {16, 11}, {40, 33}, {24, 11}, {20, 11}, {32, 11},
		{80, 33}, {18, 11}, {15, 11}, {64, 33}, {160, 99}, {4, 3},
		{3, 2}, {2, 1} };
	uint8_t c[256];
	size_t i, m = 0;
	struct bits q = { c, 0, 0 };
	uint32_t prof, chroma = 1, k, v, frame_only, x[4] = { 0 };
	int mw, mh;

	/* without the bytes that keep start codes out */
	for (i = 0; i < n && m < sizeof c; i++)
		if (!(i > 2 && b[i] == 3 && b[i - 1] == 0 && b[i - 2] == 0))
			c[m++] = b[i];
	q.n = (int) m * 8;
	bit(&q, 8);
	prof = bit(&q, 8);
	bit(&q, 16);
	golomb(&q);
	if (prof == 100 || prof == 110 || prof == 122 || prof == 244 ||
	    prof == 44 || prof == 83 || prof == 86 || prof == 118) {
		chroma = golomb(&q);
		if (chroma == 3)
			bit(&q, 1);
		golomb(&q);
		golomb(&q);
		bit(&q, 1);
		if (bit(&q, 1)) {
			for (k = 0; k < (chroma == 3 ? 12 : 8); k++) {
				int last = 8, next = 8, j;
				if (!bit(&q, 1))
					continue;
				for (j = 0; j < (k < 6 ? 16 : 64); j++) {
					if (next != 0)
						next = (last + golomb_s(&q)) &
							255;
					last = next == 0 ? last : next;
				}
			}
		}
	}
	golomb(&q);
	v = golomb(&q);
	if (v == 0) {
		golomb(&q);
	} else if (v == 1) {
		bit(&q, 1);
		golomb(&q);
		golomb(&q);
		k = golomb(&q);
		if (k > 255)
			return false;
		while (k-- > 0)
			golomb(&q);
	}
	golomb(&q);
	bit(&q, 1);
	mw = (int) (golomb(&q) & 1023) + 1;
	mh = (int) (golomb(&q) & 1023) + 1;
	frame_only = bit(&q, 1);
	if (!frame_only)
		bit(&q, 1);
	bit(&q, 1);
	if (bit(&q, 1))
		for (k = 0; k < 4; k++)
			x[k] = golomb(&q) & 1023;
	*w = mw * 16 - (int) (x[0] + x[1]) * (chroma == 1 || chroma == 2 ?
			2 : 1);
	*h = mh * 16 * (frame_only ? 1 : 2) - (int) (x[2] + x[3]) *
		(chroma == 1 ? 2 : 1) * (frame_only ? 1 : 2);
	*sw = *sh = 1;
	if (bit(&q, 1) && bit(&q, 1)) {
		v = bit(&q, 8);
		if (v == 255) {
			*sw = (int) bit(&q, 16);
			*sh = (int) bit(&q, 16);
		} else if (v <= 16) {
			*sw = shape[v][0];
			*sh = shape[v][1];
		}
	}
	if (*sw == 0 || *sh == 0)
		*sw = *sh = 1;
	return q.at <= q.n && *w > 0 && *h > 0;
}

/* the video's description, from its parameter sets */
static const char *codec_video(const uint8_t *sps, size_t sn,
		const uint8_t *pps, size_t pn)
{
	size_t c = 19 + sn + pn, e = 86 + c + 16, n = 16 + e;
	int w, h, sw, sh;
	uint8_t *b, *k;

	if (sn < 4 || sn > 1000 || pn > 1000 ||
	    !sps_read(sps, sn, &w, &h, &sw, &sh))
		return "Can't play this stream yet";
	fprintf(stderr, "relay: %dx%d level %d.%d\n", w, h, sps[3] / 10,
		sps[3] % 10);
	if (sps[3] >= 50 || w > 1920 || h > 1920)
		return "Video too heavy for tablet";
	b = calloc(1, n);
	if (b == NULL)
		return "Not enough memory";
	wr32(b, (uint32_t) n);
	memcpy(b + 4, "stsd", 4);
	b[15] = 1;
	wr32(b + 16, (uint32_t) e);
	memcpy(b + 20, "avc1", 4);
	b[31] = 1;
	b[48] = w >> 8;
	b[49] = w;
	b[50] = h >> 8;
	b[51] = h;
	b[53] = b[57] = 0x48;	/* 72 dots an inch */
	b[65] = 1;
	b[99] = 0x18;
	b[100] = b[101] = 0xff;
	k = b + 102;
	wr32(k, (uint32_t) c);
	memcpy(k + 4, "avcC", 4);
	k[8] = 1;
	memcpy(k + 9, sps + 1, 3);
	k[12] = 0xff;
	k[13] = 0xe1;
	k[14] = sn >> 8;
	k[15] = sn;
	memcpy(k + 16, sps, sn);
	k += 16 + sn;
	k[0] = 1;
	k[1] = pn >> 8;
	k[2] = pn;
	memcpy(k + 3, pps, pn);
	k += 3 + pn;
	wr32(k, 16);
	memcpy(k + 4, "pasp", 4);
	wr32(k + 8, (uint32_t) sw);
	wr32(k + 12, (uint32_t) sh);
	R.vc.stsd = b;
	R.vc.len = n;
	R.vc.w = (int) ((int64_t) w * sw / sh) & 0xffff;
	R.vc.h = h;
	return NULL;
}

static const int aac_rate[] = { 96000, 88200, 64000, 48000, 44100, 32000,
	24000, 22050, 16000, 12000, 11025, 8000, 7350 };

/* the sound's description, from the first of its headers */
static bool codec_sound(const uint8_t *h)
{
	static const uint8_t es[] = { 0, 0, 0, 39, 'e', 's', 'd', 's',
		0, 0, 0, 0, 3, 25, 0, 0, 0, 4, 17, 0x40, 0x15, 0, 0, 0,
		0, 0, 0, 0, 0, 0, 0, 0, 5, 2, 0, 0, 6, 1, 2 };
	int type = (h[2] >> 6) + 1, rate = h[2] >> 2 & 15;
	int ch = (h[2] & 1) << 2 | h[3] >> 6;
	size_t e = 36 + sizeof es, n = 16 + e;
	uint8_t *b = calloc(1, n);

	if (b == NULL)
		return false;
	wr32(b, (uint32_t) n);
	memcpy(b + 4, "stsd", 4);
	b[15] = 1;
	wr32(b + 16, (uint32_t) e);
	memcpy(b + 20, "mp4a", 4);
	b[31] = 1;
	b[41] = ch;
	b[43] = 16;
	b[48] = aac_rate[rate] >> 8;
	b[49] = aac_rate[rate];
	memcpy(b + 52, es, sizeof es);
	b[52 + 34] = type << 3 | rate >> 1;
	b[52 + 35] = (rate & 1) << 7 | ch << 3;
	R.ac.stsd = b;
	R.ac.len = n;
	return true;
}

static struct frame *frame_add(struct slot *s, int *room)
{
	struct frame *f;

	if (s->nfr >= FRAMES_MAX)
		return NULL;
	if (s->nfr == *room) {
		*room = *room * 2 + 512;
		f = realloc(s->fr, (size_t) *room * sizeof *f);
		if (f == NULL)
			return NULL;
		s->fr = f;
	}
	f = &s->fr[s->nfr++];
	memset(f, 0, sizeof *f);
	return f;
}

/** a stretch of an elementary stream and its time */
struct mark {
	uint32_t at;
	int64_t pts, dts;	/* INT64_MIN: not given */
};

/* one elementary stream out of a TS: its bytes in place at the start of b;
 * where each of its packets began */
static struct mark *ts_stream(const uint8_t *b, size_t n, int pid,
		uint8_t *o, size_t *on, int *nm)
{
	struct mark *m = NULL, *k;
	int room = 0;
	size_t i, len = 0;
	int64_t zero = INT64_MIN;

	*nm = 0;
	for (i = 0; i + TS <= n; i += TS) {
		const uint8_t *q = b + i;
		int at = 4;

		if (((q[1] & 0x1f) << 8 | q[2]) != pid || !(q[3] & 0x10))
			continue;
		if (q[3] & 0x20)
			at += 1 + q[4];
		if (at >= TS)
			continue;
		if (q[1] & 0x40) {
			if (at + 9 > TS || q[at] != 0 || q[at + 1] != 0 ||
			    q[at + 2] != 1)
				continue;
			if (*nm == room) {
				room = room * 2 + 256;
				k = realloc(m, (size_t) room * sizeof *m);
				if (k == NULL)
					break;
				m = k;
			}
			k = &m[(*nm)++];
			k->at = (uint32_t) len;
			k->pts = k->dts = INT64_MIN;
			if ((q[at + 7] & 0x80) && at + 14 <= TS) {
				uint64_t t = pts_get(q + at + 9);
				/* (times go round every 26 hours) */
				if (zero == INT64_MIN)
					zero = (int64_t) t;
				k->pts = zero + (int64_t) (((t -
					(uint64_t) zero + (TSMASK >> 1)) &
					TSMASK)) - (int64_t) (TSMASK >> 1);
				k->dts = k->pts;
				if ((q[at + 7] & 0x40) && at + 19 <= TS) {
					t = pts_get(q + at + 14);
					k->dts = zero + (int64_t) (((t -
						(uint64_t) zero +
						(TSMASK >> 1)) & TSMASK)) -
						(int64_t) (TSMASK >> 1);
				}
			}
			at += 9 + q[at + 8];
			if (at > TS)
				at = TS;
		} else if (*nm == 0) {
			continue;
		}
		memcpy(o + len, q + at, (size_t) (TS - at));
		len += (size_t) (TS - at);
	}
	*on = len;
	return m;
}

/* the next start code from i on, or n */
static size_t nal_next(const uint8_t *b, size_t i, size_t n)
{
	for (; i + 3 <= n; i++) {
		const uint8_t *z = memchr(b + i, 0, n - i);
		if (z == NULL)
			return n;
		i = (size_t) (z - b);
		if (i + 3 <= n && b[i + 1] == 0 && b[i + 2] == 1)
			return i;
	}
	return n;
}

/* the video's frames: each packet of the stream is one */
static const char *es_video(struct slot *s, const uint8_t *b, size_t n,
		const struct mark *m, int nm, uint8_t *o, size_t *len,
		int *room)
{
	const uint8_t *sps = NULL, *pps = NULL;
	size_t sn = 0, pn = 0;
	int i;

	for (i = 0; i < nm; i++) {
		size_t e = i + 1 < nm ? m[i + 1].at : n, k, next;
		struct frame *f = NULL;
		size_t from = *len;

		if (m[i].pts != INT64_MIN) {
			f = frame_add(s, room);
			if (f == NULL)
				return "Not enough memory";
			f->at = (uint32_t) *len;
			f->dts = m[i].dts;
			f->cts = (int32_t) (m[i].pts - m[i].dts);
		} else if (s->nfr > 0 && !s->fr[s->nfr - 1].sound) {
			f = &s->fr[s->nfr - 1];	/* more of the last one */
		} else {
			continue;
		}
		for (k = nal_next(b, m[i].at, e); k < e; k = next) {
			size_t z, a = k + 3;

			next = nal_next(b, a, e);
			for (z = next; z > a && b[z - 1] == 0; z--)
				;
			if (z == a)
				continue;
			switch (b[a] & 31) {
			case 9:
				continue;	/* (a mark between frames) */
			case 7:
				if (sps == NULL) {
					sps = b + a;
					sn = z - a;
				}
				break;
			case 8:
				if (pps == NULL) {
					pps = b + a;
					pn = z - a;
				}
				break;
			case 5:
				f->key = true;
				break;
			}
			wr32(o + *len, (uint32_t) (z - a));
			memcpy(o + *len + 4, b + a, z - a);
			*len += 4 + z - a;
		}
		f->size += (uint32_t) (*len - from);
	}
	if (R.vc.stsd == NULL) {
		if (sps == NULL || pps == NULL)
			return "Can't play this stream yet";
		return codec_video(sps, sn, pps, pn);
	}
	return NULL;
}

/* the sound's frames, each with a header of its own to be taken off */
static const char *es_sound(struct slot *s, const uint8_t *b, size_t n,
		const struct mark *m, int nm, uint8_t *o, size_t *len,
		int *room)
{
	size_t i = 0;
	int k = 0;
	double at = 0;
	bool timed = false;

	while (i + 9 <= n) {
		size_t h = b[i + 1] & 1 ? 7 : 9, size;
		struct frame *f;
		int rate = b[i + 2] >> 2 & 15;

		if (b[i] != 0xff || (b[i + 1] & 0xf6) != 0xf0) {
			i++;
			continue;
		}
		size = (size_t) (b[i + 3] & 3) << 11 | b[i + 4] << 3 |
			b[i + 5] >> 5;
		if (size <= h || rate > 12) {
			i++;
			continue;
		}
		if (size > n - i)
			break;		/* (goes on in the next piece) */
		while (k < nm && m[k].at <= i) {
			if (m[k].pts != INT64_MIN) {
				at = (double) m[k].pts;
				timed = true;
			}
			k++;
		}
		if (!timed) {
			i += size;
			continue;
		}
		if (R.ac.stsd == NULL && !codec_sound(b + i))
			return "Not enough memory";
		f = frame_add(s, room);
		if (f == NULL)
			return "Not enough memory";
		f->at = (uint32_t) *len;
		f->size = (uint32_t) (size - h);
		f->dts = (int64_t) at;
		f->sound = f->key = true;
		memcpy(o + *len, b + i + h, size - h);
		*len += size - h;
		at += 1024.0 * 90000 / aac_rate[rate];
		i += size;
	}
	return NULL;
}

/* the streams of a TS the player gets: 0 none; *other: there is one that
 * cannot be taken apart here */
static const char *ts_streams(const uint8_t *b, size_t n, int *v, int *a,
		bool *other)
{
	int map = -1;
	size_t i;

	*v = *a = 0;
	*other = false;
	for (i = 0; i + TS <= n; i += TS) {
		const uint8_t *k = b + i;
		int pid = (k[1] & 0x1f) << 8 | k[2], at = 4, end, q;
		const char *bad;

		if (k[0] != 0x47)
			return "Can't play this stream yet";
		if (!(k[1] & 0x40) || !(k[3] & 0x10) || (pid != 0 &&
				pid != map))
			continue;
		if (k[3] & 0x20)
			at += 1 + k[4];
		if (at >= TS)
			continue;
		at += 1 + k[at];
		if (at + 12 > TS)
			continue;
		if (pid == 0) {
			/* (the first that is not the network's) */
			for (q = at + 8; q + 4 <= TS - 4; q += 4)
				if (k[q] != 0 || k[q + 1] != 0)
					break;
			if (q + 4 <= TS)
				map = (k[q + 2] & 0x1f) << 8 | k[q + 3];
			continue;
		}
		if (k[at] != 2)
			continue;
		if ((bad = ts_bad(k)) != NULL)
			return bad;
		end = at + 3 + ((k[at + 1] & 15) << 8 | k[at + 2]) - 4;
		q = at + 12 + ((k[at + 10] & 15) << 8 | k[at + 11]);
		for (; q + 5 <= end && q + 5 <= TS;
		     q += 5 + ((k[q + 3] & 15) << 8 | k[q + 4])) {
			int id = (k[q + 1] & 0x1f) << 8 | k[q + 2];

			if (k[q] == 0x1b && *v == 0)
				*v = id;
			else if (k[q] == 0x0f && *a == 0)
				*a = id;
			else if (k[q] == 1 || k[q] == 2 || k[q] == 3 ||
				 k[q] == 4 || k[q] == 0x11 || k[q] == 0x81 ||
				 k[q] == 0x87)
				*other = true;
		}
		return NULL;
	}
	return NULL;
}

/* the time a bare AAC piece begins at is in a tag before it */
static size_t id3_read(const uint8_t *b, size_t n, struct mark *m)
{
	static const char own[] = "com.apple.streaming.transportStreamTimestamp";
	size_t at = 0;

	while (n - at >= 10 && memcmp(b + at, "ID3", 3) == 0) {
		size_t len = 10 + ((size_t) (b[at + 6] & 127) << 21 |
			(size_t) (b[at + 7] & 127) << 14 |
			(size_t) (b[at + 8] & 127) << 7 | (b[at + 9] & 127));
		const uint8_t *k;

		if (len > n - at)
			break;
		k = memmem(b + at, len, own, sizeof own);
		if (k != NULL && (size_t) (b + at + len - k) >= sizeof own + 8)
			m->pts = m->dts = (int64_t) (rd64(k + sizeof own) &
					TSMASK);
		at += len;
	}
	return at;
}

/* whether a piece is MP3: its frames can be passed on as they are */
static bool mp3_is(const uint8_t *b, size_t n)
{
	struct mark m;
	size_t at = id3_read(b, n, &m);

	return n - at >= 4 && b[at] == 0xff && (b[at + 1] & 0xe6) == 0xe2 &&
		(b[at + 2] & 0xf0) != 0xf0 && (b[at + 2] & 0x0c) != 0x0c;
}

/* a piece of MP3 without the tags before it, which are not for the player */
static void mp3_fix(uint8_t *b, size_t *len)
{
	struct mark m;
	size_t at = id3_read(b, *len, &m);

	memmove(b, b + at, *len - at);
	*len -= at;
}

/* the frames of a loaded piece that is not MP4 */
static const char *ts_open(struct stream *t, struct slot *s)
{
	const uint8_t *b = s->l.buf;
	size_t n = s->l.len, len = 0, en;
	uint8_t *es, *o;
	struct mark *m, one = { 0, 0, 0 };
	int v = 0, a = 0, nm, room = 0;
	const char *bad = NULL;
	bool other = false, bare = n >= 10 && b[0] != 0x47;

	if (bare && !R.started && R.want_sound && t == &R.v &&
	    R.a.url == NULL && mp3_is(b, n)) {
		R.raw = R.mp3 = true;
		return NULL;
	}
	if (bare && memcmp(b, "ID3", 3) != 0 &&
	    !(b[0] == 0xff && (b[1] & 0xf6) == 0xf0))
		return "Can't play this stream yet";
	if (!bare) {
		bad = ts_streams(b, n, &v, &a, &other);
		if (bad != NULL)
			return bad;
		if (t == &R.a)
			v = 0;
		else if (R.a.url != NULL)
			a = 0;
		if (!R.started && t == &R.v && R.a.url == NULL &&
		    (v == 0 || a == 0) && (other || v + a == 0)) {
			R.raw = true;
			return NULL;
		}
	}
	es = malloc(n);
	/* (a start code of three bytes becomes a length of four) */
	o = malloc(n + n / 3 + 16);
	if (es == NULL || o == NULL) {
		free(es);
		free(o);
		return "Not enough memory";
	}
	if (bare) {
		size_t skip = id3_read(b, n, &one);
		bad = es_sound(s, b + skip, n - skip, &one, 1, o, &len,
				&room);
	}
	if (v != 0) {
		m = ts_stream(b, n, v, es, &en, &nm);
		bad = es_video(s, es, en, m, nm, o, &len, &room);
		free(m);
	}
	if (a != 0 && bad == NULL) {
		m = ts_stream(b, n, a, es, &en, &nm);
		bad = es_sound(s, es, en, m, nm, o, &len, &room);
		free(m);
	}
	free(es);
	free(s->l.buf);
	s->l.buf = o;
	s->l.len = len;
	if (bad == NULL && s->nfr == 0)
		bad = "Can't play this stream yet";
	return bad != NULL ? bad : frames_place(t, s);
}

/* ---- putting them together again ---- */

/* room for n more bytes on the way out */
static bool mux_room(size_t n)
{
	uint8_t *nb;

	if (R.mux_len + n <= R.mux_size)
		return true;
	nb = realloc(R.mux, R.mux_len + n + 32768);
	if (nb == NULL)
		return false;
	R.mux = nb;
	R.mux_size = R.mux_len + n + 32768;
	return true;
}

static void out(const void *b, size_t n)
{
	memcpy(R.mux + R.mux_len, b, n);
	R.mux_len += n;
}

static void out32(uint32_t v)
{
	wr32(R.mux + R.mux_len, v);
	R.mux_len += 4;
}

static void out0(size_t n)
{
	memset(R.mux + R.mux_len, 0, n);
	R.mux_len += n;
}

/* a box begins; its place, for out_end */
static size_t out_box(const char *name)
{
	size_t at = R.mux_len;

	out32(0);
	out(name, 4);
	return at;
}

static size_t out_full(const char *name, uint32_t version_flags)
{
	size_t at = out_box(name);

	out32(version_flags);
	return at;
}

static void out_end(size_t at)
{
	wr32(R.mux + at, (uint32_t) (R.mux_len - at));
}

static void out_matrix(void)
{
	static const uint32_t m[9] = { 0x10000, 0, 0, 0, 0x10000, 0, 0, 0,
		0x40000000 };
	int i;

	for (i = 0; i < 9; i++)
		out32(m[i]);
}

static void out_track(uint32_t id, const struct codec *c, bool sound)
{
	static const char *const none[] = { "stts", "stsc", "stsz", "stco" };
	size_t trak = out_box("trak"), mdia, minf, stbl, k, d;
	int i;

	k = out_full("tkhd", 7);
	out0(8);
	out32(id);
	out0(16);
	out32(0);
	out32(sound ? 0x1000000 : 0);	/* loudness */
	out_matrix();
	out32((uint32_t) c->w << 16);
	out32((uint32_t) c->h << 16);
	out_end(k);
	mdia = out_box("mdia");
	k = out_full("mdhd", 0);
	out0(8);
	out32(90000);
	out32(0);
	out32(0x55c40000);
	out_end(k);
	k = out_full("hdlr", 0);
	out32(0);
	out(sound ? "soun" : "vide", 4);
	out0(13);
	out_end(k);
	minf = out_box("minf");
	k = out_full(sound ? "smhd" : "vmhd", sound ? 0 : 1);
	out0(sound ? 4 : 8);
	out_end(k);
	k = out_box("dinf");
	d = out_full("dref", 0);
	out32(1);
	out_end(out_full("url ", 1));
	out_end(d);
	out_end(k);
	stbl = out_box("stbl");
	out(c->stsd, c->len);
	for (i = 0; i < 4; i++) {
		k = out_full(none[i], 0);
		out0(i == 2 ? 8 : 4);
		out_end(k);
	}
	out_end(stbl);
	out_end(minf);
	out_end(mdia);
	out_end(trak);
}

/* what comes before the frames; false: out of memory */
static bool mux_head(void)
{
	size_t moov, k, x;
	double dur = 0;
	uint32_t ms;
	int i;

	if (!mux_room(2000 + R.vc.len + R.ac.len))
		return false;
	if (R.v.list.ended)
		for (i = 0; i < R.v.list.n; i++)
			dur += R.v.list.p[i].dur;
	ms = dur < 4e6 ? (uint32_t) (dur * 1000) : 0;
	k = out_box("ftyp");
	out("isom\0\0\2\0isomiso2avc1mp41", 24);
	out_end(k);
	moov = out_box("moov");
	k = out_full("mvhd", 0);
	out0(8);
	out32(1000);
	out32(ms);
	out32(0x10000);
	out32(0x1000000);
	out0(8);
	out_matrix();
	out0(24);
	out32(3);
	out_end(k);
	if (R.vc.stsd != NULL)
		out_track(1, &R.vc, false);
	if (R.ac.stsd != NULL)
		out_track(2, &R.ac, true);
	x = out_box("mvex");
	/* the player says "buffering" every two seconds in a stream without an
	 * end, however much it has: a live one is said to last a day */
	if (ms == 0 && !R.want_sound)
		ms = 24 * 3600 * 1000;
	if (ms != 0) {
		k = out_full("mehd", 0);
		out32(ms);
		out_end(k);
	}
	for (i = 1; i <= 2; i++) {
		if ((i == 1 ? R.vc.stsd : R.ac.stsd) == NULL)
			continue;
		k = out_full("trex", 0);
		out32((uint32_t) i);
		out32(1);
		out0(12);
		out_end(k);
	}
	out_end(x);
	out_end(moov);
	return true;
}

/** a frame chosen for the fragment being made */
struct pick {
	const struct slot *s;
	int at;
};
#define PICKS 1200

/* one track's part of a fragment; the place of the offset of its data */
static size_t out_traf(const struct pick *k, int n, bool sound, bool second)
{
	size_t traf = out_box("traf"), b, at = 0;
	int i, num = 0;
	int64_t *end = &R.end[sound], *last = &R.last[sound];

	b = out_full("tfhd", 0x20000);
	out32(sound ? 2 : 1);
	out_end(b);
	b = out_full("tfdt", 0x1000000);
	out32((uint32_t) ((uint64_t) *end >> 32));
	out32((uint32_t) *end);
	out_end(b);
	for (i = 0; i < n; i++)
		num += k[i].s->fr[k[i].at].sound == sound;
	/* (the second track's data follow the first's: said outright, the
	 * player's demuxer takes it wrong) */
	b = out_full("trun", 0x1000f00 | (second ? 0 : 1));
	out32((uint32_t) num);
	if (!second) {
		at = R.mux_len;
		out32(0);
	}
	for (i = 0; i < n; i++) {
		const struct slot *s = k[i].s;
		const struct frame *f = &s->fr[k[i].at];
		int64_t len = *last;
		int j;

		if (f->sound != sound)
			continue;
		/* to where the next one begins, so that what is off here is
		 * made good there */
		for (j = k[i].at + 1; j < s->nfr; j++)
			if (s->fr[j].sound == sound) {
				len = s->fr[j].dts - R.base - *end;
				break;
			}
		if (j == s->nfr)
			len += f->dts - R.base - *end;
		else
			*last = s->fr[j].dts - f->dts;
		if (len < 1)
			len = 1;
		if (len > 90000 * 60)
			len = 90000 * 60;
		out32((uint32_t) len);
		out32(f->size);
		out32(f->key ? 0x2000000 : 0x1010000);
		out32((uint32_t) (f->cts < 0 ? 0 : f->cts));
		*end += len;
	}
	out_end(b);
	out_end(traf);
	return at;
}

/* ---- loading the pieces in turn ---- */

static bool decrypt(struct load *l, const uint8_t *key, const struct piece *p)
{
	EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
	uint8_t iv[16] = { 0 };
	int n = 0, m = 0, i;
	bool ok;

	if (p->has_iv)
		memcpy(iv, p->iv, 16);
	else
		for (i = 0; i < 8; i++)
			iv[15 - i] = (uint8_t) (p->seq >> 8 * i);
	/* (in place: the output never overtakes the input) */
	ok = c != NULL &&
		EVP_DecryptInit_ex(c, EVP_aes_128_cbc(), NULL, key, iv) == 1 &&
		EVP_DecryptUpdate(c, l->buf, &n, l->buf, (int) l->len) == 1 &&
		EVP_DecryptFinal_ex(c, l->buf + n, &m) == 1;
	if (c != NULL)
		EVP_CIPHER_CTX_free(c);
	if (ok)
		l->len = (size_t) (n + m);
	return ok;
}

static struct stream *stream_of(const struct load *l)
{
	return (const char *) l >= (const char *) &R.a &&
		(const char *) l < (const char *) (&R.a + 1) ? &R.a : &R.v;
}

static void slot_over(struct load *l)
{
	struct stream *t = stream_of(l);
	struct slot *s = l == &t->s[0].l ? &t->s[0] : &t->s[1];

	if (l->failed || (s->p.key >= 0 && !decrypt(l, t->key.buf, &s->p))) {
		long code = l->failed ? l->code : 0;
		if (!R.started) {
			relay_fail(code >= 400 ? "Site won't share this video" :
					"Couldn't open the video");
			return;
		}
		/* one piece lost: the video goes on after it */
		fprintf(stderr, "relay: piece %llu lost (%ld)\n",
			(unsigned long long) s->p.seq, code);
		slot_empty(s);
	} else {
		s->state = 3;
	}
	relay_pump();
}

static void key_over(struct load *l)
{
	if (l->failed || l->len != 16) {
		if (!R.started)
			relay_fail("Site won't share this video");
		else
			webos_relay_stop();
		return;
	}
	relay_pump();
}

static void map_over(struct load *l)
{
	const char *bad = l->failed ? "Couldn't open the video" :
		webos_video_unplayable(l->buf, l->len);

	if (bad == NULL && memmem(l->buf, l->len, "enca", 4) != NULL)
		bad = "Video is copy-protected";
	if (bad != NULL)
		relay_fail(bad);
	else
		relay_pump();
}

static void list_over(struct load *l);

static bool list_get(struct stream *t)
{
	nsu_getmonotonic_ms(&t->at);
	framebuffer_schedule(-1, load_again, &t->pl);
	return load_start(&t->pl, nsurl_access(t->url), 0, 0, LIST_MAX,
			list_over);
}

static void sound_drop(void)
{
	fprintf(stderr, "relay: without sound\n");
	stream_free(&R.a);
}

/* the piece of a stream to load next, or NULL if there is none (yet) */
static struct piece *piece_next(struct stream *t)
{
	int i;

	for (i = 0; i < t->list.n; i++) {
		struct piece *p = &t->list.p[i];
		if (p->seq < t->next)
			continue;
		if (t->map_use >= 0 && p->map != t->map_use)
			continue;	/* (another head: an advert) */
		return p;
	}
	return NULL;
}

/* nothing of a stream is left to send */
static bool stream_over(struct stream *t)
{
	return t->url == NULL || (t->list.ended && t->s[0].state == 0 &&
		t->s[1].state == 0 && piece_next(t) == NULL);
}

static void slot_fill(struct stream *t, struct slot *s)
{
	struct piece *p = piece_next(t);
	const char *key;

	if (p == NULL)
		return;
	key = p->key >= 0 ? t->list.keys[p->key] : NULL;
	if (key != NULL && (t->key_url == NULL ||
			strcmp(t->key_url, key) != 0)) {
		/* a piece still loading needs the key it was begun with */
		if (t->key.f != NULL || t->s[0].state == 2 ||
		    t->s[1].state == 2)
			return;
		free(t->key_url);
		t->key_url = strdup(key);
		if (t->key_url == NULL || !load_start(&t->key, key, 0, 0,
				4096, key_over))
			relay_fail("Couldn't open the video");
		return;
	}
	if (key != NULL && !t->key.done)
		return;
	s->p = *p;
	s->p.jump = p->jump || (R.raw && R.sent_any && p->seq != t->next);
	s->p.url = NULL;
	t->next = p->seq + 1;
	s->state = 2;
	if (!load_start(&s->l, p->url, p->from, p->want, PIECE_MAX,
			slot_over))
		slot_empty(s);
}

/* what is loaded moves up and is made ready, what is free is filled;
 * why it cannot be played */
static const char *stream_pump(struct stream *t)
{
	struct slot *s = t->s;
	const char *bad;

	/* (a load is known by its place: only a finished one moves) */
	if (s[0].state == 0 && s[1].state == 3) {
		s[0] = s[1];
		memset(&s[1], 0, sizeof s[1]);
	}
	/* (sound waits for the video to set the time) */
	if (s[0].state == 3 && (t == &R.v || R.v.timed)) {
		bad = R.raw ? NULL : t->map_use >= 0 ?
			mp4_open(t, &s[0]) : ts_open(t, &s[0]);
		if (bad == NULL && R.mp3)
			mp3_fix(s[0].l.buf, &s[0].l.len);
		else if (bad == NULL && R.raw)
			bad = ts_fix(s[0].l.buf, &s[0].l.len, &s[0].p);
		if (bad == NULL) {
			s[0].state = 4;
		} else {
			if (!R.started)
				return bad;
			slot_empty(&s[0]);
		}
	}
	if (s[0].state == 0 && s[1].state == 0)
		slot_fill(t, &s[0]);
	/* the second piece once somebody watches */
	if (R.on && s[0].state == 4 && s[1].state == 0 && R.answered)
		slot_fill(t, &s[1]);
	return NULL;
}

static void relay_pump(void)
{
	struct stream *t[] = { &R.v, &R.a };
	const char *bad;
	int i;

	if (!R.on || R.v.list.n == 0 ||
	    (R.a.url != NULL && R.a.list.n == 0))
		return;
	for (i = 0; i < 2; i++) {
		struct part *m;

		if (t[i]->url == NULL || t[i]->map_use < 0 || t[i]->head)
			continue;
		if (t[i]->map.done) {
			t[i]->head = true;
			if (mp4_head(t[i]))
				continue;
			if (i == 0) {
				relay_fail("Can't play this stream yet");
				return;
			}
			sound_drop();
			continue;
		}
		if (t[i]->map.url != NULL)
			return;		/* being fetched */
		m = &t[i]->list.maps[t[i]->map_use];
		if (!load_start(&t[i]->map, m->url, m->from, m->want,
				LIST_MAX, map_over))
			relay_fail("Couldn't open the video");
		return;
	}
	for (i = 0; i < 2; i++) {
		if (t[i]->url == NULL)
			continue;
		bad = stream_pump(t[i]);
		if (!R.on)
			return;
		if (bad != NULL) {
			relay_fail(bad);
			return;
		}
	}
	if (!R.started && R.v.s[0].state == 4 &&
	    (R.a.url == NULL || R.a.s[0].state == 4)) {
		char url[100];
		struct sockaddr_in a;
		socklen_t n = sizeof a;

		if (getsockname(R.lfd, (struct sockaddr *) &a, &n) != 0) {
			relay_fail("Couldn't open the video");
			return;
		}
		R.started = true;
		framebuffer_schedule(-1, relay_timeout, NULL);
		nsu_getmonotonic_ms(&R.idle_since);
		snprintf(url, sizeof url, "http://127.0.0.1:%d/%s",
			ntohs(a.sin_port), R.name);
		framebuffer_schedule(20, relay_step, NULL);
		R.ready(url, NULL);
	}
}

/* the piece to begin with: of a live stream one so far before its end that
 * there is something in hand when the network halts */
static uint64_t list_join(const struct list *l)
{
	int i = l->n - 1;
	double have = 0;

	if (l->ended)
		return l->p[0].seq;
	while (i > 0 && (have += l->p[i].dur) < 20)
		i--;
	/* (not the oldest ones: they are about to go) */
	if (i < 2 && l->n > 5)
		i = 2;
	return l->p[i].seq;
}

/* makes the next fragment; false: nothing is ready */
static bool mux_more(void)
{
	static struct pick k[PICKS];
	struct slot *v = &R.v.s[0], *a = &R.a.s[0], *s, *done = NULL;
	int n = 0, i, kind[2] = { 0, 0 };
	size_t size = 0, moof, b, at, data;
	int64_t from = 0;

	R.mux_len = R.sent = 0;
	if (!R.head_sent) {
		if (!mux_head())
			return false;
		R.head_sent = true;
		return true;
	}
	if ((v->state != 4 && !stream_over(&R.v)) ||
	    (R.a.url != NULL && a->state != 4 && !stream_over(&R.a)))
		return false;
	/* half a second, or to the end of a piece */
	while (n < PICKS && done == NULL) {
		const struct frame *f;

		if (v->state == 4 && a->state == 4)
			s = a->fr[a->fr_at].dts < v->fr[v->fr_at].dts ? a : v;
		else if (v->state == 4 || a->state == 4)
			s = v->state == 4 ? v : a;
		else
			break;
		f = &s->fr[s->fr_at];
		if (n > 0 && (f->dts > from + 45000 || size > 1024 * 1024))
			break;
		if (!R.based && !f->sound == (R.vc.stsd != NULL)) {
			R.based = true;
			R.base = f->dts;
		}
		if ((f->sound ? R.ac.stsd : R.vc.stsd) != NULL && R.based &&
		    f->size > 0 && f->dts > R.base - 4500) {
			if (n == 0)
				from = f->dts;
			k[n].s = s;
			k[n++].at = s->fr_at;
			size += f->size;
			kind[f->sound]++;
		}
		if (++s->fr_at == s->nfr)
			done = s;
	}
	if (n > 0) {
		if (!mux_room(size + (size_t) n * 16 + 400))
			return false;
		moof = out_box("moof");
		b = out_full("mfhd", 0);
		out32(++R.fragment);
		out_end(b);
		at = out_traf(k, n, kind[0] == 0, false);
		if (kind[0] != 0 && kind[1] != 0)
			out_traf(k, n, true, true);
		out_end(moof);
		data = out_box("mdat");
		wr32(R.mux + at, (uint32_t) (R.mux_len - moof));
		for (int j = 0; j < 2; j++)
			for (i = 0; i < n; i++) {
				const struct frame *f = &k[i].s->fr[k[i].at];
				if (f->sound == (j == 1))
					out(k[i].s->l.buf + f->at, f->size);
			}
		out_end(data);
	}
	if (done != NULL) {
		slot_empty(done);
		relay_pump();
		if (!R.on)
			return false;
	}
	return n > 0 || done != NULL;
}

static void list_over(struct load *l)
{
	const char *why = "No playable video found";
	struct stream *t = stream_of(l);
	struct list nl;
	char *text;
	int i;

	if (l->failed) {
		if (R.started)
			return;		/* (a live one is asked for again) */
		if (t == &R.a) {
			sound_drop();
			relay_pump();
			return;
		}
		relay_fail(l->code >= 400 ? "Site won't share this video" :
				"Couldn't open the video");
		return;
	}
	text = malloc(l->len + 1);
	if (text == NULL) {
		if (!R.started)
			relay_fail(why);
		return;
	}
	memcpy(text, l->buf, l->len);
	text[l->len] = 0;
	nsurl_unref(t->url);	/* (redirected: what follows goes by it) */
	t->url = nsurl_ref(l->url);
	free(l->buf);
	l->buf = NULL;
	l->size = l->len = 0;

	if (strstr(text, "#EXT-X-STREAM-INF:") != NULL) {
		char *snd = NULL, *u = R.master_done ? NULL :
			master_pick(text, t->url, &why, &snd);
		nsurl *n;
		free(text);
		if (u == NULL || nsurl_create(u, &n) != NSERROR_OK) {
			free(u);
			free(snd);
			relay_fail(why);
			return;
		}
		fprintf(stderr, "relay: variant %.150s%s\n", u,
			snd != NULL ? " and sound" : "");
		free(u);
		R.master_done = true;
		nsurl_unref(R.v.url);
		R.v.url = n;
		if (snd != NULL && nsurl_create(snd, &n) == NSERROR_OK) {
			R.a.url = n;
			if (!list_get(&R.a))
				sound_drop();
		}
		free(snd);
		if (!list_get(&R.v))
			relay_fail("Couldn't open the video");
		return;
	}
	if (!list_parse(text, t->url, &nl)) {
		free(text);
		if (nl.locked)
			why = "Video is copy-protected";
		list_free(&nl);
		if (!R.started)
			relay_fail(why);
		return;
	}
	free(text);
	if (t->list.n == 0) {
		t->map_use = -1;
		for (i = 0; i < nl.nmaps; i++)
			if (t->map_use < 0 ||
			    nl.maps[i].dur > nl.maps[t->map_use].dur)
				t->map_use = i;
		t->next = list_join(&nl);
		fprintf(stderr, "relay: %d pieces%s%s\n", nl.n,
			nl.ended ? "" : ", live",
			t->map_use >= 0 ? ", mp4" : "");
	} else if (t->map_use >= 0) {
		/* the head in use, by its address in the new list */
		const char *u = t->map_use < t->list.nmaps ?
			t->list.maps[t->map_use].url : "";
		int use = nl.nmaps - 1;		/* (signed anew) */
		for (i = 0; i < nl.nmaps; i++)
			if (strcmp(nl.maps[i].url, u) == 0)
				use = i;
		t->map_use = use < 0 ? 0 : use;
	}
	/* a live stream that began to count anew */
	if (!nl.ended && nl.p[nl.n - 1].seq + 1 + (uint64_t) nl.n < t->next)
		t->next = nl.p[0].seq;
	list_free(&t->list);
	t->list = nl;
	relay_pump();
}

/* ---- serving ---- */

static void conn_close(void)
{
	if (R.fd >= 0)
		close(R.fd);
	R.fd = -1;
	R.answered = false;
	R.req_len = 0;
	nsu_getmonotonic_ms(&R.idle_since);
}

/* a new listener starts at the beginning, or where a live one is now */
static void relay_rewind(void)
{
	if (!R.sent_any)
		return;
	R.sent = R.mux_len = 0;
	R.head_sent = R.based = false;
	R.end[0] = R.end[1] = R.last[0] = R.last[1] = 0;
	R.sent_any = false;
	memset(R.cc, 0x80, sizeof R.cc);
	for (int i = 0; i < 2; i++) {
		struct stream *t = i == 0 ? &R.v : &R.a;

		slot_empty(&t->s[0]);
		slot_empty(&t->s[1]);
		t->timed = false;
		t->out = 0;
		t->off = 0;
		if (t->list.n > 0)
			t->next = list_join(&t->list);
	}
}

/* true: some went out */
static bool put(const uint8_t *b, size_t len, size_t *at)
{
	bool any = false;

	while (*at < len) {
		ssize_t n = send(R.fd, b + *at, len - *at,
				MSG_NOSIGNAL | MSG_DONTWAIT);
		if (n > 0) {
			*at += (size_t) n;
			any = true;
			continue;
		}
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
			conn_close();
		break;
	}
	return any;
}

static void conn_read(void)
{
	static const char no[] = "HTTP/1.1 404 Not Found\r\n"
		"Content-Length: 0\r\nConnection: close\r\n\r\n";
	char want[60], ok[200];
	size_t n = strlen(R.name), at = 0;
	bool head;
	ssize_t r = recv(R.fd, R.req + R.req_len,
			sizeof R.req - 1 - R.req_len, MSG_DONTWAIT);

	if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK &&
			errno != EINTR)) {
		conn_close();
		return;
	}
	if (r < 0)
		return;
	R.req_len += (size_t) r;
	R.req[R.req_len] = 0;
	if (strstr(R.req, "\r\n\r\n") == NULL) {
		if (R.req_len >= sizeof R.req - 1)
			conn_close();
		return;
	}
	head = strncmp(R.req, "HEAD ", 5) == 0;
	snprintf(want, sizeof want, "%s /%s ", head ? "HEAD" : "GET", R.name);
	if (strncmp(R.req, want, n + (head ? 7 : 6)) != 0) {
		put((const uint8_t *) no, sizeof no - 1, &at);
		conn_close();
		return;
	}
	snprintf(ok, sizeof ok, "HTTP/1.1 200 OK\r\nContent-Type: %s\r\n"
		"Cache-Control: no-store\r\nConnection: close\r\n\r\n",
		R.mp3 ? "audio/mpeg" : R.raw ? "video/mp2t" : R.vc.stsd == NULL ? "audio/mp4" :
		"video/mp4");
	put((const uint8_t *) ok, strlen(ok), &at);
	if (head || R.fd < 0) {
		conn_close();
		return;
	}
	relay_rewind();
	R.answered = true;
	relay_pump();
}

static void relay_step(void *p)
{
	uint64_t now;
	int fd, wait = 30;
	struct stream *t;
	bool any = false;

	(void) p;
	if (!R.on || !R.started)
		return;
	nsu_getmonotonic_ms(&now);
	/* (one listener; one that comes back replaces the last) */
	fd = accept(R.lfd, NULL, NULL);
	if (fd >= 0) {
		if (R.fd >= 0)
			conn_close();
		fcntl(fd, F_SETFD, FD_CLOEXEC);
		R.fd = fd;
	}
	if (R.fd < 0) {
		if (now - R.idle_since > IDLE_MS) {
			webos_relay_stop();
			return;
		}
		/* nobody there: what is held is let go after a while */
		if (R.sent_any && now - R.idle_since > 15000)
			relay_rewind();
		framebuffer_schedule(now - R.idle_since > 15000 ? 1000 : 50,
				relay_step, NULL);
		return;
	}
	if (!R.answered) {
		conn_read();
	} else {
		char c;
		if (recv(R.fd, &c, 1, MSG_DONTWAIT) == 0)
			conn_close();	/* the player was closed */
	}
	while (R.fd >= 0 && R.answered) {
		struct slot *s = &R.v.s[0];

		if (!R.raw) {
			if (R.sent == R.mux_len && !mux_more())
				break;
			if (R.mux_len == 0)
				continue;
			any |= put(R.mux, R.mux_len, &R.sent);
			R.sent_any = true;
			if (R.fd < 0 || R.sent < R.mux_len)
				break;
			continue;
		}
		if (s->state != 4)
			break;
		any |= put(s->l.buf, s->l.len, &R.sent);
		R.sent_any = true;
		if (R.fd < 0 || R.sent < s->l.len)
			break;
		slot_empty(s);
		R.sent = 0;
		relay_pump();
		if (!R.on)
			return;
	}
	if (!R.on)
		return;
	if (any)
		nsu_getmonotonic_ms(&R.idle_since);
	else if (R.fd >= 0 && now - R.idle_since > 3000)
		wait = 200;	/* paused, or its buffers are full */
	if (R.fd >= 0 && R.answered && R.sent == R.mux_len) {
		if (stream_over(&R.v) && stream_over(&R.a))
			conn_close();	/* the end */
		else
			relay_pump();
		if (!R.on)
			return;
	}
	/* a live playlist grows */
	for (int i = 0; i < 2 && R.fd >= 0; i++) {
		t = i == 0 ? &R.v : &R.a;
		if (t->url == NULL || t->list.ended || t->pl.f != NULL ||
		    now - t->at <= (piece_next(t) == NULL ? 500 : 1000) *
				(uint64_t) (t->list.target < 2 ? 2 :
					t->list.target))
			continue;
		list_get(t);
	}
	framebuffer_schedule(wait, relay_step, NULL);
}

/* exported interface documented in webos.h */
double webos_relay_length(void)
{
	double all = 0;
	int i;

	if (!R.on || R.v.list.n == 0 || !R.v.list.ended)
		return -1;
	for (i = 0; i < R.v.list.n; i++)
		all += R.v.list.p[i].dur;
	return all;
}

/* exported interface documented in webos.h */
void webos_relay_start(nsurl *url, nsurl *referer, bool sound,
		void (*ready)(const char *url, const char *why))
{
	struct sockaddr_in a;
	uint8_t rnd[16];
	int i, size = 256 * 1024;

	webos_relay_stop();
	R.on = true;
	R.ready = ready;
	R.want_sound = sound;
	R.v.url = nsurl_ref(url);
	R.referer = referer != NULL ? nsurl_ref(referer) : NULL;
	memset(R.cc, 0x80, sizeof R.cc);
	memset(&a, 0, sizeof a);
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	R.lfd = socket(AF_INET, SOCK_STREAM, 0);
	if (R.lfd < 0 || RAND_bytes(rnd, sizeof rnd) != 1 ||
	    bind(R.lfd, (struct sockaddr *) &a, sizeof a) != 0 ||
	    listen(R.lfd, 4) != 0 ||
	    fcntl(R.lfd, F_SETFL, O_NONBLOCK) != 0) {
		relay_fail("Couldn't open the video");
		return;
	}
	fcntl(R.lfd, F_SETFD, FD_CLOEXEC);
	setsockopt(R.lfd, SOL_SOCKET, SO_SNDBUF, &size, sizeof size);
	for (i = 0; i < 16; i++)
		sprintf(R.name + i * 2, "%02x", rnd[i]);
	framebuffer_schedule(START_MS, relay_timeout, NULL);
	if (!list_get(&R.v))
		relay_fail("Couldn't open the video");
}
