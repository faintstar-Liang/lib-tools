#ifndef LT_PUBSUB_H
#define LT_PUBSUB_H

#include <stddef.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * lt_pubsub is a small, dependency-free topic fan-out table for single-threaded
 * event loops. Subscribers register a callback against a topic name; publishers
 * broadcast a payload to every subscriber of a topic.
 *
 * The module is intentionally I/O agnostic: it knows nothing about websockets,
 * SSE, or file descriptors. Callers wire the subscriber callback to whatever
 * delivery mechanism they use (a client output buffer, a log line, ...).
 *
 * All functions return 0 on success or a negative errno value on failure. The
 * subscription id returned by lt_pubsub_subscribe is a small positive integer
 * usable with lt_pubsub_unsubscribe; 0/negative values indicate failure.
 */

typedef struct lt_pubsub lt_pubsub_t;

typedef void (*lt_pubsub_cb)(const char *topic, const void *payload, size_t len,
                             void *user_data);

/* Create a fan-out table that can hold up to max_topics topics, each with up
 * to max_subs_per_topic concurrent subscribers. Returns the table through
 * out_pubsub. */
LT_API int lt_pubsub_new(size_t max_topics, size_t max_subs_per_topic,
                         lt_pubsub_t **out_pubsub);

LT_API void lt_pubsub_free(lt_pubsub_t *pubsub);

/* Number of topics currently tracked. */
LT_API size_t lt_pubsub_topic_count(const lt_pubsub_t *pubsub);

/* Number of live subscribers for a topic. Returns 0 for unknown topics. */
LT_API size_t lt_pubsub_subscriber_count(const lt_pubsub_t *pubsub, const char *topic);

/* Register a subscriber callback for a topic. The topic is created on first
 * subscribe. Returns a positive subscription id (>=1) or a negative errno. */
LT_API int lt_pubsub_subscribe(lt_pubsub_t *pubsub, const char *topic,
                               lt_pubsub_cb callback, void *user_data);

/* Remove a subscription by the id returned from lt_pubsub_subscribe.
 * Returns 0 on success or -ENOENT when the id is not live. */
LT_API int lt_pubsub_unsubscribe(lt_pubsub_t *pubsub, const char *topic, int sub_id);

/* Broadcast payload to every subscriber of topic. Unknown topics are not an
 * error: the call returns 0 with no fan-out. A subscriber callback that
 * unsubs itself (or a peer) during publish is safe: the affected entry is
 * marked stale and reclaimed after the publish sweep completes. */
LT_API int lt_pubsub_publish(lt_pubsub_t *pubsub, const char *topic,
                             const void *payload, size_t len);

/* Reclaim topics with no live subscribers and drop stale subscription slots
 * left behind by unsubscribes performed during a publish. Returns the number
 * of topics removed. */
LT_API size_t lt_pubsub_gc(lt_pubsub_t *pubsub);

#ifdef __cplusplus
}
#endif

#endif
