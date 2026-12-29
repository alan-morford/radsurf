/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 *
 * CSS grid properties.  Their values (track lists, area strings, line
 * placements) are kept as normalised declaration text; the layout engine
 * parses it.  Shorthands are split into their longhands here.
 */

#include <assert.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

/* growable text buffer */
struct gbuf {
	char *s;
	size_t len, cap;
};

static bool gb_add(struct gbuf *b, const char *s, size_t n)
{
	if (b->len + n + 1 > b->cap) {
		size_t cap = (b->len + n + 1) * 2 + 32;
		char *ns = realloc(b->s, cap);
		if (ns == NULL)
			return false;
		b->s = ns;
		b->cap = cap;
	}
	memcpy(b->s + b->len, s, n);
	b->len += n;
	b->s[b->len] = '\0';
	return true;
}

static bool gb_lwc(struct gbuf *b, lwc_string *s)
{
	return gb_add(b, lwc_string_data(s), lwc_string_length(s));
}

/**
 * Collect the text of tokens up to the end of the declaration, a '!' or
 * (if \a slash) a top-level '/'.  Whitespace runs become one space; the
 * result is trimmed.  \a b->s may be NULL for empty text.
 */
static css_error grid_collect(const parserutils_vector *vector, int32_t *ctx,
		bool slash, struct gbuf *b)
{
	const css_token *t;
	int depth = 0;
	bool space = false, word = false, was;

	b->s = NULL;
	b->len = b->cap = 0;

	while ((t = parserutils_vector_peek(vector, *ctx)) != NULL) {
		bool ok = true;

		if (t->type == CSS_TOKEN_CHAR && depth == 0 &&
				(tokenIsChar(t, '!') ||
				 (slash && tokenIsChar(t, '/'))))
			break;
		parserutils_vector_iterate(vector, ctx);

		if (t->type == CSS_TOKEN_S || t->type == CSS_TOKEN_COMMENT) {
			space = true;
			continue;
		}
		/* two words may touch where var() was: var(--a)1fr */
		was = word;
		word = t->type == CSS_TOKEN_IDENT ||
				t->type == CSS_TOKEN_NUMBER ||
				t->type == CSS_TOKEN_DIMENSION ||
				t->type == CSS_TOKEN_PERCENTAGE ||
				t->type == CSS_TOKEN_FUNCTION;
		if ((space || (was && word)) && b->len > 0)
			ok = gb_add(b, " ", 1);
		if (t->type == CSS_TOKEN_FUNCTION)
			word = false;
		space = false;

		switch (t->type) {
		case CSS_TOKEN_IDENT:
		case CSS_TOKEN_NUMBER:
		case CSS_TOKEN_DIMENSION:
		case CSS_TOKEN_UNICODE_RANGE:
			ok = ok && gb_lwc(b, t->idata);
			break;
		case CSS_TOKEN_CHAR:
			if (tokenIsChar(t, '('))
				depth++;
			else if (tokenIsChar(t, ')') && depth > 0)
				depth--;
			ok = ok && gb_lwc(b, t->idata);
			break;
		case CSS_TOKEN_PERCENTAGE:
			ok = ok && gb_lwc(b, t->idata) && gb_add(b, "%", 1);
			break;
		case CSS_TOKEN_FUNCTION:
			depth++;
			ok = ok && gb_lwc(b, t->idata) && gb_add(b, "(", 1);
			break;
		case CSS_TOKEN_STRING:
			ok = ok && gb_add(b, "\"", 1) && gb_lwc(b, t->idata) &&
					gb_add(b, "\"", 1);
			break;
		case CSS_TOKEN_HASH:
			ok = ok && gb_add(b, "#", 1) && gb_lwc(b, t->idata);
			break;
		default:
			break;
		}
		if (!ok) {
			free(b->s);
			b->s = NULL;
			return CSS_NOMEM;
		}
	}
	return CSS_OK;
}

/* append "prop: text" to the style */
static css_error grid_store(css_language *c, css_style *result,
		opcode_t prop, const char *text, size_t len)
{
	lwc_string *s;
	uint32_t sn;
	css_error error;

	if (text == NULL || len == 0)
		return CSS_INVALID;
	if (lwc_intern_string(text, len, &s) != lwc_error_ok)
		return CSS_NOMEM;
	error = css__stylesheet_string_add(c->sheet, s, &sn);
	if (error != CSS_OK)
		return error;
	error = css__stylesheet_style_appendOPV(result, prop, 0, GRID_RAW_SET);
	if (error != CSS_OK)
		return error;
	return css__stylesheet_style_append(result, sn);
}

