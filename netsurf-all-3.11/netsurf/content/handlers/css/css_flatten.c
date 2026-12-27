/*
 * Stylesheet text rewriting for at-rules libcss predates: see css_flatten.h
 */

#include <ctype.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "css/css_flatten.h"

#define MAX_DEPTH 256
#define MAX_PRELUDE 4096

enum block {
	B_NORMAL,	/* emitted as is (style rules, @font-face, ...) */
	B_DROP, B_LAYER,		/* wrapper removed: @layer, true @supports */
	B_MEDIA,	/* top-level @media, emitted */
	B_MEDIA_NESTED,	/* nested @media: emitted as a combined top-level one */
	B_SKIP,		/* false @supports: contents dropped */
	B_STYLE		/* a style rule: declarations and nested rules */
};

enum kw { KW_OTHER, KW_LAYER, KW_MEDIA, KW_SUPPORTS, KW_CONTAINER };

struct css_flatten {
	enum { M_NORMAL, M_COMMENT, M_STRING, M_PRELUDE } mode;
	char quote;
	char prev;
	bool escaped;

	/* at-rule prelude being held back */
	char pre[MAX_PRELUDE];
	size_t plen;
	bool kw_done;
	enum kw kw;
	char pquote;		/* string inside the prelude */
	bool pcomment;		/* comment inside the prelude */

	int depth;
	struct {
		uint8_t type;
		uint16_t layer;	/* B_LAYER: its number */
		char *media;	/* B_MEDIA*: query in force inside */
		char *par;	/* style rules, and conditional blocks in
				 * them: the selector nesting is relative to */
		bool own;	/* par is this block's to free */
	} stack[MAX_DEPTH];
	int skip;		/* >0: inside a false @supports */

	char *out;
	size_t olen, ocap;
	bool oom;
	unsigned int anon_layers;	/* number seen so far */

	/* selector text held back until its '{' (for :is() / :where()) */
	char *sel;
	size_t slen, scap;
	bool sel_overflow;

	/* CSS nesting. In a style rule the text of the current declaration
	 * is held back too, as it may turn out to be a nested selector */
	bool open;		/* the output is inside a "par {" */
	bool at_other;		/* reading an at-rule that is not ours */
	char *parbuf;		/* the outermost style rule's selector */
	size_t parcap;
	struct { char *a, *b, *r; } mc[8];	/* recent combined queries */
	unsigned int mc_next;

	css_flatten_supports_fn supports;
};

/* ---- output ---------------------------------------------------------- */

static bool selector_context(const struct css_flatten *f);
static const char *style_parent(const struct css_flatten *f);
static void open_parent(struct css_flatten *f);

static void emit_raw(struct css_flatten *f, const char *s, size_t n)
{
	if (f->skip > 0 || f->oom || n == 0)
		return;
	if (f->olen + n > f->ocap) {
		size_t cap = f->ocap ? f->ocap : 4096;
		char *o;
		while (cap < f->olen + n)
			cap *= 2;
		o = realloc(f->out, cap);
		if (o == NULL) {
			f->oom = true;
			return;
		}
		f->out = o;
		f->ocap = cap;
	}
	memcpy(f->out + f->olen, s, n);
	f->olen += n;
}

#define SEL_MAX (64 * 1024)

static void sel_flush(struct css_flatten *f)
{
	if (f->slen > 0) {
		if (!f->open && style_parent(f) != NULL) {
			/* declarations after a nested rule or directly in a
			 * nested @media: back into a rule of their own */
			size_t i = 0;
			while (i < f->slen && (f->sel[i] == ';' ||
					isspace((unsigned char) f->sel[i])))
				i++;
			if (i == f->slen) {
				f->slen = 0;
				return;
			}
			open_parent(f);
		}
		emit_raw(f, f->sel, f->slen);
	}
	f->slen = 0;
	f->sel_overflow = false;
}

/* output, held back while a selector is being read */
static void emitn(struct css_flatten *f, const char *s, size_t n)
{
	if (f->skip > 0 || f->oom || n == 0)
		return;
	if (!f->sel_overflow && f->mode != M_PRELUDE &&
	    (selector_context(f) || style_parent(f) != NULL)) {
		if (f->slen + n > SEL_MAX) {
			sel_flush(f);
			f->sel_overflow = true;
		} else {
			if (f->slen + n > f->scap) {
				size_t cap = f->scap ? f->scap * 2 : 1024;
				char *ns;
				while (cap < f->slen + n)
					cap *= 2;
				ns = realloc(f->sel, cap);
				if (ns == NULL) {
					sel_flush(f);
					f->sel_overflow = true;
					emit_raw(f, s, n);
					return;
				}
				f->sel = ns;
				f->scap = cap;
			}
			memcpy(f->sel + f->slen, s, n);
			f->slen += n;
			return;
		}
	}
	emit_raw(f, s, n);
}

static void emitc(struct css_flatten *f, char c)
{
	emitn(f, &c, 1);
}

static void emits_raw(struct css_flatten *f, const char *s)
{
	emit_raw(f, s, strlen(s));
}

static void emitc_raw(struct css_flatten *f, char c)
{
	emit_raw(f, &c, 1);
}

/* ---- helpers --------------------------------------------------------- */

static bool ident_char(char c)
{
	return isalnum((unsigned char)c) || c == '-' || c == '_' ||
		(unsigned char)c >= 0x80;
}

static char *strndup_trim(const char *s, size_t n)
{
	char *r;
	while (n > 0 && isspace((unsigned char)*s)) {
		s++;
		n--;
	}
	while (n > 0 && isspace((unsigned char)s[n - 1]))
		n--;
	r = malloc(n + 1);
	if (r != NULL) {
		memcpy(r, s, n);
		r[n] = 0;
	}
	return r;
}

/** Query in force at the current point, or NULL outside @media */
static const char *current_media(struct css_flatten *f)
{
	int i;
	for (i = (f->depth < MAX_DEPTH ? f->depth : MAX_DEPTH) - 1;
	     i >= 0; i--) {
		if (f->stack[i].type == B_MEDIA ||
		    f->stack[i].type == B_MEDIA_NESTED)
			return f->stack[i].media;
	}
	return NULL;
}

/** Are we at rule level: only transparent/conditional blocks around us? */
static bool at_rule_level(struct css_flatten *f)
{
	int i;
	if (f->depth > MAX_DEPTH)
		return false;
	for (i = 0; i < f->depth; i++)
		if (f->stack[i].type == B_NORMAL)
			return false;
	return true;
}

/* is text here part of a rule list (so selectors, not declarations)? */
static bool selector_context(const struct css_flatten *f)
{
	uint8_t t;
	if (f->depth == 0)
		return true;
	if (f->depth > MAX_DEPTH)
		return false;
	t = f->stack[f->depth - 1].type;
	return f->stack[f->depth - 1].par == NULL &&
		(t == B_DROP || t == B_LAYER || t == B_MEDIA || t == B_MEDIA_NESTED);
}

/* the selector declarations here belong to, NULL outside style rules */
static const char *style_parent(const struct css_flatten *f)
{
	return f->depth > 0 && f->depth <= MAX_DEPTH ?
			f->stack[f->depth - 1].par : NULL;
}

/* ---- :is() / :where() ------------------------------------------------ */

#define SEL_EXPAND_MAX 128

struct sbuf {
	char *s;
	size_t len, cap;
	bool oom;
};

static void sb_add(struct sbuf *b, const char *s, size_t n)
{
	if (b->oom)
		return;
	if (b->len + n + 1 > b->cap) {
		size_t cap = (b->len + n + 1) * 2;
		char *ns = realloc(b->s, cap);
		if (ns == NULL) {
			b->oom = true;
			return;
		}
		b->s = ns;
		b->cap = cap;
	}
	memcpy(b->s + b->len, s, n);
	b->len += n;
	b->s[b->len] = 0;
}

/* end of a (...) group starting after the '(' at s[i]; -1 if unbalanced */
static long group_end(const char *s, size_t len, size_t i)
{
	int depth = 1;
	char q = 0;
	for (; i < len; i++) {
		char c = s[i];
		if (q) {
			if (c == '\\')
				i++;
			else if (c == q)
				q = 0;
			continue;
		}
		if (c == '\\') {
			i++;
		} else if (c == '"' || c == '\'') {
			q = c;
		} else if (c == '(' || c == '[') {
			depth++;
		} else if (c == ')' || c == ']') {
			if (--depth == 0)
				return (long) i;
		}
	}
	return -1;
}

/* split s[0..len) at top-level commas; returns count (<= max) or -1 */
static int split_commas(const char *s, size_t len, size_t *st, size_t *ln,
		int max)
{
	int n = 0, depth = 0;
	char q = 0;
	size_t a = 0, i;
	for (i = 0; i <= len; i++) {
		char c = i < len ? s[i] : ',';
		if (i < len && q) {
			if (c == '\\')
				i++;
			else if (c == q)
				q = 0;
			continue;
		}
		if (i < len && c == '\\') {
			i++;
		} else if (i < len && (c == '"' || c == '\'')) {
			q = c;
		} else if (c == '(' || c == '[') {
			depth++;
		} else if ((c == ')' || c == ']') && depth > 0) {
			depth--;
		} else if (c == ',' && depth == 0) {
			if (n >= max)
				return -1;
			st[n] = a;
			ln[n] = i - a;
			n++;
			a = i + 1;
		}
	}
	return n;
}

static bool is_comb(char c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
		c == '>' || c == '+' || c == '~';
}

