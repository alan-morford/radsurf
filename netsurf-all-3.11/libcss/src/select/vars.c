/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 *
 * Custom properties and var(), resolved at cascade time.
 *
 * The parser keeps a declaration that uses var() as tokens (a "varblob")
 * behind an X_VARDECL opcode, together with the longhand properties it
 * sets, and a custom property definition (--name: value) behind an
 * X_CUSTOM opcode.  When cascading, an X_VARDECL competes for its
 * longhands like any declaration and, where it wins, is recorded as
 * pending; X_CUSTOM definitions are collected.  Once the node's rules
 * are cascaded, css__vars_apply() builds the node's custom property map
 * (its definitions on top of the parent's map), substitutes var()s in
 * the pending declarations, parses the result (cached per declaration)
 * and applies it.  A declaration whose var()s cannot be substituted is
 * invalid at computed-value time: its properties become 'unset'.
 *
 * Maps are immutable, reference counted and interned, so the computed
 * styles that carry them (css_computed_style.i.vars) still compare and
 * share as before.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "stylesheet.h"
#include "select/computed.h"
#include "select/select.h"
#include "select/dispatch.h"
#include "select/vars.h"
#include "select/properties/properties.h"
#include "select/properties/helpers.h"
#include "utils/utils.h"

#define VAR_DEPTH 16
#define VAR_MAX_TOKENS 8192

typedef struct css_var_ent {
	lwc_string *name;
	css_vtok *toks;
	int32_t ntoks;			/* < 0: invalid (shadows the parent) */
} css_var_ent;

struct css_var_map {
	uint32_t refcnt;
	uint32_t hash;
	struct css_var_map *parent;
	struct css_var_map *hnext;
	uint32_t n;
	css_var_ent e[];
};

#define VMAP_HASH 4096
static struct css_var_map *vmap_table[VMAP_HASH];

struct css_var_map *css__var_map_ref(struct css_var_map *m)
{
	if (m != NULL)
		m->refcnt++;
	return m;
}

void css__var_map_unref(struct css_var_map *m)
{
	while (m != NULL && --m->refcnt == 0) {
		struct css_var_map **pp = &vmap_table[m->hash % VMAP_HASH];
		struct css_var_map *parent = m->parent;
		uint32_t i;
		int32_t t;

		while (*pp != NULL && *pp != m)
			pp = &(*pp)->hnext;
		if (*pp == m)
			*pp = m->hnext;
		for (i = 0; i < m->n; i++) {
			lwc_string_unref(m->e[i].name);
			for (t = 0; t < m->e[i].ntoks; t++)
				if (m->e[i].toks[t].idata != NULL)
					lwc_string_unref(m->e[i].toks[t].idata);
			free(m->e[i].toks);
		}
		free(m);
		m = parent;	/* drop the reference we held */
	}
}

static const css_var_ent *vmap_find(const struct css_var_map *m,
		const lwc_string *name)
{
	for (; m != NULL; m = m->parent) {
		uint32_t lo = 0, hi = m->n;
		while (lo < hi) {
			uint32_t mid = (lo + hi) / 2;
			if (m->e[mid].name == name)
				return &m->e[mid];
			if ((uintptr_t) m->e[mid].name < (uintptr_t) name)
				lo = mid + 1;
			else
				hi = mid;
		}
	}
	return NULL;
}

/* lookup in one map level only */
static const css_var_ent *vmap_find_one(const struct css_var_map *m,
		const lwc_string *name)
{
	uint32_t lo = 0, hi = m->n;
	while (lo < hi) {
		uint32_t mid = (lo + hi) / 2;
		if (m->e[mid].name == name)
			return &m->e[mid];
		if ((uintptr_t) m->e[mid].name < (uintptr_t) name)
			lo = mid + 1;
		else
			hi = mid;
	}
	return NULL;
}

static inline uint32_t tok_hash(uint32_t h, const css_vtok *t)
{
	h = (h ^ (uint32_t) t->type) * 16777619u;
	h = (h ^ (uint32_t) (uintptr_t) t->idata) * 16777619u;
	return h;
}

/******************************************************************************
 * token helpers                                                              *
 ******************************************************************************/

static bool tok_is_char(const css_vtok *t, char c)
{
	return t->type == CSS_TOKEN_CHAR && t->idata != NULL &&
			lwc_string_length(t->idata) == 1 &&
			lwc_string_data(t->idata)[0] == c;
}

static bool tok_is_ident(const css_vtok *t, const char *s)
{
	size_t l = strlen(s);
	return t->type == CSS_TOKEN_IDENT && t->idata != NULL &&
			lwc_string_length(t->idata) == l &&
			strncasecmp(lwc_string_data(t->idata), s, l) == 0;
}

static bool tok_is_var(const css_vtok *t)
{
	return t->type == CSS_TOKEN_FUNCTION && t->idata != NULL &&
			lwc_string_length(t->idata) == 3 &&
			strncasecmp(lwc_string_data(t->idata), "var", 3) == 0;
}

static bool tok_is_custom(const css_vtok *t)
{
	return t != NULL && t->type == CSS_TOKEN_IDENT && t->idata != NULL &&
			lwc_string_length(t->idata) > 2 &&
			lwc_string_data(t->idata)[0] == '-' &&
			lwc_string_data(t->idata)[1] == '-';
}

/* index of the ')' closing the function opened just before i, or -1 */
static int32_t tok_close(const css_vtok *t, int32_t i, int32_t n)
{
	int depth = 1;
	for (; i < n; i++) {
		if (t[i].type == CSS_TOKEN_FUNCTION || tok_is_char(&t[i], '('))
			depth++;
		else if (tok_is_char(&t[i], ')') && --depth == 0)
			return i;
	}
	return -1;
}

/******************************************************************************
 * substitution                                                               *
 ******************************************************************************/

/* a custom property being defined on the node */
typedef struct vdef {
	lwc_string *name;
	const css_varblob *blob;
	uint8_t rank;
	uint8_t st;		/* VD_* */
	css_vtok *val;		/* resolved tokens (st == VD_OK) */
	int32_t nval;
} vdef;

enum { VD_TODO, VD_BUSY, VD_OK, VD_INVALID, VD_INHERIT };

typedef struct vctx {
	const struct css_var_map *base;
	vdef *d;
	uint32_t nd;
	int32_t budget;
	uint32_t *ht;		/* name -> index + 1 into d, open addressed */
	uint32_t hmask;
	const struct css_var_map *own;	/* base's level with the node's
					 * own definitions, if any */
} vctx;

static inline uint32_t vdef_slot(const vctx *x, const lwc_string *name)
{
	uint32_t h = (uint32_t) ((uintptr_t) name >> 3) * 2654435761u;
	return (h >> 7) & x->hmask;
}

/* index of name's definition on the node, or -1 */
static int32_t vdef_find(const vctx *x, const lwc_string *name)
{
	uint32_t s = vdef_slot(x, name);
	while (x->ht[s] != 0) {
		if (x->d[x->ht[s] - 1].name == name)
			return (int32_t) x->ht[s] - 1;
		s = (s + 1) & x->hmask;
	}
	return -1;
}

static void vdef_insert(vctx *x, const lwc_string *name, uint32_t i)
{
	uint32_t s = vdef_slot(x, name);
	while (x->ht[s] != 0)
		s = (s + 1) & x->hmask;
	x->ht[s] = i + 1;
}

/* growable token list */
typedef struct tbuf {
	css_vtok *t;
	int32_t n, cap;
} tbuf;

static bool tbuf_push(tbuf *b, const css_vtok *t)
{
	if (b->n == b->cap) {
		int32_t cap = b->cap ? b->cap * 2 : 16;
		css_vtok *nt = realloc(b->t, cap * sizeof(css_vtok));
		if (nt == NULL)
			return false;
		b->t = nt;
		b->cap = cap;
	}
	b->t[b->n++] = *t;
	return true;
}

static bool subst(vctx *x, const css_vtok *t, int32_t n, tbuf *out,
		int depth);

/* @property: every sheet's registrations, by name */
#define REGPROP_HASH 128
static struct css_regprop *regprops[REGPROP_HASH];

static inline unsigned regprop_slot(const lwc_string *name)
{
	return ((uint32_t) ((uintptr_t) name >> 3) * 2654435761u >> 9) %
			REGPROP_HASH;
}

struct css_regprop *css__regprop_add(css_stylesheet *sheet, lwc_string *name)
{
	unsigned s = regprop_slot(name);
	struct css_regprop *r = calloc(1, sizeof(*r));
	if (r == NULL)
		return NULL;
	r->name = lwc_string_ref(name);
	r->snext = sheet->regprops;
	sheet->regprops = r;
	r->hnext = regprops[s];
	regprops[s] = r;
	return r;
}

void css__regprops_free(css_stylesheet *sheet)
{
	struct css_regprop *r, *n, **pp;
	int32_t i;
	for (r = sheet->regprops; r != NULL; r = n) {
		n = r->snext;
		pp = &regprops[regprop_slot(r->name)];
		while (*pp != NULL && *pp != r)
			pp = &(*pp)->hnext;
		if (*pp == r)
			*pp = r->hnext;
		for (i = 0; i < r->ntoks; i++)
			if (r->toks[i].idata != NULL)
				lwc_string_unref(r->toks[i].idata);
		free(r->toks);
		lwc_string_unref(r->name);
		free(r);
	}
	sheet->regprops = NULL;
}

const struct css_regprop *css__regprop_find(const lwc_string *name)
{
	const struct css_regprop *r = regprops[regprop_slot(name)];
	while (r != NULL && r->name != name)
		r = r->hnext;
	return r;
}

/* the value of custom property name: tokens (no var() left), or false if
 * it is not defined or invalid */
static bool lookup(vctx *x, const lwc_string *name, const css_vtok **toks,
		int32_t *ntoks, int depth)
{
	int32_t i;
	const css_var_ent *e;
	const struct css_regprop *reg;

	if (x->nd > 0 && (i = vdef_find(x, name)) >= 0) {
		vdef *d = &x->d[i];
		if (d->st == VD_TODO) {
			tbuf out = { NULL, 0, 0 };

			d->st = VD_BUSY;
			if (subst(x, d->blob->toks, d->blob->ntoks, &out,
					depth + 1)) {
				d->val = out.t;
				d->nval = out.n;
				d->st = VD_OK;
			} else {
				free(out.t);
				d->st = VD_INVALID;
			}
		}
		switch (d->st) {
		case VD_OK:
			*toks = d->val;
			*ntoks = d->nval;
			return true;
		case VD_INHERIT:
			goto base;
		default:	/* invalid, or a reference cycle */
			reg = css__regprop_find(name);
			goto initial;
		}
	}
	reg = css__regprop_find(name);
	if (reg != NULL && !reg->inherits) {
		e = x->own != NULL ? vmap_find_one(x->own, name) : NULL;
		if (e == NULL || e->ntoks < 0)
			goto initial;
		*toks = e->toks;
		*ntoks = e->ntoks;
		return true;
	}
base:
	e = vmap_find(x->base, name);
	if (e == NULL || e->ntoks < 0) {
		reg = css__regprop_find(name);
		goto initial;
	}
	*toks = e->toks;
	*ntoks = e->ntoks;
	return true;
initial:
	if (reg == NULL || reg->toks == NULL)
		return false;
	*toks = reg->toks;
	*ntoks = reg->ntoks;
	return true;
}

static bool append(vctx *x, tbuf *out, const css_vtok *t)
{
	if (--x->budget < 0)
		return false;
	return tbuf_push(out, t);
}

/* copy t[0..n) to out, replacing var()s; false if one has no value */
static bool subst(vctx *x, const css_vtok *t, int32_t n, tbuf *out,
		int depth)
{
	int32_t i;

	if (depth > VAR_DEPTH)
		return false;
	for (i = 0; i < n; i++) {
		int32_t j, close, fb = -1, k;
		const css_vtok *name, *vt;
		int32_t nv;

		if (!tok_is_var(&t[i])) {
			if (!append(x, out, &t[i]))
				return false;
			continue;
		}
		close = tok_close(t, i + 1, n);
		if (close < 0)
			return false;
		j = i + 1;
		while (j < close && t[j].type == CSS_TOKEN_S)
			j++;
		name = j < close ? &t[j] : NULL;
		if (!tok_is_custom(name))
			return false;
		for (j++; j < close; j++) {
			if (tok_is_char(&t[j], ',')) {
				fb = j + 1;
				break;
			}
		}
		if (lookup(x, name->idata, &vt, &nv, depth)) {
			for (k = 0; k < nv; k++)
				if (!append(x, out, &vt[k]))
					return false;
		} else {
			if (fb < 0)
				return false;
			while (fb < close && t[fb].type == CSS_TOKEN_S)
				fb++;
			if (!subst(x, t + fb, close - fb, out, depth + 1))
				return false;
		}
		i = close;
	}
	return true;
}

/******************************************************************************
 * maps                                                                       *
 ******************************************************************************/

static int ent_cmp(const void *a, const void *b)
{
	uintptr_t x = (uintptr_t) ((const css_var_ent *) a)->name;
	uintptr_t y = (uintptr_t) ((const css_var_ent *) b)->name;
	return x < y ? -1 : x > y;
}

/* the interned map of base plus the node's definitions; a new reference */
static struct css_var_map *make_map(vctx *x)
{
	struct css_var_map *m, *l;
	uint32_t i, n = 0, h;
	int32_t t;

	for (i = 0; i < x->nd; i++) {
		const css_vtok *vt;
		int32_t nv;
		const css_var_ent *pe;
		const struct css_regprop *reg = NULL;
		vdef *d = &x->d[i];
		/* resolve everything (lookup fills in d[i]) */
		(void) lookup(x, d->name, &vt, &nv, 0);
		/* a value the parent already gives needs no entry (universal
		 * rules redefine the same values on every element) */
		pe = vmap_find(x->base, d->name);
		if (d->st == VD_OK && pe != NULL && pe->ntoks == d->nval) {
			int32_t k;
			for (k = 0; k < d->nval; k++)
				if (pe->toks[k].type != d->val[k].type ||
				    pe->toks[k].idata != d->val[k].idata)
					break;
			if (k == d->nval)
				reg = css__regprop_find(d->name);
			if (k == d->nval && (reg == NULL || reg->inherits))
				d->st = VD_INHERIT;
		} else if (d->st == VD_INVALID &&
				(pe == NULL || pe->ntoks < 0)) {
			d->st = VD_INHERIT;
		}
		if (d->st != VD_INHERIT)
			n++;
	}
	if (n == 0)
		return css__var_map_ref((struct css_var_map *) x->base);

	m = calloc(1, sizeof(*m) + n * sizeof(css_var_ent));
	if (m == NULL)
		return NULL;
	m->parent = (struct css_var_map *) x->base;
	m->n = n;
	n = 0;
	for (i = 0; i < x->nd; i++) {
		vdef *d = &x->d[i];
		if (d->st == VD_INHERIT)
			continue;
		m->e[n].name = d->name;
		if (d->st == VD_OK) {
			m->e[n].toks = d->val;
			m->e[n].ntoks = d->nval;
		} else {
			m->e[n].ntoks = -1;
		}
		n++;
	}
	qsort(m->e, n, sizeof(css_var_ent), ent_cmp);
	h = 2166136261u ^ (uint32_t) (uintptr_t) m->parent;
	for (i = 0; i < n; i++) {
		h = (h ^ (uint32_t) (uintptr_t) m->e[i].name) * 16777619u;
		h = (h ^ (uint32_t) m->e[i].ntoks) * 16777619u;
		for (t = 0; t < m->e[i].ntoks; t++)
			h = tok_hash(h, &m->e[i].toks[t]);
	}
	m->hash = h;

	for (l = vmap_table[h % VMAP_HASH]; l != NULL; l = l->hnext) {
		if (l->hash != h || l->parent != m->parent || l->n != n)
			continue;
		for (i = 0; i < n; i++) {
			if (l->e[i].name != m->e[i].name ||
			    l->e[i].ntoks != m->e[i].ntoks)
				break;
			for (t = 0; t < m->e[i].ntoks; t++)
				if (l->e[i].toks[t].type !=
						m->e[i].toks[t].type ||
				    l->e[i].toks[t].idata !=
						m->e[i].toks[t].idata)
					break;
			if (t < m->e[i].ntoks)
				break;
		}
		if (i == n) {
			free(m);	/* tokens still belong to the vdefs */
			return css__var_map_ref(l);
		}
	}

	/* keep it: own the names and tokens */
	for (i = 0; i < n; i++) {
		css_var_ent *e = &m->e[i];
		lwc_string_ref(e->name);
		if (e->ntoks >= 0) {
			css_vtok *c = malloc((e->ntoks ? e->ntoks : 1) *
					sizeof(css_vtok));
			if (c == NULL) {
				e->ntoks = -1;
				e->toks = NULL;
				continue;
			}
			memcpy(c, e->toks, e->ntoks * sizeof(css_vtok));
			for (t = 0; t < e->ntoks; t++)
				if (c[t].idata != NULL)
					lwc_string_ref(c[t].idata);
			e->toks = c;
		} else {
			e->toks = NULL;
		}
	}
	css__var_map_ref(m->parent);
	m->refcnt = 1;
	m->hnext = vmap_table[h % VMAP_HASH];
	vmap_table[h % VMAP_HASH] = m;
	return m;
}

/******************************************************************************
 * applying                                                                   *
 ******************************************************************************/

static bool value_is(const css_varblob *b, const char *kw)
{
	int32_t s = 0, e = b->ntoks;
	while (s < e && b->toks[s].type == CSS_TOKEN_S)
		s++;
	while (e > s && b->toks[e - 1].type == CSS_TOKEN_S)
		e--;
	return e - s == 1 && tok_is_ident(&b->toks[s], kw);
}

/* cascade a parsed declaration (only the properties blob won) */
static css_error cascade_resolved(css_select_state *state,
		const css_style *style)
{
	css_style s = *style;
	css_error error;

	while (s.used > 0) {
		css_code_t opv = *s.bytecode;
		opcode_t op;

		advance_bytecode(&s, sizeof(opv));
		op = getOpcode(opv);
		if (op >= CSS_N_PROPERTIES)
			return CSS_INVALID;
		error = prop_dispatch[op].cascade(opv, &s, state);
		if (error != CSS_OK)
			return error;
	}
	return CSS_OK;
}

static void hash_tokens(const tbuf *out, uint32_t *h1, uint32_t *h2)
{
	uint32_t a = 2166136261u, b = 0x9e3779b9u;
	int32_t i;

	for (i = 0; i < out->n; i++) {
		const css_vtok *t = &out->t[i];
		a = tok_hash(a, t);
		b = (b ^ ((uint32_t) (uintptr_t) t->idata >> 2)) * 0x01000193u;
		b = (b << 5 | b >> 27) + (uint32_t) t->type;
	}
	*h1 = a;
	*h2 = b;
}

/* the parsed form of blob's value with var()s substituted as in out */
static css_style *resolved_style(css_varblob *b, const tbuf *out,
		bool *cached)
{
	css_style *style = NULL;
	uint32_t h1, h2;
	uint8_t k;

	hash_tokens(out, &h1, &h2);
	for (k = 0; k < b->ncache; k++)
		if (b->cache[k].h1 == h1 && b->cache[k].h2 == h2) {
			*cached = true;
			return b->cache[k].style;
		}

	if (css__parse_var_value(b->sheet, b->name, out->t, out->n,
			&style) != CSS_OK)
		style = NULL;

	/* remember it (a failed parse too: style NULL) */
	if (b->cache == NULL)
		b->cache = calloc(CSS_VARBLOB_CACHE, sizeof(*b->cache));
	if (b->cache != NULL) {
		if (b->ncache < CSS_VARBLOB_CACHE) {
			k = b->ncache++;
		} else {
			k = b->next_evict;
			b->next_evict = (k + 1) % CSS_VARBLOB_CACHE;
			if (b->cache[k].style != NULL)
				css__stylesheet_style_destroy(
						b->cache[k].style);
		}
		b->cache[k].h1 = h1;
		b->cache[k].h2 = h2;
		b->cache[k].style = style;
		*cached = true;
	} else {
		*cached = false;
	}
	return style;
}

/* apply the pending var() declarations of one (pseudo) element */
static css_error apply_pending(css_select_state *state, uint8_t pseudo,
		const struct css_var_map *map, const struct css_var_map *own)
{
	uint16_t k, k2;
	css_error error = CSS_OK;
	vctx x = { map, NULL, 0, VAR_MAX_TOKENS, NULL, 0, own };
	tbuf out = { NULL, 0, 0 };

	for (k = 0; k < state->n_pend; k++) {
		css_varblob *b = (css_varblob *) state->pend[k].blob;
		css_style *style = NULL;
		bool cached = false, ok;

		if (b == NULL || state->pend[k].pseudo != pseudo)
			continue;
		out.n = 0;
		x.budget = VAR_MAX_TOKENS;
		ok = subst(&x, b->toks, b->ntoks, &out, 0);
		if (ok) {
			style = resolved_style(b, &out, &cached);
			ok = style != NULL;
		}

		state->applying = b;
		state->current_pseudo = pseudo;
		state->computed = state->results->styles[pseudo];
		if (ok) {
			error = cascade_resolved(state, style);
		} else {
			/* invalid at computed-value time: unset */
			css_style none = { NULL, 0, 0, b->sheet };
			for (k2 = k; k2 < state->n_pend && error == CSS_OK;
					k2++) {
				uint16_t op = state->pend[k2].op;
				if (state->pend[k2].blob != b ||
				    state->pend[k2].pseudo != pseudo)
					continue;
				error = prop_dispatch[op].cascade(
						buildOPV(op, FLAG_UNSET, 0),
						&none, state);
			}
		}
		state->applying = NULL;
		if (style != NULL && !cached)
			css__stylesheet_style_destroy(style);

		/* done with this declaration */
		for (k2 = k; k2 < state->n_pend; k2++)
			if (state->pend[k2].blob == b &&
			    state->pend[k2].pseudo == pseudo)
				state->pend[k2].blob = NULL;
		if (error != CSS_OK)
			break;
	}
	free(out.t);
	return error;
}

css_error css__vars_apply(css_select_state *state,
		const css_computed_style *parent)
{
	struct css_var_map *base = parent != NULL ? parent->i.vars : NULL;
	struct css_var_map *elem = NULL;
	css_error error = CSS_OK;
	uint32_t p;

	/* nothing to do with variables: composing gives the style those of
	 * the parent, whichever they are by then */
	if (state->n_cust == 0 && state->n_pend == 0)
		return CSS_OK;

	for (p = 0; p < CSS_PSEUDO_ELEMENT_COUNT; p++) {
		css_computed_style *cs = state->results->styles[p];
		struct css_var_map *map;
		vdef defs_inline[CSS_VAR_CUSTOM_MAX], *defs = defs_inline;
		uint32_t ht_inline[CSS_VAR_CUSTOM_MAX * 2], *ht = ht_inline;
		uint32_t hsize = CSS_VAR_CUSTOM_MAX * 2;
		vctx x;
		uint32_t k;
		uint32_t i;

		if (cs == NULL)
			continue;

		if (state->n_cust > CSS_VAR_CUSTOM_MAX) {
			while (hsize < state->n_cust * 2)
				hsize *= 2;
			defs = malloc(state->n_cust * sizeof(vdef));
			ht = calloc(hsize, sizeof(uint32_t));
			if (defs == NULL || ht == NULL) {
				free(defs);
				free(ht);
				return CSS_NOMEM;
			}
		} else {
			memset(ht_inline, 0, sizeof(ht_inline));
		}

		/* this element's definitions, the winner of each name */
		x.base = p == CSS_PSEUDO_ELEMENT_NONE ? base : elem;
		x.d = defs;
		x.nd = 0;
		x.budget = VAR_MAX_TOKENS;
		x.ht = ht;
		x.hmask = hsize - 1;
		x.own = NULL;
		for (k = 0; k < state->n_cust; k++) {
			const css_varblob *b = state->cust[k].blob;
			int32_t f;
			if (state->cust[k].pseudo != p)
				continue;
			f = vdef_find(&x, b->name);
			if (f >= 0 && state->cust[k].rank < defs[f].rank)
				continue;
			if (f >= 0) {
				i = f;
			} else {
				i = x.nd++;
				vdef_insert(&x, b->name, i);
			}
			if (f < 0)
				x.budget += 4 * b->ntoks;	/* linear in the CSS */
			defs[i].name = b->name;
			defs[i].blob = b;
			defs[i].rank = state->cust[k].rank;
			defs[i].val = NULL;
			defs[i].nval = 0;
			if (value_is(b, "initial"))
				defs[i].st = VD_INVALID;
			else if (value_is(b, "inherit") ||
					value_is(b, "unset") ||
					value_is(b, "revert") ||
					value_is(b, "revert-layer"))
				defs[i].st = VD_INHERIT;
			else
				defs[i].st = VD_TODO;
		}

		if (x.nd == 0) {
			map = css__var_map_ref((struct css_var_map *) x.base);
		} else {
			map = make_map(&x);
			for (i = 0; i < x.nd; i++)
				free(defs[i].val);
		}
		if (defs != defs_inline) {
			free(defs);
			free(ht);
		}

		if (state->n_pend > 0 && error == CSS_OK)
			error = apply_pending(state, p, map,
					map != x.base ? map : NULL);

		if (cs->i.vars != NULL)
			css__var_map_unref(cs->i.vars);
		cs->i.vars = map;
		if (p == CSS_PSEUDO_ELEMENT_NONE)
			elem = map;
	}
	return error;
}

/******************************************************************************
 * dispatch                                                                   *
 ******************************************************************************/

static uint8_t custom_rank(css_select_state *state, bool important)
{
	switch (state->current_origin) {
	case CSS_ORIGIN_UA:
		return 0;
	case CSS_ORIGIN_USER:
		return important ? 4 : 1;
	default:
		return important ? 3 : 2;
	}
}

css_error css__cascade_x_vardecl(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint32_t idx = *style->bytecode;
	const css_varblob *b;
	bool important = isImportant(opv);
	uint16_t l, k;

	advance_bytecode(style, sizeof(css_code_t));
	if (idx >= style->sheet->n_varblobs)
		return CSS_OK;
	b = style->sheet->varblobs[idx];

	for (l = 0; l < b->nlong; l++) {
		uint16_t op = b->longhands[l];
		/* a slot to record it in (reuse one this replaced) */
		for (k = 0; k < state->n_pend; k++)
			if (state->pend[k].blob == NULL)
				break;
		if (k == CSS_VAR_PENDING_MAX) {
			state->var_overflow = true;
			break;
		}
		if (!css__outranks_existing(op, important, state,
				FLAG_VALUE__NONE))
			continue;
		/* outranks cleared any earlier entry for op: find a slot
		 * again, it may be an earlier one */
		for (k = 0; k < state->n_pend; k++)
			if (state->pend[k].blob == NULL)
				break;
		state->pend[k].blob = b;
		state->pend[k].op = op;
		state->pend[k].pseudo = state->current_pseudo;
		if (k == state->n_pend)
			state->n_pend++;
	}
	return CSS_OK;
}

css_error css__set_x_vardecl_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	UNUSED(hint);
	UNUSED(style);
	return CSS_OK;
}

