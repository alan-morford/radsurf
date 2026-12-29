/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 *
 * CSS Color 4/5 functions, converted to 8 bit sRGB while parsing:
 * rgb() and hsl() in the space separated and comma forms, hwb(), lab(),
 * lch(), oklab(), oklch(), color(), color-mix() and light-dark() (the
 * light side: this is a light mode browser).
 *
 * Colours outside sRGB are clipped per channel; there is no colour
 * management. Not handled (the declaration is dropped, so an earlier
 * fallback applies): relative colours ("from ...") and currentColor inside
 * color-mix(), whose value is not known at parse time.
 */

#include <libcss/computed.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "stylesheet.h"
#include "bytecode/bytecode.h"
#include "bytecode/opcodes.h"
#include "parse/properties/utils.h"

/* after the libcss headers, which have an INFINITY of their own */
#include <math.h>

#define NEST_MAX 8

typedef struct { double c[3], a; } col;

enum space { SP_SRGB, SP_LINEAR, SP_HSL, SP_HWB, SP_LAB, SP_LCH, SP_OKLAB,
	SP_OKLCH, SP_XYZ65, SP_XYZ50, SP_P3, SP_NONE };

static double clamp01(double v)
{
	return !(v > 0) ? 0 : v > 1 ? 1 : v;	/* NaN gives 0 */
}

static bool is_name(const css_token *t, const char *name)
{
	size_t l = strlen(name);
	return t != NULL && t->idata != NULL &&
		lwc_string_length(t->idata) == l &&
		strncasecmp(lwc_string_data(t->idata), name, l) == 0;
}

static bool is_ident(const css_token *t, const char *name)
{
	return t != NULL && t->type == CSS_TOKEN_IDENT && is_name(t, name);
}

/* ---- colour spaces --------------------------------------------------- */

static double to_linear(double v)
{
	double s = v < 0 ? -1 : 1;
	v = fabs(v);
	return s * (v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4));
}

static double to_gamma(double v)
{
	double s = v < 0 ? -1 : 1;
	v = fabs(v);
	return s * (v <= 0.0031308 ? v * 12.92 :
			1.055 * pow(v, 1 / 2.4) - 0.055);
}

static void mul(const double m[9], double c[3])
{
	double x = c[0], y = c[1], z = c[2];
	int i;
	for (i = 0; i < 3; i++)
		c[i] = m[i * 3] * x + m[i * 3 + 1] * y + m[i * 3 + 2] * z;
}

static const double rgb_xyz[9] = {
	0.4123907993, 0.3575843394, 0.1804807884,
	0.2126390059, 0.7151686788, 0.0721923154,
	0.0193308187, 0.1191947798, 0.9505321522 };
static const double xyz_rgb[9] = {
	3.2409699419, -1.5373831776, -0.4986107603,
	-0.9692436363, 1.8759675015, 0.0415550574,
	0.0556300797, -0.2039769589, 1.0569715142 };
static const double d50_d65[9] = {
	0.9554734528, -0.0230985369, 0.0632593087,
	-0.0283697070, 1.0099954580, 0.0210413990,
	0.0123140016, -0.0205076964, 1.3303659366 };
static const double d65_d50[9] = {
	1.0479298209, 0.0229467934, -0.0501922295,
	0.0296278157, 0.9904344846, -0.0170738250,
	-0.0092430581, 0.0150551913, 0.7518742814 };
static const double p3_xyz[9] = {
	0.4865709486, 0.2656676932, 0.1982172852,
	0.2289745641, 0.6917385218, 0.0792869141,
	0.0, 0.0451133819, 1.0439443689 };
static const double white50[3] = { 0.9642956764, 1.0, 0.8251046025 };

static double hue_rgb(double p, double q, double h)
{
	h -= floor(h);
	if (h < 1.0 / 6)
		return p + (q - p) * 6 * h;
	if (h < 0.5)
		return q;
	if (h < 2.0 / 3)
		return p + (q - p) * (2.0 / 3 - h) * 6;
	return p;
}

static void hsl_rgb(double c[3])
{
	double h = c[0] / 360, s = clamp01(c[1]), l = clamp01(c[2]);
	double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
	c[0] = hue_rgb(p, q, h + 1.0 / 3);
	c[1] = hue_rgb(p, q, h);
	c[2] = hue_rgb(p, q, h - 1.0 / 3);
}

