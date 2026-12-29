/*
 * Copyright 2007-2008 James Bursa <bursa@users.sourceforge.net>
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

/**
 * \file
 * implementation of content for image/svg using libsvgtiny.
 */

#include <assert.h>
#include <ctype.h>
#include <limits.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>

#include <svgtiny.h>

#include "utils/messages.h"
#include "utils/utils.h"
#include "utils/nsurl.h"
#include "netsurf/plotters.h"
#include "netsurf/content.h"
#include "content/content_protected.h"
#include "content/content_factory.h"

#include "image/svg.h"

typedef struct svg_content {
	struct content base;

	struct svgtiny_diagram *diagram;

	int current_width;
	int current_height;

	float vb[4];	/**< the viewBox, or 0 0 and the natural size */
} svg_content;

/* exported, see svg.h */
const float *svg_redraw_view;



static nserror svg_create_svg_data(svg_content *c)
{
	c->diagram = svgtiny_create();
	if (c->diagram == NULL)
		goto no_memory;

	c->current_width = INT_MAX;
	c->current_height = INT_MAX;

	return NSERROR_OK;

no_memory:
	content_broadcast_error(&c->base, NSERROR_NOMEM, NULL);
	return NSERROR_NOMEM;
}


/**
 * Create a CONTENT_SVG.
 */

static nserror svg_create(const content_handler *handler,
		lwc_string *imime_type, const struct http_parameter *params,
		struct llcache_handle *llcache, const char *fallback_charset,
		bool quirks, struct content **c)
{
	svg_content *svg;
	nserror error;

	svg = calloc(1, sizeof(svg_content));
	if (svg == NULL)
		return NSERROR_NOMEM;

	error = content__init(&svg->base, handler, imime_type, params,
			llcache, fallback_charset, quirks);
	if (error != NSERROR_OK) {
		free(svg);
		return error;
	}

	error = svg_create_svg_data(svg);
	if (error != NSERROR_OK) {
		free(svg);
		return error;
	}

	*c = (struct content *) svg;

	return NSERROR_OK;
}



/**
 * Convert a CONTENT_SVG for display.
 */

/** find attribute `name` in the tag text s..e; its value, or NULL */
static const char *svg_tag_attr(const char *s, const char *e, const char *name,
		char *out, size_t outlen)
{
	size_t n = strlen(name);

	for (; s + n + 3 < e; s++) {
		if (!isspace((unsigned char) s[0]) ||
		    strncmp(s + 1, name, n) != 0)
			continue;
		const char *p = s + 1 + n;
		size_t i = 0;
		char q;
		while (p < e && isspace((unsigned char) *p))
			p++;
		if (p >= e || *p != '=')
			continue;
		p++;
		while (p < e && isspace((unsigned char) *p))
			p++;
		if (p >= e || (*p != '"' && *p != '\''))
			continue;
		q = *p++;
		while (p < e && *p != q && i + 1 < outlen)
			out[i++] = *p++;
		out[i] = '\0';
		return out;
	}
	return NULL;
}

/** an SVG length in px; 0 when there is none, or it is a percentage */
static float svg_tag_len(const char *v)
{
	char *end;
	float f;

	if (v == NULL)
		return 0;
	f = strtof(v, &end);
	if (end == v || f <= 0 || *end == '%')
		return 0;
	if (strncmp(end, "pt", 2) == 0) f *= 96.f / 72;
	else if (strncmp(end, "pc", 2) == 0) f *= 16;
	else if (strncmp(end, "mm", 2) == 0) f *= 96 / 25.4f;
	else if (strncmp(end, "cm", 2) == 0) f *= 96 / 2.54f;
	else if (strncmp(end, "in", 2) == 0) f *= 96;
	else if (strncmp(end, "em", 2) == 0) f *= 16;
	else if (strncmp(end, "ex", 2) == 0) f *= 8;
	return f;
}

/**
 * The image's natural size (SVG 2, 8.2 and css-images-3 5.1): its width
 * and height, one of them and the viewBox's ratio, or that ratio alone.
 */
