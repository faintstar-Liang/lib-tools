#include <tools/filter.h>

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct lt_filter_rule {
    lt_filter_action_t action;
    lt_filter_match_t match;
    char domain[LT_DOMAIN_NAME_LEN];
    char text[LT_DOMAIN_NAME_LEN + 8];
    char source[128];
} lt_filter_rule_t;

struct lt_filter {
    lt_filter_rule_t *rules;
    size_t count;
    size_t max_rules;
    size_t unsupported;
    size_t duplicates;
};

static void lt_filter_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst != NULL && dst_size > 0u) {
        (void)snprintf(dst, dst_size, "%s", src == NULL ? "" : src);
    }
}

static char *lt_filter_trim(char *line)
{
    char *end;

    while (*line == ' ' || *line == '\t' || *line == '\r' || *line == '\n') {
        line++;
    }
    end = line + strlen(line);
    while (end > line && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) {
        *--end = '\0';
    }
    return line;
}

static int lt_filter_parse_line(const char *line, lt_filter_action_t *out_action,
                                lt_filter_match_t *out_match, char *out_domain,
                                size_t out_domain_size, char *out_text, size_t out_text_size)
{
    char tmp[1024];
    char *p;
    bool allow = false;
    lt_filter_match_t match = LT_FILTER_MATCH_EXACT;

    if (line == NULL || out_action == NULL || out_match == NULL ||
        out_domain == NULL || out_text == NULL) {
        return -EINVAL;
    }
    if (strlen(line) >= sizeof(tmp)) {
        return -ENOSPC;
    }
    strcpy(tmp, line);
    p = lt_filter_trim(tmp);
    if (*p == '\0' || *p == '#' || *p == '!' || *p == ';') {
        return -ENOENT;
    }
    if (strncmp(p, "@@||", 4u) == 0) {
        allow = true;
        p += 4;
        match = LT_FILTER_MATCH_SUFFIX;
    } else if (strncmp(p, "||", 2u) == 0) {
        p += 2;
        match = LT_FILTER_MATCH_SUFFIX;
    } else if (strncmp(p, "@@|", 3u) == 0 || strchr(p, '/') != NULL || strchr(p, '$') != NULL) {
        return -ENOTSUP;
    } else if (strncmp(p, "0.0.0.0 ", 8u) == 0 || strncmp(p, "127.0.0.1 ", 10u) == 0 ||
               strncmp(p, ":: ", 3u) == 0) {
        char *space = strchr(p, ' ');
        p = lt_filter_trim(space == NULL ? p : space + 1);
    } else if (strncmp(p, "*. ", 3u) == 0) {
        p += 2;
        match = LT_FILTER_MATCH_SUBDOMAIN;
    } else if (strncmp(p, "*.", 2u) == 0) {
        p += 2;
        match = LT_FILTER_MATCH_SUBDOMAIN;
    } else if (*p == '.') {
        p++;
        match = LT_FILTER_MATCH_SUFFIX;
    }
    {
        char *end = p;
        while (*end != '\0' && *end != '^' && *end != '|' && *end != ' ' && *end != '\t') {
            end++;
        }
        *end = '\0';
    }
    if (lt_domain_normalize(p, out_domain, out_domain_size) != 0) {
        return -ENOTSUP;
    }
    *out_action = allow ? LT_FILTER_ALLOW : LT_FILTER_BLOCK;
    *out_match = match;
    if (match == LT_FILTER_MATCH_EXACT) {
        lt_filter_copy(out_text, out_text_size, out_domain);
    } else if (match == LT_FILTER_MATCH_SUBDOMAIN) {
        (void)snprintf(out_text, out_text_size, "*.%s", out_domain);
    } else {
        (void)snprintf(out_text, out_text_size, "%s%s", allow ? "@@||" : "||", out_domain);
    }
    return 0;
}

int lt_filter_new(size_t max_rules, lt_filter_t **out_filter)
{
    lt_filter_t *filter;

    if (out_filter == NULL || max_rules == 0u) {
        return -EINVAL;
    }
    filter = (lt_filter_t *)calloc(1u, sizeof(*filter));
    if (filter == NULL) {
        return -ENOMEM;
    }
    filter->rules = (lt_filter_rule_t *)calloc(max_rules, sizeof(filter->rules[0]));
    if (filter->rules == NULL) {
        free(filter);
        return -ENOMEM;
    }
    filter->max_rules = max_rules;
    *out_filter = filter;
    return 0;
}