/* position after the last top-level combinator in s[0..len) */
static size_t compound_start(const char *s, size_t len)
{
	int depth = 0;
	size_t i, cs = 0;
	for (i = 0; i < len; i++) {
		char c = s[i];
		if (c == '\\') {
			i++;
		} else if (c == '(' || c == '[') {
			depth++;
		} else if ((c == ')' || c == ']') && depth > 0) {
			depth--;
		} else if (depth == 0 && is_comb(c)) {
			cs = i + 1;
		}
	}
	return cs;
}

/* length of a leading type selector (or '*', ns|type) */
static size_t type_len(const char *s, size_t len)
{
	size_t i = 0;
	if (len > 0 && s[0] == '*')
		i = 1;
	else
		while (i < len && (ident_char(s[i]) || s[i] == '|'))
			i++;
	if (i < len && s[i] == '|' && i > 0) {
		i++;
		while (i < len && (ident_char(s[i]) || s[i] == '*'))
			i++;
	}
	return i;
}

static bool trim_ws(const char **s, size_t *len)
{
	while (*len > 0 && isspace((unsigned char) **s)) {
		(*s)++;
		(*len)--;
	}
	while (*len > 0 && isspace((unsigned char) (*s)[*len - 1]))
		(*len)--;
	return *len > 0;
}

/* first top-level :is( / :where( / :matches( / :-webkit-any( /
 * :-moz-any( in a selector; sets name length; -1 if none (or only
 * inside another function, which is left alone) */
static long find_is(const char *s, size_t len, size_t *nlen)
{
	static const char *const names[] = { ":is(", ":where(", ":matches(",
			":-webkit-any(", ":-moz-any(" };
	int depth = 0;
	size_t i, k;
	for (i = 0; i < len; i++) {
		char c = s[i];
		if (c == '\\') {
			i++;
			continue;
		}
		if (c == '"' || c == '\'') {
			char q = c;
			for (i++; i < len && s[i] != q; i++)
				if (s[i] == '\\')
					i++;
			continue;
		}
		if (c == '(' || c == '[') {
			depth++;
			continue;
		}
		if ((c == ')' || c == ']') && depth > 0) {
			depth--;
			continue;
		}
		if (c != ':' || depth != 0)
			continue;
		for (k = 0; k < sizeof(names) / sizeof(*names); k++) {
			size_t l = strlen(names[k]);
			if (len - i >= l && strncasecmp(s + i, names[k], l) == 0) {
				*nlen = l;
				return (long) i;
			}
		}
	}
	return -1;
}

/* the end of the simple selector at s[i], 0 if there is none */
static size_t simple_end(const char *s, size_t len, size_t i)
{
	size_t st = i;
	long e;

	if (i < len && s[i] == '[') {
		e = group_end(s, len, i + 1);
		return e < 0 ? 0 : (size_t) e + 1;
	}
	if (i < len && s[i] == '*')
		return i + 1;
	if (i < len && (s[i] == '.' || s[i] == '#'))
		st = ++i;
	else if (i < len && s[i] == ':') {
		while (i < len && s[i] == ':')
			i++;
		st = i;
	}
	while (i < len && (ident_char(s[i]) || s[i] == '\\'))
		i += s[i] == '\\' ? 2 : 1;
	if (i == st || i > len)
		return 0;
	if (i < len && s[i] == '(') {
		e = group_end(s, len, i + 1);
		return e < 0 ? 0 : (size_t) e + 1;
	}
	return i;
}

/* is a(n already trimmed) :not() argument one simple selector, which is
 * all libcss takes? */
static bool is_simple(const char *s, size_t len)
{
	size_t n;
	if (find_is(s, len, &n) >= 0)
		return false;
	return simple_end(s, len, 0) == len;
}

/* the first :not( from s[i] on whose argument is not simple; -1 if none */
static long find_not(const char *s, size_t len, size_t i)
{
	char q = 0;
	for (; i + 5 < len; i++) {
		if (q) {
			if (s[i] == '\\')
				i++;
			else if (s[i] == q)
				q = 0;
		} else if (s[i] == '\\') {
			i++;
		} else if (s[i] == '"' || s[i] == '\'') {
			q = s[i];
		} else if (s[i] == ':' &&
				strncasecmp(s + i, ":not(", 5) == 0) {
			long e = group_end(s, len, i + 5);
			const char *a = s + i + 5;
			size_t al = e < 0 ? 0 : (size_t) e - i - 5;
			if (e < 0)
				return -1;
			if (trim_ws(&a, &al) && !is_simple(a, al))
				return (long) i;
			i = (size_t) e;
		}
	}
	return -1;
}

static bool expand_not(const char *s, size_t len, size_t from,
		struct sbuf *out, int *count);

/* s is "pre :not(ARG) suf": for ARG's items[k..n), append one :not() each
 * to acc. An item of several simple selectors (.a.b) is matched by failing
 * any one of them, which makes alternatives. */
static bool not_items(const char *s, size_t at, size_t end, size_t len,
		const char *arg, const size_t *st, const size_t *ln, int n,
		int k, const struct sbuf *acc, struct sbuf *out, int *count)
{
	const char *it;
	size_t l, i = 0, e;

	if (k == n) {
		struct sbuf one = { NULL, 0, 0, false };
		bool ok;
		sb_add(&one, s, at);
		sb_add(&one, acc->s, acc->len);
		sb_add(&one, s + end + 1, len - end - 1);
		ok = !one.oom && expand_not(one.s, one.len, at + acc->len,
				out, count);
		free(one.s);
		return ok;
	}
	it = arg + st[k];
	l = ln[k];
	if (!trim_ws(&it, &l))
		return false;
	for (e = 0; e < l; ) {
		e = simple_end(it, l, e);
		if (e == 0)
			return true;	/* a combinator: leave this one out */
	}
	while (i < l) {
		struct sbuf a = { NULL, 0, 0, false };
		bool ok;
		e = simple_end(it, l, i);
		sb_add(&a, acc->s ? acc->s : "", acc->len);
		sb_add(&a, ":not(", 5);
		sb_add(&a, it + i, e - i);
		sb_add(&a, ")", 1);
		ok = !a.oom && not_items(s, at, end, len, arg, st, ln, n,
				k + 1, &a, out, count);
		free(a.s);
		if (!ok)
			return false;
		i = e;
	}
	return true;
}

/* a selector without :is(): libcss takes one simple selector in :not(),
 * so rewrite lists and compounds. A selector that still cannot be matched
 * is left out, which keeps the others of its list. */
static bool expand_not(const char *s, size_t len, size_t from,
		struct sbuf *out, int *count)
{
	long at = find_not(s, len, from), e;
	size_t nlen, il;
	const char *in;

	if (at < 0) {
		if (*count >= SEL_EXPAND_MAX)
			return false;
		if ((*count)++ > 0)
			sb_add(out, ", ", 2);
		sb_add(out, s, len);
		return !out->oom;
	}
	e = group_end(s, len, at + 5);
	in = s + at + 5;
	il = (size_t) e - at - 5;
	{
		/* :not(:is(a, b)) is :not(a, b) */
		struct sbuf arg = { NULL, 0, 0, false };
		struct sbuf acc = { NULL, 0, 0, false };
		size_t st[16], ln[16];
		int n = split_commas(in, il, st, ln, 16), k, guard = 0;
		bool ok = true;

		if (n <= 0)
			return true;
		for (k = 0; k < n; k++) {
			const char *it = in + st[k];
			size_t l = ln[k];
			while (trim_ws(&it, &l) && guard++ < 64 &&
			       find_is(it, l, &nlen) == 0 &&
			       group_end(it, l, nlen) == (long) l - 1) {
				it += nlen;
				l -= nlen + 1;
			}
			if (k > 0)
				sb_add(&arg, ",", 1);
			sb_add(&arg, it, l);
		}
		n = arg.oom ? -1 : split_commas(arg.s, arg.len, st, ln, 16);
		if (n > 0) {
			for (k = 0; k < n; k++) {
				size_t dummy;
				if (find_is(arg.s + st[k], ln[k], &dummy) >= 0)
					break;
			}
			if (k < n) {
				/* :is() in it: libcss takes that as it is */
				free(arg.s);
				return expand_not(s, len, e + 1, out, count);
			}
			ok = not_items(s, at, e, len, arg.s, st, ln,
						n, 0, &acc, out, count);
		}
		free(arg.s);
		return ok;
	}
}

static bool expand_sel(const char *s, size_t len, struct sbuf *out,
		int *count, int level);

/**
 * May the :is(/:where( from s[at] to its ')' at s[end] stay?  libcss finds
 * rules by their last compound, so there it is better multiplied out; before
 * that, a list of compounds is matched much faster than as many rules.
 */
static bool is_native(const char *s, size_t len, size_t at, size_t nlen,
		size_t end)
{
	size_t i, st[SEL_EXPAND_MAX], ln[SEL_EXPAND_MAX];
	int n, k, depth = 0;

	if (nlen != 4 && nlen != 7)
		return false;	/* an old name */
	for (i = end + 1; i < len; i++) {	/* a combinator after it? */
		if (s[i] == '\\')
			i++;
		else if (s[i] == '(' || s[i] == '[')
			depth++;
		else if (s[i] == ')' || s[i] == ']')
			depth--;
		else if (depth == 0 && is_comb(s[i]))
			break;
	}
	while (i < len && isspace((unsigned char) s[i]))
		i++;
	if (i >= len)
		return false;
	n = split_commas(s + at + nlen, end - at - nlen, st, ln,
			SEL_EXPAND_MAX);
	if (n < 2)
		return false;
	for (k = 0; k < n; k++) {
		const char *a = s + at + nlen + st[k];
		size_t al = ln[k], e, t;
		if (!trim_ws(&a, &al))
			return false;
		for (i = 0; i < al; i = e) {
			e = simple_end(a, al, i);
			if (e == 0)
				return false;
			if (a[i] != ':')
				continue;
			/* (no ::before, nor lists in lists) */
			if (a[i + 1] == ':' || find_is(a + i, e - i, &t) == 0 ||
			    strncasecmp(a + i, ":not(", 5) == 0 ||
			    strncasecmp(a + i, ":has(", 5) == 0)
				return false;
		}
	}
	return true;
}

