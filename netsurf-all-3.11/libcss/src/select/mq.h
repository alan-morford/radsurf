/*
 * This file is part of LibCSS
 * Licensed under the MIT License,
 *                http://www.opensource.org/licenses/mit-license.php
 *
 * Copyright 2018 Michael Drake <tlsa@netsurf-browser.org>
 */

#ifndef css_select_mq_h_
#include <string.h>
#include <strings.h>

#define css_select_mq_h_

#include "select/helpers.h"
#include "select/strings.h"
#include "select/unit.h"

static inline bool mq_match_feature_range_length_op1(
		css_mq_feature_op op,
		const css_mq_value *value,
		const css_fixed client_len,
		const css_unit_ctx *unit_ctx)
{
	css_fixed v;

	if (value->type != CSS_MQ_VALUE_TYPE_DIM) {
		return false;
	}

	if (value->data.dim.unit != UNIT_PX) {
		v = css_unit_len2px_mq(unit_ctx,
				value->data.dim.len,
				css__to_css_unit(value->data.dim.unit));
	} else {
		v = value->data.dim.len;
	}

	switch (op) {
	case CSS_MQ_FEATURE_OP_BOOL: return false;
	case CSS_MQ_FEATURE_OP_LT:   return v <  client_len;
	case CSS_MQ_FEATURE_OP_LTE:  return v <= client_len;
	case CSS_MQ_FEATURE_OP_EQ:   return v == client_len;
	case CSS_MQ_FEATURE_OP_GTE:  return v >= client_len;
	case CSS_MQ_FEATURE_OP_GT:   return v >  client_len;
	default:
		return false;
	}
}

static inline bool mq_match_feature_range_length_op2(
		css_mq_feature_op op,
		const css_mq_value *value,
		const css_fixed client_len,
		const css_unit_ctx *unit_ctx)
{
	css_fixed v;

	if (op == CSS_MQ_FEATURE_OP_UNUSED) {
		return true;
	}
	if (value->type != CSS_MQ_VALUE_TYPE_DIM) {
		return false;
	}

	if (value->data.dim.unit != UNIT_PX) {
		v = css_unit_len2px_mq(unit_ctx,
				value->data.dim.len,
				css__to_css_unit(value->data.dim.unit));
	} else {
		v = value->data.dim.len;
	}

	switch (op) {
	case CSS_MQ_FEATURE_OP_LT:  return client_len <  v;
	case CSS_MQ_FEATURE_OP_LTE: return client_len <= v;
	case CSS_MQ_FEATURE_OP_EQ:  return client_len == v;
	case CSS_MQ_FEATURE_OP_GTE: return client_len >= v;
	case CSS_MQ_FEATURE_OP_GT:  return client_len >  v;
	default:
		return false;
	}
}

static inline bool mq_match_feature_eq_ident_op1(
		css_mq_feature_op op,
		const css_mq_value *value,
		const lwc_string *client_value)
{
	bool is_match;

	if (value->type != CSS_MQ_VALUE_TYPE_IDENT) {
		return false;
	}

	if (value->data.ident == NULL || client_value == NULL) {
		return false;
	}

	switch (op) {
	case CSS_MQ_FEATURE_OP_EQ:
		return (lwc_string_isequal(value->data.ident,
				client_value, &is_match) == lwc_error_ok) &&
				is_match;
	default:
		return false;
	}
}


/* container queries: the client's evaluator, and whether one was asked
 * since these were last cleared */
extern css_container_query_fn css__cq_fn;
extern bool css__cq_in_rule, css__cq_in_select;

/* ---- features beyond width/height/colour scheme ----------------------
 * Answers for a touch tablet: no hover, coarse pointer, 1dppx, colour
 * screen; motion reduced, as animation is costly on such hardware. */

static inline bool mq_ident_is(const css_mq_value *v, const char *s)
{
	return v->type == CSS_MQ_VALUE_TYPE_IDENT && v->data.ident != NULL &&
		lwc_string_length(v->data.ident) == strlen(s) &&
		strncasecmp(lwc_string_data(v->data.ident), s,
			    strlen(s)) == 0;
}

