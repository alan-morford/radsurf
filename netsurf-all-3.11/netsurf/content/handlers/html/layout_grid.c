/*
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * NetSurf is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; version 2 of the License.
 */

/**
 * \file
 * CSS grid layout.
 *
 * Grid containers are built as flex container boxes (their items are
 * normalised exactly like flex items); layout_flex() hands them here.
 *
 * Supported: grid-template-columns/rows (lengths, %, fr, auto,
 * min-content, max-content, minmax(), fit-content(), repeat() including
 * auto-fill/auto-fit, line names), grid-template-areas, grid-auto-rows/
 * columns, grid-auto-flow (row/column, dense), line based placement
 * (numbers, negative numbers, names, span), gaps, justify/align-items/
 * -self, justify/align-content, auto margins, subgrid for columns (as rows it
 * gives the item rows of its own).
 * Not supported: masonry, baseline alignment, implicit tracks
 * before the explicit grid (negative indices past the start).
 */

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <limits.h>

#include "utils/log.h"
#include "utils/utils.h"

#include "html/box.h"
#include "html/html.h"
#include "html/private.h"
#include "html/box_inspect.h"
#include "html/layout_internal.h"

#define GRID_MAX_TRACKS 1000

enum gsz { GS_PX, GS_PCT, GS_FR, GS_AUTO, GS_MIN, GS_MAX, GS_FIT };

struct gsize {
	enum gsz t;
	float v;	/* px, percentage or fr factor */
};

struct gtrack {
	struct gsize mn, mx;
	bool autofit;	/* from repeat(auto-fit): collapses if empty */
	bool collapsed;
};

struct gname {
	int line;
	char *name;
};

/* one axis of the grid */
struct gaxis {
	struct gtrack *t;	/* explicit tracks */
	int n;
	struct gname *names;
	int nnames;
	struct gtrack *autot;	/* grid-auto-rows/columns */
	int nauto;
	int gap;
	int count;		/* explicit + implicit tracks */
	int *size;		/* final track sizes */
	int *pos;		/* track offsets from the content edge */
};

struct gitem {
	bool auto_min;		/**< width and min-width are auto */
	struct box *b;
	int order, index;
	/* resolved lines, 0 based; -1 = auto */
	int s[2], e[2], span[2];
	int minc, maxc;	/* column contributions */
	int mincc;	/* min-content contribution: what a min-content track
			 * goes by, whatever the item's minimum */
	int hc;		/* row contribution (outer height) */
};

struct garea {
	char *name;
	int r0, r1, c0, c1;	/* tracks, inclusive */
};

struct gctx {
	html_content *content;
	struct box *grid;
	const css_unit_ctx *uctx;
	struct gaxis ax[2];	/* 0 = columns, 1 = rows */
	struct garea *areas;
	int nareas, area_rows, area_cols;
	struct gitem *items;
	int nitems;
	bool column_flow, dense;
	char *strs[8];		/* copies of the property strings */
	int nstrs;
};

/* the grid item being laid out, for a subgrid to take its columns from */
struct gparent {
	const struct box *b;
	const struct gaxis *cols;
	int s, e;	/* the lines it is between */
	bool rtl;
};
static const struct gparent *grid_parent;

/* ------------------------------------------------------------------ */
/* parsing */

static char *grid_dup(struct gctx *g, lwc_string *s)
{
	char *d;
	if (s == NULL || g->nstrs >= (int) (sizeof(g->strs) / sizeof(*g->strs)))
		return NULL;
	/* minified style sheets have no space beside a bracket, where it
	 * separates words all the same: "minmax(0,1fr)340px", "[a]1fr[b]" */
	d = malloc(lwc_string_length(s) * 2 + 1);
	if (d != NULL) {
		const char *t = lwc_string_data(s);
		size_t i, n = lwc_string_length(s), o = 0;
		for (i = 0; i < n; i++) {
			if (i > 0 && t[i] != ' ' && t[i - 1] != ' ' &&
			    (((t[i - 1] == ')' || t[i - 1] == ']') &&
			      t[i] != ')' && t[i] != ',') ||
			     (t[i] == '[' && t[i - 1] != '(' &&
			      t[i - 1] != ',')))
				d[o++] = ' ';
			d[o++] = t[i];
		}
		d[o] = '\0';
		g->strs[g->nstrs++] = d;
	}
	return d;
}

/* next top-level space separated word of *p (modified in place) */
static char *grid_word(char **p)
{
	char *s = *p, *e;
	int depth = 0;

	while (*s == ' ')
		s++;
	if (*s == '\0')
		return NULL;
	e = s;
	while (*e && (depth > 0 || *e != ' ')) {
		if (*e == '(' || *e == '[')
			depth++;
		else if ((*e == ')' || *e == ']') && depth > 0)
			depth--;
		e++;
	}
	if (*e)
		*e++ = '\0';
	*p = e;
	return s;
}

static css_unit grid_unit(const char *u)
{
	static const struct { const char *n; css_unit u; } m[] = {
		{ "px", CSS_UNIT_PX }, { "em", CSS_UNIT_EM },
		{ "rem", CSS_UNIT_REM }, { "ex", CSS_UNIT_EX },
		{ "ch", CSS_UNIT_CH }, { "pt", CSS_UNIT_PT },
		{ "pc", CSS_UNIT_PC }, { "in", CSS_UNIT_IN },
		{ "cm", CSS_UNIT_CM }, { "mm", CSS_UNIT_MM },
		{ "vw", CSS_UNIT_VW }, { "vh", CSS_UNIT_VH },
		{ "vmin", CSS_UNIT_VMIN }, { "vmax", CSS_UNIT_VMAX },
	};
	size_t i;
	for (i = 0; i < sizeof(m) / sizeof(*m); i++)
		if (strcasecmp(u, m[i].n) == 0)
			return m[i].u;
	return CSS_UNIT_PX;
}

static bool grid_parse_size(struct gctx *g, const char *s, struct gsize *out)
{
	char *end;
	float v;

	out->t = GS_AUTO;
	out->v = 0;
	if (strcasecmp(s, "auto") == 0)
		return true;
	if (strcasecmp(s, "min-content") == 0) {
		out->t = GS_MIN;
		return true;
	}
	if (strcasecmp(s, "max-content") == 0) {
		out->t = GS_MAX;
		return true;
	}
	v = strtof(s, &end);
	if (end == s)
		return false;	/* calc() etc: auto */
	if (*end == '\0') {
		out->t = GS_PX;	/* unitless 0 */
		out->v = v;
	} else if (strcasecmp(end, "fr") == 0) {
		out->t = GS_FR;
		out->v = v;
	} else if (*end == '%') {
		out->t = GS_PCT;
		out->v = v;
	} else {
		out->t = GS_PX;
		out->v = FIXTOFLT(css_unit_len2device_px(g->grid->style,
				g->uctx, FLTTOFIX(v), grid_unit(end)));
	}
	return true;
}

/* text inside "name(" ... ")" or NULL */
static char *grid_fn_args(char *w, const char *name)
{
	size_t l = strlen(name), wl = strlen(w);
	if (wl > l + 1 && strncasecmp(w, name, l) == 0 && w[l] == '(' &&
			w[wl - 1] == ')') {
		w[wl - 1] = '\0';
		return w + l + 1;
	}
	return NULL;
}

/* split "a, b" at the first top-level comma */
static char *grid_comma(char *s)
{
	int depth = 0;
	for (; *s; s++) {
		if (*s == '(')
			depth++;
		else if (*s == ')' && depth > 0)
			depth--;
		else if (*s == ',' && depth == 0) {
			*s = '\0';
			s++;
			while (*s == ' ')
				s++;
			return s;
		}
	}
	return NULL;
}

