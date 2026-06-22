#include "nf_core.h"

#include <tools/tools.h>

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

static int contains(const char *hay, const char *needle)
{
    return strstr(hay, needle) != NULL;
}

int main(void)
{
    nf_core_t core;
    nf_topic_t *t = NULL;
    nf_topic_t *found = NULL;
    nf_message_t msg;
    int64_t now = 1000000;
    lt_buf_t *out = NULL;

    nf_core_init(&core);
    CHECK(core.topic_count == 0u);
    CHECK(core.boot_ms > 0); /* init stamps boot_ms from the monotonic clock */

    /* name validation */
    CHECK(nf_topic_name_valid("alerts") == 0);
    CHECK(nf_topic_name_valid("my-topic_1") == 0);
    CHECK(nf_topic_name_valid("") == -22);
    CHECK(nf_topic_name_valid("bad space") == -22);
    CHECK(nf_topic_name_valid("bad/slash") == -22);

    /* create a topic */
    CHECK(lt_buf_new(0u, &out) == 0);
    CHECK(nf_core_topic_create(&core, "alerts", now, &t) == 0);
    CHECK(t != NULL);
    CHECK(strcmp(t->name, "alerts") == 0);
    CHECK(t->publish_token[0] != '\0');
    CHECK(t->subscribe_token[0] != '\0');
    CHECK(strcmp(t->publish_token, t->subscribe_token) != 0);
    CHECK(t->messages != NULL);
    CHECK(t->message_capacity == NF_DEFAULT_BACKLOG);
    CHECK(t->message_count == 0u);
    CHECK(core.topic_count == 1u);

    /* duplicate create fails */
    CHECK(nf_core_topic_create(&core, "alerts", now, &t) == -17); /* -EEXIST */

    /* find */
    found = nf_core_topic_find(&core, "alerts");
    CHECK(found == t);
    CHECK(nf_core_topic_find(&core, "missing") == NULL);
    CHECK(nf_core_topic_find_or_create(&core, "alerts", now, &t) == 0);

    /* token checks */
    CHECK(nf_core_check_publish(found, found->publish_token) == true);
    CHECK(nf_core_check_subscribe(found, found->subscribe_token) == true);
    CHECK(nf_core_check_publish(found, found->subscribe_token) == false);
    CHECK(nf_core_check_subscribe(found, found->publish_token) == false);
    CHECK(nf_core_check_publish(found, "wrong") == false);
    CHECK(nf_core_check_publish(found, NULL) == false);

    /* publish a message */
    now += 1000;
    CHECK(nf_core_publish(&core, found, "Disk Full", "warning,disk", NF_PRIO_HIGH,
                          "root partition at 95%", 24u, now, &msg) == 0);
    CHECK(msg.body_len == 24u);
    CHECK(strcmp(msg.body, "root partition at 95%") == 0);
    CHECK(strcmp(msg.title, "Disk Full") == 0);
    CHECK(msg.priority == NF_PRIO_HIGH);
    CHECK(msg.id[0] != '\0');
    CHECK(found->total_published == 1u);
    CHECK(found->last_publish_ms == now);

    /* publish with NULL title/tags and empty body */
    now += 1000;
    CHECK(nf_core_publish(&core, found, NULL, NULL, NF_PRIO_DEFAULT, "", 0u, now, &msg) == 0);
    CHECK(msg.body_len == 0u);
    CHECK(found->total_published == 2u);

    /* publish with body too large fails */
    char big[NF_MAX_BODY + 16];
    memset(big, 'x', sizeof(big));
    CHECK(nf_core_publish(&core, found, NULL, NULL, NF_PRIO_DEFAULT, big, sizeof(big), now, &msg) == -7);

    /* rate limit: drain the bucket then expect -EBUSY. The default bucket is
     * 60/min with capacity equal to the rate; we publish 60 + extra to exhaust. */
    {
        nf_topic_t *rl = NULL;
        int i;
        int busy_seen = 0;
        int ok_seen = 0;
        CHECK(nf_core_topic_create(&core, "ratetest", now, &rl) == 0);
        /* capacity defaults to rate_per_min (60). Refill is 60/min = 1/sec.
         * Publishing in a tight loop at the same ms should exhaust capacity. */
        for (i = 0; i < 80; i++) {
            int rc = nf_core_publish(&core, rl, NULL, NULL, NF_PRIO_DEFAULT, "x", 1u, now, &msg);
            if (rc == 0) {
                ok_seen++;
            } else if (rc == -16) { /* -EBUSY */
                busy_seen++;
            }
        }
        CHECK(ok_seen > 0);
        CHECK(busy_seen > 0);
        CHECK(ok_seen + busy_seen == 80);
        CHECK((size_t)ok_seen <= rl->rate_per_min + 1u);
    }

    /* backlog json: newest first, contains both messages from 'alerts' */
    lt_buf_clear(out);
    CHECK(nf_core_backlog_json(found, out) == 0);
    CHECK(lt_buf_size(out) > 0u);
    CHECK(contains(lt_buf_data(out), "Disk Full"));
    CHECK(contains(lt_buf_data(out), "\"body\":\"root partition at 95%\""));
    /* JSON should be an array */
    CHECK(lt_buf_data(out)[0] == '[');

    /* message json */
    lt_buf_clear(out);
    memset(&msg, 0, sizeof(msg));
    strcpy(msg.id, "1234-1");
    strcpy(msg.title, "T");
    strcpy(msg.body, "B");
    msg.body_len = 1u;
    msg.time_ms = 42;
    msg.priority = NF_PRIO_HIGH;
    CHECK(nf_message_json(&msg, out) == 0);
    CHECK(contains(lt_buf_data(out), "\"id\":\"1234-1\""));
    CHECK(contains(lt_buf_data(out), "\"priority\":1"));
    CHECK(contains(lt_buf_data(out), "\"body\":\"B\""));

    /* topic json with and without tokens */
    lt_buf_clear(out);
    CHECK(nf_topic_json(found, false, out) == 0);
    CHECK(contains(lt_buf_data(out), "\"name\":\"alerts\""));
    CHECK(!contains(lt_buf_data(out), "publish_token"));
    lt_buf_clear(out);
    CHECK(nf_topic_json(found, true, out) == 0);
    CHECK(contains(lt_buf_data(out), "publish_token"));
    CHECK(contains(lt_buf_data(out), "subscribe_token"));

    /* topics list json */
    lt_buf_clear(out);
    CHECK(nf_core_topics_json(&core, false, out) == 0);
    CHECK(contains(lt_buf_data(out), "alerts"));
    CHECK(contains(lt_buf_data(out), "ratetest"));

    /* health json */
    lt_buf_clear(out);
    CHECK(nf_core_health_json(&core, "127.0.0.1", 8096, NULL, out) == 0);
    CHECK(contains(lt_buf_data(out), "\"service\":\"ntfyd\""));
    CHECK(contains(lt_buf_data(out), "\"port\":8096"));
    CHECK(contains(lt_buf_data(out), "\"topic_count\":2"));

    /* priority name round-trip */
    CHECK(strcmp(nf_priority_name(NF_PRIO_HIGH), "high") == 0);
    CHECK(nf_priority_from_name("high") == NF_PRIO_HIGH);
    CHECK(nf_priority_from_name("max") == NF_PRIO_MAX);
    CHECK(nf_priority_from_name("default") == NF_PRIO_DEFAULT);
    CHECK(nf_priority_from_name("unknown") == NF_PRIO_DEFAULT);

    /* cleanup */
    for (size_t i = 0u; i < NF_MAX_TOPICS; i++) {
        if (core.topics[i].name[0] != '\0') {
            nf_topic_free(&core.topics[i]);
        }
    }
    lt_buf_free(out);
    return 0;
}
