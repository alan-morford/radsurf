/*
 * Copyright 2006-2019 Daniel Silverstone <dsilvers@digital-scurf.org>
 * Copyright 2010-2018 Vincent Sanders <vince@netsurf-browser.org>
 * Copyright 2007 James Bursa <bursa@users.sourceforge.net>
 *
 * This file is part of NetSurf.
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 *
 * NetSurf is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.	 See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

/**
 * \file
 * implementation of fetching of data from http and https schemes.
 *
 * This implementation uses libcurl's 'multi' interface.
 *
 * The CURL handles are cached in the curl_handle_ring.
 */

/* must come first to ensure winsock2.h vs windows.h ordering issues */
#include "utils/inet.h"

#include <assert.h>
#include <unistd.h>
#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <sys/stat.h>

#include <libwapcaplet/libwapcaplet.h>
#include <nsutils/time.h>

#include "utils/corestrings.h"
#include "utils/hashmap.h"
#include "utils/nsoption.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "utils/utils.h"
#include "utils/ring.h"
#include "utils/useragent.h"
#include "utils/file.h"
#include "utils/string.h"
#include "utils/url.h"
#include "netsurf/fetch.h"
#include "netsurf/misc.h"
#include "desktop/gui_internal.h"

#include "content/fetch.h"
#include "content/fetchers.h"
#include "content/fetchers/curl.h"
#include "content/urldb.h"

/**
 * maximum number of progress notifications per second
 */
#define UPDATES_PER_SECOND 2

/**
 * The ciphersuites the browser is prepared to use for TLS1.3
 */
#define CIPHER_SUITES						\
	"TLS_AES_128_GCM_SHA256:"				\
	"TLS_CHACHA20_POLY1305_SHA256:"				\
	"TLS_AES_256_GCM_SHA384"

/**
 * The ciphersuites the browser is prepared to use for TLS<1.3
 */
/* The suites current browsers offer, in their order of preference:
 * forward secret AEAD first, then the CBC and plain RSA suites kept for
 * old servers.  (OpenSSL's wider default set, with CCM and DHE suites,
 * marks a connection as a script's rather than a browser's.) */
#define CIPHER_LIST						\
	"ECDHE-ECDSA-AES128-GCM-SHA256:"			\
	"ECDHE-RSA-AES128-GCM-SHA256:"				\
	"ECDHE-ECDSA-CHACHA20-POLY1305:"			\
	"ECDHE-RSA-CHACHA20-POLY1305:"				\
	"ECDHE-ECDSA-AES256-GCM-SHA384:"			\
	"ECDHE-RSA-AES256-GCM-SHA384:"				\
	"ECDHE-ECDSA-AES256-SHA:"				\
	"ECDHE-ECDSA-AES128-SHA:"				\
	"ECDHE-RSA-AES128-SHA:"					\
	"ECDHE-RSA-AES256-SHA:"					\
	"AES128-GCM-SHA256:"					\
	"AES256-GCM-SHA384:"					\
	"AES128-SHA:"						\
	"AES256-SHA"

/* Open SSL compatability for certificate handling */
#ifdef WITH_OPENSSL

#include <openssl/ssl.h>
#include <openssl/x509v3.h>

/* OpenSSL 1.0.x to 1.1.0 certificate reference counting changed
 * LibreSSL declares its OpenSSL version as 2.1 but only supports the old way
 */
#if (defined(LIBRESSL_VERSION_NUMBER) || (OPENSSL_VERSION_NUMBER < 0x1010000fL))
static int ns_X509_up_ref(X509 *cert)
{
	cert->references++;
	return 1;
}

static void ns_X509_free(X509 *cert)
{
	cert->references--;
	if (cert->references == 0) {
		X509_free(cert);
	}
}
#else
#define ns_X509_up_ref X509_up_ref
#define ns_X509_free X509_free
#endif

#else /* WITH_OPENSSL */

typedef char X509;

static void ns_X509_free(X509 *cert)
{
	free(cert);
}

#endif /* WITH_OPENSSL */

/* SSL certificate chain cache */

/* We're only interested in the hostname and port */
static uint32_t
curl_fetch_ssl_key_hash(void *key)
{
	nsurl *url = key;
	lwc_string *hostname = nsurl_get_component(url, NSURL_HOST);
	lwc_string *port = nsurl_get_component(url, NSURL_PORT);
	uint32_t hash;

	if (port == NULL)
		port = lwc_string_ref(corestring_lwc_443);

	hash = lwc_string_hash_value(hostname) ^ lwc_string_hash_value(port);

	lwc_string_unref(hostname);
	lwc_string_unref(port);

	return hash;
}

/* We only compare the hostname and port */
static bool
curl_fetch_ssl_key_eq(void *key1, void *key2)
{
	nsurl *url1 = key1;
	nsurl *url2 = key2;
	lwc_string *hostname1 = nsurl_get_component(url1, NSURL_HOST);
	lwc_string *hostname2 = nsurl_get_component(url2, NSURL_HOST);
	lwc_string *port1 = nsurl_get_component(url1, NSURL_PORT);
	lwc_string *port2 = nsurl_get_component(url2, NSURL_PORT);
	bool iseq = false;

	if (port1 == NULL)
		port1 = lwc_string_ref(corestring_lwc_443);
	if (port2 == NULL)
		port2 = lwc_string_ref(corestring_lwc_443);

	if (lwc_string_isequal(hostname1, hostname2, &iseq) != lwc_error_ok ||
			iseq == false)
		goto out;

	iseq = false;
	if (lwc_string_isequal(port1, port2, &iseq) != lwc_error_ok)
		goto out;

out:
	lwc_string_unref(hostname1);
	lwc_string_unref(hostname2);
	lwc_string_unref(port1);
	lwc_string_unref(port2);

	return iseq;
}

static void *
curl_fetch_ssl_value_alloc(void *key)
{
	struct cert_chain *out;

	if (cert_chain_alloc(0, &out) != NSERROR_OK) {
		return NULL;
	}

	return out;
}

static void
curl_fetch_ssl_value_destroy(void *value)
{
	struct cert_chain *chain = value;
	if (cert_chain_free(chain) != NSERROR_OK) {
		NSLOG(netsurf, WARNING, "Problem freeing SSL certificate chain");
	}
}

static hashmap_parameters_t curl_fetch_ssl_hashmap_parameters = {
	.key_clone = (hashmap_key_clone_t)nsurl_ref,
	.key_destroy = (hashmap_key_destroy_t)nsurl_unref,
	.key_eq = curl_fetch_ssl_key_eq,
	.key_hash = curl_fetch_ssl_key_hash,
	.value_alloc = curl_fetch_ssl_value_alloc,
	.value_destroy = curl_fetch_ssl_value_destroy,
};

static hashmap_t *curl_fetch_ssl_hashmap = NULL;

/** SSL certificate info */
struct cert_info {
	X509 *cert;		/**< Pointer to certificate */
	long err;		/**< OpenSSL error code */
};

#if LIBCURL_VERSION_NUM >= 0x072000 /* 7.32.0 depricated CURLOPT_PROGRESSFUNCTION*/
#define NSCURLOPT_PROGRESS_FUNCTION CURLOPT_XFERINFOFUNCTION
#define NSCURLOPT_PROGRESS_DATA CURLOPT_XFERINFODATA
#define NSCURL_PROGRESS_T curl_off_t
#else
#define NSCURLOPT_PROGRESS_FUNCTION CURLOPT_PROGRESSFUNCTION
#define NSCURLOPT_PROGRESS_DATA CURLOPT_PROGRESSDATA
#define NSCURL_PROGRESS_T double
#endif

#if LIBCURL_VERSION_NUM >= 0x073800 /* 7.56.0 depricated curl_formadd */
#define NSCURL_POSTDATA_T curl_mime
#define NSCURL_POSTDATA_CURLOPT CURLOPT_MIMEPOST
#define NSCURL_POSTDATA_FREE(x) curl_mime_free(x)
#else
#define NSCURL_POSTDATA_T struct curl_httppost
#define NSCURL_POSTDATA_CURLOPT CURLOPT_HTTPPOST
#define NSCURL_POSTDATA_FREE(x) curl_formfree(x)
#endif

/** Information for a single fetch. */
struct curl_fetch_info {
	struct fetch *fetch_handle; /**< The fetch handle we're parented by. */
	CURL * curl_handle;	/**< cURL handle if being fetched, or 0. */
	struct curl_fetch_info *next;	/**< Next under way (fetches_begun) */
	unsigned int waited;	/**< fetch_waited_ms when it began */
	bool http1;		/**< Tried again, without HTTP/2 */
	unsigned int hung_up;	/**< Times tried again: server hung up */
	bool sent_ssl_chain;	/**< Have we tried to send the SSL chain */
	bool had_headers;	/**< Headers have been processed. */
	bool abort;		/**< Abort requested. */
	bool in_done;	/**< fetch_curl_done is delivering its result */
	bool stopped;		/**< Download stopped on purpose. */
	bool only_2xx;		/**< Only HTTP 2xx responses acceptable. */
	bool downgrade_tls;	/**< Downgrade to TLS 1.2 */
	nsurl *url;		/**< URL of this fetch. */
	lwc_string *host;	/**< The hostname of this fetch. */
	struct curl_slist *headers;	/**< List of request headers. */
	char *method;		/**< Request method other than GET/POST, or 0. */
	char *location;		/**< Response Location header, or 0. */
	unsigned long content_length;	/**< Response Content-Length, or 0. */
	char *cookie_string;	/**< Cookie string for this fetch */
	bool no_cookies;	/**< none are sent, and none kept */
	char *realm;		/**< HTTP Auth Realm */
	bool www_auth;		/**< a WWW-Authenticate header was sent */
	struct fetch_postdata *postdata; /**< POST data */
	NSCURL_POSTDATA_T *curl_postdata; /**< POST data in curl representation */

	long http_code; /**< HTTP result code from cURL. */

	uint64_t last_progress_update;	/**< Time of last progress update */
	int cert_depth; /**< deepest certificate in use */
	struct cert_info cert_data[MAX_CERT_DEPTH]; /**< HTTPS certificate data */
#ifdef __webos__
	bool page;		/**< a page is being opened (or a frame) */
	bool attached;		/**< the server wants it saved */
	char media;		/**< it is sound 'a', video 'v', a list 'l' */
	char *held[2];		/**< Content-Type and -Length, not sent on yet */
	char *icy_name;		/**< a radio station's name */
#endif
};

/** curl handle cache entry */
struct cache_handle {
	CURL *handle; /**< The cached cURL handle */
	lwc_string *host; /**< The host for which this handle is cached */

	struct cache_handle *r_prev; /**< Previous cached handle in ring. */
	struct cache_handle *r_next; /**< Next cached handle in ring. */
};

/** Global cURL multi handle. */
CURLM *fetch_curl_multi;

/** Fetches given to cURL and not over yet */
static struct curl_fetch_info *fetches_begun;

/** How long fetches had to wait in all because a page's scripts kept the
 * browser busy, in ms */
static unsigned int fetch_waited_ms;

/** When cURL last had its turn */
static uint64_t fetch_last_turn;

/** A fetch is no longer cURL's */
static void fetch_curl_over(struct curl_fetch_info *f)
{
	struct curl_fetch_info **pp = &fetches_begun;

	while (*pp != NULL && *pp != f)
		pp = &(*pp)->next;
	if (*pp != NULL)
		*pp = f->next;
}

/**
 * cURL is about to have its turn.  The time it is allowed for connecting
 * runs on while a page's scripts keep the browser from asking it, and it
 * would then give up servers that answered long ago: that time is not
 * counted.
 */
static void fetch_curl_turn(void)
{
	struct curl_fetch_info *f;
	uint64_t now;

	nsu_getmonotonic_ms(&now);
	if (fetches_begun != NULL && now > fetch_last_turn + 250) {
		fetch_waited_ms += (unsigned int) (now - fetch_last_turn);
		for (f = fetches_begun; f != NULL; f = f->next)
			(void) curl_easy_setopt(f->curl_handle,
				CURLOPT_CONNECTTIMEOUT_MS,
				(long) nsoption_uint(curl_fetch_timeout) *
				1000 + (long) (fetch_waited_ms - f->waited));
	}
	fetch_last_turn = now;
}

