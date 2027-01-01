#include <stdlib.h>
#include <string.h>
#include <stdint.h>
/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 *
 * Copyright 2021 Michael Drake <tlsa@netsurf-browser.org>
 */

#include <libcss/stylesheet.h>

#include "utils/utils.h"

#include "propget.h"
#include "unit.h"

/**
 * Map viewport-relative length units to either vh or vw.
 *
 * Non-viewport-relative units are unchanged.
 *
 * \param[in] style            Reference style.
 * \param[in] viewport_height  Viewport height in px.
 * \param[in] viewport_width   Viewport width in px.
 * \param[in] unit             Unit to map.
 * \return the mapped unit.
 */
static inline css_unit css_unit__map_viewport_units(
		const css_computed_style *style,
		const css_fixed viewport_height,
		const css_fixed viewport_width,
		const css_unit unit)
{
	switch (unit) {
	case CSS_UNIT_VI:
		return (style != NULL && get_writing_mode(style) !=
				CSS_WRITING_MODE_HORIZONTAL_TB) ?
				CSS_UNIT_VH : CSS_UNIT_VW;

	case CSS_UNIT_VB:
		return (style != NULL && get_writing_mode(style) !=
				CSS_WRITING_MODE_HORIZONTAL_TB) ?
				CSS_UNIT_VW : CSS_UNIT_VH;

	case CSS_UNIT_VMIN:
		return (viewport_height < viewport_width) ?
				CSS_UNIT_VH : CSS_UNIT_VW;

	case CSS_UNIT_VMAX:
		return (viewport_height > viewport_width) ?
				CSS_UNIT_VH : CSS_UNIT_VW;

	default:
		return unit;
	}
}

/**
 * Convert an absolute length to points (pt).
 *
 * \param[in] style            Style to get font-size from, or NULL.
 * \param[in] viewport_height  Client viewport height.
 * \param[in] viewport_width   Client viewport width.
 * \param[in] length           Length to convert.
 * \param[in] unit             Current unit of length.
 * \return length in points (pt).
 */
static inline css_fixed css_unit__absolute_len2pt(
		const css_computed_style *style,
		const css_fixed viewport_height,
		const css_fixed viewport_width,
		const css_fixed length,
		const css_unit unit)
{
	/* Length must not be relative */
	assert(unit != CSS_UNIT_EM &&
	       unit != CSS_UNIT_EX &&
	       unit != CSS_UNIT_CH &&
	       unit != CSS_UNIT_REM);

	switch (css_unit__map_viewport_units(style,
			viewport_height,
			viewport_width,
			unit)) {
	case CSS_UNIT_PX:
		return FDIV(FMUL(length, F_72), F_96);

	case CSS_UNIT_IN:
		return FMUL(length, F_72);

	case CSS_UNIT_CM:
		return FMUL(length, FDIV(F_72, FLTTOFIX(2.54)));

	case CSS_UNIT_MM:
		return FMUL(length, FDIV(F_72, FLTTOFIX(25.4)));

	case CSS_UNIT_Q:
		return FMUL(length, FDIV(F_72, FLTTOFIX(101.6)));

	case CSS_UNIT_PT:
		return length;

	case CSS_UNIT_PC:
		return FMUL(length, INTTOFIX(12));

	case CSS_UNIT_VH:
		return FDIV(FMUL(FDIV(FMUL(length, viewport_height), F_100),
				F_72), F_96);

	case CSS_UNIT_VW:
		return FDIV(FMUL(FDIV(FMUL(length, viewport_width), F_100),
				F_72), F_96);

	default:
		return 0;
	}
}

/* Exported function, documented in libcss/unit.h. */
css_fixed css_unit_font_size_len2pt(
		const css_computed_style *style,
		const css_unit_ctx *ctx,
		const css_fixed length,
		const css_unit unit)
{
	return css_unit__absolute_len2pt(
			style,
			ctx->viewport_height,
			ctx->viewport_width,
			length,
			unit);
}

/**
 * Get font size from a style in CSS pixels.
 *
 * The style should have font size in absolute units.
 *
 * \param[in] style              Style to get font-size from, or NULL.
 * \param[in] font_size_default  Client font size for NULL style.
 * \param[in] font_size_minimum  Client minimum font size clamp.
 * \param[in] viewport_height    Client viewport height.
 * \param[in] viewport_width     Client viewport width.
 * \return font-size in CSS pixels.
 */