static void grid_trim(char *s)
{
	size_t l = strlen(s);
	while (l > 0 && s[l - 1] == ' ')
		s[--l] = '\0';
}

static bool grid_parse_track(struct gctx *g, char *w, struct gtrack *t)
{
	char *a;

	memset(t, 0, sizeof(*t));
	if ((a = grid_fn_args(w, "minmax")) != NULL) {
		char *b = grid_comma(a);
		if (b == NULL)
			return false;
		grid_trim(a);
		grid_trim(b);
		grid_parse_size(g, a, &t->mn);
		grid_parse_size(g, b, &t->mx);
		if (t->mn.t == GS_FR)
			t->mn.t = GS_AUTO;
		return true;
	}
	if ((a = grid_fn_args(w, "fit-content")) != NULL) {
		struct gsize s;
		grid_trim(a);
		grid_parse_size(g, a, &s);
		t->mn.t = GS_AUTO;
		t->mx.t = GS_FIT;
		t->mx.v = s.t == GS_PX ? s.v : 0;
		return true;
	}
	grid_parse_size(g, w, &t->mx);
	t->mn = t->mx;
	if (t->mn.t == GS_FR)
		t->mn.t = GS_AUTO;
	return true;
}

static bool grid_add_track(struct gaxis *a, int *cap, const struct gtrack *t)
{
	if (a->n >= GRID_MAX_TRACKS)
		return false;
	if (a->n >= *cap) {
		int nc = *cap * 2 + 8;
		struct gtrack *nt = realloc(a->t, nc * sizeof(*nt));
		if (nt == NULL)
			return false;
		a->t = nt;
		*cap = nc;
	}
	a->t[a->n++] = *t;
	return true;
}

static void grid_add_names(struct gaxis *a, char *w, int line)
{
	char *p, *n;

	/* w is "[a b]" */
	w[strlen(w) - 1] = '\0';
	p = w + 1;
	while ((n = grid_word(&p)) != NULL) {
		struct gname *nn = realloc(a->names,
				(a->nnames + 1) * sizeof(*nn));
		if (nn == NULL)
			return;
		a->names = nn;
		a->names[a->nnames].line = line;
		a->names[a->nnames].name = n;
		a->nnames++;
	}
}

/* the fixed size of a track for auto-fill counting, or -1 */
static int grid_fixed(const struct gsize *s, int avail)
{
	if (s->t == GS_PX)
		return (int) s->v;
	if (s->t == GS_PCT && avail >= 0)
		return (int) (s->v * avail / 100);
	return -1;
}

static int grid_track_fixed(const struct gtrack *t, int avail)
{
	int v = grid_fixed(&t->mx, avail);
	if (v < 0)
		v = grid_fixed(&t->mn, avail);
	return v;
}

/**
 * Parse a track list into a->t / a->names.
 *
 * \param avail  available size for auto-fill, or -1
 */
static void grid_parse_tracks(struct gctx *g, struct gaxis *a, char *s,
		int avail)
{
	int cap = 0;
	char *w;
	char *rep_list = NULL;
	bool rep_fit = false;
	int rep_at = -1;
	char *p = s;

	if (s == NULL || strcasecmp(s, "none") == 0 ||
			strncasecmp(s, "subgrid", 7) == 0 ||
			strcasecmp(s, "masonry") == 0)
		return;

	while ((w = grid_word(&p)) != NULL) {
		char *args;
		struct gtrack t;

		if (w[0] == '[') {
			grid_add_names(a, w, a->n);
			continue;
		}
		if ((args = grid_fn_args(w, "repeat")) != NULL) {
			char *list = grid_comma(args);
			char *q, *tw;
			int n, i;
			bool fill = false, fit = false;

			if (list == NULL)
				continue;
			grid_trim(args);
			if (strcasecmp(args, "auto-fill") == 0)
				fill = true;
			else if (strcasecmp(args, "auto-fit") == 0)
				fill = fit = true;
			n = fill ? 1 : atoi(args);
			if (n < 1)
				n = 1;
			if (fill) {
				/* expanded once all other tracks are known */
				rep_list = list;
				rep_at = a->n;
				rep_fit = fit;
				continue;
			}
			for (i = 0; i < n; i++) {
				char *copy = strdup(list);
				if (copy == NULL)
					break;
				q = copy;
				while ((tw = grid_word(&q)) != NULL) {
					if (tw[0] == '[')
						continue;	/* names: ignored */
					if (grid_parse_track(g, tw, &t))
						grid_add_track(a, &cap, &t);
				}
				free(copy);
			}
			continue;
		}
		if (grid_parse_track(g, w, &t))
			grid_add_track(a, &cap, &t);
	}

	if (rep_list != NULL) {
		/* auto-fill / auto-fit: as many repetitions as fit */
		struct gtrack rt[32];
		int nrt = 0, per = 0, other = 0, i, n, k;
		bool known = true;
		char *q = rep_list, *tw;

		while ((tw = grid_word(&q)) != NULL && nrt < 32) {
			if (tw[0] == '[')
				continue;
			if (grid_parse_track(g, tw, &rt[nrt])) {
				int f = grid_track_fixed(&rt[nrt], avail);
				if (f < 0)
					known = false;
				else
					per += f;
				rt[nrt].autofit = rep_fit;
				nrt++;
			}
		}
		if (nrt == 0)
			return;
		for (i = 0; i < a->n; i++) {
			int f = grid_track_fixed(&a->t[i], avail);
			other += (f > 0 ? f : 0) + a->gap;
		}
		n = 1;
		if (known && avail >= 0 && per + nrt * a->gap > 0) {
			n = (avail - other + a->gap) / (per + nrt * a->gap);
			if (n < 1)
				n = 1;
			if (n * nrt + a->n > GRID_MAX_TRACKS)
				n = (GRID_MAX_TRACKS - a->n) / nrt;
		}
		/* insert n * nrt tracks at rep_at */
		{
			int add = n * nrt, j;
			struct gtrack *nt = malloc((a->n + add + 1) *
					sizeof(*nt));
			if (nt == NULL)
				return;
			memcpy(nt, a->t, rep_at * sizeof(*nt));
			for (j = 0; j < n; j++)
				for (k = 0; k < nrt; k++)
					nt[rep_at + j * nrt + k] = rt[k];
			memcpy(nt + rep_at + add, a->t + rep_at,
					(a->n - rep_at) * sizeof(*nt));
			free(a->t);
			a->t = nt;
			a->n += add;
			for (j = 0; j < a->nnames; j++)
				if (a->names[j].line > rep_at)
					a->names[j].line += add;
		}
	}
}

static void grid_parse_auto(struct gctx *g, struct gaxis *a, char *s)
{
	char *p = s, *w;
	int cap = 0;
	struct gaxis tmp;

	memset(&tmp, 0, sizeof(tmp));
	if (s != NULL) {
		while ((w = grid_word(&p)) != NULL) {
			struct gtrack t;
			if (w[0] == '[')
				continue;
			if (grid_parse_track(g, w, &t))
				grid_add_track(&tmp, &cap, &t);
		}
	}
	if (tmp.n == 0) {
		struct gtrack t;
		memset(&t, 0, sizeof(t));
		t.mn.t = t.mx.t = GS_AUTO;
		grid_add_track(&tmp, &cap, &t);
	}
	a->autot = tmp.t;
	a->nauto = tmp.n;
}

