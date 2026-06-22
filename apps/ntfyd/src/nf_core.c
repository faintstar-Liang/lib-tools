#include "nf_core.h"

#include <tools/tools.h>

#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void nf_strncpy(char *dst, const char *src, size_t dst_size)
{
    if (dst == NULL || dst_size == 0u) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    (void)snprintf(dst, dst_size, "%s", src);
}

static void nf_copy_limited(char *dst, size_t dst_size, const char *src)
{
    nf_strncpy(dst, src, dst_size);
}

int nf_topic_name_valid(const char *name)
{
    size_t i;
    size_t len;

    if (name == NULL || name[0] == '\0') {
        return -EINVAL;
    }
    len = strlen(name);
    if (len >= NF_TOPIC_NAME_LEN) {
        return -EINVAL;
    }
    for (i = 0u; i < len; i++) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_')) {
            return -EINVAL;
        }
    }
    return 0;
}

void nf_core_init(nf_core_t *core)
{
    if (core == NULL) {
        return;
    }
    memset(core, 0, sizeof(*core));
    core->boot_ms = nf_now_ms();
}

void nf_topic_free(nf_topic_t *topic)
{
    if (topic == NULL) {
        return;
    }
    if (topic->messages != NULL) {
        free(topic->messages);
        topic->messages = NULL;
    }
    topic->message_capacity = 0u;
    topic->message_count = 0u;
    topic->message_head = 0u;
    topic->name[0] = '\0';
}

int nf_core_topic_create(nf_core_t *core, const char *name, int64_t now_ms,
                         nf_topic_t **out_topic)
{
    size_t i;
    nf_topic_t *slot = NULL;

    if (core == NULL || out_topic == NULL) {
        return -EINVAL;
    }
    if (nf_topic_name_valid(name) != 0) {
        return -EINVAL;
    }
    for (i = 0u; i < NF_MAX_TOPICS; i++) {
        if (core->topics[i].name[0] != '\0' &&
            strcmp(core->topics[i].name, name) == 0) {
            return -EEXIST;
        }
    }
    for (i = 0u; i < NF_MAX_TOPICS; i++) {
        if (core->topics[i].name[0] == '\0') {
            slot = &core->topics[i];
            break;
        }
    }
    if (slot == NULL) {
        return -ENOMEM;
    }

    memset(slot, 0, sizeof(*slot));
    nf_strncpy(slot->name, name, sizeof(slot->name));
    nf_make_token(slot->publish_token);
    nf_make_token(slot->subscribe_token);
    slot->message_capacity = NF_DEFAULT_BACKLOG;
    slot->rate_per_min = NF_DEFAULT_RATE_PER_MIN;
    slot->messages = (nf_message_t *)calloc(slot->message_capacity, sizeof(*slot->messages));
    if (slot->messages == NULL) {
        slot->name[0] = '\0';
        return -ENOMEM;
    }
    lt_rate_init(&slot->publish_rate, slot->rate_per_min, slot->rate_per_min / 60.0, now_ms);
    slot->created_ms = now_ms;
    slot->last_publish_ms = 0;
    slot->total_published = 0u;

    core->topic_count++;
    *out_topic = slot;
    return 0;
}

nf_topic_t *nf_core_topic_find(nf_core_t *core, const char *name)
{
    size_t i;

    if (core == NULL || name == NULL) {
        return NULL;
    }
    for (i = 0u; i < NF_MAX_TOPICS; i++) {
        if (core->topics[i].name[0] != '\0' &&
            strcmp(core->topics[i].name, name) == 0) {
            return &core->topics[i];
        }
    }
    return NULL;
}

int nf_core_topic_find_or_create(nf_core_t *core, const char *name, int64_t now_ms,
                                 nf_topic_t **out_topic)
{
    nf_topic_t *t;

    if (core == NULL || out_topic == NULL) {
        return -EINVAL;
    }
    t = nf_core_topic_find(core, name);
    if (t != NULL) {
        *out_topic = t;
        return 0;
    }
    return nf_core_topic_create(core, name, now_ms, out_topic);
}

bool nf_core_check_publish(const nf_topic_t *topic, const char *token)
{
    if (topic == NULL || token == NULL || token[0] == '\0') {
        return false;
    }
    return strcmp(topic->publish_token, token) == 0;
}

bool nf_core_check_subscribe(const nf_topic_t *topic, const char *token)
{
    if (topic == NULL || token == NULL || token[0] == '\0') {
        return false;
    }
    return strcmp(topic->subscribe_token, token) == 0;
}

