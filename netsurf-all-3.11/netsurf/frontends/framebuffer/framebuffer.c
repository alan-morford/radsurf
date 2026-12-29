/*
 * Copyright 2008 Vincent Sanders <vince@simtec.co.uk>
 *
 * Framebuffer interface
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

#include <stdio.h>
#include <stdbool.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <libnsfb.h>
#include <libnsfb_plot.h>
#include <libnsfb_event.h>
#include <libnsfb_cursor.h>

#include "utils/utils.h"
#include "utils/log.h"
#include "utils/utf8.h"
#include "netsurf/browser_window.h"
#include "netsurf/plotters.h"
#include "netsurf/bitmap.h"

#include "framebuffer/gui.h"
#include "framebuffer/fbtk.h"
#include "framebuffer/framebuffer.h"
#include "framebuffer/font.h"
#include "framebuffer/bitmap.h"

/* netsurf framebuffer library handle */
static nsfb_t *nsfb;


/**
 * \brief Sets a clip rectangle for subsequent plot operations.
 *
 * \param ctx The current redraw context.
 * \param clip The rectangle to limit all subsequent plot
 *              operations within.
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_clip(const struct redraw_context *ctx, const struct rect *clip)
{
	nsfb_bbox_t nsfb_clip;
	nsfb_clip.x0 = clip->x0;
	nsfb_clip.y0 = clip->y0;
	nsfb_clip.x1 = clip->x1;
	nsfb_clip.y1 = clip->y1;

	if (!nsfb_plot_set_clip(nsfb, &nsfb_clip)) {
		return NSERROR_INVALID;
	}
	return NSERROR_OK;
}


/**
 * Plots an arc
 *
 * plot an arc segment around (x,y), anticlockwise from angle1
 *  to angle2. Angles are measured anticlockwise from
 *  horizontal, in degrees.
 *
 * \param ctx The current redraw context.
 * \param style Style controlling the arc plot.
 * \param x The x coordinate of the arc.
 * \param y The y coordinate of the arc.
 * \param radius The radius of the arc.
 * \param angle1 The start angle of the arc.
 * \param angle2 The finish angle of the arc.
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_arc(const struct redraw_context *ctx,
	       const plot_style_t *style,
	       int x, int y, int radius, int angle1, int angle2)
{
	if (!nsfb_plot_arc(nsfb, x, y, radius, angle1, angle2, style->fill_colour)) {
		return NSERROR_INVALID;
	}
	return NSERROR_OK;
}


/**
 * Plots a circle
 *
 * Plot a circle centered on (x,y), which is optionally filled.
 *
 * \param ctx The current redraw context.
 * \param style Style controlling the circle plot.
 * \param x x coordinate of circle centre.
 * \param y y coordinate of circle centre.
 * \param radius circle radius.
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_disc(const struct redraw_context *ctx,
		const plot_style_t *style,
		int x, int y, int radius)
{
	nsfb_bbox_t ellipse;
	ellipse.x0 = x - radius;
	ellipse.y0 = y - radius;
	ellipse.x1 = x + radius;
	ellipse.y1 = y + radius;

	if (style->fill_type != PLOT_OP_TYPE_NONE) {
		nsfb_plot_ellipse_fill(nsfb, &ellipse, style->fill_colour);
	}

	if (style->stroke_type != PLOT_OP_TYPE_NONE) {
		nsfb_plot_ellipse(nsfb, &ellipse, style->stroke_colour);
	}
	return NSERROR_OK;
}


/**
 * Plots a line
 *
 * plot a line from (x0,y0) to (x1,y1). Coordinates are at
 *  centre of line width/thickness.
 *
 * \param ctx The current redraw context.
 * \param style Style controlling the line plot.
 * \param line A rectangle defining the line to be drawn
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_line(const struct redraw_context *ctx,
		const plot_style_t *style,
		const struct rect *line)
{
	nsfb_bbox_t rect;
	nsfb_plot_pen_t pen;

	rect.x0 = line->x0;
	rect.y0 = line->y0;
	rect.x1 = line->x1;
	rect.y1 = line->y1;

	if (style->stroke_type != PLOT_OP_TYPE_NONE) {

		if (style->stroke_type == PLOT_OP_TYPE_DOT) {
			pen.stroke_type = NFSB_PLOT_OPTYPE_PATTERN;
			pen.stroke_pattern = 0xAAAAAAAA;
		} else if (style->stroke_type == PLOT_OP_TYPE_DASH) {
			pen.stroke_type = NFSB_PLOT_OPTYPE_PATTERN;
			pen.stroke_pattern = 0xF0F0F0F0;
		} else {
			pen.stroke_type = NFSB_PLOT_OPTYPE_SOLID;
		}

		pen.stroke_colour = style->stroke_colour;
		pen.stroke_width = plot_style_fixed_to_int(style->stroke_width);
		nsfb_plot_line(nsfb, &rect, &pen);
	}

	return NSERROR_OK;
}


/**
 * Plots a rectangle.
 *
 * The rectangle can be filled an outline or both controlled
 *  by the plot style The line can be solid, dotted or
 *  dashed. Top left corner at (x0,y0) and rectangle has given
 *  width and height.
 *
 * \param ctx The current redraw context.
 * \param style Style controlling the rectangle plot.
 * \param nsrect A rectangle defining the line to be drawn
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_rectangle(const struct redraw_context *ctx,
		     const plot_style_t *style,
		     const struct rect *nsrect)
{
	nsfb_bbox_t rect;
	bool dotted = false;
	bool dashed = false;

	rect.x0 = nsrect->x0;
	rect.y0 = nsrect->y0;
	rect.x1 = nsrect->x1;
	rect.y1 = nsrect->y1;

	if (style->fill_type != PLOT_OP_TYPE_NONE) {
		/* the top byte is 255 - alpha: see-through fills (rgba
		 * backgrounds) are blended, as a 1x1 bitmap stretched */
		unsigned int t = (unsigned int)style->fill_colour >> 24;
		if (t == 0) {
			nsfb_plot_rectangle_fill(nsfb, &rect, style->fill_colour);
		} else if (t < 0xff && rect.x1 > rect.x0 && rect.y1 > rect.y0) {
			nsfb_colour_t px = ((nsfb_colour_t)(0xff - t) << 24) |
				(style->fill_colour & 0xffffff);
			nsfb_plot_bitmap(nsfb, &rect, &px, 1, 1, 1, true);
		}
	}

	if (style->stroke_type != PLOT_OP_TYPE_NONE) {
		if (style->stroke_type == PLOT_OP_TYPE_DOT) {
			dotted = true;
		}

		if (style->stroke_type == PLOT_OP_TYPE_DASH) {
			dashed = true;
		}

		nsfb_plot_rectangle(nsfb, &rect,
				plot_style_fixed_to_int(style->stroke_width),
				style->stroke_colour, dotted, dashed);
	}
	return NSERROR_OK;
}


