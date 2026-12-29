/*
 * This file is part of Libsvgtiny
 * Licensed under the MIT License,
 *                http://opensource.org/licenses/mit-license.php
 * Copyright 2008 James Bursa <james@semichrome.net>
 */

#include <assert.h>
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "svgtiny.h"
#include "svgtiny_internal.h"

#undef GRADIENT_DEBUG

static svgtiny_code svgtiny_parse_linear_gradient(dom_element *linear,
		struct svgtiny_parse_state_gradient *grad,
		struct svgtiny_parse_state *state, bool radial);
static float svgtiny_parse_gradient_offset(const char *s);
static void svgtiny_path_bbox(const float *p, unsigned int n,
		float *x0, float *y0, float *x1, float *y1);
static void svgtiny_invert_matrix(float *m, float *inv);

/* out = a after b */
static void svgtiny_multiply(const float *a, const float *b, float *out)
{
	out[0] = a[0] * b[0] + a[2] * b[1];
	out[1] = a[1] * b[0] + a[3] * b[1];
	out[2] = a[0] * b[2] + a[2] * b[3];
	out[3] = a[1] * b[2] + a[3] * b[3];
	out[4] = a[0] * b[4] + a[2] * b[5] + a[4];
	out[5] = a[1] * b[4] + a[3] * b[5] + a[5];
}