static void svg_natural_size(struct content *c)
{
	size_t size;
	const char *s = (const char *) content__get_source_data(c, &size);
	const char *e = s + size, *t = NULL, *p;
	char v[96];
	float w, h, vb[4] = { 0, 0, 0, 0 };

	for (p = s; s != NULL && p + 5 < e; p++) {
		if (p[0] == '<' && strncmp(p + 1, "svg", 3) == 0 &&
		    (isspace((unsigned char) p[4]) || p[4] == '>')) {
			t = p;
			break;
		}
	}
	c->width = 300;
	c->height = 150;
	if (t == NULL)
		return;
	/* the end of the tag, not a > in a value */
	{
		char q = 0;
		for (p = t; p < e && (q != 0 || *p != '>'); p++) {
			if (q != 0) {
				if (*p == q)
					q = 0;
			} else if (*p == '"' || *p == '\'') {
				q = *p;
			}
		}
		e = p;
	}
	w = svg_tag_len(svg_tag_attr(t, e, "width", v, sizeof v));
	h = svg_tag_len(svg_tag_attr(t, e, "height", v, sizeof v));
	if (svg_tag_attr(t, e, "viewBox", v, sizeof v) != NULL) {
		char *q = v, *end;
		int i;
		for (i = 0; i < 4; i++) {
			while (*q == ',' || isspace((unsigned char) *q))
				q++;
			vb[i] = strtof(q, &end);
			if (end == q)
				break;
			q = end;
		}
		if (i < 4)
			vb[2] = vb[3] = 0;
	}
	if (vb[2] > 0 && vb[3] > 0) {
		if (w <= 0 && h <= 0) {
			w = 300;
			c->ratio_only = true;
		}
		if (w <= 0)
			w = h * vb[2] / vb[3];
		if (h <= 0)
			h = w * vb[3] / vb[2];
	}
	if (w > 0)
		c->width = w < 1 ? 1 : lroundf(w);
	if (h > 0)
		c->height = h < 1 ? 1 : lroundf(h);
	if (vb[2] <= 0 || vb[3] <= 0) {
		vb[0] = vb[1] = 0;
		vb[2] = c->width;
		vb[3] = c->height;
	}
	memcpy(((svg_content *) c)->vb, vb, sizeof vb);
}

static bool svg_convert(struct content *c)
{
	svg_natural_size(c);
	/*c->title = malloc(100);
	if (c->title)
		snprintf(c->title, 100, messages_get("svgTitle"),
				width, height, c->source_size);*/
	//c->size += ?;
	content_set_ready(c);
	content_set_done(c);
	/* Done: update status bar */
	content_set_status(c, "");

	return true;
}

/**
 * Reformat a CONTENT_SVG.
 */

static void svg_reformat(struct content *c, int width, int height)
{
	svg_content *svg = (svg_content *) c;
	const uint8_t *source_data;
	size_t source_size;

	assert(svg->diagram);

	/* Avoid reformats to same width/height as we already reformatted to */
	if (width != svg->current_width || height != svg->current_height) {
		source_data = content__get_source_data(c, &source_size);

		svgtiny_parse(svg->diagram,
			      (const char *)source_data,
			      source_size,
			      nsurl_access(content_get_url(c)),
			      width,
			      height);

		svg->current_width = width;
		svg->current_height = height;
	}

	/* (c->width and height stay the natural size) */
}


/**
 * Redraw a CONTENT_SVG.
 */

static bool svg_plot_shapes(struct svgtiny_diagram *diagram,
		const float transform[6], float pen, float scale,
		const struct redraw_context *ctx);

static bool
svg_redraw_internal(struct content *c,
		    int x,
		    int y,
		    int width,
		    int height,
		    const struct rect *clip,
		    const struct redraw_context *ctx,
		    float scale,
		    colour background_colour,
		    const struct content_redraw_data *data)
{
	svg_content *svg = (svg_content *) c;
	float transform[6];
	struct svgtiny_diagram *diagram = svg->diagram;

	assert(diagram);

	/* an image fitted into its viewport (viewBox) must be drawn in one of
	 * the shape it is parsed for; backgrounds are never reformatted */
	if (width > 0 && height > 0 && (diagram->width <= 0 ||
	    width != svg->current_width || height != svg->current_height) &&
	    (diagram->width <= 0 || fabsf((float) diagram->width * height -
			(float) diagram->height * width) >
			0.02f * diagram->height * width))
		svg_reformat(c, width, height);

	transform[0] = (float) width / (float) (diagram->width > 0 ? diagram->width : 1);
	transform[1] = 0;
	transform[2] = 0;
	transform[3] = (float) height / (float) (diagram->height > 0 ? diagram->height : 1);
	transform[4] = x;
	transform[5] = y;

	if (data != NULL && data->rotate != 0) {
		/* rotate about (rot_ox, rot_oy): p' = R (p - o) + o */
		float rad = data->rotate * 0.017453293f;
		float cs = cosf(rad), sn = sinf(rad);
		float ox = data->rot_ox, oy = data->rot_oy;
		float a = transform[0], b = transform[1];
		float cc = transform[2], d = transform[3];
		float e = transform[4] - ox, f = transform[5] - oy;
		/* snap quarter turns so lines stay crisp */
		if (fabsf(cs) < 1e-4f) cs = 0;
		if (fabsf(sn) < 1e-4f) sn = 0;
		transform[0] = cs * a - sn * b;
		transform[1] = sn * a + cs * b;
		transform[2] = cs * cc - sn * d;
		transform[3] = sn * cc + cs * d;
		transform[4] = cs * e - sn * f + ox;
		transform[5] = sn * e + cs * f + oy;
	}

	return svg_plot_shapes(diagram, transform, 1, scale, ctx);
}