static void polar_rect(double c[3])
{
	double r = c[1] < 0 ? 0 : c[1], h = c[2] * M_PI / 180;
	c[1] = r * cos(h);
	c[2] = r * sin(h);
}

static void rect_polar(double c[3])
{
	double a = c[1], b = c[2], h = atan2(b, a) * 180 / M_PI;
	c[1] = sqrt(a * a + b * b);
	c[2] = h < 0 ? h + 360 : h;
}

/* to gamma encoded sRGB, not clipped */
static void to_srgb(enum space sp, double c[3])
{
	int i;

	switch (sp) {
	case SP_HSL:
		hsl_rgb(c);
		return;
	case SP_HWB: {
		double w = clamp01(c[1]), b = clamp01(c[2]);
		if (w + b >= 1) {
			c[0] = c[1] = c[2] = w / (w + b);
			return;
		}
		c[1] = 1;
		c[2] = 0.5;
		hsl_rgb(c);
		for (i = 0; i < 3; i++)
			c[i] = c[i] * (1 - w - b) + w;
		return;
	}
	case SP_OKLCH:
		polar_rect(c);
		/* fall through */
	case SP_OKLAB: {
		double l = c[0] + 0.3963377774 * c[1] + 0.2158037573 * c[2];
		double m = c[0] - 0.1055613458 * c[1] - 0.0638541728 * c[2];
		double s = c[0] - 0.0894841775 * c[1] - 1.2914855480 * c[2];
		l = l * l * l;
		m = m * m * m;
		s = s * s * s;
		c[0] = 4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s;
		c[1] = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s;
		c[2] = -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s;
		break;
	}
	case SP_LCH:
		polar_rect(c);
		/* fall through */
	case SP_LAB: {
		double f[3];
		f[1] = (c[0] + 16) / 116;
		f[0] = f[1] + c[1] / 500;
		f[2] = f[1] - c[2] / 200;
		for (i = 0; i < 3; i++)
			c[i] = white50[i] * (f[i] > 6.0 / 29 ?
				f[i] * f[i] * f[i] :
				(116 * f[i] - 16) * 27 / 24389);
	}
		/* fall through */
	case SP_XYZ50:
		mul(d50_d65, c);
		/* fall through */
	case SP_XYZ65:
		mul(xyz_rgb, c);
		break;
	case SP_P3:
		for (i = 0; i < 3; i++)
			c[i] = to_linear(c[i]);
		mul(p3_xyz, c);
		mul(xyz_rgb, c);
		break;
	case SP_LINEAR:
		break;
	default:
		return;
	}
	for (i = 0; i < 3; i++)
		c[i] = to_gamma(c[i]);
}

/* from gamma encoded sRGB, for color-mix() */
static void from_srgb(enum space sp, double c[3])
{
	int i;

	if (sp == SP_SRGB)
		return;
	if (sp == SP_HSL || sp == SP_HWB) {
		double r = c[0], g = c[1], b = c[2];
		double mx = fmax(r, fmax(g, b)), mn = fmin(r, fmin(g, b));
		double d = mx - mn, h = 0, l = (mx + mn) / 2;
		if (d > 0) {
			if (mx == r)
				h = (g - b) / d + (g < b ? 6 : 0);
			else if (mx == g)
				h = (b - r) / d + 2;
			else
				h = (r - g) / d + 4;
		}
		c[0] = h * 60;
		if (sp == SP_HWB) {
			c[1] = mn;
			c[2] = 1 - mx;
		} else {
			c[1] = d > 0 ? d / (1 - fabs(2 * l - 1)) : 0;
			c[2] = l;
		}
		return;
	}
	for (i = 0; i < 3; i++)
		c[i] = to_linear(c[i]);
	if (sp == SP_OKLAB || sp == SP_OKLCH) {
		double l = cbrt(0.4122214708 * c[0] + 0.5363325363 * c[1] +
				0.0514459929 * c[2]);
		double m = cbrt(0.2119034982 * c[0] + 0.6806995451 * c[1] +
				0.1073969566 * c[2]);
		double s = cbrt(0.0883024619 * c[0] + 0.2817188376 * c[1] +
				0.6299787005 * c[2]);
		c[0] = 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s;
		c[1] = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s;
		c[2] = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s;
	} else if (sp != SP_LINEAR) {
		mul(rgb_xyz, c);
		if (sp != SP_XYZ65)
			mul(d65_d50, c);
		if (sp == SP_LAB || sp == SP_LCH) {
			double f[3];
			for (i = 0; i < 3; i++) {
				double t = c[i] / white50[i];
				f[i] = t > 216.0 / 24389 ? cbrt(t) :
					(t * 24389 / 27 + 16) / 116;
			}
			c[0] = 116 * f[1] - 16;
			c[1] = 500 * (f[0] - f[1]);
			c[2] = 200 * (f[1] - f[2]);
		}
	}
	if (sp == SP_LCH || sp == SP_OKLCH)
		rect_polar(c);
}