/** Curl handle with default options set; not used for transfers. */
static CURL *fetch_blank_curl;

/** Ring of cached handles */
static struct cache_handle *curl_handle_ring = 0;

/** Count of how many schemes the curl fetcher is handling */
static int curl_fetchers_registered = 0;

/** Flag for runtime detection of openssl usage */
static bool curl_with_openssl;

/** Error buffer for cURL. */
static char fetch_error_buffer[CURL_ERROR_SIZE];

/** Proxy authentication details. */
static char fetch_proxy_userpwd[100];

/** Interlock to prevent initiation during callbacks */
static bool inside_curl = false;


/**
 * Initialise a cURL fetcher.
 */
static bool fetch_curl_initialise(lwc_string *scheme)
{
	NSLOG(netsurf, INFO, "Initialise cURL fetcher for %s",
	      lwc_string_data(scheme));
	curl_fetchers_registered++;
	return true; /* Always succeeds */
}


/**
 * Finalise a cURL fetcher.
 *
 * \param scheme The scheme to finalise.
 */
static void fetch_curl_finalise(lwc_string *scheme)
{
	struct cache_handle *h;

	curl_fetchers_registered--;
	NSLOG(netsurf, INFO, "Finalise cURL fetcher %s",
	      lwc_string_data(scheme));
	if (curl_fetchers_registered == 0) {
		CURLMcode codem;
		/* All the fetchers have been finalised. */
		NSLOG(netsurf, INFO,
		      "All cURL fetchers finalised, closing down cURL");

		curl_easy_cleanup(fetch_blank_curl);

		codem = curl_multi_cleanup(fetch_curl_multi);
		if (codem != CURLM_OK)
			NSLOG(netsurf, INFO,
			      "curl_multi_cleanup failed: ignoring");

		curl_global_cleanup();

		NSLOG(netsurf, DEBUG, "Cleaning up SSL cert chain hashmap");
		hashmap_destroy(curl_fetch_ssl_hashmap);
		curl_fetch_ssl_hashmap = NULL;
	}

	/* Free anything remaining in the cached curl handle ring */
	while (curl_handle_ring != NULL) {
		h = curl_handle_ring;
		RING_REMOVE(curl_handle_ring, h);
		lwc_string_unref(h->host);
		curl_easy_cleanup(h->handle);
		free(h);
	}
}


/**
 * Check if this fetcher can fetch a url.
 *
 * \param url The url to check.
 * \return true if the fetcher supports the url else false.
 */
static bool fetch_curl_can_fetch(const nsurl *url)
{
	return nsurl_has_component(url, NSURL_HOST);
}



/**
 * allocate postdata
 */
static struct fetch_postdata *
fetch_curl_alloc_postdata(const char *post_urlenc,
			  const struct fetch_multipart_data *post_multipart)
{
	struct fetch_postdata *postdata;
	postdata = calloc(1, sizeof(struct fetch_postdata));
	if (postdata != NULL) {

		if (post_urlenc) {
			postdata->type = FETCH_POSTDATA_URLENC;
			postdata->data.urlenc = strdup(post_urlenc);
			if (postdata->data.urlenc == NULL) {
				free(postdata);
				postdata = NULL;
			}
		} else if (post_multipart) {
			postdata->type = FETCH_POSTDATA_MULTIPART;
			postdata->data.multipart = fetch_multipart_data_clone(post_multipart);
			if (postdata->data.multipart == NULL) {
				free(postdata);
				postdata = NULL;
			}
		} else {
			postdata->type = FETCH_POSTDATA_NONE;
		}
	}
	return postdata;
}

/**
 * free postdata
 */
static void fetch_curl_free_postdata(struct fetch_postdata *postdata)
{
	if (postdata != NULL) {
		switch (postdata->type) {
		case FETCH_POSTDATA_NONE:
			break;
		case FETCH_POSTDATA_URLENC:
			free(postdata->data.urlenc);
			break;
		case FETCH_POSTDATA_MULTIPART:
			fetch_multipart_data_destroy(postdata->data.multipart);
			break;
		}

		free(postdata);
	}
}

/**
 *construct a new fetch structure
 */
static struct curl_fetch_info *fetch_alloc(void)
{
	struct curl_fetch_info *fetch;
	fetch = malloc(sizeof (*fetch));
	if (fetch == NULL)
		return NULL;

	fetch->curl_handle = NULL;
	fetch->sent_ssl_chain = false;
	fetch->had_headers = false;
	fetch->http1 = false;
	fetch->hung_up = 0;
	fetch->abort = false;
	fetch->in_done = false;
	fetch->stopped = false;
	fetch->only_2xx = false;
	fetch->downgrade_tls = false;
	fetch->headers = NULL;
	fetch->url = NULL;
	fetch->host = NULL;
	fetch->location = NULL;
	fetch->method = NULL;
	fetch->content_length = 0;
	fetch->http_code = 0;
	fetch->cookie_string = NULL;
	fetch->no_cookies = false;
	fetch->realm = NULL;
	fetch->www_auth = false;
	fetch->last_progress_update = 0;
	fetch->postdata = NULL;
	fetch->curl_postdata = NULL;

	/* Clear certificate chain data */
	memset(fetch->cert_data, 0, sizeof(fetch->cert_data));
	fetch->cert_depth = -1;
#ifdef __webos__
	fetch->page = false;
	fetch->attached = false;
	fetch->media = 0;
	fetch->held[0] = fetch->held[1] = NULL;
	fetch->icy_name = NULL;
#endif

	return fetch;
}

/**
 * Start fetching data for the given URL.
 *
 * The function returns immediately. The fetch may be queued for later
 * processing.
 *
 * A pointer to an opaque struct curl_fetch_info is returned, which can be
 * passed to fetch_abort() to abort the fetch at any time. Returns 0 if memory
 * is exhausted (or some other fatal error occurred).
 *
 * The caller must supply a callback function which is called when anything
 * interesting happens. The callback function is first called with msg
 * FETCH_HEADER, with the header in data, then one or more times
 * with FETCH_DATA with some data for the url, and finally with
 * FETCH_FINISHED. Alternatively, FETCH_ERROR indicates an error occurred:
 * data contains an error message. FETCH_REDIRECT may replace the FETCH_HEADER,
 * FETCH_DATA, FETCH_FINISHED sequence if the server sends a replacement URL.
 *
 * Some private data can be passed as the last parameter to fetch_start, and
 * callbacks will contain this.
 */
/* Fetch Metadata (W3C): sent to potentially trustworthy URLs only */
static bool fetch_curl_secure_url(nsurl *url)
{
	lwc_string *sch = nsurl_get_component(url, NSURL_SCHEME);
	bool r = false;
	if (sch != NULL) {
		r = strcasecmp(lwc_string_data(sch), "https") == 0;
		lwc_string_unref(sch);
	}
	return r;
}

/* the registrable domain ("site") of a host: its last two labels, or
 * three under a short second level of a country code (example.co.uk).
 * No public suffix list in this build; this covers the common cases. */
static const char *fetch_curl_site_of(const char *h)
{
	const char *l1 = NULL, *l2 = NULL, *l3 = NULL, *p;
	size_t n = strlen(h);
	if (n == 0)
		return h;
	for (p = h + n - 1; p > h; p--) {
		if (*p != '.')
			continue;
		if (l1 == NULL)
			l1 = p;
		else if (l2 == NULL)
			l2 = p;
		else if (l3 == NULL) {
			l3 = p;
			break;
		}
	}
	if (l1 == NULL)
		return h;
	if (l2 == NULL)
		return h;
	/* host is a.b.tld: second level short and tld two letters */
	if (strlen(l1 + 1) == 2 && (size_t)(l1 - l2 - 1) <= 3)
		return l3 != NULL ? l3 + 1 : h;
	return l2 + 1;
}

/* Sec-Fetch-Site: the request's URL against its initiator (an Origin or
 * Referer header value); navigations without one were the user's own */
static const char *fetch_curl_fetch_site(nsurl *url, const char *init,
		bool nav)
{
	nsurl *iu = NULL;
	lwc_string *s1, *s2, *h1, *h2, *p1, *p2;
	const char *r = "cross-site";
	if (init == NULL) {
		return nav ? "none" : "cross-site";
	}
	while (*init == ' ')
		init++;
	if (*init == 0 || strncmp(init, "null", 4) == 0 ||
	    nsurl_create(init, &iu) != NSERROR_OK) {
		return nav ? "none" : "cross-site";
	}
	s1 = nsurl_get_component(url, NSURL_SCHEME);
	s2 = nsurl_get_component(iu, NSURL_SCHEME);
	h1 = nsurl_get_component(url, NSURL_HOST);
	h2 = nsurl_get_component(iu, NSURL_HOST);
	p1 = nsurl_get_component(url, NSURL_PORT);
	p2 = nsurl_get_component(iu, NSURL_PORT);
	if (s1 && s2 && h1 && h2 &&
	    strcasecmp(lwc_string_data(s1), lwc_string_data(s2)) == 0) {
		const char *a = lwc_string_data(h1), *b = lwc_string_data(h2);
		bool samep = (p1 == NULL && p2 == NULL) ||
			(p1 && p2 && strcmp(lwc_string_data(p1),
					    lwc_string_data(p2)) == 0);
		if (strcasecmp(a, b) == 0 && samep)
			r = "same-origin";
		else if (strcasecmp(fetch_curl_site_of(a),
				    fetch_curl_site_of(b)) == 0)
			r = "same-site";
	}
	if (s1) lwc_string_unref(s1);
	if (s2) lwc_string_unref(s2);
	if (h1) lwc_string_unref(h1);
	if (h2) lwc_string_unref(h2);
	if (p1) lwc_string_unref(p1);
	if (p2) lwc_string_unref(p2);
	nsurl_unref(iu);
	return r;
}