/** draw every shape through a transform; strokes times \a pen */
/** a colour with an opacity: the top byte is how transparent it is */
static colour svg_colour(colour c, unsigned char alpha)
{
	if (c == NS_TRANSPARENT || alpha == 0)
		return NS_TRANSPARENT;
	if (alpha < 254)
		c |= (colour) (255 - alpha) << 24;
	return c;
}

/**
 * A shape's gradient for the plotter.
 *
 * \param g          the gradient, in the coordinates of the diagram
 * \param transform  from those to plot coordinates
 * \param alpha      the shape's opacity
 * \param out        filled in
 * \return out, or NULL if there is none or nothing would show
 */
static const struct plot_gradient *svg_gradient(
		const struct svgtiny_gradient *g, const float transform[6],
		unsigned char alpha, struct plot_gradient *out)
{
	const float *t = transform;
	float det, inv[6];
	unsigned int s = 0;
	int i;

	if (g == NULL || g->stop_count == 0)
		return NULL;
	det = t[0] * t[3] - t[1] * t[2];
	if (det == 0)
		return NULL;
	inv[0] = t[3] / det;
	inv[1] = -t[1] / det;
	inv[2] = -t[2] / det;
	inv[3] = t[0] / det;
	inv[4] = (t[2] * t[5] - t[3] * t[4]) / det;
	inv[5] = (t[1] * t[4] - t[0] * t[5]) / det;
	out->m[0] = g->m[0] * inv[0] + g->m[2] * inv[1];
	out->m[1] = g->m[1] * inv[0] + g->m[3] * inv[1];
	out->m[2] = g->m[0] * inv[2] + g->m[2] * inv[3];
	out->m[3] = g->m[1] * inv[2] + g->m[3] * inv[3];
	out->m[4] = g->m[0] * inv[4] + g->m[2] * inv[5] + g->m[4];
	out->m[5] = g->m[1] * inv[4] + g->m[3] * inv[5] + g->m[5];
	out->fx = g->fx;
	out->fy = g->fy;
	out->radial = g->radial;
	out->spread = g->spread;

	for (i = 0; i < PLOT_GRADIENT_STEPS; i++) {
		const float at = (float) i / (PLOT_GRADIENT_STEPS - 1);
		float k = 0;
		unsigned int e;
		/* the stops around: s before, e after */
		while (s + 1 < g->stop_count && g->stop[s + 1].offset <= at)
			s++;
		e = at < g->stop[s].offset || s + 1 == g->stop_count ?
				s : s + 1;
		if (e != s)
			k = (at - g->stop[s].offset) /
				(g->stop[e].offset - g->stop[s].offset);
#define MIX(part) (part(g->stop[s].color) + \
		k * ((int) part(g->stop[e].color) - (int) part(g->stop[s].color)))
		out->ramp[i] = (uint32_t) lroundf(MIX(svgtiny_RED)) |
			(uint32_t) lroundf(MIX(svgtiny_GREEN)) << 8 |
			(uint32_t) lroundf(MIX(svgtiny_BLUE)) << 16 |
			(uint32_t) lroundf(alpha * (g->stop[s].alpha + k *
				(g->stop[e].alpha - g->stop[s].alpha))) << 24;
#undef MIX
	}
	return out;
}

