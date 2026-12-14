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
	B_DROP,		/* wrapper removed: @layer, true @supports */
	B_MEDIA,	/* top-level @media, emitted */
	B_MEDIA_NESTED,	/* nested @media: emitted as a combined top-level one */
	B_SKIP		/* false @supports: contents dropped */
};

enum kw { KW_OTHER, KW_LAYER, KW_MEDIA, KW_SUPPORTS };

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
		char *media;	/* B_MEDIA*: query in force inside */
	} stack[MAX_DEPTH];
	int skip;		/* >0: inside a false @supports */

	char *out;
	size_t olen, ocap;
	bool oom;

	/* selector text held back until its '{' (for :is() / :where()) */
	char *sel;
	size_t slen, scap;
	bool sel_overflow;

	css_flatten_supports_fn supports;
};

/* ---- output ---------------------------------------------------------- */

static bool selector_context(const struct css_flatten *f);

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
	if (f->slen > 0)
		emit_raw(f, f->sel, f->slen);
	f->slen = 0;
	f->sel_overflow = false;
}

/* output, held back while a selector is being read */
static void emitn(struct css_flatten *f, const char *s, size_t n)
{
	if (f->skip > 0 || f->oom || n == 0)
		return;
	if (!f->sel_overflow && f->mode != M_PRELUDE && selector_context(f)) {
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
	return t == B_DROP || t == B_MEDIA || t == B_MEDIA_NESTED;
}

/* ---- :is() / :where() ------------------------------------------------ */

#define SEL_EXPAND_MAX 64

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

	if (at < 0) {
		if (*count >= SEL_EXPAND_MAX)
			return false;
		if ((*count)++ > 0)
			sb_add(out, ", ", 2);
		sb_add(out, s, len);
		return !out->oom;
	}
	if (level > 4)
		return false;
	end = group_end(s, len, at + nlen);
	if (end < 0)
		return false;
	n = split_commas(s + at + nlen, end - (at + nlen), st, ln,
			SEL_EXPAND_MAX);
	if (n <= 0)
		return false;

	for (i = 0; i < n; i++) {
		const char *alt = s + at + nlen + st[i];
		size_t alen = ln[i];
		const char *pre = s, *suf = s + end + 1;
		size_t plen = at, sufl = len - end - 1, cs, ac, tl;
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
		/* prefix up to the compound, the alternative's leading
		 * compounds, then its type selector, then the rest of the
		 * prefix compound, then the alternative's last compound */
		sb_add(&one, pre, cs);
		sb_add(&one, alt, ac);
		sb_add(&one, alt + ac, tl);
		sb_add(&one, pre + cs, plen - cs);
		sb_add(&one, alt + ac + tl, alen - ac - tl);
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

/* rewrite the held back selector list if it uses :is() and friends */
static void sel_rewrite(struct css_flatten *f)
{
	size_t st[SEL_EXPAND_MAX], ln[SEL_EXPAND_MAX], dummy;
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

	if (f->slen == 0 || find_is(f->sel, f->slen, &dummy) < 0) {
		/* the common case: no :is() at the top level of any
		 * selector (find_is looks across the whole list) */
		bool any = false;
		for (i = 0; (size_t) i + 3 < f->slen; i++) {
			if (f->sel[i] == ':' && (f->sel[i + 1] | 0x20) == 'i' &&
			    (f->sel[i + 2] | 0x20) == 's' && f->sel[i + 3] == '(')
				any = true;
		}
		if (!any) {
			sel_flush(f);
			return;
		}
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
	if (find_is(f->sel, f->slen, &dummy) < 0) {
		bool any = false;
		for (i = 0; (size_t) i + 3 < f->slen; i++)
			if (f->sel[i] == ':' && (f->sel[i + 1] | 0x20) == 'i' &&
			    (f->sel[i + 2] | 0x20) == 's' && f->sel[i + 3] == '(')
				any = true;
		if (!any) {
			sel_flush(f);
			return;
		}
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
	} else {
		free(media);
	}
	f->depth++;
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
			char *x = strndup_trim(as[i], al[i]);
			char *y = strndup_trim(bs[j], bl[j]);
			bool negx, negy;
			size_t py;

			if (x == NULL || y == NULL) {
				free(x);
				free(y);
				free(r);
				return NULL;
			}
			if (rl > 0)
				append(&r, &rl, ", ", 2);
			py = type_prefix(y, strlen(y), &negy);
			if (strcasecmp(x, "all") == 0 || x[0] == 0) {
				append(&r, &rl, y, strlen(y));
			} else if (strcasecmp(y, "all") == 0 || y[0] == 0) {
				append(&r, &rl, x, strlen(x));
			} else if (py == 0) {
				/* B is only features: A and B */
				append(&r, &rl, x, strlen(x));
				append(&r, &rl, " and ", 5);
				append(&r, &rl, y, strlen(y));
			} else if (type_prefix(x, strlen(x), &negx) == 0) {
				/* only B has a type: it goes first */
				append(&r, &rl, y, strlen(y));
				append(&r, &rl, " and ", 5);
				append(&r, &rl, x, strlen(x));
			} else {
				/* both have types: keep A's, B's features */
				append(&r, &rl, x, strlen(x));
				if (y[py] != 0) {
					append(&r, &rl, " and ", 5);
					append(&r, &rl, y + py, strlen(y + py));
				}
			}
			free(x);
			free(y);
		}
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
	for (int i = 0; i < f->depth && i < MAX_DEPTH; i++)
		free(f->stack[i].media);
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

/* the prelude is complete with a ';' (statement) */
static void prelude_statement(struct css_flatten *f)
{
	if (f->kw != KW_LAYER) {
		emit_raw(f, f->pre, f->plen);
		emitc_raw(f, ';');
	}
	f->plen = 0;
	f->mode = M_NORMAL;
	f->prev = ';';
}

/* the prelude is complete with a '{' */
static void prelude_block(struct css_flatten *f)
{
	const char *cond = f->pre;
	size_t clen = f->plen;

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

	switch (f->kw) {
	case KW_LAYER:
		push(f, B_DROP, NULL);
		break;

	case KW_SUPPORTS:
		if (f->supports != NULL &&
		    css_flatten_supports_condition(f->supports, cond, clen)) {
			push(f, B_DROP, NULL);
		} else {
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
			if (cur == NULL) {
				emits_raw(f, "@media ");
				emits_raw(f, q);
				emitc_raw(f, '{');
				push(f, B_MEDIA, q);
			} else {
				char *c = combine_media(cur, q);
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
		break;
	}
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
	f->depth--;
	if (f->depth < MAX_DEPTH) {
		type = f->stack[f->depth].type;
		media = f->stack[f->depth].media;
		f->stack[f->depth].media = NULL;
	}

	switch (type) {
	case B_SKIP:
		f->skip--;
		break;
	case B_DROP:
		break;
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
				else {
					/* not ours: pass it on unchanged */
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
			if (selector_context(f))
				sel_rewrite(f);
			else
				sel_flush(f);
			emit_raw(f, &c, 1);
			push(f, B_NORMAL, NULL);
			f->prev = c;
			continue;
		case '}':
			sel_flush(f);
			block_end(f);
			f->prev = c;
			continue;
		case ';':
			if (selector_context(f)) {
				emitc(f, c);
				sel_flush(f);
				f->prev = c;
				continue;
			}
			break;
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