static css_error grid_store_str(css_language *c, css_style *result,
		opcode_t prop, const char *text)
{
	return grid_store(c, result, prop, text, strlen(text));
}

/* inherit/initial/unset/revert for a list of properties */
static bool grid_flag(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_style *result, const opcode_t *props,
		int n, css_error *error)
{
	const css_token *t = parserutils_vector_peek(vector, *ctx);
	enum flag_value fv;
	int i;

	if (t == NULL) {
		*error = CSS_INVALID;
		return true;
	}
	fv = get_css_flag_value(c, t);
	if (fv == FLAG_VALUE__NONE)
		return false;
	*error = CSS_OK;
	for (i = 0; i < n && *error == CSS_OK; i++)
		*error = css_stylesheet_style_flag_value(result, fv, props[i]);
	if (*error == CSS_OK)
		parserutils_vector_iterate(vector, ctx);
	return true;
}

/* a longhand: the whole value as text */
static css_error grid_longhand(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, opcode_t prop)
{
	int32_t orig = *ctx;
	struct gbuf b;
	css_error error;

	if (grid_flag(c, vector, ctx, result, &prop, 1, &error))
		return error;
	error = grid_collect(vector, ctx, false, &b);
	if (error == CSS_OK)
		error = grid_store(c, result, prop, b.s, b.len);
	free(b.s);
	if (error != CSS_OK)
		*ctx = orig;
	return error;
}

#define GRID_LONGHAND(name, prop)					\
css_error css__parse_##name(css_language *c,				\
		const parserutils_vector *vector, int32_t *ctx,		\
		css_style *result)					\
{									\
	return grid_longhand(c, vector, ctx, result, prop);		\
}

GRID_LONGHAND(grid_template_columns, CSS_PROP_GRID_TEMPLATE_COLUMNS)
GRID_LONGHAND(grid_template_rows, CSS_PROP_GRID_TEMPLATE_ROWS)
GRID_LONGHAND(grid_template_areas, CSS_PROP_GRID_TEMPLATE_AREAS)
GRID_LONGHAND(grid_auto_columns, CSS_PROP_GRID_AUTO_COLUMNS)
GRID_LONGHAND(grid_auto_rows, CSS_PROP_GRID_AUTO_ROWS)
GRID_LONGHAND(grid_auto_flow, CSS_PROP_GRID_AUTO_FLOW)
GRID_LONGHAND(grid_column_start, CSS_PROP_GRID_COLUMN_START)
GRID_LONGHAND(grid_column_end, CSS_PROP_GRID_COLUMN_END)
GRID_LONGHAND(grid_row_start, CSS_PROP_GRID_ROW_START)
GRID_LONGHAND(grid_row_end, CSS_PROP_GRID_ROW_END)
GRID_LONGHAND(container_name, CSS_PROP_CONTAINER_NAME)
GRID_LONGHAND(justify_items, CSS_PROP_JUSTIFY_ITEMS)
GRID_LONGHAND(justify_self, CSS_PROP_JUSTIFY_SELF)

/* split the value at top-level slashes into up to \a max parts */
static css_error grid_split(const parserutils_vector *vector, int32_t *ctx,
		struct gbuf *parts, int max, int *n)
{
	css_error error;
	const css_token *t;

	*n = 0;
	for (;;) {
		error = grid_collect(vector, ctx, true, &parts[*n]);
		if (error != CSS_OK)
			return error;
		(*n)++;
		t = parserutils_vector_peek(vector, *ctx);
		if (t == NULL || !tokenIsChar(t, '/'))
			return CSS_OK;
		if (*n == max)
			return CSS_INVALID;
		parserutils_vector_iterate(vector, ctx);
	}
}

static void grid_free_parts(struct gbuf *parts, int n)
{
	int i;
	for (i = 0; i < n; i++)
		free(parts[i].s);
}

/* a <custom-ident> line name (not auto, span or a number) */
static bool grid_is_ident(const char *s)
{
	const char *p;

	if (s == NULL || *s == '\0' || strcasecmp(s, "auto") == 0)
		return false;
	for (p = s; *p; p++) {
		if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
				*p == '-' || *p == '_' ||
				(p != s && *p >= '0' && *p <= '9') ||
				(unsigned char) *p >= 0x80))
			return false;
	}
	return true;
}