static enum space space_of(const css_token *t)
{
	static const struct { const char *n; enum space s; } names[] = {
		{ "srgb", SP_SRGB }, { "srgb-linear", SP_LINEAR },
		{ "hsl", SP_HSL }, { "hwb", SP_HWB }, { "lab", SP_LAB },
		{ "lch", SP_LCH }, { "oklab", SP_OKLAB },
		{ "oklch", SP_OKLCH }, { "xyz", SP_XYZ65 },
		{ "xyz-d65", SP_XYZ65 }, { "xyz-d50", SP_XYZ50 },
		{ "display-p3", SP_P3 } };
	size_t i;

	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (is_name(t, names[i].n))
			return names[i].s;
	return SP_NONE;
}

/* ---- parsing --------------------------------------------------------- */

static const css_token *next(const parserutils_vector *v, int32_t *ctx)
{
	consumeWhitespace(v, ctx);
	return parserutils_vector_iterate(v, ctx);
}

static const css_token *look(const parserutils_vector *v, int32_t *ctx)
{
	consumeWhitespace(v, ctx);
	return parserutils_vector_peek(v, *ctx);
}

/* one component: percentages scale to pct, hues become degrees */
static bool component(const css_token *t, double pct, bool hue, double *out)
{
	char buf[48], *end;
	size_t l;
	double d;

	if (is_ident(t, "none")) {
		*out = 0;
		return true;
	}
	if (t == NULL || (t->type != CSS_TOKEN_NUMBER &&
			t->type != CSS_TOKEN_PERCENTAGE &&
			t->type != CSS_TOKEN_DIMENSION))
		return false;
	l = lwc_string_length(t->idata);
	if (l >= sizeof(buf))
		return false;
	memcpy(buf, lwc_string_data(t->idata), l);
	buf[l] = '\0';
	d = strtod(buf, &end);
	if (end == buf || d != d || fabs(d) > 1e9)
		return false;
	if (t->type == CSS_TOKEN_PERCENTAGE) {
		if (hue)
			return false;
		d = d / 100 * pct;
	} else if (t->type == CSS_TOKEN_DIMENSION) {
		if (!hue)
			return false;
		if (strcasecmp(end, "deg") == 0)
			;
		else if (strcasecmp(end, "turn") == 0)
			d *= 360;
		else if (strcasecmp(end, "rad") == 0)
			d *= 180 / M_PI;
		else if (strcasecmp(end, "grad") == 0)
			d *= 0.9;
		else
			return false;
	}
	*out = d;
	return true;
}

static uint32_t pack(const col *k)
{
	uint32_t out = (uint32_t)(clamp01(k->a) * 255 + 0.5);
	int i;
	for (i = 0; i < 3; i++)
		out = out << 8 | (uint32_t)(clamp01(k->c[i]) * 255 + 0.5);
	return out;
}

/* "a b c [/ alpha])", or with commas where the syntax is an old one */
static bool channels(const parserutils_vector *v, int32_t *ctx,
		const double pct[3], int hue, bool legacy, col *k)
{
	const css_token *t;
	bool commas = false;
	int i;

	k->a = 1;
	for (i = 0; i < 3; i++) {
		t = next(v, ctx);
		/* hsl() with commas: only percentages after the hue */
		if (i > 0 && commas && hue == 0 && t != NULL &&
				t->type == CSS_TOKEN_NUMBER)
			return false;
		if (!component(t, pct[i], i == hue, &k->c[i]))
			return false;
		t = look(v, ctx);
		if (t == NULL)
			return false;
		if (i == 0)
			commas = legacy && tokenIsChar(t, ',');
		if (i < 2 && commas) {
			if (!tokenIsChar(t, ','))
				return false;
			next(v, ctx);
		}
	}
	t = next(v, ctx);
	if (tokenIsChar(t, commas ? ',' : '/')) {
		if (!component(next(v, ctx), 1, false, &k->a))
			return false;
		t = next(v, ctx);
	}
	return t != NULL && tokenIsChar(t, ')');
}