static void *
fetch_curl_setup(struct fetch *parent_fetch,
		 nsurl *url,
		 bool only_2xx,
		 bool downgrade_tls,
		 const char *post_urlenc,
		 const struct fetch_multipart_data *post_multipart,
		 const char **headers)
{
	struct curl_fetch_info *fetch;
	struct curl_slist *slist;
	int i;

	fetch = fetch_alloc();
	if (fetch == NULL)
		return NULL;

	NSLOG(netsurf, INFO, "fetch %p, url '%s'", fetch, nsurl_access(url));

	fetch->only_2xx = only_2xx;
	fetch->downgrade_tls = downgrade_tls;
	fetch->fetch_handle = parent_fetch;
	fetch->url = nsurl_ref(url);
	fetch->host = nsurl_get_component(url, NSURL_HOST);
	if (fetch->host == NULL) {
		goto failed;
	}
	fetch->postdata = fetch_curl_alloc_postdata(post_urlenc, post_multipart);
	if (fetch->postdata == NULL) {
		goto failed;
	}

#define APPEND(list, value) \
	slist = curl_slist_append(list, value);		\
	if (slist == NULL)				\
		goto failed;				\
	list = slist;

	/* remove curl default headers */
	APPEND(fetch->headers, "Pragma:");

	/* when doing a POST libcurl sends Expect: 100-continue" by default
	 * which fails with lighttpd, so disable it (see bug 1429054) */
	APPEND(fetch->headers, "Expect:");

	if ((nsoption_charp(accept_language) != NULL) &&
	    (nsoption_charp(accept_language)[0] != '\0')) {
		char s[80];
		snprintf(s, sizeof s, "Accept-Language: %s, *;q=0.1",
			 nsoption_charp(accept_language));
		s[sizeof s - 1] = 0;
		APPEND(fetch->headers, s);
	} else {
		/* every browser sends one; bot filters (Akamai) treat a
		 * request without it as a robot */
		APPEND(fetch->headers, "Accept-Language: en-US,en;q=0.5");
	}

	/* What the request is for (Fetch "request destination"), from the
	 * X-NetSurf-Dest pseudo header: page navigations, subresources and
	 * script requests ("empty").  It gives the Accept header browsers
	 * send for it, unless the caller (a script's request) gave its own
	 * (without one Akamai's bot filter serves an empty page: Amazon,
	 * IMDb), and the Fetch Metadata headers (Sec-Fetch-*), sent to
	 * secure URLs as every current browser does. */
	{
		bool own = false, user = false;
		const char *dest = NULL, *ref = NULL, *org = NULL;
		size_t dl = 0;
		char s[96];
		for (i = 0; headers[i] != NULL; i++) {
			if (strncasecmp(headers[i], "Accept:", 7) == 0)
				own = true;
			else if (strncasecmp(headers[i], "X-NetSurf-Dest:", 15) == 0) {
				dest = headers[i] + 15;
				while (*dest == ' ')
					dest++;
				dl = strcspn(dest, " ");
				user = strstr(dest + dl, "u") != NULL;
			} else if (strncasecmp(headers[i], "Referer:", 8) == 0)
				ref = headers[i] + 8;
			else if (strncasecmp(headers[i], "Origin:", 7) == 0)
				org = headers[i] + 7;
		}
#define DEST(d) (dl == SLEN(d) && strncmp(dest, d, dl) == 0)
#ifdef __webos__
		/* (a download does not say what it is for) */
		fetch->page = dest != NULL && fetch->postdata->type ==
				FETCH_POSTDATA_NONE &&
				(DEST("document") || DEST("iframe"));
#endif
		if (dest == NULL) {
			dest = "document";
			dl = 8;
		}
		if (!own) {
			const char *acc = "Accept: */*";
			if (DEST("image"))
				acc = "Accept: image/webp,image/png,"
					"image/svg+xml,image/*;q=0.8,*/*;q=0.5";
			else if (DEST("style"))
				acc = "Accept: text/css,*/*;q=0.1";
			else if (DEST("document") || DEST("iframe") ||
				 DEST("object"))
				acc = "Accept: text/html,application/xhtml+xml,"
					"application/xml;q=0.9,*/*;q=0.8";
			APPEND(fetch->headers, acc);
		}
		if (DEST("document") || DEST("iframe")) {
			APPEND(fetch->headers, "Upgrade-Insecure-Requests: 1");
		}
		if (fetch_curl_secure_url(url)) {
			const char *mode = (DEST("document") || DEST("iframe")) ?
				"navigate" : (DEST("empty") || DEST("font")) ?
				"cors" : "no-cors";
			const char *init = org != NULL ? org : ref;
			snprintf(s, sizeof s, "Sec-Fetch-Dest: %.*s", (int)dl, dest);
			APPEND(fetch->headers, s);
			snprintf(s, sizeof s, "Sec-Fetch-Mode: %s", mode);
			APPEND(fetch->headers, s);
			snprintf(s, sizeof s, "Sec-Fetch-Site: %s",
				 fetch_curl_fetch_site(url, init,
					DEST("document") || DEST("iframe")));
			APPEND(fetch->headers, s);
			if (user && (DEST("document") || DEST("iframe"))) {
				APPEND(fetch->headers, "Sec-Fetch-User: ?1");
			}
		}
#undef DEST
	}

	if (nsoption_charp(accept_charset) != NULL &&
	    nsoption_charp(accept_charset)[0] != '\0') {
		char s[80];
		snprintf(s, sizeof s, "Accept-Charset: %s, *;q=0.1",
			 nsoption_charp(accept_charset));
		s[sizeof s - 1] = 0;
		APPEND(fetch->headers, s);
	}

	if (nsoption_bool(do_not_track) == true) {
		APPEND(fetch->headers, "DNT: 1");
	}

	/* And add any headers specified by the caller (a script's request
	 * method comes as the X-NetSurf-Method pseudo header) */
	for (i = 0; headers[i] != NULL; i++) {
		if (strncasecmp(headers[i], "X-NetSurf-Dest:", 15) == 0)
			continue;
		if (strncasecmp(headers[i], "X-NetSurf-Cookies:", 18) == 0) {
			fetch->no_cookies = true;
			continue;
		}
		if (strncasecmp(headers[i], "X-NetSurf-Method:", 17) == 0) {
			const char *m = headers[i] + 17;
			while (*m == ' ')
				m++;
			free(fetch->method);
			fetch->method = strdup(m);
			continue;
		}
		APPEND(fetch->headers, headers[i]);
	}

	return fetch;

#undef APPEND

failed:
	if (fetch->host != NULL)
		lwc_string_unref(fetch->host);

	nsurl_unref(fetch->url);
	fetch_curl_free_postdata(fetch->postdata);
	curl_slist_free_all(fetch->headers);
	free(fetch);
	return NULL;
}


#ifdef WITH_OPENSSL

/**
 * Retrieve the ssl cert chain for the fetch, creating a blank one if needed
 */
static struct cert_chain *
fetch_curl_get_cached_chain(struct curl_fetch_info *f)
{
	struct cert_chain *chain;

	chain = hashmap_lookup(curl_fetch_ssl_hashmap, f->url);
	if (chain == NULL) {
		chain = hashmap_insert(curl_fetch_ssl_hashmap, f->url);
	}

	return chain;
}

/**
 * Report the certificate information in the fetch to the users
 */
static void
fetch_curl_store_certs_in_cache(struct curl_fetch_info *f)
{
	size_t depth;
	BIO *mem;
	BUF_MEM *buf[MAX_CERT_DEPTH];
	struct cert_chain chain, *cached_chain;
	struct cert_info *certs;

	memset(&chain, 0, sizeof(chain));

	certs = f->cert_data;
	chain.depth = f->cert_depth + 1; /* 0 indexed certificate depth */

	for (depth = 0; depth < chain.depth; depth++) {
		if (certs[depth].cert == NULL) {
			/* This certificate is missing, skip it */
			chain.certs[depth].err = SSL_CERT_ERR_CERT_MISSING;
			continue;
		}

		/* error code (if any) */
		switch (certs[depth].err) {
		case X509_V_OK:
			chain.certs[depth].err = SSL_CERT_ERR_OK;
			break;

		case X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT:
			/* fallthrough */
		case X509_V_ERR_UNABLE_TO_DECODE_ISSUER_PUBLIC_KEY:
			chain.certs[depth].err = SSL_CERT_ERR_BAD_ISSUER;
			break;

		case X509_V_ERR_UNABLE_TO_DECRYPT_CERT_SIGNATURE:
			/* fallthrough */
		case X509_V_ERR_UNABLE_TO_DECRYPT_CRL_SIGNATURE:
			/* fallthrough */
		case X509_V_ERR_CERT_SIGNATURE_FAILURE:
			/* fallthrough */
		case X509_V_ERR_CRL_SIGNATURE_FAILURE:
			chain.certs[depth].err = SSL_CERT_ERR_BAD_SIG;
			break;

		case X509_V_ERR_CERT_NOT_YET_VALID:
			/* fallthrough */
		case X509_V_ERR_CRL_NOT_YET_VALID:
			chain.certs[depth].err = SSL_CERT_ERR_TOO_YOUNG;
			break;

		case X509_V_ERR_CERT_HAS_EXPIRED:
			/* fallthrough */
		case X509_V_ERR_CRL_HAS_EXPIRED:
			chain.certs[depth].err = SSL_CERT_ERR_TOO_OLD;
			break;

		case X509_V_ERR_DEPTH_ZERO_SELF_SIGNED_CERT:
			chain.certs[depth].err = SSL_CERT_ERR_SELF_SIGNED;
			break;

		case X509_V_ERR_SELF_SIGNED_CERT_IN_CHAIN:
			chain.certs[depth].err = SSL_CERT_ERR_CHAIN_SELF_SIGNED;
			break;

		case X509_V_ERR_CERT_REVOKED:
			chain.certs[depth].err = SSL_CERT_ERR_REVOKED;
			break;

		case X509_V_ERR_HOSTNAME_MISMATCH:
			chain.certs[depth].err = SSL_CERT_ERR_HOSTNAME_MISMATCH;
			break;

		default:
			chain.certs[depth].err = SSL_CERT_ERR_UNKNOWN;
			break;
		}

		/*
		 * get certificate in Distinguished Encoding Rules (DER) format.
		 */
		mem = BIO_new(BIO_s_mem());
		i2d_X509_bio(mem, certs[depth].cert);
		BIO_get_mem_ptr(mem, &buf[depth]);
		(void) BIO_set_close(mem, BIO_NOCLOSE);
		BIO_free(mem);

		chain.certs[depth].der = (uint8_t *)buf[depth]->data;
		chain.certs[depth].der_length = buf[depth]->length;
	}

	/* Now dup that chain into the cache */
	cached_chain = fetch_curl_get_cached_chain(f);
	if (cert_chain_dup_into(&chain, cached_chain) != NSERROR_OK) {
		/* Something went wrong storing the chain, give up */
		hashmap_remove(curl_fetch_ssl_hashmap, f->url);
	}

	/* release the openssl memory buffer */
	for (depth = 0; depth < chain.depth; depth++) {
		if (chain.certs[depth].err == SSL_CERT_ERR_CERT_MISSING) {
			continue;
		}
		if (buf[depth] != NULL) {
			BUF_MEM_free(buf[depth]);
		}
	}
}

/**
 * OpenSSL Certificate verification callback
 *
 * Called for each certificate in a chain being verified. OpenSSL
 * calls this in deepest first order from the certificate authority to
 * the peer certificate at position 0.
 *
 * Each certificate is stored in the fetch context the first time it
 * is presented. If an error is encountered it is only returned for
 * the peer certificate at position 0 allowing the enumeration of the
 * entire chain not stopping early at the depth of the erroring
 * certificate.
 *
 * \param verify_ok 0 if the caller has already determined the chain
 *                   has errors else 1
 * \param x509_ctx certificate context being verified
 * \return 1 to indicate verification should continue and 0 to indicate
 *          verification should stop.
 */
static int
fetch_curl_verify_callback(int verify_ok, X509_STORE_CTX *x509_ctx)
{
	int depth;
	struct curl_fetch_info *fetch;

	depth = X509_STORE_CTX_get_error_depth(x509_ctx);
	fetch = X509_STORE_CTX_get_app_data(x509_ctx);

	/* certificate chain is excessively deep so fail verification */
	if (depth >= MAX_CERT_DEPTH) {
		X509_STORE_CTX_set_error(x509_ctx,
					 X509_V_ERR_CERT_CHAIN_TOO_LONG);
		return 0;
	}

	/* record the max depth */
	if (depth > fetch->cert_depth) {
		fetch->cert_depth = depth;
	}

	/* save the certificate by incrementing the reference count and
	 * keeping a pointer.
	 */
	if (!fetch->cert_data[depth].cert) {
		fetch->cert_data[depth].cert = X509_STORE_CTX_get_current_cert(x509_ctx);
		ns_X509_up_ref(fetch->cert_data[depth].cert);
		fetch->cert_data[depth].err = X509_STORE_CTX_get_error(x509_ctx);
	}

	/* allow certificate chain to be completed */
	if (depth > 0) {
		verify_ok = 1;
	} else {
		/* search for deeper certificates in the chain with errors */
		for (depth = fetch->cert_depth; depth > 0; depth--) {
			if (fetch->cert_data[depth].err != 0) {
				/* error in previous certificate so fail verification */
				verify_ok = 0;
				X509_STORE_CTX_set_error(x509_ctx, fetch->cert_data[depth].err);
			}
		}
	}

	return verify_ok;
}


/**
 * OpenSSL certificate chain verification callback
 *
 * Verifies certificate chain by calling standard implementation after
 * setting up context for the certificate callback.
 *
 * \param x509_ctx The certificate store to validate
 * \param parm The fetch context.
 * \return 1 to indicate verification success and 0 to indicate verification failure.
 */
static int fetch_curl_cert_verify_callback(X509_STORE_CTX *x509_ctx, void *parm)
{
	struct curl_fetch_info *f = (struct curl_fetch_info *) parm;
	int ok;
	X509_VERIFY_PARAM *vparam;

	/* Configure the verification parameters to include hostname */
	vparam = X509_STORE_CTX_get0_param(x509_ctx);
	X509_VERIFY_PARAM_set_hostflags(vparam, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);

	ok = X509_VERIFY_PARAM_set1_host(vparam,
					 lwc_string_data(f->host),
					 lwc_string_length(f->host));

	/* Store fetch struct in context for verify callback */
	if (ok) {
		ok = X509_STORE_CTX_set_app_data(x509_ctx, parm);
	}

	/* verify the certificate chain using standard call */
	if (ok) {
		ok = X509_verify_cert(x509_ctx);
	}

	fetch_curl_store_certs_in_cache(f);

	return ok;
}