/**
 * Plot a polygon
 *
 * Plots a filled polygon with straight lines between
 * points. The lines around the edge of the ploygon are not
 * plotted. The polygon is filled with the non-zero winding
 * rule.
 *
 * \param ctx The current redraw context.
 * \param style Style controlling the polygon plot.
 * \param p verticies of polygon
 * \param n number of verticies.
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_polygon(const struct redraw_context *ctx,
		   const plot_style_t *style,
		   const int *p,
		   unsigned int n)
{
	if (!nsfb_plot_polygon(nsfb, p, n, style->fill_colour)) {
		return NSERROR_INVALID;
	}
	return NSERROR_OK;
}


/**
 * Plots a path.
 *
 * Path plot consisting of cubic Bezier curves. Line and fill colour is
 *  controlled by the plot style.
 *
 * \param ctx The current redraw context.
 * \param pstyle Style controlling the path plot.
 * \param p elements of path
 * \param n nunber of elements on path
 * \param transform A transform to apply to the path.
 * \return NSERROR_OK on success else error code.
 */
/* ---- path rendering (SVG) -------------------------------------------
 * Paths are flattened to line segments and scan converted with 4x4
 * supersampling into an 8-bit coverage mask, which is then blended in
 * the fill colour by the alpha-glyph blitter (that also clips).  All
 * sub-paths fill together under the non-zero or even-odd rule.
 */

struct fbpath_edge {
	float x0, y0, x1, y1;
	int dir;
};

struct fbpath {
	struct fbpath_edge *e;
	unsigned int n, alloc;
	float minx, miny, maxx, maxy;
};

static bool fbpath_add(struct fbpath *pa, float x0, float y0,
		float x1, float y1)
{
	struct fbpath_edge *e;

	if (y0 == y1)
		return true;	/* horizontal edges never cross a scanline */
	if (pa->n == pa->alloc) {
		unsigned int na = pa->alloc ? pa->alloc * 2 : 64;
		e = realloc(pa->e, na * sizeof(*e));
		if (e == NULL)
			return false;
		pa->e = e;
		pa->alloc = na;
	}
	e = &pa->e[pa->n++];
	if (y0 < y1) {
		e->x0 = x0; e->y0 = y0; e->x1 = x1; e->y1 = y1; e->dir = 1;
	} else {
		e->x0 = x1; e->y0 = y1; e->x1 = x0; e->y1 = y0; e->dir = -1;
	}
	if (x0 < pa->minx) pa->minx = x0;
	if (x1 < pa->minx) pa->minx = x1;
	if (x0 > pa->maxx) pa->maxx = x0;
	if (x1 > pa->maxx) pa->maxx = x1;
	if (e->y0 < pa->miny) pa->miny = e->y0;
	if (e->y1 > pa->maxy) pa->maxy = e->y1;
	return true;
}

static void fbpath_reset(struct fbpath *pa)
{
	pa->n = 0;
	pa->minx = pa->miny = 1e30f;
	pa->maxx = pa->maxy = -1e30f;
}

struct fbpath_cross {
	float x;
	int dir;
};

static int fbpath_edge_cmp(const void *a, const void *b)
{
	float d = ((const struct fbpath_edge *) a)->y0 -
		((const struct fbpath_edge *) b)->y0;
	return d < 0 ? -1 : d > 0;
}

/* paint coverage with a gradient */
static void fbpath_gradient(const struct plot_gradient *g,
		const nsfb_bbox_t *loc, const uint8_t *cov, int w, int h)
{
	const float cc = 1 - g->fx * g->fx - g->fy * g->fy;
	uint32_t *px = malloc((size_t) w * sizeof(*px));
	int x, y;

	if (px == NULL)
		return;
	for (y = 0; y < h; y++, cov += w) {
		nsfb_bbox_t row = { loc->x0, loc->y0 + y, loc->x1,
				loc->y0 + y + 1 };
		const float py = row.y0 + 0.5f;
		float u = g->m[0] * (row.x0 + 0.5f) + g->m[2] * py + g->m[4];
		float v = g->m[1] * (row.x0 + 0.5f) + g->m[3] * py + g->m[5];
		bool any = false;

		for (x = 0; x < w; x++, u += g->m[0], v += g->m[1]) {
			float t = u;
			uint32_t c, a;
			int i;

			if (cov[x] == 0) {
				px[x] = 0;
				continue;
			}
			if (g->radial) {
				/* where the ray from the focus through here
				 * meets the circle: at 1 / t */
				const float dx = u - g->fx, dy = v - g->fy;
				const float dd = dx * dx + dy * dy;
				const float df = dx * g->fx + dy * g->fy;
				t = (df + sqrtf(df * df + dd * cc)) / cc;
			}
			if (g->spread == 2) {
				t -= floorf(t);
			} else if (g->spread == 1) {
				t = fabsf(t);
				t -= 2 * floorf(t / 2);
				if (t > 1)
					t = 2 - t;
			}
			i = !(t > 0) ? 0 : t >= 1 ? PLOT_GRADIENT_STEPS - 1 :
				(int) (t * (PLOT_GRADIENT_STEPS - 1) + 0.5f);
			c = g->ramp[i];
			a = (c >> 24) * cov[x] / 255;
			px[x] = a << 24 | (c & 0xffffff);
			if (a != 0)
				any = true;
		}
		if (any)
			nsfb_plot_bitmap(nsfb, &row, px, w, 1, w, true);
	}
	free(px);
}

/* scan convert the edges and blend them in colour c: edges sorted by top,
 * an active list of those crossing the sub-scanline, crossings kept in
 * order by insertion sort (few per line) */
