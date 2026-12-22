/*
 * Stylesheet text rewriting for at-rules libcss predates.
 *
 * libcss (CSS 2.1 era) drops at-rules it does not know along with all
 * their contents, and allows @media only at the top level.  Modern sheets
 * wrap most rules in such constructs, so before libcss sees the text:
 *
 *  - @layer x { R }        ->  @ns-layer N; R @ns-layer 0;
 *    (libcss ranks the layers by where each number is first seen)
 *  - @supports C { R }     ->  R if C holds, else nothing
 *  - @media A { @media B { R } }  ->  @media A{} @media A and B { R } ...
 *    (inner conditional blocks close and reopen the outer one)
 *
 * The text arrives in chunks, so all state carries across calls.
 */

#ifndef NETSURF_CSS_FLATTEN_H
#define NETSURF_CSS_FLATTEN_H

#include <stdbool.h>
#include <stddef.h>

/** Does libcss understand this declaration ("prop: value")? */
typedef bool (*css_flatten_supports_fn)(const char *decl, size_t len);

struct css_flatten;

struct css_flatten *css_flatten_create(css_flatten_supports_fn supports);
void css_flatten_destroy(struct css_flatten *f);

/**
 * Filter a chunk of stylesheet text.
 * \param out  set to the filtered text, valid until the next call
 * \return length of the filtered text, or -1 on memory exhaustion
 */
long css_flatten_chunk(struct css_flatten *f, const char *in, size_t len,
		const char **out);

/** End of text: flush anything held back. Same results as above. */
long css_flatten_end(struct css_flatten *f, const char **out);

/** A container query: "@container [name] cond" */
struct css_flatten_cq {
	char *name;		/**< container-name, or NULL for any */
	char *cond;		/**< the condition as a media query */
	bool needs_height;	/**< asks about more than the width */
};

/** Most different queries kept; they stay for the session */
#define CSS_FLATTEN_CQ_MAX 1024

/** The query that "(-ns-cq: i)" stands for, or NULL */
const struct css_flatten_cq *css_flatten_container_query(int i);

/** A media query with its calc()s folded, as libcss needs; to be freed. */
char *css_flatten_media_query(const char *q, size_t len);

/** Evaluate an @supports condition (exposed for testing). */
bool css_flatten_supports_condition(css_flatten_supports_fn supports,
		const char *s, size_t len);

#endif