static inline css_fixed css_unit__font_size_px(
		const css_computed_style *style,
		const css_fixed font_size_default,
		const css_fixed font_size_minimum,
		const css_fixed viewport_height,
		const css_fixed viewport_width)
{
	css_fixed font_length = 0;
	css_unit font_unit = CSS_UNIT_PT;

	if (style == NULL) {
		return font_size_default;
	}

	get_font_size(style, &font_length, &font_unit);

	if (font_unit != CSS_UNIT_PX) {
		font_length = css_unit__absolute_len2pt(style,
				viewport_height,
				viewport_width,
				font_length,
				font_unit);

		/* Convert from pt to CSS pixels.*/
		font_length = FDIV(FMUL(font_length, F_96), F_72);
	}

	/* Clamp to configured minimum; font-size: 0 stays 0, it is there to
	 * hide text or the gaps it makes */
	if (font_length != 0 && font_length < font_size_minimum) {
		font_length = font_size_minimum;
	}

	return font_length;
}

/**
 * The line height of a style in CSS pixels, for the lh unit.
 *
 * A normal one is 1.3 times the font size, as layout has it.
 */
static css_fixed css_unit__line_height_px(
		const css_computed_style *style,
		const css_fixed font_size_default,
		const css_fixed font_size_minimum,
		const css_fixed viewport_height,
		const css_fixed viewport_width)
{
	css_fixed value = 0, em;
	css_unit unit = CSS_UNIT_PX;
	uint8_t type = CSS_LINE_HEIGHT_NORMAL;

	em = css_unit__font_size_px(style, font_size_default,
			font_size_minimum, viewport_height, viewport_width);
	if (style != NULL)
		type = get_line_height(style, &value, &unit);

	if (type == CSS_LINE_HEIGHT_NUMBER)
		return FMUL(value, em);
	if (type == CSS_LINE_HEIGHT_DIMENSION) {
		switch (unit) {
		case CSS_UNIT_PCT:
			return FDIV(FMUL(value, em), F_100);
		case CSS_UNIT_EM:
			return FMUL(value, em);
		case CSS_UNIT_EX:
			return FMUL(value, FMUL(em, FLTTOFIX(0.6)));
		case CSS_UNIT_CH:
			return FMUL(value, FMUL(em, FLTTOFIX(0.4)));
		case CSS_UNIT_REM:	/* (made px when computed) */
		case CSS_UNIT_LH:	/* (of the parent, not known here) */
			break;
		default:
			return FDIV(FMUL(css_unit__absolute_len2pt(style,
					viewport_height, viewport_width,
					value, unit), F_96), F_72);
		}
	}
	return FMUL(em, FLTTOFIX(1.3));
}

/**
 * Get the number of CSS pixels for a given unit.
 *
 * \param[in] measure            Client callback for font measuring.
 * \param[in] ref_style          Reference style.  (Element or parent, or NULL).
 * \param[in] root_style         Root element style or NULL.
 * \param[in] font_size_default  Client default font size in CSS pixels.
 * \param[in] font_size_minimum  Client minimum font size in CSS pixels.
 * \param[in] viewport_height    Viewport height in CSS pixels.
 * \param[in] viewport_width     Viewport width in CSS pixels.
 * \param[in] unit               The unit to convert from.
 * \param[in] pw                 Client private word for measure callback.
 * \return Number of CSS pixels equivalent to the given unit.
 */
