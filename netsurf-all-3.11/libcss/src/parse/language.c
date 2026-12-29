/*
 * This file is part of LibCSS.
 * Licensed under the MIT License,
 *		  http://www.opensource.org/licenses/mit-license.php
 * Copyright 2008 John-Mark Bell <jmb@netsurf-browser.org>
 */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <parserutils/utils/stack.h>

#include "stylesheet.h"
#include "lex/lex.h"
#include "parse/font_face.h"
#include "parse/important.h"
#include "bytecode/opcodes.h"
#include "parse/language.h"
#include "parse/mq.h"
#include "parse/parse.h"
#include "parse/propstrings.h"
#include "parse/properties/properties.h"
#include "parse/properties/utils.h"

#include "utils/parserutilserror.h"
#include "utils/utils.h"

typedef struct context_entry {
	css_parser_event type;		/**< Type of entry */
	void *data;			/**< Data for context */
} context_entry;

/* Event handlers */
static css_error language_handle_event(css_parser_event type,
		const parserutils_vector *tokens, void *pw);
static css_error handleStartStylesheet(css_language *c,
		const parserutils_vector *vector);
static css_error handleEndStylesheet(css_language *c,
		const parserutils_vector *vector);
static css_error handleStartRuleset(css_language *c,
		const parserutils_vector *vector);
static css_error handleEndRuleset(css_language *c,
		const parserutils_vector *vector);
static css_error handleStartAtRule(css_language *c,
		const parserutils_vector *vector);
static css_error handleEndAtRule(css_language *c,
		const parserutils_vector *vector);
static css_error handleStartBlock(css_language *c,
		const parserutils_vector *vector);
static css_error handleEndBlock(css_language *c,
		const parserutils_vector *vector);
static css_error handleBlockContent(css_language *c,
		const parserutils_vector *vector);
static css_error handleEndBlockContent(css_language *c,
		const parserutils_vector *vector);
static css_error handleDeclaration(css_language *c,
		const parserutils_vector *vector);

/* At-rule parsing */
static css_error addNamespace(css_language *c,
		lwc_string *prefix, lwc_string *uri);
static css_error lookupNamespace(css_language *c,
		lwc_string *prefix, lwc_string **uri);

static bool cssvar_is_custom(const css_token *t);

/* Selector list parsing */
static css_error parseClass(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector_detail *specific);
static css_error parseAttrib(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector_detail *specific);
static css_error parseNth(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector_detail_value *value);
/* Standard pseudo-elements that NetSurf has no rendering for */
static bool unrendered_pseudo_element(const char *n, size_t len)
{
	static const char *const names[] = {
		"backdrop", "selection", "marker",
		"file-selector-button", "cue", "cue-region", "spelling-error",
		"grammar-error", "target-text", "part", "highlight",
		"details-content", "search-text",
		"view-transition", "view-transition-group",
		"view-transition-image-pair", "view-transition-old",
		"view-transition-new", "scroll-marker", "scroll-marker-group",
		"scroll-button", "column", "picker", "picker-icon", "checkmark"
	};
	size_t i;
	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (strlen(names[i]) == len &&
				strncasecmp(names[i], n, len) == 0)
			return true;
	}
	return false;
}

static css_error parsePseudo(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		bool in_not, css_selector_detail *specific);
static css_error parseSpecific(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		bool in_not, css_selector_detail *specific);
static css_error parseAppendSpecific(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector **parent);
static css_error parseSelectorSpecifics(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector **parent);
static css_error parseTypeSelector(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_qname *qname);
static css_error parseSimpleSelector(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector **result);
static css_error parseCombinator(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_combinator *result);
static css_error parseSelector(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector **result);
static css_error parseSelectorList(css_language *c,
		const parserutils_vector *vector, css_rule *rule);

/* Declaration parsing */
static css_error parseMaskImage(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_rule *rule,
		bool shorthand);
static css_error parseProperty(css_language *c,
		const css_token *property, const parserutils_vector *vector,
		int32_t *ctx, css_rule *rule);

/**
 * Create a CSS language parser
 *
 * \param sheet	    The stylesheet object to parse for
 * \param parser    The core parser object to use
 * \param language  Pointer to location to receive parser object
 * \return CSS_OK on success,
 *	   CSS_BADPARM on bad parameters,
 *	   CSS_NOMEM on memory exhaustion
 */
css_error css__language_create(css_stylesheet *sheet, css_parser *parser,
		void **language)
{
	css_language *c;
	css_parser_optparams params;
	parserutils_error perror;
	css_error error;

	if (sheet == NULL || parser == NULL || language == NULL)
		return CSS_BADPARM;

	c = malloc(sizeof(css_language));
	if (c == NULL)
		return CSS_NOMEM;

	perror = parserutils_stack_create(sizeof(context_entry),
			STACK_CHUNK, &c->context);
	if (perror != PARSERUTILS_OK) {
		free(c);
		return css_error_from_parserutils_error(perror);
	}

	params.event_handler.handler = language_handle_event;
	params.event_handler.pw = c;
	error = css__parser_setopt(parser, CSS_PARSER_EVENT_HANDLER, &params);
	if (error != CSS_OK) {
		parserutils_stack_destroy(c->context);
		free(c);
		return error;
	}

	c->sheet = sheet;
	c->state = CHARSET_PERMITTED;
	c->default_namespace = NULL;
	c->namespaces = NULL;
	c->num_namespaces = 0;
	c->layer = 0;
	c->regprop = NULL;
	c->keyframes = NULL;
	c->in_has = false;
	c->in_rule = false;
	c->bars = 0;
	memset(c->has_table, 0, sizeof(c->has_table));
	c->strings = sheet->propstrings;

	*language = c;

	return CSS_OK;
}

/**
 * Destroy a CSS language parser
 *
 * \param language  The parser to destroy
 * \return CSS_OK on success, appropriate error otherwise
 */
css_error css__language_destroy(css_language *language)
{
	uint32_t i;

	if (language == NULL)
		return CSS_BADPARM;

	if (language->default_namespace != NULL)
		lwc_string_unref(language->default_namespace);

	if (language->namespaces != NULL) {
		for (i = 0; i < language->num_namespaces; i++) {
			lwc_string_unref(language->namespaces[i].prefix);
			lwc_string_unref(language->namespaces[i].uri);
		}

		free(language->namespaces);
	}

	parserutils_stack_destroy(language->context);

	for (uint32_t h = 0; h < CSS_HAS_TABLE; h++) {
		while (language->has_table[h] != NULL) {
			struct css_has *l = language->has_table[h];
			language->has_table[h] = l->same_hash;
			css__stylesheet_has_destroy(language->sheet, l);
		}
	}

	free(language);

	return CSS_OK;
}

void (*css_dropped_hook)(const char *what);

static css_error language_dispatch(css_parser_event type,
		const parserutils_vector *tokens, void *pw);

/* describe what was dropped: the property and its first function or word,
 * the first function (else the last pseudo) of a selector, or the at-rule */
static void report_dropped(css_parser_event type,
		const parserutils_vector *v)
{
	char name[40] = "", arg[40] = "", out[96];
	const css_token *t;
	int32_t ctx = 0;
	bool colon = false, amp = false;

	if (v == NULL || (type != CSS_PARSER_START_RULESET &&
			type != CSS_PARSER_START_ATRULE &&
			type != CSS_PARSER_DECLARATION))
		return;
	while ((t = parserutils_vector_iterate(v, &ctx)) != NULL) {
		int l = t->idata != NULL ? (int) lwc_string_length(t->idata) : 0;
		const char *d = l ? lwc_string_data(t->idata) : "";

		if (t->type == CSS_TOKEN_S)
			continue;
		if (type == CSS_PARSER_START_RULESET) {
			if (tokenIsChar(t, '&'))
				amp = true;
			if (t->type == CSS_TOKEN_FUNCTION) {
				snprintf(arg, sizeof(arg), "%.*s()", l, d);
				break;
			}
			if (colon && t->type == CSS_TOKEN_IDENT)
				snprintf(arg, sizeof(arg), "%.*s", l, d);
			colon = tokenIsChar(t, ':');
		} else if (name[0] == '\0') {
			if (l == 0) {
				snprintf(name, sizeof(name), "?%.*s",
					(int) (t->data.len < 8 ? t->data.len : 8),
					t->data.data != NULL ?
					(const char *) t->data.data : "");
				break;
			}
			snprintf(name, sizeof(name), "%.*s", l, d);
			if (type == CSS_PARSER_START_ATRULE)
				break;
		} else if (t->type == CSS_TOKEN_FUNCTION) {
			snprintf(arg, sizeof(arg), "%.*s()", l, d);
			break;
		} else if (arg[0] == '\0' && t->type == CSS_TOKEN_IDENT) {
			snprintf(arg, sizeof(arg), "%.*s", l, d);
		}
	}
	if (type == CSS_PARSER_START_RULESET)
		snprintf(out, sizeof(out), "selector %s%s%s", amp ? "&" : "",
				arg[0] ? ":" : "", arg);
	else if (type == CSS_PARSER_START_ATRULE)
		snprintf(out, sizeof(out), "@%s", name);
	else
		snprintf(out, sizeof(out), "%s%s%s", name,
				arg[0] ? ": " : "", arg);
	css_dropped_hook(out);
}

/**
 * Handler for core parser events
 *
 * \param type	  The event type
 * \param tokens  Vector of tokens read since last event, or NULL
 * \param pw	  Pointer to handler context
 * \return CSS_OK on success, CSS_INVALID to indicate parse error,
 *	   appropriate error otherwise.
 */
css_error language_handle_event(css_parser_event type,
		const parserutils_vector *tokens, void *pw)
{
	css_error error = language_dispatch(type, tokens, pw);

	if (css_dropped_hook != NULL) {
		const context_entry *e = parserutils_stack_get_current(
				((css_language *) pw)->context);
		bool in_rule = e != NULL && e->data != NULL;

		/* (declarations outside a rule are in a dropped block) */
		if (error == CSS_INVALID &&
		    (type != CSS_PARSER_DECLARATION || in_rule))
			report_dropped(type, tokens);
	}
	return error;
}

css_error language_dispatch(css_parser_event type,
		const parserutils_vector *tokens, void *pw)
{
	css_language *language = (css_language *) pw;

	switch (type) {
	case CSS_PARSER_START_STYLESHEET:
		return handleStartStylesheet(language, tokens);
	case CSS_PARSER_END_STYLESHEET:
		return handleEndStylesheet(language, tokens);
	case CSS_PARSER_START_RULESET:
		return handleStartRuleset(language, tokens);
	case CSS_PARSER_END_RULESET:
		return handleEndRuleset(language, tokens);
	case CSS_PARSER_START_ATRULE:
		return handleStartAtRule(language, tokens);
	case CSS_PARSER_END_ATRULE:
		return handleEndAtRule(language, tokens);
	case CSS_PARSER_START_BLOCK:
		return handleStartBlock(language, tokens);
	case CSS_PARSER_END_BLOCK:
		return handleEndBlock(language, tokens);
	case CSS_PARSER_BLOCK_CONTENT:
		return handleBlockContent(language, tokens);
	case CSS_PARSER_END_BLOCK_CONTENT:
		return handleEndBlockContent(language, tokens);
	case CSS_PARSER_DECLARATION:
		return handleDeclaration(language, tokens);
	}

	return CSS_OK;
}

/******************************************************************************
 * Parser stages							      *
 ******************************************************************************/

css_error handleStartStylesheet(css_language *c,
		const parserutils_vector *vector)
{
	parserutils_error perror;
	context_entry entry = { CSS_PARSER_START_STYLESHEET, NULL };

	UNUSED(vector);

	assert(c != NULL);

	perror = parserutils_stack_push(c->context, (void *) &entry);
	if (perror != PARSERUTILS_OK) {
		return css_error_from_parserutils_error(perror);
	}

	return CSS_OK;
}

css_error handleEndStylesheet(css_language *c, const parserutils_vector *vector)
{
	parserutils_error perror;
	context_entry *entry;

	UNUSED(vector);

	assert(c != NULL);

	entry = parserutils_stack_get_current(c->context);
	if (entry == NULL || entry->type != CSS_PARSER_START_STYLESHEET)
		return CSS_INVALID;

	perror = parserutils_stack_pop(c->context, NULL);
	if (perror != PARSERUTILS_OK) {
		return css_error_from_parserutils_error(perror);
	}

	return CSS_OK;
}

css_error handleStartRuleset(css_language *c, const parserutils_vector *vector)
{
	parserutils_error perror;
	css_error error;
	context_entry entry = { CSS_PARSER_START_RULESET, NULL };
	context_entry *cur;
	css_rule *parent_rule = NULL;
	css_rule *rule = NULL;

	assert(c != NULL);

	/* Retrieve parent rule from stack, if any */
	cur = parserutils_stack_get_current(c->context);
	if (cur != NULL && cur->type != CSS_PARSER_START_STYLESHEET)
		parent_rule = cur->data;

	error = css__stylesheet_rule_create(c->sheet, CSS_RULE_SELECTOR, &rule);
	if (error != CSS_OK)
		return error;
	rule->layer = c->layer;

	if (vector != NULL) {
		/* Parse selectors, if there are any */
		error = parseSelectorList(c, vector, rule);
		if (error != CSS_OK) {
			css__stylesheet_rule_destroy(c->sheet, rule);
			return error;
		}
	}

	entry.data = rule;

	perror = parserutils_stack_push(c->context, (void *) &entry);
	if (perror != PARSERUTILS_OK) {
		css__stylesheet_rule_destroy(c->sheet, rule);
		return css_error_from_parserutils_error(perror);
	}

	error = css__stylesheet_add_rule(c->sheet, rule, parent_rule);
	if (error != CSS_OK) {
		parserutils_stack_pop(c->context, NULL);
		css__stylesheet_rule_destroy(c->sheet, rule);
		return error;
	}

	/* Flag that we've had a valid rule, so @import/@namespace/@charset
	 * have no effect. */
	c->state = HAD_RULE;

	/* Rule is now owned by the sheet, so no need to destroy it */

	return CSS_OK;
}

css_error handleEndRuleset(css_language *c, const parserutils_vector *vector)
{
	parserutils_error perror;
	context_entry *entry;

	UNUSED(vector);

	assert(c != NULL);

	entry = parserutils_stack_get_current(c->context);
	if (entry == NULL || entry->type != CSS_PARSER_START_RULESET)
		return CSS_INVALID;

	perror = parserutils_stack_pop(c->context, NULL);
	if (perror != PARSERUTILS_OK) {
		return css_error_from_parserutils_error(perror);
	}

	return CSS_OK;
}

/**
 * "@ns-layer N [P];": the rules that follow are in cascade layer N (0: in
 * none), which is inside layer P.  Written by the client from \@layer.
 */
/* "inherits" and "initial-value" of the \@property rule being read */
static css_error handle_regprop(css_language *c, const css_token *ident,
		const parserutils_vector *vector, int32_t ctx)
{
	struct css_regprop *r = c->regprop;
	const char *n = lwc_string_data(ident->idata);
	size_t l = lwc_string_length(ident->idata);
	const css_token *t;
	int32_t from, count = 0;

	consumeWhitespace(vector, &ctx);
	if (l == 8 && strncasecmp(n, "inherits", 8) == 0) {
		t = parserutils_vector_iterate(vector, &ctx);
		if (t != NULL && t->type == CSS_TOKEN_IDENT)
			r->inherits = lwc_string_length(t->idata) == 4 &&
				strncasecmp(lwc_string_data(t->idata),
						"true", 4) == 0;
	} else if (l == 13 && strncasecmp(n, "initial-value", 13) == 0 &&
			r->toks == NULL) {
		from = ctx;
		while (parserutils_vector_iterate(vector, &ctx) != NULL)
			count++;
		r->toks = calloc(count ? count : 1, sizeof(css_vtok));
		if (r->toks == NULL)
			return CSS_NOMEM;
		while ((t = parserutils_vector_iterate(vector, &from)) !=
				NULL) {
			r->toks[r->ntoks].type = t->type;
			if (t->idata != NULL)
				r->toks[r->ntoks].idata =
						lwc_string_ref(t->idata);
			r->ntoks++;
		}
	}
	return CSS_OK;
}

static css_error handle_layer(css_language *c,
		const parserutils_vector *vector, int32_t ctx)
{
	css_stylesheet *sheet = c->sheet;
	struct css_layer *l;
	int v[2] = { 0, 0 };
	uint32_t i;

	for (i = 0; i < 2; i++) {
		const css_token *t;
		size_t used;
		consumeWhitespace(vector, &ctx);
		t = parserutils_vector_iterate(vector, &ctx);
		if (t == NULL)
			break;
		if (t->type != CSS_TOKEN_NUMBER)
			return CSS_INVALID;
		v[i] = FIXTOINT(css__number_from_lwc_string(t->idata, true,
				&used));
		if (v[i] < 0 || v[i] > CSS_LAYER_MAX)
			return CSS_INVALID;
	}
	c->layer = v[0];
	if (v[0] == 0)
		return CSS_OK;
	for (i = 0; i < sheet->n_layers; i++)
		if (sheet->layers[i].id == v[0])
			return CSS_OK;
	if ((sheet->n_layers & 7) == 0) {
		l = realloc(sheet->layers,
				(sheet->n_layers + 8) * sizeof(*l));
		if (l == NULL)
			return CSS_NOMEM;
		sheet->layers = l;
	}
	sheet->layers[sheet->n_layers].id = v[0];
	sheet->layers[sheet->n_layers++].parent = v[1];
	return CSS_OK;
}

/* "\@keyframes name": those in an \@media go last, that is, count only if
 * there is no other of the name */
static css_error handle_keyframes(css_language *c,
		const parserutils_vector *vector, int32_t ctx, bool in_media)
{
	struct css_keyframes *k, **pp = &c->sheet->keyframes;
	const css_token *token;

	consumeWhitespace(vector, &ctx);
	token = parserutils_vector_iterate(vector, &ctx);
	if (token == NULL || (token->type != CSS_TOKEN_IDENT &&
			token->type != CSS_TOKEN_STRING))
		return CSS_INVALID;
	k = calloc(1, sizeof(*k));
	if (k == NULL)
		return CSS_NOMEM;
	k->name = lwc_string_ref(token->idata);
	while (in_media && *pp != NULL)
		pp = &(*pp)->next;
	k->next = *pp;
	*pp = k;
	c->keyframes = k;
	return CSS_OK;
}

static bool is_keyframes(lwc_string *s)
{
	const char *d = lwc_string_data(s);
	size_t l = lwc_string_length(s);

	if (l == 17 && strncasecmp(d, "-webkit-", 8) == 0) {
		d += 8;
		l -= 8;
	}
	return l == 9 && strncasecmp(d, "keyframes", 9) == 0;
}

/* a frame of an \@keyframes rule starts: "to" and "100%" are kept */
static css_error handle_frame(css_language *c, const parserutils_vector *vector)
{
	context_entry entry = { CSS_PARSER_START_RULESET, NULL };
	const css_token *t;
	int32_t ctx = 0;
	bool to = false;
	css_error error;
	parserutils_error perror;

	while ((t = parserutils_vector_iterate(vector, &ctx)) != NULL) {
		if (t->idata == NULL)
			continue;
		if (t->type == CSS_TOKEN_IDENT &&
				lwc_string_length(t->idata) == 2 &&
				strncasecmp(lwc_string_data(t->idata),
						"to", 2) == 0) {
			to = true;
		} else if (t->type == CSS_TOKEN_PERCENTAGE) {
			size_t used;
			if (css__number_from_lwc_string(t->idata, false,
					&used) == INTTOFIX(100))
				to = true;
		}
	}
	if (!to)
		return CSS_INVALID;
	if (c->keyframes->to == NULL) {
		error = css__stylesheet_rule_create(c->sheet,
				CSS_RULE_SELECTOR, &c->keyframes->to);
		if (error != CSS_OK)
			return error;
		c->keyframes->to->ptype = CSS_RULE_PARENT_RULE;
	}
	entry.data = c->keyframes->to;
	perror = parserutils_stack_push(c->context, (void *) &entry);
	return css_error_from_parserutils_error(perror);
}