static bool fbpath_fill(struct fbpath *pa, colour c, bool evenodd,
		const struct plot_gradient *grad)
{
	nsfb_bbox_t clip, loc;
	int x0, y0, x1, y1, w, h, y, k;
	uint8_t *cov;
	uint16_t *acc;
	struct fbpath_cross *xs;
	unsigned int *act, nact = 0, next = 0;
	unsigned int calpha;

	if (pa->n == 0)
		return true;
	/* the colour's own alpha (top byte is 255 - alpha) scales coverage */
	calpha = grad != NULL ? 255 : 255 - ((c >> 24) & 0xff);
	c &= 0xffffff;
	if (calpha == 0)
		return true;
	nsfb_plot_get_clip(nsfb, &clip);
	/* clamp in float first: huge or non-finite coordinates must not
	 * overflow the int conversion */
	if (!(pa->minx <= pa->maxx) || !(pa->miny <= pa->maxy))
		return true;
	{
		float fx0 = floorf(pa->minx), fy0 = floorf(pa->miny);
		float fx1 = ceilf(pa->maxx) + 1, fy1 = ceilf(pa->maxy) + 1;
		if (fx0 < clip.x0) fx0 = clip.x0;
		if (fy0 < clip.y0) fy0 = clip.y0;
		if (fx1 > clip.x1) fx1 = clip.x1;
		if (fy1 > clip.y1) fy1 = clip.y1;
		if (fx0 >= fx1 || fy0 >= fy1)
			return true;
		x0 = (int) fx0; y0 = (int) fy0;
		x1 = (int) fx1; y1 = (int) fy1;
	}
	w = x1 - x0;
	h = y1 - y0;
	if (w <= 0 || h <= 0)
		return true;

	cov = calloc((size_t) w * h, 1);
	acc = malloc(sizeof(*acc) * w);
	xs = malloc(sizeof(*xs) * pa->n);
	act = malloc(sizeof(*act) * pa->n);
	if (cov == NULL || acc == NULL || xs == NULL || act == NULL) {
		free(cov); free(acc); free(xs); free(act);
		return false;
	}
	qsort(pa->e, pa->n, sizeof(*pa->e), fbpath_edge_cmp);

	for (y = 0; y < h; y++) {
		int any = 0;
		memset(acc, 0, sizeof(*acc) * w);
		for (k = 0; k < 4; k++) {
			float sy = y0 + y + (k + 0.5f) * 0.25f;
			unsigned int i, j, nx = 0;
			int wind = 0;

			/* edges starting at or above this line join */
			while (next < pa->n && pa->e[next].y0 <= sy)
				act[nact++] = next++;
			/* crossings of the active edges; drop finished ones */
			for (i = 0, j = 0; i < nact; i++) {
				const struct fbpath_edge *e = &pa->e[act[i]];
				struct fbpath_cross cx;
				if (sy >= e->y1)
					continue;
				act[j++] = act[i];
				if (sy < e->y0)
					continue;
				cx.x = e->x0 + (sy - e->y0) *
					(e->x1 - e->x0) / (e->y1 - e->y0);
				cx.dir = e->dir;
				/* insertion sort */
				{
					unsigned int m = nx;
					while (m > 0 && xs[m - 1].x > cx.x) {
						xs[m] = xs[m - 1];
						m--;
					}
					xs[m] = cx;
				}
				nx++;
			}
			nact = j;
			if (nx < 2)
				continue;
			any = 1;
			for (i = 0; i + 1 < nx; i++) {
				int sa, sb, s;
				wind += xs[i].dir;
				if (evenodd ? (i & 1) != 0 : wind == 0)
					continue;
				/* subsamples at x + (j + 0.5) / 4 inside */
				sa = (int) ceilf((xs[i].x - x0) * 4 - 0.5f);
				sb = (int) ceilf((xs[i + 1].x - x0) * 4 - 0.5f);
				if (sa < 0) sa = 0;
				if (sb > w * 4) sb = w * 4;
				s = sa;
				while (s < sb && (s & 3))
					acc[s++ >> 2]++;
				while (s + 4 <= sb) {
					acc[s >> 2] += 4;
					s += 4;
				}
				while (s < sb)
					acc[s++ >> 2]++;
			}
		}
		if (!any)
			continue;
		for (k = 0; k < w; k++) {
			unsigned int a = acc[k] * calpha / 16;
			cov[(size_t) y * w + k] = a > 255 ? 255 : a;
		}
	}
	free(act);

	loc.x0 = x0;
	loc.y0 = y0;
	loc.x1 = x1;
	loc.y1 = y1;
	if (grad != NULL)
		fbpath_gradient(grad, &loc, cov, w, h);
	else
		nsfb_plot_glyph8(nsfb, &loc, cov, w, c);

	free(cov);
	free(acc);
	free(xs);
	return true;
}

/* a stroke segment as a filled quad (consistent winding, so they union) */
static bool fbpath_stroke_seg(struct fbpath *pa, float ax, float ay,
		float bx, float by, float hw)
{
	float dx = bx - ax, dy = by - ay;
	float len = sqrtf(dx * dx + dy * dy);
	float nx, ny;

	if (len < 1e-4f)
		return true;
	/* extend by half the width at both ends: square caps and joins */
	dx = dx / len * hw;
	dy = dy / len * hw;
	nx = -dy;
	ny = dx;
	ax -= dx; ay -= dy;
	bx += dx; by += dy;
	return fbpath_add(pa, ax + nx, ay + ny, bx + nx, by + ny) &&
		fbpath_add(pa, bx + nx, by + ny, bx - nx, by - ny) &&
		fbpath_add(pa, bx - nx, by - ny, ax - nx, ay - ny) &&
		fbpath_add(pa, ax - nx, ay - ny, ax + nx, ay + ny);
}

/**
 * Plots a path.
 *
 * Path plot consisting of cubic Bezier curves. Line and fill colour is
 *  controlled by the plot style.
 *
 * \param ctx The current redraw context.
 * \param pstyle Style controlling the path plot.
 * \param p elements of path
 * \param n nunber of elements on path
 * \param transform A transform to apply to the path.
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_path(const struct redraw_context *ctx,
		const plot_style_t *pstyle,
		const float *p,
		unsigned int n,
		const float transform[6])
{
	/* flattened points of every sub-path; "closed" marks ends */
	float *pts = NULL;
	unsigned char *brk = NULL;	/* 1: starts a sub-path, 2: closed */
	unsigned int np = 0, alloc = 0, i = 0, start = 0;
	float cx = 0, cy = 0, sx = 0, sy = 0;
	float scale = sqrtf(fabsf(transform[0] * transform[3] -
				  transform[1] * transform[2]));
	struct fbpath pa = { 0 };
	bool fill = pstyle->fill_colour != NS_TRANSPARENT ||
		pstyle->fill_gradient != NULL;
	bool stroke = (pstyle->stroke_colour != NS_TRANSPARENT ||
		 pstyle->stroke_gradient != NULL) &&
		pstyle->stroke_width > 0;
	nserror res = NSERROR_OK;

	if (!fill && !stroke)
		return NSERROR_OK;

#define TX(x, y) (transform[0] * (x) + transform[2] * (y) + transform[4])
#define TY(x, y) (transform[1] * (x) + transform[3] * (y) + transform[5])
#define ADDPT(px, py, b) do {						\
		if (np == alloc) {					\
			unsigned int na = alloc ? alloc * 2 : 256;	\
			float *t = realloc(pts, na * 2 * sizeof(float)); \
			unsigned char *tb = realloc(brk, na);		\
			if (t == NULL || tb == NULL) {			\
				free(t ? t : pts);			\
				free(tb ? tb : brk);			\
				return NSERROR_NOMEM;			\
			}						\
			pts = t; brk = tb; alloc = na;			\
		}							\
		pts[np * 2] = TX(px, py);				\
		pts[np * 2 + 1] = TY(px, py);				\
		brk[np] = (b);						\
		np++;							\
	} while (0)

	while (i < n) {
		switch ((int) p[i]) {
		case PLOTTER_PATH_MOVE:
			if (i + 2 >= n) goto done;
			cx = sx = p[i + 1];
			cy = sy = p[i + 2];
			start = np;
			ADDPT(cx, cy, 1);
			i += 3;
			break;
		case PLOTTER_PATH_LINE:
			if (i + 2 >= n) goto done;
			cx = p[i + 1];
			cy = p[i + 2];
			ADDPT(cx, cy, 0);
			i += 3;
			break;
		case PLOTTER_PATH_BEZIER: {
			float x1, y1, x2, y2, x3, y3, len;
			int steps, s;
			if (i + 6 >= n) goto done;
			x1 = p[i + 1]; y1 = p[i + 2];
			x2 = p[i + 3]; y2 = p[i + 4];
			x3 = p[i + 5]; y3 = p[i + 6];
			len = (hypotf(x1 - cx, y1 - cy) + hypotf(x2 - x1, y2 - y1) +
			       hypotf(x3 - x2, y3 - y2)) * scale;
			steps = (int) (len / 2.0f);
			if (steps < 2) steps = 2;
			if (steps > 64) steps = 64;
			for (s = 1; s <= steps; s++) {
				float t = (float) s / steps, u = 1 - t;
				float bx = u * u * u * cx + 3 * u * u * t * x1 +
					3 * u * t * t * x2 + t * t * t * x3;
				float by = u * u * u * cy + 3 * u * u * t * y1 +
					3 * u * t * t * y2 + t * t * t * y3;
				ADDPT(bx, by, 0);
			}
			cx = x3;
			cy = y3;
			i += 7;
			break;
		}
		case PLOTTER_PATH_CLOSE:
			if (np > start)
				brk[start] |= 2;	/* closed sub-path */
			cx = sx;
			cy = sy;
			i += 1;
			break;
		default:
			goto done;
		}
	}