/**
 * Expand what is in each :has(): libcss takes a list of plain selectors.
 * Those it cannot take are left out.
 *
 * \return false if nothing is left in one, so that s can never match
 */
static bool expand_has(const char *s, size_t len, struct sbuf *out)
{
	size_t i, done = 0;

	for (i = 0; i + 5 < len; i++) {
		size_t st[SEL_EXPAND_MAX], ln[SEL_EXPAND_MAX];
		int n, k, kept = 0;
		long e;

		if (s[i] == '\\') {
			i++;
			continue;
		}
		if (s[i] != ':' || strncasecmp(s + i, ":has(", 5) != 0)
			continue;
		e = group_end(s, len, i + 5);
		if (e < 0)
			return false;
		sb_add(out, s + done, i + 5 - done);
		n = split_commas(s + i + 5, e - i - 5, st, ln, SEL_EXPAND_MAX);
		for (k = 0; k < n; k++) {
			const char *a = s + i + 5 + st[k];
			size_t al = ln[k], ast[SEL_EXPAND_MAX],
					aln[SEL_EXPAND_MAX], j;
			struct sbuf one = { NULL, 0, 0, false };
			char comb = 0;
			int count = 0, m = 0, q;

			if (!trim_ws(&a, &al))
				continue;
			if (*a == '>' || *a == '+' || *a == '~') {
				comb = *a++;
				al--;
				if (!trim_ws(&a, &al))
					continue;
			}
			for (j = 0; j + 5 < al; j++)
				if (strncasecmp(a + j, ":has(", 5) == 0)
					break;
			if (j + 5 < al || !expand_sel(a, al, &one, &count, 1)) {
				free(one.s);
				continue;
			}
			if (one.len > 0)
				m = split_commas(one.s, one.len, ast, aln,
						SEL_EXPAND_MAX);
			for (q = 0; q < m; q++) {
				const char *b = one.s + ast[q];
				size_t bl = aln[q];
				if (!trim_ws(&b, &bl))
					continue;
				if (kept++ > 0)
					sb_add(out, ",", 1);
				if (comb)
					sb_add(out, &comb, 1);
				sb_add(out, b, bl);
			}
			free(one.s);
		}
		if (kept == 0)
			return false;
		done = (size_t) e;
		i = (size_t) e;
	}
	sb_add(out, s + done, len - done);
	return !out->oom;
}

/**
 * Expand one selector (no top-level commas) into out, comma separated.
 * 
eturn false if it could not be expanded within the limits
 */
static bool expand_sel(const char *s, size_t len, struct sbuf *out,
		int *count, int level)
{
	size_t nlen, st[SEL_EXPAND_MAX], ln[SEL_EXPAND_MAX];
	long at = find_is(s, len, &nlen), end;
	int n, i;

	if (level == 0) {
		struct sbuf h = { NULL, 0, 0, false };
		bool ok = true;
		for (i = 0; (size_t) i + 5 < len; i++)
			if (s[i] == ':' && strncasecmp(s + i, ":has(", 5) == 0)
				break;
		if ((size_t) i + 5 < len) {
			if (expand_has(s, len, &h))
				ok = expand_sel(h.s, h.len, out, count, 1);
			free(h.s);
			return ok;
		}
	}
	if (at < 0)
		return expand_not(s, len, 0, out, count);
	if (level > 8)
		return false;
	end = group_end(s, len, at + nlen);
	if (end < 0)
		return false;
	while (is_native(s, len, at, nlen, end)) {
		long more = find_is(s + end + 1, len - end - 1, &nlen);
		if (more < 0)
			return expand_not(s, len, 0, out, count);
		at = end + 1 + more;
		end = group_end(s, len, at + nlen);
		if (end < 0)
			return false;
	}
	n = split_commas(s + at + nlen, end - (at + nlen), st, ln,
			SEL_EXPAND_MAX);
	if (n <= 0)
		return false;

	for (i = 0; i < n; i++) {
		const char *alt = s + at + nlen + st[i];
		size_t alen = ln[i];
		const char *pre = s, *suf = s + end + 1;
		size_t plen = at, sufl = len - end - 1, cs, ac, tl;
		size_t ptl, ac_skip = 0, pre_skip = 0;
		struct sbuf one = { NULL, 0, 0, false };
		bool ok;

		if (!trim_ws(&alt, &alen))
			continue;
		/* the compound the :is() is part of: pre[cs..plen) */
		cs = compound_start(pre, plen);
		/* the alternative's last compound: alt[ac..alen) */
		ac = compound_start(alt, alen);
		if (ac > 0 && (plen - cs > 0 || (sufl > 0 && !is_comb(suf[0])))
				&& alt[ac - 1] != ' ' && alt[ac - 1] != '\t'
				&& alt[ac - 1] != '\n') {
			/* ">a" style edge: leave it to the general path */
		}
		tl = type_len(alt + ac, alen - ac);
		/* a type on both sides (a:is(b), div:where(div)): the same,
		 * or one is "*", or it can never match */
		ptl = type_len(pre + cs, plen - cs);
		if (tl > 0 && ptl > 0) {
			if (alt[ac] == '*' || (tl == ptl && strncasecmp(
					alt + ac, pre + cs, tl) == 0)) {
				ac_skip = tl;
				tl = 0;
			} else if (pre[cs] != '*') {
				continue;
			} else {
				pre_skip = ptl;
			}
		}
		/* prefix up to the compound, the alternative's leading
		 * compounds, then its type selector, then the rest of the
		 * prefix compound, then the alternative's last compound */
		sb_add(&one, pre, cs);
		sb_add(&one, alt, ac);
		sb_add(&one, alt + ac, tl);
		sb_add(&one, pre + cs + pre_skip, plen - cs - pre_skip);
		sb_add(&one, alt + ac + tl + ac_skip, alen - ac - tl - ac_skip);
		sb_add(&one, suf, sufl);
		if (one.oom) {
			free(one.s);
			return false;
		}
		ok = expand_sel(one.s, one.len, out, count, level + 1);
		free(one.s);
		if (!ok)
			return false;
	}
	return true;
}

/* the end of a comment ("*\/") in s[0..len), or NULL */
static char *strstr_n(char *s, size_t len)
{
	size_t i;
	for (i = 0; i + 1 < len; i++)
		if (s[i] == '*' && s[i + 1] == '/')
			return s + i;
	return NULL;
}

/* does a selector list hold anything libcss cannot take as it is? */
static bool sel_needs(const char *s, size_t len)
{
	size_t i, n;
	for (i = 0; i + 4 < len; i++) {
		if (s[i] != ':')
			continue;
		switch (s[i + 1] | 0x20) {
		case 'n':
			if (len - i > 5 &&
			    strncasecmp(s + i, ":not(", 5) == 0 &&
			    find_not(s, len, i) == (long) i)
				return true;
			break;
		case 'h':
			if (len - i > 5 &&
			    strncasecmp(s + i, ":has(", 5) == 0)
				return true;
			break;
		case 'i': case 'w': case 'm': case '-':
			if (find_is(s + i, len - i, &n) == 0)
				return true;
			break;
		}
	}
	return false;
}

/* rewrite the held back selector list if it uses :is() and friends */
static void sel_rewrite(struct css_flatten *f)
{
	size_t st[SEL_EXPAND_MAX], ln[SEL_EXPAND_MAX];
	struct sbuf out = { NULL, 0, 0, false };
	int n, i, count = 0;
	bool ok = true;

	/* :focus-within / :focus-visible (unknown to libcss, which drops
	 * the whole rule) approximated by :focus */
	if (f->slen > 13) {
		size_t r, w = 0;
		for (r = 0; r < f->slen; ) {
			if (f->sel[r] == ':' && r + 13 <= f->slen &&
			    (strncasecmp(f->sel + r, ":focus-within", 13) == 0 ||
			     (r + 14 <= f->slen &&
			      strncasecmp(f->sel + r, ":focus-visible", 14) == 0))) {
				memcpy(f->sel + w, ":focus", 6);
				w += 6;
				r += (f->sel[r + 7] | 0x20) == 'w' ? 13 : 14;
				continue;
			}
			f->sel[w++] = f->sel[r++];
		}
		f->slen = w;
	}

	if (!sel_needs(f->sel, f->slen)) {	/* the common case */
		sel_flush(f);
		return;
	}
	/* comments out (they may hold commas or ":is("), strings kept */
	{
		size_t r, w = 0;
		char q = 0;
		for (r = 0; r < f->slen; r++) {
			char c = f->sel[r];
			if (q) {
				if (c == '\\' && r + 1 < f->slen)
					f->sel[w++] = f->sel[r++];
				else if (c == q)
					q = 0;
			} else if (c == '"' || c == '\'') {
				q = c;
			} else if (c == '/' && r + 1 < f->slen &&
					f->sel[r + 1] == '*') {
				char *e = strstr_n(f->sel + r + 2,
						f->slen - r - 2);
				r = e ? (size_t) (e - f->sel) + 1 : f->slen;
				f->sel[w++] = ' ';
				continue;
			}
			f->sel[w++] = c;
		}
		f->slen = w;
	}
	/* leading white space stays as it was */
	{
		size_t lead = 0;
		while (lead < f->slen && isspace((unsigned char) f->sel[lead]))
			lead++;
		emit_raw(f, f->sel, lead);
		memmove(f->sel, f->sel + lead, f->slen - lead);
		f->slen -= lead;
	}
	n = split_commas(f->sel, f->slen, st, ln, SEL_EXPAND_MAX);
	if (n <= 0) {
		sel_flush(f);
		return;
	}
	for (i = 0; i < n && ok; i++) {
		const char *s = f->sel + st[i];
		size_t l = ln[i];
		if (!trim_ws(&s, &l))
			continue;
		ok = expand_sel(s, l, &out, &count, 0);
	}
	if (ok && !out.oom && out.len > 0) {
		emit_raw(f, out.s, out.len);
		f->slen = 0;
		f->sel_overflow = false;
	} else {
		sel_flush(f);	/* as before: libcss drops it */
	}
	free(out.s);
}