css_error handleStartAtRule(css_language *c, const parserutils_vector *vector)
{
	parserutils_error perror;
	context_entry entry = { CSS_PARSER_START_ATRULE, NULL };
	const css_token *token = NULL;
	const css_token *atkeyword = NULL;
	int32_t ctx = 0;
	bool match = false;
	css_rule *rule;
	css_error error;

	/* vector contains: ATKEYWORD ws any0 */

	assert(c != NULL);

	c->regprop = NULL;
	c->keyframes = NULL;
	atkeyword = parserutils_vector_iterate(vector, &ctx);

	consumeWhitespace(vector, &ctx);

	/* We now have an ATKEYWORD and the context for the start of any0, if
	 * there is one */
	assert(atkeyword != NULL && atkeyword->type == CSS_TOKEN_ATKEYWORD);

	if (lwc_string_caseless_isequal(atkeyword->idata, c->strings[CHARSET],
			&match) == lwc_error_ok && match) {
		if (c->state == CHARSET_PERMITTED) {
			const css_token *charset;

			/* any0 = STRING */
			if (ctx == 0)
				return CSS_INVALID;

			charset = parserutils_vector_iterate(vector, &ctx);
			if (charset == NULL ||
					charset->type != CSS_TOKEN_STRING)
				return CSS_INVALID;

			token = parserutils_vector_iterate(vector, &ctx);
			if (token != NULL)
				return CSS_INVALID;

			error = css__stylesheet_rule_create(c->sheet,
					CSS_RULE_CHARSET, &rule);
			if (error != CSS_OK)
				return error;

			error = css__stylesheet_rule_set_charset(c->sheet, rule,
					charset->idata);
			if (error != CSS_OK) {
				css__stylesheet_rule_destroy(c->sheet, rule);
				return error;
			}

			error = css__stylesheet_add_rule(c->sheet, rule, NULL);
			if (error != CSS_OK) {
				css__stylesheet_rule_destroy(c->sheet, rule);
				return error;
			}

			/* Rule is now owned by the sheet,
			 * so no need to destroy it */

			c->state = IMPORT_PERMITTED;
		} else {
			return CSS_INVALID;
		}
	} else if (lwc_string_caseless_isequal(atkeyword->idata,
			c->strings[LIBCSS_IMPORT], &match) == lwc_error_ok &&
			match) {
		if (c->state <= IMPORT_PERMITTED) {
			lwc_string *url;
			css_mq_query *media = NULL;

			/* any0 = (STRING | URI) ws (media query)? */
			const css_token *uri =
				parserutils_vector_iterate(vector, &ctx);
			if (uri == NULL || (uri->type != CSS_TOKEN_STRING &&
					uri->type != CSS_TOKEN_URI))
				return CSS_INVALID;

			consumeWhitespace(vector, &ctx);

			/* Parse media list */
			error = css__mq_parse_media_list(
					c->strings, vector, &ctx, &media);
			if (error == CSS_NOMEM) {
				return error;
			} else if (media == NULL) {
				/* Fall back to default media: "all". */
				media = calloc(1, sizeof(*media));
				if (media == NULL) {
					return CSS_NOMEM;
				}
				media->type = CSS_MEDIA_ALL;
			}

			/* Create rule */
			error = css__stylesheet_rule_create(c->sheet,
					CSS_RULE_IMPORT, &rule);
			if (error != CSS_OK) {
				css__mq_query_destroy(media);
				return error;
			}

			/* Resolve import URI */
			error = c->sheet->resolve(c->sheet->resolve_pw,
					c->sheet->url,
					uri->idata, &url);
			if (error != CSS_OK) {
				css__stylesheet_rule_destroy(c->sheet, rule);
				css__mq_query_destroy(media);
				return error;
			}

			/* Inform rule of it */
			error = css__stylesheet_rule_set_nascent_import(c->sheet,
					rule, url, media);
			if (error != CSS_OK) {
				lwc_string_unref(url);
				css__stylesheet_rule_destroy(c->sheet, rule);
				css__mq_query_destroy(media);
				return error;
			}

			/* Inform client of need for import */
			if (c->sheet->import != NULL) {
				error = c->sheet->import(c->sheet->import_pw,
						c->sheet, url);
				if (error != CSS_OK) {
					lwc_string_unref(url);
					css__stylesheet_rule_destroy(c->sheet,
							rule);
					return error;
				}
			}

			/* No longer care about url */
			lwc_string_unref(url);

			/* Add rule to sheet */
			error = css__stylesheet_add_rule(c->sheet, rule, NULL);
			if (error != CSS_OK) {
				css__stylesheet_rule_destroy(c->sheet, rule);
				return error;
			}

			/* Rule is now owned by the sheet,
			 * so no need to destroy it */

			c->state = IMPORT_PERMITTED;
		} else {
			return CSS_INVALID;
		}
	} else if (lwc_string_caseless_isequal(atkeyword->idata,
			c->strings[NAMESPACE], &match) == lwc_error_ok &&
			match) {
		if (c->state <= NAMESPACE_PERMITTED) {
			lwc_string *prefix = NULL;

			/* any0 = (IDENT ws)? (STRING | URI) ws */

			token = parserutils_vector_iterate(vector, &ctx);
			if (token == NULL)
				return CSS_INVALID;

			if (token->type == CSS_TOKEN_IDENT) {
				prefix = token->idata;

				consumeWhitespace(vector, &ctx);

				token = parserutils_vector_iterate(vector,
						&ctx);
			}

			if (token == NULL || (token->type != CSS_TOKEN_STRING &&
					token->type != CSS_TOKEN_URI)) {
				return CSS_INVALID;
			}

			consumeWhitespace(vector, &ctx);

			error = addNamespace(c, prefix, token->idata);
			if (error != CSS_OK)
				return error;

			c->state = NAMESPACE_PERMITTED;

			/* Namespaces are special, and do not generate rules (but
			 * the end of this one still pops an entry) */
			rule = NULL;
		} else {
			return CSS_INVALID;
		}
	} else if (lwc_string_length(atkeyword->idata) == 8 &&
			memcmp(lwc_string_data(atkeyword->idata),
				"ns-layer", 8) == 0) {
		error = handle_layer(c, vector, ctx);
		if (error != CSS_OK)
			return error;
		rule = NULL;
	} else if (lwc_string_length(atkeyword->idata) == 8 &&
			strncasecmp(lwc_string_data(atkeyword->idata),
				"property", 8) == 0) {
		token = parserutils_vector_iterate(vector, &ctx);
		if (!cssvar_is_custom(token))
			return CSS_INVALID;
		c->regprop = css__regprop_add(c->sheet, token->idata);
		if (c->regprop == NULL)
			return CSS_NOMEM;
		c->state = HAD_RULE;
		rule = NULL;
	} else if (is_keyframes(atkeyword->idata)) {
		error = handle_keyframes(c, vector, ctx, false);
		if (error != CSS_OK)
			return error;
		c->state = HAD_RULE;
		rule = NULL;
	} else if (lwc_string_caseless_isequal(atkeyword->idata, c->strings[MEDIA],
			&match) == lwc_error_ok && match) {
		css_mq_query *media = NULL;

		/* any0 = media query */
		error = css__mq_parse_media_list(
				c->strings, vector, &ctx, &media);
		if (error != CSS_OK)
			return error;

		error = css__stylesheet_rule_create(c->sheet,
				CSS_RULE_MEDIA, &rule);
		if (error != CSS_OK) {
			css__mq_query_destroy(media);
			return error;
		}

		error = css__stylesheet_rule_set_media(c->sheet, rule, media);
		if (error != CSS_OK) {
			css__stylesheet_rule_destroy(c->sheet, rule);
			css__mq_query_destroy(media);
			return error;
		}

		error = css__stylesheet_add_rule(c->sheet, rule, NULL);
		if (error != CSS_OK) {
			css__stylesheet_rule_destroy(c->sheet, rule);
			return error;
		}

		/* Rule is now owned by the sheet,
		 * so no need to destroy it */

		c->state = HAD_RULE;
	} else if (lwc_string_caseless_isequal(atkeyword->idata,
			c->strings[FONT_FACE], &match) == lwc_error_ok &&
			match) {
		error = css__stylesheet_rule_create(c->sheet,
				CSS_RULE_FONT_FACE, &rule);
		if (error != CSS_OK)
			return error;

		consumeWhitespace(vector, &ctx);

		error = css__stylesheet_add_rule(c->sheet, rule, NULL);
		if (error != CSS_OK) {
			css__stylesheet_rule_destroy(c->sheet, rule);
			return error;
		}

		/* Rule is now owned by the sheet,
		 * so no need to destroy it */

		c->state = HAD_RULE;
	} else if (lwc_string_caseless_isequal(atkeyword->idata, c->strings[PAGE],
			&match) == lwc_error_ok && match) {
		const css_token *token;

		/* any0 = (':' IDENT)? ws */

		error = css__stylesheet_rule_create(c->sheet,
				CSS_RULE_PAGE, &rule);
		if (error != CSS_OK)
			return error;

		consumeWhitespace(vector, &ctx);

		token = parserutils_vector_peek(vector, ctx);
		if (token != NULL) {
			css_selector *sel = NULL;

			error = parseSelector(c, vector, &ctx, &sel);
			if (error != CSS_OK) {
				css__stylesheet_rule_destroy(c->sheet, rule);
				return error;
			}

			error = css__stylesheet_rule_set_page_selector(c->sheet,
					rule, sel);
			if (error != CSS_OK) {
				css__stylesheet_selector_destroy(c->sheet, sel);
				css__stylesheet_rule_destroy(c->sheet, rule);
				return error;
			}
		}

		error = css__stylesheet_add_rule(c->sheet, rule, NULL);
		if (error != CSS_OK) {
			css__stylesheet_rule_destroy(c->sheet, rule);
			return error;
		}

		/* Rule is now owned by the sheet,
		 * so no need to destroy it */

		c->state = HAD_RULE;
	} else {
		return CSS_INVALID;
	}

	entry.data = rule;

	perror = parserutils_stack_push(c->context, (void *) &entry);
	if (perror != PARSERUTILS_OK) {
		return css_error_from_parserutils_error(perror);
	}

	return CSS_OK;
}

css_error handleEndAtRule(css_language *c, const parserutils_vector *vector)
{
	parserutils_error perror;
	context_entry *entry;

	UNUSED(vector);

	assert(c != NULL);
	c->regprop = NULL;
	c->keyframes = NULL;

	entry = parserutils_stack_get_current(c->context);
	if (entry == NULL || entry->type != CSS_PARSER_START_ATRULE)
		return CSS_INVALID;

	perror = parserutils_stack_pop(c->context, NULL);
	if (perror != PARSERUTILS_OK) {
		return css_error_from_parserutils_error(perror);
	}

	return CSS_OK;
}

css_error handleStartBlock(css_language *c, const parserutils_vector *vector)
{
	parserutils_error perror;
	context_entry entry = { CSS_PARSER_START_BLOCK, NULL };
	context_entry *cur;

	UNUSED(vector);

	/* If the current item on the stack isn't a block,
	 * then clone its data field. This ensures that the relevant rule
	 * is available when parsing the block contents. */
	cur = parserutils_stack_get_current(c->context);
	if (cur != NULL && cur->type != CSS_PARSER_START_BLOCK)
		entry.data = cur->data;

	perror = parserutils_stack_push(c->context, (void *) &entry);
	if (perror != PARSERUTILS_OK) {
		return css_error_from_parserutils_error(perror);
	}

	return CSS_OK;
}

css_error handleEndBlock(css_language *c, const parserutils_vector *vector)
{
	parserutils_error perror;
	context_entry *entry;
	css_rule *rule;

	entry = parserutils_stack_get_current(c->context);
	if (entry == NULL || entry->type != CSS_PARSER_START_BLOCK)
		return CSS_INVALID;

	rule = entry->data;

	perror = parserutils_stack_pop(c->context, NULL);
	if (perror != PARSERUTILS_OK) {
		return css_error_from_parserutils_error(perror);
	}

	/* an \@keyframes in an \@media */
	entry = parserutils_stack_get_current(c->context);
	if (rule == NULL && c->keyframes != NULL && entry != NULL &&
			entry->type == CSS_PARSER_START_RULESET) {
		c->keyframes = NULL;
		return handleEndRuleset(c, vector);
	}

	/* If the block we just popped off the stack was associated with a
	 * non-block stack entry, and that entry is not a top-level statement,
	 * then report the end of that entry, too. */
	if (rule != NULL && rule->ptype != CSS_RULE_PARENT_STYLESHEET) {
		if (rule->type == CSS_RULE_SELECTOR)
			return handleEndRuleset(c, vector);
	}

	return CSS_OK;
}

css_error handleBlockContent(css_language *c, const parserutils_vector *vector)
{
	context_entry *entry;
	css_rule *rule;

	/* Block content comprises either declarations (if the current block is
	 * associated with @page, @font-face or a selector), or rulesets (if the
	 * current block is associated with @media). */

	if (c->regprop != NULL)
		return handleDeclaration(c, vector);

	entry = parserutils_stack_get_current(c->context);
	if (c->keyframes != NULL && entry != NULL && entry->data == NULL)
		return handle_frame(c, vector);
	if (entry == NULL || entry->data == NULL)
		return CSS_INVALID;

	rule = entry->data;
	if (rule == NULL || (rule->type != CSS_RULE_SELECTOR &&
			rule->type != CSS_RULE_PAGE &&
			rule->type != CSS_RULE_MEDIA &&
			rule->type != CSS_RULE_FONT_FACE))
		return CSS_INVALID;

	if (rule->type == CSS_RULE_MEDIA) {
		const css_token *t;
		int32_t ctx = 0;

		consumeWhitespace(vector, &ctx);
		t = parserutils_vector_iterate(vector, &ctx);
		if (t != NULL && t->type == CSS_TOKEN_ATKEYWORD &&
				is_keyframes(t->idata)) {
			context_entry e = { CSS_PARSER_START_RULESET, NULL };
			css_error error = handle_keyframes(c, vector, ctx,
					true);
			if (error != CSS_OK)
				return error;
			return css_error_from_parserutils_error(
				parserutils_stack_push(c->context,
						(void *) &e));
		}
		/* Expect rulesets */
		return handleStartRuleset(c, vector);
	} else {
		/* Expect declarations */
		return handleDeclaration(c, vector);
	}

	return CSS_OK;
}

css_error handleEndBlockContent(css_language *c, const parserutils_vector *vector)
{
	context_entry *entry;
	parserutils_error perror;
	css_error ret;

	/* First we call handleBlockContent() to deal with any intermediate
	 * tokens we have left
	 */
	ret = handleBlockContent(c, vector);
	if (ret != CSS_OK) {
		return ret;
	}

	/* Our goal here is to ensure that the language parse stack is in the
	 * right state.  We've encountered the end of a BlockContent such as
	 * @media ... { ... }
	 * and we need to ensure that the language stack reflects the end of
	 * that block, not any unfinished business within it such as
	 * @media ... { d }
	 */

	entry = parserutils_stack_get_current(c->context);
	while (entry != NULL && entry->type != CSS_PARSER_START_BLOCK) {
		perror = parserutils_stack_pop(c->context, NULL);
		if (perror != PARSERUTILS_OK) {
			return css_error_from_parserutils_error(perror);
		}
		entry = parserutils_stack_get_current(c->context);
	}

	return CSS_OK;
}

/******************************************************************************
 * CSS custom properties (--name) and var()                                   *
 *                                                                            *
 * A light approximation of CSS Variables done at parse time: custom          *
 * property values are recorded as token lists, and var() references are     *
 * expanded before the ordinary property parser sees the declaration.        *
 *                                                                            *
 * Lookup order: a definition in the same rule, then the document-wide       *
 * table.  Top-level :root/html/body/ * rules define the table; other rules  *
 * only add names it does not have yet (so dark-mode and component overrides *
 * don't clobber the page theme).  No true per-element cascade.              *
 ******************************************************************************/

#define CSSVAR_MAX 8192
#define CSSVAR_DEPTH 16
#define CSSVAR_MAX_TOKENS 4096

typedef struct css_var {
	lwc_string *name;
	css_token *toks;
	int32_t ntoks;
	bool root;
	struct css_var *next;
	struct css_var *hnext;		/* global table hash chain */
} css_var;

static css_var *cssvar_global;
/* index of the global table: names are interned, so the string pointer
 * identifies the name (pages define thousands of custom properties) */
#define CSSVAR_HASH 2048
static css_var *cssvar_hash[CSSVAR_HASH];

static inline unsigned cssvar_hash_of(const lwc_string *name)
{
	uintptr_t p = (uintptr_t) name;
	return (unsigned) ((p >> 3) ^ (p >> 14)) & (CSSVAR_HASH - 1);
}

static css_var *cssvar_find_global(lwc_string *name)
{
	css_var *v;
	for (v = cssvar_hash[cssvar_hash_of(name)]; v != NULL; v = v->hnext)
		if (v->name == name)
			return v;
	return NULL;
}
static int cssvar_count;
static css_var *cssvar_local;		/* definitions in current rule */
static const css_rule *cssvar_local_rule;

static void cssvar_free_toks(css_token *t, int32_t n)
{
	int32_t i;
	for (i = 0; i < n; i++)
		if (t[i].idata != NULL)
			lwc_string_unref(t[i].idata);
	free(t);
}

static void cssvar_clear_local(void)
{
	while (cssvar_local != NULL) {
		css_var *v = cssvar_local;
		cssvar_local = v->next;
		lwc_string_unref(v->name);
		cssvar_free_toks(v->toks, v->ntoks);
		free(v);
	}
	cssvar_local_rule = NULL;
}

static css_var *cssvar_find(css_var *list, lwc_string *name)
{
	for (; list != NULL; list = list->next) {
		bool m = false;
		if (list->name == name ||
		    (lwc_string_isequal(list->name, name, &m) ==
		     lwc_error_ok && m))
			return list;
	}
	return NULL;
}

static bool cssvar_is_custom(const css_token *t)
{
	return t != NULL && t->type == CSS_TOKEN_IDENT && t->idata != NULL &&
		lwc_string_length(t->idata) > 2 &&
		lwc_string_data(t->idata)[0] == '-' &&
		lwc_string_data(t->idata)[1] == '-';
}

static bool cssvar_is_func(const css_token *t, const char *name)
{
	return t != NULL && t->type == CSS_TOKEN_FUNCTION &&
		t->idata != NULL &&
		lwc_string_length(t->idata) == strlen(name) &&
		strncasecmp(lwc_string_data(t->idata), name,
			    strlen(name)) == 0;
}

/* Is the rule a top-level :root / html / body / * rule? */
static bool cssvar_rule_is_root(const css_rule *rule)
{
	const css_rule_selector *rs = (const css_rule_selector *) rule;
	uint32_t i;

	if (rule->type != CSS_RULE_SELECTOR ||
	    rule->ptype != CSS_RULE_PARENT_STYLESHEET)
		return false;
	for (i = 0; i < rule->items; i++) {
		const css_selector *s = rs->selectors[i];
		const css_selector_detail *d;
		const char *el;
		size_t ell;

		if (s == NULL || s->combinator != NULL)
			continue;
		d = &s->data;
		if (d->type != CSS_SELECTOR_ELEMENT || d->qname.name == NULL)
			continue;
		el = lwc_string_data(d->qname.name);
		ell = lwc_string_length(d->qname.name);
		if (!((ell == 1 && el[0] == '*') ||
		      (ell == 4 && strncasecmp(el, "html", 4) == 0) ||
		      (ell == 4 && strncasecmp(el, "body", 4) == 0)))
			continue;
		/* only :root / :host may follow */
		while (d->next) {
			d++;
			if (d->type != CSS_SELECTOR_PSEUDO_CLASS ||
			    d->qname.name == NULL)
				break;
			el = lwc_string_data(d->qname.name);
			ell = lwc_string_length(d->qname.name);
			if (!((ell == 4 && strncasecmp(el, "root", 4) == 0) ||
			      (ell == 4 && strncasecmp(el, "host", 4) == 0)))
				break;
		}
		if (!d->next)
			return true;
	}
	return false;
}

static bool cssvar_lwc_has(lwc_string *l, const char *word)
{
	size_t i, n, wl = strlen(word);
	const char *d;
	if (l == NULL)
		return false;
	d = lwc_string_data(l);
	n = lwc_string_length(l);
	for (i = 0; i + wl <= n; i++)
		if (strncasecmp(d + i, word, wl) == 0)
			return true;
	return false;
}

/* Selector is for a dark colour scheme (e.g. [data-color-mode=dark],
 * .dark-theme): skip it, NetSurf shows pages in their light scheme */
static bool cssvar_rule_is_dark(const css_rule *rule)
{
	const css_rule_selector *rs = (const css_rule_selector *) rule;
	uint32_t i;

	if (rule->type != CSS_RULE_SELECTOR)
		return false;
	for (i = 0; i < rule->items; i++) {
		const css_selector *s;
		for (s = rs->selectors[i]; s != NULL; s = s->combinator) {
			const css_selector *ss = s;
			const css_selector_detail *d = &ss->data;
			for (;;) {
				if (cssvar_lwc_has(d->qname.name, "dark") ||
				    (d->value_type ==
				     CSS_SELECTOR_DETAIL_VALUE_STRING &&
				     cssvar_lwc_has(d->value.string, "dark")))
					return true;
				if (!d->next)
					break;
				d++;
			}
		}
	}
	return false;
}

/* Record "--name: tokens" from vector[*ctx ...] */
static void cssvar_define(const css_rule *rule, const css_token *ident,
		const parserutils_vector *vector, int32_t *ctx, bool global)
{
	const css_token *t;
	css_token *toks = NULL;
	int32_t n = 0, cap = 0, end;
	bool root = cssvar_rule_is_root(rule);
	css_var *v;

	while ((t = parserutils_vector_iterate(vector, ctx)) != NULL) {
		if (n == cap) {
			css_token *nt;
			cap = cap ? cap * 2 : 16;
			if (cap > CSSVAR_MAX_TOKENS)
				break;
			nt = realloc(toks, cap * sizeof(css_token));
			if (nt == NULL)
				break;
			toks = nt;
		}
		toks[n] = *t;
		toks[n].data.data = NULL;
		toks[n].data.len = 0;
		if (toks[n].idata != NULL)
			lwc_string_ref(toks[n].idata);
		n++;
	}
	/* trim whitespace and "!important" */
	end = n;
	while (end > 0 && toks[end - 1].type == CSS_TOKEN_S)
		end--;
	if (end >= 2 && toks[end - 1].type == CSS_TOKEN_IDENT &&
	    tokenIsChar(&toks[end - 2], '!')) {
		end -= 2;
		while (end > 0 && toks[end - 1].type == CSS_TOKEN_S)
			end--;
	}
	{
		int32_t i;
		for (i = end; i < n; i++)
			if (toks[i].idata != NULL)
				lwc_string_unref(toks[i].idata);
		n = end;
	}

	/* rule-local copy, for var() later in the same block */
	if (cssvar_local_rule != rule)
		cssvar_clear_local();
	cssvar_local_rule = rule;
	v = calloc(1, sizeof(*v));
	if (v != NULL) {
		int32_t i;
		v->name = lwc_string_ref(ident->idata);
		v->toks = malloc((n ? n : 1) * sizeof(css_token));
		if (v->toks != NULL) {
			memcpy(v->toks, toks, n * sizeof(css_token));
			for (i = 0; i < n; i++)
				if (v->toks[i].idata != NULL)
					lwc_string_ref(v->toks[i].idata);
			v->ntoks = n;
			v->next = cssvar_local;
			cssvar_local = v;
		} else {
			lwc_string_unref(v->name);
			free(v);
		}
	}

	/* document-wide table */
	if (!global) {
		cssvar_free_toks(toks, n);
		return;
	}
	if (cssvar_rule_is_dark(rule)) {
		cssvar_free_toks(toks, n);
		return;
	}
	v = cssvar_find_global(ident->idata);
	if (v != NULL) {
		if (root || !v->root) {
			if (!root && v != NULL) {
				/* first non-root definition wins */
				cssvar_free_toks(toks, n);
				return;
			}
			cssvar_free_toks(v->toks, v->ntoks);
			v->toks = toks;
			v->ntoks = n;
			v->root = root;
			return;
		}
		cssvar_free_toks(toks, n);
		return;
	}
	if (cssvar_count >= CSSVAR_MAX) {
		cssvar_free_toks(toks, n);
		return;
	}
	v = calloc(1, sizeof(*v));
	if (v == NULL) {
		cssvar_free_toks(toks, n);
		return;
	}
	v->name = lwc_string_ref(ident->idata);
	v->toks = toks;
	v->ntoks = n;
	v->root = root;
	v->next = cssvar_global;
	cssvar_global = v;
	{
		unsigned h = cssvar_hash_of(v->name);
		v->hnext = cssvar_hash[h];
		cssvar_hash[h] = v;
	}
	cssvar_count++;
}

/* index just past the ')' matching the function/paren opened before i */
static int32_t cssvar_close(const css_token *const *t, int32_t i, int32_t n)
{
	int depth = 1;
	for (; i < n; i++) {
		if (t[i]->type == CSS_TOKEN_FUNCTION || tokenIsChar(t[i], '('))
			depth++;
		else if (tokenIsChar(t[i], ')') && --depth == 0)
			return i;
	}
	return -1;
}

static bool cssvar_expand(const css_token *const *t, int32_t n,
		parserutils_vector *out, int depth, int32_t *budget);

static bool cssvar_is_initial(const css_var *v)
{
	return v->ntoks == 1 && v->toks[0].type == CSS_TOKEN_IDENT &&
		v->toks[0].idata != NULL &&
		lwc_string_length(v->toks[0].idata) == 7 &&
		strncasecmp(lwc_string_data(v->toks[0].idata), "initial", 7) == 0;
}

static void cssvar_truncate(parserutils_vector *out, size_t mark)
{
	size_t len = 0;
	parserutils_vector_get_length(out, &len);
	while (len-- > mark)
		parserutils_vector_remove_last(out);
}

static const css_var *cssvar_active[CSSVAR_DEPTH + 2];
static int cssvar_nactive;

static bool cssvar_is_active(const css_var *v)
{
	int i;
	for (i = 0; i < cssvar_nactive; i++)
		if (cssvar_active[i] == v)
			return true;
	return false;
}

static bool cssvar_expand_var(const css_var *v, parserutils_vector *out,
		int depth, int32_t *budget)
{
	const css_token **p;
	int32_t i;
	bool ok;
	if (v->ntoks == 0)
		return true;
	if (cssvar_nactive > CSSVAR_DEPTH)
		return false;
	p = malloc(v->ntoks * sizeof(*p));
	if (p == NULL)
		return false;
	for (i = 0; i < v->ntoks; i++)
		p[i] = &v->toks[i];
	cssvar_active[cssvar_nactive++] = v;
	ok = cssvar_expand(p, v->ntoks, out, depth + 1, budget);
	cssvar_nactive--;
	free(p);
	return ok;
}