done:
#undef ADDPT
#undef TX
#undef TY

	if (np == 0) {
		free(pts);
		free(brk);
		return NSERROR_OK;
	}

	/* fill: every sub-path closed */
	if (fill) {
		unsigned int a = 0, b;
		fbpath_reset(&pa);
		while (a < np) {
			for (b = a + 1; b < np && !(brk[b] & 1); b++) {
				if (!fbpath_add(&pa, pts[(b - 1) * 2],
						pts[(b - 1) * 2 + 1],
						pts[b * 2], pts[b * 2 + 1]))
					res = NSERROR_NOMEM;
			}
			if (!fbpath_add(&pa, pts[(b - 1) * 2], pts[(b - 1) * 2 + 1],
					pts[a * 2], pts[a * 2 + 1]))
				res = NSERROR_NOMEM;
			a = b;
		}
		if (res == NSERROR_OK && !fbpath_fill(&pa,
			ctx->mask ? ctx->mask_colour : pstyle->fill_colour,
			pstyle->fill_evenodd,
			ctx->mask ? NULL : pstyle->fill_gradient))
			res = NSERROR_NOMEM;
	}

	/* stroke: segments as quads; closed sub-paths get their last edge */
	if (stroke && res == NSERROR_OK) {
		float hw = plot_style_fixed_to_float(pstyle->stroke_width) *
			scale / 2;
		unsigned int a = 0, b;
		if (hw < 0.5f)
			hw = 0.5f;
		fbpath_reset(&pa);
		while (a < np) {
			for (b = a + 1; b < np && !(brk[b] & 1); b++)
				fbpath_stroke_seg(&pa, pts[(b - 1) * 2],
						pts[(b - 1) * 2 + 1],
						pts[b * 2], pts[b * 2 + 1], hw);
			if (brk[a] & 2)
				fbpath_stroke_seg(&pa, pts[(b - 1) * 2],
						pts[(b - 1) * 2 + 1],
						pts[a * 2], pts[a * 2 + 1], hw);
			a = b;
		}
		if (!fbpath_fill(&pa, ctx->mask ? ctx->mask_colour :
				pstyle->stroke_colour, false,
				ctx->mask ? NULL : pstyle->stroke_gradient))
			res = NSERROR_NOMEM;
	}

	free(pa.e);
	free(pts);
	free(brk);
	return res;
}


/* a bitmap as a mask: its alpha, scaled, painted in ctx->mask_colour */
static nserror
framebuffer_plot_bitmap_mask(const struct redraw_context *ctx, nsfb_t *bm,
		int x, int y, int width, int height,
		bool repeat_x, bool repeat_y)
{
	nsfb_bbox_t clipbox, loc;
	int bmwidth, bmheight, bmstride, tx, ty, i, j;
	enum nsfb_format_e bmformat;
	unsigned char *bmptr;
	uint8_t *cov;

	if (width <= 0 || height <= 0 || width > 4096 || height > 4096)
		return NSERROR_OK;
	nsfb_get_geometry(bm, &bmwidth, &bmheight, &bmformat);
	nsfb_get_buffer(bm, &bmptr, &bmstride);
	if (bmwidth <= 0 || bmheight <= 0 || bmptr == NULL)
		return NSERROR_OK;

	cov = malloc((size_t) width * height);
	if (cov == NULL)
		return NSERROR_NOMEM;
	for (j = 0; j < height; j++) {
		const uint32_t *row = (const uint32_t *) (void *) (bmptr +
				(size_t) (j * bmheight / height) * bmstride);
		for (i = 0; i < width; i++) {
			uint32_t px = row[i * bmwidth / width];
			cov[(size_t) j * width + i] =
				bmformat == NSFB_FMT_XBGR8888 ||
				bmformat == NSFB_FMT_XRGB8888 ? 255 : px >> 24;
		}
	}

	nsfb_plot_get_clip(nsfb, &clipbox);
	if (repeat_x)
		for (; x > clipbox.x0; x -= width);
	if (repeat_y)
		for (; y > clipbox.y0; y -= height);
	for (ty = y; ty < (repeat_y ? clipbox.y1 : y + 1); ty += height) {
		for (tx = x; tx < (repeat_x ? clipbox.x1 : x + 1);
				tx += width) {
			loc.x0 = tx;
			loc.y0 = ty;
			loc.x1 = tx + width;
			loc.y1 = ty + height;
			nsfb_plot_glyph8(nsfb, &loc, cov, width,
					ctx->mask_colour);
		}
	}
	free(cov);
	return NSERROR_OK;
}

