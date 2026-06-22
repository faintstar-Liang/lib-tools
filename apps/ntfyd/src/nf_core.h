#ifndef NF_CORE_H
#define NF_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/rate.h>

#define NF_VERSION "0.1.0"
#define NF_MAX_TOPICS 128
#define NF_TOKEN_LEN 33            /* 32 hex chars + NUL, matches tr_core */
#define NF_TOPIC_NAME_LEN 64
#define NF_TITLE_LEN 128
#define NF_TAGS_LEN 128
#define NF_MSG_ID_LEN 24
#define NF_MAX_BODY 4096
#define NF_DEFAULT_BACKLOG 64
#define NF_DEFAULT_RATE_PER_MIN 60

typedef enum nf_priority {
    NF_PRIO_DEFAULT = 0,
    NF_PRIO_HIGH = 1,
    NF_PRIO_MAX = 2
} nf_priority_t;

/* A single notification message. The id is "<ms>-<seq>" so subscribers can
 * deduplicate or request "since=<id>" style catch-up in the future. */
typedef struct nf_message {
    char id[NF_MSG_ID_LEN];
    int64_t time_ms;
    nf_priority_t priority;
    char title[NF_TITLE_LEN];
    char tags[NF_TAGS_LEN];
    char body[NF_MAX_BODY];
    size_t body_len;
} nf_message_t;

/* A topic is a named channel with separate publish/subscribe tokens.
 * Publishers (scripts) hold publish_token; subscribers (phone apps, browsers)
 * hold subscribe_token. The two are intentionally distinct so a leaked
 * subscribe token cannot be used to inject messages.
 *
 * Backlog is stored as a bounded ring of recent message objects (newest
 * first ordering for JSON serialization). The cache handle is retained for
 * id-based lookups and TTL expiry in a future iteration. */
typedef struct nf_topic {
    char name[NF_TOPIC_NAME_LEN];
    char publish_token[NF_TOKEN_LEN];
    char subscribe_token[NF_TOKEN_LEN];
    nf_message_t *messages;        /* ring buffer of recent messages */
    size_t message_capacity;       /* ring capacity (NF_DEFAULT_BACKLOG) */
    size_t message_count;          /* how many slots are filled */
    size_t message_head;           /* next write position (newest = head-1) */
    lt_rate_t publish_rate;        /* per-topic token bucket */
    double rate_per_min;
    int64_t created_ms;
    int64_t last_publish_ms;
    uint64_t total_published;
} nf_topic_t;

typedef struct nf_core {
    nf_topic_t topics[NF_MAX_TOPICS];
    size_t topic_count;
    int64_t boot_ms;
    /* monotonic message sequence per topic to build unique ids */
    uint64_t global_seq;
} nf_core_t;

void nf_core_init(nf_core_t *core);

/* Create a topic with freshly generated tokens. Returns the topic through
 * out_topic. Fails with -ENOMEM when the topic table is full or -EEXIST when
 * the name is already taken. */
int nf_core_topic_create(nf_core_t *core, const char *name, int64_t now_ms,
                         nf_topic_t **out_topic);

/* Look up a topic by name. Returns NULL when not found. */
nf_topic_t *nf_core_topic_find(nf_core_t *core, const char *name);

/* Find an existing topic or create one on demand. Used by the publish path so
 * a POST to a fresh topic auto-creates it (matching ntfy semantics) when the
 * server runs in permissive auth mode. */
int nf_core_topic_find_or_create(nf_core_t *core, const char *name, int64_t now_ms,
                                 nf_topic_t **out_topic);

/* Release a topic's backlog cache. The core owns the nf_topic_t storage; this
 * only frees the heap-allocated cache. */
void nf_topic_free(nf_topic_t *topic);

/* Validate a topic name: non-empty, [A-Za-z0-9_-], length <= NF_TOPIC_NAME_LEN-1.
 * Returns 0 when valid or -EINVAL otherwise. */
int nf_topic_name_valid(const char *name);

/* Token checks. Each returns true only when the topic uses that exact token.
 * When the server runs with auth disabled, callers skip these checks. */
bool nf_core_check_publish(const nf_topic_t *topic, const char *token);
bool nf_core_check_subscribe(const nf_topic_t *topic, const char *token);

/* Append a message to the topic backlog and fill out_msg with the stored copy.
 * Rate limiting is applied: when the token bucket is empty the call returns
 * -EBUSY and no message is stored. title and tags may be NULL. */
int nf_core_publish(nf_core_t *core, nf_topic_t *topic, const char *title,
                    const char *tags, nf_priority_t priority, const char *body,
                    size_t body_len, int64_t now_ms, nf_message_t *out_msg);

/* Serialize the message backlog (newest first) as a JSON array onto out. */
int nf_core_backlog_json(const nf_topic_t *topic, lt_buf_t *out);

/* JSON helpers for HTTP responses. */
int nf_message_json(const nf_message_t *msg, lt_buf_t *out);
int nf_topic_json(const nf_topic_t *topic, bool include_tokens, lt_buf_t *out);
int nf_core_topics_json(const nf_core_t *core, bool include_tokens, lt_buf_t *out);
int nf_core_health_json(const nf_core_t *core, const char *host, uint16_t port,
                        const char *upstream, lt_buf_t *out);

/* Token/id helpers. nf_make_token fills out with a 32-char lowercase hex token
 * drawn from /dev/urandom via lt_random_hex. */
void nf_make_token(char out[NF_TOKEN_LEN]);
int64_t nf_now_ms(void);
nf_priority_t nf_priority_from_name(const char *name);
const char *nf_priority_name(nf_priority_t priority);

#endif