/**
 * cURL SSL setup callback
 *
 * \param curl_handle The curl handle to perform the ssl operation on.
 * \param _sslctx The ssl context.
 * \param parm The callback context.
 * \return A curl result code.
 */
static CURLcode
fetch_curl_sslctxfun(CURL *curl_handle, void *_sslctx, void *parm)
{
	struct curl_fetch_info *f = (struct curl_fetch_info *) parm;
	SSL_CTX *sslctx = _sslctx;
	long options = SSL_OP_ALL | SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3 |
			SSL_OP_NO_TLSv1 | SSL_OP_NO_TLSv1_1;

	/* set verify callback for each certificate in chain */
	SSL_CTX_set_verify(sslctx, SSL_VERIFY_PEER, fetch_curl_verify_callback);

	/* set callback used to verify certificate chain */
	SSL_CTX_set_cert_verify_callback(sslctx,
					 fetch_curl_cert_verify_callback,
					 parm);

	if (f->downgrade_tls) {
		/* Disable TLS 1.3 if the server can't cope with it */
#ifdef SSL_OP_NO_TLSv1_3
		options |= SSL_OP_NO_TLSv1_3;
#endif
#ifdef SSL_MODE_SEND_FALLBACK_SCSV
		/* Ensure server rejects the connection if downgraded too far */
		SSL_CTX_set_mode(sslctx, SSL_MODE_SEND_FALLBACK_SCSV);
#endif
	}

	/* a ClientHello like a browser's: no OpenSSL-only extensions
	 * (encrypt_then_mac, post_handshake_auth, which curl turns on),
	 * the certificate status request browsers make, and their groups
	 * and signature algorithms in their order */
#ifdef SSL_OP_NO_ENCRYPT_THEN_MAC
	options |= SSL_OP_NO_ENCRYPT_THEN_MAC;
#endif
	SSL_CTX_set_options(sslctx, options);
	SSL_CTX_set_post_handshake_auth(sslctx, 0);
	SSL_CTX_set_tlsext_status_type(sslctx, TLSEXT_STATUSTYPE_ocsp);
	SSL_CTX_set1_groups_list(sslctx, "X25519:P-256:P-384:P-521");
	SSL_CTX_set1_sigalgs_list(sslctx,
		"ECDSA+SHA256:rsa_pss_rsae_sha256:RSA+SHA256:"
		"ECDSA+SHA384:rsa_pss_rsae_sha384:RSA+SHA384:"
		"rsa_pss_rsae_sha512:RSA+SHA512:RSA+SHA1");

#ifdef SSL_OP_NO_TICKET
	SSL_CTX_clear_options(sslctx, SSL_OP_NO_TICKET);
#endif

	return CURLE_OK;
}


#endif /* WITH_OPENSSL */


/**
 * Report the certificate information in the fetch to the users
 */
static void
fetch_curl_report_certs_upstream(struct curl_fetch_info *f)
{
	fetch_msg msg;
	struct cert_chain *chain;

	chain = hashmap_lookup(curl_fetch_ssl_hashmap, f->url);

	if (chain != NULL) {
		msg.type = FETCH_CERTS;
		msg.data.chain = chain;

		fetch_send_callback(&msg, f->fetch_handle);
	}

	f->sent_ssl_chain = true;
}

#if LIBCURL_VERSION_NUM >= 0x073800 /* 7.56.0 depricated curl_formadd */

/**
 * curl mime data context
 */
struct curl_mime_ctx {
	char *buffer;
	curl_off_t size;
	curl_off_t position;
};

static size_t mime_data_read_callback(char *buffer, size_t size, size_t nitems, void *arg)
{
	struct curl_mime_ctx *mctx = (struct curl_mime_ctx *) arg;
	curl_off_t sz = mctx->size - mctx->position;

	nitems *= size;
	if(sz > (curl_off_t)nitems) {
		sz = nitems;
	}
	if(sz) {
		memcpy(buffer, mctx->buffer + mctx->position, sz);
	}
	mctx->position += sz;
	return sz;
}

static int mime_data_seek_callback(void *arg, curl_off_t offset, int origin)
{
	struct curl_mime_ctx *mctx = (struct curl_mime_ctx *) arg;

	switch(origin) {
	case SEEK_END:
		offset += mctx->size;
		break;
	case SEEK_CUR:
		offset += mctx->position;
		break;
	}

	if(offset < 0) {
		return CURL_SEEKFUNC_FAIL;
	}
	mctx->position = offset;
	return CURL_SEEKFUNC_OK;
}

static void mime_data_free_callback(void *arg)
{
	struct curl_mime_ctx *mctx = (struct curl_mime_ctx *) arg;
	free(mctx);
}

/**
 * Convert a POST data list to a libcurl curl_mime.
 *
 * \param chandle curl fetch handle.
 * \param multipart limked list of struct ::fetch_multipart forming post data.
 */
static curl_mime *
fetch_curl_postdata_convert(CURL *chandle,
			    const struct fetch_multipart_data *multipart)
{
	curl_mime *cmime;
	curl_mimepart *part;
	CURLcode code = CURLE_OK;
	size_t value_len;

	cmime = curl_mime_init(chandle);
	if (cmime == NULL) {
		NSLOG(netsurf, WARNING, "postdata conversion failed to curl mime context");
		return NULL;
	}

	/* iterate post data */
	for (; multipart != NULL; multipart = multipart->next) {
		part = curl_mime_addpart(cmime);
		if (part == NULL) {
			goto convert_failed;
		}

		code = curl_mime_name(part, multipart->name);
		if (code != CURLE_OK) {
			goto convert_failed;
		}

		value_len = strlen(multipart->value);

		if (multipart->bytes != NULL) {
			/* a file held in memory */
			struct curl_mime_ctx *cb_ctx = malloc(sizeof *cb_ctx);
			if (cb_ctx == NULL) {
				goto convert_failed;
			}
			cb_ctx->buffer = (char *)multipart->bytes;
			cb_ctx->size = multipart->bytes_len;
			cb_ctx->position = 0;
			code = curl_mime_data_cb(part, multipart->bytes_len,
						 mime_data_read_callback,
						 mime_data_seek_callback,
						 mime_data_free_callback,
						 cb_ctx);
			if (code != CURLE_OK) {
				free(cb_ctx);
				goto convert_failed;
			}
			code = curl_mime_filename(part, multipart->value);
			if (code == CURLE_OK)
				code = curl_mime_type(part, multipart->mime ?
						multipart->mime :
						"application/octet-stream");
			if (code != CURLE_OK) {
				goto convert_failed;
			}

		} else if (multipart->file && value_len==0) {
			/* file entries with no filename require special handling */
			code=curl_mime_data(part, multipart->value, value_len);
			if (code != CURLE_OK) {
				goto convert_failed;
			}

			code = curl_mime_filename(part, "");
			if (code != CURLE_OK) {
				goto convert_failed;
			}

			code = curl_mime_type(part, "application/octet-stream");
			if (code != CURLE_OK) {
				goto convert_failed;
			}

		} else if(multipart->file) {
			/* file entry */
			nserror ret;
			char *leafname = NULL;
			char *mimetype = NULL;

			code = curl_mime_filedata(part, multipart->rawfile);
			if (code != CURLE_OK) {
				goto convert_failed;
			}

			ret = guit->file->basename(multipart->value, &leafname, NULL);
			if (ret != NSERROR_OK) {
				goto convert_failed;
			}
			code = curl_mime_filename(part, leafname);
			free(leafname);
			if (code != CURLE_OK) {
				goto convert_failed;
			}

			mimetype = multipart->mime != NULL ?
				strdup(multipart->mime) :
				guit->fetch->mimetype(multipart->value);
			if (mimetype == NULL) {
				mimetype=strdup("text/plain");
			}
			if (mimetype == NULL) {
				goto convert_failed;
			}
			code = curl_mime_type(part, mimetype);
			free(mimetype);
			if (code != CURLE_OK) {
				goto convert_failed;
			}

		} else {
			/* make the curl mime reference the existing multipart
			 * data which requires use of a callback and context.
			 */
			struct curl_mime_ctx *cb_ctx;
			cb_ctx = malloc(sizeof(struct curl_mime_ctx));
			if (cb_ctx == NULL) {
				goto convert_failed;
			}
			cb_ctx->buffer = multipart->value;
			cb_ctx->size = value_len;
			cb_ctx->position = 0;
			code = curl_mime_data_cb(part,
						 value_len,
						 mime_data_read_callback,
						 mime_data_seek_callback,
						 mime_data_free_callback,
						 cb_ctx);
			if (code != CURLE_OK) {
				free(cb_ctx);
				goto convert_failed;
			}
		}
	}

	return cmime;

convert_failed:
	NSLOG(netsurf, WARNING, "postdata conversion failed with curl code: %d", code);
	curl_mime_free(cmime);
	return NULL;
}

#else /* LIBCURL_VERSION_NUM >= 0x073800 */

/**
 * Convert a list of struct ::fetch_multipart_data to a list of
 * struct curl_httppost for libcurl.
 */
static struct curl_httppost *
fetch_curl_postdata_convert(CURL *chandle,
			    const struct fetch_multipart_data *control)
{
	struct curl_httppost *post = NULL, *last = NULL;
	CURLFORMcode code;
	nserror ret;

	for (; control; control = control->next) {
		if (control->file) {
			char *leafname = NULL;
			ret = guit->file->basename(control->value, &leafname, NULL);
			if (ret != NSERROR_OK) {
				continue;
			}

			/* We have to special case filenames of "", so curl
			 * a) actually attempts the fetch and
			 * b) doesn't attempt to open the file ""
			 */
			if (control->value[0] == '\0') {
				/* dummy buffer - needs to be static so
				 * pointer's still valid when we go out
				 * of scope (not that libcurl should be
				 * attempting to access it, of course).
				 */
				static char buf;

				code = curl_formadd(&post, &last,
						    CURLFORM_COPYNAME, control->name,
						    CURLFORM_BUFFER, control->value,
						    /* needed, as basename("") == "." */
						    CURLFORM_FILENAME, "",
						    CURLFORM_BUFFERPTR, &buf,
						    CURLFORM_BUFFERLENGTH, 0,
						    CURLFORM_CONTENTTYPE,
						    "application/octet-stream",
						    CURLFORM_END);
				if (code != CURL_FORMADD_OK)
					NSLOG(netsurf, INFO,
					      "curl_formadd: %d (%s)", code,
					      control->name);
			} else {
				char *mimetype = guit->fetch->mimetype(control->value);
				code = curl_formadd(&post, &last,
						    CURLFORM_COPYNAME, control->name,
						    CURLFORM_FILE, control->rawfile,
						    CURLFORM_FILENAME, leafname,
						    CURLFORM_CONTENTTYPE,
						    (mimetype != 0 ? mimetype : "text/plain"),
						    CURLFORM_END);
				if (code != CURL_FORMADD_OK)
					NSLOG(netsurf, INFO,
					      "curl_formadd: %d (%s=%s)",
					      code,
					      control->name,
					      control->value);
				free(mimetype);
			}
			free(leafname);
		} else {
			code = curl_formadd(&post, &last,
					    CURLFORM_COPYNAME, control->name,
					    CURLFORM_COPYCONTENTS, control->value,
					    CURLFORM_END);
			if (code != CURL_FORMADD_OK)
				NSLOG(netsurf, INFO,
				      "curl_formadd: %d (%s=%s)", code,
				      control->name, control->value);
		}
	}

	return post;
}

#endif  /* LIBCURL_VERSION_NUM >= 0x073800 */

/**
 * Setup multipart post data
 */