static void grid_parse_areas(struct gctx *g, char *s)
{
	int row = 0;
	char *p = s;

	if (s == NULL || strcasecmp(s, "none") == 0)
		return;
	while ((p = strchr(p, '"')) != NULL) {
		char *e = strchr(p + 1, '"'), *q, *cell;
		int col = 0;

		if (e == NULL)
			break;
		*e = '\0';
		q = p + 1;
		while ((cell = grid_word(&q)) != NULL) {
			/* "a.b" style cells are rare: dots are null cells */
			if (cell[0] != '.') {
				int i;
				for (i = 0; i < g->nareas; i++)
					if (strcmp(g->areas[i].name, cell) == 0)
						break;
				if (i == g->nareas) {
					struct garea *na = realloc(g->areas,
						(g->nareas + 1) * sizeof(*na));
					if (na == NULL)
						return;
					g->areas = na;
					na[i].name = cell;
					na[i].r0 = na[i].r1 = row;
					na[i].c0 = na[i].c1 = col;
					g->nareas++;
				} else {
					struct garea *ar = &g->areas[i];
					if (row < ar->r0) ar->r0 = row;
					if (row > ar->r1) ar->r1 = row;
					if (col < ar->c0) ar->c0 = col;
					if (col > ar->c1) ar->c1 = col;
				}
			}
			col++;
		}
		if (col > g->area_cols)
			g->area_cols = col;
		row++;
		p = e + 1;
	}
	g->area_rows = row;
}

/* ------------------------------------------------------------------ */
/* placement */

/* the nth (n >= 1, or < 0 from the end) line called name, or -1 */
static int grid_named_line(struct gctx *g, int axis, const char *name,
		int n, bool is_end)
{
	struct gaxis *a = &g->ax[axis];
	int lines[64], nl = 0, i;
	size_t l = strlen(name);

	/* implicit names from areas */
	for (i = 0; i < g->nareas && nl < 64; i++) {
		struct garea *ar = &g->areas[i];
		if (strcmp(ar->name, name) == 0) {
			lines[nl++] = axis == 0 ?
					(is_end ? ar->c1 + 1 : ar->c0) :
					(is_end ? ar->r1 + 1 : ar->r0);
		} else if (l > 6 && strcmp(name + l - 6, "-start") == 0 &&
				strlen(ar->name) == l - 6 &&
				strncmp(ar->name, name, l - 6) == 0) {
			lines[nl++] = axis == 0 ? ar->c0 : ar->r0;
		} else if (l > 4 && strcmp(name + l - 4, "-end") == 0 &&
				strlen(ar->name) == l - 4 &&
				strncmp(ar->name, name, l - 4) == 0) {
			lines[nl++] = axis == 0 ? ar->c1 + 1 : ar->r1 + 1;
		}
	}
	if (nl == 0) {
		/* explicit [name-start] / [name-end] for area names */
		char buf[128];
		snprintf(buf, sizeof(buf), "%s%s", name,
				is_end ? "-end" : "-start");
		for (i = 0; i < a->nnames && nl < 64; i++)
			if (strcmp(a->names[i].name, buf) == 0)
				lines[nl++] = a->names[i].line;
	}
	if (nl == 0) {
		for (i = 0; i < a->nnames && nl < 64; i++)
			if (strcmp(a->names[i].name, name) == 0)
				lines[nl++] = a->names[i].line;
	}
	if (nl == 0)
		return -1;
	if (n > 0)
		return lines[n <= nl ? n - 1 : nl - 1];
	if (n < 0)
		return lines[-n <= nl ? nl + n : 0];
	return lines[0];
}

static bool grid_is_int(const char *s)
{
	if (*s == '-' || *s == '+')
		s++;
	if (*s == '\0')
		return false;
	for (; *s; s++)
		if (*s < '0' || *s > '9')
			return false;
	return true;
}

/**
 * Resolve one placement property: sets *line (or -1) and *span (or 0)
 */
static void grid_resolve(struct gctx *g, int axis, lwc_string *ls,
		bool is_end, int *line, int *span)
{
	char buf[256], *p = buf, *w;
	bool is_span = false;
	int num = 0;
	const char *name = NULL;
	int explicit_lines;

	*line = -1;
	*span = 0;
	if (ls == NULL || lwc_string_length(ls) >= sizeof(buf))
		return;
	memcpy(buf, lwc_string_data(ls), lwc_string_length(ls));
	buf[lwc_string_length(ls)] = '\0';

	while ((w = grid_word(&p)) != NULL) {
		if (strcasecmp(w, "span") == 0)
			is_span = true;
		else if (grid_is_int(w))
			num = atoi(w);
		else if (strcasecmp(w, "auto") != 0)
			name = w;
	}
	if (is_span) {
		*span = num > 0 ? num : 1;
		return;
	}
	if (name != NULL) {
		*line = grid_named_line(g, axis, name, num, is_end);
		return;
	}
	if (num == 0)
		return;
	explicit_lines = g->ax[axis].n + 1;
	if (axis == 0 && g->area_cols + 1 > explicit_lines)
		explicit_lines = g->area_cols + 1;
	if (axis == 1 && g->area_rows + 1 > explicit_lines)
		explicit_lines = g->area_rows + 1;
	if (num > 0)
		*line = num - 1;
	else
		*line = explicit_lines + num;
	if (*line < 0)
		*line = 0;
}

static int grid_item_cmp(const void *a, const void *b)
{
	const struct gitem *x = a, *y = b;
	if (x->order != y->order)
		return x->order < y->order ? -1 : 1;
	return x->index - y->index;
}

/* occupancy matrix [major][minor] */
struct gocc {
	unsigned char *m;
	int rows, cols;
};

static bool occ_ensure(struct gocc *o, int rows)
{
	if (rows <= o->rows)
		return true;
	if (rows > GRID_MAX_TRACKS * 4)
		return false;
	{
		int nr = rows + 16;
		unsigned char *nm = realloc(o->m, (size_t) nr * o->cols);
		if (nm == NULL)
			return false;
		memset(nm + (size_t) o->rows * o->cols, 0,
				(size_t) (nr - o->rows) * o->cols);
		o->m = nm;
		o->rows = nr;
	}
	return true;
}

static bool occ_free(struct gocc *o, int r, int rs, int c, int cs)
{
	int i, j;
	if (c < 0 || c + cs > o->cols)
		return false;
	if (!occ_ensure(o, r + rs))
		return true;	/* give up: overlap rather than loop */
	for (i = r; i < r + rs; i++)
		for (j = c; j < c + cs; j++)
			if (o->m[(size_t) i * o->cols + j])
				return false;
	return true;
}

static void occ_mark(struct gocc *o, int r, int rs, int c, int cs)
{
	int i, j;
	if (!occ_ensure(o, r + rs))
		return;
	for (i = r; i < r + rs; i++)
		for (j = c; j < c + cs && j < o->cols; j++)
			o->m[(size_t) i * o->cols + j] = 1;
}