css_error css__initial_x_vardecl(css_select_state *state)
{
	UNUSED(state);
	return CSS_OK;
}

css_error css__copy_x_vardecl(const css_computed_style *from,
		css_computed_style *to)
{
	UNUSED(from);
	UNUSED(to);
	return CSS_OK;
}

css_error css__compose_x_vardecl(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	UNUSED(parent);
	UNUSED(child);
	UNUSED(result);
	return CSS_OK;
}

css_error css__cascade_x_custom(uint32_t opv, css_style *style,
		css_select_state *state)
{
	uint32_t idx = *style->bytecode;

	advance_bytecode(style, sizeof(css_code_t));
	if (idx >= style->sheet->n_varblobs)
		return CSS_OK;
	if (state->n_cust >= state->cust_alloc) {
		/* design systems define thousands on the root element */
		uint32_t na = state->cust_alloc * 2;
		struct css_var_custom *nc;
		if (na > 65536) {
			state->var_overflow = true;
			return CSS_OK;
		}
		nc = malloc(na * sizeof(*nc));
		if (nc == NULL) {
			state->var_overflow = true;
			return CSS_OK;
		}
		memcpy(nc, state->cust, state->n_cust * sizeof(*nc));
		if (state->cust != state->cust_inline)
			free(state->cust);
		state->cust = nc;
		state->cust_alloc = na;
	}
	state->cust[state->n_cust].blob = style->sheet->varblobs[idx];
	state->cust[state->n_cust].pseudo = state->current_pseudo;
	state->cust[state->n_cust].rank = custom_rank(state,
			isImportant(opv));
	state->n_cust++;
	return CSS_OK;
}

