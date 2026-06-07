#include <tools/filter.h>

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void)
{
    lt_filter_t *filter = NULL;
    lt_filter_result_t result;
    lt_filter_stats_t stats;

    CHECK(lt_filter_new(16u, &filter) == 0);
    CHECK(lt_filter_add_rule(filter, "0.0.0.0 ads.example.com", "hosts") == 0);
    CHECK(lt_filter_add_rule(filter, "||tracker.example^", "ag") == 0);
    CHECK(lt_filter_add_rule(filter, "@@||good.tracker.example^", "allow") == 0);
    CHECK(lt_filter_add_rule(filter, "*.wild.example", "wild") == 0);
    CHECK(lt_filter_add_rule(filter, "/banner/*.js", "unsupported") == 0);
    CHECK(lt_filter_match(filter, "ads.example.com", &result) == LT_FILTER_BLOCK);
    CHECK(strcmp(result.source, "hosts") == 0);
    CHECK(lt_filter_match(filter, "a.tracker.example", &result) == LT_FILTER_BLOCK);
    CHECK(lt_filter_match(filter, "good.tracker.example", &result) == LT_FILTER_ALLOW);
    CHECK(lt_filter_match(filter, "x.wild.example", &result) == LT_FILTER_BLOCK);
    CHECK(lt_filter_match(filter, "wild.example", &result) == LT_FILTER_NONE);
    lt_filter_stats(filter, &stats);
    CHECK(stats.rules == 4u);
    CHECK(stats.blocked_rules == 3u);
    CHECK(stats.allow_rules == 1u);
    CHECK(stats.unsupported == 1u);
    lt_filter_free(filter);
    return 0;
}