/* [ <colour> && <percentage>? ]; *pc is -1 when not given */
static bool mix_part(css_language *c, const parserutils_vector *v,
		int32_t *ctx, col *k, double *pc)
{
	const css_token *t = look(v, ctx);
	uint16_t value = 0;
	uint32_t rgb = 0;
	int i;

	*pc = -1;
	if (t != NULL && t->type == CSS_TOKEN_PERCENTAGE) {
		if (!component(next(v, ctx), 1, false, pc))
			return false;
		consumeWhitespace(v, ctx);
	}
	if (css__parse_colour_specifier(c, v, ctx, &value, &rgb) != CSS_OK)
		return false;
	if (value == COLOR_CURRENT_COLOR)
		return false;
	if (value == COLOR_TRANSPARENT)
		rgb = 0;
	t = look(v, ctx);
	if (*pc < 0 && t != NULL && t->type == CSS_TOKEN_PERCENTAGE &&
	    !component(next(v, ctx), 1, false, pc))
		return false;
	if (*pc != -1 && (*pc < 0 || *pc > 1))
		return false;
	k->a = (rgb >> 24) / 255.0;
	for (i = 0; i < 3; i++)
		k->c[i] = (rgb >> (16 - 8 * i) & 0xff) / 255.0;
	return true;
}

static bool color_mix(css_language *c, const parserutils_vector *v,
		int32_t *ctx, col *k)
{
	enum { SHORTER, LONGER, INCREASING, DECREASING } dir = SHORTER;
	const css_token *t;
	enum space sp;
	col p, q;
	double a, b, scale = 1;
	int hue, i;

	if (!is_ident(next(v, ctx), "in"))
		return false;
	t = next(v, ctx);
	if (t == NULL || t->type != CSS_TOKEN_IDENT)
		return false;
	sp = space_of(t);
	if (sp == SP_NONE || sp == SP_P3)
		return false;
	hue = sp == SP_HSL || sp == SP_HWB ? 0 :
		sp == SP_LCH || sp == SP_OKLCH ? 2 : -1;
	t = next(v, ctx);
	if (hue >= 0 && t != NULL && t->type == CSS_TOKEN_IDENT) {
		if (is_name(t, "longer"))
			dir = LONGER;
		else if (is_name(t, "increasing"))
			dir = INCREASING;
		else if (is_name(t, "decreasing"))
			dir = DECREASING;
		else if (!is_name(t, "shorter"))
			return false;
		if (!is_ident(next(v, ctx), "hue"))
			return false;
		t = next(v, ctx);
	}
	if (t == NULL || !tokenIsChar(t, ',') || !mix_part(c, v, ctx, &p, &a))
		return false;
	t = next(v, ctx);
	if (t == NULL || !tokenIsChar(t, ',') || !mix_part(c, v, ctx, &q, &b))
		return false;
	t = next(v, ctx);
	if (t == NULL || !tokenIsChar(t, ')'))
		return false;

	if (a < 0 && b < 0)
		a = b = 0.5;
	else if (a < 0)
		a = 1 - b;
	else if (b < 0)
		b = 1 - a;
	if (a + b <= 0)
		return false;
	if (a + b < 1)
		scale = a + b;
	a /= a + b;
	b = 1 - a;

	from_srgb(sp, p.c);
	from_srgb(sp, q.c);
	if (hue >= 0) {
		/* a grey has no hue of its own: use the other colour's */
		double eps = sp == SP_LCH ? 0.02 : 0.0005, d;
		bool pg = sp == SP_HWB ? p.c[1] + p.c[2] > 1 - eps :
				p.c[1] < eps;
		bool qg = sp == SP_HWB ? q.c[1] + q.c[2] > 1 - eps :
				q.c[1] < eps;
		if (pg)
			p.c[hue] = q.c[hue];
		else if (qg)
			q.c[hue] = p.c[hue];
		d = q.c[hue] - p.c[hue];
		if (dir == SHORTER)
			d += d > 180 ? -360 : d < -180 ? 360 : 0;
		else if (dir == LONGER)
			d += d > 0 && d < 180 ? -360 :
				d > -180 && d <= 0 ? 360 : 0;
		else if (dir == INCREASING)
			d += d < 0 ? 360 : 0;
		else
			d -= d > 0 ? 360 : 0;
		q.c[hue] = p.c[hue] + d;
	}
	k->a = p.a * a + q.a * b;
	for (i = 0; i < 3; i++) {
		if (i == hue)
			k->c[i] = p.c[i] * a + q.c[i] * b;
		else	/* premultiplied */
			k->c[i] = k->a > 0 ? (p.c[i] * p.a * a +
					q.c[i] * q.a * b) / k->a : 0;
	}
	k->a *= scale;
	to_srgb(sp, k->c);
	return true;
}