static void push(struct css_flatten *f, enum block type, char *media)
{
	if (f->depth < MAX_DEPTH) {
		f->stack[f->depth].type = type;
		f->stack[f->depth].media = media;
		f->stack[f->depth].par = NULL;
		f->stack[f->depth].own = false;
	} else {
		free(media);
	}
	f->depth++;
}

/* ---- nesting --------------------------------------------------------- */

#define NEST_SEL_MAX 8192

/* write a selector list to the output, rewritten as needed */
static void emit_selector(struct css_flatten *f, const char *s, size_t len)
{
	char *sel = f->sel;
	size_t slen = f->slen, scap = f->scap;
	bool open = f->open, over = f->sel_overflow;

	f->sel = malloc(len + 1);
	if (f->sel == NULL) {
		f->oom = true;
	} else {
		memcpy(f->sel, s, len);
		f->slen = f->scap = len;
		f->open = true;		/* (no reopening from sel_flush) */
		sel_rewrite(f);
		free(f->sel);
	}
	f->sel = sel;
	f->slen = slen;
	f->scap = scap;
	f->sel_overflow = over;
	f->open = open;
}

static void open_parent(struct css_flatten *f)
{
	const char *par = style_parent(f);
	emit_selector(f, par, strlen(par));
	emitc_raw(f, '{');
	f->open = true;
}

static void close_parent(struct css_flatten *f)
{
	if (f->open)
		emitc_raw(f, '}');
	f->open = false;
}

/* are the held back text's brackets balanced? If not, a ';' or '{' is part
 * of a function; a '}' too when that is an unquoted url() */
static bool held_balanced(const struct css_flatten *f, bool url)
{
	int d = 0;
	size_t u = 0;
	char q = 0;
	size_t i;
	for (i = 0; i < f->slen; i++) {
		char c = f->sel[i];
		if (c == '\\')
			i++;
		else if (q)
			q = c == q ? 0 : q;
		else if (c == '"' || c == '\'')
			q = c;
		else if (c == '(' || c == '[') {
			d++;
			u = i;
		} else if ((c == ')' || c == ']') && d > 0)
			d--;
	}
	if (url && d > 0 &&
	    (u < 3 || strncasecmp(f->sel + u - 3, "url", 3) != 0))
		return true;
	return d == 0;
}

/* the selector list s nested in par, as one not nested; NULL if too long */
static char *nest_selector(const char *par, const char *s, size_t len)
{
	size_t st[SEL_EXPAND_MAX], ln[SEL_EXPAND_MAX], pl = strlen(par), i;
	bool one = split_commas(par, pl, st, ln, 2) == 1;
	int n = split_commas(s, len, st, ln, SEL_EXPAND_MAX), k, out = 0;
	struct sbuf b = { NULL, 0, 0, false };

	for (k = 0; k < n; k++) {
		const char *it = s + st[k];
		size_t l = ln[k];
		bool amp = false;
		char q = 0;

		if (!trim_ws(&it, &l))
			continue;
		if (out++ > 0)
			sb_add(&b, ", ", 2);
		for (i = 0; i < l && !amp; i++) {
			if (it[i] == '\\')
				i++;
			else if (q)
				q = it[i] == q ? 0 : q;
			else if (it[i] == '"' || it[i] == '\'')
				q = it[i];
			else
				amp = it[i] == '&';
		}
		if (!amp) {
			if (!one)
				sb_add(&b, ":is(", 4);
			sb_add(&b, par, pl);
			sb_add(&b, ") ", one ? 0 : 1);
			sb_add(&b, " ", 1);
			sb_add(&b, it, l);
			continue;
		}
		q = 0;
		for (i = 0; i < l; i++) {
			char c = it[i];
			if (q) {
				q = c == q ? 0 : q;
			} else if (c == '"' || c == '\'') {
				q = c;
			} else if (c == '&') {
				bool plain = one && (i == 0 ||
						is_comb(it[i - 1]));
				if (!plain)
					sb_add(&b, ":is(", 4);
				sb_add(&b, par, pl);
				if (!plain)
					sb_add(&b, ")", 1);
				continue;
			}
			sb_add(&b, &c, 1);
			if (c == '\\' && i + 1 < l)
				sb_add(&b, &it[++i], 1);
		}
	}
	if (b.oom || b.len == 0 || b.len > NEST_SEL_MAX) {
		free(b.s);
		return NULL;
	}
	return b.s;
}

/* comments out of the held back text (strings kept) */
static void held_uncomment(struct css_flatten *f)
{
	size_t r, w = 0;
	char q = 0;
	for (r = 0; r < f->slen; r++) {
		char c = f->sel[r];
		if (q) {
			if (c == '\\' && r + 1 < f->slen)
				f->sel[w++] = f->sel[r++];
			else if (c == q)
				q = 0;
		} else if (c == '"' || c == '\'') {
			q = c;
		} else if (c == '/' && r + 1 < f->slen &&
				f->sel[r + 1] == '*') {
			char *e = strstr_n(f->sel + r + 2, f->slen - r - 2);
			r = e ? (size_t) (e - f->sel) + 1 : f->slen;
			f->sel[w++] = ' ';
			continue;
		}
		f->sel[w++] = f->sel[r];
	}
	f->slen = w;
}

/* '{' in a style rule: the held back text is a nested selector */
static void nested_block(struct css_flatten *f)
{
	const char *s;
	char *sel;
	size_t l;

	if (f->at_other) {
		/* an at-rule we do not handle: its name, for libcss to
		 * drop, and nothing of its block */
		f->at_other = false;
		f->slen = 0;
		close_parent(f);
		emit_raw(f, f->pre, f->plen);
		emits_raw(f, "{}");
		f->plen = 0;
		push(f, B_SKIP, NULL);
		f->skip++;
		return;
	}
	held_uncomment(f);
	s = f->sel;
	l = f->slen;
	if (f->sel_overflow || f->depth >= MAX_DEPTH ||
	    (trim_ws(&s, &l) && l > 2 && s[0] == '-' && s[1] == '-')) {
		/* "--name: { ... }": part of a value */
		sel_flush(f);
		emitc_raw(f, '{');
		push(f, B_NORMAL, NULL);
		return;
	}
	sel = l > 0 ? nest_selector(style_parent(f), s, l) : NULL;
	f->slen = 0;
	if (sel == NULL) {
		push(f, B_SKIP, NULL);
		f->skip++;
		return;
	}
	close_parent(f);
	emit_selector(f, sel, strlen(sel));
	emitc_raw(f, '{');
	f->open = true;
	push(f, B_STYLE, NULL);
	f->stack[f->depth - 1].par = sel;
	f->stack[f->depth - 1].own = true;
}

/* '{' after a selector at rule level */
static void style_block(struct css_flatten *f)
{
	bool style = !f->at_other && !f->sel_overflow &&
			f->depth < MAX_DEPTH;
	size_t l = 0;

	f->at_other = false;
	if (style) {
		const char *s = f->sel;
		held_uncomment(f);
		l = f->slen;
		style = l <= NEST_SEL_MAX && trim_ws(&s, &l);
		if (style && l + 1 > f->parcap) {
			char *n = realloc(f->parbuf, l + 256);
			if (n == NULL) {
				style = false;
			} else {
				f->parbuf = n;
				f->parcap = l + 256;
			}
		}
		if (style) {
			memcpy(f->parbuf, s, l);
			f->parbuf[l] = '\0';
		}
	}
	sel_rewrite(f);
	emitc_raw(f, '{');
	push(f, style ? B_STYLE : B_NORMAL, NULL);
	if (style) {
		f->stack[f->depth - 1].par = f->parbuf;
		f->open = true;
	}
}

/* split a media query list at top-level commas */
static int split_list(const char *s, const char **start, size_t *len, int max)
{
	int n = 0, paren = 0;
	const char *b = s;
	for (const char *p = s; ; p++) {
		if (*p == '(')
			paren++;
		else if (*p == ')')
			paren--;
		if ((*p == ',' && paren == 0) || *p == 0) {
			if (n < max) {
				start[n] = b;
				len[n] = p - b;
				n++;
			}
			if (*p == 0)
				break;
			b = p + 1;
		}
	}
	return n;
}

/* length of a leading "[only|not] type [and]" in a query, 0 if none */
static size_t type_prefix(const char *q, size_t n, bool *negated)
{
	size_t i = 0, w;
	*negated = false;
	while (i < n && isspace((unsigned char)q[i]))
		i++;
	if (i >= n || q[i] == '(')
		return 0;
	w = i;
	while (w < n && ident_char(q[w]))
		w++;
	if ((w - i == 4 && strncasecmp(q + i, "only", 4) == 0) ||
	    (w - i == 3 && strncasecmp(q + i, "not", 3) == 0)) {
		*negated = (q[i] == 'n' || q[i] == 'N');
		i = w;
		while (i < n && isspace((unsigned char)q[i]))
			i++;
		w = i;
		while (w < n && ident_char(q[w]))
			w++;
	}
	/* skip "and" after the type */
	i = w;
	while (i < n && isspace((unsigned char)q[i]))
		i++;
	if (n - i >= 3 && strncasecmp(q + i, "and", 3) == 0 &&
	    (n - i == 3 || !ident_char(q[i + 3])))
		i += 3;
	return i;
}