static bool svg_plot_shapes(struct svgtiny_diagram *diagram,
		const float transform[6], float pen, float scale,
		const struct redraw_context *ctx)
{
	struct plot_gradient fill, stroke;
	int px, py;
	unsigned int i;
	plot_font_style_t fstyle = *plot_style_font;
	plot_style_t pstyle;
	nserror res;

#define BGR(c) ((c) == svgtiny_TRANSPARENT ? NS_TRANSPARENT :		\
		((svgtiny_RED((c))) |					\
		 (svgtiny_GREEN((c)) << 8) |				\
		 (svgtiny_BLUE((c)) << 16)))

	for (i = 0; i != diagram->shape_count; i++) {
		if (diagram->shape[i].path) {
			pstyle.stroke_width = pen *
				plot_style_int_to_fixed(
					diagram->shape[i].stroke_width);
			pstyle.stroke_colour = svg_colour(
					BGR(diagram->shape[i].stroke),
					diagram->shape[i].stroke_alpha);
			pstyle.fill_colour = svg_colour(
					BGR(diagram->shape[i].fill),
					diagram->shape[i].fill_alpha);
			pstyle.fill_evenodd = diagram->shape[i].evenodd;
			pstyle.fill_gradient = svg_gradient(
					diagram->shape[i].fill_gradient,
					transform, diagram->shape[i].fill_alpha,
					&fill);
			pstyle.stroke_gradient = svg_gradient(
					diagram->shape[i].stroke_gradient,
					transform,
					diagram->shape[i].stroke_alpha,
					&stroke);
			res = ctx->plot->path(ctx,
					&pstyle,
					diagram->shape[i].path,
					diagram->shape[i].path_length,
					transform);
			if (res != NSERROR_OK) {
				return false;
			}

		} else if (diagram->shape[i].text) {
			px = transform[0] * diagram->shape[i].text_x +
				transform[2] * diagram->shape[i].text_y +
				transform[4];
			py = transform[1] * diagram->shape[i].text_x +
				transform[3] * diagram->shape[i].text_y +
				transform[5];

			fstyle.background = 0xffffff;
			fstyle.foreground = 0x000000;
			fstyle.size = (8 * PLOT_STYLE_SCALE) * scale;

			res = ctx->plot->text(ctx,
					      &fstyle,
					      px, py,
					      diagram->shape[i].text,
					      strlen(diagram->shape[i].text));
			if (res != NSERROR_OK) {
				return false;
			}
		}
	}

#undef BGR

	return true;
}


/**
 * Redraw a CONTENT_SVG.
 */

/* one part of the image, see svg_redraw_view, fitted into each tile */
static bool svg_redraw_part(struct content *c,
		struct content_redraw_data *data, const float *view,
		const struct rect *clip, const struct redraw_context *ctx)
{
	svg_content *svg = (svg_content *) c;
	int x, y, x0 = data->x, y0 = data->y, w = data->width, h = data->height;
	int x1, y1;
	float k = (float) w / view[2], kx, ky, dx, dy, t[6], tall = 1, wide = 1;
	bool ok = true;

	if (k * view[3] > h)
		k = h / view[3];
	if (svg->current_width != c->width || svg->current_height != c->height)
		svg_reformat(c, c->width, c->height);
	if (svg->diagram->width <= 0 || svg->diagram->height <= 0)
		return true;

	if (data->repeat_x)
		while (x0 > clip->x0)
			x0 -= w;
	if (data->repeat_y)
		while (y0 > clip->y0)
			y0 -= h;
	x1 = data->repeat_x ? clip->x1 : x0 + 1;
	y1 = data->repeat_y ? clip->y1 : y0 + 1;
	/* a slice of one unit repeated (the middle of a stretching frame):
	 * drawn once, as long as all of them */
	if (data->repeat_y && view[3] <= 1 && y1 > y0) {
		tall = (float) (y1 - y0) / h;
		h = y1 - y0;
	} else if (data->repeat_x && view[2] <= 1 && x1 > x0) {
		wide = (float) (x1 - x0) / w;
		w = x1 - x0;
	}
	kx = k * wide;
	ky = k * tall;
	dx = (w - view[2] * kx) / 2;
	dy = (h - view[3] * ky) / 2;
	t[0] = kx * svg->vb[2] / svg->diagram->width;
	t[1] = t[2] = 0;
	t[3] = ky * svg->vb[3] / svg->diagram->height;
	for (y = y0; ok && y < y1; y += h) {
		for (x = x0; ok && x < x1; x += w) {
			struct rect r = { x, y, x + w, y + h };
			if (r.x0 < clip->x0) r.x0 = clip->x0;
			if (r.y0 < clip->y0) r.y0 = clip->y0;
			if (r.x1 > clip->x1) r.x1 = clip->x1;
			if (r.y1 > clip->y1) r.y1 = clip->y1;
			if (r.x0 >= r.x1 || r.y0 >= r.y1)
				continue;
			ctx->plot->clip(ctx, &r);
			t[4] = x + dx + (svg->vb[0] - view[0]) * kx;
			t[5] = y + dy + (svg->vb[1] - view[1]) * ky;
			/* (strokes keep their width when stretched) */
			ok = svg_plot_shapes(svg->diagram, t,
					1 / sqrtf(wide * tall),
					data->scale, ctx);
		}
	}
	ctx->plot->clip(ctx, clip);
	return ok;
}