/* grid-row / grid-column: <start> [ / <end> ] */
static css_error grid_line_pair(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, opcode_t ps, opcode_t pe)
{
	int32_t orig = *ctx;
	opcode_t props[2] = { ps, pe };
	struct gbuf parts[2];
	int n = 0;
	css_error error;

	if (grid_flag(c, vector, ctx, result, props, 2, &error))
		return error;
	error = grid_split(vector, ctx, parts, 2, &n);
	if (error == CSS_OK)
		error = grid_store(c, result, ps, parts[0].s, parts[0].len);
	if (error == CSS_OK) {
		if (n > 1)
			error = grid_store(c, result, pe, parts[1].s,
					parts[1].len);
		else
			error = grid_store_str(c, result, pe,
					grid_is_ident(parts[0].s) ?
					parts[0].s : "auto");
	}
	grid_free_parts(parts, n);
	if (error != CSS_OK)
		*ctx = orig;
	return error;
}

css_error css__parse_grid_column(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return grid_line_pair(c, vector, ctx, result,
			CSS_PROP_GRID_COLUMN_START, CSS_PROP_GRID_COLUMN_END);
}

css_error css__parse_grid_row(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return grid_line_pair(c, vector, ctx, result,
			CSS_PROP_GRID_ROW_START, CSS_PROP_GRID_ROW_END);
}

/* grid-area: row-start / column-start / row-end / column-end */
css_error css__parse_grid_area(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	static const opcode_t props[4] = { CSS_PROP_GRID_ROW_START,
			CSS_PROP_GRID_COLUMN_START, CSS_PROP_GRID_ROW_END,
			CSS_PROP_GRID_COLUMN_END };
	int32_t orig = *ctx;
	struct gbuf parts[4];
	const char *v[4];
	int n = 0, i;
	css_error error;

	if (grid_flag(c, vector, ctx, result, props, 4, &error))
		return error;
	error = grid_split(vector, ctx, parts, 4, &n);
	if (error == CSS_OK && (parts[0].s == NULL))
		error = CSS_INVALID;
	if (error == CSS_OK) {
		for (i = 0; i < 4; i++) {
			if (i < n && parts[i].s != NULL) {
				v[i] = parts[i].s;
			} else {
				/* missing: copy the matching start's ident */
				const char *from = (i == 1) ? v[0] :
						(i == 2) ? v[0] : v[1];
				v[i] = grid_is_ident(from) ? from : "auto";
			}
		}
		for (i = 0; i < 4 && error == CSS_OK; i++)
			error = grid_store_str(c, result, props[i], v[i]);
	}
	grid_free_parts(parts, n);
	if (error != CSS_OK)
		*ctx = orig;
	return error;
}

/* contains the word w (case-insensitive, whole word) */
static bool grid_has_word(const char *s, const char *w)
{
	size_t wl = strlen(w);
	const char *p = s;

	while (s != NULL && (p = strcasestr(p, w)) != NULL) {
		bool start = (p == s || p[-1] == ' ');
		bool end = (p[wl] == '\0' || p[wl] == ' ');
		if (start && end)
			return true;
		p += wl;
	}
	return false;
}

/* s without the words auto-flow and dense, or "auto" if nothing is left */
static char *grid_strip_flow(const char *s, bool *dense)
{
	char *out = malloc(strlen(s) + 6), *o = out;
	const char *p = s;

	if (out == NULL)
		return NULL;
	*dense = false;
	while (*p) {
		const char *e = strchr(p, ' ');
		size_t l = e ? (size_t) (e - p) : strlen(p);
		if (l == 9 && strncasecmp(p, "auto-flow", 9) == 0) {
		} else if (l == 5 && strncasecmp(p, "dense", 5) == 0) {
			*dense = true;
		} else {
			if (o != out)
				*o++ = ' ';
			memcpy(o, p, l);
			o += l;
		}
		p += l;
		while (*p == ' ')
			p++;
	}
	*o = '\0';
	if (o == out)
		strcpy(out, "auto");
	return out;
}