/**
 * Plot a bitmap
 *
 * Tiled plot of a bitmap image. (x,y) gives the top left
 * coordinate of an explicitly placed tile. From this tile the
 * image can repeat in all four directions -- up, down, left
 * and right -- to the extents given by the current clip
 * rectangle.
 *
 * The bitmap_flags say whether to tile in the x and y
 * directions. If not tiling in x or y directions, the single
 * image is plotted. The width and height give the dimensions
 * the image is to be scaled to.
 *
 * \param ctx The current redraw context.
 * \param bitmap The bitmap to plot
 * \param x The x coordinate to plot the bitmap
 * \param y The y coordiante to plot the bitmap
 * \param width The width of area to plot the bitmap into
 * \param height The height of area to plot the bitmap into
 * \param bg the background colour to alpha blend into
 * \param flags the flags controlling the type of plot operation
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_bitmap(const struct redraw_context *ctx,
		  struct bitmap *bitmap,
		  int x, int y,
		  int width,
		  int height,
		  colour bg,
		  bitmap_flags_t flags)
{
	nsfb_bbox_t loc;
	nsfb_bbox_t clipbox;
	bool repeat_x = (flags & BITMAPF_REPEAT_X);
	bool repeat_y = (flags & BITMAPF_REPEAT_Y);
	int bmwidth;
	int bmheight;
	int bmstride;
	enum nsfb_format_e bmformat;
	unsigned char *bmptr;
	nsfb_t *bm = (nsfb_t *)bitmap;

	if (ctx->mask)
		return framebuffer_plot_bitmap_mask(ctx, bm, x, y, width,
				height, repeat_x, repeat_y);

	/* x and y define coordinate of top left of of the initial explicitly
	 * placed tile. The width and height are the image scaling and the
	 * bounding box defines the extent of the repeat (which may go in all
	 * four directions from the initial tile).
	 */

	if (!(repeat_x || repeat_y)) {
		/* Not repeating at all, so just plot it */
		loc.x0 = x;
		loc.y0 = y;
		loc.x1 = loc.x0 + width;
		loc.y1 = loc.y0 + height;

		if (!nsfb_plot_copy(bm, NULL, nsfb, &loc)) {
			return NSERROR_INVALID;
		}
		return NSERROR_OK;
	}

	nsfb_plot_get_clip(nsfb, &clipbox);
	nsfb_get_geometry(bm, &bmwidth, &bmheight, &bmformat);
	nsfb_get_buffer(bm, &bmptr, &bmstride);

	/* Optimise tiled plots of 1x1 bitmaps by replacing with a flat fill
	 * of the area.  Can only be done when image is fully opaque. */
	if ((bmwidth == 1) && (bmheight == 1)) {
		nsfb_colour_t px = *(nsfb_colour_t *)bmptr;

		loc = clipbox;
		if (!repeat_x) {
			loc.x0 = max(clipbox.x0, x);
			loc.x1 = min(clipbox.x1, x + width);
		}
		if (!repeat_y) {
			loc.y0 = max(clipbox.y0, y);
			loc.y1 = min(clipbox.y1, y + height);
		}
		if (loc.x0 >= loc.x1 || loc.y0 >= loc.y1 ||
		    (bmformat == NSFB_FMT_ABGR8888 && (px >> 24) == 0))
			return NSERROR_OK;
		if (bmformat != NSFB_FMT_ABGR8888 || (px >> 24) == 0xff) {
			if (!nsfb_plot_rectangle_fill(nsfb, &loc,
					px & 0xffffff))
				return NSERROR_INVALID;
		} else {
			nsfb_plot_bitmap(nsfb, &loc, &px, 1, 1, 1, true);
		}
		return NSERROR_OK;
	}

	/* Optimise tiled plots of bitmaps scaled to 1x1 by replacing with
	 * a flat fill of the area.  Can only be done when image is fully
	 * opaque. */
	if ((width == 1) && (height == 1)) {
		if (framebuffer_bitmap_get_opaque(bm)) {
			/** TODO: Currently using top left pixel. Maybe centre
			 *        pixel or average value would be better. */
			if (!nsfb_plot_rectangle_fill(nsfb, &clipbox,
						      *(nsfb_colour_t *)bmptr)) {
				return NSERROR_INVALID;
			}
			return NSERROR_OK;
		}
	}

	/* get left most tile position */
	if (repeat_x) {
		for (; x > clipbox.x0; x -= width);
	}

	/* get top most tile position */
	if (repeat_y) {
		for (; y > clipbox.y0; y -= height);
	}

	/* set up top left tile location */
	loc.x0 = x;
	loc.y0 = y;
	loc.x1 = loc.x0 + width;
	loc.y1 = loc.y0 + height;

	/* plot tiling across and down to extents */
	nsfb_plot_bitmap_tiles(nsfb, &loc,
			repeat_x ? ((clipbox.x1 - x) + width  - 1) / width  : 1,
			repeat_y ? ((clipbox.y1 - y) + height - 1) / height : 1,
			(nsfb_colour_t *)bmptr, bmwidth, bmheight,
			bmstride * 8 / 32, bmformat == NSFB_FMT_ABGR8888);

	return NSERROR_OK;
}


#ifdef FB_USE_FREETYPE
/**
 * Text plotting.
 *
 * \param ctx The current redraw context.
 * \param fstyle plot style for this text
 * \param x x coordinate
 * \param y y coordinate
 * \param text UTF-8 string to plot
 * \param length length of string, in bytes
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_text(const struct redraw_context *ctx,
		const struct plot_font_style *fstyle,
		int x,
		int y,
		const char *text,
		size_t length)
{
	uint32_t ucs4;
	size_t nxtchr = 0;
	FT_Glyph glyph;
	FT_BitmapGlyph bglyph;
	nsfb_bbox_t loc;
	/* zoomed text: the zoomed font's rounded advances drift from the
	 * width the layout measured (at layout_size) and neighbouring words
	 * overlap; the run keeps the zoomed font's spacing, spread evenly
	 * over the laid out width scaled */
	bool zoomed = fstyle->layout_size > 0 &&
		fstyle->layout_size != fstyle->size &&
		fstyle->layout_key ==
		PLOT_LAYOUT_KEY(fstyle->layout_size, fstyle->size);
	int x0 = x, nat_x = 0;
	int64_t want = 0, nat = 0;

	if (zoomed) {
		plot_font_style_t base = *fstyle;
		int bw = 0;
		base.size = fstyle->layout_size;
		base.layout_size = 0;
		base.layout_key = 0;
		while (nxtchr < length) {
			FT_Glyph g;
			ucs4 = utf8_to_ucs4(text + nxtchr, length - nxtchr);
			nxtchr = utf8_next(text, length, nxtchr);
			g = fb_getglyph(&base, ucs4);
			if (g != NULL)
				bw += g->advance.x >> 16;
			g = fb_getglyph(fstyle, ucs4);
			if (g != NULL)
				nat += g->advance.x >> 16;
		}
		nxtchr = 0;
		want = ((int64_t)bw * fstyle->size + fstyle->layout_size / 2) /
			fstyle->layout_size;
		if (nat <= 0 || want <= 0)
			zoomed = false;
	}

	while (nxtchr < length) {
		ucs4 = utf8_to_ucs4(text + nxtchr, length - nxtchr);
		nxtchr = utf8_next(text, length, nxtchr);

		glyph = fb_getglyph(fstyle, ucs4);
		if (zoomed) {
			x = x0 + (int)((nat_x * want + nat / 2) / nat);
			if (glyph != NULL)
				nat_x += glyph->advance.x >> 16;
		}
		if (glyph == NULL)
			continue;

		if (glyph->format == FT_GLYPH_FORMAT_BITMAP) {
			bglyph = (FT_BitmapGlyph)glyph;

			loc.x0 = x + bglyph->left;
			loc.y0 = y - bglyph->top;
			loc.x1 = loc.x0 + bglyph->bitmap.width;
			loc.y1 = loc.y0 + bglyph->bitmap.rows;

			/* now, draw to our target surface */
			if (bglyph->bitmap.pixel_mode == FT_PIXEL_MODE_MONO) {
			    nsfb_plot_glyph1(nsfb,
					     &loc,
					     bglyph->bitmap.buffer,
					     bglyph->bitmap.pitch,
					     fstyle->foreground);
			} else {
			    nsfb_plot_glyph8(nsfb,
					     &loc,
					     bglyph->bitmap.buffer,
					     bglyph->bitmap.pitch,
					     fstyle->foreground);
			}
		}
		if (!zoomed)
			x += glyph->advance.x >> 16;

	}
	return NSERROR_OK;

}

/* exported interface documented in framebuffer.h */
int framebuffer_text_mask(const struct plot_font_style *fstyle,
		const char *text, size_t length,
		uint8_t *mask, int w, int h, int x, int y)
{
	uint32_t ucs4;
	size_t nxtchr = 0;
	FT_Glyph glyph;
	FT_BitmapGlyph bglyph;
	int x0 = x;

	while (nxtchr < length) {
		int gx, gy, row, col;

		ucs4 = utf8_to_ucs4(text + nxtchr, length - nxtchr);
		nxtchr = utf8_next(text, length, nxtchr);

		glyph = fb_getglyph(fstyle, ucs4);
		if (glyph == NULL)
			continue;

		if (glyph->format == FT_GLYPH_FORMAT_BITMAP) {
			bglyph = (FT_BitmapGlyph)glyph;
			gx = x + bglyph->left;
			gy = y - bglyph->top;
			for (row = 0; row < (int)bglyph->bitmap.rows; row++) {
				const uint8_t *src = bglyph->bitmap.buffer +
						row * bglyph->bitmap.pitch;
				int my = gy + row;
				if (my < 0 || my >= h)
					continue;
				for (col = 0; col < (int)bglyph->bitmap.width; col++) {
					int mx = gx + col, v;
					if (mx < 0 || mx >= w)
						continue;
					if (bglyph->bitmap.pixel_mode ==
					    FT_PIXEL_MODE_MONO)
						v = (src[col >> 3] &
						     (0x80 >> (col & 7))) ? 255 : 0;
					else
						v = src[col];
					if (v > mask[my * w + mx])
						mask[my * w + mx] = v;
				}
			}
		}
		x += glyph->advance.x >> 16;
	}
	return x - x0;
}