static inline css_fixed css_unit__px_per_unit(
		const css_unit_len_measure measure,
		const css_computed_style *ref_style,
		const css_computed_style *root_style,
		const css_fixed font_size_default,
		const css_fixed font_size_minimum,
		const css_fixed viewport_height,
		const css_fixed viewport_width,
		const css_unit unit,
		void *pw)
{
	switch (css_unit__map_viewport_units(
			ref_style,
			viewport_height,
			viewport_width,
			unit)) {
	case CSS_UNIT_EM:
		return css_unit__font_size_px(
				ref_style,
				font_size_default,
				font_size_minimum,
				viewport_height,
				viewport_width);

	case CSS_UNIT_EX:
		if (measure != NULL) {
			return measure(pw, ref_style, CSS_UNIT_EX);
		}
		return FMUL(css_unit__font_size_px(
				ref_style,
				font_size_default,
				font_size_minimum,
				viewport_height,
				viewport_width), FLTTOFIX(0.6));

	case CSS_UNIT_CH:
		if (measure != NULL) {
			return measure(pw, ref_style, CSS_UNIT_CH);
		}
		return FMUL(css_unit__font_size_px(
				ref_style,
				font_size_default,
				font_size_minimum,
				viewport_height,
				viewport_width), FLTTOFIX(0.4));

	case CSS_UNIT_LH:
		return css_unit__line_height_px(
				ref_style,
				font_size_default,
				font_size_minimum,
				viewport_height,
				viewport_width);

	case CSS_UNIT_PX:
		return F_1;

	case CSS_UNIT_IN:
		return F_96;

	case CSS_UNIT_CM:
		return FDIV(F_96, FLTTOFIX(2.54));

	case CSS_UNIT_MM:
		return FDIV(F_96, FLTTOFIX(25.4));

	case CSS_UNIT_Q:
		return FDIV(F_96, FLTTOFIX(101.6));

	case CSS_UNIT_PT:
		return FDIV(F_96, F_72);

	case CSS_UNIT_PC:
		return FDIV(F_96, INTTOFIX(6));

	case CSS_UNIT_REM:
		return css_unit__font_size_px(
				root_style,
				font_size_default,
				font_size_minimum,
				viewport_height,
				viewport_width);

	case CSS_UNIT_VH:
		return FDIV(viewport_height, F_100);

	case CSS_UNIT_VW:
		return FDIV(viewport_width, F_100);

	default:
		return 0;
	}
}

/* Exported function, documented in unit.h. */
css_fixed css_unit_len2px_mq(
		const css_unit_ctx *ctx,
		const css_fixed length,
		const css_unit unit)
{
	/* In the media query context there is no reference or root element
	 * style, so these are hard-coded to NULL. */
	css_fixed px_per_unit = css_unit__px_per_unit(
			ctx->measure,
			NULL,
			NULL,
			ctx->font_size_default,
			ctx->font_size_minimum,
			ctx->viewport_height,
			ctx->viewport_width,
			unit,
			ctx->pw);

	/* Ensure we round px_per_unit to the nearest whole number of pixels:
	 * the use of FIXTOINT() below will truncate. */
	px_per_unit += F_0_5;

	/* Calculate total number of pixels */
	return FMUL(length, TRUNCATEFIX(px_per_unit));
}

/* A length in viewport units, in CSS px.  Worked out in one go: by way of 1vw
 * (10.24px) as a fixed point number, 100vw was a pixel short.
 * false if it is in another unit. */
static bool css_unit__viewport_len(
		const css_computed_style *style,
		const css_unit_ctx *ctx,
		css_fixed length,
		css_unit unit,
		css_fixed *px)
{
	int64_t v;

	unit = css_unit__map_viewport_units(style, ctx->viewport_height,
			ctx->viewport_width, unit);
	if (unit != CSS_UNIT_VW && unit != CSS_UNIT_VH)
		return false;
	v = (int64_t) length * (unit == CSS_UNIT_VW ?
			ctx->viewport_width : ctx->viewport_height);
	v /= (int64_t) 100 << CSS_RADIX_POINT;
	*px = v > INT32_MAX ? INT32_MAX : v < INT32_MIN ? INT32_MIN :
			(css_fixed) v;
	return true;
}

/* Exported function, documented in libcss/unit.h. */
css_fixed css_unit_len2css_px(
		const css_computed_style *style,
		const css_unit_ctx *ctx,
		const css_fixed length,
		const css_unit unit)
{
	css_fixed vp;
	css_fixed px_per_unit = css_unit__px_per_unit(
			ctx->measure,
			style,
			ctx->root_style,
			ctx->font_size_default,
			ctx->font_size_minimum,
			ctx->viewport_height,
			ctx->viewport_width,
			unit,
			ctx->pw);

	if (css_unit__viewport_len(style, ctx, length, unit, &vp))
		return vp;

	/* Ensure we round px_per_unit to the nearest whole number of pixels:
	 * the use of FIXTOINT() below will truncate. */
	px_per_unit += F_0_5;

	/* Calculate total number of pixels */
	return FMUL(length, TRUNCATEFIX(px_per_unit));
}