static void append(char **r, size_t *rl, const char *s, size_t n)
{
	char *t;
	if (*r == NULL)
		return;
	t = realloc(*r, *rl + n + 1);
	if (t == NULL) {
		free(*r);
		*r = NULL;
		return;
	}
	*r = t;
	memcpy(*r + *rl, s, n);
	*rl += n;
	(*r)[*rl] = 0;
}

/** One media query taken apart: a type (or none) and conditions */
struct mq_part {
	char *type;	/* a type other than "all", or "" */
	char *cond;	/* joined by "and" only, or "" */
	bool never;	/* does not match any screen */
};

/* is it a plain "(a) and (b)", that can have more added with "and"? */
static bool cond_is_and(const char *c)
{
	int depth = 0;
	size_t i;

	if (strncasecmp(c, "not", 3) == 0 && !ident_char(c[3]))
		return false;
	for (i = 0; c[i] != 0; i++) {
		if (c[i] == '(')
			depth++;
		else if (c[i] == ')')
			depth--;
		else if (depth == 0 && strncasecmp(c + i, "or", 2) == 0 &&
			 !ident_char(c[i + 2]) &&
			 (i == 0 || !ident_char(c[i - 1])))
			return false;
	}
	return true;
}

static void mq_part_free(struct mq_part *p)
{
	free(p->type);
	free(p->cond);
}

static bool mq_part_get(const char *s, size_t len, struct mq_part *p)
{
	char *q = strndup_trim(s, len), *c;
	size_t n, a, b, k = 0;
	bool neg = false, screen;

	memset(p, 0, sizeof *p);
	if (q == NULL)
		return false;
	n = type_prefix(q, strlen(q), &neg);
	/* ("not (a)" has no type: the "not" is the condition's own) */
	a = 3;
	while (neg && isspace((unsigned char) q[a]))
		a++;
	if (neg && q[a] == '(') {
		n = 0;
		neg = false;
	}
	c = q + n;
	while (isspace((unsigned char) *c))
		c++;
	/* the type: the last word before the conditions' "and" */
	a = 0;
	if (n > 0) {
		if (strncasecmp(q, "not", 3) == 0 && !ident_char(q[3]))
			a = 3;
		else if (strncasecmp(q, "only", 4) == 0 && !ident_char(q[4]))
			a = 4;
		while (isspace((unsigned char) q[a]))
			a++;
	}
	b = a;
	while (n > 0 && ident_char(q[b]))
		b++;
	screen = (b - a == 3 && strncasecmp(q + a, "all", 3) == 0) ||
		 (b - a == 6 && strncasecmp(q + a, "screen", 6) == 0);
	p->type = calloc(1, b - a + 1);
	p->cond = calloc(1, strlen(c) + 16);
	if (p->type == NULL || p->cond == NULL) {
		mq_part_free(p);
		free(q);
		return false;
	}
	if (neg) {
		/* "not" is of all that follows, the conditions included */
		if (screen && *c == 0)
			p->never = true;
		else if (screen)
			sprintf(p->cond, "(not (%s))", c);
		/* else "not print...": every screen */
	} else {
		if (b - a != 3 || strncasecmp(q + a, "all", 3) != 0)
			for (k = 0; k < b - a; k++)
				p->type[k] = q[a + k];
		if (*c != 0)
			sprintf(p->cond, cond_is_and(c) ? "%s" : "(%s)", c);
	}
	free(q);
	return true;
}

/** Media query lists A and B combined: both must hold */
static char *combine_media(const char *a, const char *b)
{
	const char *as[32], *bs[32];
	size_t al[32], bl[32];
	int na = split_list(a, as, al, 32), nb = split_list(b, bs, bl, 32);
	char *r = calloc(1, 1);
	size_t rl = 0;

	for (int i = 0; i < na; i++) {
		for (int j = 0; j < nb; j++) {
			struct mq_part x, y;
			const char *type;

			if (!mq_part_get(as[i], al[i], &x)) {
				free(r);
				return NULL;
			}
			if (!mq_part_get(bs[j], bl[j], &y)) {
				mq_part_free(&x);
				free(r);
				return NULL;
			}
			if (!x.never && !y.never) {
				/* of two types, the one that is not this */
				type = x.type[0] == 0 ||
					(y.type[0] != 0 && strcasecmp(x.type,
						"screen") == 0) ?
					y.type : x.type;
				if (rl > 0)
					append(&r, &rl, ", ", 2);
				if (type[0] == 0 && x.cond[0] == 0 &&
				    y.cond[0] == 0)
					type = "all";
				append(&r, &rl, type, strlen(type));
				if (type[0] != 0 && x.cond[0] != 0)
					append(&r, &rl, " and ", 5);
				append(&r, &rl, x.cond, strlen(x.cond));
				if (y.cond[0] != 0) {
					if (type[0] != 0 || x.cond[0] != 0)
						append(&r, &rl, " and ", 5);
					append(&r, &rl, y.cond,
							strlen(y.cond));
				}
			}
			mq_part_free(&x);
			mq_part_free(&y);
		}
	}
	if (rl == 0)
		append(&r, &rl, "not all", 7);
	return r;
}

/* combine_media, remembering the last few: sheets repeat the same pairs */
static char *combine_media_cached(struct css_flatten *f, const char *a,
		const char *b)
{
	unsigned int i;
	char *r;

	for (i = 0; i < 8; i++)
		if (f->mc[i].r != NULL && strcmp(f->mc[i].b, b) == 0 &&
		    strcmp(f->mc[i].a, a) == 0)
			return strdup(f->mc[i].r);
	r = combine_media(a, b);
	if (r == NULL)
		return NULL;
	i = f->mc_next++ & 7;
	free(f->mc[i].a);
	free(f->mc[i].b);
	free(f->mc[i].r);
	f->mc[i].a = strdup(a);
	f->mc[i].b = strdup(b);
	f->mc[i].r = strdup(r);
	if (f->mc[i].a == NULL || f->mc[i].b == NULL) {
		free(f->mc[i].r);
		f->mc[i].r = NULL;
	}
	return r;
}

/* ---- @supports ------------------------------------------------------- */

struct sp {
	const char *s;
	size_t n, i;
	css_flatten_supports_fn fn;
};

static void sp_ws(struct sp *p)
{
	while (p->i < p->n && isspace((unsigned char)p->s[p->i]))
		p->i++;
}

static bool sp_word(struct sp *p, const char *w)
{
	size_t l = strlen(w);
	if (p->n - p->i >= l && strncasecmp(p->s + p->i, w, l) == 0 &&
	    (p->i + l == p->n || !ident_char(p->s[p->i + l]))) {
		p->i += l;
		return true;
	}
	return false;
}

/* index just past the ')' matching the '(' at p->i - 1 */
static size_t sp_close(struct sp *p)
{
	int d = 1;
	size_t i = p->i;
	char q = 0;
	for (; i < p->n; i++) {
		char c = p->s[i];
		if (q) {
			if (c == q)
				q = 0;
			continue;
		}
		if (c == '"' || c == '\'')
			q = c;
		else if (c == '(')
			d++;
		else if (c == ')' && --d == 0)
			return i + 1;
	}
	return p->n;
}

static bool sp_condition(struct sp *p);

static bool sp_in_parens(struct sp *p)
{
	size_t start, end, colon = 0;
	int d = 0;

	sp_ws(p);
	if (p->i < p->n && p->s[p->i] == '(') {
		p->i++;
		start = p->i;
		end = sp_close(p);	/* past ')' */
		/* a declaration has a top-level ':' */
		for (size_t k = start; k + 1 < end; k++) {
			char c = p->s[k];
			if (c == '(')
				d++;
			else if (c == ')')
				d--;
			else if (c == ':' && d == 0) {
				colon = k;
				break;
			}
		}
		{
			size_t k = start;
			while (k < end && isspace((unsigned char)p->s[k]))
				k++;
			if (k < end && p->s[k] == '(')
				colon = 0;	/* nested condition */
			else if (k < end && (strncasecmp(p->s + k, "not", 3) == 0) &&
				 k + 3 < end && !ident_char(p->s[k + 3]))
				colon = 0;
		}
		if (colon != 0) {
			bool r = p->fn(p->s + start, end - 1 - start);
			p->i = end;
			return r;
		} else {
			struct sp q = { p->s, end - 1, start, p->fn };
			bool r = sp_condition(&q);
			p->i = end;
			return r;
		}
	}
	if (p->n - p->i > 9 && strncasecmp(p->s + p->i, "selector(", 9) == 0) {
		/* the one that is asked about: "selector(:has(a))" */
		size_t start = p->i + 9, k = start;
		p->i = start;
		p->i = sp_close(p);
		while (k < p->i && p->s[k] != ':' && p->s[k] != ')')
			k++;
		return p->i - k > 5 &&
				strncasecmp(p->s + k, ":has(", 5) == 0;
	}
	/* selector(...), font-tech(...) and the like: assume not */
	while (p->i < p->n && ident_char(p->s[p->i]))
		p->i++;
	if (p->i < p->n && p->s[p->i] == '(') {
		p->i++;
		p->i = sp_close(p);
	} else {
		p->i = p->n;
	}
	return false;
}

static bool sp_condition(struct sp *p)
{
	bool r;

	sp_ws(p);
	if (sp_word(p, "not"))
		return !sp_in_parens(p);
	r = sp_in_parens(p);
	for (;;) {
		sp_ws(p);
		if (p->i >= p->n)
			break;
		if (sp_word(p, "and")) {
			bool x = sp_in_parens(p);
			r = r && x;
		} else if (sp_word(p, "or")) {
			bool x = sp_in_parens(p);
			r = r || x;
		} else {
			return false;	/* not understood */
		}
	}
	return r;
}