static CURLcode fetch_curl_set_postdata(struct curl_fetch_info *f)
{
	CURLcode code = CURLE_OK;

#undef SETOPT
#define SETOPT(option, value) { \
	code = curl_easy_setopt(f->curl_handle, option, value);	\
	if (code != CURLE_OK)					\
		return code;					\
	}

	switch (f->postdata->type) {
	case FETCH_POSTDATA_NONE:
		SETOPT(CURLOPT_POSTFIELDS, NULL);
		SETOPT(NSCURL_POSTDATA_CURLOPT, NULL);
		SETOPT(CURLOPT_HTTPGET, 1L);
		break;

	case FETCH_POSTDATA_URLENC:
		SETOPT(NSCURL_POSTDATA_CURLOPT, NULL);
		SETOPT(CURLOPT_HTTPGET, 0L);
		SETOPT(CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t) -1);
		SETOPT(CURLOPT_POSTFIELDS, f->postdata->data.urlenc);
		break;

	case FETCH_POSTDATA_MULTIPART:
		if (f->postdata->data.multipart->whole) {
			/* a body of any bytes */
			SETOPT(NSCURL_POSTDATA_CURLOPT, NULL);
			SETOPT(CURLOPT_HTTPGET, 0L);
			SETOPT(CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)
				f->postdata->data.multipart->bytes_len);
			SETOPT(CURLOPT_POSTFIELDS,
				f->postdata->data.multipart->bytes);
			break;
		}
		SETOPT(CURLOPT_POSTFIELDS, NULL);
		SETOPT(CURLOPT_HTTPGET, 0L);
		if (f->curl_postdata == NULL) {
			f->curl_postdata =
				fetch_curl_postdata_convert(f->curl_handle,
							    f->postdata->data.multipart);
		}
		SETOPT(NSCURL_POSTDATA_CURLOPT, f->curl_postdata);
		break;
	}
	return code;
}

/**
 * The name to give a server: our own, with one exception.
 *
 * Google's sign-in refuses every browser it does not know by name, and with
 * it all sites that offer "Continue with Google".  Only its sign-in host is
 * told otherwise (the user's decision, 2026-12-23).
 */
static const char *fetch_curl_user_agent(struct nsurl *url)
{
#ifdef __webos__
	static const char google[] = "https://accounts.google.com/";

	if (strncmp(nsurl_access(url), google, sizeof(google) - 1) == 0)
		return "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
			"(KHTML, like Gecko) Chrome/138.0.0.0 Safari/537.36";
#endif
	return user_agent_string();
}

/**
 * Set options specific for a fetch.
 *
 * \param f The fetch to set options on.
 * \return A curl result code.
 */
static CURLcode fetch_curl_set_options(struct curl_fetch_info *f)
{
	CURLcode code;
	const char *auth;

#undef SETOPT
#define SETOPT(option, value) { \
	code = curl_easy_setopt(f->curl_handle, option, value);	\
	if (code != CURLE_OK)					\
		return code;					\
	}

	SETOPT(CURLOPT_URL, nsurl_access(f->url));
	SETOPT(CURLOPT_PRIVATE, f);
	SETOPT(CURLOPT_WRITEDATA, f);
	SETOPT(CURLOPT_WRITEHEADER, f);
	SETOPT(NSCURLOPT_PROGRESS_DATA, f);
	SETOPT(CURLOPT_HTTPHEADER, f->headers);
	/* (it can differ from page to page: a site's mobile pages) */
	SETOPT(CURLOPT_USERAGENT, fetch_curl_user_agent(f->url));
	code = fetch_curl_set_postdata(f);
	if (code != CURLE_OK) {
		return code;
	}
	/* handles are reused: always set (or clear) the method */
	if (f->method != NULL && strcmp(f->method, "HEAD") == 0) {
		SETOPT(CURLOPT_CUSTOMREQUEST, NULL);
		SETOPT(CURLOPT_NOBODY, 1L);
	} else {
		SETOPT(CURLOPT_NOBODY, 0L);
		if (f->postdata->type == FETCH_POSTDATA_NONE &&
		    f->method == NULL) {
			/* NOBODY=0 can leave curl in POST mode */
			SETOPT(CURLOPT_HTTPGET, 1L);
		}
		SETOPT(CURLOPT_CUSTOMREQUEST, f->method);
	}

	f->cookie_string = f->no_cookies ? NULL :
			urldb_get_cookie(f->url, true);
	if (f->cookie_string) {
		SETOPT(CURLOPT_COOKIE, f->cookie_string);
	} else {
		SETOPT(CURLOPT_COOKIE, NULL);
	}

	if ((auth = urldb_get_auth_details(f->url, NULL)) != NULL) {
		SETOPT(CURLOPT_HTTPAUTH, CURLAUTH_BASIC);
		SETOPT(CURLOPT_USERPWD, auth);
	} else {
		SETOPT(CURLOPT_USERPWD, NULL);
	}

	/* set up proxy options */
	if (nsoption_bool(http_proxy) &&
	    (nsoption_charp(http_proxy_host) != NULL) &&
	    (strncmp(nsurl_access(f->url), "file:", 5) != 0)) {
		SETOPT(CURLOPT_PROXY, nsoption_charp(http_proxy_host));
		SETOPT(CURLOPT_PROXYPORT, (long) nsoption_int(http_proxy_port));

#if LIBCURL_VERSION_NUM >= 0x071304
		/* Added in 7.19.4 */
		/* setup the omission list */
		SETOPT(CURLOPT_NOPROXY, nsoption_charp(http_proxy_noproxy));
#endif

		if (nsoption_int(http_proxy_auth) != OPTION_HTTP_PROXY_AUTH_NONE) {
			SETOPT(CURLOPT_PROXYAUTH,
			       nsoption_int(http_proxy_auth) ==
					OPTION_HTTP_PROXY_AUTH_BASIC ?
					(long) CURLAUTH_BASIC :
					(long) CURLAUTH_NTLM);
			snprintf(fetch_proxy_userpwd,
					sizeof fetch_proxy_userpwd,
					"%s:%s",
				 nsoption_charp(http_proxy_auth_user),
				 nsoption_charp(http_proxy_auth_pass));
			SETOPT(CURLOPT_PROXYUSERPWD, fetch_proxy_userpwd);
		}
	} else {
		SETOPT(CURLOPT_PROXY, NULL);
	}

	/* Force-enable SSL session ID caching, as some distros are odd. */
	SETOPT(CURLOPT_SSL_SESSIONID_CACHE, 1);

	if (urldb_get_cert_permissions(f->url)) {
		/* Disable certificate verification */
		SETOPT(CURLOPT_SSL_VERIFYPEER, 0L);
		SETOPT(CURLOPT_SSL_VERIFYHOST, 0L);
		if (curl_with_openssl) {
			SETOPT(CURLOPT_SSL_CTX_FUNCTION, NULL);
			SETOPT(CURLOPT_SSL_CTX_DATA, NULL);
		}
	} else {
		/* do verification */
		SETOPT(CURLOPT_SSL_VERIFYPEER, 1L);
		SETOPT(CURLOPT_SSL_VERIFYHOST, 2L);
#ifdef WITH_OPENSSL
		if (curl_with_openssl) {
			SETOPT(CURLOPT_SSL_CTX_FUNCTION, fetch_curl_sslctxfun);
			SETOPT(CURLOPT_SSL_CTX_DATA, f);
		}
#endif
	}

	return CURLE_OK;
}

/**
 * Initiate a fetch from the queue.
 *
 * \param fetch fetch to use to fetch content.
 * \param handle CURL handle to be used to fetch the content.
 * \return true if the fetch was successfully initiated else false.
 */
static bool
fetch_curl_initiate_fetch(struct curl_fetch_info *fetch, CURL *handle)
{
	CURLcode code;
	CURLMcode codem;

	fetch->curl_handle = handle;

	/* Initialise the handle */
	code = fetch_curl_set_options(fetch);
	if (code != CURLE_OK) {
		fetch->curl_handle = 0;
		/* The handle maybe went bad, eat it */
		NSLOG(netsurf, WARNING, "cURL handle maybe went bad, retry later");
		curl_easy_cleanup(handle);
		return false;
	}

	/* add to the global curl multi handle */
	codem = curl_multi_add_handle(fetch_curl_multi, fetch->curl_handle);
	assert(codem == CURLM_OK || codem == CURLM_CALL_MULTI_PERFORM);

	if (fetches_begun == NULL)
		nsu_getmonotonic_ms(&fetch_last_turn);
	fetch->waited = fetch_waited_ms;
	fetch->next = fetches_begun;
	fetches_begun = fetch;

	return true;
}


/**
 * Find a CURL handle to use to dispatch a job
 */
static CURL *fetch_curl_get_handle(lwc_string *host)
{
	struct cache_handle *h;
	CURL *ret;
	RING_FINDBYLWCHOST(curl_handle_ring, h, host);
	if (h) {
		ret = h->handle;
		lwc_string_unref(h->host);
		RING_REMOVE(curl_handle_ring, h);
		free(h);
	} else {
		ret = curl_easy_duphandle(fetch_blank_curl);
	}
	return ret;
}


/**
 * Dispatch a single job
 */
static bool fetch_curl_start(void *vfetch)
{
	struct curl_fetch_info *fetch = (struct curl_fetch_info*)vfetch;
	if (inside_curl) {
		NSLOG(netsurf, DEBUG, "Deferring fetch because we're inside cURL");
		return false;
	}
	return fetch_curl_initiate_fetch(fetch,
			fetch_curl_get_handle(fetch->host));
}

/**
 * Cache a CURL handle for the provided host (if wanted)
 */
static void fetch_curl_cache_handle(CURL *handle, lwc_string *host)
{
#if LIBCURL_VERSION_NUM >= 0x071e00
	/* 7.30.0 or later has its own connection caching; suppress ours */
	curl_easy_cleanup(handle);
	return;
#else
	struct cache_handle *h = 0;
	int c;
	RING_FINDBYLWCHOST(curl_handle_ring, h, host);
	if (h) {
		/* Already have a handle cached for this hostname */
		curl_easy_cleanup(handle);
		return;
	}
	/* We do not have a handle cached, first up determine if the cache is full */
	RING_GETSIZE(struct cache_handle, curl_handle_ring, c);
	if (c >= nsoption_int(max_cached_fetch_handles)) {
		/* Cache is full, so, we rotate the ring by one and
		 * replace the oldest handle with this one. We do this
		 * without freeing/allocating memory (except the
		 * hostname) and without removing the entry from the
		 * ring and then re-inserting it, in order to be as
		 * efficient as we can.
		 */
		if (curl_handle_ring != NULL) {
			h = curl_handle_ring;
			curl_handle_ring = h->r_next;
			curl_easy_cleanup(h->handle);
			h->handle = handle;
			lwc_string_unref(h->host);
			h->host = lwc_string_ref(host);
		} else {
			/* Actually, we don't want to cache any handles */
			curl_easy_cleanup(handle);
		}

		return;
	}
	/* The table isn't full yet, so make a shiny new handle to add to the ring */
	h = (struct cache_handle*)malloc(sizeof(struct cache_handle));
	h->handle = handle;
	h->host = lwc_string_ref(host);
	RING_INSERT(curl_handle_ring, h);
#endif
}


/**
 * Clean up the provided fetch object and free it.
 *
 * Will prod the queue afterwards to allow pending requests to be initiated.
 */
static void fetch_curl_stop(struct curl_fetch_info *f)
{
	CURLMcode codem;

	assert(f);
	NSLOG(netsurf, INFO, "fetch %p, url '%s'", f, nsurl_access(f->url));

	if (f->curl_handle) {
		fetch_curl_over(f);
		/* remove from curl multi handle */
		codem = curl_multi_remove_handle(fetch_curl_multi,
				f->curl_handle);
		assert(codem == CURLM_OK);
		/* Put this curl handle into the cache if wanted. */
		fetch_curl_cache_handle(f->curl_handle, f->host);
		f->curl_handle = 0;
	}

	fetch_remove_from_queues(f->fetch_handle);
}


/**
 * Abort a fetch.
 */
static void fetch_curl_abort(void *vf)
{
	struct curl_fetch_info *f = (struct curl_fetch_info *)vf;
	assert(f);
	NSLOG(netsurf, INFO, "fetch %p, url '%s'", f, nsurl_access(f->url));
	if (f->in_done) {
		/* aborted from its own done callback: already stopped and
		 * off the queues; fetch_curl_done frees it */
		f->abort = true;
		return;
	}
	if (f->curl_handle) {
		if (inside_curl) {
			NSLOG(netsurf, DEBUG, "Deferring cleanup");
			f->abort = true;
		} else {
			NSLOG(netsurf, DEBUG, "Immediate abort");
			fetch_curl_stop(f);
			fetch_free(f->fetch_handle);
		}
	} else {
		fetch_remove_from_queues(f->fetch_handle);
		fetch_free(f->fetch_handle);
	}
}