/* Exported function, documented in libcss/unit.h. */
css_fixed css_unit_len2device_px(
		const css_computed_style *style,
		const css_unit_ctx *ctx,
		const css_fixed length,
		const css_unit unit)
{
	css_fixed px_per_unit = css_unit__px_per_unit(
			ctx->measure,
			style,
			ctx->root_style,
			ctx->font_size_default,
			ctx->font_size_minimum,
			ctx->viewport_height,
			ctx->viewport_width,
			unit,
			ctx->pw);

	css_fixed vp;
	int64_t num = 0, den = 1;

	if (css_unit__viewport_len(style, ctx, length, unit, &vp))
		return css_unit_css2device_px(vp, ctx->device_dpi);

	/* Absolute units have exact ratios to the CSS px (1in = 96px =
	 * 72pt = 6pc = 2.54cm): compute those exactly, as the fixed-point
	 * px_per_unit (1.333 for pt) loses a pixel on 72pt.  Everything
	 * else uses the unrounded px_per_unit: rounding it to a whole
	 * number of pixels made 1vw 10px instead of 10.24px on a 1024px
	 * screen, and fractional em sizes wrong. */
	switch (unit) {
	case CSS_UNIT_PX: num = 1;  den = 1;    break;
	case CSS_UNIT_IN: num = 96; den = 1;    break;
	case CSS_UNIT_PT: num = 4;  den = 3;    break;
	case CSS_UNIT_PC: num = 16; den = 1;    break;
	case CSS_UNIT_CM: num = 9600; den = 254;  break;
	case CSS_UNIT_MM: num = 9600; den = 2540; break;
	case CSS_UNIT_Q:  num = 9600; den = 10160; break;
	default: break;
	}
	if (num != 0) {
		int64_t v = (int64_t)length * num;
		v = (v >= 0) ? (v + den / 2) / den : -((-v + den / 2) / den);
		/* 25.4mm is not exact as a fixed point number: as many px as
		 * it was meant to be, when it can be a whole number of them */
		if (den > 1) {
			int64_t off = num / den + 1;
			int64_t whole = (v + (1 << (CSS_RADIX_POINT - 1))) &
					~(((int64_t) 1 << CSS_RADIX_POINT) - 1);
			if (v - whole <= off && whole - v <= off)
				v = whole;
		}
		return css_unit_css2device_px((css_fixed)v, ctx->device_dpi);
	}

	px_per_unit = css_unit_css2device_px(px_per_unit, ctx->device_dpi);

	/* Calculate total number of pixels */
	return FMUL(length, px_per_unit);
}

/**
 * Get font size from a computed style.
 *
 * The computed style will have font-size with an absolute unit.
 * If no computed style is given, the client default font-size will be returned.
 *
 * \param[in] style              Reference style.  (Element or parent, or NULL).
 * \param[in] font_size_default  Client default font size in CSS pixels.
 * \return The font size in absolute units.
 */
static inline css_hint_length css_unit__get_font_size(
		const css_computed_style *style,
		css_fixed font_size_default)
{
	css_hint_length size = {
		.value = font_size_default,
		.unit = CSS_UNIT_PX,
	};

	if (style != NULL) {
		enum css_font_size_e status = get_font_size(style,
				&size.value,
				&size.unit);

		UNUSED(status);

		/* The font size must be absolute. */
		assert(status == CSS_FONT_SIZE_DIMENSION);
		assert(size.unit != CSS_UNIT_EM);
		assert(size.unit != CSS_UNIT_EX);
		assert(size.unit != CSS_UNIT_PCT);
	}

	return size;
}