static bool cssvar_expand(const css_token *const *t, int32_t n,
		parserutils_vector *out, int depth, int32_t *budget)
{
	int32_t i;

	if (depth > CSSVAR_DEPTH)
		return false;
	for (i = 0; i < n; i++) {
		if (cssvar_is_func(t[i], "var")) {
			int32_t j = i + 1, close, fb = -1;
			const css_token *name;
			const css_var *v;

			close = cssvar_close(t, j, n);
			if (close < 0)
				return false;
			while (j < close && t[j]->type == CSS_TOKEN_S)
				j++;
			name = j < close ? t[j] : NULL;
			if (!cssvar_is_custom(name))
				return false;
			for (j++; j < close; j++) {
				if (tokenIsChar(t[j], ',')) {
					fb = j + 1;
					break;
				}
			}
			v = cssvar_find(cssvar_local, name->idata);
			if (v == NULL || cssvar_is_active(v))
				v = cssvar_find_global(name->idata);
			/* a reference cycle makes the variable invalid */
			if (v != NULL && cssvar_is_active(v))
				v = NULL;
			{
				/* a value of just "initial" is the guaranteed-invalid
				 * value; a value that cannot be substituted is
				 * invalid too: both fall back, as in browsers (the
				 * light-dark() polyfill relies on this) */
				bool ok = false;
				size_t mark = 0;
				parserutils_vector_get_length(out, &mark);
				if (v != NULL && cssvar_is_initial(v)) {
					ok = false;
				} else if (v != NULL && v->ntoks > 0) {
					ok = cssvar_expand_var(v, out, depth, budget);
					if (!ok)
						cssvar_truncate(out, mark);
				} else if (v != NULL) {
					ok = true;	/* empty value */
				}
				if (!ok) {
					if (fb < 0)
						return false;	/* no fallback */
					while (fb < close && t[fb]->type == CSS_TOKEN_S)
						fb++;
					if (!cssvar_expand(t + fb, close - fb, out,
							   depth + 1, budget))
						return false;
				}
			}
			i = close;
		} else {
			if (--(*budget) < 0)
				return false;
			if (parserutils_vector_append(out, (void *) t[i]) !=
			    PARSERUTILS_OK)
				return false;
		}
	}
	return true;
}

/* Does the rest of the declaration use var()? */
static bool cssvar_uses_var(const parserutils_vector *vector, int32_t ctx)
{
	const css_token *t;
	while ((t = parserutils_vector_iterate(vector, &ctx)) != NULL)
		if (cssvar_is_func(t, "var"))
			return true;
	return false;
}

static css_error parsePropertyCalc(css_language *c, const css_token *ident,
		const parserutils_vector *vector, int32_t *ctx, css_rule *rule);

/* see select/vars.c: parse "name: toks" in sheet's context */
css_error css__parse_var_value(css_stylesheet *sheet, lwc_string *name,
		const css_vtok *toks, int32_t ntoks, css_style **style)
{
	css_language c;
	parserutils_vector *vec = NULL;
	css_rule *r = NULL;
	css_token ident;
	int32_t i, ctx = 0;
	css_error error;

	*style = NULL;
	memset(&c, 0, sizeof(c));
	c.sheet = sheet;
	c.strings = sheet->propstrings;
	c.state = HAD_RULE;

	/* an empty var() leaves whitespace at either end: drop it */
	while (ntoks > 0 && toks[0].type == CSS_TOKEN_S) {
		toks++;
		ntoks--;
	}
	while (ntoks > 0 && toks[ntoks - 1].type == CSS_TOKEN_S)
		ntoks--;

	if (parserutils_vector_create(sizeof(css_token), ntoks + 1, &vec) !=
			PARSERUTILS_OK)
		return CSS_NOMEM;
	for (i = 0; i < ntoks; i++) {
		css_token t;
		memset(&t, 0, sizeof(t));
		t.type = toks[i].type;
		t.idata = toks[i].idata;
		if (parserutils_vector_append(vec, &t) != PARSERUTILS_OK) {
			parserutils_vector_destroy(vec);
			return CSS_NOMEM;
		}
	}
	memset(&ident, 0, sizeof(ident));
	ident.type = CSS_TOKEN_IDENT;
	ident.idata = name;

	error = css__stylesheet_rule_create(sheet, CSS_RULE_SELECTOR, &r);
	if (error == CSS_OK)
		error = parsePropertyCalc(&c, &ident, vec, &ctx, r);
	if (error == CSS_OK) {
		css_rule_selector *rs = (css_rule_selector *) r;
		*style = rs->style;
		rs->style = NULL;
		if (*style == NULL)
			error = CSS_INVALID;
	}
	if (r != NULL)
		css__stylesheet_rule_destroy(sheet, r);
	parserutils_vector_destroy(vec);
	return error;
}

static void cssvar_blob_free(css_varblob *b)
{
	int32_t i;
	if (b == NULL)
		return;
	if (b->name != NULL)
		lwc_string_unref(b->name);
	for (i = 0; i < b->ntoks; i++)
		if (b->toks[i].idata != NULL)
			lwc_string_unref(b->toks[i].idata);
	free(b->toks);
	free(b->longhands);
	free(b);
}

/* record a declaration using var() (custom == false) or a custom property
 * definition as tokens, for the cascade to resolve per element */
static css_error cssvar_emit(css_language *c, css_rule *rule,
		const css_token *ident, const parserutils_vector *vector,
		int32_t ctx, bool custom)
{
	const css_token *t;
	const css_token **pt = NULL;
	css_vtok *toks = NULL;
	int32_t n = 0, cap = 0, end, start, i, found;
	bool important = false;
	css_varblob *b = NULL;
	css_style *style = NULL;
	uint32_t idx, hash;
	css_error error;

	while ((t = parserutils_vector_iterate(vector, &ctx)) != NULL) {
		if (n == cap) {
			const css_token **np;
			cap = cap ? cap * 2 : 16;
			if (cap > CSSVAR_MAX_TOKENS * 2) {
				free(pt);
				return CSS_INVALID;
			}
			np = realloc(pt, cap * sizeof(*pt));
			if (np == NULL) {
				free(pt);
				return CSS_NOMEM;
			}
			pt = np;
		}
		pt[n++] = t;
	}

	/* trim whitespace and "!important" */
	end = n;
	while (end > 0 && pt[end - 1]->type == CSS_TOKEN_S)
		end--;
	if (end >= 2 && pt[end - 1]->type == CSS_TOKEN_IDENT &&
	    lwc_string_length(pt[end - 1]->idata) == 9 &&
	    strncasecmp(lwc_string_data(pt[end - 1]->idata),
			"important", 9) == 0) {
		int32_t bang = end - 2;
		while (bang > 0 && pt[bang]->type == CSS_TOKEN_S)
			bang--;
		if (tokenIsChar(pt[bang], '!')) {
			important = true;
			end = bang;
			while (end > 0 && pt[end - 1]->type == CSS_TOKEN_S)
				end--;
		}
	}
	start = 0;
	while (start < end && pt[start]->type == CSS_TOKEN_S)
		start++;
	n = end - start;
	if (!custom && n == 0) {
		free(pt);
		return CSS_INVALID;
	}

	toks = malloc((n ? n : 1) * sizeof(css_vtok));
	if (toks == NULL) {
		free(pt);
		return CSS_NOMEM;
	}
	hash = 2166136261u ^ (uint32_t) (uintptr_t) ident->idata;
	for (i = 0; i < n; i++) {
		toks[i].type = pt[start + i]->type;
		toks[i].idata = pt[start + i]->idata;
		hash = (hash ^ toks[i].type) * 16777619u;
		hash = (hash ^ (uint32_t) (uintptr_t) toks[i].idata) *
				16777619u;
	}
	free(pt);

	/* the same declaration seen before in this sheet: share it */
	found = css__stylesheet_varblob_find(c->sheet, ident->idata, toks, n,
			hash);
	if (found >= 0) {
		free(toks);
		idx = (uint32_t) found;
		goto emit;
	}

	for (i = 0; i < n; i++)
		if (toks[i].idata != NULL)
			lwc_string_ref(toks[i].idata);
	b = calloc(1, sizeof(*b));
	if (b == NULL) {
		for (i = 0; i < n; i++)
			if (toks[i].idata != NULL)
				lwc_string_unref(toks[i].idata);
		free(toks);
		return CSS_NOMEM;
	}
	b->sheet = c->sheet;
	b->name = lwc_string_ref(ident->idata);
	b->toks = toks;
	b->ntoks = n;
	b->hash = hash;

	if (!custom) {
		/* the longhands it sets: those of "name: initial" */
		css_vtok init;
		uint32_t u;

		init.type = CSS_TOKEN_IDENT;
		init.idata = c->strings[INITIAL];
		if (css__parse_var_value(c->sheet, ident->idata, &init, 1,
				&style) != CSS_OK || style == NULL)
			goto invalid;
		b->longhands = malloc((style->used ? style->used : 1) *
				sizeof(uint16_t));
		if (b->longhands == NULL)
			goto invalid;
		for (u = 0; u < style->used; u++) {
			css_code_t opv = style->bytecode[u];
			uint16_t op = getOpcode(opv), k;
			if (getFlagValue(opv) != FLAG_VALUE_INITIAL ||
			    op == CSS_PROP_X_VARDECL || op == CSS_PROP_X_CUSTOM)
				goto invalid;
			for (k = 0; k < b->nlong; k++)
				if (b->longhands[k] == op)
					break;
			if (k == b->nlong)
				b->longhands[b->nlong++] = op;
		}
		css__stylesheet_style_destroy(style);
		style = NULL;
		if (b->nlong == 0)
			goto invalid;
	}

	error = css__stylesheet_varblob_add(c->sheet, b, &idx);
	if (error != CSS_OK) {
		cssvar_blob_free(b);
		return error;
	}
	/* the sheet owns the blob now */

emit:
	error = css__stylesheet_style_create(c->sheet, &style);
	if (error != CSS_OK)
		return error;
	error = css__stylesheet_style_appendOPV(style, custom ?
			CSS_PROP_X_CUSTOM : CSS_PROP_X_VARDECL,
			important ? FLAG_IMPORTANT : 0, 0);
	if (error == CSS_OK)
		error = css__stylesheet_style_append(style, idx);
	if (error == CSS_OK)
		error = css__stylesheet_rule_append_style(c->sheet, rule,
				style);
	else
		css__stylesheet_style_destroy(style);
	return error;

invalid:
	if (style != NULL)
		css__stylesheet_style_destroy(style);
	cssvar_blob_free(b);
	return CSS_INVALID;
}

static css_error cssvar_parse_property(css_language *c,
		const css_token *ident, const parserutils_vector *vector,
		int32_t *ctx, css_rule *rule)
{
	parserutils_vector *out = NULL;
	const css_token **toks = NULL;
	const css_token *t;
	int32_t n = 0, cap = 0, nctx = 0, budget = CSSVAR_MAX_TOKENS;
	css_error error = CSS_INVALID;

	while ((t = parserutils_vector_iterate(vector, ctx)) != NULL) {
		if (n == cap) {
			const css_token **nt;
			cap = cap ? cap * 2 : 32;
			nt = realloc(toks, cap * sizeof(*toks));
			if (nt == NULL) {
				free(toks);
				return CSS_NOMEM;
			}
			toks = nt;
		}
		toks[n++] = t;
	}
	if (parserutils_vector_create(sizeof(css_token), 32, &out) !=
	    PARSERUTILS_OK) {
		free(toks);
		return CSS_NOMEM;
	}
	if (cssvar_expand(toks, n, out, 0, &budget))
		error = parsePropertyCalc(c, ident, out, &nctx, rule);
	parserutils_vector_destroy(out);
	free(toks);
	return error;
}

/******************************************************************************
 * calc(), min(), max(), clamp()                                              *
 *                                                                            *
 * The selection engine has no notion of a computed expression, so these are *
 * folded at parse time into one plain value.  A sum of a single unit (and   *
 * plain px, converted at 16px/em, 1vw = 10.24px, ...) stays in that unit, so *
 * calc(1rem + 4px) is exactly 1.25rem.  A sum of several relative units is  *
 * folded with those nominal ratios -- into % when there is a percentage,    *
 * taking 1% of the containing block as 10.24px -- which is an               *
 * approximation, but close for the usual calc(100% - 2em).  min()/max()     *
 * compare with the same ratios and keep the winning argument whole.         *
 ******************************************************************************/

enum { CALC_PX, CALC_EM, CALC_REM, CALC_EX, CALC_CH, CALC_PCT, CALC_VW,
	CALC_VH, CALC_VMIN, CALC_VMAX, CALC_DEG, CALC_S, CALC_NCLS };

static const char *const calc_unit[CALC_NCLS] = { "px", "em", "rem", "ex",
	"ch", "%", "vw", "vh", "vmin", "vmax", "deg", "s" };
/* nominal size of each unit in px (deg and s: never mixed with lengths) */
static const double calc_px[CALC_NCLS] = { 1, 16, 16, 8, 8, 10.24, 10.24,
	7.68, 7.68, 10.24, 1, 1 };

typedef struct calc_val {
	double v[CALC_NCLS];
	bool num;		/* a plain number */
	double n;
} calc_val;

/* the arguments of an outermost min(), max() or clamp() */
struct calc_mm {
	int kind, n;		/* n: 0 if there was none */
	calc_val a[3];
};

typedef struct calc_ctx {
	const css_token *const *t;
	int32_t i, n;
	int depth;
	struct calc_mm *mm;	/* where to note them, or NULL */
} calc_ctx;

/* px for 1%: of the font size in font-size and line-height */
static double calc_pct = 10.24;

static double calc_unit_px(int k)
{
	return k == CALC_PCT ? calc_pct : calc_px[k];
}

static bool calc_sum(calc_ctx *x, calc_val *out);

static void calc_skip_ws(calc_ctx *x)
{
	while (x->i < x->n && x->t[x->i]->type == CSS_TOKEN_S)
		x->i++;
}

static bool calc_unit_class(const char *u, size_t len, int *cls,
		double *mul)
{
	static const struct { const char *u; int cls; double mul; } units[] = {
		{ "px", CALC_PX, 1 }, { "em", CALC_EM, 1 },
		{ "rem", CALC_REM, 1 }, { "ex", CALC_EX, 1 },
		{ "ch", CALC_CH, 1 }, { "vw", CALC_VW, 1 },
		{ "vh", CALC_VH, 1 }, { "vmin", CALC_VMIN, 1 },
		{ "vmax", CALC_VMAX, 1 }, { "dvw", CALC_VW, 1 },
		{ "svw", CALC_VW, 1 }, { "lvw", CALC_VW, 1 },
		{ "dvh", CALC_VH, 1 }, { "svh", CALC_VH, 1 },
		{ "lvh", CALC_VH, 1 }, { "pt", CALC_PX, 96.0 / 72 },
		{ "pc", CALC_PX, 16 }, { "in", CALC_PX, 96 },
		{ "cm", CALC_PX, 96 / 2.54 }, { "mm", CALC_PX, 96 / 25.4 },
		{ "q", CALC_PX, 96 / 101.6 }, { "deg", CALC_DEG, 1 },
		{ "rad", CALC_DEG, 57.29577951308232 },
		{ "grad", CALC_DEG, 0.9 }, { "turn", CALC_DEG, 360 },
		{ "s", CALC_S, 1 }, { "ms", CALC_S, 0.001 },
	};
	size_t k;
	for (k = 0; k < sizeof(units) / sizeof(units[0]); k++) {
		if (strlen(units[k].u) == len &&
		    strncasecmp(units[k].u, u, len) == 0) {
			*cls = units[k].cls;
			*mul = units[k].mul;
			return true;
		}
	}
	return false;
}

/* a NUMBER, PERCENTAGE or DIMENSION token */
static bool calc_token_value(const css_token *t, calc_val *out)
{
	const char *d = lwc_string_data(t->idata);
	size_t len = lwc_string_length(t->idata);
	char buf[64], *end;
	double v;
	int cls;
	double mul;

	if (len >= sizeof(buf))
		return false;
	memcpy(buf, d, len);
	buf[len] = '\0';
	v = strtod(buf, &end);
	if (end == buf)
		return false;
	memset(out, 0, sizeof(*out));
	if (t->type == CSS_TOKEN_NUMBER) {
		if (*end != '\0')
			return false;
		out->num = true;
		out->n = v;
	} else if (t->type == CSS_TOKEN_PERCENTAGE) {
		out->v[CALC_PCT] = v;
	} else {
		if (!calc_unit_class(end, strlen(end), &cls, &mul))
			return false;
		out->v[cls] = v * mul;
	}
	return true;
}

static double calc_guess_px(const calc_val *a)
{
	double px = 0;
	int k;
	if (a->num)
		return a->n;
	for (k = 0; k < CALC_NCLS; k++)
		px += a->v[k] * calc_unit_px(k);
	return px;
}

static bool calc_compatible(const calc_val *a, const calc_val *b)
{
	int k;
	if (a->num || b->num)
		return a->num == b->num;
	for (k = CALC_DEG; k < CALC_NCLS; k++)
		if ((a->v[k] != 0) != (b->v[k] != 0))
			return false;
	return true;
}

/* min()/max()/clamp(): comma separated sums */
static bool calc_minmax(calc_ctx *x, int kind, calc_val *out)
{
	calc_val arg[3];
	int na = 0, k;
	struct calc_mm *mm = x->mm;

	x->mm = NULL;
	for (;;) {
		if (na == 3 || !calc_sum(x, &arg[na]))
			return false;
		na++;
		calc_skip_ws(x);
		if (x->i < x->n && tokenIsChar(x->t[x->i], ',')) {
			x->i++;
			continue;
		}
		break;
	}
	if (x->i >= x->n || !tokenIsChar(x->t[x->i], ')'))
		return false;
	x->i++;
	if ((kind == 2 && na != 3) || (kind != 2 && na < 1))
		return false;
	for (k = 1; k < na; k++)
		if (!calc_compatible(&arg[0], &arg[k]))
			return false;
	if (mm != NULL) {
		mm->kind = kind;
		mm->n = na;
		memcpy(mm->a, arg, na * sizeof(arg[0]));
	}

	if (kind == 2) {	/* clamp(lo, v, hi) = max(lo, min(v, hi)) */
		const calc_val *v = &arg[1];
		if (calc_guess_px(&arg[2]) < calc_guess_px(v))
			v = &arg[2];
		if (calc_guess_px(&arg[0]) > calc_guess_px(v))
			v = &arg[0];
		*out = *v;
		return true;
	}
	*out = arg[0];
	for (k = 1; k < na; k++) {
		double a = calc_guess_px(out), b = calc_guess_px(&arg[k]);
		if (kind == 0 ? b < a : b > a)
			*out = arg[k];
	}
	return true;
}

static bool calc_lwc_is(const css_token *t, const char *s)
{
	return t->idata != NULL && lwc_string_length(t->idata) == strlen(s) &&
		strncasecmp(lwc_string_data(t->idata), s, strlen(s)) == 0;
}

static bool calc_term(calc_ctx *x, calc_val *out)
{
	const css_token *t;

	calc_skip_ws(x);
	if (x->i >= x->n || ++x->depth > 32)
		return false;
	t = x->t[x->i++];

	if (t->type == CSS_TOKEN_NUMBER || t->type == CSS_TOKEN_PERCENTAGE ||
	    t->type == CSS_TOKEN_DIMENSION) {
		x->depth--;
		return calc_token_value(t, out);
	}
	if (t->type == CSS_TOKEN_IDENT) {
		memset(out, 0, sizeof(*out));
		out->num = true;
		x->depth--;
		if (calc_lwc_is(t, "pi")) {
			out->n = 3.141592653589793;
			return true;
		}
		if (calc_lwc_is(t, "e")) {
			out->n = 2.718281828459045;
			return true;
		}
		return false;
	}
	if (tokenIsChar(t, '(') || cssvar_is_func(t, "calc") ||
	    cssvar_is_func(t, "-webkit-calc") || cssvar_is_func(t, "-moz-calc")) {
		if (!calc_sum(x, out))
			return false;
		calc_skip_ws(x);
		if (x->i >= x->n || !tokenIsChar(x->t[x->i], ')'))
			return false;
		x->i++;
		x->depth--;
		return true;
	}
	if (cssvar_is_func(t, "min") || cssvar_is_func(t, "max") ||
	    cssvar_is_func(t, "clamp")) {
		int kind = cssvar_is_func(t, "min") ? 0 :
			cssvar_is_func(t, "max") ? 1 : 2;
		x->depth--;
		return calc_minmax(x, kind, out);
	}
	return false;
}

static bool calc_product(calc_ctx *x, calc_val *out)
{
	calc_val b;
	int k;

	if (!calc_term(x, out))
		return false;
	for (;;) {
		int32_t save = x->i;
		bool mul;
		calc_skip_ws(x);
		if (x->i < x->n && tokenIsChar(x->t[x->i], '*'))
			mul = true;
		else if (x->i < x->n && tokenIsChar(x->t[x->i], '/'))
			mul = false;
		else {
			x->i = save;
			return true;
		}
		x->i++;
		if (!calc_term(x, &b))
			return false;
		if (mul) {
			if (out->num) {
				double n = out->n;
				*out = b;
				if (b.num) {
					out->n *= n;
				} else {
					for (k = 0; k < CALC_NCLS; k++)
						out->v[k] *= n;
				}
			} else if (b.num) {
				for (k = 0; k < CALC_NCLS; k++)
					out->v[k] *= b.n;
			} else {
				return false;	/* length * length */
			}
		} else {
			if (!b.num || b.n == 0)
				return false;
			if (out->num)
				out->n /= b.n;
			else
				for (k = 0; k < CALC_NCLS; k++)
					out->v[k] /= b.n;
		}
	}
}

static bool calc_sum(calc_ctx *x, calc_val *out)
{
	calc_val b;
	int k;

	if (!calc_product(x, out))
		return false;
	for (;;) {
		int32_t save = x->i;
		double sign;
		const css_token *t;
		calc_skip_ws(x);
		if (x->i >= x->n)
			return true;
		t = x->t[x->i];
		if (tokenIsChar(t, '+')) {
			sign = 1;
			x->i++;
		} else if (tokenIsChar(t, '-')) {
			sign = -1;
			x->i++;
		} else if ((t->type == CSS_TOKEN_DIMENSION ||
			    t->type == CSS_TOKEN_NUMBER ||
			    t->type == CSS_TOKEN_PERCENTAGE) &&
			   (lwc_string_data(t->idata)[0] == '-' ||
			    lwc_string_data(t->idata)[0] == '+')) {
			sign = 1;	/* "1rem -4px": lenient */
		} else {
			x->i = save;
			return true;
		}
		if (!calc_product(x, &b))
			return false;
		if (out->num != b.num) {
			/* 0 + length is common in generated CSS */
			if (out->num && out->n == 0) {
				*out = b;
				if (sign < 0)
					for (k = 0; k < CALC_NCLS; k++)
						out->v[k] = -out->v[k];
				continue;
			}
			if (b.num && b.n == 0)
				continue;
			return false;
		}
		if (out->num)
			out->n += sign * b.n;
		else
			for (k = 0; k < CALC_NCLS; k++)
				out->v[k] += sign * b.v[k];
	}
}

/* one token for an evaluated expression; *tok's idata is a new reference */
static bool calc_make_token(const calc_val *a, css_token *tok)
{
	char buf[64];
	int k, used = 0, only = -1;
	double v;

	memset(tok, 0, sizeof(*tok));
	if (a->num) {
		tok->type = CSS_TOKEN_NUMBER;
		snprintf(buf, sizeof(buf), "%.4f", a->n);
	} else {
		calc_val r = *a;
		for (k = 0; k < CALC_NCLS; k++)
			if (r.v[k] != 0 && k != CALC_PX) {
				used++;
				only = k;
			}
		if (used == 0) {
			only = r.v[CALC_DEG] != 0 ? CALC_DEG : CALC_PX;
			v = r.v[CALC_PX];
		} else if (used == 1) {
			/* fold px into the single relative unit */
			v = r.v[only] + r.v[CALC_PX] / calc_unit_px(only);
		} else {
			if (r.v[CALC_DEG] != 0 || r.v[CALC_S] != 0)
				return false;
			only = r.v[CALC_PCT] != 0 ? CALC_PCT : CALC_PX;
			v = calc_guess_px(&r) / calc_unit_px(only);
		}
		tok->type = only == CALC_PCT ? CSS_TOKEN_PERCENTAGE :
			CSS_TOKEN_DIMENSION;
		snprintf(buf, sizeof(buf), "%.4f%s", v,
			 only == CALC_PCT ? "" : calc_unit[only]);
	}
	/* trim "12.5000px" to "12.5px" */
	{
		char *dot = strchr(buf, '.'), *p, *u;
		if (dot != NULL) {
			for (u = dot + 1; *u >= '0' && *u <= '9'; u++)
				;
			p = u;
			while (p > dot + 1 && p[-1] == '0')
				p--;
			if (p == dot + 1)
				p = dot;
			memmove(p, u, strlen(u) + 1);
		}
		if (strncmp(buf, "-0", 3) == 0 || (strncmp(buf, "-0", 2) == 0 &&
				!(buf[2] >= '0' && buf[2] <= '9') &&
				buf[2] != '.'))
			memmove(buf, buf + 1, strlen(buf));
	}
	return lwc_intern_string(buf, strlen(buf), &tok->idata) ==
		lwc_error_ok;
}