static void nf_build_message_id(nf_core_t *core, int64_t now_ms, char out[NF_MSG_ID_LEN])
{
    core->global_seq++;
    (void)snprintf(out, NF_MSG_ID_LEN, "%lld-%llu",
                   (long long)now_ms, (unsigned long long)core->global_seq);
}

int nf_core_publish(nf_core_t *core, nf_topic_t *topic, const char *title,
                    const char *tags, nf_priority_t priority, const char *body,
                    size_t body_len, int64_t now_ms, nf_message_t *out_msg)
{
    nf_message_t msg;

    if (core == NULL || topic == NULL || out_msg == NULL) {
        return -EINVAL;
    }
    if (body == NULL && body_len > 0u) {
        return -EINVAL;
    }
    if (body_len > NF_MAX_BODY) {
        return -E2BIG;
    }

    /* rate limit: refuse when the bucket is empty. We allow at least the
     * configured capacity per minute, which covers bursty alert storms.
     * lt_rate_allow returns 0 on success or -EAGAIN when the bucket is dry. */
    {
        int rate_rc = lt_rate_allow(&topic->publish_rate, 1.0, now_ms);
        if (rate_rc != 0) {
            return -EBUSY;
        }
    }

    memset(&msg, 0, sizeof(msg));
    nf_build_message_id(core, now_ms, msg.id);
    msg.time_ms = now_ms;
    msg.priority = priority;
    nf_copy_limited(msg.title, sizeof(msg.title), title);
    nf_copy_limited(msg.tags, sizeof(msg.tags), tags);
    if (body_len > 0u) {
        memcpy(msg.body, body, body_len);
    }
    msg.body_len = body_len;

    /* store in the message ring (newest at head-1). When full, the oldest
     * entry is overwritten. */
    topic->messages[topic->message_head] = msg;
    topic->message_head = (topic->message_head + 1u) % topic->message_capacity;
    if (topic->message_count < topic->message_capacity) {
        topic->message_count++;
    }

    topic->last_publish_ms = now_ms;
    topic->total_published++;
    *out_msg = msg;
    return 0;
}

static int nf_append_json_string_field(lt_buf_t *buf, const char *key,
                                       const char *value, bool comma)
{
    int rc;

    if (comma) {
        rc = lt_buf_append_cstr(buf, ",");
        if (rc != 0) {
            return rc;
        }
    }
    rc = lt_buf_append_cstr(buf, "\"");
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(buf, key);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(buf, "\":");
    if (rc != 0) {
        return rc;
    }
    return lt_json_append_string(buf, value);
}

int nf_message_json(const nf_message_t *msg, lt_buf_t *out)
{
    int rc;

    if (msg == NULL || out == NULL) {
        return -EINVAL;
    }

    rc = lt_buf_append_cstr(out, "{");
    if (rc != 0) {
        return rc;
    }
    rc = nf_append_json_string_field(out, "id", msg->id, false);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_appendf(out, ",\"time\":%lld", (long long)msg->time_ms);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_appendf(out, ",\"priority\":%d", (int)msg->priority);
    if (rc != 0) {
        return rc;
    }
    rc = nf_append_json_string_field(out, "title", msg->title, true);
    if (rc != 0) {
        return rc;
    }
    rc = nf_append_json_string_field(out, "tags", msg->tags, true);
    if (rc != 0) {
        return rc;
    }
    /* body is binary-safe: emit as a JSON string with escaped content. Since
     * nf_message_t.body is NUL-terminated but may contain raw bytes when the
     * caller did not terminate, we route through lt_json_append_escaped. */
    rc = lt_buf_append_cstr(out, ",\"body\":\"");
    if (rc != 0) {
        return rc;
    }
    rc = lt_json_append_escaped(out, msg->body_len > 0u ? msg->body : "");
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_append_cstr(out, "\"}");
    return rc;
}

/* The backlog cache stores JSON strings keyed by message id. nf_core_backlog_json
 * walks the cache entries and assembles them into an array. Since lt_cache does
 * not expose iteration, we reconstruct the array from a known bounded scan:
 * we keep a parallel ring of recent ids in the topic. To stay within the
 * existing cache API without adding iteration, we store a lightweight ring of
 * the last N message ids next to the cache.
 *
 * For the initial implementation we keep a simple approach: re-serialize from
 * the in-memory message objects kept alongside the cache. */