static bool grid_place_items(struct gctx *g)
{
	int maj = g->column_flow ? 0 : 1;	/* axis index of major */
	int mnr = 1 - maj;
	int M, N = 0, i;
	struct gocc occ;
	int cur_maj = 0, cur_min = 0;
	int *lock_cursor = NULL;

	/* minor axis track count */
	M = g->ax[mnr].n;
	if (mnr == 0 && g->area_cols > M)
		M = g->area_cols;
	if (mnr == 1 && g->area_rows > M)
		M = g->area_rows;
	for (i = 0; i < g->nitems; i++) {
		struct gitem *it = &g->items[i];
		int ax;
		for (ax = 0; ax < 2; ax++) {
			if (it->s[ax] >= 0 && it->e[ax] >= 0) {
				if (it->e[ax] < it->s[ax]) {
					int t = it->s[ax];
					it->s[ax] = it->e[ax];
					it->e[ax] = t;
				}
				if (it->e[ax] == it->s[ax])
					it->e[ax] = it->s[ax] + 1;
				it->span[ax] = it->e[ax] - it->s[ax];
			} else if (it->s[ax] >= 0) {
				if (it->span[ax] < 1)
					it->span[ax] = 1;
				it->e[ax] = it->s[ax] + it->span[ax];
			} else if (it->e[ax] >= 0) {
				if (it->span[ax] < 1)
					it->span[ax] = 1;
				it->s[ax] = it->e[ax] - it->span[ax];
				if (it->s[ax] < 0) {
					it->s[ax] = 0;
					it->span[ax] = it->e[ax] > 0 ?
							it->e[ax] : 1;
					it->e[ax] = it->s[ax] + it->span[ax];
				}
			} else if (it->span[ax] < 1) {
				it->span[ax] = 1;
			}
			if (it->span[ax] > GRID_MAX_TRACKS)
				it->span[ax] = GRID_MAX_TRACKS;
		}
		if (it->s[mnr] >= 0 && it->e[mnr] > M)
			M = it->e[mnr];
		if (it->span[mnr] > M)
			M = it->span[mnr];
		if (it->s[maj] >= 0 && it->e[maj] > N)
			N = it->e[maj];
	}
	if (M < 1)
		M = 1;
	if (M > GRID_MAX_TRACKS)
		M = GRID_MAX_TRACKS;

	occ.m = NULL;
	occ.rows = 0;
	occ.cols = M;
	if (!occ_ensure(&occ, N + 1))
		return false;

	/* 1: fully definite items */
	for (i = 0; i < g->nitems; i++) {
		struct gitem *it = &g->items[i];
		if (it->s[maj] >= 0 && it->s[mnr] >= 0)
			occ_mark(&occ, it->s[maj], it->span[maj], it->s[mnr],
					it->span[mnr]);
	}

	/* 2: items locked to a major track */
	lock_cursor = calloc(N + 1, sizeof(int));
	for (i = 0; i < g->nitems; i++) {
		struct gitem *it = &g->items[i];
		int c;
		if (it->s[maj] < 0 || it->s[mnr] >= 0)
			continue;
		c = (lock_cursor != NULL && !g->dense) ?
				lock_cursor[it->s[maj]] : 0;
		while (c + it->span[mnr] <= M &&
				!occ_free(&occ, it->s[maj], it->span[maj], c,
					it->span[mnr]))
			c++;
		if (c + it->span[mnr] > M)
			c = 0;	/* no room: overlap at the start */
		it->s[mnr] = c;
		it->e[mnr] = c + it->span[mnr];
		occ_mark(&occ, it->s[maj], it->span[maj], c, it->span[mnr]);
		if (lock_cursor != NULL)
			lock_cursor[it->s[maj]] = it->e[mnr];
	}
	free(lock_cursor);

	/* 3: the rest */
	for (i = 0; i < g->nitems; i++) {
		struct gitem *it = &g->items[i];
		int guard = 0;

		if (it->s[maj] >= 0)
			continue;
		if (g->dense) {
			cur_maj = 0;
			cur_min = 0;
		}
		if (it->s[mnr] >= 0) {
			if (it->s[mnr] < cur_min && !g->dense)
				cur_maj++;
			cur_min = it->s[mnr];
			while (!occ_free(&occ, cur_maj, it->span[maj],
					cur_min, it->span[mnr]) &&
					guard++ < GRID_MAX_TRACKS * 4)
				cur_maj++;
		} else {
			for (;;) {
				if (cur_min + it->span[mnr] > M) {
					cur_maj++;
					cur_min = 0;
				}
				if (occ_free(&occ, cur_maj, it->span[maj],
						cur_min, it->span[mnr]) ||
						guard++ > GRID_MAX_TRACKS * 4)
					break;
				cur_min++;
			}
		}
		it->s[maj] = cur_maj;
		it->e[maj] = cur_maj + it->span[maj];
		it->s[mnr] = cur_min;
		it->e[mnr] = cur_min + it->span[mnr];
		occ_mark(&occ, cur_maj, it->span[maj], cur_min,
				it->span[mnr]);
		cur_min = it->e[mnr];
	}
	free(occ.m);

	/* track counts */
	for (i = 0; i < 2; i++) {
		int n = g->ax[i].n, j;
		if (i == 0 && g->area_cols > n)
			n = g->area_cols;
		if (i == 1 && g->area_rows > n)
			n = g->area_rows;
		for (j = 0; j < g->nitems; j++)
			if (g->items[j].e[i] > n)
				n = g->items[j].e[i];
		if (n > GRID_MAX_TRACKS * 4)
			n = GRID_MAX_TRACKS * 4;
		g->ax[i].count = n;
	}
	return true;
}

/* track i of an axis (explicit or implicit) */
static struct gtrack grid_track(const struct gaxis *a, int i)
{
	struct gtrack t;
	if (i < a->n)
		return a->t[i];
	if (a->nauto > 0)
		return a->autot[(i - a->n) % a->nauto];
	memset(&t, 0, sizeof(t));
	t.mn.t = t.mx.t = GS_AUTO;
	return t;
}

/* ------------------------------------------------------------------ */
/* track sizing */

static bool intrinsic(enum gsz t)
{
	return t == GS_AUTO || t == GS_MIN || t == GS_MAX;
}

/**
 * Size the tracks of one axis.
 *
 * \param avail    available size, or -1 if indefinite
 * \param use_min  size with minimum contributions only (min-content)
 * \param stretch  grow auto tracks into free space
 */