static bool calc_is_start(const css_token *t)
{
	return cssvar_is_func(t, "calc") || cssvar_is_func(t, "-webkit-calc") ||
		cssvar_is_func(t, "-moz-calc") || cssvar_is_func(t, "min") ||
		cssvar_is_func(t, "max") || cssvar_is_func(t, "clamp");
}

/* properties whose percentages layout can take mixed with lengths */
static bool calc_exact_prop(const lwc_string *name)
{
	static const char *const names[] = { "width", "height", "min-width",
		"max-width", "min-height", "max-height", "left", "right",
		"top", "bottom", "flex", "flex-basis", "inline-size",
		"block-size", "min-inline-size", "max-inline-size",
		"min-block-size", "max-block-size", "translate",
		"object-position", "background-position" };
	const char *n = lwc_string_data(name);
	size_t l = lwc_string_length(name), i;

	if ((l >= 6 && strncasecmp(n, "margin", 6) == 0) ||
	    (l >= 7 && strncasecmp(n, "padding", 7) == 0) ||
	    (l >= 5 && strncasecmp(n, "inset", 5) == 0) ||
	    (l == 9 && strncasecmp(n, "transform", 9) == 0))
		return true;
	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (strlen(names[i]) == l && strncasecmp(n, names[i], l) == 0)
			return true;
	return false;
}

static void calc_note(const calc_val *a, float *v, bool *pct, bool *len)
{
	int k;
	for (k = 0; k < CALC_DEG; k++) {
		v[k] = (float) a->v[k];
		if (a->v[k] != 0) {
			if (k == CALC_PCT)
				*pct = true;
			else
				*len = true;
		}
	}
}

/* a token for a percentage mixed with lengths, to be worked out in layout */
static bool calc_exact_token(const calc_val *a, const struct calc_mm *mm,
		css_token *tok)
{
	css_calc c;
	bool pct = false, len = false;
	char buf[24];
	css_fixed f;
	int i;

	if (a->num || a->v[CALC_DEG] != 0 || a->v[CALC_S] != 0)
		return false;
	memset(&c, 0, sizeof(c));
	if (mm->n > 1) {
		c.kind = mm->kind == 0 ? CSS_CALC_MIN : mm->kind == 1 ?
				CSS_CALC_MAX : CSS_CALC_CLAMP;
		c.n = mm->n;
		for (i = 0; i < c.n; i++)
			calc_note(&mm->a[i], c.v[i], &pct, &len);
	} else {
		c.kind = CSS_CALC_SUM;
		c.n = 1;
		calc_note(a, c.v[0], &pct, &len);
	}
	if (!pct || !len || (f = css_calc_intern(&c)) == 0)
		return false;
	memset(tok, 0, sizeof(*tok));
	tok->type = CSS_TOKEN_PERCENTAGE;
	snprintf(buf, sizeof(buf), "%d", (int) (f >> CSS_RADIX_POINT));
	return lwc_intern_string(buf, strlen(buf), &tok->idata) ==
			lwc_error_ok;
}

static bool calc_uses_calc(const parserutils_vector *vector, int32_t ctx)
{
	const css_token *t;
	while ((t = parserutils_vector_iterate(vector, &ctx)) != NULL)
		if (calc_is_start(t) || cssvar_is_func(t, "env"))
			return true;
	return false;
}

/* replace each env(name[, fallback]) (CSS Environment Variables 1) in place:
 * safe-area-inset-* are 0 on this screen, others are not defined here and
 * give their fallback.  zero: the token to use for 0 */
static bool calc_fold_env(const css_token **t, int32_t *n,
		const css_token *zero)
{
	int32_t i, j, k, end, fb, depth;

	for (i = 0; i < *n; i++) {
		bool known = false;

		if (!cssvar_is_func(t[i], "env"))
			continue;
		fb = -1;
		depth = 1;
		for (end = i + 1; end < *n; end++) {
			if (t[end]->type == CSS_TOKEN_FUNCTION ||
			    tokenIsChar(t[end], '(')) {
				depth++;
			} else if (tokenIsChar(t[end], ')')) {
				if (--depth == 0)
					break;
			} else if (depth == 1 && fb < 0 &&
				   tokenIsChar(t[end], ',')) {
				fb = end + 1;
			} else if (depth == 1 && fb < 0 &&
				   t[end]->type == CSS_TOKEN_IDENT &&
				   t[end]->idata != NULL &&
				   lwc_string_length(t[end]->idata) > 15 &&
				   strncasecmp(lwc_string_data(t[end]->idata),
						"safe-area-inset", 15) == 0) {
				known = true;
			}
		}
		if (end >= *n || (!known && fb < 0))
			return false;
		if (known) {
			t[i] = zero;
			k = i + 1;
		} else {
			while (fb < end && t[fb]->type == CSS_TOKEN_S)
				fb++;
			for (j = fb, k = i; j < end; j++)
				t[k++] = t[j];
		}
		for (j = end + 1; j < *n; j++)
			t[k++] = t[j];
		*n = k;
		i--;	/* the fallback may have one too */
	}
	return true;
}

/* parseProperty, with every env() replaced and every
 * calc()/min()/max()/clamp() folded first */
static css_error parsePropertyCalc(css_language *c, const css_token *ident,
		const parserutils_vector *vector, int32_t *ctx, css_rule *rule)
{
	parserutils_vector *out = NULL;
	const css_token **toks = NULL;
	const css_token *t;
	lwc_string **made = NULL;
	int32_t n = 0, cap = 0, i, nmade = 0, nctx = 0;
	css_error error = CSS_INVALID;
	bool exact;
	css_token zero;

	if (!calc_uses_calc(vector, *ctx))
		return parseProperty(c, ident, vector, ctx, rule);
	exact = ident->idata != NULL && calc_exact_prop(ident->idata);

	while ((t = parserutils_vector_iterate(vector, ctx)) != NULL) {
		if (n == cap) {
			const css_token **nt;
			cap = cap ? cap * 2 : 32;
			nt = realloc(toks, cap * sizeof(*toks));
			if (nt == NULL) {
				free(toks);
				return CSS_NOMEM;
			}
			toks = nt;
		}
		toks[n++] = t;
	}
	memset(&zero, 0, sizeof(zero));
	if (n > 0) {
		zero = *toks[0];	/* (its line and column) */
		zero.type = CSS_TOKEN_DIMENSION;
		if (lwc_intern_string("0px", 3, &zero.idata) != lwc_error_ok) {
			free(toks);
			return CSS_NOMEM;
		}
		if (!calc_fold_env(toks, &n, &zero)) {
			lwc_string_unref(zero.idata);
			free(toks);
			return CSS_INVALID;
		}
	}
	calc_pct = 10.24;
	if (ident->idata != NULL) {
		bool m;
		if ((lwc_string_caseless_isequal(ident->idata,
				c->strings[LINE_HEIGHT], &m) == lwc_error_ok &&
				m) ||
		    (lwc_string_caseless_isequal(ident->idata,
				c->strings[FONT_SIZE], &m) == lwc_error_ok &&
				m))
			calc_pct = 0.16;
	}
	made = malloc((n ? n : 1) * sizeof(*made));
	if (made == NULL ||
	    parserutils_vector_create(sizeof(css_token), 32, &out) !=
	    PARSERUTILS_OK) {
		free(made);
		free(toks);
		if (zero.idata != NULL)
			lwc_string_unref(zero.idata);
		return CSS_NOMEM;
	}
	for (i = 0; i < n; i++) {
		if (calc_is_start(toks[i])) {
			struct calc_mm mm = { 0, 0, { { { 0 }, false, 0 } } };
			calc_ctx x = { toks, i, n, 0, NULL };
			calc_val v;
			css_token tok;
			bool ok;

			if (cssvar_is_func(toks[i], "min") ||
			    cssvar_is_func(toks[i], "max") ||
			    cssvar_is_func(toks[i], "clamp")) {
				x.mm = &mm;
				ok = calc_term(&x, &v);
			} else {
				x.i = i + 1;
				ok = calc_sum(&x, &v);
				calc_skip_ws(&x);
				ok = ok && x.i < n &&
					tokenIsChar(toks[x.i], ')');
				x.i++;
			}
			if (!ok || !((exact && calc_exact_token(&v, &mm, &tok)) ||
					calc_make_token(&v, &tok)))
				goto done;
			tok.line = toks[i]->line;
			tok.col = toks[i]->col;
			made[nmade++] = tok.idata;
			if (parserutils_vector_append(out, &tok) !=
			    PARSERUTILS_OK)
				goto done;
			i = x.i - 1;
		} else if (parserutils_vector_append(out, (void *) toks[i]) !=
			   PARSERUTILS_OK) {
			goto done;
		}
	}
	error = parseProperty(c, ident, out, &nctx, rule);
done:
	parserutils_vector_destroy(out);
	for (i = 0; i < nmade; i++)
		lwc_string_unref(made[i]);
	if (zero.idata != NULL)
		lwc_string_unref(zero.idata);
	free(made);
	free(toks);
	return error;
}

/**
 * A declaration in a ::-webkit-scrollbar rule: bars that are not displayed,
 * or have no size, are scrollbar-width: none.  The rest styles nothing here.
 */
static css_error handle_bars(css_language *c, css_rule *rule,
		const css_token *ident, const parserutils_vector *vector,
		int32_t ctx)
{
	const char *n = lwc_string_data(ident->idata), *v;
	size_t l = lwc_string_length(ident->idata);
	const css_token *t = parserutils_vector_iterate(vector, &ctx);
	css_style *style = NULL;
	css_error error;
	uint8_t flags = 0;
	bool none = false;

	if (t == NULL || t->idata == NULL)
		return CSS_INVALID;
	v = lwc_string_data(t->idata);
	if (l == 7 && strncasecmp(n, "display", 7) == 0)
		none = t->type == CSS_TOKEN_IDENT &&
				lwc_string_length(t->idata) == 4 &&
				strncasecmp(v, "none", 4) == 0;
	else if ((l == 5 && strncasecmp(n, "width", 5) == 0) ||
		 (l == 6 && strncasecmp(n, "height", 6) == 0))
		none = (t->type == CSS_TOKEN_NUMBER ||
			t->type == CSS_TOKEN_DIMENSION) &&
				strtod(v, NULL) == 0;
	if (!none)
		return CSS_OK;

	error = css__parse_important(c, vector, &ctx, &flags);
	if (error != CSS_OK)
		return error;
	error = css__stylesheet_style_create(c->sheet, &style);
	if (error != CSS_OK)
		return error;
	error = css__stylesheet_style_appendOPV(style,
			CSS_PROP_SCROLLBAR_WIDTH, 0, CSS_SCROLLBAR_WIDTH_NONE);
	if (error == CSS_OK) {
		if (flags != 0)
			css__make_style_important(style);
		error = css__stylesheet_rule_append_style(c->sheet, rule,
				style);
	}
	if (error != CSS_OK)
		css__stylesheet_style_destroy(style);
	return error;
}

css_error handleDeclaration(css_language *c, const parserutils_vector *vector)
{
	css_error error;
	const css_token *token, *ident;
	int32_t ctx = 0;
	context_entry *entry;
	css_rule *rule;

	/* Locations where declarations are permitted:
	 *
	 * + In @page
	 * + In @font-face
	 * + In ruleset
	 */
	if (c->regprop != NULL) {
		consumeWhitespace(vector, &ctx);
		ident = parserutils_vector_iterate(vector, &ctx);
		if (ident == NULL || ident->type != CSS_TOKEN_IDENT)
			return CSS_INVALID;
		consumeWhitespace(vector, &ctx);
		token = parserutils_vector_iterate(vector, &ctx);
		if (token == NULL || tokenIsChar(token, ':') == false)
			return CSS_INVALID;
		return handle_regprop(c, ident, vector, ctx);
	}

	entry = parserutils_stack_get_current(c->context);
	if (entry == NULL || entry->data == NULL)
		return CSS_INVALID;

	rule = entry->data;
	if (rule == NULL || (rule->type != CSS_RULE_SELECTOR &&
				rule->type != CSS_RULE_PAGE &&
				rule->type != CSS_RULE_FONT_FACE))
		return CSS_INVALID;

	/* Strip any leading whitespace (can happen if in nested block) */
	consumeWhitespace(vector, &ctx);

	/* IDENT ws ':' ws value
	 *
	 * In CSS 2.1, value is any1, so '{' or ATKEYWORD => parse error
	 */
	ident = parserutils_vector_iterate(vector, &ctx);
	if (ident == NULL || ident->type != CSS_TOKEN_IDENT)
		return CSS_INVALID;

	consumeWhitespace(vector, &ctx);

	token = parserutils_vector_iterate(vector, &ctx);
	if (token == NULL || tokenIsChar(token, ':') == false)
		return CSS_INVALID;

	consumeWhitespace(vector, &ctx);

	if (rule->type == CSS_RULE_SELECTOR && rule->bars)
		return handle_bars(c, rule, ident, vector, ctx);

	if (rule->type == CSS_RULE_SELECTOR && cssvar_is_custom(ident)) {
		int32_t vctx = ctx;
		/* rule-local copy, for the parse-time fallback below */
		cssvar_define(rule, ident, vector, &ctx, false);
		return cssvar_emit(c, rule, ident, vector, vctx, true);
	}

	if (rule->type == CSS_RULE_FONT_FACE) {
		css_rule_font_face * ff_rule = (css_rule_font_face *) rule;
		error = css__parse_font_descriptor(
				c, ident, vector, &ctx, ff_rule);
	} else if (cssvar_uses_var(vector, ctx)) {
		/* resolved per element when cascading */
		if (rule->type == CSS_RULE_SELECTOR) {
			error = cssvar_emit(c, rule, ident, vector, ctx, false);
			if (error != CSS_INVALID)
				return error;
		}
		/* a property whose var()s the cascade can't take (or not in
		 * a style rule): expand them from the parse-time table */
		if (cssvar_local_rule != rule)
			cssvar_clear_local();
		error = cssvar_parse_property(c, ident, vector, &ctx, rule);
	} else {
		error = parsePropertyCalc(c, ident, vector, &ctx, rule);
	}
	if (error != CSS_OK)
		return error;

	return CSS_OK;
}

/******************************************************************************
 * At-rule parsing functions						      *
 ******************************************************************************/

/**
 * Add a namespace mapping
 *
 * \param c       Parsing context to add to
 * \param prefix  Namespace prefix, or NULL for default namespace
 * \param uri     Namespace URI
 * \return CSS_OK on success, CSS_NOMEM on memory exhaustion.
 */
css_error addNamespace(css_language *c, lwc_string *prefix, lwc_string *uri)
{
	if (prefix == NULL) {
		/* Replace default namespace */
		if (c->default_namespace != NULL)
			lwc_string_unref(c->default_namespace);

		/* Special case: if new namespace uri is "", use NULL */
		if (lwc_string_length(uri) == 0)
			c->default_namespace = NULL;
		else
			c->default_namespace = lwc_string_ref(uri);
	} else {
		/* Replace, or add mapping */
		bool match;
		uint32_t idx;

		for (idx = 0; idx < c->num_namespaces; idx++) {
			if (lwc_string_isequal(c->namespaces[idx].prefix,
					prefix, &match) == lwc_error_ok &&
					match)
				break;
		}

		if (idx == c->num_namespaces) {
			/* Not found, create a new mapping */
			css_namespace *ns = realloc(c->namespaces,
					sizeof(css_namespace) *
						(c->num_namespaces + 1));

			if (ns == NULL)
				return CSS_NOMEM;

			ns[idx].prefix = lwc_string_ref(prefix);
			ns[idx].uri = NULL;

			c->namespaces = ns;
			c->num_namespaces++;
		}

		/* Replace namespace URI */
		if (c->namespaces[idx].uri != NULL)
			lwc_string_unref(c->namespaces[idx].uri);

		/* Special case: if new namespace uri is "", use NULL */
		if (lwc_string_length(uri) == 0)
			c->namespaces[idx].uri = NULL;
		else
			c->namespaces[idx].uri = lwc_string_ref(uri);
	}

	return CSS_OK;
}

/**
 * Look up a namespace prefix
 *
 * \param c       Language parser context
 * \param prefix  Namespace prefix to find, or NULL for none
 * \param uri     Pointer to location to receive namespace URI
 * \return CSS_OK on success, CSS_INVALID if prefix is not found
 */
css_error lookupNamespace(css_language *c, lwc_string *prefix, lwc_string **uri)
{
	uint32_t idx;
	bool match;

	if (prefix == NULL) {
		*uri = NULL;
	} else {
		for (idx = 0; idx < c->num_namespaces; idx++) {
			if (lwc_string_isequal(c->namespaces[idx].prefix,
					prefix, &match) == lwc_error_ok &&
					match)
				break;
		}

		if (idx == c->num_namespaces)
			return CSS_INVALID;

		*uri = c->namespaces[idx].uri;
	}

	return CSS_OK;
}

/******************************************************************************
 * Selector list parsing functions					      *
 ******************************************************************************/

css_error parseClass(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_selector_detail *specific)
{
	css_qname qname;
	css_selector_detail_value detail_value;
	const css_token *token;

	/* class     -> '.' IDENT */
	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || tokenIsChar(token, '.') == false)
		return CSS_INVALID;

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || token->type != CSS_TOKEN_IDENT)
		return CSS_INVALID;

	detail_value.string = NULL;

	qname.ns = NULL;
	qname.name = token->idata;

	/* Ensure lwc insensitive string is available for class names */
	if (qname.name->insensitive == NULL &&
			lwc__intern_caseless_string(qname.name) != lwc_error_ok)
		return CSS_NOMEM;

	return css__stylesheet_selector_detail_init(c->sheet,
			CSS_SELECTOR_CLASS, &qname, detail_value,
			CSS_SELECTOR_DETAIL_VALUE_STRING, false, specific);
}

css_error parseAttrib(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_selector_detail *specific)
{
	css_qname qname;
	css_selector_detail_value detail_value;
	const css_token *token, *value = NULL;
	css_selector_type type = CSS_SELECTOR_ATTRIBUTE;
	css_error error;
	lwc_string *prefix = NULL, *nocase = NULL;

	/* attrib    -> '[' ws namespace_prefix? IDENT ws [
	 *		       [ '=' |
	 *		         INCLUDES |
	 *		         DASHMATCH |
	 *		         PREFIXMATCH |
	 *		         SUFFIXMATCH |
	 *		         SUBSTRINGMATCH
	 *		       ] ws
	 *		       [ IDENT | STRING ] ws ]? ']'
	 * namespace_prefix -> [ IDENT | '*' ]? '|'
	 */
	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || tokenIsChar(token, '[') == false)
		return CSS_INVALID;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || (token->type != CSS_TOKEN_IDENT &&
			tokenIsChar(token, '*') == false &&
			tokenIsChar(token, '|') == false))
		return CSS_INVALID;

	if (tokenIsChar(token, '|')) {
		token = parserutils_vector_iterate(vector, ctx);
	} else {
		const css_token *temp;

		temp = parserutils_vector_peek(vector, *ctx);
		if (temp != NULL && tokenIsChar(temp, '|')) {
			prefix = token->idata;

			parserutils_vector_iterate(vector, ctx);

			token = parserutils_vector_iterate(vector, ctx);
		}
	}

	if (token == NULL || token->type != CSS_TOKEN_IDENT)
		return CSS_INVALID;

	error = lookupNamespace(c, prefix, &qname.ns);
	if (error != CSS_OK)
		return error;

	qname.name = token->idata;

	consumeWhitespace(vector, ctx);

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (tokenIsChar(token, ']') == false) {
		if (tokenIsChar(token, '='))
			type = CSS_SELECTOR_ATTRIBUTE_EQUAL;
		else if (token->type == CSS_TOKEN_INCLUDES)
			type = CSS_SELECTOR_ATTRIBUTE_INCLUDES;
		else if (token->type == CSS_TOKEN_DASHMATCH)
			type = CSS_SELECTOR_ATTRIBUTE_DASHMATCH;
		else if (token->type == CSS_TOKEN_PREFIXMATCH)
			type = CSS_SELECTOR_ATTRIBUTE_PREFIX;
		else if (token->type == CSS_TOKEN_SUFFIXMATCH)
			type = CSS_SELECTOR_ATTRIBUTE_SUFFIX;
		else if (token->type == CSS_TOKEN_SUBSTRINGMATCH)
			type = CSS_SELECTOR_ATTRIBUTE_SUBSTRING;
		else
			return CSS_INVALID;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || (token->type != CSS_TOKEN_IDENT &&
				token->type != CSS_TOKEN_STRING))
			return CSS_INVALID;

		value = token;

		consumeWhitespace(vector, ctx);

		token = parserutils_vector_iterate(vector, ctx);
		if (token != NULL && token->type == CSS_TOKEN_IDENT &&
				lwc_string_length(token->idata) == 1) {
			/* the case flag: i, or s for the default (that is
			 * not quite so for the likes of type, for which
			 * documents hardly use it) */
			switch (lwc_string_data(token->idata)[0]) {
			case 'i': case 'I':
				/* told to the handler as the name's
				 * namespace, which HTML attributes lack */
				if (lwc_intern_string("\001i", 2, &nocase) !=
						lwc_error_ok)
					return CSS_NOMEM;
				qname.ns = nocase;
				break;
			case 's': case 'S':
				break;
			default:
				return CSS_INVALID;
			}
			consumeWhitespace(vector, ctx);
			token = parserutils_vector_iterate(vector, ctx);
		}
		if (nocase != NULL) {
			/* (kept for good: one small string) */
			static lwc_string *kept;
			if (kept == NULL)
				kept = nocase;
			else
				lwc_string_unref(nocase);
		}
		if (token == NULL || tokenIsChar(token, ']') == false)
			return CSS_INVALID;
	}

	detail_value.string = value != NULL ? value->idata : NULL;

	return css__stylesheet_selector_detail_init(c->sheet, type,
			&qname, detail_value,
			CSS_SELECTOR_DETAIL_VALUE_STRING, false, specific);
}