/* Exported function, documented in unit.h. */
css_error css_unit_compute_absolute_font_size(
		const css_hint_length *ref_length,
		const css_computed_style *root_style,
		css_fixed font_size_default,
		css_hint *size)
{
	css_hint_length ref_len = {
		.value = font_size_default,
		.unit = CSS_UNIT_PX,
	};

	if (ref_length != NULL) {
		/* Must be absolute. */
		assert(ref_length->unit != CSS_UNIT_EM);
		assert(ref_length->unit != CSS_UNIT_EX);
		assert(ref_length->unit != CSS_UNIT_PCT);

		ref_len = *ref_length;
	}

	assert(size->status != CSS_FONT_SIZE_INHERIT);

	switch (size->status) {
	case CSS_FONT_SIZE_XX_SMALL: /* Fall-through. */
	case CSS_FONT_SIZE_X_SMALL:  /* Fall-through. */
	case CSS_FONT_SIZE_SMALL:    /* Fall-through. */
	case CSS_FONT_SIZE_MEDIUM:   /* Fall-through. */
	case CSS_FONT_SIZE_LARGE:    /* Fall-through. */
	case CSS_FONT_SIZE_X_LARGE:  /* Fall-through. */
	case CSS_FONT_SIZE_XX_LARGE:
	{
		static const css_fixed factors[CSS_FONT_SIZE_XX_LARGE] = {
			[CSS_FONT_SIZE_XX_SMALL - 1] = FLTTOFIX(0.5625),
			[CSS_FONT_SIZE_X_SMALL  - 1] = FLTTOFIX(0.6250),
			[CSS_FONT_SIZE_SMALL    - 1] = FLTTOFIX(0.8125),
			[CSS_FONT_SIZE_MEDIUM   - 1] = FLTTOFIX(1.0000),
			[CSS_FONT_SIZE_LARGE    - 1] = FLTTOFIX(1.1250),
			[CSS_FONT_SIZE_X_LARGE  - 1] = FLTTOFIX(1.5000),
			[CSS_FONT_SIZE_XX_LARGE - 1] = FLTTOFIX(2.0000),
		};
		assert(CSS_FONT_SIZE_INHERIT  == 0);
		assert(CSS_FONT_SIZE_XX_SMALL == 1);

		size->data.length.value = FMUL(factors[size->status - 1],
				font_size_default);
		size->data.length.unit = CSS_UNIT_PX;
		size->status = CSS_FONT_SIZE_DIMENSION;
		break;
	}
	case CSS_FONT_SIZE_LARGER:
		size->data.length.value = FMUL(ref_len.value, FLTTOFIX(1.2));
		size->data.length.unit = ref_len.unit;
		size->status = CSS_FONT_SIZE_DIMENSION;
		break;

	case CSS_FONT_SIZE_SMALLER:
		size->data.length.value = FDIV(ref_len.value, FLTTOFIX(1.2));
		size->data.length.unit = ref_len.unit;
		size->status = CSS_FONT_SIZE_DIMENSION;
		break;

	case CSS_FONT_SIZE_DIMENSION:
		/* Convert any relative units to absolute. */
		switch (size->data.length.unit) {
		case CSS_UNIT_PCT:
			size->data.length.value = FDIV(FMUL(
					size->data.length.value,
					ref_len.value), INTTOFIX(100));
			size->data.length.unit = ref_len.unit;
			break;

		case CSS_UNIT_EM: /* Fall-through */
		case CSS_UNIT_EX: /* Fall-through */
		case CSS_UNIT_CH:
			/* Parent relative units. */
			size->data.length.value = FMUL(
					size->data.length.value, ref_len.value);

			switch (size->data.length.unit) {
			case CSS_UNIT_EX:
				size->data.length.value = FMUL(
						size->data.length.value,
						FLTTOFIX(0.6));
				break;

			case CSS_UNIT_CH:
				size->data.length.value = FMUL(
						size->data.length.value,
						FLTTOFIX(0.4));
				break;

			default:
				break;
			}
			size->data.length.unit = ref_len.unit;
			break;

		case CSS_UNIT_LH:
			/* The parent's line height is not known here: as if
			 * it were normal. */
			size->data.length.value = FMUL(FMUL(
					size->data.length.value,
					ref_len.value), FLTTOFIX(1.3));
			size->data.length.unit = ref_len.unit;
			break;

		case CSS_UNIT_REM:
			/* Root element relative units. */
			ref_len = css_unit__get_font_size(root_style,
					font_size_default);

			size->data.length.unit = ref_len.unit;
			size->data.length.value = FMUL(
					size->data.length.value, ref_len.value);
			break;

		default:
			break;
		}
	default:
		break;
	}

	return CSS_OK;
}

/******************************************************************************
 * percentages mixed with lengths                                             *
 ******************************************************************************/

#define CALC_MAX 16384
#define CALC_HASH 256

struct calc_ent {
	uint32_t hash;
	int32_t next;			/* same hash slot: index + 1, or 0 */
	uint8_t kind, n;
	float v[][CSS_CALC_TERMS];
};
static struct calc_ent **calc_ents;
static int32_t calc_n;
static int32_t calc_slots[CALC_HASH];