static void grid_size_axis(struct gctx *g, int axis, int avail,
		bool use_min, bool stretch)
{
	struct gaxis *a = &g->ax[axis];
	int n = a->count, i, j, gaps = 0, visible = 0;
	struct gtrack *t;
	float *base, *lim;
	bool any_flex = false;

	free(a->size);
	free(a->pos);
	a->size = calloc(n + 1, sizeof(int));
	a->pos = calloc(n + 1, sizeof(int));
	t = calloc(n + 1, sizeof(*t));
	base = calloc(n + 1, sizeof(float));
	lim = calloc(n + 1, sizeof(float));
	if (a->size == NULL || a->pos == NULL || t == NULL || base == NULL ||
			lim == NULL)
		goto done;

	for (i = 0; i < n; i++) {
		t[i] = grid_track(a, i);
		if (t[i].mn.t == GS_PCT && avail < 0)
			t[i].mn.t = GS_AUTO;
		if (t[i].mx.t == GS_PCT && avail < 0)
			t[i].mx.t = GS_AUTO;
		if (t[i].autofit) {
			bool used = false;
			for (j = 0; j < g->nitems && !used; j++)
				if (g->items[j].s[axis] <= i &&
						g->items[j].e[axis] > i)
					used = true;
			if (!used) {
				t[i].collapsed = true;
				t[i].mn.t = t[i].mx.t = GS_PX;
				t[i].mn.v = t[i].mx.v = 0;
			}
		}
		if (!t[i].collapsed)
			visible++;
		base[i] = t[i].mn.t == GS_PX ? t[i].mn.v :
				t[i].mn.t == GS_PCT ? t[i].mn.v * avail / 100 :
				0;
		lim[i] = t[i].mx.t == GS_PX ? t[i].mx.v :
				t[i].mx.t == GS_PCT ? t[i].mx.v * avail / 100 :
				-1;
		if (t[i].mx.t == GS_FR)
			any_flex = true;
		if (lim[i] >= 0 && lim[i] < base[i])
			lim[i] = base[i];
	}
	gaps = visible > 1 ? (visible - 1) * a->gap : 0;

	/* intrinsic contributions: single span first, then spanning */
	for (int pass = 0; pass < 2; pass++) {
		for (j = 0; j < g->nitems; j++) {
			struct gitem *it = &g->items[j];
			int s = it->s[axis], e = it->e[axis];
			int minc, maxc;
			bool spans_flex = false;
			float sum = 0, lsum = 0;
			int nint = 0, nlint = 0, nflex = 0;

			if (s < 0 || e > n || e <= s)
				continue;
			if ((pass == 0) != (e - s == 1))
				continue;
			if (axis == 0) {
				minc = it->minc;
				maxc = use_min ? it->minc : it->maxc;
			} else {
				minc = maxc = it->hc;
			}
			if (pass == 0) {
				struct gtrack *tt = &t[s];
				int mc = minc;
				if (tt->collapsed)
					continue;
				if (tt->mn.t == GS_AUTO && axis == 0 &&
						it->b->style != NULL &&
						css_computed_overflow_x(
							it->b->style) !=
						CSS_OVERFLOW_VISIBLE)
					mc = 0;
				if (axis == 0 && tt->mn.t == GS_MIN)
					mc = it->mincc;
				if (intrinsic(tt->mn.t))
					base[s] = max(base[s],
						tt->mn.t == GS_MAX ? maxc : mc);
				if (tt->mx.t == GS_FR) {
					/* flexible: base from the minimum */
					continue;
				}
				if (intrinsic(tt->mx.t))
					lim[s] = max(lim[s], tt->mx.t ==
						GS_MIN ? (axis == 0 ?
						it->mincc : minc) : maxc);
				else if (tt->mx.t == GS_FIT)
					lim[s] = max(lim[s],
						min(maxc, tt->mx.v));
				continue;
			}
			for (i = s; i < e; i++) {
				if (t[i].mx.t == GS_FR)
					spans_flex = true;
				sum += base[i];
				lsum += lim[i] >= 0 ? lim[i] : base[i];
				if (intrinsic(t[i].mn.t))
					nint++;
				if (intrinsic(t[i].mx.t) ||
						t[i].mx.t == GS_FIT)
					nlint++;
				if (t[i].mx.t == GS_FR)
					nflex++;
			}
			/* the automatic minimum size of an item that spans
			 * several tracks, a flexible one among them, is 0
			 * (CSS Grid 6.6): it does not widen auto minimums */
			if (axis == 0 && spans_flex && it->auto_min &&
					!use_min) {
				bool fixed_min = true;
				for (i = s; i < e; i++)
					if (t[i].mn.t == GS_MIN ||
							t[i].mn.t == GS_MAX)
						fixed_min = false;
				if (fixed_min)
					minc = 0;
			}
			sum += (e - s - 1) * a->gap;
			lsum += (e - s - 1) * a->gap;
			/* only tracks with an intrinsic minimum (auto,
			 * min-content, max-content) grow for an item; fixed
			 * tracks and minmax(0, 1fr) never do: the item
			 * overflows its area instead */
			if (minc > sum) {
				float extra = minc - sum, flex = 0;
				int cnt = 0;
				for (i = s; i < e; i++)
					if (intrinsic(t[i].mn.t) &&
					    !t[i].collapsed &&
					    (!spans_flex ||
					     t[i].mx.t == GS_FR))
					{
						cnt++;
						if (spans_flex)
							flex += t[i].mx.v;
					}
				/* (flexible ones by their factors, 12.5) */
				for (i = s; i < e && cnt > 0; i++)
					if (intrinsic(t[i].mn.t) &&
					    !t[i].collapsed &&
					    (!spans_flex ||
					     t[i].mx.t == GS_FR))
						base[i] += flex > 0 ? extra *
							t[i].mx.v / flex :
							extra / cnt;
			}
			if (!spans_flex && maxc > lsum && nlint > 0) {
				float extra = maxc - lsum;
				for (i = s; i < e; i++) {
					if (intrinsic(t[i].mx.t) ||
							t[i].mx.t == GS_FIT) {
						if (lim[i] < 0)
							lim[i] = base[i];
						lim[i] += extra / nlint;
					}
				}
			}
		}
	}

	for (i = 0; i < n; i++) {
		if (t[i].mx.t == GS_FR)
			continue;
		if (lim[i] < 0)
			lim[i] = base[i];
		if (lim[i] < base[i])
			lim[i] = base[i];
	}

	if (avail >= 0) {
		/* maximise: grow tracks towards their limits */
		float free_space = avail - gaps;
		int guard = 0;
		for (i = 0; i < n; i++)
			free_space -= base[i];
		while (free_space > 0.5f && guard++ < 64) {
			int cnt = 0;
			float share, used = 0;
			for (i = 0; i < n; i++)
				if (t[i].mx.t != GS_FR && lim[i] > base[i])
					cnt++;
			if (cnt == 0)
				break;
			share = free_space / cnt;
			for (i = 0; i < n; i++) {
				if (t[i].mx.t != GS_FR && lim[i] > base[i]) {
					float add = min(share, lim[i] - base[i]);
					base[i] += add;
					used += add;
				}
			}
			free_space -= used;
			if (used < 0.01f)
				break;
		}

		if (any_flex) {
			/* find the size of one fr */
			bool *inflex = calloc(n + 1, sizeof(bool));
			float hyp = 0;
			bool again = true;
			int guard2 = 0;
			if (inflex != NULL) {
				while (again && guard2++ < 64) {
					float left = avail - gaps, fr = 0;
					again = false;
					for (i = 0; i < n; i++) {
						if (t[i].mx.t != GS_FR ||
								inflex[i])
							left -= base[i];
						else
							fr += t[i].mx.v;
					}
					if (fr < 1)
						fr = fr > 0 ? 1 : 0;
					hyp = fr > 0 ? max(left, 0) / fr : 0;
					for (i = 0; i < n; i++) {
						if (t[i].mx.t == GS_FR &&
							!inflex[i] &&
							hyp * t[i].mx.v <
								base[i]) {
							inflex[i] = true;
							again = true;
						}
					}
				}
				for (i = 0; i < n; i++)
					if (t[i].mx.t == GS_FR && !inflex[i])
						base[i] = hyp * t[i].mx.v;
				free(inflex);
			}
		} else if (stretch) {
			/* stretch auto tracks into the free space */
			float fs = avail - gaps;
			int cnt = 0;
			for (i = 0; i < n; i++) {
				fs -= base[i];
				if (t[i].mx.t == GS_AUTO && !t[i].collapsed)
					cnt++;
			}
			if (fs > 0 && cnt > 0)
				for (i = 0; i < n; i++)
					if (t[i].mx.t == GS_AUTO &&
							!t[i].collapsed)
						base[i] += fs / cnt;
		}
	} else if (use_min && axis == 0) {
		/* min-content size: a flexible track is as small as its
		 * minimum, so minmax(0, 1fr) is nothing, and a fixed limit
		 * is not reached for */
		for (i = 0; i < n; i++)
			if (t[i].mx.t != GS_FR && t[i].mx.t != GS_PX &&
			    t[i].mx.t != GS_PCT)
				base[i] = lim[i];
	} else {
		/* indefinite: tracks take their limits; one fr is the
		 * largest base/fr of the flexible tracks */
		float fr = 0;
		for (i = 0; i < n; i++) {
			if (t[i].mx.t == GS_FR) {
				if (t[i].mx.v > 0) {
					float f = t[i].mx.v >= 1 ?
						base[i] / t[i].mx.v : base[i];
					if (f > fr)
						fr = f;
				}
			} else {
				base[i] = lim[i];
			}
		}
		/* items that cross flexible tracks: the fr at which those
		 * tracks, with the others crossed and the gaps, hold their
		 * max-content (CSS Grid 12.7) */
		for (j = 0; j < g->nitems; j++) {
			struct gitem *it = &g->items[j];
			int s = it->s[axis], e = it->e[axis], nvis = 0;
			float left, flex = 0;

			if (s < 0 || e > n || e <= s)
				continue;
			left = axis == 0 ? (use_min ? it->minc : it->maxc) :
					it->hc;
			for (i = s; i < e; i++) {
				if (!t[i].collapsed)
					nvis++;
				if (t[i].mx.t == GS_FR)
					flex += t[i].mx.v;
				else
					left -= base[i];
			}
			if (flex <= 0)
				continue;
			if (nvis > 1)
				left -= (nvis - 1) * a->gap;
			if (left / max(flex, 1) > fr)
				fr = left / max(flex, 1);
		}
		for (i = 0; i < n; i++)
			if (t[i].mx.t == GS_FR)
				base[i] = max(base[i], fr * t[i].mx.v);
	}

	{
		int p = 0;
		bool first = true;
		for (i = 0; i < n; i++) {
			a->size[i] = (int) (base[i] + 0.5f);
			if (!t[i].collapsed) {
				if (!first)
					p += a->gap;
				first = false;
			}
			a->pos[i] = p;
			p += a->size[i];
		}
		a->pos[n] = p;
	}

done:
	free(t);
	free(base);
	free(lim);
}