/* grid-template: none | rows / columns | [ "area" size? ]+ [ / columns ] */
static css_error grid_template(css_language *c, css_style *result,
		const char *rows_part, const char *cols_part)
{
	css_error error;
	struct gbuf areas = { NULL, 0, 0 }, rows = { NULL, 0, 0 };
	const char *p;
	bool pending = false, ok = true;

	if (cols_part == NULL && rows_part != NULL &&
			strcasecmp(rows_part, "none") == 0) {
		error = grid_store_str(c, result,
				CSS_PROP_GRID_TEMPLATE_ROWS, "none");
		if (error == CSS_OK)
			error = grid_store_str(c, result,
				CSS_PROP_GRID_TEMPLATE_COLUMNS, "none");
		if (error == CSS_OK)
			error = grid_store_str(c, result,
				CSS_PROP_GRID_TEMPLATE_AREAS, "none");
		return error;
	}
	if (rows_part == NULL || cols_part == NULL) {
		if (rows_part == NULL || strchr(rows_part, '"') == NULL)
			return CSS_INVALID;
	}

	if (strchr(rows_part, '"') == NULL) {
		error = grid_store_str(c, result, CSS_PROP_GRID_TEMPLATE_ROWS,
				rows_part);
		if (error == CSS_OK)
			error = grid_store_str(c, result,
					CSS_PROP_GRID_TEMPLATE_AREAS, "none");
	} else {
		/* strings are the areas; the size after each is its row */
		p = rows_part;
		while (*p && ok) {
			if (*p == ' ') {
				p++;
			} else if (*p == '"') {
				const char *e = strchr(p + 1, '"');
				if (e == NULL)
					e = p + strlen(p) - 1;
				if (pending)
					ok = gb_add(&rows, " auto", 5);
				ok = ok && (areas.len == 0 ||
						gb_add(&areas, " ", 1)) &&
						gb_add(&areas, p, e - p + 1);
				pending = true;
				p = e + 1;
			} else {
				const char *e = p;
				int depth = 0;
				while (*e && (depth > 0 || *e != ' ')) {
					if (*e == '(' || *e == '[')
						depth++;
					else if ((*e == ')' || *e == ']') &&
							depth > 0)
						depth--;
					e++;
				}
				if (*p != '[')
					pending = false;
				ok = (rows.len == 0 || gb_add(&rows, " ", 1)) &&
						gb_add(&rows, p, e - p);
				p = e;
			}
		}
		if (ok && pending)
			ok = gb_add(&rows, rows.len ? " auto" : "auto",
					rows.len ? 5 : 4);
		if (!ok) {
			free(areas.s);
			free(rows.s);
			return CSS_NOMEM;
		}
		error = grid_store(c, result, CSS_PROP_GRID_TEMPLATE_ROWS,
				rows.s, rows.len);
		if (error == CSS_OK)
			error = grid_store(c, result,
					CSS_PROP_GRID_TEMPLATE_AREAS,
					areas.s, areas.len);
		free(areas.s);
		free(rows.s);
	}
	if (error == CSS_OK)
		error = grid_store_str(c, result,
				CSS_PROP_GRID_TEMPLATE_COLUMNS,
				cols_part != NULL ? cols_part : "none");
	return error;
}

css_error css__parse_grid_template(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	static const opcode_t props[3] = { CSS_PROP_GRID_TEMPLATE_ROWS,
			CSS_PROP_GRID_TEMPLATE_COLUMNS,
			CSS_PROP_GRID_TEMPLATE_AREAS };
	int32_t orig = *ctx;
	struct gbuf parts[2];
	int n = 0;
	css_error error;

	if (grid_flag(c, vector, ctx, result, props, 3, &error))
		return error;
	error = grid_split(vector, ctx, parts, 2, &n);
	if (error == CSS_OK)
		error = grid_template(c, result, parts[0].s,
				n > 1 ? parts[1].s : NULL);
	grid_free_parts(parts, n);
	if (error != CSS_OK)
		*ctx = orig;
	return error;
}

/* grid: <grid-template> | rows / auto-flow [dense] cols? |
 *       auto-flow [dense] rows? / cols */