/* "value op client" for plain numbers (and ratios) */
static inline bool mq_num_op(css_mq_feature_op op, css_fixed v, css_fixed c)
{
	switch (op) {
	case CSS_MQ_FEATURE_OP_LT:  return v <  c;
	case CSS_MQ_FEATURE_OP_LTE: return v <= c;
	case CSS_MQ_FEATURE_OP_EQ:  return v == c;
	case CSS_MQ_FEATURE_OP_GTE: return v >= c;
	case CSS_MQ_FEATURE_OP_GT:  return v >  c;
	default:                    return false;
	}
}

/* ident feature: true if the query names the client's value, or asks
 * the boolean form and the client's value is not "none"-like */
static inline bool mq_ident_feature(const css_mq_feature *feat,
		const char *client, bool bool_value)
{
	if (feat->op == CSS_MQ_FEATURE_OP_BOOL)
		return bool_value;
	if (feat->op != CSS_MQ_FEATURE_OP_EQ)
		return false;
	return mq_ident_is(&feat->value, client);
}

/* numeric feature with a fixed client value */
static inline bool mq_number_feature(const css_mq_feature *feat,
		css_fixed client)
{
	const css_mq_value *v = &feat->value;
	if (feat->op == CSS_MQ_FEATURE_OP_BOOL)
		return client != 0;
	if (v->type != CSS_MQ_VALUE_TYPE_NUM)
		return false;
	if (!mq_num_op(feat->op, v->data.num_or_ratio, client))
		return false;
	if (feat->op2 == CSS_MQ_FEATURE_OP_UNUSED)
		return true;
	if (feat->value2.type != CSS_MQ_VALUE_TYPE_NUM)
		return false;
	return mq_num_op(feat->op2, client, feat->value2.data.num_or_ratio);
}