/**
 * Free a fetch structure and associated resources.
 */
static void fetch_curl_free(void *vf)
{
	struct curl_fetch_info *f = (struct curl_fetch_info *)vf;
	int i;

	if (f->curl_handle) {
		fetch_curl_over(f);
		curl_easy_cleanup(f->curl_handle);
	}
	nsurl_unref(f->url);
	lwc_string_unref(f->host);
#ifdef __webos__
	free(f->held[0]);
	free(f->held[1]);
	free(f->icy_name);
#endif
	free(f->location);
	free(f->method);
	free(f->cookie_string);
	free(f->realm);
	if (f->headers) {
		curl_slist_free_all(f->headers);
	}
	fetch_curl_free_postdata(f->postdata);
	NSCURL_POSTDATA_FREE(f->curl_postdata);

	/* free certificate data */
	for (i = 0; i < MAX_CERT_DEPTH; i++) {
		if (f->cert_data[i].cert != NULL) {
			ns_X509_free(f->cert_data[i].cert);
		}
	}

	free(f);
}


#ifdef __webos__
/* Sound and video opened as a page (a station's "listen live" link): a
 * player for it is shown, as browsers do, and it is not downloaded.  The
 * page has the address of the sound, so Back, Reload and bookmarks work. */

/** what kind of media a Content-Type value is, 0 for one not played here */
static char fetch_curl_media_kind(const char *t)
{
	static const struct { const char *type; char kind; } known[] = {
		{ "audio/mpeg", 'a' }, { "audio/mp3", 'a' },
		{ "audio/mp4", 'a' }, { "audio/m4a", 'a' },
		{ "audio/x-m4a", 'a' }, { "audio/aac", 'a' },
		{ "audio/aacp", 'a' }, { "audio/ogg", 'a' },
		{ "application/ogg", 'a' }, { "audio/wav", 'a' },
		{ "audio/x-wav", 'a' }, { "audio/wave", 'a' },
		{ "video/mp4", 'v' }, { "video/x-m4v", 'v' },
		{ "application/vnd.apple.mpegurl", 'l' },
		{ "application/x-mpegurl", 'l' }, { "audio/x-mpegurl", 'l' },
		{ "audio/mpegurl", 'l' }, { "audio/x-scpls", 'l' },
		{ "application/pls+xml", 'l' },
	};
	size_t i, n;

	while (*t == ' ' || *t == '\t')
		t++;
	n = strcspn(t, "; \t\r\n");
	for (i = 0; i < sizeof known / sizeof known[0]; i++)
		if (strlen(known[i].type) == n &&
		    strncasecmp(t, known[i].type, n) == 0)
			return known[i].kind;
	return 0;
}

static void fetch_curl_send_header(struct curl_fetch_info *f, const char *h)
{
	fetch_msg msg;

	msg.type = FETCH_HEADER;
	msg.data.header_or_data.buf = (const uint8_t *) h;
	msg.data.header_or_data.len = strlen(h);
	fetch_send_callback(&msg, f->fetch_handle);
}

/** a header of a page: true if it is kept until all are here */
static bool fetch_curl_hold_header(struct curl_fetch_info *f,
		const char *data, size_t size)
{
	int which;

	if (size > 5 && (strncasecmp(data, "HTTP/", 5) == 0 ||
			strncasecmp(data, "ICY ", 4) == 0)) {
		/* (another answer: after a redirect or a login) */
		free(f->held[0]);
		free(f->held[1]);
		f->held[0] = f->held[1] = NULL;
		f->media = 0;
		f->attached = false;
		return false;
	}
	if (size > 9 && strncasecmp(data, "icy-name:", 9) == 0) {
		free(f->icy_name);
		f->icy_name = strndup(data + 9, size - 9);
		return false;
	}
	if (size > 20 && strncasecmp(data, "Content-Disposition:", 20) == 0) {
		size_t i = 20;
		while (i < size && data[i] == ' ')
			i++;
		f->attached = size - i >= 10 &&
				strncasecmp(data + i, "attachment", 10) == 0;
		return false;
	}
	if (size > 13 && strncasecmp(data, "Content-Type:", 13) == 0)
		which = 0;
	else if (size > 15 && strncasecmp(data, "Content-Length:", 15) == 0)
		which = 1;
	else
		return false;
	free(f->held[which]);
	f->held[which] = strndup(data, size);
	if (which == 0 && f->held[0] != NULL)
		f->media = fetch_curl_media_kind(f->held[0] + 13);
	return f->held[which] != NULL;
}

/** all headers are here: send on those that were kept, or a page's */
static void fetch_curl_held_headers(struct curl_fetch_info *f)
{
	long code = 0;
	int i;

	curl_easy_getinfo(f->curl_handle, CURLINFO_HTTP_CODE, &code);
	if (code != 200 || f->attached)
		f->media = 0;
	if (f->media != 0) {
		fetch_curl_send_header(f,
				"Content-Type: text/html; charset=utf-8\r\n");
		fetch_curl_send_header(f, "Cache-Control: no-store\r\n");
		return;
	}
	for (i = 0; i < 2; i++)
		if (f->held[i] != NULL)
			fetch_curl_send_header(f, f->held[i]);
}

/** add text to a page, safe in HTML text and quoted attributes */
static size_t fetch_curl_put_text(char *out, size_t o, size_t size,
		const char *t, size_t n)
{
	size_t i;

	for (i = 0; i < n && o + 8 < size; i++) {
		unsigned char c = (unsigned char) t[i];
		if (c < 0x20)
			continue;
		if (c == '<' || c == '>' || c == '&' || c == '"' || c == '\'')
			o += (size_t) sprintf(out + o, "&#%d;", c);
		else
			out[o++] = (char) c;
	}
	out[o] = 0;
	return o;
}

/** the page with the player */
static void fetch_curl_media_page(struct curl_fetch_info *f)
{
	static const char head[] = "<!DOCTYPE html><html><head>"
		"<meta name=\"viewport\" content=\"width=device-width\">"
		"<style>body{font:18px sans-serif;text-align:center;"
		"margin:60px 20px;color:#222;background:#fff}"
		"h1{font-size:26px;overflow-wrap:break-word}p{color:#666}"
		"video{width:640px;max-width:100%;height:360px}</style><title>";
	static const char list[] = "<div id=\"p\"></div><script>"
		"fetch(location.href).then(function(r){return r.text()})"
		".then(function(t){var p=document.getElementById('p'),e,m;"
		"if(/^#EXT-X-/m.test(t)){e=document.createElement('video');"
		"e.src=location.href}else{"
		"m=/^\\s*File\\d+\\s*=\\s*(https?:\\S+)/im.exec(t)||"
		"/^\\s*(https?:\\S+)/im.exec(t);"
		"if(!m){p.textContent='Nothing to play in this list';return}"
		"e=document.createElement('audio');e.src=m[1];"
		"m=/^\\s*Title\\d+\\s*=\\s*(.+)/im.exec(t)||"
		"/^#EXTINF:[^,\\n]*,\\s*(.+)/m.exec(t);"
		"if(m)document.title=document.querySelector('h1').textContent="
		"m[1].trim()}e.controls=true;p.appendChild(e)})</script>";
	const char *url = nsurl_access(f->url), *name, *end;
	size_t ul = strlen(url), size, o = 0, nl, title;
	char *out, *plain = NULL;
	fetch_msg msg;

	/* its name: the station's, the file's or the site's */
	name = f->icy_name;
	if (name != NULL) {
		while (*name == ' ')
			name++;
		nl = strcspn(name, "\r\n");
	} else {
		nl = 0;
	}
	if (nl == 0) {
		end = url + strcspn(url, "?#");
		name = end;
		while (name > url && name[-1] != '/')
			name--;
		nl = (size_t) (end - name);
		if (nl > 0 && url_unescape(name, nl, &nl, &plain) ==
				NSERROR_OK)
			name = plain;
	}
	if (nl < 2) {		/* ("/" or Shoutcast's "/;") */
		name = f->host != NULL ? lwc_string_data(f->host) : "";
		nl = f->host != NULL ? lwc_string_length(f->host) : 0;
	}
	if (nl > 200)
		nl = 200;
	size = sizeof head + sizeof list + nl * 12 + ul * 12 + 512;
	out = malloc(size);
	if (out == NULL) {
		free(plain);
		return;
	}
	o = (size_t) sprintf(out, "%s", head);
	title = o;
	o = fetch_curl_put_text(out, o, size, name, nl);
	fprintf(stderr, "media page: %c %s\n", f->media, out + title);
	o += (size_t) sprintf(out + o, "</title></head><body><h1>");
	o = fetch_curl_put_text(out, o, size, name, nl);
	o += (size_t) sprintf(out + o, "</h1>");
	if (f->media == 'l') {
		o += (size_t) sprintf(out + o, "%s", list);
	} else {
		o += (size_t) sprintf(out + o, f->media == 'v' ?
				"<video controls src=\"" :
				"<audio controls src=\"");
		o = fetch_curl_put_text(out, o, size, url, ul);
		o += (size_t) sprintf(out + o, f->media == 'v' ?
				"\"></video>" : "\"></audio>");
		if (f->held[1] != NULL && atoll(f->held[1] + 15) > 0) {
			/* (a radio station never ends: nothing to save) */
			o += (size_t) sprintf(out + o,
					"<p><a download href=\"");
			o = fetch_curl_put_text(out, o, size, url, ul);
			o += (size_t) sprintf(out + o, "\">Save this file</a>");
		}
	}
	free(plain);
	msg.type = FETCH_DATA;
	msg.data.header_or_data.buf = (const uint8_t *) out;
	msg.data.header_or_data.len = o;
	fetch_send_callback(&msg, f->fetch_handle);
	free(out);
}
#endif

/**
 * Find the status code and content type and inform the caller.
 *
 * Return true if the fetch is being aborted.
 */
static bool fetch_curl_process_headers(struct curl_fetch_info *f)
{
	long http_code;
	CURLcode code;
	fetch_msg msg;

	f->had_headers = true;

	if (!f->http_code) {
		code = curl_easy_getinfo(f->curl_handle, CURLINFO_HTTP_CODE,
					 &f->http_code);
		fetch_set_http_code(f->fetch_handle, f->http_code);
		assert(code == CURLE_OK);
	}
	http_code = f->http_code;
	NSLOG(netsurf, INFO, "HTTP status code %li", http_code);

	if ((http_code == 304) && (f->postdata->type==FETCH_POSTDATA_NONE)) {
		/* Not Modified && GET request */
		msg.type = FETCH_NOTMODIFIED;
		fetch_send_callback(&msg, f->fetch_handle);
		return true;
	}

	/* handle HTTP redirects (3xx response codes) */
	if (300 <= http_code && http_code < 400 && f->location != 0) {
		NSLOG(netsurf, INFO, "FETCH_REDIRECT, '%s'", f->location);
		msg.type = FETCH_REDIRECT;
		msg.data.redirect = f->location;
		fetch_send_callback(&msg, f->fetch_handle);
		return true;
	}

	/* handle HTTP 401 (Authentication errors): only a challenge
	 * (WWW-Authenticate) asks for a login; otherwise, as in browsers,
	 * the body is the page (bot checks such as DataDome send 401) */
	if (http_code == 401 && f->www_auth) {
		msg.type = FETCH_AUTH;
		msg.data.auth.realm = f->realm;
		fetch_send_callback(&msg, f->fetch_handle);
		return true;
	}

	/* handle HTTP errors (non 2xx response codes) */
	if (f->only_2xx && strncmp(nsurl_access(f->url), "http", 4) == 0 &&
			(http_code < 200 || 299 < http_code)) {
		msg.type = FETCH_ERROR;
		msg.data.error = messages_get("Not2xx");
		fetch_send_callback(&msg, f->fetch_handle);
		return true;
	}

	if (f->abort)
		return true;

	return false;
}


/**
 * Handle a completed fetch (CURLMSG_DONE from curl_multi_info_read()).
 *
 * \param curl_handle curl easy handle of fetch
 * \param result The result code of the completed fetch.
 */