css_error parseNth(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector_detail_value *value)
{
	const css_token *token;
	bool match;

	/* nth -> [ DIMENSION | IDENT ] ws [ [ CHAR ws ]? NUMBER ws ]?
	 *        (e.g. DIMENSION: 2n-1, 2n- 1, 2n -1, 2n - 1)
	 *        (e.g. IDENT: -n-1, -n- 1, -n -1, -n - 1)
	 *     -> NUMBER ws
	 *     -> IDENT(odd) ws
	 *     -> IDENT(even) ws
	 */

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || (token->type != CSS_TOKEN_IDENT &&
			token->type != CSS_TOKEN_NUMBER &&
			token->type != CSS_TOKEN_DIMENSION))
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[ODD], &match) == lwc_error_ok &&
			match) {
		/* Odd */
		value->nth.a = 2;
		value->nth.b = 1;
	} else if (token->type == CSS_TOKEN_IDENT &&
			lwc_string_caseless_isequal(token->idata,
				c->strings[EVEN], &match) == lwc_error_ok &&
			match) {
		/* Even */
		value->nth.a = 2;
		value->nth.b = 0;
	} else if (token->type == CSS_TOKEN_NUMBER) {
		size_t consumed = 0;
		css_fixed val = 0;

		val = css__number_from_lwc_string(token->idata,
				true, &consumed);
		if (consumed != lwc_string_length(token->idata))
			return CSS_INVALID;

		value->nth.a = 0;
		value->nth.b = FIXTOINT(val);
	} else {
		/* [ DIMENSION | IDENT ] ws [ [ CHAR ws ]? NUMBER ws ]?
		 *
		 * (e.g. DIMENSION: 2n-1, 2n- 1, 2n -1, 2n - 1)
		 * (e.g. IDENT: n, -n-1, -n- 1, -n -1, -n - 1)
		 */
		size_t consumed = 0, len;
		const char *data;
		css_fixed a = 0, b = 0;
		int sign = 1;
		bool had_sign = false, had_b = false;

		len = lwc_string_length(token->idata);
		data = lwc_string_data(token->idata);

		/* Compute a */
		if (token->type == CSS_TOKEN_IDENT) {
			if (len < 2) {
				if (data[0] != 'n' && data[0] != 'N')
					return CSS_INVALID;

				/* n */
				a = INTTOFIX(1);

				data += 1;
				len -= 1;
			} else {
				if (data[0] != '-' ||
					(data[1] != 'n' && data[1] != 'N'))
					return CSS_INVALID;

				/* -n */
				a = INTTOFIX(-1);

				data += 2;
				len -= 2;
			}

			if (len > 0) {
				if (data[0] != '-')
					return CSS_INVALID;

				/* -n- */
				sign = -1;
				had_sign = true;

				if (len > 1) {
					/* Reject additional sign */
					if (data[1] == '-' || data[1] == '+')
						return CSS_INVALID;

					/* -n-b */
					b = css__number_from_string(
						(const uint8_t *) data + 1,
						len - 1,
						true,
						&consumed);
					if (consumed != len - 1)
						return CSS_INVALID;

					had_b = true;
				}
			}
		} else {
			/* 2n */
			a = css__number_from_lwc_string(token->idata,
					true, &consumed);
			if (consumed == 0 || (data[consumed] != 'n' &&
					data[consumed] != 'N'))
				return CSS_INVALID;

			if (len - (++consumed) > 0) {
				if (data[consumed] != '-')
					return CSS_INVALID;

				/* 2n- */
				sign = -1;
				had_sign = true;

				if (len - (++consumed) > 0) {
					size_t bstart;

					/* Reject additional sign */
					if (data[consumed] == '-' ||
							data[consumed] == '+')
						return CSS_INVALID;

					/* 2n-b */
					bstart = consumed;

					b = css__number_from_string(
						(const uint8_t *) data + bstart,
						len - bstart,
						true,
						&consumed);
					if (consumed != len - bstart)
						return CSS_INVALID;

					had_b = true;
				}
			}
		}

		if (had_b == false) {
			consumeWhitespace(vector, ctx);

			/* Look for optional b : [ [ CHAR ws ]? NUMBER ws ]? */
			token = parserutils_vector_peek(vector, *ctx);

			if (had_sign == false && token != NULL &&
					(tokenIsChar(token, '-') ||
					tokenIsChar(token, '+'))) {
				parserutils_vector_iterate(vector, ctx);

				had_sign = true;

				if (tokenIsChar(token, '-'))
					sign = -1;

				consumeWhitespace(vector, ctx);

				token = parserutils_vector_peek(vector, *ctx);
			}

			/* Expect NUMBER */
			if (token != NULL && token->type == CSS_TOKEN_NUMBER) {
				parserutils_vector_iterate(vector, ctx);

				/* If we've already seen a sign, ensure one
				 * does not occur at the start of this token
				 */
				if (had_sign && lwc_string_length(
						token->idata) > 0) {
					data = lwc_string_data(token->idata);

					if (data[0] == '-' || data[0] == '+')
						return CSS_INVALID;
				}

				b = css__number_from_lwc_string(token->idata,
						true, &consumed);
				if (consumed != lwc_string_length(token->idata))
					return CSS_INVALID;
			}
		}

		value->nth.a = FIXTOINT(a);
		value->nth.b = FIXTOINT(b) * sign;
	}

	consumeWhitespace(vector, ctx);

	return CSS_OK;
}

static bool same_selector(const css_selector *a, const css_selector *b)
{
	for (; a != NULL && b != NULL; a = a->combinator, b = b->combinator) {
		const css_selector_detail *x = &a->data, *y = &b->data;
		for (;; x++, y++) {
			if (x->type != y->type || x->comb != y->comb ||
			    x->next != y->next || x->negate != y->negate ||
			    x->value_type != y->value_type ||
			    x->qname.name != y->qname.name ||
			    x->qname.ns != y->qname.ns)
				return false;
			if (x->value_type == CSS_SELECTOR_DETAIL_VALUE_NTH ?
			    (x->value.nth.a != y->value.nth.a ||
			     x->value.nth.b != y->value.nth.b) :
			    x->value.string != y->value.string)
				return false;
			if (x->next == 0)
				break;
		}
	}
	return a == b;
}

/** the list the sheet already has if it has an equal one, else this */
static struct css_has *share_has(css_language *c, struct css_has *list)
{
	const css_selector_detail *d = &list->sel->data;
	struct css_has **slot, *l, *x, *y;

	while (d->next)
		d++;
	slot = &c->has_table[((uintptr_t) d->qname.name >> 4) % CSS_HAS_TABLE];
	for (l = *slot; l != NULL; l = l->same_hash) {
		for (x = l, y = list; x != NULL && y != NULL;
		     x = x->next, y = y->next)
			if (x->comb != y->comb || !same_selector(x->sel, y->sel))
				break;
		if (x == NULL && y == NULL) {
			css__stylesheet_has_destroy(c->sheet, list);
			l->refs++;
			return l;
		}
	}
	list->same_hash = *slot;
	*slot = list;
	list->refs = 2;		/* the table's and the caller's */
	return list;
}

/** What is inside :has( ): selectors, each after a combinator or none; or
 * inside :is( ): selectors */
static css_error parse_has(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, bool is, struct css_has **result)
{
	struct css_has *list = NULL, **tail = &list;
	const css_token *token;
	css_error error = CSS_OK;
	bool nested = c->in_has;

	if (nested && !is)
		return CSS_INVALID;	/* :has() can't be nested */
	c->in_has = true;
	do {
		css_combinator comb = CSS_COMBINATOR_ANCESTOR;
		css_selector *sel = NULL;
		const css_selector_detail *d;

		consumeWhitespace(vector, ctx);
		token = parserutils_vector_peek(vector, *ctx);
		if (!is && token != NULL && (tokenIsChar(token, '>') ||
				tokenIsChar(token, '+') ||
				tokenIsChar(token, '~')))
			parseCombinator(c, vector, ctx, &comb);
		error = parseSelector(c, vector, ctx, &sel);
		for (d = error == CSS_OK ? &sel->data : NULL; d != NULL;
		     d = d->next ? d + 1 : NULL)
			if (d->type == CSS_SELECTOR_PSEUDO_ELEMENT)
				error = CSS_INVALID;
		if (error == CSS_OK) {
			*tail = calloc(1, sizeof(**tail));
			if (*tail == NULL)
				error = CSS_NOMEM;
		}
		if (error != CSS_OK) {
			if (sel != NULL)
				css__stylesheet_selector_destroy(c->sheet,
						sel);
			break;
		}
		(*tail)->sel = sel;
		(*tail)->comb = comb;
		tail = &(*tail)->next;

		token = parserutils_vector_peek(vector, *ctx);
		if (token == NULL || tokenIsChar(token, ',') == false)
			break;
		parserutils_vector_iterate(vector, ctx);
	} while (true);
	c->in_has = nested;

	if (error != CSS_OK) {
		css__stylesheet_has_destroy(c->sheet, list);
		return error;
	}
	*result = share_has(c, list);
	return CSS_OK;
}

/** is what is inside :not( more than one simple selector? */
static bool not_needs_list(const parserutils_vector *vector, int32_t i)
{
	const css_token *t;
	int depth = 0, simple = 0;
	bool space = false;

	for (;; ) {
		t = parserutils_vector_iterate(vector, &i);
		if (t == NULL)
			return false;
		if (depth > 0) {
			if (t->type == CSS_TOKEN_FUNCTION ||
			    tokenIsChar(t, '(') || tokenIsChar(t, '['))
				depth++;
			else if (tokenIsChar(t, ')') || tokenIsChar(t, ']'))
				depth--;
			continue;
		}
		if (tokenIsChar(t, ')'))
			return simple > 1;
		if (t->type == CSS_TOKEN_S) {
			space = true;
			continue;
		}
		if (tokenIsChar(t, ',') || tokenIsChar(t, '>') ||
		    tokenIsChar(t, '+') || tokenIsChar(t, '~'))
			return true;
		if (space && simple > 0)
			return true;	/* descendant */
		space = false;
		if (tokenIsChar(t, '|')) {
			return false;	/* namespaces: as before */
		} else if (tokenIsChar(t, '.')) {
			simple++;
			parserutils_vector_iterate(vector, &i);
		} else if (tokenIsChar(t, ':')) {
			simple++;
			t = parserutils_vector_iterate(vector, &i);
			if (t != NULL && tokenIsChar(t, ':'))
				t = parserutils_vector_iterate(vector, &i);
			if (t != NULL && t->type == CSS_TOKEN_FUNCTION) {
				/* a :not() in it can't be done simply */
				if (lwc_string_length(t->idata) == 3 &&
				    strncasecmp(lwc_string_data(t->idata),
						"not", 3) == 0)
					return true;
				depth++;
			}
		} else if (tokenIsChar(t, '[')) {
			simple++;
			depth++;
		} else {
			simple++;	/* type, '*' or #id */
		}
	}
}

/** is a ::slotted( or ::part( next? */
static bool at_slotted(const parserutils_vector *vector, int32_t i)
{
	const css_token *t = parserutils_vector_iterate(vector, &i);

	if (t == NULL || !tokenIsChar(t, ':'))
		return false;
	t = parserutils_vector_iterate(vector, &i);
	if (t == NULL || !tokenIsChar(t, ':'))
		return false;
	t = parserutils_vector_iterate(vector, &i);
	return t != NULL && t->type == CSS_TOKEN_FUNCTION &&
			((lwc_string_length(t->idata) == 7 &&
			  strncasecmp(lwc_string_data(t->idata), "slotted",
					7) == 0) ||
			 (lwc_string_length(t->idata) == 4 &&
			  strncasecmp(lwc_string_data(t->idata), "part",
					4) == 0));
}

/* the state pseudo-classes (mostly of form controls) that the document's
 * node_has_state handler knows, or that never match */
static bool state_pseudo_class(lwc_string *name)
{
	static const char *const names[] = { "ns-dark", "placeholder-shown", "required",
		"optional", "read-only", "read-write", "valid", "invalid",
		"user-valid", "user-invalid", "in-range", "out-of-range",
		"indeterminate", "default", "autofill", "-webkit-autofill",
		"fullscreen", "-webkit-full-screen", "any-link",
		"focus-within", "focus-visible" };
	size_t i, l = lwc_string_length(name);

	for (i = 0; i < N_ELEMENTS(names); i++)
		if (strlen(names[i]) == l &&
		    strncasecmp(names[i], lwc_string_data(name), l) == 0)
			return true;
	return false;
}

css_error parsePseudo(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, bool in_not, css_selector_detail *specific)
{
	static const struct
	{
		int index;
		css_selector_type type;
	} pseudo_lut[] = {
		{ FIRST_CHILD, CSS_SELECTOR_PSEUDO_CLASS },
		{ LINK, CSS_SELECTOR_PSEUDO_CLASS },
		{ VISITED, CSS_SELECTOR_PSEUDO_CLASS },
		{ HOVER, CSS_SELECTOR_PSEUDO_CLASS },
		{ ACTIVE, CSS_SELECTOR_PSEUDO_CLASS },
		{ FOCUS, CSS_SELECTOR_PSEUDO_CLASS },
		{ LANG, CSS_SELECTOR_PSEUDO_CLASS },
		{ LEFT, CSS_SELECTOR_PSEUDO_CLASS },
		{ RIGHT, CSS_SELECTOR_PSEUDO_CLASS },
		{ FIRST, CSS_SELECTOR_PSEUDO_CLASS },
		{ ROOT, CSS_SELECTOR_PSEUDO_CLASS },
		{ NTH_CHILD, CSS_SELECTOR_PSEUDO_CLASS },
		{ NTH_LAST_CHILD, CSS_SELECTOR_PSEUDO_CLASS },
		{ NTH_OF_TYPE, CSS_SELECTOR_PSEUDO_CLASS },
		{ NTH_LAST_OF_TYPE, CSS_SELECTOR_PSEUDO_CLASS },
		{ LAST_CHILD, CSS_SELECTOR_PSEUDO_CLASS },
		{ FIRST_OF_TYPE, CSS_SELECTOR_PSEUDO_CLASS },
		{ LAST_OF_TYPE, CSS_SELECTOR_PSEUDO_CLASS },
		{ ONLY_CHILD, CSS_SELECTOR_PSEUDO_CLASS },
		{ ONLY_OF_TYPE, CSS_SELECTOR_PSEUDO_CLASS },
		{ EMPTY, CSS_SELECTOR_PSEUDO_CLASS },
		{ TARGET, CSS_SELECTOR_PSEUDO_CLASS },
		{ ENABLED, CSS_SELECTOR_PSEUDO_CLASS },
		{ DISABLED, CSS_SELECTOR_PSEUDO_CLASS },
		{ CHECKED, CSS_SELECTOR_PSEUDO_CLASS },
		{ NOT, CSS_SELECTOR_PSEUDO_CLASS },
		{ SCOPE, CSS_SELECTOR_PSEUDO_CLASS },

		{ FIRST_LINE, CSS_SELECTOR_PSEUDO_ELEMENT },
		{ FIRST_LETTER, CSS_SELECTOR_PSEUDO_ELEMENT },
		{ BEFORE, CSS_SELECTOR_PSEUDO_ELEMENT },
		{ AFTER, CSS_SELECTOR_PSEUDO_ELEMENT },
		{ PLACEHOLDER, CSS_SELECTOR_PSEUDO_ELEMENT }
	};
	css_selector_detail_value detail_value;
	css_selector_detail_value_type value_type =
			CSS_SELECTOR_DETAIL_VALUE_STRING;
	css_qname qname;
	const css_token *token;
	bool match = false, require_element = false, negate = false;
	bool inner_negate = false;
	uint32_t lut_idx;
	css_selector_type type = CSS_SELECTOR_PSEUDO_CLASS;/* GCC's braindead */
	css_error error;

	/* pseudo    -> ':' ':'? [ IDENT | FUNCTION ws any1 ws ')' ] */

	detail_value.string = NULL;

	token = parserutils_vector_iterate(vector, ctx);
	if (token == NULL || tokenIsChar(token, ':') == false)
		return CSS_INVALID;

	/* Optional second colon before pseudo element names */
	token = parserutils_vector_iterate(vector, ctx);
	if (token != NULL && tokenIsChar(token, ':')) {
		/* If present, we require a pseudo element */
		require_element = true;

		/* Consume subsequent token */
		token = parserutils_vector_iterate(vector, ctx);
	}

	/* Expect IDENT or FUNCTION */
	if (token == NULL || (token->type != CSS_TOKEN_IDENT &&
			token->type != CSS_TOKEN_FUNCTION))
		return CSS_INVALID;

	qname.ns = NULL;
	qname.name = token->idata;

	/* the shadow tree selectors :host, :host(), :host-context() and
	 * ::slotted(); they match nothing in a document's own sheets */
	{
		const char *n = lwc_string_data(token->idata);
		size_t l = lwc_string_length(token->idata);
		bool fn = token->type == CSS_TOKEN_FUNCTION;
		bool slotted = require_element && fn && !in_not && l == 7 &&
				strncasecmp(n, "slotted", 7) == 0;
		bool context = !require_element && fn && l == 12 &&
				strncasecmp(n, "host-context", 12) == 0;

		if (slotted || context || (!require_element && l == 4 &&
				strncasecmp(n, "host", 4) == 0)) {
			detail_value.has = NULL;
			if (fn) {
				error = parse_has(c, vector, ctx, true,
						&detail_value.has);
				if (error != CSS_OK)
					return error;
				token = parserutils_vector_iterate(vector, ctx);
				if (token == NULL ||
				    tokenIsChar(token, ')') == false) {
					css__stylesheet_has_destroy(c->sheet,
							detail_value.has);
					return CSS_INVALID;
				}
			}
			return css__stylesheet_selector_detail_init(c->sheet,
					slotted ? CSS_SELECTOR_SLOTTED :
						CSS_SELECTOR_HOST,
					&qname, detail_value,
					CSS_SELECTOR_DETAIL_VALUE_NTH, false,
					specific);
		}
	}

	/* a::-webkit-scrollbar in a style rule */
	if (require_element && c->in_rule && !c->in_has && !in_not &&
	    token->type == CSS_TOKEN_IDENT &&
	    lwc_string_length(token->idata) == 17 &&
	    strncasecmp(lwc_string_data(token->idata), "-webkit-scrollbar",
			17) == 0) {
		/* (nothing of the selector may follow) */
		token = parserutils_vector_peek(vector, *ctx);
		if (token != NULL && token->type != CSS_TOKEN_S &&
		    !tokenIsChar(token, ','))
			return CSS_INVALID;
		c->bars++;
		qname.name = c->strings[LEFT];
		return css__stylesheet_selector_detail_init(c->sheet,
				CSS_SELECTOR_PSEUDO_CLASS, &qname, detail_value,
				value_type, true, specific);
	}

	/* :defined: taken to hold for every element (custom elements are not
	 * hidden until their script has come): the negation of a selector
	 * that matches nothing */
	if (!require_element && token->type == CSS_TOKEN_IDENT &&
	    lwc_string_length(token->idata) == 7 &&
	    strncasecmp(lwc_string_data(token->idata), "defined", 7) == 0) {
		qname.name = c->strings[LEFT];
		return css__stylesheet_selector_detail_init(c->sheet,
				CSS_SELECTOR_PSEUDO_CLASS, &qname, detail_value,
				value_type, true, specific);
	}

	/* ::part(a) and ::part(a b) */
	if (require_element && !in_not && token->type == CSS_TOKEN_FUNCTION &&
	    lwc_string_length(token->idata) == 4 &&
	    strncasecmp(lwc_string_data(token->idata), "part", 4) == 0) {
		int n = 0;
		do {
			consumeWhitespace(vector, ctx);
			token = parserutils_vector_iterate(vector, ctx);
			if (token != NULL && token->type == CSS_TOKEN_IDENT) {
				if (n == 0)
					qname.name = token->idata;
				else
					detail_value.string = token->idata;
				n++;
			}
		} while (token != NULL && token->type == CSS_TOKEN_IDENT);
		if (token == NULL || tokenIsChar(token, ')') == false ||
				n < 1 || n > 2)
			return CSS_INVALID;
		return css__stylesheet_selector_detail_init(c->sheet,
				CSS_SELECTOR_PART, &qname, detail_value,
				CSS_SELECTOR_DETAIL_VALUE_STRING, false,
				specific);
	}

	/* Standard pseudo-elements NetSurf does not generate (::backdrop,
	 * ::selection, ::marker...): accepted as a
	 * selector that matches nothing, so a list such as
	 * ":root, ::backdrop" keeps its rule instead of being dropped whole. */
	if (require_element && !in_not && unrendered_pseudo_element(
			lwc_string_data(token->idata),
			lwc_string_length(token->idata))) {
		if (token->type == CSS_TOKEN_FUNCTION) {
			int depth = 1;
			while (depth > 0) {
				token = parserutils_vector_iterate(vector, ctx);
				if (token == NULL)
					return CSS_INVALID;
				if (token->type == CSS_TOKEN_FUNCTION ||
						tokenIsChar(token, '('))
					depth++;
				else if (tokenIsChar(token, ')'))
					depth--;
			}
		}
		qname.name = c->strings[LEFT];
		return css__stylesheet_selector_detail_init(c->sheet,
				CSS_SELECTOR_PSEUDO_CLASS, &qname, detail_value,
				value_type, false, specific);
	}

	if (!require_element && token->type == CSS_TOKEN_FUNCTION &&
	    ((lwc_string_length(token->idata) == 3 &&
	      strncasecmp(lwc_string_data(token->idata), "has", 3) == 0) ||
	     (lwc_string_length(token->idata) == 2 &&
	      strncasecmp(lwc_string_data(token->idata), "is", 2) == 0) ||
	     (lwc_string_length(token->idata) == 5 &&
	      strncasecmp(lwc_string_data(token->idata), "where", 5) == 0))) {
		bool is = lwc_string_length(token->idata) != 3;
		error = parse_has(c, vector, ctx, is, &detail_value.has);
		if (error != CSS_OK)
			return error;
		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || tokenIsChar(token, ')') == false) {
			css__stylesheet_has_destroy(c->sheet,
					detail_value.has);
			return CSS_INVALID;
		}
		return css__stylesheet_selector_detail_init(c->sheet,
				is ? CSS_SELECTOR_IS : CSS_SELECTOR_HAS,
				&qname, detail_value,
				CSS_SELECTOR_DETAIL_VALUE_NTH, false, specific);
	}

	if (!require_element && token->type == CSS_TOKEN_IDENT &&
			state_pseudo_class(token->idata))
		return css__stylesheet_selector_detail_init(c->sheet,
				CSS_SELECTOR_PSEUDO_CLASS, &qname, detail_value,
				value_type, false, specific);

	/* Search lut for selector type */
	for (lut_idx = 0; lut_idx < N_ELEMENTS(pseudo_lut); lut_idx++) {
		if ((lwc_string_caseless_isequal(qname.name,
				c->strings[pseudo_lut[lut_idx].index],
				&match) == lwc_error_ok) && match) {
			type = pseudo_lut[lut_idx].type;
			break;
		}
	}

	/* Not found: invalid */
	if (lut_idx == N_ELEMENTS(pseudo_lut))
		return CSS_INVALID;

	/* outside a scoped context (all of ours), :scope is :root */
	if (pseudo_lut[lut_idx].index == SCOPE)
		qname.name = c->strings[ROOT];

	/* ::placeholder has no single-colon form */
	if (!require_element && pseudo_lut[lut_idx].index == PLACEHOLDER)
		return CSS_INVALID;

	/* Required a pseudo element, but didn't find one: invalid */
	if (require_element && type != CSS_SELECTOR_PSEUDO_ELEMENT)
		return CSS_INVALID;

	/* :not() and pseudo elements are not permitted in :not() */
	if (in_not && (type == CSS_SELECTOR_PSEUDO_ELEMENT ||
			pseudo_lut[lut_idx].index == NOT))
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_FUNCTION) {
		int fun_type = pseudo_lut[lut_idx].index;

		consumeWhitespace(vector, ctx);

		if (fun_type == LANG) {
			/* IDENT */
			token = parserutils_vector_iterate(vector, ctx);
			if (token == NULL || token->type != CSS_TOKEN_IDENT)
				return CSS_INVALID;

			detail_value.string = token->idata;
			value_type = CSS_SELECTOR_DETAIL_VALUE_STRING;

			consumeWhitespace(vector, ctx);
		} else if (fun_type == NTH_CHILD ||
				fun_type == NTH_LAST_CHILD ||
				fun_type == NTH_OF_TYPE ||
				fun_type == NTH_LAST_OF_TYPE) {
			/* an + b */
			error = parseNth(c, vector, ctx, &detail_value);
			if (error != CSS_OK)
				return error;

			value_type = CSS_SELECTOR_DETAIL_VALUE_NTH;
		} else if (fun_type == NOT) {
			/* type_selector | specific, or else a selector list */
			int32_t start = *ctx;
			if (not_needs_list(vector, start)) {
				css_selector_detail_value v;
				error = parse_has(c, vector, ctx, true, &v.has);
				if (error != CSS_OK)
					return error;
				token = parserutils_vector_iterate(vector, ctx);
				if (token == NULL ||
				    tokenIsChar(token, ')') == false) {
					css__stylesheet_has_destroy(c->sheet,
							v.has);
					return CSS_INVALID;
				}
				/* (named "not": only "where" is special) */
				return css__stylesheet_selector_detail_init(
						c->sheet, CSS_SELECTOR_IS,
						&qname, v,
						CSS_SELECTOR_DETAIL_VALUE_NTH,
						true, specific);
			}
			token = parserutils_vector_peek(vector, *ctx);
			if (token == NULL)
				return CSS_INVALID;

			if (token->type == CSS_TOKEN_IDENT ||
					tokenIsChar(token, '*') ||
					tokenIsChar(token, '|')) {
				/* Have type selector */
				error = parseTypeSelector(c, vector, ctx,
						&qname);
				if (error != CSS_OK)
					return error;

				type = CSS_SELECTOR_ELEMENT;

				/* Ensure lwc insensitive string is available
				 * for element names */
				if (qname.name->insensitive == NULL &&
						lwc__intern_caseless_string(
						qname.name) != lwc_error_ok)
					return CSS_NOMEM;

				detail_value.string = NULL;
				value_type = CSS_SELECTOR_DETAIL_VALUE_STRING;
			} else {
				/* specific */
				css_selector_detail det;

				error = parseSpecific(c, vector, ctx, true,
						&det);
				if (error != CSS_OK)
					return error;

				qname = det.qname;
				type = det.type;
				detail_value = det.value;
				value_type = det.value_type;
				inner_negate = det.negate;
			}

			negate = !inner_negate;

			consumeWhitespace(vector, ctx);
		}

		token = parserutils_vector_iterate(vector, ctx);
		if (token == NULL || tokenIsChar(token, ')') == false) {
			if (type >= CSS_SELECTOR_HAS &&
					detail_value.has != NULL)
				css__stylesheet_has_destroy(c->sheet,
						detail_value.has);
			return CSS_INVALID;
		}
	}

	return css__stylesheet_selector_detail_init(c->sheet,
			type, &qname, detail_value, value_type,
			negate, specific);
}

