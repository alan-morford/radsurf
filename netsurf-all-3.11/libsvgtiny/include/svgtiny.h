/*
 * This file is part of Libsvgtiny
 * Licensed under the MIT License,
 *                http://opensource.org/licenses/mit-license.php
 * Copyright 2008 James Bursa <james@semichrome.net>
 */

#ifndef SVGTINY_H
#define SVGTINY_H

#include <stdbool.h>

typedef int svgtiny_colour;
#define svgtiny_TRANSPARENT 0x1000000
#ifdef __riscos__
#define svgtiny_RGB(r, g, b) ((b) << 16 | (g) << 8 | (r))
#define svgtiny_RED(c) ((c) & 0xff)
#define svgtiny_GREEN(c) (((c) >> 8) & 0xff)
#define svgtiny_BLUE(c) (((c) >> 16) & 0xff)
#else
#define svgtiny_RGB(r, g, b) ((r) << 16 | (g) << 8 | (b))
#define svgtiny_RED(c) (((c) >> 16) & 0xff)
#define svgtiny_GREEN(c) (((c) >> 8) & 0xff)
#define svgtiny_BLUE(c) ((c) & 0xff)
#endif

#define svgtiny_MAX_STOPS 16

/** A gradient to paint a shape with */
struct svgtiny_gradient {
	/** From the shape's coordinates to the gradient's: a point (x, y) is
	 * at u = m[0] x + m[2] y + m[4], v = m[1] x + m[3] y + m[5].
	 * Linear: the offset is u.  Radial: the circle is the unit circle,
	 * and the offset is 0 at the focus (fx, fy) and 1 on it. */
	float m[6];
	float fx, fy;
	bool radial;
	unsigned char spread;	/**< 0: pad, 1: reflect, 2: repeat */
	unsigned int stop_count;
	struct {
		float offset;
		svgtiny_colour color;
		float alpha;
	} stop[svgtiny_MAX_STOPS];
};

struct svgtiny_shape {
	float *path;
	unsigned int path_length;
	char *text;
	float text_x, text_y;
	svgtiny_colour fill;
	svgtiny_colour stroke;
	int stroke_width;
	unsigned char fill_alpha, stroke_alpha;	/* 255: opaque */
	bool evenodd;	/* fill-rule */
	/* in place of the colours, or NULL */
	struct svgtiny_gradient *fill_gradient, *stroke_gradient;
};

struct svgtiny_diagram {
	int width, height;

	struct svgtiny_shape *shape;
	unsigned int shape_count;

	unsigned short error_line;
	const char *error_message;
};

typedef enum {
	svgtiny_OK,
	svgtiny_OUT_OF_MEMORY,
	svgtiny_LIBDOM_ERROR,
	svgtiny_NOT_SVG,
	svgtiny_SVG_ERROR
} svgtiny_code;

enum {
	svgtiny_PATH_MOVE,
	svgtiny_PATH_CLOSE,
	svgtiny_PATH_LINE,
	svgtiny_PATH_BEZIER
};

struct svgtiny_named_color {
	const char *name;
	svgtiny_colour color;
};


struct svgtiny_diagram *svgtiny_create(void);
svgtiny_code svgtiny_parse(struct svgtiny_diagram *diagram,
		const char *buffer, size_t size, const char *url,
		int width, int height);
void svgtiny_free(struct svgtiny_diagram *svg);

#endif
