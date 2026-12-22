/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 * Copyright 2008 John-Mark Bell <jmb@netsurf-browser.org>
 */

#ifndef libcss_unit_h_
#define libcss_unit_h_

#ifdef __cplusplus
extern "C"
{
#endif

#include <libcss/types.h>

/**
 * Client callback for font measuring.
 *
 * \param[in]  pw     Client data.
 * \param[in]  style  Style to measure font for, or NULL.
 * \param[in]  unit   Either CSS_UNIT_EX, or CSS_UNIT_CH.
 * \return length in CSS pixels.
 */
typedef css_fixed (*css_unit_len_measure)(
		void *pw,
		const css_computed_style *style,
		const css_unit unit);

/**
 * LibCSS unit conversion context.
 *
 * The client callback is optional.  It is used for measuring "ch"
 * (glyph '0' advance) and "ex" (height of the letter 'x') units.
 * If a NULL pointer is given, LibCSS will use a fixed scaling of
 * the "em" unit.
 */
typedef struct css_unit_ctx {
	/**
	 * Viewport width in CSS pixels.
	 * Used if unit is vh, vw, vi, vb, vmin, or vmax.
	 */
	css_fixed viewport_width;
	/**
	 * Viewport height in CSS pixels.
	 * Used if unit is vh, vw, vi, vb, vmin, or vmax.
	 */
	css_fixed viewport_height;
	/**
	 * Client default font size in CSS pixels.
	 */
	css_fixed font_size_default;
	/**
	 * Client minimum font size in CSS pixels.  May be zero.
	 */
	css_fixed font_size_minimum;
	/**
	 * DPI of the device the style is selected for.
	 */
	css_fixed device_dpi;
	/**
	 * Computed style for the document root element, needed for rem units.
	 * May be NULL, in which case font_size_default is used instead, as
	 * would be the case if rem unit is used on the root element.
	 */
	const css_computed_style *root_style;
	/**
	 * Optional client private word for measure callback.
	 */
	void *pw;
	/**
	 * Optional client callback for font measuring.
	 */
	const css_unit_len_measure measure;
} css_unit_ctx;

/**
 * Convert css pixels to physical pixels.
 *
 * \param[in] css_pixels  Length in css pixels.
 * \param[in] device_dpi  Device dots per inch.
 * \return Length in device pixels.
 */
static inline css_fixed css_unit_css2device_px(
		const css_fixed css_pixels,
		const css_fixed device_dpi)
{
	if (device_dpi == F_96)
		return css_pixels;
	return FDIV(FMUL(css_pixels, device_dpi), F_96);
}

/**
 * Convert device pixels to css pixels.
 *
 * \param[in] device_pixels  Length in physical pixels.
 * \param[in] device_dpi     Device dots per inch.
 * \return Length in css pixels.
 */
static inline css_fixed css_unit_device2css_px(
		const css_fixed device_pixels,
		const css_fixed device_dpi)
{
	return FDIV(FMUL(device_pixels, F_96), device_dpi);
}

/**
 * Convert a length to points (pt).
 *
 * \param[in]  style   Style to perform conversion for or NULL.
 * \param[in]  ctx     Length unit conversion context.
 * \param[in]  length  Length to convert.
 * \param[in]  unit    Current unit of length.
 * \return A length in points.
 */
css_fixed css_unit_font_size_len2pt(
		const css_computed_style *style,
		const css_unit_ctx *ctx,
		const css_fixed length,
		const css_unit unit);

/**
 * Convert a length to CSS pixels.
 *
 * \param[in]  style   Style to perform conversion for or NULL.
 * \param[in]  ctx     Length unit conversion context.
 * \param[in]  length  Length to convert.
 * \param[in]  unit    Current unit of length.
 * \return A length in CSS pixels.
 */
css_fixed css_unit_len2css_px(
		const css_computed_style *style,
		const css_unit_ctx *ctx,
		const css_fixed length,
		const css_unit unit);

/**
 * Convert a length to device pixels.
 *
 * \param[in]  style   Style to perform conversion for or NULL.
 * \param[in]  ctx     Length unit conversion context.
 * \param[in]  length  Length to convert.
 * \param[in]  unit    Current unit of length.
 * \return A length in device pixels.
 */
css_fixed css_unit_len2device_px(
		const css_computed_style *style,
		const css_unit_ctx *ctx,
		const css_fixed length,
		const css_unit unit);

/**
 * An expression that mixes a percentage with lengths, as calc(100% - 2em) or
 * min(100%, 40em): not known before layout.  Each distinct one is kept once,
 * and a percentage (CSS_UNIT_PCT) with css_calc_is() true refers to it.
 */
#define CSS_CALC_TERMS 11
typedef struct css_calc {
	enum { CSS_CALC_SUM, CSS_CALC_MIN, CSS_CALC_MAX, CSS_CALC_CLAMP } kind;
	int n;				/**< sums (1 for CSS_CALC_SUM) */
	/** px em rem ex ch % vw vh vmin vmax, and unused */
	float v[3][CSS_CALC_TERMS];
} css_calc;

#define CSS_CALC_BASE 0x40000000	/* 1048576% */

static inline bool css_calc_is(css_fixed pct)
{
	return pct >= CSS_CALC_BASE;
}

/** The percentage standing for an expression, or 0 if there are too many. */
css_fixed css_calc_intern(const css_calc *calc);

/**
 * Value of a percentage, which may be an expression.
 *
 * \param style  the element's style, or NULL (then 1em is 16px)
 * \param ctx    length conversion context, or NULL
 * \param pct    the percentage
 * \param base   what it is of, in device pixels
 * \return device pixels
 */
float css_calc_px(const css_computed_style *style, const css_unit_ctx *ctx,
		css_fixed pct, float base);

#ifdef __cplusplus
}
#endif

#endif