css_error css__parse_grid_shorthand(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	static const opcode_t props[6] = { CSS_PROP_GRID_TEMPLATE_ROWS,
			CSS_PROP_GRID_TEMPLATE_COLUMNS,
			CSS_PROP_GRID_TEMPLATE_AREAS,
			CSS_PROP_GRID_AUTO_ROWS, CSS_PROP_GRID_AUTO_COLUMNS,
			CSS_PROP_GRID_AUTO_FLOW };
	int32_t orig = *ctx;
	struct gbuf parts[2];
	int n = 0;
	css_error error;
	char *sizes = NULL;
	bool dense = false;

	if (grid_flag(c, vector, ctx, result, props, 6, &error))
		return error;
	error = grid_split(vector, ctx, parts, 2, &n);
	if (error != CSS_OK)
		goto out;
	if (n == 2 && grid_has_word(parts[1].s, "auto-flow")) {
		sizes = grid_strip_flow(parts[1].s, &dense);
		error = sizes == NULL ? CSS_NOMEM : grid_store_str(c, result,
				CSS_PROP_GRID_TEMPLATE_ROWS, parts[0].s);
		if (error == CSS_OK)
			error = grid_store_str(c, result,
					CSS_PROP_GRID_TEMPLATE_COLUMNS, "none");
		if (error == CSS_OK)
			error = grid_store_str(c, result,
					CSS_PROP_GRID_AUTO_COLUMNS, sizes);
		if (error == CSS_OK)
			error = grid_store_str(c, result,
					CSS_PROP_GRID_AUTO_ROWS, "auto");
		if (error == CSS_OK)
			error = grid_store_str(c, result,
					CSS_PROP_GRID_AUTO_FLOW,
					dense ? "column dense" : "column");
	} else if (n == 2 && grid_has_word(parts[0].s, "auto-flow")) {
		sizes = grid_strip_flow(parts[0].s, &dense);
		error = sizes == NULL ? CSS_NOMEM : grid_store_str(c, result,
				CSS_PROP_GRID_TEMPLATE_COLUMNS, parts[1].s);
		if (error == CSS_OK)
			error = grid_store_str(c, result,
					CSS_PROP_GRID_TEMPLATE_ROWS, "none");
		if (error == CSS_OK)
			error = grid_store_str(c, result,
					CSS_PROP_GRID_AUTO_ROWS, sizes);
		if (error == CSS_OK)
			error = grid_store_str(c, result,
					CSS_PROP_GRID_AUTO_COLUMNS, "auto");
		if (error == CSS_OK)
			error = grid_store_str(c, result,
					CSS_PROP_GRID_AUTO_FLOW,
					dense ? "row dense" : "row");
	} else {
		error = grid_template(c, result, parts[0].s,
				n > 1 ? parts[1].s : NULL);
		if (error == CSS_OK)
			error = grid_store_str(c, result,
					CSS_PROP_GRID_AUTO_ROWS, "auto");
		if (error == CSS_OK)
			error = grid_store_str(c, result,
					CSS_PROP_GRID_AUTO_COLUMNS, "auto");
		if (error == CSS_OK)
			error = grid_store_str(c, result,
					CSS_PROP_GRID_AUTO_FLOW, "row");
	}
	if (error == CSS_OK && n == 2 && dense && sizes == NULL)
		error = CSS_INVALID;
	if (error == CSS_OK && (parts[0].s == NULL))
		error = CSS_INVALID;
out:
	free(sizes);
	grid_free_parts(parts, n);
	if (error != CSS_OK)
		*ctx = orig;
	return error;
}

/* run an existing single-keyword parser on one token */
static void grid_one(css_language *c, const css_token *t,
		css_error (*fn)(css_language *, const parserutils_vector *,
				int32_t *, css_style *),
		css_style *result)
{
	parserutils_vector *one = NULL;
	int32_t octx = 0;

	if (t == NULL || t->type != CSS_TOKEN_IDENT)
		return;
	if (parserutils_vector_create(sizeof(css_token), 2, &one) !=
			PARSERUTILS_OK)
		return;
	if (parserutils_vector_append(one, (void *) t) == PARSERUTILS_OK)
		(void) fn(c, one, &octx, result);
	parserutils_vector_destroy(one);
}

