/*
 * ES module source scanner (included by ns_web.c, and by host tests).
 *
 * One pass over a module's text that
 *  - reports the specifier of every static import / export-from, and
 *  - rewrites each dynamic "import(" into "__nsimport(import.meta.url, "
 *    so that it goes through the loader that fetches module graphs.
 *
 * Strings, template literals, comments and regular expression literals
 * are skipped, so text inside them is never taken for an import.  It is a
 * scanner, not a parser: the only ambiguity, "/" as division or the start
 * of a regex, is settled from the previous token as tokenizers do.
 */

#ifndef NS_MODSCAN_H
#define NS_MODSCAN_H

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

typedef void (*modscan_dep_cb)(void *pw, const char *spec, size_t len);

struct modscan_buf {
	char *p;
	size_t len, cap;
	bool fail;
};

static void modscan_put(struct modscan_buf *b, const char *s, size_t n)
{
	if (b->fail || n == 0)
		return;
	if (b->len + n > b->cap) {
		size_t nc = b->cap ? b->cap : 4096;
		char *np;
		while (nc < b->len + n)
			nc *= 2;
		np = realloc(b->p, nc);
		if (np == NULL) {
			b->fail = true;
			return;
		}
		b->p = np;
		b->cap = nc;
	}
	memcpy(b->p + b->len, s, n);
	b->len += n;
}

static bool modscan_idchar(unsigned char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
	       (c >= '0' && c <= '9') || c == '_' || c == '$' || c >= 0x80;
}

/* skip whitespace and comments from i; returns new index */
static size_t modscan_ws(const char *s, size_t n, size_t i)
{
	while (i < n) {
		if (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' ||
		    s[i] == '\r' || s[i] == '\f' || s[i] == '\v') {
			i++;
		} else if (s[i] == '/' && i + 1 < n && s[i + 1] == '/') {
			while (i < n && s[i] != '\n')
				i++;
		} else if (s[i] == '/' && i + 1 < n && s[i + 1] == '*') {
			i += 2;
			while (i + 1 < n && !(s[i] == '*' && s[i + 1] == '/'))
				i++;
			i = (i + 1 < n) ? i + 2 : n;
		} else {
			break;
		}
	}
	return i;
}

/* s[i] is a quote: index after the closing quote */
static size_t modscan_str(const char *s, size_t n, size_t i)
{
	char q = s[i++];
	while (i < n && s[i] != q) {
		if (s[i] == '\\')
			i++;
		else if (s[i] == '\n')
			break;	/* unterminated: stop at the line end */
		i++;
	}
	return i < n ? i + 1 : n;
}

/* s[i] is '/' starting a regex literal: index after it and its flags */
static size_t modscan_regex(const char *s, size_t n, size_t i)
{
	bool cls = false;
	i++;
	while (i < n && s[i] != '\n') {
		if (s[i] == '\\') {
			i += 2;
			continue;
		}
		if (cls) {
			if (s[i] == ']')
				cls = false;
		} else if (s[i] == '[') {
			cls = true;
		} else if (s[i] == '/') {
			i++;
			while (i < n && modscan_idchar((unsigned char)s[i]))
				i++;
			return i;
		}
		i++;
	}
	return i;
}

/* does the word s[a..b) let a following '/' start a regex? */
static bool modscan_kw_before_regex(const char *s, size_t a, size_t b)
{
	static const char *const kw[] = { "return", "typeof", "case", "do",
		"else", "in", "of", "new", "delete", "void", "throw",
		"instanceof", "yield", "await", NULL };
	int k;
	for (k = 0; kw[k] != NULL; k++)
		if (strlen(kw[k]) == b - a && memcmp(kw[k], s + a, b - a) == 0)
			return true;
	return false;
}

/*
 * Scan src.  dep is called for every static dependency.  When the text has
 * dynamic imports *out gets the rewritten text (malloc'd, caller frees);
 * otherwise *out is NULL.  Returns false only when out of memory.
 */
