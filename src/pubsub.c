#include <tools/pubsub.h>

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LT_PUBSUB_NAME_MAX 64
#define LT_PUBSUB_SUB_INVALID 0

typedef struct lt_pubsub_sub {
    int id;
    bool active;
    lt_pubsub_cb callback;
    void *user_data;
} lt_pubsub_sub_t;

typedef struct lt_pubsub_topic {
    char name[LT_PUBSUB_NAME_MAX];
    bool used;
    size_t sub_count;
    int next_id;
    lt_pubsub_sub_t *subs;
} lt_pubsub_topic_t;

struct lt_pubsub {
    size_t max_topics;
    size_t max_subs_per_topic;
    size_t topic_count;
    lt_pubsub_topic_t *topics;
    /* set while a publish is in flight so unsubscribe marks slots stale
     * instead of shrinking the active set mid-iteration. */
    bool publishing;
};

static lt_pubsub_topic_t *lt_pubsub_find_topic(lt_pubsub_t *pubsub, const char *topic)
{
    size_t i;

    for (i = 0u; i < pubsub->max_topics; i++) {
        if (pubsub->topics[i].used && strcmp(pubsub->topics[i].name, topic) == 0) {
            return &pubsub->topics[i];
        }
    }
    return NULL;
}

static lt_pubsub_topic_t *lt_pubsub_alloc_topic(lt_pubsub_t *pubsub, const char *topic)
{
    size_t i;

    for (i = 0u; i < pubsub->max_topics; i++) {
        if (!pubsub->topics[i].used) {
            lt_pubsub_topic_t *t = &pubsub->topics[i];

            snprintf(t->name, sizeof(t->name), "%s", topic);
            t->used = true;
            t->sub_count = 0u;
            t->next_id = 1;
            memset(t->subs, 0, pubsub->max_subs_per_topic * sizeof(*t->subs));
            pubsub->topic_count++;
            return t;
        }
    }
    return NULL;
}

int lt_pubsub_new(size_t max_topics, size_t max_subs_per_topic, lt_pubsub_t **out_pubsub)
{
    lt_pubsub_t *pubsub;
    size_t i;

    if (out_pubsub == NULL || max_topics == 0u || max_subs_per_topic == 0u) {
        return -EINVAL;
    }

    pubsub = (lt_pubsub_t *)calloc(1u, sizeof(*pubsub));
    if (pubsub == NULL) {
        return -ENOMEM;
    }

    pubsub->max_topics = max_topics;
    pubsub->max_subs_per_topic = max_subs_per_topic;
    pubsub->topic_count = 0u;
    pubsub->publishing = false;
    pubsub->topics = (lt_pubsub_topic_t *)calloc(max_topics, sizeof(*pubsub->topics));
    if (pubsub->topics == NULL) {
        free(pubsub);
        return -ENOMEM;
    }

    for (i = 0u; i < max_topics; i++) {
        lt_pubsub_topic_t *t = &pubsub->topics[i];

        t->subs = (lt_pubsub_sub_t *)calloc(max_subs_per_topic, sizeof(*t->subs));
        if (t->subs == NULL) {
            size_t j;

            for (j = 0u; j < i; j++) {
                free(pubsub->topics[j].subs);
            }
            free(pubsub->topics);
            free(pubsub);
            return -ENOMEM;
        }
    }

    *out_pubsub = pubsub;
    return 0;
}

void lt_pubsub_free(lt_pubsub_t *pubsub)
{
    size_t i;

    if (pubsub == NULL) {
        return;
    }

    for (i = 0u; i < pubsub->max_topics; i++) {
        free(pubsub->topics[i].subs);
    }
    free(pubsub->topics);
    free(pubsub);
}

size_t lt_pubsub_topic_count(const lt_pubsub_t *pubsub)
{
    return pubsub == NULL ? 0u : pubsub->topic_count;
}