/** Set where a gradient goes to what it is when not said */
void svgtiny_grad_defaults(struct svgtiny_parse_state_gradient *grad,
		struct svgtiny_parse_state *state, bool radial)
{
	dom_string *half = state->interned_fifty_percent;
	dom_string *zero = state->interned_zero_percent;

#define SET(which, value) do { dom_string *v = (value);			\
		if (v != NULL)						\
			dom_string_ref(v);				\
		if (grad->gradient_##which != NULL)			\
			dom_string_unref(grad->gradient_##which);	\
		grad->gradient_##which = v; } while (0)
	SET(x1, radial ? half : zero);
	SET(y1, radial ? half : zero);
	SET(x2, radial ? half : state->interned_hundred_percent);
	SET(y2, zero);
	SET(fx, NULL);
	SET(fy, NULL);
#undef SET
	grad->radial = radial;
}


/**
 * Find a gradient by id and parse it.
 */

void svgtiny_find_gradient(const char *id,
		struct svgtiny_parse_state_gradient *grad,
		struct svgtiny_parse_state *state)
{
	dom_element *gradient;
	dom_string *id_str, *name;
	dom_exception exc;

	#ifdef GRADIENT_DEBUG
	fprintf(stderr, "svgtiny_find_gradient: id \"%s\"\n", id);
	#endif

	grad->linear_gradient_stop_count = 0;
	svgtiny_grad_defaults(grad, state, false);
	grad->spread = 0;
	grad->gradient_user_space_on_use = false;
	grad->gradient_transform.a = 1;
	grad->gradient_transform.b = 0;
	grad->gradient_transform.c = 0;
	grad->gradient_transform.d = 1;
	grad->gradient_transform.e = 0;
	grad->gradient_transform.f = 0;
	
	exc = dom_string_create_interned((const uint8_t *) id,
			strlen(id), &id_str);
	if (exc != DOM_NO_ERR)
		return;
	
	exc = dom_document_get_element_by_id(state->document, id_str,
					     &gradient);
	dom_string_unref(id_str);
	if (exc != DOM_NO_ERR || gradient == NULL) {
		#ifdef GRADIENT_DEBUG
		fprintf(stderr, "gradient \"%s\" not found\n", id);
		#endif
		return;
	}
	
	exc = dom_node_get_node_name(gradient, &name);
	if (exc != DOM_NO_ERR) {
		dom_node_unref(gradient);
		return;
	}
	
	if (dom_string_isequal(name, state->interned_linearGradient))
		svgtiny_parse_linear_gradient(gradient, grad, state, false);
	else if (dom_string_isequal(name, state->interned_radialGradient))
		svgtiny_parse_linear_gradient(gradient, grad, state, true);
	
	dom_node_unref(gradient);
	dom_string_unref(name);

	#ifdef GRADIENT_DEBUG
	fprintf(stderr, "linear_gradient_stop_count %i\n",
			grad->linear_gradient_stop_count);
	#endif
}


/**
 * Parse a <linearGradient> or <radialGradient> element node.
 *
 * http://www.w3.org/TR/SVG11/pservers#LinearGradients
 */

svgtiny_code svgtiny_parse_linear_gradient(dom_element *linear,
		struct svgtiny_parse_state_gradient *grad,
		struct svgtiny_parse_state *state, bool radial)
{
	unsigned int i = 0;
	dom_string *attr;
	dom_exception exc;
	dom_nodelist *stops;
	
	exc = dom_element_get_attribute(linear, state->interned_href, &attr);
	if (exc == DOM_NO_ERR && attr != NULL) {
		if (dom_string_data(attr)[0] == (uint8_t) '#') {
			char *s = strndup(dom_string_data(attr) + 1,
					  dom_string_byte_length(attr) - 1);
			svgtiny_find_gradient(s, grad, state);
			free(s);
		}
		dom_string_unref(attr);
	}

	/* (its colours can be those of one of the other kind) */
	if (grad->radial != radial)
		svgtiny_grad_defaults(grad, state, radial);

#define GET(which, name) do {						\
		exc = dom_element_get_attribute(linear, 		\
				state->interned_##name, &attr);		\
		if (exc == DOM_NO_ERR && attr != NULL) {		\
			if (grad->gradient_##which != NULL)		\
				dom_string_unref(grad->gradient_##which); \
			grad->gradient_##which = attr;			\
			attr = NULL;					\
		}							\
	} while (0)
	if (radial) {
		GET(x1, cx);
		GET(y1, cy);
		GET(x2, r);
		GET(fx, fx);
		GET(fy, fy);
	} else {
		GET(x1, x1);
		GET(y1, y1);
		GET(x2, x2);
		GET(y2, y2);
	}
#undef GET

	exc = dom_element_get_attribute(linear, state->interned_spreadMethod,
					&attr);
	if (exc == DOM_NO_ERR && attr != NULL) {
		grad->spread = dom_string_isequal(attr,
				state->interned_reflect) ? 1 :
				dom_string_isequal(attr,
				state->interned_repeat) ? 2 : 0;
		dom_string_unref(attr);
	}

	exc = dom_element_get_attribute(linear, state->interned_gradientUnits,
					&attr);
	if (exc == DOM_NO_ERR && attr != NULL) {
		grad->gradient_user_space_on_use = 
			dom_string_isequal(attr,
					   state->interned_userSpaceOnUse);
		dom_string_unref(attr);
	}
	
	exc = dom_element_get_attribute(linear,
					state->interned_gradientTransform,
					&attr);
	if (exc == DOM_NO_ERR && attr != NULL) {
		float a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
		char *s = strndup(dom_string_data(attr),
				  dom_string_byte_length(attr));
		if (s == NULL) {
			dom_string_unref(attr);
			return svgtiny_OUT_OF_MEMORY;
		}
		svgtiny_parse_transform(s, &a, &b, &c, &d, &e, &f);
		free(s);
		#ifdef GRADIENT_DEBUG
		fprintf(stderr, "transform %g %g %g %g %g %g\n",
			a, b, c, d, e, f);
		#endif
		grad->gradient_transform.a = a;
		grad->gradient_transform.b = b;
		grad->gradient_transform.c = c;
		grad->gradient_transform.d = d;
		grad->gradient_transform.e = e;
		grad->gradient_transform.f = f;
		dom_string_unref(attr);
        }
	
	exc = dom_element_get_elements_by_tag_name(linear,
						   state->interned_stop,
						   &stops);
	if (exc == DOM_NO_ERR && stops != NULL) {
		uint32_t listlen, stopnr;
		exc = dom_nodelist_get_length(stops, &listlen);
		if (exc != DOM_NO_ERR) {
			dom_nodelist_unref(stops);
			goto no_more_stops;
		}
		
		for (stopnr = 0; stopnr < listlen; ++stopnr) {
			dom_element *stop;
			float offset = 0, alpha = 1;
			svgtiny_colour color = svgtiny_RGB(0, 0, 0);
			exc = dom_nodelist_item(stops, stopnr,
						(dom_node **) (void *) &stop);
			if (exc != DOM_NO_ERR)
				continue;
			exc = dom_element_get_attribute(stop,
							state->interned_offset,
							&attr);
			if (exc == DOM_NO_ERR && attr != NULL) {
				char *s = strndup(dom_string_data(attr),
						  dom_string_byte_length(attr));
				offset = svgtiny_parse_gradient_offset(s);
				free(s);
				dom_string_unref(attr);
			}
			exc = dom_element_get_attribute(stop,
							state->interned_stop_color,
							&attr);
			if (exc == DOM_NO_ERR && attr != NULL) {
				svgtiny_parse_color(attr, &color, NULL, state);
				dom_string_unref(attr);
			}
			exc = dom_element_get_attribute(stop,
							state->interned_stop_opacity,
							&attr);
			if (exc == DOM_NO_ERR && attr != NULL) {
				alpha = svgtiny_parse_gradient_offset(
						dom_string_data(attr));
				dom_string_unref(attr);
			}
			exc = dom_element_get_attribute(stop,
							state->interned_style,
							&attr);
			if (exc == DOM_NO_ERR && attr != NULL) {
				char *content = strndup(dom_string_data(attr),
							dom_string_byte_length(attr));
				const char *s;
				dom_string *value;
				if ((s = strstr(content, "stop-color:"))) {
					s += 11;
					while (*s == ' ')
						s++;
					exc = dom_string_create_interned(
						(const uint8_t *) s,
						strcspn(s, "; "),
						&value);
					if (exc == DOM_NO_ERR &&
					    value != NULL) {
						svgtiny_parse_color(value,
								    &color,
								    NULL,
								    state);
						dom_string_unref(value);
					}
				}
				if ((s = strstr(content, "stop-opacity:")))
					alpha = atof(s + 13);
				free(content);
				dom_string_unref(attr);
			}
			if (offset != -1 && color != svgtiny_TRANSPARENT) {
				#ifdef GRADIENT_DEBUG
				fprintf(stderr, "stop %g %x\n", offset, color);
				#endif
				grad->gradient_stop[i].offset = offset;
				grad->gradient_stop[i].color = color;
				grad->gradient_stop[i].alpha =
						alpha < 0 || alpha > 1 ? 1 : alpha;
				i++;
			}
			dom_node_unref(stop);
			if (i == svgtiny_MAX_STOPS)
				break;
		}
		
		dom_nodelist_unref(stops);
	}
no_more_stops:
	if (i > 0)
		grad->linear_gradient_stop_count = i;

	return svgtiny_OK;
}


float svgtiny_parse_gradient_offset(const char *s)
{
	int num_length = strspn(s, "0123456789+-.");
	const char *unit = s + num_length;
	float n = atof((const char *) s);

	if (unit[0] == 0)
		;
	else if (unit[0] == '%')
		n /= 100.0;
	else
		return -1;

	if (n < 0)
		n = 0;
	if (1 < n)
		n = 1;
	return n;
}


/**
 * The gradient for a path, in the coordinates the path will have once it is
 * transformed.
 *
 * \param p, n   the path, as given in the document
 * \param flat   set to the one colour there is if this returns NULL
 */
struct svgtiny_gradient *svgtiny_make_gradient(const float *p, unsigned int n,
		const struct svgtiny_parse_state_gradient *grad,
		struct svgtiny_parse_state *state, svgtiny_colour *flat)
{
	struct svgtiny_gradient *g;
	/* maps, first to last: the gradient's own transform, to the path's
	 * box, and the current matrix; each [a b c d e f] */
	float m[6], box[6] = { 1, 0, 0, 1, 0, 0 }, t[6], inv[6];
	float x1, y1, x2, y2, fx, fy, w = 1, h = 1;
	unsigned int i;

	*flat = grad->gradient_stop[grad->linear_gradient_stop_count - 1].color;
	if (grad->gradient_user_space_on_use) {
		w = state->viewport_width;
		h = state->viewport_height;
	} else {
		float x0, y0, bx1, by1;
		if (n < 3)
			return NULL;
		svgtiny_path_bbox(p, n, &x0, &y0, &bx1, &by1);
		box[0] = bx1 - x0;
		box[3] = by1 - y0;
		box[4] = x0;
		box[5] = y0;
		if (!(box[0] > 0) || !(box[3] > 0)) {
			/* (SVG 2, 14.2.2: nothing is painted) */
			*flat = svgtiny_TRANSPARENT;
			return NULL;
		}
	}
	/* (percentages are worked out in full, whatever the size is) */
#define LENGTH(s, size) (strchr(dom_string_data(s), '%') != NULL ? 	\
		atof(dom_string_data(s)) / 100 * (size) :		\
		svgtiny_parse_length((s), 0, *state))
	x1 = LENGTH(grad->gradient_x1, w);
	y1 = LENGTH(grad->gradient_y1, h);
	x2 = LENGTH(grad->gradient_x2, grad->radial ?
			sqrtf((w * w + h * h) / 2) : w);
	y2 = grad->radial ? 0 : LENGTH(grad->gradient_y2, h);
	fx = grad->gradient_fx != NULL ? LENGTH(grad->gradient_fx, w) : x1;
	fy = grad->gradient_fy != NULL ? LENGTH(grad->gradient_fy, h) : y1;
#undef LENGTH

	/* one more, from where the offsets are simple */
	if (grad->radial) {
		if (!(x2 > 0))
			return NULL;
		t[0] = t[3] = x2;
		t[1] = t[2] = 0;
		fx = (fx - x1) / x2;
		fy = (fy - y1) / x2;
		/* the focus is kept inside the circle */
		if (fx * fx + fy * fy > 0.98f) {
			float k = 0.99f / sqrtf(fx * fx + fy * fy);
			fx *= k;
			fy *= k;
		}
	} else {
		if (x1 == x2 && y1 == y2)
			return NULL;
		t[0] = x2 - x1;
		t[1] = y2 - y1;
		t[2] = -t[1];
		t[3] = t[0];
		fx = fy = 0;
	}
	t[4] = x1;
	t[5] = y1;
	svgtiny_multiply(&grad->gradient_transform.a, t, m);
	svgtiny_multiply(box, m, t);
	svgtiny_multiply(&state->ctm.a, t, m);
	if (!(fabsf(m[0] * m[3] - m[1] * m[2]) > 1e-12f))
		return NULL;
	svgtiny_invert_matrix(m, inv);

	g = malloc(sizeof(*g));
	if (g == NULL)
		return NULL;
	memcpy(g->m, inv, sizeof(g->m));
	g->fx = fx;
	g->fy = fy;
	g->radial = grad->radial;
	g->spread = grad->spread;
	g->stop_count = grad->linear_gradient_stop_count;
	for (i = 0; i < g->stop_count; i++) {
		float at = grad->gradient_stop[i].offset;
		/* each is at least where the one before is */
		if (i > 0 && at < g->stop[i - 1].offset)
			at = g->stop[i - 1].offset;
		g->stop[i].offset = at;
		g->stop[i].color = grad->gradient_stop[i].color;
		g->stop[i].alpha = grad->gradient_stop[i].alpha;
	}
	return g;
}


/**
 * Get the bounding box of path.
 */

static void svgtiny_path_bbox(const float *p, unsigned int n,
		float *x0, float *y0, float *x1, float *y1)
{
	unsigned int j;

	*x0 = *x1 = p[1];
	*y0 = *y1 = p[2];

	for (j = 0; j != n; ) {
		unsigned int points = 0;
		unsigned int k;
		switch ((int) p[j]) {
		case svgtiny_PATH_MOVE:
		case svgtiny_PATH_LINE:
			points = 1;
			break;
		case svgtiny_PATH_CLOSE:
			points = 0;
			break;
		case svgtiny_PATH_BEZIER:
			points = 3;
			break;
		default:
			assert(0);
		}
		j++;
		for (k = 0; k != points; k++) {
			float x = p[j], y = p[j + 1];
			if (x < *x0)
				*x0 = x;
			else if (*x1 < x)
				*x1 = x;
			if (y < *y0)
				*y0 = y;
			else if (*y1 < y)
				*y1 = y;
			j += 2;
		}
	}
}


/**
 * Invert a transformation matrix.
 */
void svgtiny_invert_matrix(float *m, float *inv)
{
	float determinant = m[0]*m[3] - m[1]*m[2];
	inv[0] = m[3] / determinant;
	inv[1] = -m[1] / determinant;
	inv[2] = -m[2] / determinant;
	inv[3] = m[0] / determinant;
	inv[4] = (m[2]*m[5] - m[3]*m[4]) / determinant;
	inv[5] = (m[1]*m[4] - m[0]*m[5]) / determinant;
}