/* place-items / place-self / place-content: <align> [<justify>] */
static css_error grid_place(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result, opcode_t aprop, opcode_t jprop,
		css_error (*afn)(css_language *, const parserutils_vector *,
				int32_t *, css_style *),
		css_error (*jfn)(css_language *, const parserutils_vector *,
				int32_t *, css_style *))
{
	opcode_t props[2] = { aprop, jprop };
	const css_token *t, *first = NULL, *second = NULL;
	css_error error;
	int count = 0;

	if (grid_flag(c, vector, ctx, result, props, 2, &error))
		return error;
	while ((t = parserutils_vector_peek(vector, *ctx)) != NULL &&
			!tokenIsChar(t, '!')) {
		parserutils_vector_iterate(vector, ctx);
		if (t->type == CSS_TOKEN_S)
			continue;
		if (t->type != CSS_TOKEN_IDENT)
			return CSS_INVALID;
		if (count == 0)
			first = t;
		else
			second = t;
		count++;
	}
	if (first == NULL || count > 2)
		return CSS_INVALID;
	grid_one(c, first, afn, result);
	if (jfn != NULL)
		grid_one(c, second != NULL ? second : first, jfn, result);
	else
		return grid_store(c, result, jprop,
				lwc_string_data((second ? second : first)->idata),
				lwc_string_length((second ? second : first)->idata));
	return CSS_OK;
}

css_error css__parse_place_items(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return grid_place(c, vector, ctx, result, CSS_PROP_ALIGN_ITEMS,
			CSS_PROP_JUSTIFY_ITEMS, css__parse_align_items, NULL);
}

css_error css__parse_place_self(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return grid_place(c, vector, ctx, result, CSS_PROP_ALIGN_SELF,
			CSS_PROP_JUSTIFY_SELF, css__parse_align_self, NULL);
}

css_error css__parse_place_content(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	return grid_place(c, vector, ctx, result, CSS_PROP_ALIGN_CONTENT,
			CSS_PROP_JUSTIFY_CONTENT, css__parse_align_content,
			css__parse_justify_content);
}

/* container: <name> [ / <type> ] */
css_error css__parse_container(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	static const opcode_t props[2] = { CSS_PROP_CONTAINER_NAME,
			CSS_PROP_CONTAINER_TYPE };
	int32_t orig = *ctx;
	struct gbuf parts[2];
	uint16_t type = CONTAINER_TYPE_NORMAL;
	int n = 0;
	css_error error;

	if (grid_flag(c, vector, ctx, result, props, 2, &error))
		return error;
	error = grid_split(vector, ctx, parts, 2, &n);
	if (error == CSS_OK && n > 1) {
		const char *t = parts[1].s != NULL ? parts[1].s : "";
		if (strcasecmp(t, "inline-size") == 0)
			type = CONTAINER_TYPE_INLINE_SIZE;
		else if (strcasecmp(t, "size") == 0)
			type = CONTAINER_TYPE_SIZE;
		else if (strcasecmp(t, "normal") != 0)
			error = CSS_INVALID;
	}
	if (error == CSS_OK)
		error = grid_store(c, result, CSS_PROP_CONTAINER_NAME,
				parts[0].s, parts[0].len);
	if (error == CSS_OK)
		error = css__stylesheet_style_appendOPV(result,
				CSS_PROP_CONTAINER_TYPE, 0, type);
	grid_free_parts(parts, n);
	if (error != CSS_OK)
		*ctx = orig;
	return error;
}

/* line-clamp, -webkit-line-clamp: none | <integer> */
css_error css__parse_line_clamp(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	static const opcode_t props[1] = { CSS_PROP_LINE_CLAMP };
	int32_t orig = *ctx;
	const css_token *token;
	uint16_t lines = CSS_LINE_CLAMP_NONE;
	bool match;
	css_error error;

	if (grid_flag(c, vector, ctx, result, props, 1, &error))
		return error;
	token = parserutils_vector_iterate(vector, ctx);
	if (token != NULL && token->type == CSS_TOKEN_NUMBER) {
		size_t used = 0;
		css_fixed n = css__number_from_lwc_string(token->idata,
				true, &used);
		if (used != lwc_string_length(token->idata) ||
				n < INTTOFIX(1)) {
			*ctx = orig;
			return CSS_INVALID;
		}
		if (n <= INTTOFIX(CSS_LINE_CLAMP_MAX))
			lines = FIXTOINT(n);
	} else if (token == NULL || token->type != CSS_TOKEN_IDENT ||
			lwc_string_caseless_isequal(token->idata,
				c->strings[NONE], &match) != lwc_error_ok ||
			!match) {
		*ctx = orig;
		return CSS_INVALID;
	}
	error = css__stylesheet_style_appendOPV(result, CSS_PROP_LINE_CLAMP,
			0, lines);
	if (error != CSS_OK)
		*ctx = orig;
	return error;
}

