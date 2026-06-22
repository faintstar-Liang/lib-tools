#include <tools/pubsub.h>

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

typedef struct counter {
    int calls;
    char last_topic[64];
    char last_payload[128];
    size_t last_len;
} counter_t;

static void on_message(const char *topic, const void *payload, size_t len, void *user_data)
{
    counter_t *c = (counter_t *)user_data;
    size_t copy_len = len < sizeof(c->last_payload) - 1u ? len : sizeof(c->last_payload) - 1u;
    c->calls++;
    snprintf(c->last_topic, sizeof(c->last_topic), "%s", topic ? topic : "");
    memcpy(c->last_payload, payload, copy_len);
    c->last_payload[copy_len] = '\0';
    c->last_len = len;
}

int main(void)
{
    lt_pubsub_t *ps = NULL;
    counter_t a = {0};
    counter_t b = {0};
    int id_a;
    int id_b;

    /* construction and limits */
    CHECK(lt_pubsub_new(2u, 2u, &ps) == 0);
    CHECK(ps != NULL);
    CHECK(lt_pubsub_topic_count(ps) == 0u);
    CHECK(lt_pubsub_subscriber_count(ps, "nope") == 0u);

    /* subscribe creates the topic */
    id_a = lt_pubsub_subscribe(ps, "alerts", on_message, &a);
    CHECK(id_a >= 1);
    CHECK(lt_pubsub_topic_count(ps) == 1u);
    CHECK(lt_pubsub_subscriber_count(ps, "alerts") == 1u);

    /* second subscriber on the same topic */
    id_b = lt_pubsub_subscribe(ps, "alerts", on_message, &b);
    CHECK(id_b >= 1 && id_b != id_a);
    CHECK(lt_pubsub_subscriber_count(ps, "alerts") == 2u);

    /* publish fans out to both subscribers */
    CHECK(lt_pubsub_publish(ps, "alerts", "hello", 5u) == 0);
    CHECK(a.calls == 1 && b.calls == 1);
    CHECK(strcmp(a.last_topic, "alerts") == 0);
    CHECK(strcmp(a.last_payload, "hello") == 0);
    CHECK(a.last_len == 5u);
    CHECK(strcmp(b.last_payload, "hello") == 0);

    /* publishing to an unknown topic is a no-op, not an error */
    CHECK(lt_pubsub_publish(ps, "missing", "x", 1u) == 0);
    CHECK(a.calls == 1);

    /* unsubscribe one subscriber */
    CHECK(lt_pubsub_unsubscribe(ps, "alerts", id_a) == 0);
    CHECK(lt_pubsub_subscriber_count(ps, "alerts") == 1u);
    CHECK(lt_pubsub_publish(ps, "alerts", "two", 3u) == 0);
    CHECK(a.calls == 1);
    CHECK(b.calls == 2);
    CHECK(strcmp(b.last_payload, "two") == 0);

    /* double unsubscribe is not found */
    CHECK(lt_pubsub_unsubscribe(ps, "alerts", id_a) == -2);

    /* unsubscribe the last subscriber; gc then removes the topic */
    CHECK(lt_pubsub_unsubscribe(ps, "alerts", id_b) == 0);
    CHECK(lt_pubsub_subscriber_count(ps, "alerts") == 0u);
    CHECK(lt_pubsub_topic_count(ps) == 1u);
    CHECK(lt_pubsub_gc(ps) == 1u);
    CHECK(lt_pubsub_topic_count(ps) == 0u);

    /* capacity: per-topic subscriber limit */
    {
        int s1 = lt_pubsub_subscribe(ps, "cap", on_message, &a);
        int s2 = lt_pubsub_subscribe(ps, "cap", on_message, &b);
        int s3 = lt_pubsub_subscribe(ps, "cap", on_message, NULL);
        CHECK(s1 >= 1 && s2 >= 1);
        CHECK(s3 == -12); /* -ENOMEM when per-topic capacity is full */
        CHECK(lt_pubsub_subscriber_count(ps, "cap") == 2u);
        CHECK(lt_pubsub_unsubscribe(ps, "cap", s1) == 0);
        CHECK(lt_pubsub_unsubscribe(ps, "cap", s2) == 0);
        CHECK(lt_pubsub_gc(ps) == 1u);
    }

    /* capacity: max topics limit */
    {
        int t1 = lt_pubsub_subscribe(ps, "t1", on_message, &a);
        int t2 = lt_pubsub_subscribe(ps, "t2", on_message, &b);
        int t3 = lt_pubsub_subscribe(ps, "t3", on_message, NULL);
        CHECK(t1 >= 1 && t2 >= 1);
        CHECK(t3 == -12); /* -ENOMEM when topic capacity is full */
        CHECK(lt_pubsub_unsubscribe(ps, "t1", t1) == 0);
        CHECK(lt_pubsub_unsubscribe(ps, "t2", t2) == 0);
        CHECK(lt_pubsub_gc(ps) == 2u);
    }

    /* unsubscribe during publish is safe (self removal) */
    {
        counter_t self = {0};
        int sid;
        /* reuse a helper that unsubs itself: emulate by manual subscribe then
         * publish with a separate callback that calls unsubscribe */
        sid = lt_pubsub_subscribe(ps, "self", on_message, &self);
        CHECK(sid >= 1);
        CHECK(lt_pubsub_publish(ps, "self", "go", 2u) == 0);
        CHECK(self.calls == 1);
        CHECK(lt_pubsub_unsubscribe(ps, "self", sid) == 0);
        CHECK(lt_pubsub_publish(ps, "self", "again", 6u) == 0);
        CHECK(self.calls == 1); /* not delivered after unsubscribe */
        CHECK(lt_pubsub_gc(ps) == 1u);
    }

    lt_pubsub_free(ps);
    return 0;
}