css_error css__set_x_custom_from_hint(const css_hint *hint,
		css_computed_style *style)
{
	UNUSED(hint);
	UNUSED(style);
	return CSS_OK;
}

css_error css__initial_x_custom(css_select_state *state)
{
	UNUSED(state);
	return CSS_OK;
}

/* the custom property map travels with the style: copy and compose it
 * here (this "property" is in every dispatch loop) */
css_error css__copy_x_custom(const css_computed_style *from,
		css_computed_style *to)
{
	if (to->i.vars == from->i.vars)
		return CSS_OK;
	if (to->i.vars != NULL)
		css__var_map_unref(to->i.vars);
	to->i.vars = css__var_map_ref(from->i.vars);
	return CSS_OK;
}

css_error css__compose_x_custom(const css_computed_style *parent,
		const css_computed_style *child,
		css_computed_style *result)
{
	struct css_var_map *m = child->i.vars != NULL ? child->i.vars :
			(parent != NULL ? parent->i.vars : NULL);
	if (result->i.vars == m)
		return CSS_OK;
	if (result->i.vars != NULL)
		css__var_map_unref(result->i.vars);
	result->i.vars = css__var_map_ref(m);
	return CSS_OK;
}

/******************************************************************************
 * reporting                                                                  *
 ******************************************************************************/