/* total size of the tracks of an axis, gaps included */
static int grid_total(const struct gaxis *a)
{
	if (a->pos == NULL)
		return 0;
	return a->pos[a->count];
}

/* the area an item spans on an axis */
static void grid_area(const struct gaxis *a, const struct gitem *it,
		int axis, int *start, int *size)
{
	int s = it->s[axis], e = it->e[axis];
	if (a->pos == NULL || s < 0 || e > a->count || e <= s) {
		*start = 0;
		*size = 0;
		return;
	}
	*start = a->pos[s];
	*size = a->pos[e - 1] + a->size[e - 1] - a->pos[s];
}

/* shift tracks for justify-content / align-content */
static void grid_distribute(struct gaxis *a, int avail, int mode)
{
	int free_space, i, lead = 0, between = 0, n = a->count;

	if (avail < 0 || a->pos == NULL || n == 0)
		return;
	free_space = avail - grid_total(a);
	if (free_space <= 0)
		return;
	switch (mode) {
	case 1:	/* end */
		lead = free_space;
		break;
	case 2:	/* center */
		lead = free_space / 2;
		break;
	case 3:	/* space-between */
		if (n > 1)
			between = free_space / (n - 1);
		break;
	case 4:	/* space-around */
		between = free_space / n;
		lead = between / 2;
		break;
	case 5:	/* space-evenly */
		between = free_space / (n + 1);
		lead = between;
		break;
	default:
		return;
	}
	for (i = 0; i <= n; i++)
		a->pos[i] += lead + between * (i < n ? i : n - 1);
}

/* ------------------------------------------------------------------ */
/* context */

static void grid_ctx_free(struct gctx *g)
{
	int i;
	for (i = 0; i < 2; i++) {
		free(g->ax[i].t);
		free(g->ax[i].names);
		free(g->ax[i].autot);
		free(g->ax[i].size);
		free(g->ax[i].pos);
	}
	free(g->areas);
	free(g->items);
	for (i = 0; i < g->nstrs; i++)
		free(g->strs[i]);
}

static int grid_gap(struct gctx *g, bool row, int pct_base)
{
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type = row ?
			css_computed_row_gap(g->grid->style, &len, &unit) :
			css_computed_column_gap(g->grid->style, &len, &unit);

	if (type != CSS_COLUMN_GAP_SET)
		return 0;
	if (unit == CSS_UNIT_PCT)
		return pct_base > 0 ? FPCT_OF_INT_TOINT(len, pct_base) : 0;
	return FIXTOINT(css_unit_len2device_px(g->grid->style, g->uctx,
			len, unit));
}

/**
 * The columns of a subgrid: those of its parent it spans, less its own
 * padding, border and margin at the ends (CSS Grid 2, 9).
 *
 * \return false if it has no parent to take them from
 */
static bool grid_sub_columns(struct gctx *g)
{
	const struct gparent *p = grid_parent;
	const struct box *b = g->grid;
	struct gaxis *a = &g->ax[0];
	css_fixed len = 0;
	css_unit unit = CSS_UNIT_PX;
	int i, n, half;

	if (p == NULL || p->b != b || p->s < 0 || p->e > p->cols->count ||
			p->e <= p->s)
		return false;
	n = p->e - p->s;
	a->t = calloc(n, sizeof(*a->t));
	if (a->t == NULL)
		return false;
	a->n = n;
	if (css_computed_column_gap(b->style, &len, &unit) !=
			CSS_COLUMN_GAP_SET)
		a->gap = p->cols->gap;
	/* another gap is taken from, or given to, the tracks beside it */
	half = (a->gap - p->cols->gap) / 2;
	for (i = 0; i < n; i++) {
		/* (from the right in rtl: its start is on that side) */
		int k = p->s + i;
		int x = p->cols->size[k];
		if (i > 0)
			x -= half;
		else
			x -= lh__non_auto_margin(b, p->rtl ? RIGHT : LEFT) +
				b->border[p->rtl ? RIGHT : LEFT].width +
				b->padding[p->rtl ? RIGHT : LEFT];
		if (i < n - 1)
			x -= a->gap - p->cols->gap - half;
		else
			x -= lh__non_auto_margin(b, p->rtl ? LEFT : RIGHT) +
				b->border[p->rtl ? LEFT : RIGHT].width +
				b->padding[p->rtl ? LEFT : RIGHT];
		a->t[i].mn.t = a->t[i].mx.t = GS_PX;
		a->t[i].mn.v = a->t[i].mx.v = x > 0 ? x : 0;
	}
	return true;
}

/**
 * Parse the container's grid and place its items.
 *
 * \param width   content width, or -1 if not known (intrinsic sizing)
 * \param height  content height, or -1 if not known
 */