#else

/**
 * Text plotting.
 *
 * \param ctx The current redraw context.
 * \param fstyle plot style for this text
 * \param x x coordinate
 * \param y y coordinate
 * \param text UTF-8 string to plot
 * \param length length of string, in bytes
 * \return NSERROR_OK on success else error code.
 */
static nserror
framebuffer_plot_text(const struct redraw_context *ctx,
		const struct plot_font_style *fstyle,
		int x,
		int y,
		const char *text,
		size_t length)
{
    enum fb_font_style style = fb_get_font_style(fstyle);
    int size = fb_get_font_size(fstyle);
    const uint8_t *chrp;
    size_t nxtchr = 0;
    nsfb_bbox_t loc;
    uint32_t ucs4;
    int p = FB_FONT_PITCH * size;
    int w = FB_FONT_WIDTH * size;
    int h = FB_FONT_HEIGHT * size;

    y -= ((h * 3) / 4);
    /* the coord is the bottom-left of the pixels offset by 1 to make
     * it work since fb coords are the top-left of pixels */
    y += 1;

    while (nxtchr < length) {
	ucs4 = utf8_to_ucs4(text + nxtchr, length - nxtchr);
	nxtchr = utf8_next(text, length, nxtchr);

	if (!codepoint_displayable(ucs4))
		continue;

	loc.x0 = x;
	loc.y0 = y;
	loc.x1 = loc.x0 + w;
	loc.y1 = loc.y0 + h;

	chrp = fb_get_glyph(ucs4, style, size);
	nsfb_plot_glyph1(nsfb, &loc, chrp, p, fstyle->foreground);

	x += w;

    }

    return NSERROR_OK;
}
#endif


/* ---- rounded clipping (border-radius on images and overflow) ------- */

#define RCLIP_DEPTH 8
static struct rclip {
	struct rect box;
	float r[8];
	uint32_t *save[4];	/**< saved pixels under each corner */
	struct rect cr[4];	/**< corner rectangles (clipped to screen) */
} rclip_stack[RCLIP_DEPTH];
static int rclip_depth;

static void rclip_free(struct rclip *rc)
{
	int i;
	for (i = 0; i < 4; i++) {
		free(rc->save[i]);
		rc->save[i] = NULL;
	}
}

static nserror
framebuffer_rounded_clip(const struct redraw_context *ctx,
		const struct rect *box, const float *radii, bool begin)
{
	uint8_t *fb;
	int stride, w, h, i, x, y;
	enum nsfb_format_e fmt;
	struct rclip *rc;

	if (box == NULL) {
		while (rclip_depth > 0)
			rclip_free(&rclip_stack[--rclip_depth]);
		return NSERROR_OK;
	}
	if (nsfb_get_buffer(nsfb, &fb, &stride) != 0 || fb == NULL)
		return NSERROR_OK;
	nsfb_get_geometry(nsfb, &w, &h, &fmt);
	if (fmt != NSFB_FMT_XRGB8888 && fmt != NSFB_FMT_XBGR8888 &&
			fmt != NSFB_FMT_ARGB8888 && fmt != NSFB_FMT_ABGR8888)
		return NSERROR_OK;

	if (begin) {
		if (rclip_depth >= RCLIP_DEPTH) {
			rclip_depth++;	/* counted, not clipped */
			return NSERROR_OK;
		}
		rc = &rclip_stack[rclip_depth++];
		rc->box = *box;
		memcpy(rc->r, radii, sizeof(rc->r));
		for (i = 0; i < 4; i++) {
			int rx = (int) ceilf(radii[i * 2]);
			int ry = (int) ceilf(radii[i * 2 + 1]);
			struct rect *c = &rc->cr[i];
			rc->save[i] = NULL;
			if (rx <= 0 || ry <= 0)
				continue;
			c->x0 = (i == 0 || i == 3) ? box->x0 : box->x1 - rx;
			c->x1 = c->x0 + rx;
			c->y0 = (i < 2) ? box->y0 : box->y1 - ry;
			c->y1 = c->y0 + ry;
			if (c->x0 < 0) c->x0 = 0;
			if (c->y0 < 0) c->y0 = 0;
			if (c->x1 > w) c->x1 = w;
			if (c->y1 > h) c->y1 = h;
			if (c->x0 >= c->x1 || c->y0 >= c->y1)
				continue;
			rc->save[i] = malloc(sizeof(uint32_t) *
					(c->x1 - c->x0) * (c->y1 - c->y0));
			if (rc->save[i] == NULL)
				continue;
			for (y = c->y0; y < c->y1; y++)
				memcpy(rc->save[i] + (y - c->y0) *
						(c->x1 - c->x0),
					fb + y * stride + c->x0 * 4,
					(c->x1 - c->x0) * 4);
		}
		return NSERROR_OK;
	}

	if (rclip_depth == 0)
		return NSERROR_OK;
	if (rclip_depth > RCLIP_DEPTH) {
		rclip_depth--;
		return NSERROR_OK;
	}
	rc = &rclip_stack[--rclip_depth];
	for (i = 0; i < 4; i++) {
		struct rect *c = &rc->cr[i];
		float rx = rc->r[i * 2], ry = rc->r[i * 2 + 1];
		/* the ellipse centre */
		float ecx = (i == 0 || i == 3) ? rc->box.x0 + rx :
			rc->box.x1 - rx;
		float ecy = (i < 2) ? rc->box.y0 + ry : rc->box.y1 - ry;
		float rmin = rx < ry ? rx : ry;
		int cw;
		if (rc->save[i] == NULL)
			continue;
		cw = c->x1 - c->x0;
		for (y = c->y0; y < c->y1; y++) {
			uint8_t *row = fb + y * stride;
			uint32_t *sv = rc->save[i] + (y - c->y0) * cw;
			float dy = (y + 0.5f - ecy) / ry;
			for (x = c->x0; x < c->x1; x++) {
				float dx = (x + 0.5f - ecx) / rx;
				float f = sqrtf(dx * dx + dy * dy);
				float out = (f - 1) * rmin + 0.5f;
				uint8_t *px, *sp;
				unsigned int a, k;
				if (out <= 0)
					continue;
				px = row + x * 4;
				sp = (uint8_t *) &sv[x - c->x0];
				if (out >= 1) {
					memcpy(px, sp, 4);
					continue;
				}
				a = (unsigned int) (out * 256);
				for (k = 0; k < 4; k++)
					px[k] = (sp[k] * a + px[k] * (256 - a))
						>> 8;
			}
		}
	}
	rclip_free(rc);
	return NSERROR_OK;
}

/* ---- transform/opacity layers ----
 * The content is drawn twice, on white and on black, into two RAM
 * surfaces the size of the screen: where they differ is its coverage
 * (alpha), and the black pass is the colour premultiplied by it.  Then
 * each target pixel inside the transformed area is mapped back into
 * the layer (bilinear) and blended: dst = B + dst * (1 - a). */