/* Exported function, documented in libcss/unit.h. */
css_fixed css_calc_intern(const css_calc *c)
{
	size_t len = c->n * sizeof(c->v[0]);
	const uint8_t *p = (const uint8_t *) c->v;
	uint32_t h = 2166136261u ^ c->kind;
	struct calc_ent *e;
	int32_t i;
	size_t k;

	for (k = 0; k < len; k++)
		h = (h ^ p[k]) * 16777619u;
	for (i = calc_slots[h % CALC_HASH]; i != 0; i = calc_ents[i - 1]->next) {
		e = calc_ents[i - 1];
		if (e->hash == h && e->kind == c->kind && e->n == c->n &&
		    memcmp(e->v, c->v, len) == 0)
			return CSS_CALC_BASE + ((i - 1) << CSS_RADIX_POINT);
	}
	if (calc_n == CALC_MAX)
		return 0;
	if ((calc_n & 63) == 0) {
		struct calc_ent **n = realloc(calc_ents,
				(calc_n + 64) * sizeof(*n));
		if (n == NULL)
			return 0;
		calc_ents = n;
	}
	e = malloc(sizeof(*e) + len);
	if (e == NULL)
		return 0;
	e->hash = h;
	e->kind = c->kind;
	e->n = c->n;
	memcpy(e->v, c->v, len);
	e->next = calc_slots[h % CALC_HASH];
	calc_ents[calc_n++] = e;
	calc_slots[h % CALC_HASH] = calc_n;
	return CSS_CALC_BASE + ((calc_n - 1) << CSS_RADIX_POINT);
}

/* exported function, documented in select/unit.h */
css_fixed css__opposite_length(css_fixed length, css_unit unit)
{
	css_calc c;
	const struct calc_ent *e;
	int32_t i = (length - CSS_CALC_BASE) >> CSS_RADIX_POINT;
	int a, k;

	if (unit != CSS_UNIT_PCT || !css_calc_is(length))
		return -length;
	if (i >= calc_n)
		return 0;
	e = calc_ents[i];
	memset(&c, 0, sizeof(c));
	c.kind = e->kind == CSS_CALC_MIN ? CSS_CALC_MAX :
			e->kind == CSS_CALC_MAX ? CSS_CALC_MIN : e->kind;
	c.n = e->n;
	for (a = 0; a < c.n; a++) {
		/* (the ends of a clamp() change places) */
		const float *v = e->v[c.kind == CSS_CALC_CLAMP ?
				c.n - 1 - a : a];
		for (k = 0; k < CSS_CALC_TERMS; k++)
			c.v[a][k] = v[k] == 0 ? 0 : -v[k];
	}
	return css_calc_intern(&c);
}

/* Exported function, documented in libcss/unit.h. */
float css_calc_px(const css_computed_style *style, const css_unit_ctx *ctx,
		css_fixed pct, float base)
{
	static const css_unit unit[CSS_CALC_TERMS] = { CSS_UNIT_PX,
		CSS_UNIT_EM, CSS_UNIT_REM, CSS_UNIT_EX, CSS_UNIT_CH,
		CSS_UNIT_PCT, CSS_UNIT_VW, CSS_UNIT_VH, CSS_UNIT_VMIN,
		CSS_UNIT_VMAX, CSS_UNIT_PX };
	static const float nominal[CSS_CALC_TERMS] = { 1, 16, 16, 8, 8, 0,
		10.24, 7.68, 7.68, 10.24, 0 };
	const struct calc_ent *e;
	float r[3];
	int32_t i = (pct - CSS_CALC_BASE) >> CSS_RADIX_POINT;
	int a, k;

	if (!css_calc_is(pct))
		return FIXTOFLT(pct) * base / 100;
	if (i >= calc_n)
		return 0;
	e = calc_ents[i];
	for (a = 0; a < e->n; a++) {
		r[a] = 0;
		for (k = 0; k < CSS_CALC_TERMS; k++) {
			float v = e->v[a][k];
			if (v == 0)
				continue;
			if (unit[k] == CSS_UNIT_PCT)
				r[a] += v * base / 100;
			else if (style != NULL && ctx != NULL)
				r[a] += FIXTOFLT(css_unit_len2device_px(style,
						ctx, FLTTOFIX(v), unit[k]));
			else
				r[a] += v * nominal[k];
		}
	}
	switch (e->kind) {
	case CSS_CALC_CLAMP:
		if (r[2] < r[1])
			r[1] = r[2];
		return r[0] > r[1] ? r[0] : r[1];
	case CSS_CALC_MIN:
	case CSS_CALC_MAX:
		for (a = 1; a < e->n; a++)
			if (e->kind == CSS_CALC_MIN ? r[a] < r[0] :
					r[a] > r[0])
				r[0] = r[a];
		break;
	default:
		break;
	}
	return r[0];
}