bool css_flatten_supports_condition(css_flatten_supports_fn fn,
		const char *s, size_t len)
{
	struct sp p = { s, len, 0, fn };
	return sp_condition(&p);
}

/* ---- the filter ------------------------------------------------------ */

struct css_flatten *css_flatten_create(css_flatten_supports_fn supports)
{
	struct css_flatten *f = calloc(1, sizeof(*f));
	if (f != NULL)
		f->supports = supports;
	return f;
}

void css_flatten_destroy(struct css_flatten *f)
{
	if (f == NULL)
		return;
	for (int i = 0; i < f->depth && i < MAX_DEPTH; i++) {
		free(f->stack[i].media);
		if (f->stack[i].own)
			free(f->stack[i].par);
	}
	free(f->parbuf);
	for (int i = 0; i < 8; i++) {
		free(f->mc[i].a);
		free(f->mc[i].b);
		free(f->mc[i].r);
	}
	free(f->out);
	free(f->sel);
	free(f);
}

/* ---- calc() in media queries ---------------------------------------- *
 * libcss cannot evaluate calc() in a media feature.  There em and rem are
 * the initial font size (16px), so every length calc() folds to plain px:
 * "(width < calc(1rem * 2 + 31rem))" becomes "(width < 528px)". */

struct mcalc { const char *s; size_t i, n; int depth; };
struct mval { double v; bool len; };

static bool mc_sum(struct mcalc *c, struct mval *out);

static void mc_ws(struct mcalc *c)
{
	while (c->i < c->n && (c->s[c->i] == ' ' || c->s[c->i] == '\t' ||
			       c->s[c->i] == '\n' || c->s[c->i] == '\r'))
		c->i++;
}

static bool mc_unit(const char *u, size_t len, double *px)
{
	static const struct { const char *u; double px; } units[] = {
		{ "px", 1 }, { "em", 16 }, { "rem", 16 }, { "ex", 8 },
		{ "ch", 8 }, { "pt", 96.0 / 72 }, { "pc", 16 }, { "in", 96 },
		{ "cm", 96 / 2.54 }, { "mm", 96 / 25.4 }, { "q", 96 / 101.6 },
	};
	size_t k;
	for (k = 0; k < sizeof(units) / sizeof(units[0]); k++)
		if (strlen(units[k].u) == len &&
		    strncasecmp(units[k].u, u, len) == 0) {
			*px = units[k].px;
			return true;
		}
	return false;
}

static bool mc_term(struct mcalc *c, struct mval *out)
{
	mc_ws(c);
	if (c->i >= c->n || ++c->depth > 32)
		return false;
	if (c->s[c->i] == '(' ||
	    (c->n - c->i > 5 && strncasecmp(c->s + c->i, "calc(", 5) == 0)) {
		c->i += c->s[c->i] == '(' ? 1 : 5;
		if (!mc_sum(c, out))
			return false;
		mc_ws(c);
		if (c->i >= c->n || c->s[c->i] != ')')
			return false;
		c->i++;
	} else {
		char buf[32], *end;
		size_t st = c->i, ul;
		double px;
		while (c->i < c->n && (isdigit((unsigned char)c->s[c->i]) ||
		       c->s[c->i] == '.' || ((c->s[c->i] == '-' ||
		       c->s[c->i] == '+') && c->i == st)))
			c->i++;
		if (c->i == st || c->i - st >= sizeof(buf))
			return false;
		memcpy(buf, c->s + st, c->i - st);
		buf[c->i - st] = '\0';
		out->v = strtod(buf, &end);
		if (*end != '\0')
			return false;
		st = c->i;
		while (c->i < c->n && isalpha((unsigned char)c->s[c->i]))
			c->i++;
		ul = c->i - st;
		out->len = ul > 0;
		if (ul > 0) {
			if (!mc_unit(c->s + st, ul, &px))
				return false;
			out->v *= px;
		}
	}
	c->depth--;
	return true;
}

static bool mc_product(struct mcalc *c, struct mval *out)
{
	struct mval b;
	if (!mc_term(c, out))
		return false;
	for (;;) {
		char op;
		mc_ws(c);
		if (c->i >= c->n || (c->s[c->i] != '*' && c->s[c->i] != '/'))
			return true;
		op = c->s[c->i++];
		if (!mc_term(c, &b))
			return false;
		if (op == '*') {
			if (out->len && b.len)
				return false;
			out->v *= b.v;
			out->len = out->len || b.len;
		} else {
			if (b.len || b.v == 0)
				return false;
			out->v /= b.v;
		}
	}
}

static bool mc_sum(struct mcalc *c, struct mval *out)
{
	struct mval b;
	if (!mc_product(c, out))
		return false;
	for (;;) {
		char op;
		mc_ws(c);
		if (c->i >= c->n || (c->s[c->i] != '+' && c->s[c->i] != '-'))
			return true;
		op = c->s[c->i++];
		if (!mc_product(c, &b))
			return false;
		if (out->len != b.len && !(b.v == 0 || out->v == 0))
			return false;
		out->v += op == '+' ? b.v : -b.v;
		out->len = out->len || b.len;
	}
}

/* q with each calc() folded; q itself (owned) when there is none or one
 * cannot be folded */
static char *media_fold_calc(char *q)
{
	size_t n = strlen(q), i = 0;
	char *r, *w;

	for (i = 0; i + 5 <= n; i++)
		if (strncasecmp(q + i, "calc(", 5) == 0)
			break;
	if (i + 5 > n)
		return q;
	i = 0;
	r = malloc(n + 1);	/* folding only ever shortens */
	if (r == NULL)
		return q;
	w = r;
	while (i < n) {
		if (n - i > 5 && strncasecmp(q + i, "calc(", 5) == 0 &&
		    (i == 0 || !ident_char(q[i - 1]))) {
			struct mcalc c = { q, i, n, 0 };
			struct mval v = { 0, false };
			if (mc_term(&c, &v) && v.len) {
				char num[40];
				int k = snprintf(num, sizeof num, "%.2fpx", v.v);
				if (k > 0 && (size_t)k <= c.i - i) {
					memcpy(w, num, k);
					w += k;
					i = c.i;
					continue;
				}
			}
			free(r);
			return q;	/* leave it as it was */
		}
		*w++ = q[i++];
	}
	*w = '\0';
	free(q);
	return r;
}

/* ---- @layer ---------------------------------------------------------- */

/* The layers seen, by number - 1.  libcss is told which one rules are in by
 * "@ns-layer <number> <number of the layer around it>;" */
static struct {
	char *name;		/* from the outermost: "a.b" */
	uint16_t parent;
} *layers;
static int nlayers;

#define MAX_LAYERS 2047		/* CSS_LAYER_MAX in libcss */

/** the layer rules are in here, 0 if none */
static int current_layer(const struct css_flatten *f)
{
	int i;
	for (i = (f->depth < MAX_DEPTH ? f->depth : MAX_DEPTH) - 1;
	     i >= 0; i--)
		if (f->stack[i].type == B_LAYER)
			return f->stack[i].layer;
	return 0;
}

static void emit_layer(struct css_flatten *f, int n)
{
	char b[40];
	if (n > 0 && layers[n - 1].parent > 0)
		snprintf(b, sizeof b, "@ns-layer %d %d;", n,
				layers[n - 1].parent);
	else
		snprintf(b, sizeof b, "@ns-layer %d;", n);
	emits_raw(f, b);
}

/** number of the layer called name inside parent; 0 if there are too many */
static int layer_number(int parent, const char *name, size_t len)
{
	const char *pn = parent > 0 ? layers[parent - 1].name : "";
	size_t pl = strlen(pn);
	char *full = malloc(pl + len + 2);
	int i;

	if (full == NULL)
		return 0;
	sprintf(full, "%s.%.*s", pn, (int) len, name);
	for (i = 0; i < nlayers; i++)
		if (strcmp(layers[i].name, full) == 0) {
			free(full);
			return i + 1;
		}
	if (nlayers == MAX_LAYERS) {
		free(full);
		return 0;
	}
	if ((nlayers & 15) == 0) {
		void *l = realloc(layers, (nlayers + 16) * sizeof(*layers));
		if (l == NULL) {
			free(full);
			return 0;
		}
		layers = l;
	}
	layers[nlayers].name = full;
	layers[nlayers].parent = parent;
	return ++nlayers;
}

/** enter the layer "a.b.c" (or an unnamed one); its number */
static int enter_layer(struct css_flatten *f, const char *s, size_t n)
{
	int l = current_layer(f);
	size_t i = 0, j;

	while (n > 0 && isspace((unsigned char) s[n - 1]))
		n--;
	while (i < n && isspace((unsigned char) s[i]))
		i++;
	if (i == n) {
		char b[16];
		int k = snprintf(b, sizeof b, "#%u", f->anon_layers++);
		l = layer_number(l, b, k);
		emit_layer(f, l);
		return l;
	}
	for (; i < n; i = j + 1) {
		for (j = i; j < n && s[j] != '.'; j++)
			if (s[j] == '\\')
				j++;
		if (j > n)
			j = n;
		l = layer_number(l, s + i, j - i);
		emit_layer(f, l);
		if (l == 0)
			break;
	}
	return l;
}

/** "@layer a, b;" fixes the order of layers still to come */
static void layer_statement(struct css_flatten *f)
{
	const char *s = f->pre + 6, *e = f->pre + f->plen, *p;

	/* (inside a condition it would have to be closed for this) */
	if (f->skip > 0 || !at_rule_level(f) || current_media(f) != NULL)
		return;
	for (; s < e; s = p + 1) {
		for (p = s; p < e && *p != ','; p++)
			;
		enter_layer(f, s, p - s);
	}
	emit_layer(f, current_layer(f));
}