/**
 * Parse a colour function
 *
 * \param c       Parsing context
 * \param vector  Vector of tokens to process
 * \param ctx     Vector iteration context, at the FUNCTION token
 * \param value   Pointer to location to receive value
 * \param result  Pointer to location to receive result (AARRGGBB)
 * \return CSS_OK, or CSS_INVALID with *ctx unchanged
 */
css_error css__parse_colour_function(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		uint16_t *value, uint32_t *result)
{
	static const struct {
		const char *name;
		enum space sp;
		double pct[3];
		int hue;
		bool legacy;
	} fn[] = {
		{ "rgb", SP_SRGB, { 255, 255, 255 }, -1, true },
		{ "rgba", SP_SRGB, { 255, 255, 255 }, -1, true },
		{ "hsl", SP_HSL, { 0, 100, 100 }, 0, true },
		{ "hsla", SP_HSL, { 0, 100, 100 }, 0, true },
		{ "hwb", SP_HWB, { 0, 100, 100 }, 0, false },
		{ "lab", SP_LAB, { 100, 125, 125 }, -1, false },
		{ "lch", SP_LCH, { 100, 150, 0 }, 2, false },
		{ "oklab", SP_OKLAB, { 1, 0.4, 0.4 }, -1, false },
		{ "oklch", SP_OKLCH, { 1, 0.4, 0 }, 2, false },
	};
	static const double one[3] = { 1, 1, 1 };
	static int depth;
	int32_t p = *ctx;
	const css_token *f = parserutils_vector_iterate(vector, &p), *t;
	bool ok = false;
	size_t i;
	col k;

	if (f == NULL || f->type != CSS_TOKEN_FUNCTION || depth >= NEST_MAX)
		return CSS_INVALID;
	depth++;
	if (is_name(f, "color-mix")) {
		ok = color_mix(c, vector, &p, &k);
	} else if (is_name(f, "light-dark")) {
		uint16_t v2;
		uint32_t r2;
		consumeWhitespace(vector, &p);
		ok = css__parse_colour_specifier(c, vector, &p, value,
				result) == CSS_OK;
		t = ok ? next(vector, &p) : NULL;
		ok = t != NULL && tokenIsChar(t, ',');
		if (ok)
			consumeWhitespace(vector, &p);
		ok = ok && css__parse_colour_specifier(c, vector, &p, &v2,
				&r2) == CSS_OK;
		t = ok ? next(vector, &p) : NULL;
		ok = t != NULL && tokenIsChar(t, ')');
		depth--;
		if (!ok)
			return CSS_INVALID;
		if (css_get_prefer_dark()) {
			*value = v2;
			*result = r2;
		}
		*ctx = p;
		return CSS_OK;
	} else if (is_name(f, "color")) {
		enum space sp;
		t = next(vector, &p);
		sp = t != NULL && t->type == CSS_TOKEN_IDENT ?
				space_of(t) : SP_NONE;
		ok = (sp == SP_SRGB || sp == SP_LINEAR || sp == SP_P3 ||
		      sp == SP_XYZ65 || sp == SP_XYZ50) &&
			channels(vector, &p, one, -1, false, &k);
		if (ok)
			to_srgb(sp, k.c);
	} else {
		for (i = 0; i < sizeof(fn) / sizeof(fn[0]); i++)
			if (is_name(f, fn[i].name))
				break;
		if (i < sizeof(fn) / sizeof(fn[0]) &&
		    channels(vector, &p, fn[i].pct, fn[i].hue,
				fn[i].legacy, &k)) {
			ok = true;
			if (fn[i].sp == SP_SRGB) {
				k.c[0] /= 255;
				k.c[1] /= 255;
				k.c[2] /= 255;
			} else if (fn[i].sp == SP_HSL || fn[i].sp == SP_HWB) {
				k.c[1] /= 100;
				k.c[2] /= 100;
			}
			to_srgb(fn[i].sp, k.c);
		}
	}
	depth--;
	if (!ok)
		return CSS_INVALID;
	*value = COLOR_SET;
	*result = pack(&k);
	*ctx = p;
	return CSS_OK;
}