css_error parseSpecific(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		bool in_not, css_selector_detail *specific)
{
	css_error error;
	const css_token *token;

	/* specific  -> [ HASH | class | attrib | pseudo ] */

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_HASH) {
		css_qname qname;
		css_selector_detail_value detail_value;

		detail_value.string = NULL;

		qname.ns = NULL;
		qname.name = token->idata;

		/* Ensure lwc insensitive string is available for id names */
		if (qname.name->insensitive == NULL &&
				lwc__intern_caseless_string(
				qname.name) != lwc_error_ok)
			return CSS_NOMEM;

		error = css__stylesheet_selector_detail_init(c->sheet,
				CSS_SELECTOR_ID, &qname, detail_value,
				CSS_SELECTOR_DETAIL_VALUE_STRING, false,
				specific);
		if (error != CSS_OK)
			return error;

		parserutils_vector_iterate(vector, ctx);
	} else if (tokenIsChar(token, '.')) {
		error = parseClass(c, vector, ctx, specific);
		if (error != CSS_OK)
			return error;
	} else if (tokenIsChar(token, '[')) {
		error = parseAttrib(c, vector, ctx, specific);
		if (error != CSS_OK)
			return error;
	} else if (tokenIsChar(token, ':')) {
		error = parsePseudo(c, vector, ctx, in_not, specific);
		if (error != CSS_OK)
			return error;
	} else {
		return CSS_INVALID;
	}

	return CSS_OK;
}

css_error parseAppendSpecific(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector **parent)
{
	css_error error;
	css_selector_detail specific;

	error = parseSpecific(c, vector, ctx, false, &specific);
	if (error != CSS_OK)
		return error;

	return css__stylesheet_selector_append_specific(c->sheet, parent,
			&specific);
}

css_error parseSelectorSpecifics(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector **parent)
{
	css_error error;
	const css_token *token;

	/* specifics -> specific* */
	while ((token = parserutils_vector_peek(vector, *ctx)) != NULL &&
			token->type != CSS_TOKEN_S &&
			tokenIsChar(token, '+') == false &&
			tokenIsChar(token, '>') == false &&
			tokenIsChar(token, '~') == false &&
			tokenIsChar(token, ')') == false &&
			tokenIsChar(token, ',') == false &&
			at_slotted(vector, *ctx) == false) {
		error = parseAppendSpecific(c, vector, ctx, parent);
		if (error != CSS_OK)
			return error;
	}

	return CSS_OK;
}

css_error parseTypeSelector(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_qname *qname)
{
	const css_token *token;
	css_error error;
	lwc_string *prefix = NULL;

	/* type_selector    -> namespace_prefix? element_name
	 * namespace_prefix -> [ IDENT | '*' ]? '|'
	 * element_name	    -> IDENT | '*'
	 */

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (tokenIsChar(token, '|') == false) {
		prefix = token->idata;

		parserutils_vector_iterate(vector, ctx);

		token = parserutils_vector_peek(vector, *ctx);
	}

	if (token != NULL && tokenIsChar(token, '|')) {
		/* Have namespace prefix */
		parserutils_vector_iterate(vector, ctx);

		/* Expect element_name */
		token = parserutils_vector_iterate(vector, ctx);

		if (token == NULL || (token->type != CSS_TOKEN_IDENT &&
				tokenIsChar(token, '*') == false)) {
			return CSS_INVALID;
		}

		error = lookupNamespace(c, prefix, &qname->ns);
		if (error != CSS_OK)
			return error;

		qname->name = token->idata;
	} else {
		/* No namespace prefix */
		if (c->default_namespace == NULL) {
			qname->ns = c->strings[UNIVERSAL];
		} else {
			qname->ns = c->default_namespace;
		}

		qname->name = prefix;
	}

	/* Ensure lwc insensitive string is available for element names */
	if (qname->name->insensitive == NULL &&
			lwc__intern_caseless_string(
			qname->name) != lwc_error_ok)
		return CSS_NOMEM;

	return CSS_OK;
}

css_error parseSimpleSelector(css_language *c,
		const parserutils_vector *vector, int32_t *ctx,
		css_selector **result)
{
	int32_t orig_ctx = *ctx;
	css_error error;
	const css_token *token;
	css_selector *selector;
	css_qname qname;

	/* simple_selector  -> type_selector specifics
	 *		    -> specific specifics
	 */

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL)
		return CSS_INVALID;

	if (token->type == CSS_TOKEN_IDENT || tokenIsChar(token, '*') ||
			tokenIsChar(token, '|')) {
		/* Have type selector */
		error = parseTypeSelector(c, vector, ctx, &qname);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}

		error = css__stylesheet_selector_create(c->sheet,
				&qname, &selector);
		if (error != CSS_OK) {
			*ctx = orig_ctx;
			return error;
		}
	} else {
		/* Universal selector */
		if (c->default_namespace == NULL)
			qname.ns = c->strings[UNIVERSAL];
		else
			qname.ns = c->default_namespace;

		qname.name = c->strings[UNIVERSAL];

		error = css__stylesheet_selector_create(c->sheet,
				&qname, &selector);
		if (error != CSS_OK)
			return error;

		/* "::slotted(x)": any slot; parseSelector does the rest */
		if (c->in_slotted == false && at_slotted(vector, *ctx)) {
			*result = selector;
			return CSS_OK;
		}

		/* Ensure we have at least one specific selector */
		error = parseAppendSpecific(c, vector, ctx, &selector);
		if (error != CSS_OK) {
			css__stylesheet_selector_destroy(c->sheet, selector);
			return error;
		}
	}

	error = parseSelectorSpecifics(c, vector, ctx, &selector);
	if (error != CSS_OK) {
		css__stylesheet_selector_destroy(c->sheet, selector);
		return error;
	}

	*result = selector;

	return CSS_OK;
}

css_error parseCombinator(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_combinator *result)
{
	const css_token *token;
	css_combinator comb = CSS_COMBINATOR_NONE;

	/* combinator	   -> ws '+' ws | ws '>' ws | ws '~' ws | ws1 */

	UNUSED(c);

	while ((token = parserutils_vector_peek(vector, *ctx)) != NULL) {
		if (tokenIsChar(token, '+'))
			comb = CSS_COMBINATOR_SIBLING;
		else if (tokenIsChar(token, '>'))
			comb = CSS_COMBINATOR_PARENT;
		else if (tokenIsChar(token, '~'))
			comb = CSS_COMBINATOR_GENERIC_SIBLING;
		else if (token->type == CSS_TOKEN_S)
			comb = CSS_COMBINATOR_ANCESTOR;
		else
			break;

		parserutils_vector_iterate(vector, ctx);

		/* If we've seen a '+', '>', or '~', we're done. */
		if (comb != CSS_COMBINATOR_ANCESTOR)
			break;
	}

	/* No valid combinator found */
	if (comb == CSS_COMBINATOR_NONE)
		return CSS_INVALID;

	/* Consume any trailing whitespace */
	consumeWhitespace(vector, ctx);

	*result = comb;

	return CSS_OK;
}

css_error parseSelector(css_language *c, const parserutils_vector *vector,
		int32_t *ctx, css_selector **result)
{
	css_error error;
	const css_token *token = NULL;
	css_selector *selector = NULL;

	/* selector -> simple_selector [ combinator simple_selector ]* ws
	 *
	 * Note, however, that, as combinator can be wholly whitespace,
	 * there's an ambiguity as to whether "ws" has been reached. We
	 * resolve this by attempting to extract a combinator, then
	 * recovering when we detect that we've reached the end of the
	 * selector.
	 */

	error = parseSimpleSelector(c, vector, ctx, &selector);
	if (error != CSS_OK)
		return error;
	*result = selector;

	while ((token = parserutils_vector_peek(vector, *ctx)) != NULL &&
			tokenIsChar(token, ')') == false &&
			tokenIsChar(token, ',') == false) {
		css_combinator comb = CSS_COMBINATOR_NONE;
		css_selector *other = NULL;

		/* "a::slotted(b)": b as a child of the slot a (they are
		 * matched in the tree with slots filled).  "a::part(b)":
		 * likewise, as a child of the host a */
		if (at_slotted(vector, *ctx)) {
			if (c->in_has)
				return CSS_INVALID;
			c->in_slotted = true;
			error = parseSimpleSelector(c, vector, ctx, &other);
			c->in_slotted = false;
			if (error != CSS_OK)
				return error;
			*result = other;
			error = css__stylesheet_selector_combine(c->sheet,
					CSS_COMBINATOR_PARENT, selector, other);
			if (error != CSS_OK) {
				css__stylesheet_selector_destroy(c->sheet,
						selector);
				return error;
			}
			selector = other;
			continue;
		}

		error = parseCombinator(c, vector, ctx, &comb);
		if (error != CSS_OK)
			return error;

		/* In the case of "html , body { ... }", the whitespace after
		 * "html" and "body" will be considered an ancestor combinator.
		 * This clearly is not the case, however. Therefore, as a
		 * special case, if we've got an ancestor combinator and there
		 * are no further tokens, or if the next token is a comma,
		 * we ignore the supposed combinator and continue. */
		if (comb == CSS_COMBINATOR_ANCESTOR &&
				((token = parserutils_vector_peek(vector,
					*ctx)) == NULL ||
				tokenIsChar(token, ')') ||
				tokenIsChar(token, ',')))
			continue;

		error = parseSimpleSelector(c, vector, ctx, &other);
		if (error != CSS_OK)
			return error;

		*result = other;

		error = css__stylesheet_selector_combine(c->sheet,
				comb, selector, other);
		if (error != CSS_OK) {
			css__stylesheet_selector_destroy(c->sheet, selector);
			return error;
		}

		selector = other;
	}

	return CSS_OK;
}

static css_error parseSelectors(css_language *c, const parserutils_vector *vector,
		css_rule *rule)
{
	css_error error;
	const css_token *token = NULL;
	css_selector *selector = NULL;
	int32_t ctx = 0;

	/* Strip any leading whitespace (can happen if in nested block) */
	consumeWhitespace(vector, &ctx);

	/* selector_list   -> selector [ ',' ws selector ]* */

	error = parseSelector(c, vector, &ctx, &selector);
	if (error != CSS_OK) {
		if (selector != NULL)
			css__stylesheet_selector_destroy(c->sheet, selector);
		return error;
	}

	assert(selector != NULL);

	error = css__stylesheet_rule_add_selector(c->sheet, rule, selector);
	if (error != CSS_OK) {
		css__stylesheet_selector_destroy(c->sheet, selector);
		return error;
	}

	while (parserutils_vector_peek(vector, ctx) != NULL) {
		token = parserutils_vector_iterate(vector, &ctx);
		if (tokenIsChar(token, ',') == false)
			return CSS_INVALID;

		consumeWhitespace(vector, &ctx);

		selector = NULL;

		error = parseSelector(c, vector, &ctx, &selector);
		if (error != CSS_OK) {
			if (selector != NULL) {
				css__stylesheet_selector_destroy(c->sheet,
						selector);
			}
			return error;
		}

		assert(selector != NULL);

		error = css__stylesheet_rule_add_selector(c->sheet, rule,
				selector);
		if (error != CSS_OK) {
			css__stylesheet_selector_destroy(c->sheet, selector);
			return error;
		}
	}

	return CSS_OK;
}

css_error parseSelectorList(css_language *c, const parserutils_vector *vector,
		css_rule *rule)
{
	css_error error;

	c->in_rule = true;
	c->bars = 0;
	error = parseSelectors(c, vector, rule);
	c->in_rule = false;
	if (error == CSS_OK && c->bars != 0) {
		/* a::-webkit-scrollbar { }: taken as a rule for the element
		 * that has the bars, see handleDeclaration().  Not when
		 * mixed with other selectors */
		if (c->bars != rule->items)
			return CSS_INVALID;
		rule->bars = 1;
	}
	return error;
}

/******************************************************************************
 * Property parsing functions						      *
 ******************************************************************************/

/* see parseProperty(): a mask image becomes the background image, its URL
 * tagged "#ns-mask"; the renderer then paints the image's shape in the
 * background colour, which is what a mask over a solid colour shows. */
static css_error parseMaskImage(css_language *c,
		const parserutils_vector *vector, int32_t *ctx, css_rule *rule,
		bool shorthand)
{
	css_style *style = NULL;
	const css_token *token;
	css_token tagged;
	parserutils_vector *one = NULL;
	int32_t orig = *ctx, octx = 0;
	css_error error;
	uint8_t flags = 0;
	const char *u;
	size_t ul;
	char *buf;

	token = parserutils_vector_peek(vector, *ctx);
	if (token == NULL || token->type != CSS_TOKEN_URI)
		return CSS_INVALID;	/* none, gradients: no mask at all */
	parserutils_vector_iterate(vector, ctx);

	u = lwc_string_data(token->idata);
	ul = lwc_string_length(token->idata);
	if (memchr(u, '#', ul) != NULL || ul > 1024 * 1024) {
		*ctx = orig;
		return CSS_INVALID;	/* sprite fragment: can't tag it */
	}
	buf = malloc(ul + 9);
	if (buf == NULL)
		return CSS_NOMEM;
	memcpy(buf, u, ul);
	memcpy(buf + ul, "#ns-mask", 8);
	tagged = *token;
	tagged.data.data = NULL;
	tagged.data.len = 0;
	if (lwc_intern_string(buf, ul + 8, &tagged.idata) != lwc_error_ok) {
		free(buf);
		return CSS_NOMEM;
	}
	free(buf);

	if (shorthand) {
		/* mask: url() <position> / <size> <repeat> ...: rest ignored */
		while (parserutils_vector_peek(vector, *ctx) != NULL)
			parserutils_vector_iterate(vector, ctx);
	} else {
		error = css__parse_important(c, vector, ctx, &flags);
		if (error != CSS_OK)
			goto fail;
		consumeWhitespace(vector, ctx);
		if (parserutils_vector_peek(vector, *ctx) != NULL) {
			error = CSS_INVALID;	/* several layers */
			goto fail;
		}
	}

	error = CSS_NOMEM;
	if (parserutils_vector_create(sizeof(css_token), 2, &one) !=
			PARSERUTILS_OK ||
	    parserutils_vector_append(one, &tagged) != PARSERUTILS_OK)
		goto fail;
	error = css__stylesheet_style_create(c->sheet, &style);
	if (error != CSS_OK)
		goto fail;
	error = property_handlers[BACKGROUND_IMAGE - FIRST_PROP](c, one,
			&octx, style);
	if (error != CSS_OK)
		goto fail;
	error = css__stylesheet_style_appendOPV(style,
			CSS_PROP_BACKGROUND_REPEAT, 0, BACKGROUND_REPEAT_NO_REPEAT);
	if (error != CSS_OK)
		goto fail;
	if (flags != 0)
		css__make_style_important(style);
	error = css__stylesheet_rule_append_style(c->sheet, rule, style);
	if (error != CSS_OK)
		goto fail;
	parserutils_vector_destroy(one);
	lwc_string_unref(tagged.idata);
	return CSS_OK;

fail:
	if (style != NULL)
		css__stylesheet_style_destroy(style);
	if (one != NULL)
		parserutils_vector_destroy(one);
	lwc_string_unref(tagged.idata);
	*ctx = orig;
	return error;
}


/******************************************************************************
 * Logical properties (padding-inline, margin-block, inset, inline-size, ...) *
 *                                                                            *
 * Mapped to the physical ones for horizontal, left-to-right text, with a   *
 * flag by which left and right change places in text that goes the other   *
 * way (cascade_style): a                                                    *
 * longhand is parsed under its physical name; a shorthand's one or two (or *
 * for inset, one to four) values are handed to each physical longhand.     *
 ******************************************************************************/

uint8_t css__side_flag;

struct logical_map {
	const char *name;
	const char *phys[4];	/* start/end, or top right bottom left */
	int kind;		/* 0: longhand, 1: pair, 2: same value to both,
				 * 3: four sides */
};

static const struct logical_map logical_props[] = {
	{ "padding-inline-start", { "padding-left" }, 0 },
	{ "padding-inline-end", { "padding-right" }, 0 },
	{ "padding-block-start", { "padding-top" }, 0 },
	{ "padding-block-end", { "padding-bottom" }, 0 },
	{ "margin-inline-start", { "margin-left" }, 0 },
	{ "margin-inline-end", { "margin-right" }, 0 },
	{ "margin-block-start", { "margin-top" }, 0 },
	{ "margin-block-end", { "margin-bottom" }, 0 },
	{ "inset-inline-start", { "left" }, 0 },
	{ "inset-inline-end", { "right" }, 0 },
	{ "inset-block-start", { "top" }, 0 },
	{ "inset-block-end", { "bottom" }, 0 },
	{ "inline-size", { "width" }, 0 },
	{ "block-size", { "height" }, 0 },
	{ "min-inline-size", { "min-width" }, 0 },
	{ "max-inline-size", { "max-width" }, 0 },
	{ "min-block-size", { "min-height" }, 0 },
	{ "max-block-size", { "max-height" }, 0 },
	{ "overflow-inline", { "overflow-x" }, 0 },
	{ "overflow-block", { "overflow-y" }, 0 },
	{ "border-inline-start", { "border-left" }, 0 },
	{ "border-inline-end", { "border-right" }, 0 },
	{ "border-block-start", { "border-top" }, 0 },
	{ "border-block-end", { "border-bottom" }, 0 },
	{ "border-inline-start-width", { "border-left-width" }, 0 },
	{ "border-inline-end-width", { "border-right-width" }, 0 },
	{ "border-block-start-width", { "border-top-width" }, 0 },
	{ "border-block-end-width", { "border-bottom-width" }, 0 },
	{ "border-inline-start-style", { "border-left-style" }, 0 },
	{ "border-inline-end-style", { "border-right-style" }, 0 },
	{ "border-block-start-style", { "border-top-style" }, 0 },
	{ "border-block-end-style", { "border-bottom-style" }, 0 },
	{ "border-inline-start-color", { "border-left-color" }, 0 },
	{ "border-inline-end-color", { "border-right-color" }, 0 },
	{ "border-block-start-color", { "border-top-color" }, 0 },
	{ "border-block-end-color", { "border-bottom-color" }, 0 },
	{ "border-start-start-radius", { "border-top-left-radius" }, 0 },
	{ "border-start-end-radius", { "border-top-right-radius" }, 0 },
	{ "border-end-start-radius", { "border-bottom-left-radius" }, 0 },
	{ "border-end-end-radius", { "border-bottom-right-radius" }, 0 },
	{ "padding-inline", { "padding-left", "padding-right" }, 1 },
	{ "padding-block", { "padding-top", "padding-bottom" }, 1 },
	{ "margin-inline", { "margin-left", "margin-right" }, 1 },
	{ "margin-block", { "margin-top", "margin-bottom" }, 1 },
	{ "inset-inline", { "left", "right" }, 1 },
	{ "inset-block", { "top", "bottom" }, 1 },
	{ "border-inline-width", { "border-left-width",
			"border-right-width" }, 1 },
	{ "border-block-width", { "border-top-width",
			"border-bottom-width" }, 1 },
	{ "border-inline-style", { "border-left-style",
			"border-right-style" }, 1 },
	{ "border-block-style", { "border-top-style",
			"border-bottom-style" }, 1 },
	{ "border-inline-color", { "border-left-color",
			"border-right-color" }, 1 },
	{ "border-block-color", { "border-top-color",
			"border-bottom-color" }, 1 },
	{ "border-inline", { "border-left", "border-right" }, 2 },
	{ "border-block", { "border-top", "border-bottom" }, 2 },
	{ "inset", { "top", "right", "bottom", "left" }, 3 },
};

/* parse tokens [from, to) (plus "!important" when important) as name */
static css_error logical_one(css_language *c, const char *name,
		const css_token *const *toks, int32_t from, int32_t to,
		bool important, css_rule *rule)
{
	parserutils_vector *v = NULL;
	css_token prop, bang, imp;
	css_error error = CSS_NOMEM;
	int32_t i, vctx = 0;

	memset(&prop, 0, sizeof prop);
	prop.type = CSS_TOKEN_IDENT;
	if (lwc_intern_string(name, strlen(name), &prop.idata) !=
			lwc_error_ok)
		return CSS_NOMEM;
	if (parserutils_vector_create(sizeof(css_token), 8, &v) !=
			PARSERUTILS_OK)
		goto out;
	for (i = from; i < to; i++)
		if (parserutils_vector_append(v, (void *) toks[i]) !=
				PARSERUTILS_OK)
			goto out;
	if (important) {
		memset(&bang, 0, sizeof bang);
		bang.type = CSS_TOKEN_CHAR;
		bang.data.data = (uint8_t *) "!";
		bang.data.len = 1;
		if (lwc_intern_string("!", 1, &bang.idata) != lwc_error_ok)
			goto out;
		memset(&imp, 0, sizeof imp);
		imp.type = CSS_TOKEN_IDENT;
		imp.data.data = (uint8_t *) "important";
		imp.data.len = 9;
		if (lwc_intern_string("important", 9, &imp.idata) !=
				lwc_error_ok) {
			lwc_string_unref(bang.idata);
			goto out;
		}
		if (parserutils_vector_append(v, &bang) == PARSERUTILS_OK &&
		    parserutils_vector_append(v, &imp) == PARSERUTILS_OK)
			error = parseProperty(c, &prop, v, &vctx, rule);
		lwc_string_unref(bang.idata);
		lwc_string_unref(imp.idata);
		goto out;
	}
	error = parseProperty(c, &prop, v, &vctx, rule);
out:
	if (v != NULL)
		parserutils_vector_destroy(v);
	lwc_string_unref(prop.idata);
	return error;
}

#define LOGICAL_MAX_TOKENS 64