static bool ns_modscan(const char *s, size_t n, modscan_dep_cb dep, void *pw,
		char **out, size_t *outlen)
{
	static const char repl[] = "__nsimport(import.meta.url, ";
	struct modscan_buf b = { NULL, 0, 0, false };
	size_t i = 0, copied = 0;
	/* the previous significant token: 'r' regex may follow,
	 * 'v' a value (division follows), '.' a member dot */
	char prev = 'r';
	/* template literal nesting: brace depth at each ${ */
	int tstack[64], tdepth = 0, braces = 0;

	*out = NULL;
	*outlen = 0;
	while (i < n) {
		unsigned char c = (unsigned char)s[i];
		if (c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
		    (c == '/' && i + 1 < n && (s[i + 1] == '/' ||
					      s[i + 1] == '*'))) {
			i = modscan_ws(s, n, i);
			continue;
		}
		if (c == '\'' || c == '"') {
			i = modscan_str(s, n, i);
			prev = 'v';
			continue;
		}
		if (c == '`' || (c == '}' && tdepth > 0 &&
				 braces == tstack[tdepth - 1])) {
			/* template text up to the closing ` or a ${ */
			bool subst = false;
			if (c == '}')
				tdepth--;
			i++;
			while (i < n && s[i] != '`') {
				if (s[i] == '\\') {
					i += 2;
					continue;
				}
				if (s[i] == '$' && i + 1 < n && s[i + 1] == '{') {
					if (tdepth < 64)
						tstack[tdepth++] = braces;
					i += 2;
					subst = true;
					break;
				}
				i++;
			}
			/* after a ${ the next ` opens a nested template */
			if (!subst && i < n && s[i] == '`') {
				i++;
				prev = 'v';
			} else {
				prev = 'r';
			}
			continue;
		}
		if (c == '/') {
			if (prev == 'r') {
				i = modscan_regex(s, n, i);
				prev = 'v';
			} else {
				i++;
				prev = 'r';
			}
			continue;
		}
		if (modscan_idchar(c)) {
			size_t a = i, j;
			bool after_dot = (prev == '.');
			while (i < n && modscan_idchar((unsigned char)s[i]))
				i++;
			prev = modscan_kw_before_regex(s, a, i) ? 'r' : 'v';
			if (after_dot)
				continue;
			if (i - a == 6 && memcmp(s + a, "import", 6) == 0) {
				j = modscan_ws(s, n, i);
				if (j < n && s[j] == '(') {
					/* dynamic import: rewrite */
					modscan_put(&b, s + copied, a - copied);
					modscan_put(&b, repl, sizeof repl - 1);
					copied = j + 1;
					i = j + 1;
					prev = 'r';
					continue;
				}
				if (j < n && s[j] == '.')
					continue;	/* import.meta */
				/* static import: the first string literal before
				 * a ';' or another statement keyword */
				while (j < n && s[j] != ';' && s[j] != '(') {
					if (s[j] == '\'' || s[j] == '"') {
						size_t e = modscan_str(s, n, j);
						if (e - j >= 2)
							dep(pw, s + j + 1, e - j - 2);
						i = e;
						break;
					}
					j = modscan_ws(s, n, j + 1);
				}
				prev = 'r';
				continue;
			}
			if (i - a == 6 && memcmp(s + a, "export", 6) == 0) {
				j = modscan_ws(s, n, i);
				if (j < n && s[j] == '*') {
					/* export * [as x] from 'y' */
					j = modscan_ws(s, n, j + 1);
				} else if (j < n && s[j] == '{') {
					/* export { ... } [from 'y'] */
					while (j < n && s[j] != '}') {
						if (s[j] == '\'' || s[j] == '"')
							j = modscan_str(s, n, j);
						else
							j++;
					}
					j = modscan_ws(s, n, j + 1);
				} else {
					continue;
				}
				/* optional "as name" */
				if (j + 2 < n && s[j] == 'a' && s[j + 1] == 's' &&
				    !modscan_idchar((unsigned char)s[j + 2])) {
					j = modscan_ws(s, n, j + 2);
					while (j < n && modscan_idchar((unsigned char)s[j]))
						j++;
					if (j < n && (s[j] == '"' || s[j] == '\''))
						j = modscan_str(s, n, j);
					j = modscan_ws(s, n, j);
				}
				if (j + 4 < n && memcmp(s + j, "from", 4) == 0 &&
				    !modscan_idchar((unsigned char)s[j + 4])) {
					j = modscan_ws(s, n, j + 4);
					if (j < n && (s[j] == '\'' || s[j] == '"')) {
						size_t e = modscan_str(s, n, j);
						if (e - j >= 2)
							dep(pw, s + j + 1, e - j - 2);
						i = e;
					}
				}
				prev = 'r';
			}
			continue;
		}
		if (c >= '0' && c <= '9') {
			while (i < n && (modscan_idchar((unsigned char)s[i]) ||
					 s[i] == '.'))
				i++;
			prev = 'v';
			continue;
		}
		/* punctuation */
		if (c == '{')
			braces++;
		else if (c == '}')
			braces--;
		if (c == ')' || c == ']' || c == '}')
			prev = 'v';
		else if (c == '.' && !(i + 2 < n && s[i + 1] == '.' &&
				       s[i + 2] == '.'))
			prev = '.';
		else if ((c == '+' || c == '-') && i + 1 < n && s[i + 1] == c) {
			/* ++ / -- : keep what came before (x++ / y) */
			i += 2;
			continue;
		} else
			prev = 'r';
		i++;
	}
	if (copied > 0) {
		modscan_put(&b, s + copied, n - copied);
		if (b.fail) {
			free(b.p);
			return false;
		}
		*out = b.p;
		*outlen = b.len;
	}
	return true;
}

#endif