static inline bool mq_match_feature_other(const css_mq_feature *feat,
		const css_media *media)
{
	const char *n = lwc_string_data(feat->name);
	size_t l = lwc_string_length(feat->name);
	const css_mq_value *v = &feat->value;

#define IS(s) (l == sizeof(s) - 1 && strncasecmp(n, s, l) == 0)
	if (n[0] == '-' && IS("-ns-cq")) {
		/* a container query, by number: the answer depends on the
		 * element (see css_set_container_query_fn) */
		css__cq_in_rule = css__cq_in_select = true;
		return css__cq_fn != NULL &&
				v->type == CSS_MQ_VALUE_TYPE_NUM &&
				css__cq_fn(FIXTOINT(v->data.num_or_ratio));
	}
	if (IS("orientation")) {
		return mq_ident_feature(feat,
				media->height >= media->width ?
				"portrait" : "landscape", true);
	}
	if (IS("hover") || IS("any-hover"))
		return mq_ident_feature(feat, "none", false);
	if (IS("pointer") || IS("any-pointer"))
		return mq_ident_feature(feat, "coarse", true);
	if (IS("prefers-reduced-motion"))
		return mq_ident_feature(feat, "reduce", true);
	if (IS("prefers-contrast") || IS("prefers-reduced-transparency") ||
	    IS("prefers-reduced-data"))
		return mq_ident_feature(feat, "no-preference", false);
	if (IS("forced-colors") || IS("inverted-colors"))
		return mq_ident_feature(feat, "none", false);
	if (IS("scripting"))
		return mq_ident_feature(feat, "enabled", true);
	if (IS("display-mode"))
		return mq_ident_feature(feat, "browser", true);
	if (IS("update"))
		return mq_ident_feature(feat, "fast", true);
	if (IS("overflow-block") || IS("overflow-inline"))
		return mq_ident_feature(feat, "scroll", true);
	if (IS("dynamic-range") || IS("video-dynamic-range"))
		return mq_ident_feature(feat, "standard", true);
	if (IS("color-gamut"))
		return mq_ident_feature(feat, "srgb", true);
	if (IS("color"))
		return mq_number_feature(feat, INTTOFIX(8));
	if (IS("color-index") || IS("monochrome") || IS("grid"))
		return mq_number_feature(feat, 0);
	if (IS("-webkit-device-pixel-ratio"))
		return mq_number_feature(feat, F_1);
	if (IS("-webkit-min-device-pixel-ratio"))
		return v->type == CSS_MQ_VALUE_TYPE_NUM &&
			v->data.num_or_ratio <= F_1;
	if (IS("-webkit-max-device-pixel-ratio"))
		return v->type == CSS_MQ_VALUE_TYPE_NUM &&
			v->data.num_or_ratio >= F_1;
	if (IS("resolution") || IS("device-pixel-ratio")) {
		css_fixed dppx;
		if (feat->op == CSS_MQ_FEATURE_OP_BOOL)
			return true;
		if (v->type == CSS_MQ_VALUE_TYPE_NUM) {
			dppx = v->data.num_or_ratio;
		} else if (v->type == CSS_MQ_VALUE_TYPE_DIM) {
			if (v->data.dim.unit == UNIT_DPPX)
				dppx = v->data.dim.len;
			else if (v->data.dim.unit == UNIT_DPI)
				dppx = FDIV(v->data.dim.len, INTTOFIX(96));
			else if (v->data.dim.unit == UNIT_DPCM)
				dppx = FDIV(FMUL(v->data.dim.len,
						FLTTOFIX(2.54)), INTTOFIX(96));
			else
				return false;
		} else {
			return false;
		}
		return mq_num_op(feat->op, dppx, F_1);
	}
	if (IS("aspect-ratio") || IS("device-aspect-ratio")) {
		css_fixed r;
		if (feat->op == CSS_MQ_FEATURE_OP_BOOL)
			return true;
		if (media->height <= 0)
			return false;
		r = FDIV(media->width, media->height);
		if (v->type == CSS_MQ_VALUE_TYPE_RATIO ||
		    v->type == CSS_MQ_VALUE_TYPE_NUM)
			return mq_num_op(feat->op, v->data.num_or_ratio, r);
		return false;
	}
#undef IS
	return false;
}

/**
 * Match media query features.
 *
 * \param[in] feat      Condition to match.
 * \param[in] unit_ctx  Current unit conversion context.
 * \param[in] media     Current media spec, to check against feat.
 * \return true if condition matches, otherwise false.
 */
static inline bool mq_match_feature(
		const css_mq_feature *feat,
		const css_unit_ctx *unit_ctx,
		const css_media *media,
		const css_select_strings *str)
{
	bool match;

	/* TODO: Use interned string for comparison. */
	if ((lwc_string_isequal(feat->name,
			str->width, &match) == lwc_error_ok &&
			match == true) ||
	    (lwc_string_length(feat->name) == 12 &&
	     strncasecmp(lwc_string_data(feat->name), "device-width", 12) == 0)) {
		if (!mq_match_feature_range_length_op1(feat->op, &feat->value,
					media->width, unit_ctx)) {
			return false;
		}
		return mq_match_feature_range_length_op2(feat->op2,
				&feat->value2, media->width, unit_ctx);

	} else if ((lwc_string_isequal(feat->name,
			str->height, &match) == lwc_error_ok &&
			match == true) ||
	    (lwc_string_length(feat->name) == 13 &&
	     strncasecmp(lwc_string_data(feat->name), "device-height", 13) == 0)) {
		if (!mq_match_feature_range_length_op1(feat->op, &feat->value,
				media->height, unit_ctx)) {
			return false;
		}

		return mq_match_feature_range_length_op2(feat->op2,
				&feat->value2, media->height, unit_ctx);

	} else if (lwc_string_isequal(feat->name,
			str->prefers_color_scheme, &match) == lwc_error_ok &&
			match == true) {
		if (mq_match_feature_eq_ident_op1(feat->op, &feat->value,
				media->prefers_color_scheme) ||
		    feat->op == CSS_MQ_FEATURE_OP_BOOL) {
			return true;
		}

		return false;
	}

	return mq_match_feature_other(feat, media);
}