/* CSS_INVALID with *handled false: not a logical property */
static css_error parseLogical(css_language *c, const css_token *property,
		const parserutils_vector *vector, int32_t *ctx,
		css_rule *rule, bool *handled)
{
	const char *pn = lwc_string_data(property->idata);
	size_t pl = lwc_string_length(property->idata);
	const struct logical_map *m = NULL;
	const css_token *toks[LOGICAL_MAX_TOKENS];
	int32_t n = 0, ncomp = 0, start[4], end[4], depth = 0, i, orig = *ctx;
	bool important = false, inws = true;
	const css_token *t;
	css_error error = CSS_OK;
	uint8_t side;
	size_t k;

	*handled = false;
	if (pl < 5 || !(pn[0] == 'p' || pn[0] == 'P' || pn[0] == 'm' ||
			pn[0] == 'M' || pn[0] == 'i' || pn[0] == 'I' ||
			pn[0] == 'b' || pn[0] == 'B' || pn[0] == 'o' ||
			pn[0] == 'O' || pn[0] == 'a' || pn[0] == 'A'))
		return CSS_INVALID;
	for (k = 0; k < sizeof(logical_props) / sizeof(logical_props[0]);
			k++) {
		if (strlen(logical_props[k].name) == pl &&
		    strncasecmp(logical_props[k].name, pn, pl) == 0) {
			m = &logical_props[k];
			break;
		}
	}
	if (m == NULL)
		return CSS_INVALID;
	*handled = true;
	/* (inset names physical sides, for all that it is in this table) */
	side = m->kind != 3 ? FLAG_START_SIDE : 0;

	if (m->kind == 0) {
		css_token phys = *property;
		if (lwc_intern_string(m->phys[0], strlen(m->phys[0]),
				&phys.idata) != lwc_error_ok)
			return CSS_NOMEM;
		css__side_flag = side;
		error = parseProperty(c, &phys, vector, ctx, rule);
		css__side_flag = 0;
		lwc_string_unref(phys.idata);
		return error;
	}

	/* the value's tokens, its top-level components, and !important */
	while ((t = parserutils_vector_iterate(vector, ctx)) != NULL) {
		if (depth == 0 && tokenIsChar(t, '!')) {
			const css_token *u;
			consumeWhitespace(vector, ctx);
			u = parserutils_vector_iterate(vector, ctx);
			if (u == NULL || u->type != CSS_TOKEN_IDENT ||
			    strcasecmp(lwc_string_data(u->idata),
					"important") != 0)
				goto invalid;
			consumeWhitespace(vector, ctx);
			if (parserutils_vector_peek(vector, *ctx) != NULL)
				goto invalid;
			important = true;
			break;
		}
		if (n == LOGICAL_MAX_TOKENS)
			goto invalid;
		if (t->type == CSS_TOKEN_S) {
			if (depth == 0) {
				if (!inws && ncomp > 0)
					end[ncomp - 1] = n;
				inws = true;
				continue;
			}
		} else if (depth == 0 && inws) {
			if (ncomp == 4)
				goto invalid;
			start[ncomp] = n;
			end[ncomp] = -1;
			ncomp++;
			inws = false;
		}
		if (t->type == CSS_TOKEN_FUNCTION || tokenIsChar(t, '(') ||
				tokenIsChar(t, '['))
			depth++;
		else if ((tokenIsChar(t, ')') || tokenIsChar(t, ']')) &&
				depth > 0)
			depth--;
		toks[n++] = t;
	}
	if (ncomp > 0 && end[ncomp - 1] < 0)
		end[ncomp - 1] = n;
	if (ncomp == 0)
		goto invalid;

	if (m->kind == 2) {
		/* border-inline: the whole value to both sides */
		css__side_flag = side;
		for (i = 0; i < 2 && error == CSS_OK; i++)
			error = logical_one(c, m->phys[i], toks, 0, n,
					important, rule);
		css__side_flag = 0;
		return error;
	}
	if (m->kind == 1) {
		if (ncomp > 2)
			goto invalid;
		css__side_flag = side;
		for (i = 0; i < 2 && error == CSS_OK; i++) {
			int ci = ncomp == 2 ? i : 0;
			error = logical_one(c, m->phys[i], toks, start[ci],
					end[ci], important, rule);
		}
		css__side_flag = 0;
		return error;
	}
	/* inset: top right bottom left, as margin */
	for (i = 0; i < 4 && error == CSS_OK; i++) {
		static const int pick[4][4] = { { 0, 0, 0, 0 },
			{ 0, 1, 0, 1 }, { 0, 1, 2, 1 }, { 0, 1, 2, 3 } };
		int ci = pick[ncomp - 1][i];
		error = logical_one(c, m->phys[i], toks, start[ci], end[ci],
				important, rule);
	}
	return error;

invalid:
	*ctx = orig;
	return CSS_INVALID;
}

/* is this FUNCTION token a CSS gradient (any vendor or repeating form)? */
static bool token_is_gradient(const css_token *t)
{
	const char *d;
	size_t l;
	if (t == NULL || t->type != CSS_TOKEN_FUNCTION || t->idata == NULL)
		return false;
	d = lwc_string_data(t->idata);
	l = lwc_string_length(t->idata);
	return (l >= 8 && strncasecmp(d + l - 8, "gradient", 8) == 0);
}

/* index of the ')' closing the function whose FUNCTION token is at f */
static int32_t function_end(const parserutils_vector *vector, int32_t f)
{
	int32_t i = f + 1;
	int depth = 1;
	const css_token *t;
	while ((t = parserutils_vector_peek(vector, i)) != NULL) {
		if (t->type == CSS_TOKEN_FUNCTION)
			depth++;
		else if (t->type == CSS_TOKEN_CHAR &&
				lwc_string_length(t->idata) == 1 &&
				lwc_string_data(t->idata)[0] == ')' &&
				--depth == 0)
			return i;
		i++;
	}
	return i;
}


/* the kind of gradient a FUNCTION token is, of those we can draw: 'l'inear,
 * 'r'adial or 'c'onic, or 0; whether it repeats */
static char gradient_kind(const css_token *t, bool *repeats)
{
	const char *d;
	size_t l;

	*repeats = false;
	if (!token_is_gradient(t))
		return 0;
	d = lwc_string_data(t->idata);
	l = lwc_string_length(t->idata);
	if (l >= 15 && strncasecmp(d + l - 15, "linear-gradient", 15) == 0) {
		*repeats = l >= 25 &&
				strncasecmp(d + l - 25, "repeating-", 10) == 0;
		return 'l';
	}
	/* (the prefixed radial ones are written another way) */
	if (l > 10 && strncasecmp(d, "repeating-", 10) == 0) {
		*repeats = true;
		d += 10;
		l -= 10;
	}
	if (l == 15 && strncasecmp(d, "radial-gradient", 15) == 0)
		return 'r';
	if (l == 14 && strncasecmp(d, "conic-gradient", 14) == 0)
		return 'c';
	return 0;
}

/* is this FUNCTION token a gradient we can draw? */
static bool token_is_linear_gradient(const css_token *t)
{
	bool repeats;
	return gradient_kind(t, &repeats) != 0;
}

static bool tok_ident_is(const css_token *t, const char *w)
{
	size_t l = strlen(w);
	return t != NULL && t->type == CSS_TOKEN_IDENT &&
		lwc_string_length(t->idata) == l &&
		strncasecmp(lwc_string_data(t->idata), w, l) == 0;
}

/* side keyword: 1 top, 2 right, 4 bottom, 8 left, 0 none */
static int tok_side(const css_token *t)
{
	if (tok_ident_is(t, "top")) return 1;
	if (tok_ident_is(t, "right")) return 2;
	if (tok_ident_is(t, "bottom")) return 4;
	if (tok_ident_is(t, "left")) return 8;
	return 0;
}

/* direction text for "to <sides>" (bit set): degrees, or a corner c1-c4 */
static void side_dir(int sides, char *buf, size_t len)
{
	switch (sides) {
	case 1: snprintf(buf, len, "0"); break;
	case 2: snprintf(buf, len, "90"); break;
	case 4: snprintf(buf, len, "180"); break;
	case 8: snprintf(buf, len, "270"); break;
	case 1 | 2: snprintf(buf, len, "c1"); break;
	case 4 | 2: snprintf(buf, len, "c2"); break;
	case 4 | 8: snprintf(buf, len, "c3"); break;
	case 1 | 8: snprintf(buf, len, "c4"); break;
	default: snprintf(buf, len, "180"); break;
	}
}

static int opposite_sides(int s)
{
	int o = 0;
	if (s & 1) o |= 4;
	if (s & 4) o |= 1;
	if (s & 2) o |= 8;
	if (s & 8) o |= 2;
	return o;
}

/**
 * What comes before the stops of a radial-gradient():
 * [ circle | ellipse || <extent> | <size>{1,2} ]? [ at <position> ]? ,
 * As text: "r<shape><extent>,<w>,<h>,<x>,<y>" with shape c or e, extent s or
 * f for the closest or farthest and S or C for side or corner, or L with the
 * sizes; lengths are <n>% or <n>p.
 */
static bool radial_compact(css_language *c, const parserutils_vector *vector,
		int32_t *posp, int32_t e, char *out, size_t len)
{
	int32_t pos = *posp;
	char shape = 0, ext[3] = "fC";
	char sz[2][20] = { "0p", "0p" }, at[2][20] = { "50%", "50%" };
	int nsz = 0, nat = 0;
	bool in_at = false, any = false, second_x = false;

	for (; pos < e; pos++) {
		const css_token *t = parserutils_vector_peek(vector, pos);
		css_fixed v = 0;
		uint32_t unit = UNIT_PX;
		int32_t p2 = pos;
		int side;
		char *to;

		if (t->type == CSS_TOKEN_S)
			continue;
		if (tokenIsChar(t, ',') && any)
			break;
		if (!in_at && tok_ident_is(t, "circle")) {
			shape = 'c';
		} else if (!in_at && tok_ident_is(t, "ellipse")) {
			shape = 'e';
		} else if (!in_at && tok_ident_is(t, "closest-side")) {
			memcpy(ext, "sS", 2);
		} else if (!in_at && tok_ident_is(t, "closest-corner")) {
			memcpy(ext, "sC", 2);
		} else if (!in_at && tok_ident_is(t, "farthest-side")) {
			memcpy(ext, "fS", 2);
		} else if (!in_at && tok_ident_is(t, "farthest-corner")) {
			memcpy(ext, "fC", 2);
		} else if (!in_at && tok_ident_is(t, "at")) {
			in_at = true;
		} else if (in_at && (side = tok_side(t)) != 0) {
			/* (top and bottom are for y wherever they come) */
			if (side & (1 | 4)) {
				if (nat == 1 && !second_x)
					nat = 1;
				else if (nat == 0)
					second_x = true;
				strcpy(at[1], side == 1 ? "0%" : "100%");
			} else {
				strcpy(at[0], side == 8 ? "0%" : "100%");
			}
			if (++nat > 2)
				return false;
		} else if (in_at && tok_ident_is(t, "center")) {
			if (++nat > 2)
				return false;
		} else if (t->type == CSS_TOKEN_PERCENTAGE ||
				t->type == CSS_TOKEN_DIMENSION ||
				t->type == CSS_TOKEN_NUMBER) {
			if (css__parse_unit_specifier(c, vector, &p2, UNIT_PX,
					&v, &unit) != CSS_OK ||
			    (unit != UNIT_PCT && !(unit & UNIT_LENGTH)))
				return false;
			if (in_at) {
				if (nat >= 2)
					return false;
				to = at[second_x ? 0 : nat];
				nat++;
			} else {
				if (nsz >= 2 || v < 0)
					return false;
				to = sz[nsz++];
			}
			snprintf(to, 20, unit == UNIT_PCT ? "%g%%" : "%gp",
					FIXTOFLT(v) * (unit == UNIT_PCT ||
						unit == UNIT_PX ? 1 : 16));
			pos = p2 - 1;
		} else if (any) {
			return false;
		} else {
			/* the stops: all is as it is by default */
			snprintf(out, len, "refC,0p,0p,50%%,50%%");
			return true;
		}
		any = true;
	}
	if (pos >= e || (in_at && nat == 0))
		return false;
	if (nsz == 1) {
		if (shape == 'e' || strchr(sz[0], '%') != NULL)
			return false;
		shape = 'c';
		strcpy(sz[1], sz[0]);
	} else if (nsz == 2) {
		if (shape == 'c')
			return false;
		shape = 'e';
	}
	if (nsz > 0)
		memcpy(ext, "LL", 2);
	if (shape == 0)
		shape = 'e';
	snprintf(out, len, "r%c%s,%s,%s,%s,%s", shape, ext, sz[0], sz[1],
			at[0], at[1]);
	*posp = pos + 1;
	return true;
}

/**
 * What comes before the stops of a conic-gradient():
 * [ from <angle> ]? [ at <position> ]? ,
 * As text: "k<degrees>,<x>,<y>".
 */
static bool conic_compact(css_language *c, const parserutils_vector *vector,
		int32_t *posp, int32_t e, char *out, size_t len)
{
	int32_t pos = *posp;
	float from = 0;
	char at[112] = "refC,0p,0p,50%,50%";
	const char *p = at;
	const css_token *t = parserutils_vector_peek(vector, pos);
	bool any = false;
	int i;

	if (tok_ident_is(t, "from")) {
		css_fixed v = 0;
		uint32_t unit = 0;
		pos++;
		while (pos < e && ((const css_token *) parserutils_vector_peek(
				vector, pos))->type == CSS_TOKEN_S)
			pos++;
		if (css__parse_unit_specifier(c, vector, &pos, UNIT_DEG, &v,
				&unit) != CSS_OK)
			return false;
		from = FIXTOFLT(v);
		if (unit == UNIT_GRAD) from *= 0.9f;
		else if (unit == UNIT_RAD) from *= 57.29578f;
		else if (unit == UNIT_TURN) from *= 360.f;
		else if (unit != UNIT_DEG && v != 0) return false;
		any = true;
		while (pos < e && ((const css_token *) parserutils_vector_peek(
				vector, pos))->type == CSS_TOKEN_S)
			pos++;
		t = parserutils_vector_peek(vector, pos);
	}
	if (tok_ident_is(t, "at")) {
		if (!radial_compact(c, vector, &pos, e, at, sizeof(at)))
			return false;
	} else if (any) {
		if (t == NULL || !tokenIsChar(t, ','))
			return false;
		pos++;
	}
	for (i = 0; i < 3 && p != NULL; i++)
		p = strchr(p, ',') != NULL ? strchr(p, ',') + 1 : NULL;
	if (p == NULL)
		return false;
	snprintf(out, len, "k%g,%s", from, p);
	*posp = pos;
	return true;
}

/**
 * Compact text of a gradient (FUNCTION token at f, ')' at e):
 * "<flag><R when it repeats><dir>;<aarrggbb>@<pos>;..." where dir is degrees (CSS angle,
 * 0 = to top, clockwise) or c1..c4 (to top right, bottom right, bottom
 * left, top left) and pos is <n>% or <n>p (px) or ? (auto).  See also
 * radial_compact() and conic_compact().  Several gradients of a background
 * have a | between them: see pick_background_layer().
 */
static bool gradient_compact(css_language *c,
		const parserutils_vector *vector, int32_t f, int32_t e,
		char flag, lwc_string **out)
{
	const css_token *t = parserutils_vector_peek(vector, f);
	bool legacy = lwc_string_data(t->idata)[0] == '-';
	char buf[1024], dir[112];
	size_t n = 0;
	int32_t pos = f + 1;
	int stops = 0;
	bool repeats;
	const char kind = gradient_kind(t, &repeats);

#define SKIPWS() while (pos < e && ((const css_token *) \
		parserutils_vector_peek(vector, pos))->type == CSS_TOKEN_S) pos++
	snprintf(dir, sizeof(dir), "180");
	SKIPWS();
	t = parserutils_vector_peek(vector, pos);
	if (kind == 'c') {
		if (!conic_compact(c, vector, &pos, e, dir, sizeof(dir)))
			return false;
	} else if (kind == 'r') {
		if (!radial_compact(c, vector, &pos, e, dir, sizeof(dir)))
			return false;
	} else if (t != NULL && t->type == CSS_TOKEN_DIMENSION) {
		css_fixed v = 0;
		uint32_t unit = 0;
		int32_t p2 = pos;
		if (css__parse_unit_specifier(c, vector, &p2, UNIT_DEG, &v,
				&unit) == CSS_OK && (unit & UNIT_ANGLE)) {
			float a = FIXTOFLT(v);
			if (unit == UNIT_GRAD) a *= 0.9f;
			else if (unit == UNIT_RAD) a *= 57.29578f;
			else if (unit == UNIT_TURN) a *= 360.f;
			if (legacy)
				a = 90.f - a;
			snprintf(dir, sizeof(dir), "%g", a);
			pos = p2;
			SKIPWS();
			t = parserutils_vector_peek(vector, pos);
			if (t == NULL || !tokenIsChar(t, ','))
				return false;
			pos++;
		}
	} else if (tok_ident_is(t, "to") || tok_side(t)) {
		int sides = 0;
		bool to = tok_ident_is(t, "to");
		if (to)
			pos++;
		while (pos < e) {
			int sd;
			SKIPWS();
			sd = tok_side(parserutils_vector_peek(vector, pos));
			if (sd == 0)
				break;
			sides |= sd;
			pos++;
		}
		if (sides == 0)
			return false;
		if (!to)
			sides = opposite_sides(sides);	/* legacy: start side */
		side_dir(sides, dir, sizeof(dir));
		SKIPWS();
		t = parserutils_vector_peek(vector, pos);
		if (t == NULL || !tokenIsChar(t, ','))
			return false;
		pos++;
	}
	n = snprintf(buf, sizeof(buf), "%c%s%s", flag, repeats ? "R" : "",
			dir);

	while (pos < e) {
		uint16_t value = 0;
		uint32_t col = 0;
		int32_t p2;
		int np = 0;

		SKIPWS();
		if (pos >= e)
			break;
		t = parserutils_vector_peek(vector, pos);
		if (tokenIsChar(t, ',')) {
			pos++;
			continue;
		}
		if (t->type == CSS_TOKEN_PERCENTAGE ||
				t->type == CSS_TOKEN_DIMENSION ||
				t->type == CSS_TOKEN_NUMBER) {
			pos++;	/* a colour hint: ignored */
			continue;
		}
		p2 = pos;
		if (css__parse_colour_specifier(c, vector, &p2, &value,
				&col) != CSS_OK || p2 <= pos || p2 > e)
			return false;
		if (value == COLOR_TRANSPARENT)
			col = 0;
		else if (value == COLOR_CURRENT_COLOR)
			col = 0xff000000;
		pos = p2;
		while (pos < e && np < 2) {
			char ps[24];
			SKIPWS();
			t = parserutils_vector_peek(vector, pos);
			if (t == NULL || pos >= e)
				break;
			if (t->type == CSS_TOKEN_PERCENTAGE ||
					t->type == CSS_TOKEN_DIMENSION ||
					t->type == CSS_TOKEN_NUMBER) {
				css_fixed v = 0;
				uint32_t unit = 0;
				int32_t p3 = pos;
				if (t->type == CSS_TOKEN_NUMBER) {
					size_t consumed = 0;
					v = css__number_from_lwc_string(
						t->idata, false, &consumed);
					unit = UNIT_PX;
					p3 = pos + 1;
				} else if (css__parse_unit_specifier(c, vector,
						&p3, UNIT_PX, &v, &unit) !=
						CSS_OK) {
					return false;
				}
				if (kind == 'c' && (unit & UNIT_ANGLE)) {
					float a = FIXTOFLT(v);
					if (unit == UNIT_GRAD) a *= 0.9f;
					else if (unit == UNIT_RAD)
						a *= 57.29578f;
					else if (unit == UNIT_TURN) a *= 360.f;
					snprintf(ps, sizeof(ps), "%g%%",
							a / 3.6f);
				} else if (unit == UNIT_PCT)
					snprintf(ps, sizeof(ps), "%g%%",
							FIXTOFLT(v));
				else if (unit == UNIT_PX)
					snprintf(ps, sizeof(ps), "%gp",
							FIXTOFLT(v));
				else if (unit & UNIT_LENGTH)
					snprintf(ps, sizeof(ps), "%gp",
							FIXTOFLT(v) * 16);
				else
					return false;
				pos = p3;
				if (n + 40 >= sizeof(buf))
					return false;
				n += snprintf(buf + n, sizeof(buf) - n,
						";%08x@%s", col, ps);
				np++;
				stops++;
			} else {
				break;
			}
		}
		if (np == 0) {
			if (n + 40 >= sizeof(buf))
				return false;
			n += snprintf(buf + n, sizeof(buf) - n, ";%08x@?", col);
			stops++;
		}
	}
#undef SKIPWS
	if (stops < 2)
		return false;
	return lwc_intern_string(buf, n, out) == lwc_error_ok;
}

/* append -ns-gradient: the text, or none (text NULL) */
static css_error append_gradient(css_language *c, css_style *style,
		lwc_string *text)
{
	uint32_t sn;
	css_error error;

	if (text == NULL)
		return css__stylesheet_style_appendOPV(style,
				CSS_PROP_NS_GRADIENT, 0, GRID_RAW_NONE);
	error = css__stylesheet_string_add(c->sheet, lwc_string_ref(text),
			&sn);
	if (error != CSS_OK)
		return error;
	error = css__stylesheet_style_appendOPV(style, CSS_PROP_NS_GRADIENT,
			0, GRID_RAW_SET);
	if (error != CSS_OK)
		return error;
	return css__stylesheet_style_append(style, sn);
}

/* a gradient drawn as one colour: the average of its stops (each
 * weighted by its alpha), as a #rrggbbaa HASH token. Gradients are not
 * drawn here; the average gives buttons, bars and overlays about the
 * right colour instead of none. */
static bool gradient_colour_token(css_language *c,
		const parserutils_vector *vector, int32_t f, int32_t e,
		css_token *out)
{
	int32_t pos = f + 1;
	uint32_t sr = 0, sg = 0, sb = 0, sa = 0, n = 0;
	char buf[9];
	static const char hex[] = "0123456789abcdef";
	uint32_t r, g, b, a;

	while (pos < e) {
		const css_token *t = parserutils_vector_peek(vector, pos);
		uint16_t value = 0;
		uint32_t col = 0;
		int32_t p2 = pos;
		if (t->type == CSS_TOKEN_IDENT || t->type == CSS_TOKEN_HASH ||
		    (t->type == CSS_TOKEN_FUNCTION && !token_is_gradient(t))) {
			if (css__parse_colour_specifier(c, vector, &p2, &value,
					&col) == CSS_OK && p2 > pos) {
				if (value != COLOR_CURRENT_COLOR) {
					uint32_t ca = col >> 24;
					sr += ((col >> 16) & 0xff) * ca;
					sg += ((col >> 8) & 0xff) * ca;
					sb += (col & 0xff) * ca;
					sa += ca;
					n++;
				}
				pos = p2;
				continue;
			}
		}
		pos++;
	}
	if (n == 0)
		return false;
	if (sa > 0) {
		r = sr / sa; g = sg / sa; b = sb / sa;
	} else {
		r = g = b = 0;
	}
	a = sa / n;
	buf[0] = hex[r >> 4]; buf[1] = hex[r & 15];
	buf[2] = hex[g >> 4]; buf[3] = hex[g & 15];
	buf[4] = hex[b >> 4]; buf[5] = hex[b & 15];
	buf[6] = hex[a >> 4]; buf[7] = hex[a & 15];
	buf[8] = '\0';
	memset(out, 0, sizeof(*out));
	out->type = CSS_TOKEN_HASH;
	if (lwc_intern_string(buf, 8, &out->idata) != lwc_error_ok)
		return false;
	out->data.data = (uint8_t *) lwc_string_data(out->idata);
	out->data.len = 8;
	return true;
}

/* the gradients of the other layers of a background, added to the text of
 * the one in layer main, topmost first, with a | before each: 'O' for those
 * over the layer with the image or colour, 'U' for those under it.  (A
 * background-size is that of the first layer for them all.) */