static nsfb_t *layer_surf[2];
static int layer_w, layer_h;
static nsfb_t *layer_saved;
static struct rect layer_area;
static int layer_phase = -1;

static void layer_free(void)
{
	int i;
	for (i = 0; i < 2; i++) {
		if (layer_surf[i] != NULL)
			nsfb_free(layer_surf[i]);
		layer_surf[i] = NULL;
	}
	layer_w = layer_h = 0;
}

static bool layer_ensure(int w, int h, enum nsfb_format_e fmt)
{
	int i;
	if (layer_surf[0] != NULL && layer_w == w && layer_h == h)
		return true;
	layer_free();
	for (i = 0; i < 2; i++) {
		layer_surf[i] = nsfb_new(NSFB_SURFACE_RAM);
		if (layer_surf[i] == NULL ||
		    nsfb_set_geometry(layer_surf[i], w, h, fmt) == -1 ||
		    nsfb_init(layer_surf[i]) == -1) {
			layer_free();
			return false;
		}
	}
	layer_w = w;
	layer_h = h;
	return true;
}

static void layer_start_pass(int i)
{
	nsfb_bbox_t b;
	b.x0 = layer_area.x0; b.y0 = layer_area.y0;
	b.x1 = layer_area.x1; b.y1 = layer_area.y1;
	nsfb = layer_surf[i];
	nsfb_plot_set_clip(nsfb, &b);
	nsfb_plot_rectangle_fill(nsfb, &b, i == 0 ? 0xffffffff : 0xff000000);
}

/* one premultiplied sample of the layer at (fx, fy): a and c[4] 0..255 */
static inline bool layer_sample(float fx, float fy, int *a, int c[4])
{
	uint8_t *wp, *bp;
	int wl, bl, x0, y0, k, i;
	float ax, ay, wsum = 0, acc[4] = {0, 0, 0, 0}, aacc = 0;

	fx -= 0.5f;
	fy -= 0.5f;
	x0 = (int) floorf(fx);
	y0 = (int) floorf(fy);
	ax = fx - x0;
	ay = fy - y0;
	nsfb_get_buffer(layer_surf[0], &wp, &wl);
	nsfb_get_buffer(layer_surf[1], &bp, &bl);
	for (k = 0; k < 4; k++) {
		int sx = x0 + (k & 1), sy = y0 + (k >> 1);
		float wgt = ((k & 1) ? ax : 1 - ax) * ((k >> 1) ? ay : 1 - ay);
		const uint8_t *pw, *pb;
		int al;
		if (wgt <= 0)
			continue;
		if (sx < layer_area.x0 || sy < layer_area.y0 ||
		    sx >= layer_area.x1 || sy >= layer_area.y1) {
			wsum += wgt;	/* outside: transparent */
			continue;
		}
		pw = wp + sy * wl + sx * 4;
		pb = bp + sy * bl + sx * 4;
		/* coverage from the green channel difference */
		al = 255 - ((int) pw[1] - (int) pb[1]);
		if (al < 0) al = 0;
		if (al > 255) al = 255;
		aacc += wgt * al;
		for (i = 0; i < 4; i++)
			acc[i] += wgt * pb[i];
		wsum += wgt;
	}
	if (wsum <= 0 || aacc < 0.5f)
		return false;
	*a = (int) (aacc + 0.5f);
	for (i = 0; i < 4; i++)
		c[i] = (int) (acc[i] + 0.5f);
	return true;
}

/* composite the layer moved by (tx, ty) at an opacity: what sampling it at
 * pixel centres comes to, in integers */
static void layer_composite_plain(int tx, int ty, float op,
		int x0, int y0, int x1, int y1, uint8_t *dp, int dl)
{
	uint8_t *wp, *bp;
	int wl, bl, x, y, i;
	uint8_t fade[256];

	if (x0 < layer_area.x0 + tx) x0 = layer_area.x0 + tx;
	if (y0 < layer_area.y0 + ty) y0 = layer_area.y0 + ty;
	if (x1 > layer_area.x1 + tx) x1 = layer_area.x1 + tx;
	if (y1 > layer_area.y1 + ty) y1 = layer_area.y1 + ty;
	nsfb_get_buffer(layer_surf[0], &wp, &wl);
	nsfb_get_buffer(layer_surf[1], &bp, &bl);
	for (i = 0; i < 256; i++)
		fade[i] = op < 1 ? (int) (i * op) : i;
	for (y = y0; y < y1; y++) {
		const uint8_t *pw = wp + (y - ty) * wl + (x0 - tx) * 4;
		const uint8_t *pb = bp + (y - ty) * bl + (x0 - tx) * 4;
		uint8_t *d = dp + y * dl + x0 * 4;
		for (x = x0; x < x1; x++, pw += 4, pb += 4, d += 4) {
			int a = 255 - ((int) pw[1] - (int) pb[1]);
			if (a <= 0)
				continue;
			a = fade[a > 255 ? 255 : a];
			for (i = 0; i < 4; i++) {
				int v = fade[pb[i]] +
					(d[i] * (255 - a) + 127) / 255;
				d[i] = v > 255 ? 255 : v;
			}
		}
	}
}

/* DEBUG (fbstate): the transform layer state */
void framebuffer_debug_layer(char *buf, int len);
void framebuffer_debug_layer(char *buf, int len)
{
	snprintf(buf, len, "layer phase %d nsfb %s", layer_phase,
		 (layer_surf[0] != NULL && nsfb == layer_surf[0]) ? "LAYER0" :
		 (layer_surf[1] != NULL && nsfb == layer_surf[1]) ? "LAYER1" :
		 "screen");
}

/* exported: give the layer surfaces back (the card went out of sight) */
void framebuffer_layer_release(void)
{
	if (layer_phase == -1)
		layer_free();
}