int nf_core_backlog_json(const nf_topic_t *topic, lt_buf_t *out)
{
    size_t i;
    bool first = true;
    int rc;

    if (topic == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "[");
    if (rc != 0) {
        return rc;
    }
    /* The ring writes forward (head is the next slot). The newest message is
     * at (head - 1 + capacity) % capacity. Walk backwards to emit newest first. */
    for (i = 0u; i < topic->message_count; i++) {
        size_t idx = (topic->message_head + topic->message_capacity - 1u - i) %
                     topic->message_capacity;
        if (!first) {
            rc = lt_buf_append_cstr(out, ",");
            if (rc != 0) {
                return rc;
            }
        }
        rc = nf_message_json(&topic->messages[idx], out);
        if (rc != 0) {
            return rc;
        }
        first = false;
    }
    return lt_buf_append_cstr(out, "]");
}

int nf_topic_json(const nf_topic_t *topic, bool include_tokens, lt_buf_t *out)
{
    int rc;

    if (topic == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    if (rc != 0) {
        return rc;
    }
    rc = nf_append_json_string_field(out, "name", topic->name, false);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_appendf(out, ",\"total_published\":%llu",
                        (unsigned long long)topic->total_published);
    if (rc != 0) {
        return rc;
    }
    if (include_tokens) {
        rc = nf_append_json_string_field(out, "publish_token", topic->publish_token, true);
        if (rc != 0) {
            return rc;
        }
        rc = nf_append_json_string_field(out, "subscribe_token", topic->subscribe_token, true);
        if (rc != 0) {
            return rc;
        }
    }
    return lt_buf_append_cstr(out, "}");
}

int nf_core_topics_json(const nf_core_t *core, bool include_tokens, lt_buf_t *out)
{
    size_t i;
    bool first = true;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "[");
    if (rc != 0) {
        return rc;
    }
    for (i = 0u; i < NF_MAX_TOPICS; i++) {
        if (core->topics[i].name[0] == '\0') {
            continue;
        }
        if (!first) {
            rc = lt_buf_append_cstr(out, ",");
            if (rc != 0) {
                return rc;
            }
        }
        rc = nf_topic_json(&core->topics[i], include_tokens, out);
        if (rc != 0) {
            return rc;
        }
        first = false;
    }
    return lt_buf_append_cstr(out, "]");
}

int nf_core_health_json(const nf_core_t *core, const char *host, uint16_t port,
                        const char *upstream, lt_buf_t *out)
{
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    if (rc != 0) {
        return rc;
    }
    rc = nf_append_json_string_field(out, "service", "ntfyd", false);
    if (rc != 0) {
        return rc;
    }
    rc = nf_append_json_string_field(out, "version", NF_VERSION, true);
    if (rc != 0) {
        return rc;
    }
    rc = nf_append_json_string_field(out, "host", host != NULL ? host : "", true);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_appendf(out, ",\"port\":%u", (unsigned)port);
    if (rc != 0) {
        return rc;
    }
    rc = lt_buf_appendf(out, ",\"topic_count\":%zu", core->topic_count);
    if (rc != 0) {
        return rc;
    }
    rc = nf_append_json_string_field(out, "upstream", upstream != NULL ? upstream : "", true);
    if (rc != 0) {
        return rc;
    }
    return lt_buf_append_cstr(out, "}");
}

void nf_make_token(char out[NF_TOKEN_LEN])
{
    if (out == NULL) {
        return;
    }
    /* 16 random bytes serialize to 32 lowercase hex chars + NUL = 33 bytes. */
    if (lt_random_hex(out, NF_TOKEN_LEN, 16u) != 0) {
        /* fall back to a time-based token if the entropy source is unavailable */
        (void)snprintf(out, NF_TOKEN_LEN, "%032llx",
                       (unsigned long long)nf_now_ms());
    }
}

int64_t nf_now_ms(void)
{
    return lt_time_monotonic_ms();
}

nf_priority_t nf_priority_from_name(const char *name)
{
    if (name == NULL) {
        return NF_PRIO_DEFAULT;
    }
    if (strcmp(name, "high") == 0 || strcmp(name, "1") == 0) {
        return NF_PRIO_HIGH;
    }
    if (strcmp(name, "max") == 0 || strcmp(name, "urgent") == 0 || strcmp(name, "2") == 0) {
        return NF_PRIO_MAX;
    }
    return NF_PRIO_DEFAULT;
}

const char *nf_priority_name(nf_priority_t priority)
{
    switch (priority) {
    case NF_PRIO_HIGH:
        return "high";
    case NF_PRIO_MAX:
        return "max";
    default:
        return "default";
    }
}