static bool grid_ctx_init(struct gctx *g, struct box *grid,
		html_content *content, int width, int height)
{
	const css_computed_style *st = grid->style;
	lwc_string *s;
	struct box *b;
	int n = 0, i;
	char *flow;

	memset(g, 0, sizeof(*g));
	g->content = content;
	g->grid = grid;
	g->uctx = &content->unit_len_ctx;

	g->ax[0].gap = grid_gap(g, false, width);
	g->ax[1].gap = grid_gap(g, true, height);

	css_computed_grid_template_areas(st, &s);
	grid_parse_areas(g, grid_dup(g, s));
	css_computed_grid_template_columns(st, &s);
	if (s == NULL || strncasecmp(lwc_string_data(s), "subgrid", 7) != 0 ||
			width < 0 || !grid_sub_columns(g))
		grid_parse_tracks(g, &g->ax[0], grid_dup(g, s), width);
	css_computed_grid_template_rows(st, &s);
	grid_parse_tracks(g, &g->ax[1], grid_dup(g, s), height);
	css_computed_grid_auto_columns(st, &s);
	grid_parse_auto(g, &g->ax[0], grid_dup(g, s));
	css_computed_grid_auto_rows(st, &s);
	grid_parse_auto(g, &g->ax[1], grid_dup(g, s));
	css_computed_grid_auto_flow(st, &s);
	flow = grid_dup(g, s);
	if (flow != NULL) {
		g->column_flow = strcasestr(flow, "column") != NULL;
		g->dense = strcasestr(flow, "dense") != NULL;
	}

	for (b = grid->children; b != NULL; b = b->next)
		n++;
	g->items = calloc(n + 1, sizeof(*g->items));
	if (g->items == NULL)
		return false;

	for (b = grid->children, i = 0; b != NULL; b = b->next, i++) {
		struct gitem *it;
		int32_t order = 0;
		lwc_string *cs, *ce, *rs, *re;

		if (b->style == NULL || lh__box_is_absolute(b))
			continue;
		it = &g->items[g->nitems++];
		it->b = b;
		it->index = i;
		css_computed_order(b->style, &order);
		it->order = order;
		css_computed_grid_column_start(b->style, &cs);
		css_computed_grid_column_end(b->style, &ce);
		css_computed_grid_row_start(b->style, &rs);
		css_computed_grid_row_end(b->style, &re);
		{
			int sp1, sp2;
			grid_resolve(g, 0, cs, false, &it->s[0], &sp1);
			grid_resolve(g, 0, ce, true, &it->e[0], &sp2);
			it->span[0] = max(sp1, sp2);
			grid_resolve(g, 1, rs, false, &it->s[1], &sp1);
			grid_resolve(g, 1, re, true, &it->e[1], &sp2);
			it->span[1] = max(sp1, sp2);
		}
		it->minc = b->min_width;
		it->maxc = b->max_width;
		{
			css_fixed l = 0;
			css_unit u = CSS_UNIT_PX;
			it->auto_min = css_computed_width(b->style, &l, &u) ==
					CSS_WIDTH_AUTO &&
				css_computed_min_width_is_auto(b->style);
		}
		layout_grid_item_contribution(b, content, &it->minc, &it->maxc);
		it->mincc = it->minc;
		/* minimum contribution: an explicit min-width (min-width: 0)
		 * or a scroll container has no automatic minimum, so the
		 * item never forces auto-minimum tracks wider than that */
		{
			css_fixed len = 0;
			css_unit unit = CSS_UNIT_PX;
			if (css_computed_width(b->style, &len, &unit) ==
					CSS_WIDTH_AUTO &&
			    css_computed_min_width_keyword(b->style) <= 0 &&
			    (!css_computed_min_width_is_auto(b->style) ||
			     box_overflow_x(b) !=
					CSS_OVERFLOW_VISIBLE)) {
				int mw = 0;
				if (!css_computed_min_width_is_auto(b->style) &&
				    css_computed_min_width(b->style, &len,
						&unit) == CSS_MIN_WIDTH_SET &&
				    unit != CSS_UNIT_PCT)
					mw = FIXTOINT(css_unit_len2device_px(
						b->style, &content->unit_len_ctx,
						len, unit));
				if (mw < it->minc)
					it->minc = mw;
			}
		}
		if (it->minc > it->maxc)
			it->maxc = it->minc;
	}
	qsort(g->items, g->nitems, sizeof(*g->items), grid_item_cmp);

	return grid_place_items(g);
}

/* exported interface documented in layout_internal.h */
bool layout_box_is_grid(const struct box *b)
{
	uint8_t d;
	if (b->style == NULL ||
			(b->type != BOX_FLEX && b->type != BOX_INLINE_FLEX))
		return false;
	d = css_computed_display(b->style, false);
	return d == CSS_DISPLAY_GRID || d == CSS_DISPLAY_INLINE_GRID;
}

/* exported interface documented in layout_internal.h */
void layout_grid_minmax(struct box *grid, html_content *content,
		int *min_w, int *max_w)
{
	struct gctx g;

	if (!grid_ctx_init(&g, grid, content, -1, -1)) {
		grid_ctx_free(&g);
		return;
	}
	grid_size_axis(&g, 0, -1, true, false);
	*min_w = grid_total(&g.ax[0]);
	grid_size_axis(&g, 0, -1, false, false);
	*max_w = grid_total(&g.ax[0]);
	if (*max_w < *min_w)
		*max_w = *min_w;
	grid_ctx_free(&g);
}

/* "start" 0, "end" 1, "center" 2, stretch/normal 3 */
static int grid_justify_kw(lwc_string *s)
{
	const char *p;
	if (s == NULL)
		return -1;
	p = lwc_string_data(s);
	if (strcasestr(p, "center"))
		return 2;
	if (strcasestr(p, "end") || strcasestr(p, "right"))
		return 1;
	if (strcasestr(p, "start") || strcasestr(p, "left") ||
			strcasestr(p, "baseline"))
		return 0;
	if (strcasestr(p, "auto"))
		return -1;
	return 3;
}

/* exported interface documented in layout_internal.h */
void layout_grid_static_position(const struct box *grid,
		const struct box *b, int *fx, int *fy)
{
	lwc_string *k;
	int js;

	css_computed_justify_self(b->style, &k);
	js = grid_justify_kw(k);
	if (js < 0) {
		css_computed_justify_items(grid->style, &k);
		js = grid_justify_kw(k);
	}
	*fx = js == 1 ? 2 : js == 2 ? 1 : 0;
	switch (lh__box_align_self(grid, b)) {
	case CSS_ALIGN_SELF_CENTER:
		*fy = 1;
		break;
	case CSS_ALIGN_SELF_FLEX_END:
		*fy = 2;
		break;
	default:
		*fy = 0;
		break;
	}
}

static int grid_content_mode(uint8_t v, bool justify)
{
	if (justify) {
		switch (v) {
		case CSS_JUSTIFY_CONTENT_END:
		case CSS_JUSTIFY_CONTENT_SAFE_END:
		case CSS_JUSTIFY_CONTENT_RIGHT:
		case CSS_JUSTIFY_CONTENT_FLEX_END: return 1;
		case CSS_JUSTIFY_CONTENT_SAFE_CENTER:
		case CSS_JUSTIFY_CONTENT_CENTER: return 2;
		case CSS_JUSTIFY_CONTENT_SPACE_BETWEEN: return 3;
		case CSS_JUSTIFY_CONTENT_SPACE_AROUND: return 4;
		case CSS_JUSTIFY_CONTENT_SPACE_EVENLY: return 5;
		default: return 0;
		}
	}
	switch (v) {
	case CSS_ALIGN_CONTENT_SAFE_END:
	case CSS_ALIGN_CONTENT_FLEX_END: return 1;
	case CSS_ALIGN_CONTENT_SAFE_CENTER:
	case CSS_ALIGN_CONTENT_CENTER: return 2;
	case CSS_ALIGN_CONTENT_SPACE_BETWEEN: return 3;
	case CSS_ALIGN_CONTENT_SPACE_AROUND: return 4;
	case CSS_ALIGN_CONTENT_SPACE_EVENLY: return 5;
	case CSS_ALIGN_CONTENT_STRETCH: return 6;
	default: return 0;
	}
}

static bool grid_layout_item(struct box *b, int avail, html_content *content)
{
	bool ok;
	int width = b->width;
	bool measure = b->height == AUTO &&
			(b->type == BOX_BLOCK || b->type == BOX_FLEX);

	if (measure && layout_measured_height(b))
		return true;
	b->flags &= ~UNPLACED;
	switch (b->type) {
	case BOX_BLOCK:
		ok = layout_block_context(b, -1, content);
		break;
	case BOX_TABLE:
		b->float_container = b->parent;
		ok = layout_table(b, avail, content);
		b->float_container = NULL;
		break;
	case BOX_FLEX:
		b->float_container = b->parent;
		ok = layout_flex(b, avail, content);
		b->float_container = NULL;
		break;
	default:
		ok = true;
		break;
	}
	if (ok && measure)
		layout_remember_height(b, width);
	return ok;
}