/* the prelude is complete with a ';' (statement) */
static void prelude_statement(struct css_flatten *f)
{
	if (f->kw == KW_LAYER)
		layer_statement(f);
	if (f->kw != KW_LAYER) {
		emit_raw(f, f->pre, f->plen);
		emitc_raw(f, ';');
	}
	f->plen = 0;
	f->mode = M_NORMAL;
	f->prev = ';';
}

/* ---- @container ------------------------------------------------------ */

/* the queries seen, each once; sheets may outlive the page, so they stay */
static struct css_flatten_cq *cqs;
static int ncqs;

/* exported function documented in css_flatten.h */
const struct css_flatten_cq *css_flatten_container_query(int i)
{
	return i >= 0 && i < ncqs ? &cqs[i] : NULL;
}

static bool cq_contains(const char *s, const char *w)
{
	return strcasestr(s, w) != NULL;
}

/**
 * The number of a container query, noting it if it is new.
 *
 * \param s  the prelude: [name] [condition]
 * \return -1 if it asks for something that never holds here
 */
static int cq_number(const char *s, size_t n)
{
	char *t = strndup_trim(s, n), *name = NULL, *cond, *w, *p;
	struct css_flatten_cq *a;
	int i;

	if (t == NULL)
		return -1;
	p = t;
	if (ident_char(*p) || *p == '\\' || (unsigned char) *p >= 0x80) {
		char *o;
		w = o = strdup(p);
		if (w == NULL) {
			free(t);
			return -1;
		}
		while (ident_char(*p) || *p == '\\' ||
		       (unsigned char) *p >= 0x80) {
			if (*p == '\\' && p[1] != '\0')
				p++;
			*o++ = *p++;
		}
		*o = '\0';
		if (strcasecmp(w, "not") == 0 || *p == '(') {
			/* not a name, but "not (...)" or "style(...)" */
			free(w);
			p = t;
		} else {
			name = w;
		}
	}
	/* the logical sizes are the physical ones in horizontal text */
	cond = malloc(strlen(p) + 4);
	if (cond == NULL || cq_contains(p, "style(") ||
	    cq_contains(p, "scroll-state(")) {
		free(cond);
		free(name);
		free(t);
		return -1;
	}
	for (w = cond; *p != '\0'; ) {
		if (strncasecmp(p, "inline-size", 11) == 0) {
			w += sprintf(w, "width");
			p += 11;
		} else if (strncasecmp(p, "block-size", 10) == 0) {
			w += sprintf(w, "height");
			p += 10;
		} else {
			*w++ = *p++;
		}
	}
	*w = '\0';
	free(t);
	for (w = cond; isspace((unsigned char) *w); )
		w++;
	memmove(cond, w, strlen(w) + 1);
	if (cond[0] == '\0')
		strcpy(cond, "all");	/* just the container */
	cond = media_fold_calc(cond);

	for (i = 0; i < ncqs; i++)
		if (strcmp(cqs[i].cond, cond) == 0 &&
		    (name == NULL ? cqs[i].name == NULL :
		     cqs[i].name != NULL && strcmp(cqs[i].name, name) == 0)) {
			free(name);
			free(cond);
			return i;
		}
	if (ncqs == CSS_FLATTEN_CQ_MAX) {
		free(name);
		free(cond);
		return -1;
	}
	if ((ncqs & 31) == 0) {
		a = realloc(cqs, (ncqs + 32) * sizeof(*cqs));
		if (a == NULL) {
			free(name);
			free(cond);
			return -1;
		}
		cqs = a;
	}
	cqs[ncqs].name = name;
	cqs[ncqs].cond = cond;
	cqs[ncqs].needs_height = cq_contains(cond, "height") ||
			cq_contains(cond, "aspect-ratio") ||
			cq_contains(cond, "orientation");
	return ncqs++;
}

/* the prelude is complete with a '{' */
static void prelude_block(struct css_flatten *f)
{
	const char *cond = f->pre;
	size_t clen = f->plen;
	char *par = (char *) style_parent(f);	/* outlives this block */
	char cq[32];

	/* the condition follows the keyword */
	while (clen > 0 && *cond != ' ' && *cond != '\t' && *cond != '\n' &&
	       *cond != '(' && *cond != '\r') {
		cond++;
		clen--;
	}

	f->mode = M_NORMAL;
	f->prev = '{';

	if (f->skip > 0) {
		push(f, B_NORMAL, NULL);
		f->plen = 0;
		return;
	}

	if (f->depth >= MAX_DEPTH)
		par = NULL;
	if (f->kw == KW_CONTAINER) {
		/* as a media query, which nests and combines like one */
		int q = cq_number(cond, clen);
		if (q < 0) {
			par = NULL;
			push(f, B_SKIP, NULL);
			f->skip++;
			f->plen = 0;
			return;
		}
		clen = snprintf(cq, sizeof cq, "(-ns-cq:%d)", q);
		cond = cq;
		f->kw = KW_MEDIA;
	}
	switch (f->kw) {
	case KW_LAYER: {
		const char *cur;
		int l;
		close_parent(f);
		if (f->depth >= MAX_DEPTH || par != NULL || !at_rule_level(f)) {
			push(f, B_DROP, NULL);
			break;
		}
		cur = current_media(f);
		if (cur != NULL)
			emitc_raw(f, '}');
		l = enter_layer(f, cond, clen);
		if (cur != NULL) {
			emits_raw(f, "@media ");
			emits_raw(f, cur);
			emitc_raw(f, '{');
		}
		push(f, B_LAYER, NULL);
		f->stack[f->depth - 1].layer = l;
		break;
	}

	case KW_SUPPORTS:
		if (f->supports != NULL &&
		    css_flatten_supports_condition(f->supports, cond, clen)) {
			close_parent(f);
			push(f, B_DROP, NULL);
		} else {
			par = NULL;
			push(f, B_SKIP, NULL);
			f->skip++;
		}
		break;

	case KW_MEDIA:
		if (at_rule_level(f)) {
			char *q = strndup_trim(cond, clen);
			const char *cur = current_media(f);
			if (q == NULL) {
				f->oom = true;
				break;
			}
			q = media_fold_calc(q);
			close_parent(f);
			if (cur == NULL) {
				emits_raw(f, "@media ");
				emits_raw(f, q);
				emitc_raw(f, '{');
				push(f, B_MEDIA, q);
			} else {
				char *c = combine_media_cached(f, cur, q);
				free(q);
				if (c == NULL) {
					f->oom = true;
					break;
				}
				emits_raw(f, "}@media ");
				emits_raw(f, c);
				emitc_raw(f, '{');
				push(f, B_MEDIA_NESTED, c);
			}
			break;
		}
		/* nested in a style rule: leave it */
		/* fall through */
	default:
		emit_raw(f, f->pre, f->plen);
		emitc_raw(f, '{');
		push(f, B_NORMAL, NULL);
		par = NULL;
		break;
	}
	if (par != NULL && f->depth <= MAX_DEPTH)
		f->stack[f->depth - 1].par = par;
	f->plen = 0;
}

static void block_end(struct css_flatten *f)
{
	enum block type = B_NORMAL;
	char *media = NULL;

	if (f->depth == 0) {
		emitc_raw(f, '}');
		return;
	}
	if (f->skip == 0 && style_parent(f) != NULL)
		close_parent(f);
	f->depth--;
	if (f->depth < MAX_DEPTH) {
		if (f->stack[f->depth].own)
			free(f->stack[f->depth].par);
		f->stack[f->depth].par = NULL;
		f->stack[f->depth].own = false;
		type = f->stack[f->depth].type;
		media = f->stack[f->depth].media;
		f->stack[f->depth].media = NULL;
	}

	switch (type) {
	case B_SKIP:
		f->skip--;
		break;
	case B_DROP:
	case B_STYLE:	/* closed above */
		break;
	case B_LAYER: {
		/* back to the enclosing layer */
		const char *cur = current_media(f);
		if (cur != NULL)
			emitc_raw(f, '}');
		emit_layer(f, current_layer(f));
		if (cur != NULL) {
			emits_raw(f, "@media ");
			emits_raw(f, cur);
			emitc_raw(f, '{');
		}
		break;
	}
	case B_MEDIA_NESTED: {
		/* back to the enclosing query */
		const char *cur = current_media(f);
		emitc_raw(f, '}');
		if (cur != NULL) {
			emits_raw(f, "@media ");
			emits_raw(f, cur);
			emitc_raw(f, '{');
		}
		break;
	}
	default:
		emitc_raw(f, '}');
		break;
	}
	free(media);
}

static void prelude_char(struct css_flatten *f, char c)
{
	if (f->plen < MAX_PRELUDE)
		f->pre[f->plen++] = c;
}

/* ---- clip-path that hides everything ---------------------------------
 * libcss has no clip-path.  "Visually hidden" helpers clip to nothing
 * (polygon(0 0,0 0), inset(50%), circle(0)): such a declaration is
 * rewritten in place to visibility:hidden, which keeps the layout and
 * draws nothing.  Others are left alone (ignored, as before). */