/**
 * Match media query conditions.
 *
 * \param[in] cond      Condition to match.
 * \param[in] unit_ctx  Current unit conversion context.
 * \param[in] media     Current media spec, to check against cond.
 * \return true if condition matches, otherwise false.
 */
static inline bool mq_match_condition(
		const css_mq_cond *cond,
		const css_unit_ctx *unit_ctx,
		const css_media *media,
		const css_select_strings *str)
{
	bool matched = !cond->op;

	for (uint32_t i = 0; i < cond->nparts; i++) {
		bool part_matched;
		if (cond->parts[i]->type == CSS_MQ_FEATURE) {
			part_matched = mq_match_feature(
					cond->parts[i]->data.feat,
					unit_ctx, media, str);
		} else {
			assert(cond->parts[i]->type == CSS_MQ_COND);
			part_matched = mq_match_condition(
					cond->parts[i]->data.cond,
					unit_ctx, media, str);
		}

		if (cond->op) {
			/* OR */
			matched |= part_matched;
			if (matched) {
				break; /* Short-circuit */
			}
		} else {
			/* AND */
			matched &= part_matched;
			if (!matched) {
				break; /* Short-circuit */
			}
		}
	}

	return matched != cond->negate;
}

/**
 * Test whether media query list matches current media.
 *
 * If anything in the list matches, the list matches.  If none match
 * it doesn't match.
 *
 * \param[in] m         Media query list.
 * \param[in] unit_ctx  Current unit conversion context.
 * \param[in] media     Current media spec, to check against m.
 * \return true if media query list matches media
 */
static inline bool mq__list_match(
		const css_mq_query *m,
		const css_unit_ctx *unit_ctx,
		const css_media *media,
		const css_select_strings *str)
{
	for (; m != NULL; m = m->next) {
		/* "not" negates the whole query: type and condition */
		bool match = (m->type & media->type) != 0 &&
				(m->cond == NULL ||
				 mq_match_condition(m->cond, unit_ctx,
						media, str));
		if (match != !!m->negate_type) {
			/* We have a match, no need to look further. */
			return true;
		}
	}

	return false;
}

/**
 * Test whether the rule applies for current media.
 *
 * \param rule      Rule to test
 * \param unit_ctx  Current unit conversion context.
 * \param media     Current media spec
 * \return true iff chain's rule applies for media
 */
/* bumped whenever selection sees a different media / unit context: cached
 * @media answers (css_rule_media.mq_gen) older than this are stale */
extern uint32_t css__mq_gen;
void css__mq_cache_update(const css_unit_ctx *unit_ctx,
		const css_media *media, const css_select_strings *str);

static inline bool mq_rule_good_for_media(
		const css_rule *rule,
		const css_unit_ctx *unit_ctx,
		const css_media *media,
		const css_select_strings *str)
{
	bool applies = true;
	const css_rule *ancestor = rule;

	while (ancestor != NULL) {
		const css_rule_media *m = (const css_rule_media *) ancestor;

		if (ancestor->type == CSS_RULE_MEDIA) {
			css_rule_media *mm = (css_rule_media *) m;
			if (mm->mq_gen == css__mq_gen) {
				applies = mm->mq_applies;
			} else {
				css__cq_in_rule = false;
				applies = mq__list_match(m->media,
						unit_ctx, media, str);
				if (css__cq_in_rule == false) {
					mm->mq_applies = applies;
					mm->mq_gen = css__mq_gen;
				}
			}
			if (applies == false) {
				break;
			}
		}

		if (ancestor->ptype != CSS_RULE_PARENT_STYLESHEET) {
			ancestor = ancestor->parent;
		} else {
			ancestor = NULL;
		}
	}

	return applies;
}

#endif