static bool svg_redraw(struct content *c, struct content_redraw_data *data,
		const struct rect *clip, const struct redraw_context *ctx)
{
	int x = data->x;
	int y = data->y;

	if ((data->width <= 0) && (data->height <= 0)) {
		/* No point trying to plot SVG if it does not occupy a valid
		 * area */
		return true;
	}
	if (svg_redraw_view != NULL && data->width > 0 && data->height > 0)
		return svg_redraw_part(c, data, svg_redraw_view, clip, ctx);

	if ((data->repeat_x == false) && (data->repeat_y == false)) {
		/* Simple case: SVG is not tiled */
		return svg_redraw_internal(c, x, y,
				data->width, data->height,
				clip, ctx, data->scale,
				data->background_colour, data);
	} else {
		/* Tiled redraw required.  SVG repeats to extents of clip
		 * rectangle, in x, y or both directions */
		int x0, y0, x1, y1;

		/* Find the redraw boundaries to loop within */
		x0 = x;
		if (data->repeat_x) {
			for (; x0 > clip->x0; x0 -= data->width);
			x1 = clip->x1;
		} else {
			x1 = x + 1;
		}
		y0 = y;
		if (data->repeat_y) {
			for (; y0 > clip->y0; y0 -= data->height);
			y1 = clip->y1;
		} else {
			y1 = y + 1;
		}

		/* Repeatedly plot the SVG across the area */
		for (y = y0; y < y1; y += data->height) {
			for (x = x0; x < x1; x += data->width) {
				if (!svg_redraw_internal(c, x, y,
						data->width, data->height,
						clip, ctx, data->scale,
						data->background_colour, NULL)) {
					return false;
				}
			}
		}
	}

	return true;
}


/**
 * Destroy a CONTENT_SVG and free all resources it owns.
 */

static void svg_destroy(struct content *c)
{
	svg_content *svg = (svg_content *) c;

	if (svg->diagram != NULL)
		svgtiny_free(svg->diagram);
}


static nserror svg_clone(const struct content *old, struct content **newc)
{
	svg_content *svg;
	nserror error;

	svg = calloc(1, sizeof(svg_content));
	if (svg == NULL)
		return NSERROR_NOMEM;

	error = content__clone(old, &svg->base);
	if (error != NSERROR_OK) {
		content_destroy(&svg->base);
		return error;
	}

	/* Simply replay create/convert */
	error = svg_create_svg_data(svg);
	if (error != NSERROR_OK) {
		content_destroy(&svg->base);
		return error;
	}

	if (old->status == CONTENT_STATUS_READY ||
			old->status == CONTENT_STATUS_DONE) {
		if (svg_convert(&svg->base) == false) {
			content_destroy(&svg->base);
			return NSERROR_CLONE_FAILED;
		}
	}

	*newc = (struct content *) svg;

	return NSERROR_OK;
}

static content_type svg_content_type(void)
{
	return CONTENT_IMAGE;
}

static const content_handler svg_content_handler = {
	.create = svg_create,
	.data_complete = svg_convert,
	.reformat = svg_reformat,
	.destroy = svg_destroy,
	.redraw = svg_redraw,
	.clone = svg_clone,
	.type = svg_content_type,
	.no_share = true
};

static const char *svg_types[] = {
	"image/svg",
	"image/svg+xml"
};


CONTENT_FACTORY_REGISTER_TYPES(svg, svg_types, svg_content_handler);