void lt_filter_free(lt_filter_t *filter)
{
    if (filter != NULL) {
        free(filter->rules);
        free(filter);
    }
}

void lt_filter_clear(lt_filter_t *filter)
{
    if (filter != NULL) {
        filter->count = 0u;
        filter->unsupported = 0u;
        filter->duplicates = 0u;
    }
}

int lt_filter_add_rule(lt_filter_t *filter, const char *line, const char *source)
{
    lt_filter_rule_t parsed;
    size_t i;
    int rc;

    if (filter == NULL || line == NULL) {
        return -EINVAL;
    }
    memset(&parsed, 0, sizeof(parsed));
    rc = lt_filter_parse_line(line, &parsed.action, &parsed.match, parsed.domain, sizeof(parsed.domain),
                              parsed.text, sizeof(parsed.text));
    if (rc == -ENOENT) {
        return 0;
    }
    if (rc != 0) {
        filter->unsupported++;
        return 0;
    }
    for (i = 0u; i < filter->count; i++) {
        if (filter->rules[i].action == parsed.action &&
            filter->rules[i].match == parsed.match &&
            strcmp(filter->rules[i].domain, parsed.domain) == 0) {
            filter->duplicates++;
            return 0;
        }
    }
    if (filter->count >= filter->max_rules) {
        return -ENOSPC;
    }
    lt_filter_copy(parsed.source, sizeof(parsed.source), source == NULL ? "manual" : source);
    filter->rules[filter->count++] = parsed;
    return 0;
}

int lt_filter_add_buffer(lt_filter_t *filter, const char *text, const char *source)
{
    const char *start;

    if (filter == NULL || text == NULL) {
        return -EINVAL;
    }
    start = text;
    while (*start != '\0') {
        char line[1024];
        const char *end = strchr(start, '\n');
        size_t len = end == NULL ? strlen(start) : (size_t)(end - start);
        int rc;

        if (len >= sizeof(line)) {
            filter->unsupported++;
        } else {
            memcpy(line, start, len);
            line[len] = '\0';
            rc = lt_filter_add_rule(filter, line, source);
            if (rc != 0) {
                return rc;
            }
        }
        if (end == NULL) {
            break;
        }
        start = end + 1;
    }
    return 0;
}

lt_filter_action_t lt_filter_match(const lt_filter_t *filter, const char *domain,
                                   lt_filter_result_t *out_result)
{
    char normalized[LT_DOMAIN_NAME_LEN];
    lt_filter_action_t action = LT_FILTER_NONE;
    const lt_filter_rule_t *matched = NULL;
    size_t i;

    if (out_result != NULL) {
        memset(out_result, 0, sizeof(*out_result));
    }
    if (filter == NULL || lt_domain_normalize(domain, normalized, sizeof(normalized)) != 0) {
        return LT_FILTER_NONE;
    }
    for (i = 0u; i < filter->count; i++) {
        const lt_filter_rule_t *rule = &filter->rules[i];
        bool ok;
        if (rule->match == LT_FILTER_MATCH_EXACT) {
            ok = strcmp(normalized, rule->domain) == 0;
        } else if (rule->match == LT_FILTER_MATCH_SUBDOMAIN) {
            ok = lt_domain_is_subdomain(normalized, rule->domain);
        } else {
            ok = lt_domain_is_suffix(normalized, rule->domain);
        }
        if (!ok) {
            continue;
        }
        matched = rule;
        action = rule->action;
        if (action == LT_FILTER_ALLOW) {
            break;
        }
    }
    if (out_result != NULL && matched != NULL) {
        out_result->action = action;
        lt_filter_copy(out_result->domain, sizeof(out_result->domain), matched->domain);
        lt_filter_copy(out_result->rule, sizeof(out_result->rule), matched->text);
        lt_filter_copy(out_result->source, sizeof(out_result->source), matched->source);
    }
    return action;
}

void lt_filter_stats(const lt_filter_t *filter, lt_filter_stats_t *out_stats)
{
    size_t i;

    if (out_stats == NULL) {
        return;
    }
    memset(out_stats, 0, sizeof(*out_stats));
    if (filter == NULL) {
        return;
    }
    out_stats->rules = filter->count;
    out_stats->unsupported = filter->unsupported;
    out_stats->duplicates = filter->duplicates;
    for (i = 0u; i < filter->count; i++) {
        if (filter->rules[i].action == LT_FILTER_ALLOW) {
            out_stats->allow_rules++;
        } else if (filter->rules[i].action == LT_FILTER_BLOCK) {
            out_stats->blocked_rules++;
        }
    }
}