static void add_gradient_layers(css_language *c,
		const parserutils_vector *vector, const int32_t *ls,
		const int32_t *le, int n, int pick, int main,
		lwc_string **grad)
{
	char buf[4096];
	size_t used = lwc_string_length(*grad);
	lwc_string *all;
	int k;

	if (used >= sizeof(buf))
		return;
	memcpy(buf, lwc_string_data(*grad), used);
	for (k = 0; k < n; k++) {
		int32_t j = ls[k];
		lwc_string *one = NULL;

		while (j < le[k] && ((const css_token *)
				parserutils_vector_peek(vector, j))->type ==
				CSS_TOKEN_S)
			j++;
		if (k == main || k == pick || j >= le[k] ||
		    !token_is_linear_gradient(
				parserutils_vector_peek(vector, j)) ||
		    !gradient_compact(c, vector, j, function_end(vector, j),
				k < pick ? 'O' : 'U', &one))
			continue;
		if (used + 1 + lwc_string_length(one) <= sizeof(buf)) {
			buf[used++] = '|';
			memcpy(buf + used, lwc_string_data(one),
					lwc_string_length(one));
			used += lwc_string_length(one);
		}
		lwc_string_unref(one);
	}
	if (used > lwc_string_length(*grad) &&
	    lwc_intern_string(buf, used, &all) == lwc_error_ok) {
		lwc_string_unref(*grad);
		*grad = all;
	}
}

/* background / background-image: only one layer is drawn here, and no
 * gradient. With several comma-separated layers keep the first with a
 * url() (the photo under a gradient overlay, say), else the last (the
 * only one that may hold the colour), plus a trailing !important; a
 * gradient becomes its average colour. NULL when nothing needs changing.
 * Tokens are copied shallowly (the original vector owns their strings);
 * strings made here go in *made (at most 8), for the caller to unref. */
static parserutils_vector *pick_background_layer(css_language *c,
		const parserutils_vector *vector, int32_t start,
		lwc_string **made, int *nmade, bool *colour_only,
		lwc_string **grad, bool image_only)
{
	int32_t i = start, ls[64], le[64], bang = -1;
	int n = 0, depth = 0, pick = -1, k, grads = 0, other = 0;
	const css_token *t;
	parserutils_vector *out = NULL;

	*nmade = 0;
	*colour_only = false;
	*grad = NULL;
	ls[0] = start;
	while ((t = parserutils_vector_peek(vector, i)) != NULL) {
		if (t->type == CSS_TOKEN_FUNCTION) {
			if (depth == 0 && token_is_gradient(t))
				grads++;
			depth++;
		} else if (t->type == CSS_TOKEN_CHAR &&
				lwc_string_length(t->idata) == 1) {
			char ch = lwc_string_data(t->idata)[0];
			if (ch == ')' && depth > 0)
				depth--;
			else if (ch == '!' && depth == 0 && bang < 0)
				bang = i;
			else if (ch == ',' && depth == 0) {
				if (n >= 62)
					return NULL;
				le[n++] = i;
				ls[n] = i + 1;
			}
		}
		i++;
	}
	if (n == 0 && grads == 0)
		return NULL;
	le[n++] = (bang >= 0) ? bang : i;

	for (k = 0; k < n && pick < 0; k++) {
		int32_t j;
		int d = 0;
		for (j = ls[k]; j < le[k]; j++) {
			t = parserutils_vector_peek(vector, j);
			if (t->type == CSS_TOKEN_FUNCTION)
				d++;
			else if (t->type == CSS_TOKEN_CHAR &&
					lwc_string_length(t->idata) == 1 &&
					lwc_string_data(t->idata)[0] == ')' &&
					d > 0)
				d--;
			else if (t->type == CSS_TOKEN_URI && d == 0) {
				pick = k;
				break;
			}
		}
	}
	if (pick < 0)
		pick = n - 1;

	/* a drawable linear gradient: in the picked layer ('A': alone, it
	 * also gives the colour; 'O': over the layer's colour), else the
	 * nearest layer above ('O', over the image) or below ('U') */
	{
		int order[64], no = 0, q;
		bool alone = true;
		int32_t gf = -1;
		order[no++] = pick;
		for (k = pick - 1; k >= 0; k--)
			order[no++] = k;
		for (k = pick + 1; k < n; k++)
			order[no++] = k;
		for (q = 0; q < no && gf < 0; q++) {
			int32_t j;
			int d = 0;
			alone = true;
			for (j = ls[order[q]]; j < le[order[q]]; j++) {
				t = parserutils_vector_peek(vector, j);
				if (d == 0 && token_is_linear_gradient(t) &&
						gf < 0) {
					gf = j;
					j = function_end(vector, j);
					continue;
				}
				if (t->type == CSS_TOKEN_FUNCTION)
					d++;
				else if (t->type == CSS_TOKEN_CHAR &&
					lwc_string_length(t->idata) == 1 &&
					lwc_string_data(t->idata)[0] == ')' &&
					d > 0)
					d--;
				if (t->type != CSS_TOKEN_S)
					alone = false;
			}
			if (gf >= 0) {
				char flag = order[q] == pick ?
					(alone ? (image_only ? 'U' : 'A') :
					 'O') :
					(order[q] < pick ? 'O' : 'U');
				if (!gradient_compact(c, vector, gf,
						function_end(vector, gf),
						flag, grad))
					*grad = NULL;
				else if (n > 1)
					add_gradient_layers(c, vector, ls, le,
						n, pick, order[q], grad);
			}
		}
	}

	/* the parsers expect no leading whitespace */
	while (ls[pick] < le[pick] &&
	       ((const css_token *) parserutils_vector_peek(vector,
			ls[pick]))->type == CSS_TOKEN_S)
		ls[pick]++;

	if (parserutils_vector_create(sizeof(css_token), 16, &out) !=
			PARSERUTILS_OK)
		return NULL;
	grads = 0;
	bool kept = false;
	for (k = ls[pick]; k < le[pick]; k++) {
		t = parserutils_vector_peek(vector, k);
		if (token_is_gradient(t) && *grad != NULL &&
				lwc_string_data(*grad)[0] == 'O' &&
				token_is_linear_gradient(t)) {
			/* drawn over the layer's colour: drop it here */
			k = function_end(vector, k);
			continue;
		}
		/* (where a dropped gradient came first, neither) */
		if (t->type == CSS_TOKEN_S && !kept)
			continue;
		kept = true;
		if (token_is_gradient(t)) {
			css_token ct;
			int32_t e = function_end(vector, k);
			if (*nmade < 8 && gradient_colour_token(c, vector, k,
					e, &ct)) {
				made[(*nmade)++] = ct.idata;
				if (parserutils_vector_append(out, &ct) !=
						PARSERUTILS_OK)
					goto fail;
				grads++;
			}
			k = e;
			continue;
		}
		if (t->type != CSS_TOKEN_S)
			other++;
		if (parserutils_vector_append(out, (void *) t) !=
				PARSERUTILS_OK)
			goto fail;
	}
	*colour_only = (grads == 1 && other == 0);
	if (bang >= 0) {
		for (k = bang; k < i; k++) {
			t = parserutils_vector_peek(vector, k);
			if (parserutils_vector_append(out, (void *) t) !=
					PARSERUTILS_OK)
				goto fail;
		}
	}
	return out;
fail:
	parserutils_vector_destroy(out);
	if (*grad != NULL) {
		lwc_string_unref(*grad);
		*grad = NULL;
	}
	return NULL;
}

/** Whether an identifier token is this word (any case) */
static bool tokenIsWord(const css_token *t, const char *word)
{
	size_t n = strlen(word);
	return t != NULL && t->type == CSS_TOKEN_IDENT &&
			lwc_string_length(t->idata) == n &&
			strncasecmp(lwc_string_data(t->idata), word, n) == 0;
}

/**
 * Newer keywords of old properties, that the generated parsers do not know.
 *
 * \param  prop     index of the property's name
 * \param  t        first token of the value
 * \param  style    style to add the declaration to
 * \param  handled  updated to true when it was one of them: t is used
 */
static css_error parseNewKeyword(int prop, const css_token *t,
		css_style *style, bool *handled)
{
	static const struct {
		const char *word;
		uint16_t kind;
	} sizes[] = {
		{ "min-content", WIDTH_MIN_CONTENT },
		{ "-webkit-min-content", WIDTH_MIN_CONTENT },
		{ "-moz-min-content", WIDTH_MIN_CONTENT },
		{ "max-content", WIDTH_MAX_CONTENT },
		{ "-webkit-max-content", WIDTH_MAX_CONTENT },
		{ "-moz-max-content", WIDTH_MAX_CONTENT },
		{ "fit-content", WIDTH_FIT_CONTENT },
		{ "-webkit-fit-content", WIDTH_FIT_CONTENT },
		{ "-moz-fit-content", WIDTH_FIT_CONTENT },
		{ "stretch", WIDTH_STRETCH },
		{ "-webkit-fill-available", WIDTH_STRETCH },
		{ "-moz-available", WIDTH_STRETCH },
	};
	static const struct {
		int prop;
		const char *word;
		opcode_t op;
		uint16_t value;
	} words[] = {
		{ DISPLAY, "flow-root", CSS_PROP_DISPLAY, DISPLAY_FLOW_ROOT },
		{ WHITE_SPACE, "break-spaces", CSS_PROP_WHITE_SPACE,
			WHITE_SPACE_PRE_WRAP },
		{ TEXT_ALIGN, "-webkit-center", CSS_PROP_TEXT_ALIGN,
			TEXT_ALIGN_LIBCSS_CENTER },
		{ TEXT_ALIGN, "-moz-center", CSS_PROP_TEXT_ALIGN,
			TEXT_ALIGN_LIBCSS_CENTER },
		{ TEXT_ALIGN, "-webkit-left", CSS_PROP_TEXT_ALIGN,
			TEXT_ALIGN_LIBCSS_LEFT },
		{ TEXT_ALIGN, "-webkit-right", CSS_PROP_TEXT_ALIGN,
			TEXT_ALIGN_LIBCSS_RIGHT },
		{ ALIGN_ITEMS, "self-start", CSS_PROP_ALIGN_ITEMS,
			ALIGN_ITEMS_FLEX_START },
		{ ALIGN_ITEMS, "self-end", CSS_PROP_ALIGN_ITEMS,
			ALIGN_ITEMS_FLEX_END },
		{ ALIGN_SELF, "self-start", CSS_PROP_ALIGN_SELF,
			ALIGN_SELF_FLEX_START },
		{ ALIGN_SELF, "self-end", CSS_PROP_ALIGN_SELF,
			ALIGN_SELF_FLEX_END },
	};
	size_t i;
	opcode_t op;
	uint16_t keyword = 0, set;
	css_error error;

	*handled = false;
	if (t == NULL || t->type != CSS_TOKEN_IDENT)
		return CSS_OK;
	for (i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
		if (prop == words[i].prop && tokenIsWord(t, words[i].word)) {
			*handled = true;
			return css__stylesheet_style_appendOPV(style,
					words[i].op, 0, words[i].value);
		}
	}

	switch (prop) {
	case WIDTH:	op = CSS_PROP_WIDTH;	set = WIDTH_SET; break;
	case MIN_WIDTH:	op = CSS_PROP_MIN_WIDTH; set = MIN_WIDTH_SET; break;
	case MAX_WIDTH:	op = CSS_PROP_MAX_WIDTH; set = MAX_WIDTH_SET; break;
	case HEIGHT:	op = CSS_PROP_HEIGHT;	set = HEIGHT_SET; break;
	case MIN_HEIGHT: op = CSS_PROP_MIN_HEIGHT; set = MIN_HEIGHT_SET; break;
	case MAX_HEIGHT: op = CSS_PROP_MAX_HEIGHT; set = MAX_HEIGHT_SET; break;
	case FLEX_BASIS: op = CSS_PROP_FLEX_BASIS; set = FLEX_BASIS_SET; break;
	default:
		return CSS_OK;
	}
	for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		if (tokenIsWord(t, sizes[i].word)) {
			keyword = sizes[i].kind;
			break;
		}
	}
	if (keyword == 0)
		return CSS_OK;
	*handled = true;

	if (keyword == WIDTH_STRETCH && prop != WIDTH) {
		/* (all of the containing block's, margins aside) */
		error = css__stylesheet_style_appendOPV(style, op, 0, set);
		if (error == CSS_OK)
			error = css__stylesheet_style_vappend(style, 2,
					INTTOFIX(100), UNIT_PCT);
		return error;
	}
	switch (prop) {
	case HEIGHT:	/* heights: the content's, as auto (or none) */
		keyword = HEIGHT_AUTO;
		break;
	case MIN_HEIGHT:
		break;	/* (matters when a height is given as well) */
	case MAX_HEIGHT:
		keyword = MAX_HEIGHT_NONE;
		break;
	case FLEX_BASIS:
		keyword = keyword == WIDTH_MIN_CONTENT ?
				FLEX_BASIS_MIN_CONTENT : FLEX_BASIS_CONTENT;
		break;
	}
	return css__stylesheet_style_appendOPV(style, op, 0, keyword);
}

/**
 * text-wrap, text-wrap-mode and white-space-collapse (CSS Text 4), of which
 * white-space is now the shorthand.  Only what white-space can say.
 *
 * \return the white-space keyword it stands for, or 0xffff
 */
static uint16_t parseWhiteSpacePart(const char *pn, size_t pl,
		const css_token *t)
{
	if ((pl == 9 && strncasecmp(pn, "text-wrap", 9) == 0) ||
	    (pl == 14 && strncasecmp(pn, "text-wrap-mode", 14) == 0)) {
		if (tokenIsWord(t, "nowrap"))
			return WHITE_SPACE_NOWRAP;
		if (tokenIsWord(t, "wrap"))
			return WHITE_SPACE_NORMAL;
	} else if (pl == 20 &&
			strncasecmp(pn, "white-space-collapse", 20) == 0) {
		if (tokenIsWord(t, "preserve") ||
		    tokenIsWord(t, "break-spaces"))
			return WHITE_SPACE_PRE_WRAP;
		if (tokenIsWord(t, "preserve-breaks"))
			return WHITE_SPACE_PRE_LINE;
		if (tokenIsWord(t, "collapse"))
			return WHITE_SPACE_NORMAL;
	}
	return 0xffff;
}

css_error parseProperty(css_language *c, const css_token *property,
		const parserutils_vector *vector, int32_t *ctx, css_rule *rule)
{
	css_error error;
	css_prop_handler handler = NULL;
	int i = 0;
	uint8_t flags = 0;
	css_style *style = NULL;
	const css_token *token;
	uint16_t ws_part = 0xffff;
	bool safe = false;

	/* mask-image: url(icon) -- the common way to draw a single-colour
	 * icon: a solid background cut to the image's shape. */
	{
		static const char *const masks[] = { "mask-image",
				"-webkit-mask-image", "mask", "-webkit-mask" };
		const char *pn = lwc_string_data(property->idata);
		size_t pl = lwc_string_length(property->idata);
		size_t m;

		for (m = 0; m < sizeof(masks) / sizeof(masks[0]); m++) {
			if (pl == strlen(masks[m]) &&
			    strncasecmp(pn, masks[m], pl) == 0)
				break;
		}
		if (m < sizeof(masks) / sizeof(masks[0]))
			return parseMaskImage(c, vector, ctx, rule, m >= 2);
	}

	{
		bool handled;
		css_error le = parseLogical(c, property, vector, ctx, rule,
				&handled);
		if (handled)
			return le;
	}

	/* all: a CSS-wide keyword for every property but direction and
	 * unicode-bidi (CSS Cascade 3.2) */
	if (lwc_string_length(property->idata) == 3 &&
	    strncasecmp(lwc_string_data(property->idata), "all", 3) == 0) {
		enum flag_value fv;

		token = parserutils_vector_iterate(vector, ctx);
		fv = token != NULL ? get_css_flag_value(c, token) :
				FLAG_VALUE__NONE;
		if (fv == FLAG_VALUE__NONE)
			return CSS_INVALID;
		error = css__stylesheet_style_create(c->sheet, &style);
		if (error != CSS_OK)
			return error;
		for (i = 0; i < CSS_N_PROPERTIES && error == CSS_OK; i++)
			if (i != CSS_PROP_DIRECTION &&
			    i != CSS_PROP_UNICODE_BIDI)
				error = css_stylesheet_style_flag_value(style,
						fv, i);
		if (error == CSS_OK)
			error = css__parse_important(c, vector, ctx, &flags);
		consumeWhitespace(vector, ctx);
		if (error == CSS_OK &&
		    parserutils_vector_iterate(vector, ctx) != NULL)
			error = CSS_INVALID;
		if (error != CSS_OK) {
			css__stylesheet_style_destroy(style);
			return error;
		}
		goto append;
	}

	/* Find property index */
	/** \todo improve on this linear search */
	for (i = FIRST_PROP; i <= LAST_PROP; i++) {
		bool match = false;

		if (lwc_string_caseless_isequal(property->idata, c->strings[i],
				&match) == lwc_error_ok && match)
			break;
	}
	if (i == LAST_PROP + 1) {
		/* the grid-gap family: old names of gap, row-gap, column-gap */
		const char *pn = lwc_string_data(property->idata);
		size_t pl = lwc_string_length(property->idata);
		if (pl == 8 && strncasecmp(pn, "grid-gap", 8) == 0)
			i = GAP;
		else if (pl == 12 && strncasecmp(pn, "grid-row-gap", 12) == 0)
			i = ROW_GAP;
		else if (pl == 15 && strncasecmp(pn, "grid-column-gap", 15) == 0)
			i = COLUMN_GAP;
		else if (pl == 9 && strncasecmp(pn, "word-wrap", 9) == 0)
			i = OVERFLOW_WRAP;	/* its old name */
		else {
			ws_part = parseWhiteSpacePart(pn, pl,
					parserutils_vector_peek(vector, *ctx));
			if (ws_part == 0xffff)
				return CSS_INVALID;
			i = WHITE_SPACE;
		}
	}

	/* Get handler */
	handler = property_handlers[i - FIRST_PROP];
	assert(handler != NULL);

	/* allocate style */
	error = css__stylesheet_style_create(c->sheet, &style);
	if (error != CSS_OK)
		return error;

	assert (style != NULL);

	/* several background layers: parse one of them */
	if (i == BACKGROUND ||
	    i == BACKGROUND_IMAGE) {
		lwc_string *made[8];
		lwc_string *grad = NULL;
		int nmade = 0, m;
		bool colour_only = false;
		parserutils_vector *layer = pick_background_layer(c, vector,
				*ctx, made, &nmade, &colour_only, &grad,
				i == BACKGROUND_IMAGE);
		if (layer != NULL) {
			int32_t lctx = 0;
			if (i == BACKGROUND_IMAGE && colour_only &&
					grad != NULL) {
				/* drawn as a gradient: no image */
				error = css__stylesheet_style_appendOPV(style,
						CSS_PROP_BACKGROUND_IMAGE, 0,
						BACKGROUND_IMAGE_NONE);
				lctx = 1;	/* past the colour token */
			} else {
				/* background-image: <gradient> is drawn as
				 * a colour */
				if (i == BACKGROUND_IMAGE && colour_only)
					handler = property_handlers[
						BACKGROUND_COLOR - FIRST_PROP];
				error = handler(c, layer, &lctx, style);
			}
			if (error == CSS_OK)
				error = append_gradient(c, style, grad);
			if (grad != NULL)
				lwc_string_unref(grad);
			if (error == CSS_OK)
				error = css__parse_important(c, layer, &lctx,
						&flags);
			if (error == CSS_OK) {
				consumeWhitespace(layer, &lctx);
				if (parserutils_vector_peek(layer, lctx) !=
						NULL)
					error = CSS_INVALID;
			}
			parserutils_vector_destroy(layer);
			for (m = 0; m < nmade; m++)
				lwc_string_unref(made[m]);
			if (error != CSS_OK) {
				css__stylesheet_style_destroy(style);
				return error;
			}
			/* the whole declaration is used */
			while (parserutils_vector_iterate(vector, ctx) != NULL)
				;
			goto append;
		}
	}

	/* alignment: "unsafe", "first" and "last" do not change what is laid
	 * out here (but for an item's last baseline, below) */
	if (i == ALIGN_ITEMS || i == ALIGN_SELF || i == ALIGN_CONTENT ||
			i == JUSTIFY_CONTENT) {
		token = parserutils_vector_peek(vector, *ctx);
		if (tokenIsWord(token, "safe") || tokenIsWord(token, "unsafe") ||
		    (i != ALIGN_ITEMS && i != ALIGN_SELF &&
		     (tokenIsWord(token, "first") ||
		      tokenIsWord(token, "last")))) {
			safe = tokenIsWord(token, "safe");
			parserutils_vector_iterate(vector, ctx);
			consumeWhitespace(vector, ctx);
		}
	}

	/* Call the handler */
	{
		bool handled = false;
		/* a CSS-wide keyword (initial, inherit, ...) applies to the
		 * gradient longhand too, as that keyword (var() relies on
		 * "background: initial" naming its longhands that way) */
		const css_token *ft = parserutils_vector_peek(vector, *ctx);
		enum flag_value fv = ft != NULL ? get_css_flag_value(c, ft) :
				FLAG_VALUE__NONE;
		if (ws_part != 0xffff) {
			error = css__stylesheet_style_appendOPV(style,
					CSS_PROP_WHITE_SPACE, 0, ws_part);
			handled = true;
		} else {
			error = parseNewKeyword(i, ft, style, &handled);
		}
		if (error == CSS_OK && !handled &&
				(i == ALIGN_ITEMS || i == ALIGN_SELF) &&
				(tokenIsWord(ft, "last") ||
				 tokenIsWord(ft, "first"))) {
			/* first baseline is baseline; last baseline is what
			 * it falls back to, the end, where the last lines
			 * of like items are in line too */
			int32_t at = *ctx + 1;
			consumeWhitespace(vector, &at);
			if (tokenIsWord(parserutils_vector_peek(vector, at),
					"baseline")) {
				bool last = tokenIsWord(ft, "last");
				error = css__stylesheet_style_appendOPV(style,
					i == ALIGN_ITEMS ?
					CSS_PROP_ALIGN_ITEMS :
					CSS_PROP_ALIGN_SELF, 0,
					last ? ALIGN_ITEMS_FLEX_END :
					ALIGN_ITEMS_BASELINE);
				*ctx = at;
				handled = true;
			}
		}
		if (handled)
			parserutils_vector_iterate(vector, ctx);
		else
			error = handler(c, vector, ctx, style);
		if (error == CSS_OK && safe && style->used == 1)
			style->bytecode[0] = buildOPV(
				getOpcode(style->bytecode[0]),
				getFlags(style->bytecode[0]),
				getValue(style->bytecode[0]) | VALUE_SAFE);
		if (error == CSS_OK &&
				(i == BACKGROUND || i == BACKGROUND_IMAGE))
			error = fv != FLAG_VALUE__NONE ?
				css_stylesheet_style_flag_value(style, fv,
					CSS_PROP_NS_GRADIENT) :
				append_gradient(c, style, NULL);
	}
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(style);
		return error;
	}

	/* Determine if this declaration is important or not */
	error = css__parse_important(c, vector, ctx, &flags);
	if (error != CSS_OK) {
		css__stylesheet_style_destroy(style);
		return error;
	}

	/* Ensure that we've exhausted all the input */
	consumeWhitespace(vector, ctx);
	token = parserutils_vector_iterate(vector, ctx);
	if (token != NULL) {
		/* Trailing junk, so discard declaration */
                css__stylesheet_style_destroy(style);
		return CSS_INVALID;
	}

append:

	/* If it's important, then mark the style appropriately */
	if (flags != 0)
		css__make_style_important(style);

	/* Append style to rule */
	error = css__stylesheet_rule_append_style(c->sheet, rule, style);
	if (error != CSS_OK) {
                css__stylesheet_style_destroy(style);
		return error;
	}

	/* Style owned or destroyed by stylesheet, so forget about it */

	return CSS_OK;
}

