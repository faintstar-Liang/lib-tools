#ifndef LT_FILTER_H
#define LT_FILTER_H

#include <stddef.h>
#include <stdint.h>

#include <tools/domain.h>
#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum lt_filter_action {
    LT_FILTER_NONE = 0,
    LT_FILTER_BLOCK = 1,
    LT_FILTER_ALLOW = 2
} lt_filter_action_t;

typedef enum lt_filter_match {
    LT_FILTER_MATCH_EXACT = 0,
    LT_FILTER_MATCH_SUFFIX = 1,
    LT_FILTER_MATCH_SUBDOMAIN = 2
} lt_filter_match_t;

typedef struct lt_filter_stats {
    size_t rules;
    size_t blocked_rules;
    size_t allow_rules;
    size_t unsupported;
    size_t duplicates;
} lt_filter_stats_t;

typedef struct lt_filter_result {
    lt_filter_action_t action;
    char domain[LT_DOMAIN_NAME_LEN];
    char rule[LT_DOMAIN_NAME_LEN + 8];
    char source[128];
} lt_filter_result_t;

typedef struct lt_filter lt_filter_t;

LT_API int lt_filter_new(size_t max_rules, lt_filter_t **out_filter);
LT_API void lt_filter_free(lt_filter_t *filter);
LT_API void lt_filter_clear(lt_filter_t *filter);
LT_API int lt_filter_add_rule(lt_filter_t *filter, const char *line, const char *source);
LT_API int lt_filter_add_buffer(lt_filter_t *filter, const char *text, const char *source);
LT_API lt_filter_action_t lt_filter_match(const lt_filter_t *filter, const char *domain,
                                          lt_filter_result_t *out_result);
LT_API void lt_filter_stats(const lt_filter_t *filter, lt_filter_stats_t *out_stats);

#ifdef __cplusplus
}
#endif

#endif