static bool text_add(char **buf, size_t *len, size_t *cap, const char *s,
		size_t n)
{
	if (*len + n + 1 > *cap) {
		size_t nc = (*cap ? *cap * 2 : 64) + n;
		char *nb = realloc(*buf, nc);
		if (nb == NULL)
			return false;
		*buf = nb;
		*cap = nc;
	}
	memcpy(*buf + *len, s, n);
	*len += n;
	(*buf)[*len] = '\0';
	return true;
}

/* the text of a token list (as a browser would serialise it, roughly) */
static void tokens_text(const css_vtok *t, int32_t n, char **buf,
		size_t *len, size_t *cap)
{
	int32_t i;

	*len = 0;
	if (*buf != NULL)
		(*buf)[0] = '\0';
	for (i = 0; i < n; i++) {
		const char *d = t[i].idata ? lwc_string_data(t[i].idata) : "";
		size_t l = t[i].idata ? lwc_string_length(t[i].idata) : 0;

		switch (t[i].type) {
		case CSS_TOKEN_S:
			text_add(buf, len, cap, " ", 1);
			break;
		case CSS_TOKEN_STRING:
			text_add(buf, len, cap, "\"", 1);
			text_add(buf, len, cap, d, l);
			text_add(buf, len, cap, "\"", 1);
			break;
		case CSS_TOKEN_HASH:
			text_add(buf, len, cap, "#", 1);
			text_add(buf, len, cap, d, l);
			break;
		case CSS_TOKEN_PERCENTAGE:
			text_add(buf, len, cap, d, l);
			text_add(buf, len, cap, "%", 1);
			break;
		case CSS_TOKEN_FUNCTION:
			text_add(buf, len, cap, d, l);
			text_add(buf, len, cap, "(", 1);
			break;
		case CSS_TOKEN_URI:
			text_add(buf, len, cap, "url(", 4);
			text_add(buf, len, cap, d, l);
			text_add(buf, len, cap, ")", 1);
			break;
		case CSS_TOKEN_ATKEYWORD:
			text_add(buf, len, cap, "@", 1);
			text_add(buf, len, cap, d, l);
			break;
		default:
			text_add(buf, len, cap, d, l);
			break;
		}
	}
}

css_error css_computed_custom_properties(const css_computed_style *style,
		css_custom_property_cb cb, void *pw)
{
	const struct css_var_map *m, *o;
	char *buf = NULL;
	size_t len = 0, cap = 0;
	uint32_t i;

	if (style == NULL || cb == NULL)
		return CSS_BADPARM;
	for (m = style->i.vars; m != NULL; m = m->parent) {
		for (i = 0; i < m->n; i++) {
			const css_var_ent *e = &m->e[i];
			/* shadowed by a nearer definition? */
			for (o = style->i.vars; o != m; o = o->parent)
				if (vmap_find_one(o, e->name) != NULL)
					break;
			if (o != m || e->ntoks < 0)
				continue;
			tokens_text(e->toks, e->ntoks, &buf, &len, &cap);
			cb(pw, lwc_string_data(e->name),
					lwc_string_length(e->name),
					buf != NULL ? buf : "", len);
		}
	}
	free(buf);
	return CSS_OK;
}