/* exported interface documented in layout_internal.h */
bool layout_grid(struct box *grid, int available_width,
		html_content *content, int max_height, int min_height,
		bool grow)
{
	struct gctx g;
	int width = grid->width, height = grid->height, i;
	int jmode, amode;
	lwc_string *jitems;
	bool ok = true;
	const struct gparent *const outer_parent = grid_parent;
	const bool rtl = css_computed_direction(grid->style) ==
			CSS_DIRECTION_RTL;

	if (width == AUTO || width < 0)
		width = available_width;

	if (!grid_ctx_init(&g, grid, content, width,
			height == AUTO ? -1 : height)) {
		grid_ctx_free(&g);
		return false;
	}

	jmode = grid_content_mode(css_computed_justify_content(grid->style),
			true);
	amode = grid_content_mode(css_computed_align_content(grid->style),
			false);

	/* columns */
	grid_size_axis(&g, 0, width, false, jmode == 0);
	grid_distribute(&g.ax[0], width, jmode);

	css_computed_justify_items(grid->style, &jitems);

	/* lay the items out in their column areas */
	for (i = 0; i < g.nitems; i++) {
		struct gitem *it = &g.items[i];
		struct box *b = it->b;
		int x0, aw, w, max_w, min_w, max_h, min_h, js;
		lwc_string *jself;

		grid_area(&g.ax[0], it, 0, &x0, &aw);

		b->flags &= ~DEFINITE_H;
		b->float_container = grid;
		layout_find_dimensions(g.uctx, aw, -1, b, b->style,
				&b->width, &b->height, &max_w, &min_w,
				&max_h, &min_h, b->margin, b->padding,
				b->border);
		b->float_container = NULL;

		css_computed_justify_self(b->style, &jself);
		js = grid_justify_kw(jself);
		if (js < 0)
			js = grid_justify_kw(jitems);
		if (js < 0)
			js = 3;
		if (b->margin[LEFT] == AUTO || b->margin[RIGHT] == AUTO)
			js = b->margin[LEFT] == AUTO ?
				(b->margin[RIGHT] == AUTO ? 2 : 1) : 0;

		w = b->width;
		if (w == AUTO && layout_box_is_replaced(b)) {
			/* an image keeps its size (CSS Grid 6.2) */
			int h = b->height;
			layout_get_object_dimensions(b,
					aw - lh__delta_outer_width(b),
					&w, &h, min_w, max_w, min_h, max_h);
			if (js == 3)
				js = 0;
		} else if (w == AUTO) {
			if (js == 3)
				w = aw - lh__delta_outer_width(b);
			else
				w = min(b->max_width, aw) -
						lh__delta_outer_width(b);
			if (max_w >= 0 && w > max_w)
				w = max_w;
			if (min_w > 0 && w < min_w)
				w = min_w;
			if (w < 0)
				w = 0;
		} else {
			/* "width: 0; min-width: 100%" */
			if (max_w >= 0 && w > max_w)
				w = max_w;
			if (min_w > 0 && w < min_w)
				w = min_w;
		}
		b->width = w;

		/* horizontal position */
		{
			int outer = w + lh__delta_outer_width(b);
			int off = 0;
			if (js == 1)
				off = aw - outer;
			else if (js == 2)
				off = (aw - outer) / 2;
			if (off < 0 && js != 3)
				off = 0;
			off += x0;
			/* columns run from the right in rtl */
			if (css_computed_direction(grid->style) ==
					CSS_DIRECTION_RTL)
				off = grid->width - off - outer;
			b->x = grid->padding[LEFT] + off +
					lh__non_auto_margin(b, LEFT) +
					b->border[LEFT].width;
		}

		{
			const struct gparent me = { b, &g.ax[0], it->s[0],
						it->e[0], rtl };
			grid_parent = &me;
			ok = grid_layout_item(b, aw, content);
			grid_parent = outer_parent;
		}
		if (!ok)
			break;
		it->hc = b->height + lh__delta_outer_height(b);
	}

	/* rows */
	if (ok) {
		int h = height == AUTO ? -1 : height;
		grid_size_axis(&g, 1, h, false, h >= 0 && amode == 6);
		if (h < 0 && min_height > grid_total(&g.ax[1])) {
			/* min-height is taller than the rows: they are sized
			 * again in that height (CSS Grid 12.1) */
			h = min_height;
			grid_size_axis(&g, 1, h, false, amode == 6);
		}
		if (h >= 0)
			grid_distribute(&g.ax[1], h, amode == 6 ? 0 : amode);
	}

	/* vertical alignment */
	for (i = 0; ok && i < g.nitems; i++) {
		struct gitem *it = &g.items[i];
		struct box *b = it->b;
		int y0, ah, off = 0, outer;
		css_fixed hv = 0;
		css_unit hu = CSS_UNIT_PX;
		uint8_t htype = css_computed_height(b->style, &hv, &hu);
		enum css_align_self_e as = lh__box_align_self(grid, b);
		const struct gparent me = { b, &g.ax[0], it->s[0], it->e[0],
					rtl };

		grid_area(&g.ax[1], it, 1, &y0, &ah);

		if (htype == CSS_HEIGHT_SET && hu == CSS_UNIT_PCT) {
			int nh = lh__pct(g.uctx, b->style, hv, ah, true);
			if (css_computed_box_sizing(b->style) ==
					CSS_BOX_SIZING_BORDER_BOX)
				nh -= b->padding[TOP] + b->padding[BOTTOM] +
					b->border[TOP].width +
					b->border[BOTTOM].width;
			if (layout_box_is_replaced(b)) {
				css_fixed wv = 0;
				css_unit wu = CSS_UNIT_PX;
				b->height = nh > 0 ? nh : 0;
				if (css_computed_width(b->style, &wv, &wu) !=
						CSS_WIDTH_SET) {
					b->width = AUTO;
					layout_get_object_dimensions(b, 0,
						&b->width, &b->height,
						-1, -1, -1, -1);
				}
			} else if (nh > b->height)
				b->height = nh;
		} else if (as == CSS_ALIGN_SELF_STRETCH &&
				htype == CSS_HEIGHT_AUTO &&
				!layout_box_is_replaced(b) &&
				b->margin[TOP] != AUTO &&
				b->margin[BOTTOM] != AUTO) {
			int nh = ah - lh__delta_outer_height(b);
			if (nh > b->height && b->type == BOX_FLEX) {
				/* its own items are placed in that height */
				b->flags &= ~UNPLACED;
				grid_parent = &me;
				ok = layout_flex_at_height(b, b->width, nh,
						content);
				grid_parent = outer_parent;
				if (!ok)
					break;
			} else if (nh > b->height)
				b->height = nh;
		}
		if (b->flags & UNPLACED) {
			/* only its height was set: now its contents */
			int h = b->height;
			b->height = AUTO;
			b->measured_layout = layout_serial - 1;
			grid_parent = &me;
			ok = grid_layout_item(b, b->width, content);
			grid_parent = outer_parent;
			b->height = h;
			if (!ok)
				break;
		}
		if (b->gadget != NULL)
			layout_text_control_fit(b, content);
		outer = b->height + lh__delta_outer_height(b);
		if (b->margin[TOP] == AUTO && b->margin[BOTTOM] == AUTO)
			off = (ah - outer) / 2;
		else if (b->margin[TOP] == AUTO)
			off = ah - outer;
		else if (as == CSS_ALIGN_SELF_FLEX_END)
			off = ah - outer;
		else if (as == CSS_ALIGN_SELF_CENTER)
			off = (ah - outer) / 2;
		if (off < 0)
			off = 0;
		b->y = grid->padding[TOP] + y0 + off +
				lh__non_auto_margin(b, TOP) +
				b->border[TOP].width;
	}

	/* absolutely positioned children: static position at the start */
	{
		struct box *b;
		for (b = grid->children; b != NULL; b = b->next) {
			if (b->style != NULL && lh__box_is_absolute(b)) {
				b->x = grid->padding[LEFT];
				b->y = grid->padding[TOP];
			}
		}
	}

	/* (grow: a height from aspect-ratio, content may need more) */
	if (ok && (grid->height == AUTO ||
			(grow && grid_total(&g.ax[1]) > grid->height))) {
		int h = grid_total(&g.ax[1]);
		if (max_height >= 0 && h > max_height)
			h = max_height;
		if (min_height > 0 && h < min_height)
			h = min_height;
		grid->height = h;
	}

	grid_ctx_free(&g);
	return ok;
}