static bool cp_zero_area(const char *v, size_t n)
{
	size_t i = 0, k;
	while (i < n && isspace((unsigned char) v[i]))
		i++;
	v += i;
	n -= i;
	if (n > 8 && strncasecmp(v, "polygon(", 8) == 0) {
		/* fewer than three points, or all points the same */
		char first[64] = "", pt[64];
		int pts = 0;
		bool same = true;
		size_t a = 8;
		const char *e = memchr(v, ')', n);
		if (e == NULL)
			return false;
		while (a < (size_t)(e - v)) {
			size_t b = a, l = 0;
			while (b < (size_t)(e - v) && v[b] != ',')
				b++;
			for (k = a; k < b && l < sizeof pt - 1; k++)
				if (!isspace((unsigned char) v[k]))
					pt[l++] = v[k];
			pt[l] = 0;
			if (l > 0) {
				if (strchr(pt, '(') != NULL)
					return false;	/* calc() etc. */
				if (pts == 0)
					strcpy(first, pt);
				else if (strcmp(first, pt) != 0)
					same = false;
				pts++;
			}
			a = b + 1;
		}
		return pts > 0 && (pts < 3 || same);
	}
	if (n > 6 && strncasecmp(v, "inset(", 6) == 0) {
		char *end;
		double d = strtod(v + 6, &end);
		return end != v + 6 && *end == '%' && d >= 50;
	}
	if (n > 7 && strncasecmp(v, "circle(", 7) == 0) {
		char *end;
		double d = strtod(v + 7, &end);
		return end != v + 7 && d == 0 &&
			(*end == ')' || isspace((unsigned char) *end) ||
			 isalpha((unsigned char) *end));
	}
	return false;
}

static void cp_rewrite(char *s, size_t n)
{
	static const char rep[] = "visibility:hidden";
	size_t i = 0;
	while (i + 10 < n) {
		char *p = memchr(s + i, 'c', n - i);
		size_t at, v, e;
		if (p == NULL)
			return;
		at = (size_t)(p - s);
		i = at + 1;
		if (n - at < 10 || strncasecmp(p, "clip-path", 9) != 0)
			continue;
		if (at > 0 && s[at - 1] != '{' && s[at - 1] != ';' &&
		    !isspace((unsigned char) s[at - 1]))
			continue;
		v = at + 9;
		while (v < n && isspace((unsigned char) s[v]))
			v++;
		if (v >= n || s[v] != ':')
			continue;
		v++;
		for (e = v; e < n && s[e] != ';' && s[e] != '}' && s[e] != '!'; e++)
			;
		if (e >= n)
			return;
		if (!cp_zero_area(s + v, e - v) || e - at < sizeof rep - 1)
			continue;
		memcpy(s + at, rep, sizeof rep - 1);
		memset(s + at + sizeof rep - 1, ' ', e - at - (sizeof rep - 1));
		i = e;
	}
}

long css_flatten_chunk(struct css_flatten *f, const char *in, size_t len,
		const char **out)
{
	f->olen = 0;

	for (size_t i = 0; i < len; i++) {
		char c = in[i];

		switch (f->mode) {
		case M_COMMENT:
			emitc(f, c);
			if (f->prev == '*' && c == '/') {
				f->mode = M_NORMAL;
				c = 0;
			}
			f->prev = c;
			continue;

		case M_STRING:
			emitc(f, c);
			if (f->escaped)
				f->escaped = false;
			else if (c == '\\')
				f->escaped = true;
			else if (c == f->quote || c == '\n')
				f->mode = M_NORMAL;
			f->prev = c;
			continue;

		case M_PRELUDE:
			if (!f->kw_done) {
				if (ident_char(c) && f->plen < 32) {
					prelude_char(f, c);
					continue;
				}
				f->kw_done = true;
				if (f->plen == 6 &&
				    strncasecmp(f->pre, "@layer", 6) == 0)
					f->kw = KW_LAYER;
				else if (f->plen == 6 &&
				    strncasecmp(f->pre, "@media", 6) == 0)
					f->kw = KW_MEDIA;
				else if (f->plen == 9 &&
				    strncasecmp(f->pre, "@supports", 9) == 0)
					f->kw = KW_SUPPORTS;
				else if (f->plen == 10 &&
				    strncasecmp(f->pre, "@container", 10) == 0)
					f->kw = KW_CONTAINER;
				else {
					/* not ours: pass it on unchanged */
					f->at_other = f->skip == 0;
					if (f->skip == 0 &&
					    style_parent(f) != NULL) {
						/* (see nested_block) */
						f->mode = M_NORMAL;
						f->prev = 'x';
						break;
					}
					emitn(f, f->pre, f->plen);
					f->plen = 0;
					f->mode = M_NORMAL;
					f->prev = 'x';
					break;	/* c as normal text */
				}
			}
			if (f->pcomment) {
				if (f->prev == '*' && c == '/')
					f->pcomment = false;
				f->prev = c == '/' ? 0 : c;
				continue;	/* comments in preludes go */
			}
			if (f->pquote) {
				prelude_char(f, c);
				if (c == f->pquote)
					f->pquote = 0;
				f->prev = c;
				continue;
			}
			if (c == '*' && f->prev == '/') {
				f->plen--;	/* drop the '/' */
				f->pcomment = true;
				f->prev = 0;
				continue;
			}
			if (c == '"' || c == '\'') {
				f->pquote = c;
			} else if (c == ';') {
				prelude_statement(f);
				continue;
			} else if (c == '{') {
				prelude_block(f);
				continue;
			} else if (c == '}') {
				/* malformed: give it back */
				emitn(f, f->pre, f->plen);
				f->plen = 0;
				f->mode = M_NORMAL;
				break;
			}
			prelude_char(f, c);
			f->prev = c;
			continue;

		case M_NORMAL:
			break;
		}

		/* M_NORMAL */
		if (f->escaped) {
			f->escaped = false;
			emitc(f, c);
			f->prev = 'x';
			continue;
		}
		/* a whole plain declaration in this chunk: straight through,
		 * without being held back */
		if (f->open && f->slen == 0 && f->skip == 0 && !f->at_other &&
		    !f->sel_overflow && f->prev != '/' &&
		    style_parent(f) != NULL) {
			size_t j;
			int d = 0;
			for (j = i; j < len; j++) {
				char t = in[j];
				if (t == ';' || t == '}') {
					break;
				} else if (t == '(') {
					d++;
				} else if (t == ')') {
					if (--d < 0)
						break;
				} else if (t == '{' || t == '"' || t == '\'' ||
					   t == '\\' || t == '@' || t == '*' ||
					   t == '[') {
					d = -1;
					break;
				}
			}
			if (j < len && d == 0 && j > i) {
				if (in[j] == ';')
					j++;
				emit_raw(f, in + i, j - i);
				f->prev = in[j - 1];
				i = j - 1;
				continue;
			}
		}
		/* plain text up to the next character that matters: one span
		 * (per-character emitting was a tenth of CNN's sheet parse) */
		if (c != '\\' && c != '*' && c != '"' && c != '\'' &&
		    c != '@' && c != '{' && c != '}' && c != ';') {
			size_t j = i + 1;
			while (j < len) {
				char d = in[j];
				if (d == '\\' || d == '*' || d == '"' ||
				    d == '\'' || d == '@' || d == '{' ||
				    d == '}' || d == ';')
					break;
				j++;
			}
			emitn(f, in + i, j - i);
			f->prev = in[j - 1];
			i = j - 1;
			continue;
		}
		switch (c) {
		case '\\':
			f->escaped = true;
			break;
		case '*':
			if (f->prev == '/') {
				f->mode = M_COMMENT;
				emitc(f, c);
				f->prev = 0;
				continue;
			}
			break;
		case '"':
		case '\'':
			f->mode = M_STRING;
			f->quote = c;
			break;
		case '@':
			if (!ident_char(f->prev)) {
				sel_flush(f);
				f->mode = M_PRELUDE;
				f->kw_done = false;
				f->kw = KW_OTHER;
				f->pquote = 0;
				f->pcomment = false;
				f->pre[0] = '@';
				f->plen = 1;
				f->prev = c;
				continue;
			}
			break;
		case '{':
			f->prev = c;
			if (f->skip > 0) {
				push(f, B_NORMAL, NULL);
			} else if (selector_context(f)) {
				style_block(f);
			} else if (style_parent(f) != NULL) {
				if (!held_balanced(f, false))
					break;	/* in an unquoted url() */
				nested_block(f);
			} else {
				emit_raw(f, &c, 1);
				push(f, B_NORMAL, NULL);
			}
			continue;
		case '}':
			if (f->skip == 0 && style_parent(f) != NULL &&
			    !held_balanced(f, true))
				break;
			if (f->at_other)
				f->slen = 0;	/* (only in a style rule) */
			f->at_other = false;
			sel_flush(f);
			block_end(f);
			f->prev = c;
			continue;
		case ';':
			if (f->skip == 0 && style_parent(f) != NULL) {
				if (!held_balanced(f, false))
					break;
				if (f->at_other) {	/* "@apply x;" */
					f->at_other = false;
					f->slen = 0;
					f->prev = c;
					continue;
				}
			} else if (!selector_context(f)) {
				break;
			}
			f->at_other = false;
			emitc(f, c);
			sel_flush(f);
			f->prev = c;
			continue;
		}
		emitc(f, c);
		f->prev = c;
	}

	if (!f->oom)
		cp_rewrite(f->out, f->olen);
	*out = f->out;
	return f->oom ? -1 : (long) f->olen;
}

long css_flatten_end(struct css_flatten *f, const char **out)
{
	f->olen = 0;
	sel_flush(f);
	if (f->mode == M_PRELUDE) {
		if (f->kw != KW_LAYER)
			emitn(f, f->pre, f->plen);
		f->plen = 0;
		f->mode = M_NORMAL;
	}
	if (!f->oom)
		cp_rewrite(f->out, f->olen);
	*out = f->out;
	return f->oom ? -1 : (long) f->olen;
}

/* exported function documented in css_flatten.h */
char *css_flatten_media_query(const char *q, size_t len)
{
	char *r = strndup_trim(q, len);
	return r != NULL ? media_fold_calc(r) : NULL;
}