static void fetch_curl_done(CURL *curl_handle, CURLcode result)
{
	bool finished = false;
	bool error = false;
	bool cert = false;
	bool abort_fetch;
	struct curl_fetch_info *f;
	char **_hideous_hack = (char **) (void *) &f;
	CURLcode code;

	/* find the structure associated with this fetch */
	/* For some reason, cURL thinks CURLINFO_PRIVATE should be a string?! */
	code = curl_easy_getinfo(curl_handle, CURLINFO_PRIVATE, _hideous_hack);
	assert(code == CURLE_OK);

	abort_fetch = f->abort;
	NSLOG(netsurf, INFO, "done %s", nsurl_access(f->url));

	if ((abort_fetch == false) &&
	    (result == CURLE_OK ||
	     ((result == CURLE_WRITE_ERROR) && (f->stopped == false)))) {
		/* fetch completed normally or the server fed us a junk gzip
		 * stream (usually in the form of garbage at the end of the
		 * stream). Curl will have fed us all but the last chunk of
		 * decoded data, which is sad as, if we'd received the last
		 * chunk, too, we'd be able to render the whole object.
		 * As is, we'll just have to accept that the end of the
		 * object will be truncated in this case and leave it to
		 * the content handlers to cope.
		 */
		if (f->stopped ||
		    (!f->had_headers &&	fetch_curl_process_headers(f))) {
			; /* redirect with no body or similar */
		} else {
			finished = true;
		}
	} else if (result == CURLE_PARTIAL_FILE) {
		/* CURLE_PARTIAL_FILE occurs if the received body of a
		 * response is smaller than that specified in the
		 * Content-Length header.
		 */
		if (!f->had_headers && fetch_curl_process_headers(f))
			; /* redirect with partial body, or similar */
		else {
			finished = true;
		}
	} else if (result == CURLE_WRITE_ERROR && f->stopped) {
		/* CURLE_WRITE_ERROR occurs when fetch_curl_data
		 * returns 0, which we use to abort intentionally
		 */
		;
	} else if (result == CURLE_SSL_PEER_CERTIFICATE ||
		   result == CURLE_SSL_CACERT) {
		/* Some kind of failure has occurred.  If we don't know
		 * what happened, we'll have reported unknown errors up
		 * to the user already via the certificate chain error fields.
		 */
		cert = true;
	} else {
		NSLOG(netsurf, INFO, "Unknown cURL response code %d", result);
		error = true;
	}

	fetch_curl_stop(f);
	f->in_done = true;

	if (f->sent_ssl_chain == false) {
		fetch_curl_report_certs_upstream(f);
	}

	if (abort_fetch) {
		; /* fetch was aborted: no callback */
	} else if (finished) {
		fetch_msg msg;
		msg.type = FETCH_FINISHED;
		fetch_send_callback(&msg, f->fetch_handle);
	} else if (cert) {
		/* user needs to validate certificate with issue */
		fetch_msg msg;
		msg.type = FETCH_CERT_ERR;
		fetch_send_callback(&msg, f->fetch_handle);
	} else if (error) {
		fetch_msg msg;
#ifdef __webos__
		if (f->page)
			fprintf(stderr, "open failed (%d): %s\n",
					(int) result, nsurl_access(f->url));
#endif
		switch (result) {
		case CURLE_SSL_CONNECT_ERROR:
			msg.type = FETCH_SSL_ERR;
			break;

		case CURLE_OPERATION_TIMEDOUT:
			msg.type = FETCH_TIMEDOUT;
			msg.data.error = curl_easy_strerror(result);
			break;

		default:
			msg.type = FETCH_ERROR;
			msg.data.error = curl_easy_strerror(result);
		}

		fetch_send_callback(&msg, f->fetch_handle);
	}

	fetch_free(f->fetch_handle);
}


/**
 * HTTP/2 went wrong before an answer came: ask once more with HTTP/1.1, as
 * a server's (or a proxy's) HTTP/2 may be at fault.  Only for what is safe
 * to ask for twice.
 *
 * \return true if it is under way again
 */
static bool fetch_curl_again(CURL *curl_handle, CURLcode result)
{
	struct curl_fetch_info *f;
	char **_hideous_hack = (char **) (void *) &f;

	if (result != CURLE_HTTP2 && result != CURLE_HTTP2_STREAM &&
	    result != CURLE_SEND_ERROR && result != CURLE_SSL_CONNECT_ERROR)
		return false;
	if (curl_easy_getinfo(curl_handle, CURLINFO_PRIVATE,
			_hideous_hack) != CURLE_OK)
		return false;
	if (f->abort || f->stopped || f->had_headers)
		return false;
	if (result == CURLE_SEND_ERROR || result == CURLE_SSL_CONNECT_ERROR) {
		/* The server hung up before it had the whole request, so
		 * nothing was done with it: safe for forms as well.  Busy
		 * scripts keep a new connection waiting longer than some
		 * servers like.  (cURL's own repeated attempts end in the
		 * same error, but those requests were sent.) */
		if (f->hung_up >= 6 || fetch_waited_ms - f->waited < 1000 ||
		    strncmp(fetch_error_buffer, "Connection died", 15) == 0)
			return false;
		f->hung_up++;
		fprintf(stderr, "server hung up (%d), again: %s\n",
				(int) result, nsurl_access(f->url));
	} else {
		if (f->http1 || f->postdata->type != FETCH_POSTDATA_NONE ||
		    f->method != NULL)
			return false;
		fprintf(stderr, "HTTP/2 failed (%d), again with HTTP/1.1: %s\n",
				(int) result, nsurl_access(f->url));
		f->http1 = true;
	}
	free(f->location);
	f->location = NULL;
	f->content_length = 0;
	f->http_code = 0;
	f->waited = fetch_waited_ms;
	if (curl_multi_remove_handle(fetch_curl_multi, curl_handle) != CURLM_OK)
		return false;
	if (f->http1)
		(void) curl_easy_setopt(curl_handle, CURLOPT_HTTP_VERSION,
				(long) CURL_HTTP_VERSION_1_1);
	else	/* (not on another one that waited as long) */
		(void) curl_easy_setopt(curl_handle, CURLOPT_FRESH_CONNECT, 1L);
	(void) curl_easy_setopt(curl_handle, CURLOPT_CONNECTTIMEOUT_MS,
			(long) nsoption_uint(curl_fetch_timeout) * 1000);
	return curl_multi_add_handle(fetch_curl_multi, curl_handle) == CURLM_OK;
}


/**
 * Do some work on current fetches.
 *
 * Must be called regularly to make progress on fetches.
 */
static void fetch_curl_poll(lwc_string *scheme_ignored)
{
	int running, queue;
	CURLMcode codem;
	CURLMsg *curl_msg;

	if (nsoption_bool(suppress_curl_debug) == false) {
		fd_set read_fd_set, write_fd_set, exc_fd_set;
		int max_fd = -1;
		int i;

		FD_ZERO(&read_fd_set);
		FD_ZERO(&write_fd_set);
		FD_ZERO(&exc_fd_set);

		codem = curl_multi_fdset(fetch_curl_multi,
				&read_fd_set, &write_fd_set,
				&exc_fd_set, &max_fd);
		assert(codem == CURLM_OK);

		NSLOG(netsurf, DEEPDEBUG,
		      "Curl file descriptor states (maxfd=%i):", max_fd);
		for (i = 0; i <= max_fd; i++) {
			bool read = false;
			bool write = false;
			bool error = false;

			if (FD_ISSET(i, &read_fd_set)) {
				read = true;
			}
			if (FD_ISSET(i, &write_fd_set)) {
				write = true;
			}
			if (FD_ISSET(i, &exc_fd_set)) {
				error = true;
			}
			if (read || write || error) {
				NSLOG(netsurf, DEEPDEBUG, "  fd %i: %s %s %s", i,
				      read ? "read" : "    ",
				      write ? "write" : "     ",
				      error ? "error" : "     ");
			}
		}
	}

	/* do any possible work on the current fetches */
	fetch_curl_turn();
	inside_curl = true;
	do {
		codem = curl_multi_perform(fetch_curl_multi, &running);
		if (codem != CURLM_OK && codem != CURLM_CALL_MULTI_PERFORM) {
			NSLOG(netsurf, WARNING,
			      "curl_multi_perform: %i %s",
			      codem, curl_multi_strerror(codem));
			return;
		}
	} while (codem == CURLM_CALL_MULTI_PERFORM);

	/* process curl results */
	curl_msg = curl_multi_info_read(fetch_curl_multi, &queue);
	while (curl_msg) {
		CURL *easy = curl_msg->easy_handle;
		CURLcode result;
		switch (curl_msg->msg) {
			case CURLMSG_DONE:
				/* (curl_msg is gone once a handle is removed) */
				if (!fetch_curl_again(curl_msg->easy_handle,
						result = curl_msg->data.result))
					fetch_curl_done(easy, result);
				break;
			default:
				break;
		}
		curl_msg = curl_multi_info_read(fetch_curl_multi, &queue);
	}
	inside_curl = false;
}




/**
 * Callback function for fetch progress.
 */
static int
fetch_curl_progress(void *clientp,
		    NSCURL_PROGRESS_T dltotal,
		    NSCURL_PROGRESS_T dlnow,
		    NSCURL_PROGRESS_T ultotal,
		    NSCURL_PROGRESS_T ulnow)
{
	static char fetch_progress_buffer[256]; /**< Progress buffer for cURL */
	struct curl_fetch_info *f = (struct curl_fetch_info *) clientp;
	uint64_t time_now_ms;
	fetch_msg msg;

	if (f->abort) {
		return 0;
        }

	msg.type = FETCH_PROGRESS;
	msg.data.progress = fetch_progress_buffer;

	/* Rate limit each fetch's progress notifications */
        nsu_getmonotonic_ms(&time_now_ms);
#define UPDATE_DELAY_MS (1000 / UPDATES_PER_SECOND)
	if (time_now_ms - f->last_progress_update < UPDATE_DELAY_MS) {
		return 0;
        }
#undef UPDATE_DELAY_MS
	f->last_progress_update = time_now_ms;

	if (dltotal > 0) {
		snprintf(fetch_progress_buffer, 255,
				messages_get("Progress"),
				human_friendly_bytesize(dlnow),
				human_friendly_bytesize(dltotal));
		fetch_send_callback(&msg, f->fetch_handle);
	} else {
		snprintf(fetch_progress_buffer, 255,
				messages_get("ProgressU"),
				human_friendly_bytesize(dlnow));
		fetch_send_callback(&msg, f->fetch_handle);
	}

	return 0;
}


/**
 * Format curl debug for nslog
 */
static int
fetch_curl_debug(CURL *handle,
		 curl_infotype type,
		 char *data,
		 size_t size,
		 void *userptr)
{
	static const char s_infotype[CURLINFO_END][3] = {
		"* ", "< ", "> ", "{ ", "} ", "{ ", "} "
	};
	switch(type) {
	case CURLINFO_TEXT:
	case CURLINFO_HEADER_OUT:
	case CURLINFO_HEADER_IN:
		NSLOG(fetch, DEBUG, "%s%.*s", s_infotype[type], (int)size - 1, data);
		break;

	default:
		break;
	}
	return 0;
}


/**
 * Callback function for cURL.
 */
static size_t fetch_curl_data(char *data, size_t size, size_t nmemb, void *_f)
{
	struct curl_fetch_info *f = _f;
	CURLcode code;
	fetch_msg msg;

	/* ensure we only have to get this information once */
	if (!f->http_code) {
		code = curl_easy_getinfo(f->curl_handle, CURLINFO_HTTP_CODE,
					 &f->http_code);
		fetch_set_http_code(f->fetch_handle, f->http_code);
		assert(code == CURLE_OK);
	}

	/* ignore body if this is a 401 reply by skipping it and reset
	 * the HTTP response code to enable follow up fetches.
	 */
	if (f->http_code == 401 && f->www_auth) {
		f->http_code = 0;
		return size * nmemb;
	}

	if (f->abort || (!f->had_headers && fetch_curl_process_headers(f))) {
		f->stopped = true;
		return 0;
	}

#ifdef __webos__
	if (f->media != 0) {
		/* the page is all there is: no more is wanted (that ends in
		 * CURLE_WRITE_ERROR, and as a finished fetch) */
		fetch_curl_media_page(f);
		if (f->abort)
			f->stopped = true;
		return 0;
	}
#endif

	/* send data to the caller */
	msg.type = FETCH_DATA;
	msg.data.header_or_data.buf = (const uint8_t *) data;
	msg.data.header_or_data.len = size * nmemb;
	fetch_send_callback(&msg, f->fetch_handle);

	if (f->abort) {
		f->stopped = true;
		return 0;
	}

	return size * nmemb;
}