static nserror
framebuffer_transform_layer(const struct redraw_context *ctx,
		const struct rect *area, const float *m, int phase)
{
	int w, h;
	enum nsfb_format_e fmt;

	if (phase == 0) {
		if (layer_phase != -1)
			return NSERROR_INVALID;
		nsfb_get_geometry(nsfb, &w, &h, &fmt);
		if ((fmt != NSFB_FMT_XRGB8888 && fmt != NSFB_FMT_XBGR8888 &&
		     fmt != NSFB_FMT_ARGB8888 && fmt != NSFB_FMT_ABGR8888) ||
		    !layer_ensure(w, h, fmt))
			return NSERROR_NOMEM;
		layer_area = *area;
		if (layer_area.x0 < 0) layer_area.x0 = 0;
		if (layer_area.y0 < 0) layer_area.y0 = 0;
		if (layer_area.x1 > w) layer_area.x1 = w;
		if (layer_area.y1 > h) layer_area.y1 = h;
		if (layer_area.x1 <= layer_area.x0 ||
		    layer_area.y1 <= layer_area.y0)
			return NSERROR_INVALID;
		layer_saved = nsfb;
		layer_phase = 0;
		layer_start_pass(0);
		return NSERROR_OK;
	}
	if (layer_phase == -1)
		return NSERROR_INVALID;
	if (phase == 1) {
		layer_phase = 1;
		layer_start_pass(1);
		return NSERROR_OK;
	}

	/* phase 2: composite */
	nsfb = layer_saved;
	layer_phase = -1;
	{
		float det = m[0] * m[3] - m[1] * m[2];
		float ia, ib, ic, id, op = m[6];
		int cx[4], cy[4], k, x, y, dx0, dy0, dx1, dy1, dl;
		uint8_t *dp;
		nsfb_bbox_t clip;

		if (fabsf(det) < 1e-6f || op <= 0)
			return NSERROR_OK;
		ia = m[3] / det; ib = -m[1] / det;
		ic = -m[2] / det; id = m[0] / det;
		/* the target box of the layer's area */
		for (k = 0; k < 4; k++) {
			float sx = (k & 1) ? layer_area.x1 : layer_area.x0;
			float sy = (k & 2) ? layer_area.y1 : layer_area.y0;
			cx[k] = (int) floorf(m[0] * sx + m[2] * sy + m[4]);
			cy[k] = (int) floorf(m[1] * sx + m[3] * sy + m[5]);
		}
		dx0 = dx1 = cx[0]; dy0 = dy1 = cy[0];
		for (k = 1; k < 4; k++) {
			if (cx[k] < dx0) dx0 = cx[k];
			if (cx[k] > dx1) dx1 = cx[k];
			if (cy[k] < dy0) dy0 = cy[k];
			if (cy[k] > dy1) dy1 = cy[k];
		}
		dx1 += 2; dy1 += 2;
		nsfb_plot_get_clip(nsfb, &clip);
		if (area != NULL) {
			if (clip.x0 < area->x0) clip.x0 = area->x0;
			if (clip.y0 < area->y0) clip.y0 = area->y0;
			if (clip.x1 > area->x1) clip.x1 = area->x1;
			if (clip.y1 > area->y1) clip.y1 = area->y1;
		}
		if (dx0 < clip.x0) dx0 = clip.x0;
		if (dy0 < clip.y0) dy0 = clip.y0;
		if (dx1 > clip.x1) dx1 = clip.x1;
		if (dy1 > clip.y1) dy1 = clip.y1;
		nsfb_get_buffer(nsfb, &dp, &dl);
		/* only faded or moved by whole pixels (most of it: opacity
		 * and its animations): each pixel is one of the layer's */
		if (m[0] == 1 && m[1] == 0 && m[2] == 0 && m[3] == 1 &&
		    m[4] == floorf(m[4]) && m[5] == floorf(m[5])) {
			layer_composite_plain((int) m[4], (int) m[5], op,
					dx0, dy0, dx1, dy1, dp, dl);
			return NSERROR_OK;
		}
		for (y = dy0; y < dy1; y++) {
			uint8_t *row = dp + y * dl;
			for (x = dx0; x < dx1; x++) {
				float px = x + 0.5f - m[4], py = y + 0.5f - m[5];
				float sx = ia * px + ic * py;
				float sy = ib * px + id * py;
				int a, c[4], i;
				uint8_t *d;
				if (!layer_sample(sx, sy, &a, c))
					continue;
				if (op < 1) {
					a = (int) (a * op);
					for (i = 0; i < 4; i++)
						c[i] = (int) (c[i] * op);
				}
				d = row + x * 4;
				for (i = 0; i < 4; i++) {
					int v = c[i] + (d[i] * (255 - a) + 127) / 255;
					d[i] = v > 255 ? 255 : v;
				}
			}
		}
	}
	return NSERROR_OK;
}

/** framebuffer plot operation table */
const struct plotter_table fb_plotters = {
	.clip = framebuffer_plot_clip,
	.arc = framebuffer_plot_arc,
	.disc = framebuffer_plot_disc,
	.line = framebuffer_plot_line,
	.rectangle = framebuffer_plot_rectangle,
	.polygon = framebuffer_plot_polygon,
	.path = framebuffer_plot_path,
	.bitmap = framebuffer_plot_bitmap,
	.text = framebuffer_plot_text,
	.option_knockout = true,
	.rounded_clip = framebuffer_rounded_clip,
	.transform_layer = framebuffer_transform_layer,
};


static bool framebuffer_format_from_bpp(int bpp, enum nsfb_format_e *fmt)
{
	switch (bpp) {
	case 32:
		*fmt = NSFB_FMT_XRGB8888;
		break;

	case 24:
		*fmt = NSFB_FMT_RGB888;
		break;

	case 16:
		*fmt = NSFB_FMT_RGB565;
		break;

	case 8:
		*fmt = NSFB_FMT_I8;
		break;

	case 4:
		*fmt = NSFB_FMT_I4;
		break;

	case 1:
		*fmt = NSFB_FMT_I1;
		break;

	default:
		NSLOG(netsurf, INFO, "Bad bits per pixel (%d)\n", bpp);
		return false;
	}

	return true;
}



nsfb_t *
framebuffer_initialise(const char *fename, int width, int height, int bpp)
{
    enum nsfb_type_e fbtype;
    enum nsfb_format_e fbfmt;

    /* bpp is a proxy for the framebuffer format */
    if (framebuffer_format_from_bpp(bpp, &fbfmt) == false) {
	return NULL;
    }

    fbtype = nsfb_type_from_name(fename);
    if (fbtype == NSFB_SURFACE_NONE) {
	NSLOG(netsurf, INFO,
              "The %s surface is not available from libnsfb\n", fename);
	return NULL;
    }

    nsfb = nsfb_new(fbtype);
    if (nsfb == NULL) {
	NSLOG(netsurf, INFO, "Unable to create %s fb surface\n", fename);
	return NULL;
    }

    if (nsfb_set_geometry(nsfb, width, height, fbfmt) == -1) {
	NSLOG(netsurf, INFO, "Unable to set surface geometry\n");
	nsfb_free(nsfb);
	return NULL;
    }

    /* On webOS no cursor image is ever set: the cursor then only
     * tracks the pointer position, which fbtk needs to route clicks.
     */
    nsfb_cursor_init(nsfb);

    if (nsfb_init(nsfb) == -1) {
	NSLOG(netsurf, INFO, "Unable to initialise nsfb surface\n");
	nsfb_free(nsfb);
	return NULL;
    }

    return nsfb;

}

bool
framebuffer_resize(nsfb_t *nsfb, int width, int height, int bpp)
{
    enum nsfb_format_e fbfmt;

    /* bpp is a proxy for the framebuffer format */
    if (framebuffer_format_from_bpp(bpp, &fbfmt) == false) {
	return false;
    }

    if (nsfb_set_geometry(nsfb, width, height, fbfmt) == -1) {
	NSLOG(netsurf, INFO, "Unable to change surface geometry\n");
	return false;
    }

    return true;

}

void
framebuffer_finalise(void)
{
    nsfb_free(nsfb);
}

bool
framebuffer_set_cursor(struct fbtk_bitmap *bm)
{
#ifdef __webos__
    /* touch screen: no pointer */
    (void)bm;
    return true;
#endif
    return nsfb_cursor_set(nsfb, (nsfb_colour_t *)bm->pixdata, bm->width, bm->height, bm->width, bm->hot_x, bm->hot_y);
}

nsfb_t *framebuffer_set_surface(nsfb_t *new_nsfb)
{
	nsfb_t *old_nsfb;
	old_nsfb = nsfb;
	nsfb = new_nsfb;
	return old_nsfb;
}
