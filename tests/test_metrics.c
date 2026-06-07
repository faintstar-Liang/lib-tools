#include <tools/metrics.h>

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main(void)
{
    lt_buf_t *buf = NULL;
    char label[64];

    CHECK(lt_buf_new(256u, &buf) == 0);
    CHECK(lt_metrics_escape_label_value("a\\b\"c\nd", label, sizeof(label)) == 0);
    CHECK(strcmp(label, "a\\\\b\\\"c\\nd") == 0);
    CHECK(lt_metrics_escape_label_value("too long", label, 4u) == -ENOSPC);

    CHECK(lt_metrics_append_help(buf, "sysdash_cpu_usage_pct", "CPU usage percent.") == 0);
    CHECK(lt_metrics_append_type(buf, "sysdash_cpu_usage_pct", "gauge") == 0);
    CHECK(lt_metrics_append_sample(buf, "sysdash_cpu_usage_pct", "mode=\"total\"", 12.5) == 0);
    CHECK(lt_metrics_append_counter(buf, "sysdash_processes_total", NULL, 42u) == 0);
    CHECK(strstr(lt_buf_data(buf), "# HELP sysdash_cpu_usage_pct CPU usage percent.\n") != NULL);
    CHECK(strstr(lt_buf_data(buf), "sysdash_cpu_usage_pct{mode=\"total\"} 12.5\n") != NULL);
    CHECK(strstr(lt_buf_data(buf), "sysdash_processes_total 42\n") != NULL);
    CHECK(lt_metrics_append_sample(buf, "bad", NULL, NAN) == -EINVAL);

    lt_buf_free(buf);
    return 0;
}