/**
 * Callback function for headers.
 *
 * See RFC 2616 4.2.
 */
static size_t
fetch_curl_header(char *data, size_t size, size_t nmemb, void *_f)
{
	struct curl_fetch_info *f = _f;
	int i;
	fetch_msg msg;
	size *= nmemb;

	if (f->abort) {
		f->stopped = true;
		return 0;
	}

	if (f->sent_ssl_chain == false) {
		fetch_curl_report_certs_upstream(f);
	}

#ifdef __webos__
	if (f->page && size <= 2 && (data[0] == '\r' || data[0] == '\n'))
		fetch_curl_held_headers(f);
	if (!f->page || !fetch_curl_hold_header(f, data, size))
#endif
	{
		msg.type = FETCH_HEADER;
		msg.data.header_or_data.buf = (const uint8_t *) data;
		msg.data.header_or_data.len = size;
		fetch_send_callback(&msg, f->fetch_handle);
	}

#define SKIP_ST(o) for (i = (o); i < (int) size && (data[i] == ' ' || data[i] == '\t'); i++)

	if (12 < size && strncasecmp(data, "Location:", 9) == 0) {
		/* extract Location header */
		free(f->location);
		f->location = malloc(size);
		if (!f->location) {
			NSLOG(netsurf, INFO, "malloc failed");
			return size;
		}
		SKIP_ST(9);
		strncpy(f->location, data + i, size - i);
		f->location[size - i] = '\0';
		for (i = size - i - 1; i >= 0 &&
				(f->location[i] == ' ' ||
				f->location[i] == '\t' ||
				f->location[i] == '\r' ||
				f->location[i] == '\n'); i--)
			f->location[i] = '\0';
	} else if (15 < size && strncasecmp(data, "Content-Length:", 15) == 0) {
		/* extract Content-Length header */
		SKIP_ST(15);
		if (i < (int)size && '0' <= data[i] && data[i] <= '9')
			f->content_length = atol(data + i);
	} else if (17 < size && strncasecmp(data, "WWW-Authenticate:", 17) == 0) {
		/* extract the first Realm from WWW-Authenticate header */
		SKIP_ST(17);
		f->www_auth = true;

		while (i < (int) size - 5 &&
				strncasecmp(data + i, "realm", 5))
			i++;
		while (i < (int) size - 1 && data[++i] != '"')
			/* */;
		i++;

		if (i < (int) size) {
			size_t end = i;

			while (end < size && data[end] != '"')
				++end;

			if (end < size) {
				free(f->realm);
				f->realm = malloc(end - i + 1);
				if (f->realm != NULL) {
					strncpy(f->realm, data + i, end - i);
					f->realm[end - i] = '\0';
				}
			}
		}
	} else if (11 < size && !f->no_cookies &&
			strncasecmp(data, "Set-Cookie:", 11) == 0) {
		/* extract Set-Cookie header */
		SKIP_ST(11);

		fetch_set_cookie(f->fetch_handle, &data[i]);
	}

	return size;
#undef SKIP_ST
}

static int fetch_curl_fdset(lwc_string *scheme, fd_set *read_set,
			    fd_set *write_set, fd_set *error_set)
{
	CURLMcode code;
	int maxfd = -1;

	code = curl_multi_fdset(fetch_curl_multi,
				read_set,
				write_set,
				error_set,
				&maxfd);
	assert(code == CURLM_OK);

	return maxfd;
}



/* exported function documented in content/fetchers/curl.h */
nserror fetch_curl_register(void)
{
	CURLcode code;
	curl_version_info_data *data;
	int i;
	lwc_string *scheme;
	const struct fetcher_operation_table fetcher_ops = {
		.initialise = fetch_curl_initialise,
		.acceptable = fetch_curl_can_fetch,
		.setup = fetch_curl_setup,
		.start = fetch_curl_start,
		.abort = fetch_curl_abort,
		.free = fetch_curl_free,
		.poll = fetch_curl_poll,
		.fdset = fetch_curl_fdset,
		.finalise = fetch_curl_finalise
	};

#if LIBCURL_VERSION_NUM >= 0x073800
	/* version 7.56.0 can select which SSL backend to use */
	CURLsslset setres;

	setres = curl_global_sslset(CURLSSLBACKEND_OPENSSL, NULL, NULL);
	if (setres == CURLSSLSET_OK) {
		curl_with_openssl = true;
	} else {
		curl_with_openssl = false;
	}
#endif

	NSLOG(netsurf, INFO, "curl_version %s", curl_version());

	code = curl_global_init(CURL_GLOBAL_ALL);
	if (code != CURLE_OK) {
		NSLOG(netsurf, INFO, "curl_global_init failed.");
		return NSERROR_INIT_FAILED;
	}

	fetch_curl_multi = curl_multi_init();
	if (!fetch_curl_multi) {
		NSLOG(netsurf, INFO, "curl_multi_init failed.");
		return NSERROR_INIT_FAILED;
	}

#if LIBCURL_VERSION_NUM >= 0x071e00
	/* built against 7.30.0 or later: configure caching */
	{
		CURLMcode mcode;
		int maxconnects = nsoption_int(max_fetchers) +
				nsoption_int(max_cached_fetch_handles);

#undef SETOPT
#define SETOPT(option, value) \
	mcode = curl_multi_setopt(fetch_curl_multi, option, value);	\
	if (mcode != CURLM_OK) {					\
		NSLOG(netsurf, ERROR, "attempting curl_multi_setopt(%s, ...)", #option); \
		goto curl_multi_setopt_failed;				\
	}

		SETOPT(CURLMOPT_MAXCONNECTS, maxconnects);
		/* fetch.c keeps to the limits; a page being opened may go
		 * over them (see fetch_dispatch_urgent) */
		SETOPT(CURLMOPT_MAX_TOTAL_CONNECTIONS, maxconnects + 4);
		SETOPT(CURLMOPT_MAX_HOST_CONNECTIONS, nsoption_int(max_fetchers_per_host) + 3);
	}
#endif

	/* Create a curl easy handle with the options that are common to all
	 *  fetches.
	 */
	fetch_blank_curl = curl_easy_init();
	if (!fetch_blank_curl) {
		NSLOG(netsurf, INFO, "curl_easy_init failed");
		return NSERROR_INIT_FAILED;
	}

#undef SETOPT
#define SETOPT(option, value) \
	code = curl_easy_setopt(fetch_blank_curl, option, value);	\
	if (code != CURLE_OK) {						\
		NSLOG(netsurf, ERROR, "attempting curl_easy_setopt(%s, ...)", #option); \
		goto curl_easy_setopt_failed;				\
	}

	SETOPT(CURLOPT_ERRORBUFFER, fetch_error_buffer);
	SETOPT(CURLOPT_DEBUGFUNCTION, fetch_curl_debug);
	if (nsoption_bool(suppress_curl_debug)) {
		SETOPT(CURLOPT_VERBOSE, 0);
	} else {
		SETOPT(CURLOPT_VERBOSE, 1);
	}

	/* HTTP/1.1 (upstream: older libcurl exploded with HTTP2).  This
	 * build's curl has nghttp2, so HTTP/2 over TLS, as every current
	 * browser: sites with Akamai's filter (weather.com) refuse a
	 * browser's TLS handshake without it.  The switch file
	 * .netsurf/http1 turns it off */
#ifdef __webos__
	if (access("/media/internal/.netsurf/http1", F_OK) != 0) {
		SETOPT(CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_2TLS);
	} else
#endif
	SETOPT(CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);

	SETOPT(CURLOPT_WRITEFUNCTION, fetch_curl_data);
	SETOPT(CURLOPT_HEADERFUNCTION, fetch_curl_header);
#ifdef __webos__
	{
		/* old radio servers (Shoutcast 1) */
		static struct curl_slist *icy;
		if (icy == NULL)
			icy = curl_slist_append(NULL, "ICY 200 OK");
		SETOPT(CURLOPT_HTTP200ALIASES, icy);
	}
#endif
	SETOPT(NSCURLOPT_PROGRESS_FUNCTION, fetch_curl_progress);
	SETOPT(CURLOPT_NOPROGRESS, 0);
	SETOPT(CURLOPT_USERAGENT, user_agent_string());
#ifdef __webos__
	SETOPT(CURLOPT_ENCODING, "");	/* everything curl can decode: br, gzip, deflate */
#else
	SETOPT(CURLOPT_ENCODING, "gzip");
#endif
	SETOPT(CURLOPT_LOW_SPEED_LIMIT, 1L);
	SETOPT(CURLOPT_LOW_SPEED_TIME, 180L);
	SETOPT(CURLOPT_NOSIGNAL, 1L);
	SETOPT(CURLOPT_CONNECTTIMEOUT, nsoption_uint(curl_fetch_timeout));

	if (nsoption_charp(ca_bundle) &&
	    strcmp(nsoption_charp(ca_bundle), "")) {
		NSLOG(netsurf, INFO, "ca_bundle: '%s'",
		      nsoption_charp(ca_bundle));
		SETOPT(CURLOPT_CAINFO, nsoption_charp(ca_bundle));
	}
	if (nsoption_charp(ca_path) && strcmp(nsoption_charp(ca_path), "")) {
		NSLOG(netsurf, INFO, "ca_path: '%s'", nsoption_charp(ca_path));
		SETOPT(CURLOPT_CAPATH, nsoption_charp(ca_path));
	}

#if LIBCURL_VERSION_NUM < 0x073800
	/*
	 * before 7.56.0 Detect openssl from whether the SSL CTX
	 *  function API works
	 */
	code = curl_easy_setopt(fetch_blank_curl, CURLOPT_SSL_CTX_FUNCTION, NULL);
	if (code != CURLE_OK) {
		curl_with_openssl = false;
	} else {
		curl_with_openssl = true;
	}
#endif

	if (curl_with_openssl) {
		/* only set the cipher list with openssl otherwise the
		 *  fetch fails with "Unknown cipher in list"
		 */
#if LIBCURL_VERSION_NUM >= 0x073d00
		/* Need libcurl 7.61.0 or later built against OpenSSL with
		 * TLS1.3 support */
		code = curl_easy_setopt(fetch_blank_curl,
				CURLOPT_TLS13_CIPHERS, CIPHER_SUITES);
		if (code != CURLE_OK && code != CURLE_NOT_BUILT_IN)
			goto curl_easy_setopt_failed;
#endif
		SETOPT(CURLOPT_SSL_CIPHER_LIST, CIPHER_LIST);
	}

	NSLOG(netsurf, INFO, "cURL %slinked against openssl",
	      curl_with_openssl ? "" : "not ");

	/* cURL initialised okay, register the fetchers */

	data = curl_version_info(CURLVERSION_NOW);

	curl_fetch_ssl_hashmap = hashmap_create(&curl_fetch_ssl_hashmap_parameters);
	if (curl_fetch_ssl_hashmap == NULL) {
		NSLOG(netsurf, CRITICAL, "Unable to initialise SSL certificate hashmap");
		return NSERROR_NOMEM;
	}

	for (i = 0; data->protocols[i]; i++) {
		if (strcmp(data->protocols[i], "http") == 0) {
			scheme = lwc_string_ref(corestring_lwc_http);

		} else if (strcmp(data->protocols[i], "https") == 0) {
			scheme = lwc_string_ref(corestring_lwc_https);

		} else {
			/* Ignore non-http(s) protocols */
			continue;
		}

		if (fetcher_add(scheme, &fetcher_ops) != NSERROR_OK) {
			NSLOG(netsurf, INFO,
			      "Unable to register cURL fetcher for %s",
			      data->protocols[i]);
		}
	}

	return NSERROR_OK;

curl_easy_setopt_failed:
	NSLOG(netsurf, INFO, "curl_easy_setopt failed.");
	return NSERROR_INIT_FAILED;

#if LIBCURL_VERSION_NUM >= 0x071e00
curl_multi_setopt_failed:
	NSLOG(netsurf, INFO, "curl_multi_setopt failed.");
	return NSERROR_INIT_FAILED;
#endif
}