size_t lt_pubsub_subscriber_count(const lt_pubsub_t *pubsub, const char *topic)
{
    size_t i;
    size_t j;
    size_t count;

    if (pubsub == NULL || topic == NULL) {
        return 0u;
    }

    for (i = 0u; i < pubsub->max_topics; i++) {
        const lt_pubsub_topic_t *cand = &pubsub->topics[i];

        if (cand->used && strcmp(cand->name, topic) == 0) {
            count = 0u;
            for (j = 0u; j < pubsub->max_subs_per_topic; j++) {
                if (cand->subs[j].active) {
                    count++;
                }
            }
            return count;
        }
    }
    return 0u;
}

int lt_pubsub_subscribe(lt_pubsub_t *pubsub, const char *topic,
                        lt_pubsub_cb callback, void *user_data)
{
    lt_pubsub_topic_t *t;
    size_t i;

    if (pubsub == NULL || topic == NULL || callback == NULL) {
        return -EINVAL;
    }
    if (topic[0] == '\0' || strlen(topic) >= LT_PUBSUB_NAME_MAX) {
        return -EINVAL;
    }

    t = lt_pubsub_find_topic(pubsub, topic);
    if (t == NULL) {
        t = lt_pubsub_alloc_topic(pubsub, topic);
        if (t == NULL) {
            return -ENOMEM;
        }
    }

    for (i = 0u; i < pubsub->max_subs_per_topic; i++) {
        if (!t->subs[i].active) {
            t->subs[i].id = t->next_id++;
            t->subs[i].active = true;
            t->subs[i].callback = callback;
            t->subs[i].user_data = user_data;
            t->sub_count++;
            return t->subs[i].id;
        }
    }
    return -ENOMEM;
}

int lt_pubsub_unsubscribe(lt_pubsub_t *pubsub, const char *topic, int sub_id)
{
    lt_pubsub_topic_t *t;
    size_t i;

    if (pubsub == NULL || topic == NULL || sub_id <= 0) {
        return -EINVAL;
    }

    t = lt_pubsub_find_topic(pubsub, topic);
    if (t == NULL) {
        return -ENOENT;
    }

    for (i = 0u; i < pubsub->max_subs_per_topic; i++) {
        if (t->subs[i].active && t->subs[i].id == sub_id) {
            t->subs[i].active = false;
            t->subs[i].callback = NULL;
            t->subs[i].user_data = NULL;
            if (t->sub_count > 0u) {
                t->sub_count--;
            }
            return 0;
        }
    }
    return -ENOENT;
}

int lt_pubsub_publish(lt_pubsub_t *pubsub, const char *topic,
                      const void *payload, size_t len)
{
    lt_pubsub_topic_t *t;
    size_t i;

    if (pubsub == NULL || topic == NULL || (payload == NULL && len > 0u)) {
        return -EINVAL;
    }

    t = lt_pubsub_find_topic(pubsub, topic);
    if (t == NULL) {
        return 0;
    }

    pubsub->publishing = true;
    for (i = 0u; i < pubsub->max_subs_per_topic; i++) {
        if (t->subs[i].active && t->subs[i].callback != NULL) {
            t->subs[i].callback(topic, payload, len, t->subs[i].user_data);
        }
    }
    pubsub->publishing = false;

    /* if any unsubscribes happened mid-publish, they already updated sub_count;
     * nothing else to reclaim here because slots are marked inactive in place. */
    return 0;
}

size_t lt_pubsub_gc(lt_pubsub_t *pubsub)
{
    size_t i;
    size_t removed = 0u;

    if (pubsub == NULL || pubsub->publishing) {
        return 0u;
    }

    for (i = 0u; i < pubsub->max_topics; i++) {
        lt_pubsub_topic_t *t = &pubsub->topics[i];

        if (!t->used) {
            continue;
        }
        if (t->sub_count > 0u) {
            continue;
        }
        t->used = false;
        t->name[0] = '\0';
        t->next_id = 1;
        memset(t->subs, 0, pubsub->max_subs_per_topic * sizeof(*t->subs));
        if (pubsub->topic_count > 0u) {
            pubsub->topic_count--;
        }
        removed++;
    }
    return removed;
}