/* pointer-events: auto | none | visiblePainted | visibleFill |
 * visibleStroke | visible | painted | fill | stroke | all | bounding-box */
css_error css__parse_pointer_events(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	static const opcode_t props[1] = { CSS_PROP_POINTER_EVENTS };
	static const char *const autos[] = { "auto", "visiblepainted",
		"visiblefill", "visiblestroke", "visible", "painted", "fill",
		"stroke", "all", "bounding-box" };
	int32_t orig = *ctx;
	const css_token *token;
	uint16_t value = CSS_POINTER_EVENTS_INHERIT;
	size_t i;
	css_error error;

	if (grid_flag(c, vector, ctx, result, props, 1, &error))
		return error;
	token = parserutils_vector_iterate(vector, ctx);
	if (token != NULL && token->type == CSS_TOKEN_IDENT) {
		const char *s = lwc_string_data(token->idata);
		size_t len = lwc_string_length(token->idata);
		if (len == 4 && strncasecmp(s, "none", 4) == 0)
			value = CSS_POINTER_EVENTS_NONE;
		for (i = 0; i < sizeof(autos) / sizeof(autos[0]); i++)
			if (len == strlen(autos[i]) &&
			    strncasecmp(s, autos[i], len) == 0)
				value = CSS_POINTER_EVENTS_AUTO;
	}
	if (value == CSS_POINTER_EVENTS_INHERIT) {
		*ctx = orig;
		return CSS_INVALID;
	}
	error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_POINTER_EVENTS, 0, value);
	if (error != CSS_OK)
		*ctx = orig;
	return error;
}

/* scrollbar-width: auto | thin | none */
css_error css__parse_scrollbar_width(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	static const opcode_t props[1] = { CSS_PROP_SCROLLBAR_WIDTH };
	int32_t orig = *ctx;
	const css_token *token;
	uint16_t value = CSS_SCROLLBAR_WIDTH_INHERIT;
	css_error error;

	if (grid_flag(c, vector, ctx, result, props, 1, &error))
		return error;
	token = parserutils_vector_iterate(vector, ctx);
	if (token != NULL && token->type == CSS_TOKEN_IDENT &&
	    lwc_string_length(token->idata) == 4) {
		const char *s = lwc_string_data(token->idata);
		if (strncasecmp(s, "none", 4) == 0)
			value = CSS_SCROLLBAR_WIDTH_NONE;
		else if (strncasecmp(s, "auto", 4) == 0 ||
			 strncasecmp(s, "thin", 4) == 0)
			value = CSS_SCROLLBAR_WIDTH_AUTO;
	}
	if (value == CSS_SCROLLBAR_WIDTH_INHERIT) {
		*ctx = orig;
		return CSS_INVALID;
	}
	error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_SCROLLBAR_WIDTH, 0, value);
	if (error != CSS_OK)
		*ctx = orig;
	return error;
}

/* color-scheme: normal | [ light | dark | <ident> ]+ && only? */
css_error css__parse_color_scheme(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_style *result)
{
	static const opcode_t props[1] = { CSS_PROP_COLOR_SCHEME };
	int32_t orig = *ctx;
	const css_token *token;
	bool light = false, dark = false, any = false;
	css_error error;

	if (grid_flag(c, vector, ctx, result, props, 1, &error))
		return error;
	while ((token = parserutils_vector_peek(vector, *ctx)) != NULL &&
	       (token->type == CSS_TOKEN_IDENT || token->type == CSS_TOKEN_S)) {
		if (token->type == CSS_TOKEN_IDENT) {
			const char *s = lwc_string_data(token->idata);
			size_t l = lwc_string_length(token->idata);
			any = true;
			if (l == 5 && strncasecmp(s, "light", 5) == 0)
				light = true;
			else if (l == 4 && strncasecmp(s, "dark", 4) == 0)
				dark = true;
		}
		parserutils_vector_iterate(vector, ctx);
	}
	if (!any) {
		*ctx = orig;
		return CSS_INVALID;
	}
	error = css__stylesheet_style_appendOPV(result,
			CSS_PROP_COLOR_SCHEME, 0, !dark ?
			CSS_COLOR_SCHEME_LIGHT : light ?
			CSS_COLOR_SCHEME_LIGHT_DARK : CSS_COLOR_SCHEME_DARK);
	if (error != CSS_OK)
		*ctx = orig;
	return error;
}
